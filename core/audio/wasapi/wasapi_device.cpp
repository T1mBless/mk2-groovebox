#include "wasapi_device.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <initguid.h>  // define los GUID en esta unidad (sin depender de uuid.lib)
#include <audioclient.h>
#include <avrt.h>
#include <propkeydef.h>
#include <functiondiscoverykeys_devpkey.h>
#include <ks.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <exception>
#include <memory>

using Microsoft::WRL::ComPtr;

namespace mk2::audio {

namespace {

struct CoTaskDeleter {
    void operator()(void* p) const { CoTaskMemFree(p); }
};

struct FmtInfo {
    bool isFloat = false;
    int bits = 0;  // bits del contenedor
    int channels = 0;
};

bool parseFmt(const WAVEFORMATEX* f, FmtInfo& out) {
    if (!f) return false;
    bool isFloat = false;
    bool isPcm = false;
    if (f->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) {
        isFloat = true;
    } else if (f->wFormatTag == WAVE_FORMAT_PCM) {
        isPcm = true;
    } else if (f->wFormatTag == WAVE_FORMAT_EXTENSIBLE && f->cbSize >= 22) {
        const auto* ex = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(f);
        if (ex->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) isFloat = true;
        else if (ex->SubFormat == KSDATAFORMAT_SUBTYPE_PCM) isPcm = true;
    }
    if (isFloat && f->wBitsPerSample == 32) {
        out = {true, 32, f->nChannels};
        return f->nChannels >= 1;
    }
    if (isPcm && (f->wBitsPerSample == 16 || f->wBitsPerSample == 24 || f->wBitsPerSample == 32)) {
        out = {false, f->wBitsPerSample, f->nChannels};
        return f->nChannels >= 1;
    }
    return false;
}

std::string hrStr(HRESULT hr) {
    char b[32];
    std::snprintf(b, sizeof b, "0x%08lX", static_cast<unsigned long>(hr));
    return b;
}

std::string wideToUtf8(const wchar_t* w) {
    if (!w || !*w) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    s.resize(static_cast<size_t>(n - 1));
    return s;
}

REFERENCE_TIME framesToHns(int frames, int rate) {
    return static_cast<REFERENCE_TIME>(
        std::llround(1.0e7 * static_cast<double>(frames) / static_cast<double>(rate)));
}

int hnsToFrames(REFERENCE_TIME hns, int rate) {
    return static_cast<int>(std::llround(static_cast<double>(hns) * rate / 1.0e7));
}

WAVEFORMATEXTENSIBLE makeExclusiveFmt(bool isFloat, int rate) {
    WAVEFORMATEXTENSIBLE w{};
    w.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    w.Format.nChannels = 2;
    w.Format.nSamplesPerSec = static_cast<DWORD>(rate);
    w.Format.wBitsPerSample = static_cast<WORD>(isFloat ? 32 : 16);
    w.Format.nBlockAlign = static_cast<WORD>(w.Format.nChannels * w.Format.wBitsPerSample / 8);
    w.Format.nAvgBytesPerSec = w.Format.nSamplesPerSec * w.Format.nBlockAlign;
    w.Format.cbSize = 22;
    w.Samples.wValidBitsPerSample = w.Format.wBitsPerSample;
    w.dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
    w.SubFormat = isFloat ? KSDATAFORMAT_SUBTYPE_IEEE_FLOAT : KSDATAFORMAT_SUBTYPE_PCM;
    return w;
}

// Convierte 'frames' frames estéreo float a la disposición del dispositivo.
void writeOut(const float* in, void* outRaw, int frames, const FmtInfo& f) {
    const int ch = f.channels;
    if (f.isFloat) {
        float* o = static_cast<float*>(outRaw);
        if (ch == 2) {
            std::memcpy(o, in, static_cast<size_t>(frames) * 2 * sizeof(float));
            return;
        }
        for (int i = 0; i < frames; ++i) {
            const float l = in[2 * i], r = in[2 * i + 1];
            if (ch == 1) {
                o[i] = 0.5f * (l + r);
            } else {
                float* fr = o + static_cast<size_t>(i) * static_cast<size_t>(ch);
                fr[0] = l;
                fr[1] = r;
                for (int c = 2; c < ch; ++c) fr[c] = 0.0f;
            }
        }
        return;
    }
    const int bytes = f.bits / 8;
    auto conv = [&](float v, unsigned char* dst) {
        v = std::min(1.0f, std::max(-1.0f, v));
        if (f.bits == 16) {
            const auto s = static_cast<std::int16_t>(std::lrintf(v * 32767.0f));
            std::memcpy(dst, &s, 2);
        } else if (f.bits == 24) {
            const auto s = static_cast<std::int32_t>(std::lrintf(v * 8388607.0f));
            dst[0] = static_cast<unsigned char>(s & 0xFF);
            dst[1] = static_cast<unsigned char>((s >> 8) & 0xFF);
            dst[2] = static_cast<unsigned char>((s >> 16) & 0xFF);
        } else {
            const auto s = static_cast<std::int32_t>(std::llrintf(v * 2147483647.0f));
            std::memcpy(dst, &s, 4);
        }
    };
    unsigned char* o = static_cast<unsigned char*>(outRaw);
    const size_t frameBytes = static_cast<size_t>(ch) * static_cast<size_t>(bytes);
    for (int i = 0; i < frames; ++i) {
        unsigned char* fr = o + static_cast<size_t>(i) * frameBytes;
        const float l = in[2 * i], r = in[2 * i + 1];
        if (ch == 1) {
            conv(0.5f * (l + r), fr);
        } else {
            conv(l, fr);
            conv(r, fr + bytes);
            if (ch > 2) std::memset(fr + 2 * bytes, 0, static_cast<size_t>(ch - 2) * static_cast<size_t>(bytes));
        }
    }
}

}  // namespace

WasapiDevice::~WasapiDevice() { stop(); }

std::string WasapiDevice::deviceName() const {
    std::lock_guard<std::mutex> lk(strMu_);
    return deviceName_;
}

std::string WasapiDevice::lastError() const {
    std::lock_guard<std::mutex> lk(strMu_);
    return lastError_;
}

void WasapiDevice::setError(const std::string& s) {
    std::lock_guard<std::mutex> lk(strMu_);
    if (!lastError_.empty()) lastError_ += " | ";
    lastError_ += s;
}

void WasapiDevice::signalReady(bool ok) {
    {
        std::lock_guard<std::mutex> lk(readyMu_);
        ready_ = true;
        readyOk_ = ok;
    }
    readyCv_.notify_all();
}

bool WasapiDevice::start(const AudioConfig& cfg, RenderFn fn) {
    stop();
    std::lock_guard<std::mutex> lk(ctlMu_);
    if (!fn) {
        std::lock_guard<std::mutex> l2(strMu_);
        lastError_ = "RenderFn vacío";
        return false;
    }
    {
        std::lock_guard<std::mutex> l2(strMu_);
        lastError_.clear();
        deviceName_.clear();
    }
    fn_ = std::move(fn);
    underruns_ = 0;
    sampleRate_ = 0;
    bufferFrames_ = 0;
    latencyMs_ = 0.0;
    usedClient3_ = false;
    exclusive_ = false;
    renderErrorReported_ = false;
    stopFlag_ = false;
    {
        std::lock_guard<std::mutex> l2(readyMu_);
        ready_ = false;
        readyOk_ = false;
    }
    stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!stopEvent_) {
        setError("CreateEvent falló");
        return false;
    }
    try {
        thread_ = std::thread(&WasapiDevice::threadMain, this, cfg);
    } catch (const std::exception& e) {
        setError(std::string("No se pudo crear el hilo: ") + e.what());
        CloseHandle(static_cast<HANDLE>(stopEvent_));
        stopEvent_ = nullptr;
        return false;
    }
    bool ok;
    {
        std::unique_lock<std::mutex> l2(readyMu_);
        readyCv_.wait(l2, [&] { return ready_; });
        ok = readyOk_;
    }
    if (!ok) {
        thread_.join();
        CloseHandle(static_cast<HANDLE>(stopEvent_));
        stopEvent_ = nullptr;
        return false;
    }
    return true;
}

void WasapiDevice::stop() {
    std::lock_guard<std::mutex> lk(ctlMu_);
    if (thread_.joinable()) {
        stopFlag_ = true;
        if (stopEvent_) SetEvent(static_cast<HANDLE>(stopEvent_));
        thread_.join();
    }
    if (stopEvent_) {
        CloseHandle(static_cast<HANDLE>(stopEvent_));
        stopEvent_ = nullptr;
    }
    running_ = false;
}

void WasapiDevice::threadMain(AudioConfig cfg) {
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool coInit = SUCCEEDED(coHr);
    bool readySignaled = false;
    auto fail = [&](const std::string& msg) {
        setError(msg);
        if (!readySignaled) {
            readySignaled = true;
            signalReady(false);
        }
    };

    {
        HRESULT hr = coHr;
        if (!coInit) {
            fail("CoInitializeEx falló: " + hrStr(hr));
        } else {
            ComPtr<IMMDeviceEnumerator> enumr;
            ComPtr<IMMDevice> dev;
            ComPtr<IAudioClient> client;
            ComPtr<IAudioRenderClient> render;
            HANDLE audioEvt = nullptr;
            HANDLE mmcss = nullptr;
            bool started = false;
            bool ok = false;

            FmtInfo fmt;
            UINT32 bufSize = 0;
            bool shared = true;

            do {
                hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                      IID_PPV_ARGS(&enumr));
                if (FAILED(hr)) { fail("MMDeviceEnumerator: " + hrStr(hr)); break; }
                hr = enumr->GetDefaultAudioEndpoint(eRender, eConsole, &dev);
                if (FAILED(hr)) {
                    fail("No hay dispositivo de salida de audio por defecto: " + hrStr(hr));
                    break;
                }
                {
                    ComPtr<IPropertyStore> props;
                    if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props))) {
                        PROPVARIANT pv;
                        PropVariantInit(&pv);
                        if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &pv)) &&
                            pv.vt == VT_LPWSTR) {
                            std::lock_guard<std::mutex> lk(strMu_);
                            deviceName_ = wideToUtf8(pv.pwszVal);
                        }
                        PropVariantClear(&pv);
                    }
                }

                auto activate = [&]() -> HRESULT {
                    client.Reset();
                    return dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                         reinterpret_cast<void**>(client.GetAddressOf()));
                };
                hr = activate();
                if (FAILED(hr)) { fail("Activate(IAudioClient): " + hrStr(hr)); break; }

                audioEvt = CreateEventW(nullptr, FALSE, FALSE, nullptr);
                if (!audioEvt) { fail("CreateEvent falló"); break; }

                std::unique_ptr<WAVEFORMATEX, CoTaskDeleter> mix;
                {
                    WAVEFORMATEX* m = nullptr;
                    hr = client->GetMixFormat(&m);
                    mix.reset(m);
                }
                if (FAILED(hr) || !mix) { fail("GetMixFormat: " + hrStr(hr)); break; }
                FmtInfo mixInfo;
                if (!parseFmt(mix.get(), mixInfo)) {
                    fail("Formato de mezcla no soportado (tag " + std::to_string(mix->wFormatTag) +
                         ", " + std::to_string(mix->wBitsPerSample) + " bits)");
                    break;
                }
                const int mixRate = static_cast<int>(mix->nSamplesPerSec);

                int rate = mixRate;
                bool initialized = false;
                int periodFrames = 0;
                bool client3 = false;
                std::vector<BYTE> fmtBuf;  // formato propio (compartido con otra frecuencia)

                // 1) Exclusivo
                if (cfg.exclusive) {
                    const int xrate = cfg.sampleRate > 0 ? cfg.sampleRate : mixRate;
                    std::string why = "formato float32/PCM16 no soportado a " + std::to_string(xrate) + " Hz";
                    for (int pass = 0; pass < 2 && !initialized; ++pass) {
                        WAVEFORMATEXTENSIBLE xf = makeExclusiveFmt(pass == 0, xrate);
                        HRESULT s = client->IsFormatSupported(
                            AUDCLNT_SHAREMODE_EXCLUSIVE, &xf.Format, nullptr);
                        if (s != S_OK) continue;
                        REFERENCE_TIME defP = 0, minP = 0;
                        client->GetDevicePeriod(&defP, &minP);
                        REFERENCE_TIME dur = cfg.bufferFrames > 0
                                                 ? framesToHns(cfg.bufferFrames, xrate)
                                                 : minP;
                        if (dur < minP) dur = minP;
                        HRESULT ih = client->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE,
                                                        AUDCLNT_STREAMFLAGS_EVENTCALLBACK, dur, dur,
                                                        &xf.Format, nullptr);
                        if (ih == AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED) {
                            UINT32 al = 0;
                            client->GetBufferSize(&al);
                            activate();
                            dur = framesToHns(static_cast<int>(al), xrate);
                            ih = client->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE,
                                                    AUDCLNT_STREAMFLAGS_EVENTCALLBACK, dur, dur,
                                                    &xf.Format, nullptr);
                        }
                        if (SUCCEEDED(ih)) {
                            initialized = true;
                            shared = false;
                            rate = xrate;
                            parseFmt(&xf.Format, fmt);
                            UINT32 bs = 0;
                            client->GetBufferSize(&bs);
                            periodFrames = static_cast<int>(bs);
                        } else {
                            why = "Initialize exclusivo: " + hrStr(ih);
                            activate();  // cliente nuevo tras un Initialize fallido
                        }
                    }
                    if (!initialized) setError("Modo exclusivo no disponible (" + why + "); usando compartido");
                }

                // 2) Compartido con otra frecuencia (conversión automática)
                if (!initialized && cfg.sampleRate > 0 && cfg.sampleRate != mixRate) {
                    const size_t sz = sizeof(WAVEFORMATEX) + mix->cbSize;
                    fmtBuf.assign(reinterpret_cast<const BYTE*>(mix.get()),
                                  reinterpret_cast<const BYTE*>(mix.get()) + sz);
                    auto* wf = reinterpret_cast<WAVEFORMATEX*>(fmtBuf.data());
                    wf->nSamplesPerSec = static_cast<DWORD>(cfg.sampleRate);
                    wf->nAvgBytesPerSec = wf->nSamplesPerSec * wf->nBlockAlign;
                    REFERENCE_TIME defP = 0, minP = 0;
                    client->GetDevicePeriod(&defP, &minP);
                    HRESULT ih = client->Initialize(
                        AUDCLNT_SHAREMODE_SHARED,
                        AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                            AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                        cfg.bufferFrames > 0 ? framesToHns(cfg.bufferFrames, cfg.sampleRate) : defP,
                        0, wf, nullptr);
                    if (SUCCEEDED(ih)) {
                        initialized = true;
                        rate = cfg.sampleRate;
                        fmt = mixInfo;
                        periodFrames = hnsToFrames(
                            cfg.bufferFrames > 0 ? framesToHns(cfg.bufferFrames, rate) : defP, rate);
                    } else {
                        setError("Frecuencia " + std::to_string(cfg.sampleRate) +
                                 " Hz no disponible (" + hrStr(ih) + "); usando " +
                                 std::to_string(mixRate) + " Hz");
                        activate();
                    }
                }

                // 3) Compartido con IAudioClient3 (periodo bajo)
                if (!initialized) {
                    ComPtr<IAudioClient3> c3;
                    if (SUCCEEDED(client.As(&c3))) {
                        UINT32 def = 0, fund = 0, mn = 0, mx = 0;
                        if (SUCCEEDED(c3->GetSharedModeEnginePeriod(mix.get(), &def, &fund, &mn, &mx)) &&
                            fund > 0) {
                            UINT32 p = mn;
                            if (cfg.bufferFrames > 0) {
                                const UINT32 req = static_cast<UINT32>(cfg.bufferFrames);
                                p = ((req + fund - 1) / fund) * fund;
                            }
                            const UINT32 top = mn + ((mx - mn) / fund) * fund;
                            p = std::min(std::max(p, mn), top);
                            HRESULT ih = c3->InitializeSharedAudioStream(
                                AUDCLNT_STREAMFLAGS_EVENTCALLBACK, p, mix.get(), nullptr);
                            if (SUCCEEDED(ih)) {
                                initialized = true;
                                client3 = true;
                                fmt = mixInfo;
                                WAVEFORMATEX* cur = nullptr;
                                UINT32 curP = p;
                                if (SUCCEEDED(c3->GetCurrentSharedModeEnginePeriod(&cur, &curP)))
                                    CoTaskMemFree(cur);
                                periodFrames = static_cast<int>(curP);
                            } else {
                                activate();
                            }
                        } else {
                            activate();
                        }
                    }
                }

                // 4) Compartido clásico
                if (!initialized) {
                    REFERENCE_TIME defP = 0, minP = 0;
                    client->GetDevicePeriod(&defP, &minP);
                    const REFERENCE_TIME dur =
                        cfg.bufferFrames > 0 ? framesToHns(cfg.bufferFrames, rate) : defP;
                    hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                            dur, 0, mix.get(), nullptr);
                    if (FAILED(hr)) { fail("Initialize compartido: " + hrStr(hr)); break; }
                    initialized = true;
                    fmt = mixInfo;
                    periodFrames = hnsToFrames(std::max(dur, defP), rate);
                }

                hr = client->SetEventHandle(audioEvt);
                if (FAILED(hr)) { fail("SetEventHandle: " + hrStr(hr)); break; }
                hr = client->GetBufferSize(&bufSize);
                if (FAILED(hr) || bufSize == 0) { fail("GetBufferSize: " + hrStr(hr)); break; }
                hr = client->GetService(__uuidof(IAudioRenderClient),
                                        reinterpret_cast<void**>(render.GetAddressOf()));
                if (FAILED(hr)) { fail("GetService(IAudioRenderClient): " + hrStr(hr)); break; }

                REFERENCE_TIME streamLat = 0;
                client->GetStreamLatency(&streamLat);
                if (periodFrames <= 0) periodFrames = static_cast<int>(bufSize);
                usedClient3_ = client3;
                exclusive_ = !shared;
                sampleRate_ = rate;
                bufferFrames_ = periodFrames;
                latencyMs_ = 1000.0 * periodFrames / rate + static_cast<double>(streamLat) / 1.0e4;

                // Pre-relleno con silencio
                {
                    BYTE* d = nullptr;
                    hr = render->GetBuffer(bufSize, &d);
                    if (FAILED(hr)) { fail("GetBuffer (pre-relleno): " + hrStr(hr)); break; }
                    render->ReleaseBuffer(bufSize, AUDCLNT_BUFFERFLAGS_SILENT);
                }
                ok = true;
            } while (false);

            if (ok) {
                // Buffer intermedio preasignado
                std::vector<float> work(static_cast<size_t>(bufSize) * 2, 0.0f);
                if (mmcss == nullptr) {
                    DWORD taskIdx = 0;
                    mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIdx);
                }
                hr = client->Start();
                if (FAILED(hr)) {
                    fail("Start: " + hrStr(hr));
                } else {
                    started = true;
                    running_ = true;
                    readySignaled = true;
                    signalReady(true);

                    HANDLE waits[2] = {static_cast<HANDLE>(stopEvent_), audioEvt};
                    bool firstLap = true;
                    while (!stopFlag_.load()) {
                        const DWORD w = WaitForMultipleObjects(2, waits, FALSE, 200);
                        if (w == WAIT_OBJECT_0) break;
                        if (w == WAIT_TIMEOUT) continue;
                        if (w != WAIT_OBJECT_0 + 1) {
                            setError("WaitForMultipleObjects falló");
                            break;
                        }
                        UINT32 pad = 0;
                        // En exclusivo por eventos se escribe el buffer entero en cada evento.
                        hr = shared ? client->GetCurrentPadding(&pad) : S_OK;
                        if (FAILED(hr)) {
                            setError(hr == AUDCLNT_E_DEVICE_INVALIDATED
                                         ? "Dispositivo de audio desconectado o invalidado"
                                         : "GetCurrentPadding: " + hrStr(hr));
                            break;
                        }
                        if (!firstLap && shared && pad == 0) ++underruns_;
                        firstLap = false;
                        if (pad >= bufSize) continue;
                        const UINT32 avail = bufSize - pad;
                        BYTE* data = nullptr;
                        hr = render->GetBuffer(avail, &data);
                        if (FAILED(hr)) {
                            if (hr == AUDCLNT_E_DEVICE_INVALIDATED) {
                                setError("Dispositivo de audio desconectado o invalidado");
                                break;
                            }
                            ++underruns_;
                            continue;
                        }
                        const int frames = static_cast<int>(avail);
                        try {
                            fn_(work.data(), frames);
                        } catch (const std::exception& e) {
                            std::fill(work.begin(), work.begin() + static_cast<size_t>(frames) * 2, 0.0f);
                            if (!renderErrorReported_) {
                                renderErrorReported_ = true;
                                setError(std::string("Excepción en RenderFn: ") + e.what());
                            }
                        } catch (...) {
                            std::fill(work.begin(), work.begin() + static_cast<size_t>(frames) * 2, 0.0f);
                            if (!renderErrorReported_) {
                                renderErrorReported_ = true;
                                setError("Excepción desconocida en RenderFn");
                            }
                        }
                        writeOut(work.data(), data, frames, fmt);
                        render->ReleaseBuffer(avail, 0);
                    }
                }
            }

            if (started) client->Stop();
            if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
            render.Reset();
            client.Reset();
            dev.Reset();
            enumr.Reset();
            if (audioEvt) CloseHandle(audioEvt);
        }
    }

    running_ = false;
    if (!readySignaled) signalReady(false);
    if (coInit) CoUninitialize();
}

}  // namespace mk2::audio
