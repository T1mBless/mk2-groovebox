#include "wasapi_input.hpp"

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
#include <string>

#include "input_convert.hpp"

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

inconv::SampleFormat toSampleFormat(const FmtInfo& f) {
    if (f.isFloat) return inconv::SampleFormat::F32;
    if (f.bits == 16) return inconv::SampleFormat::I16;
    if (f.bits == 24) return inconv::SampleFormat::I24;
    return inconv::SampleFormat::I32;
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

std::string friendlyName(IMMDevice* dev) {
    ComPtr<IPropertyStore> props;
    std::string name;
    if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props))) {
        PROPVARIANT pv;
        PropVariantInit(&pv);
        if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &pv)) && pv.vt == VT_LPWSTR)
            name = wideToUtf8(pv.pwszVal);
        PropVariantClear(&pv);
    }
    return name;
}

}  // namespace

// ---------------------------------------------------------------------------
// Enumeracion (sin abrir streams)
// ---------------------------------------------------------------------------
std::vector<InputDeviceInfo> WasapiInput::listDevices(std::string* error) {
    std::vector<InputDeviceInfo> out;
    auto fail = [&](const std::string& m) {
        if (error) *error = m;
    };
    if (error) error->clear();
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool coInit = SUCCEEDED(coHr);  // RPC_E_CHANGED_MODE: COM ya iniciado, se usa igual
    if (!coInit && coHr != RPC_E_CHANGED_MODE) {
        fail("CoInitializeEx falló: " + hrStr(coHr));
        return out;
    }
    {
        ComPtr<IMMDeviceEnumerator> enumr;
        HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumr));
        if (FAILED(hr)) {
            fail("MMDeviceEnumerator: " + hrStr(hr));
        } else {
            std::wstring defId;
            {
                ComPtr<IMMDevice> def;
                if (SUCCEEDED(enumr->GetDefaultAudioEndpoint(eCapture, eConsole, &def))) {
                    LPWSTR id = nullptr;
                    if (SUCCEEDED(def->GetId(&id)) && id) defId = id;
                    CoTaskMemFree(id);
                }
            }
            ComPtr<IMMDeviceCollection> col;
            UINT n = 0;
            hr = enumr->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &col);
            if (FAILED(hr) || FAILED(col->GetCount(&n))) {
                fail("EnumAudioEndpoints: " + hrStr(hr));
            } else {
                for (UINT i = 0; i < n; ++i) {
                    ComPtr<IMMDevice> dev;
                    if (FAILED(col->Item(i, &dev))) continue;
                    InputDeviceInfo d;
                    d.id = static_cast<int>(i) + 1;
                    d.name = friendlyName(dev.Get());
                    LPWSTR id = nullptr;
                    if (SUCCEEDED(dev->GetId(&id)) && id) d.isDefault = !defId.empty() && defId == id;
                    CoTaskMemFree(id);
                    // Formato del motor compartido: propiedad del endpoint (no activa el cliente de audio).
                    ComPtr<IPropertyStore> props;
                    if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props))) {
                        PROPVARIANT pv;
                        PropVariantInit(&pv);
                        if (SUCCEEDED(props->GetValue(PKEY_AudioEngine_DeviceFormat, &pv)) && pv.vt == VT_BLOB &&
                            pv.blob.cbSize >= sizeof(WAVEFORMATEX)) {
                            WAVEFORMATEX wf;
                            std::memcpy(&wf, pv.blob.pBlobData, sizeof wf);
                            d.sampleRate = static_cast<int>(wf.nSamplesPerSec);
                            d.channels = wf.nChannels;
                            d.bits = wf.wBitsPerSample;
                            d.isFloat = wf.wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
                            if (wf.wFormatTag == WAVE_FORMAT_EXTENSIBLE && wf.cbSize >= 22 &&
                                pv.blob.cbSize >= sizeof(WAVEFORMATEXTENSIBLE)) {
                                WAVEFORMATEXTENSIBLE ex;
                                std::memcpy(&ex, pv.blob.pBlobData, sizeof ex);
                                d.isFloat = ex.SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
                            }
                        }
                        PropVariantClear(&pv);
                    }
                    out.push_back(std::move(d));
                }
            }
        }
    }
    if (coInit) CoUninitialize();
    return out;
}

// ---------------------------------------------------------------------------
WasapiInput::~WasapiInput() { stop(); }

std::string WasapiInput::deviceName() const {
    std::lock_guard<std::mutex> lk(strMu_);
    return deviceName_;
}

std::string WasapiInput::lastError() const {
    std::lock_guard<std::mutex> lk(strMu_);
    return lastError_;
}

void WasapiInput::setError(const std::string& s) {
    std::lock_guard<std::mutex> lk(strMu_);
    if (!lastError_.empty()) lastError_ += " | ";
    lastError_ += s;
}

void WasapiInput::signalReady(bool ok) {
    {
        std::lock_guard<std::mutex> lk(readyMu_);
        ready_ = true;
        readyOk_ = ok;
    }
    readyCv_.notify_all();
}

bool WasapiInput::start(const InputConfig& cfgIn, CaptureFn fn) {
    stop();
    std::lock_guard<std::mutex> lk(ctlMu_);
    {
        std::lock_guard<std::mutex> l2(strMu_);
        lastError_.clear();
        deviceName_.clear();
    }
    if (!fn) {
        setError("CaptureFn vacío");
        return false;
    }
    InputConfig cfg = cfgIn;
    cfg.channels = std::min(2, std::max(1, cfg.channels));
    fn_ = std::move(fn);
    overruns_ = 0;
    sampleRate_ = 0;
    outChannels_ = 0;
    bufferFrames_ = 0;
    usedClient3_ = false;
    callbackErrorReported_ = false;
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
        thread_ = std::thread(&WasapiInput::threadMain, this, cfg);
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

void WasapiInput::stop() {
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

void WasapiInput::threadMain(InputConfig cfg) {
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

    if (!coInit) {
        fail("CoInitializeEx falló: " + hrStr(coHr));
    } else {
        HRESULT hr = coHr;
        ComPtr<IMMDeviceEnumerator> enumr;
        ComPtr<IMMDevice> dev;
        ComPtr<IAudioClient> client;
        ComPtr<IAudioCaptureClient> capture;
        HANDLE audioEvt = nullptr;
        HANDLE mmcss = nullptr;
        bool started = false;
        bool ok = false;

        FmtInfo fmt;
        UINT32 bufSize = 0;
        const int outCh = cfg.channels;

        do {
            hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumr));
            if (FAILED(hr)) { fail("MMDeviceEnumerator: " + hrStr(hr)); break; }
            if (cfg.deviceId > 0) {
                ComPtr<IMMDeviceCollection> col;
                UINT n = 0;
                hr = enumr->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &col);
                if (FAILED(hr) || FAILED(col->GetCount(&n))) { fail("EnumAudioEndpoints: " + hrStr(hr)); break; }
                if (static_cast<UINT>(cfg.deviceId) > n) {
                    fail("deviceId " + std::to_string(cfg.deviceId) + " fuera de rango (hay " + std::to_string(n) +
                         " dispositivos de captura)");
                    break;
                }
                hr = col->Item(static_cast<UINT>(cfg.deviceId) - 1, &dev);
                if (FAILED(hr)) { fail("Item(deviceId): " + hrStr(hr)); break; }
            } else {
                hr = enumr->GetDefaultAudioEndpoint(eCapture, eConsole, &dev);
                if (FAILED(hr)) {
                    fail("No hay dispositivo de entrada de audio por defecto: " + hrStr(hr));
                    break;
                }
            }
            {
                const std::string nm = friendlyName(dev.Get());
                std::lock_guard<std::mutex> lk(strMu_);
                deviceName_ = nm;
            }

            auto activate = [&]() -> HRESULT {
                client.Reset();
                return dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                     reinterpret_cast<void**>(client.GetAddressOf()));
            };
            hr = activate();
            if (hr == E_ACCESSDENIED) {
                fail("SIN PERMISO DE MICROFONO (Configuración de Windows > Privacidad > Micrófono): " + hrStr(hr));
                break;
            }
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
                fail("Formato de mezcla no soportado (tag " + std::to_string(mix->wFormatTag) + ", " +
                     std::to_string(mix->wBitsPerSample) + " bits)");
                break;
            }
            const int mixRate = static_cast<int>(mix->nSamplesPerSec);

            int rate = mixRate;
            bool initialized = false;
            int periodFrames = 0;
            bool client3 = false;
            std::vector<BYTE> fmtBuf;  // formato propio (otra frecuencia)

            REFERENCE_TIME defP = 0, minP = 0;
            client->GetDevicePeriod(&defP, &minP);

            // 1) Otra frecuencia con conversion automatica del motor
            if (cfg.sampleRate > 0 && cfg.sampleRate != mixRate) {
                const size_t sz = sizeof(WAVEFORMATEX) + mix->cbSize;
                fmtBuf.assign(reinterpret_cast<const BYTE*>(mix.get()),
                              reinterpret_cast<const BYTE*>(mix.get()) + sz);
                auto* wf = reinterpret_cast<WAVEFORMATEX*>(fmtBuf.data());
                wf->nSamplesPerSec = static_cast<DWORD>(cfg.sampleRate);
                wf->nAvgBytesPerSec = wf->nSamplesPerSec * wf->nBlockAlign;
                const REFERENCE_TIME dur = cfg.lowLatency ? minP : defP;
                HRESULT ih = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                                AUDCLNT_STREAMFLAGS_EVENTCALLBACK |
                                                    AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                                    AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                                dur, 0, wf, nullptr);
                if (SUCCEEDED(ih)) {
                    initialized = true;
                    rate = cfg.sampleRate;
                    fmt = mixInfo;
                    periodFrames = hnsToFrames(dur, rate);
                } else {
                    setError("Frecuencia " + std::to_string(cfg.sampleRate) + " Hz no disponible (" + hrStr(ih) +
                             "); usando " + std::to_string(mixRate) + " Hz");
                    activate();
                }
            }

            // 2) IAudioClient3 (periodo bajo)
            if (!initialized && cfg.lowLatency) {
                ComPtr<IAudioClient3> c3;
                if (SUCCEEDED(client.As(&c3))) {
                    UINT32 def = 0, fund = 0, mn = 0, mx = 0;
                    if (SUCCEEDED(c3->GetSharedModeEnginePeriod(mix.get(), &def, &fund, &mn, &mx)) && fund > 0) {
                        HRESULT ih = c3->InitializeSharedAudioStream(AUDCLNT_STREAMFLAGS_EVENTCALLBACK, mn,
                                                                     mix.get(), nullptr);
                        if (SUCCEEDED(ih)) {
                            initialized = true;
                            client3 = true;
                            fmt = mixInfo;
                            WAVEFORMATEX* cur = nullptr;
                            UINT32 curP = mn;
                            if (SUCCEEDED(c3->GetCurrentSharedModeEnginePeriod(&cur, &curP))) CoTaskMemFree(cur);
                            periodFrames = static_cast<int>(curP);
                        } else {
                            activate();
                        }
                    } else {
                        activate();
                    }
                }
            }

            // 3) Compartido clasico
            if (!initialized) {
                hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, defP, 0,
                                        mix.get(), nullptr);
                if (FAILED(hr)) {
                    fail(hr == E_ACCESSDENIED ? "SIN PERMISO DE MICROFONO: " + hrStr(hr)
                                              : "Initialize compartido: " + hrStr(hr));
                    break;
                }
                initialized = true;
                fmt = mixInfo;
                periodFrames = hnsToFrames(defP, rate);
            }

            hr = client->SetEventHandle(audioEvt);
            if (FAILED(hr)) { fail("SetEventHandle: " + hrStr(hr)); break; }
            hr = client->GetBufferSize(&bufSize);
            if (FAILED(hr) || bufSize == 0) { fail("GetBufferSize: " + hrStr(hr)); break; }
            hr = client->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(capture.GetAddressOf()));
            if (FAILED(hr)) { fail("GetService(IAudioCaptureClient): " + hrStr(hr)); break; }

            if (periodFrames <= 0) periodFrames = static_cast<int>(bufSize);
            usedClient3_ = client3;
            sampleRate_ = rate;
            outChannels_ = outCh;
            bufferFrames_ = periodFrames;
            ok = true;
        } while (false);

        if (ok) {
            // Buffer de conversion preasignado (un buffer entero del motor; se trocea si hiciera falta).
            std::vector<float> work(static_cast<size_t>(bufSize) * static_cast<size_t>(outCh), 0.0f);
            const auto sf = toSampleFormat(fmt);
            DWORD taskIdx = 0;
            mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIdx);
            hr = client->Start();
            if (FAILED(hr)) {
                fail("Start: " + hrStr(hr));
            } else {
                started = true;
                running_ = true;
                readySignaled = true;
                signalReady(true);

                HANDLE waits[2] = {static_cast<HANDLE>(stopEvent_), audioEvt};
                bool firstPacket = true;
                bool fatal = false;
                const size_t srcStride = static_cast<size_t>(fmt.channels) * static_cast<size_t>(inconv::bytesPerSample(sf));

                auto deliver = [&](const float* p, int n) {
                    try {
                        fn_(p, n, outCh);
                    } catch (const std::exception& e) {
                        if (!callbackErrorReported_) {
                            callbackErrorReported_ = true;
                            setError(std::string("Excepción en CaptureFn: ") + e.what());
                        }
                    } catch (...) {
                        if (!callbackErrorReported_) {
                            callbackErrorReported_ = true;
                            setError("Excepción desconocida en CaptureFn");
                        }
                    }
                };

                while (!stopFlag_.load() && !fatal) {
                    const DWORD w = WaitForMultipleObjects(2, waits, FALSE, 200);
                    if (w == WAIT_OBJECT_0) break;
                    if (w == WAIT_TIMEOUT) continue;
                    if (w != WAIT_OBJECT_0 + 1) {
                        setError("WaitForMultipleObjects falló");
                        break;
                    }
                    // Vacia todos los paquetes disponibles.
                    for (;;) {
                        UINT32 pk = 0;
                        hr = capture->GetNextPacketSize(&pk);
                        if (FAILED(hr)) {
                            setError(hr == AUDCLNT_E_DEVICE_INVALIDATED ? "Dispositivo de audio desconectado o invalidado"
                                                                         : "GetNextPacketSize: " + hrStr(hr));
                            fatal = true;
                            break;
                        }
                        if (pk == 0) break;
                        BYTE* data = nullptr;
                        UINT32 n = 0;
                        DWORD flags = 0;
                        hr = capture->GetBuffer(&data, &n, &flags, nullptr, nullptr);
                        if (FAILED(hr)) {
                            if (hr == AUDCLNT_E_DEVICE_INVALIDATED) {
                                setError("Dispositivo de audio desconectado o invalidado");
                                fatal = true;
                            } else {
                                ++overruns_;
                            }
                            break;
                        }
                        if (n == 0 || !data) {
                            capture->ReleaseBuffer(0);
                            break;
                        }
                        if ((flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) && !firstPacket) ++overruns_;
                        firstPacket = false;
                        const bool silent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;
                        UINT32 off = 0;
                        while (off < n) {
                            const UINT32 take = std::min<UINT32>(n - off, bufSize);
                            if (silent) {
                                std::fill_n(work.begin(), static_cast<size_t>(take) * static_cast<size_t>(outCh), 0.0f);
                            } else {
                                inconv::convertInterleaved(data + static_cast<size_t>(off) * srcStride, sf, fmt.channels,
                                                           static_cast<int>(take), work.data(), outCh);
                            }
                            deliver(work.data(), static_cast<int>(take));
                            off += take;
                        }
                        capture->ReleaseBuffer(n);
                    }
                }
            }
        }

        if (started) client->Stop();
        if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
        capture.Reset();
        client.Reset();
        dev.Reset();
        enumr.Reset();
        if (audioEvt) CloseHandle(audioEvt);
    }

    running_ = false;
    if (!readySignaled) signalReady(false);
    if (coInit) CoUninitialize();
}

}  // namespace mk2::audio
