#include "aaudio_input.hpp"

#include <aaudio/AAudio.h>
#include <android/log.h>

#include <algorithm>
#include <cstring>

#include "input_convert.hpp"

namespace mk2::audio {

namespace {

constexpr const char* kTag = "mk2_aaudio_in";
constexpr std::int64_t kStartTimeoutNs = 1000LL * 1000 * 1000;  // 1 s para pasar a STARTED
constexpr int kMaxWorkFrames = 8192;  // el callback trocea si numFrames lo supera

std::string errText(aaudio_result_t r) {
    return std::string(AAudio_convertResultToText(r)) + " (" + std::to_string(r) + ")";
}

// Sin el permiso RECORD_AUDIO, AAudio no da un codigo propio: abre con INTERNAL/UNAVAILABLE
// (o ILLEGAL_ARGUMENT segun la version). Si ya fallo todo, lo mas probable es el permiso.
bool permissionLike(aaudio_result_t r) {
    return r == AAUDIO_ERROR_INTERNAL || r == AAUDIO_ERROR_UNAVAILABLE || r == AAUDIO_ERROR_ILLEGAL_ARGUMENT;
}

const char* presetName(int p) {
    if (p == AAUDIO_INPUT_PRESET_UNPROCESSED) return "UNPROCESSED";
    if (p == AAUDIO_INPUT_PRESET_VOICE_RECOGNITION) return "VOICE_RECOGNITION";
    return "ninguno";
}

// setInputPreset existe desde Android 9 (API 28). Con ANDROID_PLATFORM < 28 se compila sin
// preset (el NDK prohibe referenciar el simbolo); la app de Android usa android-29.
#if __ANDROID_API__ >= 28
constexpr bool presetApiAvailable() { return true; }
void applyPreset(AAudioStreamBuilder* b, int preset) {
    if (preset != 0) AAudioStreamBuilder_setInputPreset(b, preset);
}
int streamPreset(AAudioStream* s) { return AAudioStream_getInputPreset(s); }
#else
constexpr bool presetApiAvailable() { return false; }
void applyPreset(AAudioStreamBuilder*, int) {}
int streamPreset(AAudioStream*) { return 0; }
#endif

}  // namespace

// Callbacks estaticos de AAudio.
struct AAudioInput::Cb {
    static aaudio_data_callback_result_t data(AAudioStream* stream, void* user, void* audio, int32_t numFrames) {
        auto* self = static_cast<AAudioInput*>(user);
        if (self->fn_ && numFrames > 0 && audio) {
            const int outCh = self->outCh_;
            const int srcCh = self->srcChannels_;
            if (!self->srcIsI16_ && srcCh == outCh) {
                self->fn_(static_cast<const float*>(audio), numFrames, outCh);  // sin copias
            } else {
                const auto fmt = self->srcIsI16_ ? inconv::SampleFormat::I16 : inconv::SampleFormat::F32;
                const auto* src = static_cast<const std::uint8_t*>(audio);
                const std::size_t stride = static_cast<std::size_t>(srcCh) * (self->srcIsI16_ ? 2u : 4u);
                int off = 0;
                while (off < numFrames) {
                    const int take = std::min(numFrames - off, self->workFrames_);
                    inconv::convertInterleaved(src + static_cast<std::size_t>(off) * stride, fmt, srcCh, take,
                                               self->work_.data(), outCh);
                    self->fn_(self->work_.data(), take, outCh);
                    off += take;
                }
            }
        }
        const std::int32_t x = AAudioStream_getXRunCount(stream);
        if (x >= 0)
            self->xruns_.store(self->xrunBase_.load(std::memory_order_relaxed) + static_cast<std::uint64_t>(x),
                               std::memory_order_relaxed);
        return AAUDIO_CALLBACK_RESULT_CONTINUE;
    }

    static void error(AAudioStream*, void* user, aaudio_result_t err) {
        // NO reabrir aqui: se lanza un hilo aparte.
        auto* self = static_cast<AAudioInput*>(user);
        __android_log_print(ANDROID_LOG_WARN, kTag, "error callback: %s", errText(err).c_str());
        self->onError();
    }
};

AAudioInput::~AAudioInput() { stop(); }

void AAudioInput::setError(const std::string& s) {
    __android_log_print(ANDROID_LOG_INFO, kTag, "%s", s.c_str());
    std::lock_guard<std::mutex> lk(strMu_);
    lastError_ = s;
}

std::string AAudioInput::lastError() const {
    std::lock_guard<std::mutex> lk(strMu_);
    return lastError_;
}

std::string AAudioInput::deviceName() const { return "AAudio entrada (id " + std::to_string(deviceId_.load()) + ")"; }

bool AAudioInput::openAndStart() {
    std::string warning;
    AAudioStream* s = nullptr;
    aaudio_result_t r = AAUDIO_ERROR_INTERNAL;
    int usedPreset = 0;

    // Cadena de presets: UNPROCESSED -> VOICE_RECOGNITION -> sin preset.
    const int presets[] = {AAUDIO_INPUT_PRESET_UNPROCESSED, AAUDIO_INPUT_PRESET_VOICE_RECOGNITION, 0};
    const bool presetApi = presetApiAvailable();
    for (int pi = 0; pi < 3 && !s; ++pi) {
        const int preset = presets[pi];
        if (preset != 0 && !presetApi) {
            if (pi == 0) warning += "aviso: preset de entrada requiere Android 9 (API 28); sin preset. ";
            continue;
        }
        // Primero float; si el dispositivo no lo da, que elija el formato (se convierte despues).
        for (int attempt = 0; attempt < 2 && !s; ++attempt) {
            AAudioStreamBuilder* b = nullptr;
            r = AAudio_createStreamBuilder(&b);
            if (r != AAUDIO_OK) {
                setError("AAudio_createStreamBuilder: " + errText(r));
                return false;
            }
            AAudioStreamBuilder_setDirection(b, AAUDIO_DIRECTION_INPUT);
            AAudioStreamBuilder_setFormat(b, attempt == 0 ? AAUDIO_FORMAT_PCM_FLOAT : AAUDIO_FORMAT_UNSPECIFIED);
            AAudioStreamBuilder_setChannelCount(b, cfg_.channels);
            AAudioStreamBuilder_setPerformanceMode(
                b, cfg_.lowLatency ? AAUDIO_PERFORMANCE_MODE_LOW_LATENCY : AAUDIO_PERFORMANCE_MODE_NONE);
            AAudioStreamBuilder_setSharingMode(b, AAUDIO_SHARING_MODE_SHARED);
            if (cfg_.sampleRate > 0) AAudioStreamBuilder_setSampleRate(b, cfg_.sampleRate);
            if (cfg_.deviceId != 0) AAudioStreamBuilder_setDeviceId(b, cfg_.deviceId);
            applyPreset(b, preset);
            AAudioStreamBuilder_setDataCallback(b, &Cb::data, this);
            AAudioStreamBuilder_setErrorCallback(b, &Cb::error, this);
            AAudioStream* cand = nullptr;
            r = AAudioStreamBuilder_openStream(b, &cand);
            AAudioStreamBuilder_delete(b);
            if (r == AAUDIO_OK) {
                s = cand;
                usedPreset = preset;
            }
        }
        if (!s) warning += std::string("aviso: preset ") + presetName(preset) + " no disponible (" + errText(r) + "). ";
    }
    if (!s) {
        std::string msg = "no se pudo abrir el stream de entrada AAudio: " + errText(r);
        if (permissionLike(r)) msg = "SIN PERMISO DE MICROFONO (o dispositivo no disponible): " + errText(r);
        setError(msg);
        return false;
    }
    if (usedPreset != presets[0] && presetApi && !warning.empty())
        warning += std::string("usando preset ") + presetName(usedPreset) + ". ";

    // Formato real entregado.
    const aaudio_format_t fmt = AAudioStream_getFormat(s);
    if (fmt != AAUDIO_FORMAT_PCM_FLOAT && fmt != AAUDIO_FORMAT_PCM_I16) {
        AAudioStream_close(s);
        setError("formato de entrada AAudio no soportado (" + std::to_string(fmt) + ")");
        return false;
    }
    srcIsI16_ = fmt == AAUDIO_FORMAT_PCM_I16;
    srcChannels_ = std::max(1, AAudioStream_getChannelCount(s));
    outCh_ = cfg_.channels;
    const int burst = AAudioStream_getFramesPerBurst(s);
    if (srcIsI16_ || srcChannels_ != outCh_) {
        // Preasignado ANTES de requestStart: el callback no reserva memoria.
        const int cap = AAudioStream_getBufferCapacityInFrames(s);
        workFrames_ = std::min(kMaxWorkFrames, std::max({1024, cap, burst * 4}));
        work_.assign(static_cast<std::size_t>(workFrames_) * static_cast<std::size_t>(outCh_), 0.0f);
    } else {
        work_.clear();
        workFrames_ = 0;
    }

    sampleRate_ = AAudioStream_getSampleRate(s);
    outChannels_ = outCh_;
    burst_ = burst;
    deviceId_ = AAudioStream_getDeviceId(s);
    preset_ = streamPreset(s);
    xruns_ = xrunBase_.load();
    {
        std::lock_guard<std::mutex> lk(streamMu_);
        stream_ = s;
    }

    r = AAudioStream_requestStart(s);
    if (r == AAUDIO_OK) {
        aaudio_stream_state_t cur = AAudioStream_getState(s), next = cur;
        if (cur == AAUDIO_STREAM_STATE_STARTING) {
            AAudioStream_waitForStateChange(s, AAUDIO_STREAM_STATE_STARTING, &next, kStartTimeoutNs);
            cur = next;
        }
        if (cur != AAUDIO_STREAM_STATE_STARTED) r = AAUDIO_ERROR_INVALID_STATE;
    }
    if (r != AAUDIO_OK) {
        std::string msg = "no se pudo arrancar el stream de entrada AAudio: " + errText(r);
        if (permissionLike(r)) msg = "SIN PERMISO DE MICROFONO (o dispositivo no disponible): " + errText(r);
        setError(msg);
        closeStream();
        return false;
    }
    setError(warning);  // vacio si todo fue bien
    running_ = true;
    return true;
}

void AAudioInput::closeStream() {
    AAudioStream* s = nullptr;
    {
        std::lock_guard<std::mutex> lk(streamMu_);
        s = stream_;
        stream_ = nullptr;
    }
    if (s) {
        AAudioStream_requestStop(s);
        AAudioStream_close(s);  // espera a que acabe el callback en curso
    }
}

bool AAudioInput::start(const InputConfig& cfg, CaptureFn fn) {
    std::lock_guard<std::mutex> lk(ctlMu_);
    // Reinicia limpio si ya habia algo en marcha.
    stopping_ = true;
    {
        std::thread t;
        {
            std::lock_guard<std::mutex> rl(reopenMu_);
            t = std::move(reopenThread_);
        }
        if (t.joinable()) t.join();
    }
    closeStream();
    running_ = false;

    if (!fn) {
        setError("CaptureFn vacio");
        return false;
    }
    cfg_ = cfg;
    cfg_.channels = std::min(2, std::max(1, cfg.channels));
    fn_ = std::move(fn);
    xrunBase_ = 0;
    xruns_ = 0;
    reopening_ = false;
    stopping_ = false;
    return openAndStart();
}

void AAudioInput::stop() {
    std::lock_guard<std::mutex> lk(ctlMu_);
    stopping_ = true;
    std::thread t;
    {
        std::lock_guard<std::mutex> rl(reopenMu_);
        t = std::move(reopenThread_);
    }
    if (t.joinable()) t.join();  // fuera de reopenMu_: el callback de error puede estar esperandolo
    closeStream();
    running_ = false;
}

void AAudioInput::onError() {
    if (stopping_.load()) return;
    if (reopening_.exchange(true)) return;  // ya hay una reapertura en curso
    try {
        std::lock_guard<std::mutex> lk(reopenMu_);
        if (stopping_.load()) {
            reopening_ = false;
            return;
        }
        if (reopenThread_.joinable()) reopenThread_.join();  // anterior ya terminada
        reopenThread_ = std::thread([this] { reopenMain(); });
    } catch (...) {
        running_ = false;
        reopening_ = false;
        setError("no se pudo lanzar el hilo de reapertura de AAudio (entrada)");
    }
}

void AAudioInput::reopenMain() {
    running_ = false;
    AAudioStream* old = nullptr;
    {
        std::lock_guard<std::mutex> lk(streamMu_);
        old = stream_;
        stream_ = nullptr;
    }
    if (old) {
        const std::int32_t x = AAudioStream_getXRunCount(old);
        if (x > 0) xrunBase_ += static_cast<std::uint64_t>(x);
        AAudioStream_close(old);
    }
    if (!stopping_.load()) {
        if (!openAndStart()) running_ = false;  // el motivo ya esta en lastError
    }
    reopening_ = false;
}

}  // namespace mk2::audio
