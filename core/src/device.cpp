#include "mk2/device.hpp"

#include <algorithm>
#include <chrono>

namespace mk2 {

Device::Device(MidiTransport& transport) : transport_(transport) {
    transport_.setReceiver([this](const std::uint8_t* d, std::size_t n) { onData(d, n); });
}

Device::~Device() { transport_.setReceiver(nullptr); }

void Device::onEvent(EventHandler handler) {
    std::lock_guard<std::mutex> lk(handlerMutex_);
    handler_ = std::move(handler);
}

void Device::onData(const std::uint8_t* data, std::size_t n) {
    Event ev = decode(data, n);
    if (ev.kind == EventKind::StripMsb || ev.kind == EventKind::StripLsb) {
        const auto pos = strip_.feed(ev);
        if (!pos) return;  // MSB: se espera al LSB
        ev.kind = EventKind::Strip;
        ev.pos14 = *pos;
    }
    EventHandler h;
    {
        std::lock_guard<std::mutex> lk(handlerMutex_);
        h = handler_;
    }
    if (h) h(ev);
}

bool Device::sendLocked(const Bytes& msg) { return transport_.sendSysex(msg); }

bool Device::sendShortLocked(const Bytes& m) { return transport_.sendShort(m[0], m[1], m[2]); }

bool Device::setPad(int index, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    std::lock_guard<std::mutex> lk(sendMutex_);
    return sendLocked(padColorMsg(index, r, g, b));
}

bool Device::setPads(const std::array<Rgb, 16>& colors) {
    std::vector<PadRgb> v;
    v.reserve(16);
    for (int i = 0; i < 16; ++i) {
        const Rgb& c = colors[static_cast<std::size_t>(i)];
        v.push_back({static_cast<std::uint8_t>(i), c.r, c.g, c.b});
    }
    std::lock_guard<std::mutex> lk(sendMutex_);
    return sendLocked(padColorsMsg(v));
}

bool Device::allPadsOff() { return setPads({}); }

bool Device::setButtonLed(Button b, std::uint8_t value) {
    std::lock_guard<std::mutex> lk(sendMutex_);
    return sendShortLocked(buttonLedMsg(b, value));
}

bool Device::setStripLed(int index, std::uint8_t value) {
    if (index < 0 || index >= kStripLedCount) return false;
    std::lock_guard<std::mutex> lk(sendMutex_);
    return sendShortLocked(ccMsg(kChannelButtons, kStripLedFirstCc + index, value));
}

bool Device::setStripLeds(const std::array<std::uint8_t, kStripLedCount>& values) {
    std::lock_guard<std::mutex> lk(sendMutex_);
    bool ok = true;
    for (int i = 0; i < kStripLedCount; ++i)
        ok = sendShortLocked(ccMsg(kChannelButtons, kStripLedFirstCc + i, values[static_cast<std::size_t>(i)])) && ok;
    return ok;
}

bool Device::setStripBar(int lit) {
    lit = std::min(std::max(lit, 0), kStripLedCount);
    std::array<std::uint8_t, kStripLedCount> v{};
    for (int i = 0; i < lit; ++i) v[static_cast<std::size_t>(i)] = 127;
    return setStripLeds(v);
}

bool Device::setNoteRepeatLed(int index, std::uint8_t value) {
    if (index < 0 || index >= kNoteRepeatLedCount) return false;
    std::lock_guard<std::mutex> lk(sendMutex_);
    return sendShortLocked(ccMsg(kChannelButtons, kNoteRepeatLedFirstCc + index, value));
}

bool Device::allLedsOff() {
    std::lock_guard<std::mutex> lk(sendMutex_);
    bool ok = true;
    for (Button b : allButtons()) ok = sendShortLocked(buttonLedMsg(b, 0)) && ok;
    for (int i = 0; i < kStripLedCount; ++i)
        ok = sendShortLocked(ccMsg(kChannelButtons, kStripLedFirstCc + i, 0)) && ok;
    for (int i = 0; i < kNoteRepeatLedCount; ++i)
        ok = sendShortLocked(ccMsg(kChannelButtons, kNoteRepeatLedFirstCc + i, 0)) && ok;
    return ok;
}

LcdFrameStats Device::lastFrameStats() const {
    std::lock_guard<std::mutex> lk(statsMutex_);
    return stats_;
}

bool Device::showFrame(const Framebuffer& fb) {
    using Clock = std::chrono::steady_clock;
    const auto ms = [](Clock::time_point a, Clock::time_point b) {
        return std::chrono::duration<double, std::milli>(b - a).count();
    };
    LcdFrameStats st;
    std::array<Bytes, 6> msgs;
    std::array<bool, 6> send{};
    const auto t0 = Clock::now();
    for (std::size_t i = 0; i < 6; ++i) {
        Bytes m = fb.lcdChunkMessage(static_cast<int>(i));
        bool fits = !m.empty() && m.size() <= kLcdMaxSysexSafe;
        if (!fits) {
            for (auto red : {Framebuffer::Reduction::Rgb444, Framebuffer::Reduction::Rgb332}) {
                Bytes q = fb.lcdChunkMessage(static_cast<int>(i), red);
                if (q.empty()) continue;
                if (m.empty() || q.size() < m.size()) m = std::move(q);
                if (m.size() <= kLcdMaxSysexSafe) {
                    fits = true;
                    ++st.quantized;
                    break;
                }
            }
        }
        st.sysexBytes[i] = m.size();
        send[i] = fits;
        if (!fits) ++st.skipped;
        msgs[i] = std::move(m);
    }
    const auto t1 = Clock::now();
    st.encodeMs = ms(t0, t1);

    bool ok = true;
    {
        std::lock_guard<std::mutex> lk(sendMutex_);
        for (std::size_t i = 0; i < 6; ++i)
            if (send[i]) ok = sendLocked(msgs[i]) && ok;
    }
    st.sendMs = ms(t1, Clock::now());
    {
        std::lock_guard<std::mutex> lk(statsMutex_);
        stats_ = st;
    }
    return ok;
}

}  // namespace mk2
