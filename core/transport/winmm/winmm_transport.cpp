#include "winmm_transport.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <mutex>

namespace mk2 {

namespace {

std::string wideToUtf8(const wchar_t* w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string s(static_cast<std::size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

std::string lower(std::string_view s) {
    std::string r(s);
    for (char& c : r) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return r;
}

bool matches(const std::string& name, const std::vector<std::string>& tokens) {
    const std::string n = lower(name);
    if (n.find("private") != std::string::npos) return false;  // nunca el puerto Private
    for (const auto& t : tokens)
        if (n.find(t) == std::string::npos) return false;
    return true;
}

std::vector<std::string> tokenize(std::string_view f) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : f) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            if (!cur.empty()) out.push_back(lower(cur));
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) out.push_back(lower(cur));
    return out;
}

std::string mmErrorIn(MMRESULT r) {
    if (r == MMSYSERR_ALLOCATED)
        return "puerto ocupado: cierra MPC 2 u otra aplicación que use el MK2 e inténtalo de nuevo";
    wchar_t buf[256] = {};
    midiInGetErrorTextW(r, buf, 256);
    return wideToUtf8(buf);
}

std::string mmErrorOut(MMRESULT r) {
    if (r == MMSYSERR_ALLOCATED)
        return "puerto ocupado: cierra MPC 2 u otra aplicación que use el MK2 e inténtalo de nuevo";
    wchar_t buf[256] = {};
    midiOutGetErrorTextW(r, buf, 256);
    return wideToUtf8(buf);
}

constexpr int kInBuffers = 4;
constexpr std::size_t kInBufferSize = 1024;

}  // namespace

struct WinMmTransport::Impl {
    HMIDIIN in = nullptr;
    HMIDIOUT out = nullptr;
    std::string inName, outName;

    std::array<MIDIHDR, kInBuffers> inHdr{};
    std::array<std::array<char, kInBufferSize>, kInBuffers> inBuf{};
    int preparedBuffers = 0;
    std::atomic<bool> closing{false};

    std::mutex recvMutex;  // se mantiene durante la llamada al receptor
    Receiver receiver;

    std::mutex outMutex;
    std::vector<std::uint8_t> sysexBuf;

    mutable std::mutex errMutex;
    std::string error;

    void setError(std::string e) {
        std::lock_guard<std::mutex> lk(errMutex);
        error = std::move(e);
    }

    void deliver(const std::uint8_t* d, std::size_t n) {
        std::lock_guard<std::mutex> lk(recvMutex);
        if (receiver) receiver(d, n);
    }

    static void CALLBACK inProc(HMIDIIN, UINT msg, DWORD_PTR inst, DWORD_PTR p1, DWORD_PTR) {
        auto* self = reinterpret_cast<Impl*>(inst);
        if (msg == MIM_DATA) {
            const std::uint8_t st = static_cast<std::uint8_t>(p1 & 0xFF);
            const std::uint8_t b[3] = {st, static_cast<std::uint8_t>((p1 >> 8) & 0xFF),
                                       static_cast<std::uint8_t>((p1 >> 16) & 0xFF)};
            std::size_t len = 1;
            if (st >= 0x80 && st < 0xF0) {
                const unsigned type = st & 0xF0u;
                len = (type == 0xC0 || type == 0xD0) ? 2 : 3;
            } else if (st == 0xF1 || st == 0xF3) {
                len = 2;
            } else if (st == 0xF2) {
                len = 3;
            }
            self->deliver(b, len);
        } else if (msg == MIM_LONGDATA) {
            auto* hdr = reinterpret_cast<MIDIHDR*>(p1);
            if (hdr->dwBytesRecorded > 0)
                self->deliver(reinterpret_cast<const std::uint8_t*>(hdr->lpData), hdr->dwBytesRecorded);
            // No reencolar durante reset/cierre.
            if (!self->closing.load()) midiInAddBuffer(self->in, hdr, sizeof(MIDIHDR));
        }
    }
};

WinMmTransport::WinMmTransport() : impl_(std::make_unique<Impl>()) {}

WinMmTransport::~WinMmTransport() { close(); }

WinMmTransport::PortList WinMmTransport::listPorts() {
    PortList p;
    const UINT ni = midiInGetNumDevs();
    for (UINT i = 0; i < ni; ++i) {
        MIDIINCAPSW c{};
        if (midiInGetDevCapsW(i, &c, sizeof(c)) == MMSYSERR_NOERROR)
            p.inputs.push_back(wideToUtf8(c.szPname));
        else
            p.inputs.emplace_back("?");
    }
    const UINT no = midiOutGetNumDevs();
    for (UINT i = 0; i < no; ++i) {
        MIDIOUTCAPSW c{};
        if (midiOutGetDevCapsW(i, &c, sizeof(c)) == MMSYSERR_NOERROR)
            p.outputs.push_back(wideToUtf8(c.szPname));
        else
            p.outputs.emplace_back("?");
    }
    return p;
}

bool WinMmTransport::open(std::string_view nameFilter) {
    close();
    Impl& s = *impl_;
    const auto tokens = tokenize(nameFilter);
    const PortList ports = listPorts();

    int inId = -1, outId = -1;
    for (std::size_t i = 0; i < ports.inputs.size() && inId < 0; ++i)
        if (matches(ports.inputs[i], tokens)) inId = static_cast<int>(i);
    for (std::size_t i = 0; i < ports.outputs.size() && outId < 0; ++i)
        if (matches(ports.outputs[i], tokens)) outId = static_cast<int>(i);
    if (inId < 0 || outId < 0) {
        s.setError(std::string("no se encontró puerto MIDI de ") +
                   (inId < 0 && outId < 0 ? "entrada ni de salida" : inId < 0 ? "entrada" : "salida") +
                   " que coincida con \"" + std::string(nameFilter) +
                   "\" (¿MK2 conectado? Usa --list para ver los puertos)");
        return false;
    }

    s.closing = false;
    MMRESULT r = midiInOpen(&s.in, static_cast<UINT>(inId), reinterpret_cast<DWORD_PTR>(&Impl::inProc),
                            reinterpret_cast<DWORD_PTR>(&s), CALLBACK_FUNCTION);
    if (r != MMSYSERR_NOERROR) {
        s.in = nullptr;
        s.setError("no se pudo abrir la entrada \"" + ports.inputs[static_cast<std::size_t>(inId)] +
                   "\": " + mmErrorIn(r));
        return false;
    }
    s.inName = ports.inputs[static_cast<std::size_t>(inId)];

    r = midiOutOpen(&s.out, static_cast<UINT>(outId), 0, 0, CALLBACK_NULL);
    if (r != MMSYSERR_NOERROR) {
        s.out = nullptr;
        s.setError("no se pudo abrir la salida \"" + ports.outputs[static_cast<std::size_t>(outId)] +
                   "\": " + mmErrorOut(r));
        close();
        return false;
    }
    s.outName = ports.outputs[static_cast<std::size_t>(outId)];

    s.preparedBuffers = 0;
    for (int i = 0; i < kInBuffers; ++i) {
        MIDIHDR& h = s.inHdr[static_cast<std::size_t>(i)];
        h = MIDIHDR{};
        h.lpData = s.inBuf[static_cast<std::size_t>(i)].data();
        h.dwBufferLength = static_cast<DWORD>(kInBufferSize);
        if (midiInPrepareHeader(s.in, &h, sizeof(MIDIHDR)) != MMSYSERR_NOERROR) continue;
        ++s.preparedBuffers;
        midiInAddBuffer(s.in, &h, sizeof(MIDIHDR));
    }
    r = midiInStart(s.in);
    if (r != MMSYSERR_NOERROR) {
        s.setError("midiInStart falló: " + mmErrorIn(r));
        close();
        return false;
    }
    s.setError({});
    return true;
}

void WinMmTransport::close() {
    Impl& s = *impl_;
    if (s.in) {
        s.closing = true;  // antes del reset, para que el callback no reencole
        midiInStop(s.in);
        midiInReset(s.in);
        for (int i = 0; i < kInBuffers; ++i) {
            MIDIHDR& h = s.inHdr[static_cast<std::size_t>(i)];
            if (h.dwFlags & MHDR_PREPARED) midiInUnprepareHeader(s.in, &h, sizeof(MIDIHDR));
        }
        midiInClose(s.in);
        s.in = nullptr;
    }
    if (s.out) {
        std::lock_guard<std::mutex> lk(s.outMutex);
        midiOutReset(s.out);
        midiOutClose(s.out);
        s.out = nullptr;
    }
    s.inName.clear();
    s.outName.clear();
}

bool WinMmTransport::isOpen() const { return impl_->in != nullptr && impl_->out != nullptr; }

bool WinMmTransport::sendShort(std::uint8_t status, std::uint8_t d1, std::uint8_t d2) {
    Impl& s = *impl_;
    std::lock_guard<std::mutex> lk(s.outMutex);
    if (!s.out) {
        s.setError("salida MIDI cerrada");
        return false;
    }
    const DWORD msg = static_cast<DWORD>(status) | (static_cast<DWORD>(d1) << 8) | (static_cast<DWORD>(d2) << 16);
    const MMRESULT r = midiOutShortMsg(s.out, msg);
    if (r != MMSYSERR_NOERROR) {
        s.setError("midiOutShortMsg: " + mmErrorOut(r));
        return false;
    }
    return true;
}

bool WinMmTransport::sendSysex(const std::vector<std::uint8_t>& msg) {
    Impl& s = *impl_;
    std::lock_guard<std::mutex> lk(s.outMutex);
    if (!s.out) {
        s.setError("salida MIDI cerrada");
        return false;
    }
    if (msg.empty()) return false;
    s.sysexBuf = msg;  // buffer estable mientras el driver lo usa

    MIDIHDR h{};
    h.lpData = reinterpret_cast<LPSTR>(s.sysexBuf.data());
    h.dwBufferLength = static_cast<DWORD>(s.sysexBuf.size());
    MMRESULT r = midiOutPrepareHeader(s.out, &h, sizeof(h));
    if (r != MMSYSERR_NOERROR) {
        s.setError("midiOutPrepareHeader: " + mmErrorOut(r));
        return false;
    }
    bool ok = true;
    r = midiOutLongMsg(s.out, &h, sizeof(h));
    if (r != MMSYSERR_NOERROR) {
        s.setError("midiOutLongMsg: " + mmErrorOut(r));
        ok = false;
    } else {
        const ULONGLONG t0 = GetTickCount64();
        while (!(h.dwFlags & MHDR_DONE)) {
            if (GetTickCount64() - t0 > 2000) {
                s.setError("tiempo agotado enviando SysEx (2 s)");
                midiOutReset(s.out);
                ok = false;
                break;
            }
            Sleep(1);
        }
    }
    for (int i = 0; i < 100; ++i) {
        r = midiOutUnprepareHeader(s.out, &h, sizeof(h));
        if (r != MIDIERR_STILLPLAYING) break;
        Sleep(1);
    }
    return ok;
}

void WinMmTransport::setReceiver(Receiver r) {
    std::lock_guard<std::mutex> lk(impl_->recvMutex);
    impl_->receiver = std::move(r);
}

std::string WinMmTransport::lastError() const {
    std::lock_guard<std::mutex> lk(impl_->errMutex);
    return impl_->error;
}

std::string WinMmTransport::openedInputName() const { return impl_->inName; }
std::string WinMmTransport::openedOutputName() const { return impl_->outName; }

}  // namespace mk2
