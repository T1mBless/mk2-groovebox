#include "mk2/protocol.hpp"

#include <algorithm>

namespace mk2 {

namespace {

constexpr std::uint8_t kHdrPadRgb[] = {0xF0, 0x47, 0x47, 0x4A, 0x65};
constexpr std::uint8_t kHdrLcd[] = {0xF0, 0x47, 0x7F, 0x4A, 0x04};

int clampInt(int v, int lo, int hi) { return std::min(std::max(v, lo), hi); }

struct ButtonName {
    Button b;
    const char* name;
};

const ButtonName kButtonTable[] = {
    {Button::TOUCH_STRIP_BTN, "TOUCH_STRIP_BTN"},
    {Button::PAD_MUTE, "PAD_MUTE"},
    {Button::ERASE, "ERASE"},
    {Button::NOTE_REPEAT, "NOTE_REPEAT"},
    {Button::QUANTIZE, "QUANTIZE"},
    {Button::TRACK_SELECT, "TRACK_SELECT"},
    {Button::PROGRAM_SELECT, "PROGRAM_SELECT"},
    {Button::TC_ON_OFF, "TC_ON_OFF"},
    {Button::SAMPLE_START, "SAMPLE_START"},
    {Button::SAMPLE_END, "SAMPLE_END"},
    {Button::BANK_AE, "BANK_AE"},
    {Button::BANK_BF, "BANK_BF"},
    {Button::BANK_CG, "BANK_CG"},
    {Button::BANK_DH, "BANK_DH"},
    {Button::FULL_LEVEL, "FULL_LEVEL"},
    {Button::LEVEL_16, "LEVEL_16"},
    {Button::SAMPLE_SELECT, "SAMPLE_SELECT"},
    {Button::SHIFT, "SHIFT"},
    {Button::BROWSE, "BROWSE"},
    {Button::MAIN, "MAIN"},
    {Button::TAP_TEMPO, "TAP_TEMPO"},
    {Button::PLUS, "PLUS"},
    {Button::MINUS, "MINUS"},
    {Button::ZOOM, "ZOOM"},
    {Button::UNDO, "UNDO"},
    {Button::NUDGE_LEFT, "NUDGE_LEFT"},
    {Button::NUDGE_RIGHT, "NUDGE_RIGHT"},
    {Button::LOCATE, "LOCATE"},
    {Button::SEEK_BACK, "SEEK_BACK"},
    {Button::SEEK_FWD, "SEEK_FWD"},
    {Button::RECORD, "RECORD"},
    {Button::AUTOMATION_RW, "AUTOMATION_RW"},
    {Button::TOUCH_STRIP_TOUCH, "TOUCH_STRIP_TOUCH"},
    {Button::TUNE, "TUNE"},
    {Button::OVERDUB, "OVERDUB"},
    {Button::STOP, "STOP"},
    {Button::PLAY, "PLAY"},
    {Button::PLAY_START, "PLAY_START"},
    {Button::JOG_PRESS, "JOG_PRESS"},
    {Button::MODE, "MODE"},
    {Button::COPY, "COPY"},
};

}  // namespace

const std::vector<Button>& allButtons() {
    static const std::vector<Button> v = [] {
        std::vector<Button> r;
        for (const auto& e : kButtonTable) r.push_back(e.b);
        return r;
    }();
    return v;
}

const char* buttonName(Button b) {
    for (const auto& e : kButtonTable)
        if (e.b == b) return e.name;
    return "?";
}

std::optional<Button> buttonFromNote(std::uint8_t note) {
    for (const auto& e : kButtonTable)
        if (static_cast<std::uint8_t>(e.b) == note) return e.b;
    return std::nullopt;
}

int padIndexFromNote(std::uint8_t note) {
    for (std::size_t i = 0; i < kPadNotes.size(); ++i)
        if (kPadNotes[i] == note) return static_cast<int>(i);
    return -1;
}

Bytes len7(std::size_t n) {
    n = std::min<std::size_t>(n, 16383);
    return {static_cast<std::uint8_t>((n >> 7) & 0x7F), static_cast<std::uint8_t>(n & 0x7F)};
}

Bytes pack7(const std::uint8_t* data, std::size_t n) {
    Bytes out;
    out.reserve(n + (n + 6) / 7);
    for (std::size_t i = 0; i < n; i += 7) {
        const std::size_t g = std::min<std::size_t>(7, n - i);
        std::uint8_t ctrl = 0;
        for (std::size_t j = 0; j < g; ++j)
            if (data[i + j] & 0x80) ctrl = static_cast<std::uint8_t>(ctrl | (1u << j));
        out.push_back(ctrl);
        for (std::size_t j = 0; j < g; ++j) out.push_back(data[i + j] & 0x7F);
    }
    return out;
}

Bytes unpack7(const std::uint8_t* data, std::size_t n) {
    Bytes out;
    out.reserve(n);
    for (std::size_t i = 0; i < n; i += 8) {
        const std::uint8_t ctrl = data[i];
        const std::size_t g = std::min<std::size_t>(7, n - i - 1);
        for (std::size_t j = 0; j < g; ++j)
            out.push_back(static_cast<std::uint8_t>(data[i + 1 + j] | ((ctrl >> j) & 1 ? 0x80 : 0)));
    }
    return out;
}

Bytes padColorMsg(int pad, int r, int g, int b) {
    Bytes m(kHdrPadRgb, kHdrPadRgb + 5);
    const Bytes l = len7(4);
    m.insert(m.end(), l.begin(), l.end());
    m.push_back(static_cast<std::uint8_t>(clampInt(pad, 0, 15)));
    m.push_back(static_cast<std::uint8_t>(clampInt(r, 0, 127)));
    m.push_back(static_cast<std::uint8_t>(clampInt(g, 0, 127)));
    m.push_back(static_cast<std::uint8_t>(clampInt(b, 0, 127)));
    m.push_back(kSysexEnd);
    return m;
}

Bytes padColorsMsg(const std::vector<PadRgb>& colors) {
    Bytes m(kHdrPadRgb, kHdrPadRgb + 5);
    const Bytes l = len7(colors.size() * 4);
    m.insert(m.end(), l.begin(), l.end());
    for (const auto& c : colors) {
        m.push_back(static_cast<std::uint8_t>(clampInt(c.pad, 0, 15)));
        m.push_back(static_cast<std::uint8_t>(clampInt(c.r, 0, 127)));
        m.push_back(static_cast<std::uint8_t>(clampInt(c.g, 0, 127)));
        m.push_back(static_cast<std::uint8_t>(clampInt(c.b, 0, 127)));
    }
    m.push_back(kSysexEnd);
    return m;
}

Bytes ccMsg(int channel, int control, int value) {
    return {static_cast<std::uint8_t>(0xB0 | (channel & 0x0F)),
            static_cast<std::uint8_t>(control & 0x7F), static_cast<std::uint8_t>(value & 0x7F)};
}

Bytes buttonLedMsg(Button b, std::uint8_t value) {
    return ccMsg(kChannelButtons, static_cast<int>(b), value);
}

Bytes lcdChunkMsg(int x1, int y1, const std::uint8_t* png, std::size_t pngLen) {
    if (pngLen > 0xFFFF) return {};
    Bytes payload;
    payload.reserve(7 + pngLen);
    payload.push_back(0x20);
    payload.push_back(static_cast<std::uint8_t>(x1));
    payload.push_back(0);
    payload.push_back(static_cast<std::uint8_t>(y1));
    payload.push_back(0);
    payload.push_back(static_cast<std::uint8_t>(pngLen & 0xFF));
    payload.push_back(static_cast<std::uint8_t>((pngLen >> 8) & 0xFF));
    payload.insert(payload.end(), png, png + pngLen);
    const Bytes body = pack7(payload);
    if (body.size() >= 16384) return {};
    Bytes m(kHdrLcd, kHdrLcd + 5);
    const Bytes l = len7(body.size());
    m.insert(m.end(), l.begin(), l.end());
    m.insert(m.end(), body.begin(), body.end());
    m.push_back(kSysexEnd);
    return m;
}

Event decode(const std::uint8_t* data, std::size_t n) {
    Event ev;
    if (n == 0) return ev;
    const std::uint8_t st = data[0];
    ev.status = st;
    if (st == kSysexStart) {
        ev.kind = EventKind::Sysex;
        ev.value = static_cast<int>(n);
        return ev;
    }
    if (st < 0x80 || st >= 0xF0) return ev;

    const int type = st & 0xF0;
    const int ch = st & 0x0F;
    const int d1 = n > 1 ? data[1] : 0;
    const int d2 = n > 2 ? data[2] : 0;
    ev.channel = ch + 1;
    ev.number = d1;
    ev.value = d2;

    switch (type) {
        case 0x80:
        case 0x90: {
            ev.pressed = (type == 0x90 && d2 > 0);
            if (ch == kChannelButtons) {
                if (auto b = buttonFromNote(static_cast<std::uint8_t>(d1))) {
                    ev.kind = EventKind::Button;
                    ev.button = *b;
                }
            } else if (ch == kChannelPads) {
                const int idx = padIndexFromNote(static_cast<std::uint8_t>(d1));
                if (idx >= 0) {
                    ev.kind = EventKind::Pad;
                    ev.pad = idx;
                }
            }
            break;
        }
        case 0xB0:
            if (ch == kChannelButtons) {
                if (d1 == kCcJog) {
                    ev.kind = EventKind::Jog;
                    ev.delta = d2 < 64 ? d2 : d2 - 128;
                } else if (d1 == kCcStripMsb) {
                    ev.kind = EventKind::StripMsb;
                } else if (d1 == kCcStripLsb) {
                    ev.kind = EventKind::StripLsb;
                }
            }
            break;
        case 0xA0:
            if (ch == kChannelPads) {
                const int idx = padIndexFromNote(static_cast<std::uint8_t>(d1));
                if (idx >= 0) {
                    ev.kind = EventKind::PadPressure;
                    ev.pad = idx;
                }
            }
            break;
        case 0xD0:
            if (ch == kChannelPads) {
                ev.kind = EventKind::ChannelPressure;
                ev.number = -1;
                ev.value = d1;
            }
            break;
        default:
            break;
    }
    return ev;
}

std::optional<int> StripTracker::feed(const Event& ev) {
    if (ev.kind == EventKind::StripMsb) {
        msb_ = ev.value & 0x7F;
    } else if (ev.kind == EventKind::StripLsb) {
        return (msb_ << 7) | (ev.value & 0x7F);
    }
    return std::nullopt;
}

}  // namespace mk2
