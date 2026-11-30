#include "aaudio_device.hpp"

#include <aaudio/AAudio.h>
#include <android/log.h>
#include <time.h>

#include <algorithm>
#include <chrono>
#include <cstring>

namespace mk2::audio {

namespace {

constexpr const char* kTag = "mk2_aaudio";
constexpr std::int64_t kStartTimeoutNs = 1000LL * 1000 * 1000;  // 1 s para pasar a STARTED

std::string errText(aaudio_result_t r) {
    return std::string(AAudio_convertResultToText(r)) + " (" + std::to_string(r) + ")";
}

std::int64_t nowNs() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<std::int64_t>(ts.tv_sec) * 1000000000LL + ts.tv_nsec;
}

}  // namespace

// Callbacks estáticos de AAudio.
struct AAudioDevice::Cb {
    static aaudio_data_callback_result_t data(AAudioStream* stream, void* user, void* audio, int32_t numFrames) {
        auto* self = static_cast<AAudioDevice*>(user);
        const auto t0 = std::chrono::steady_clock::now();
        auto* out = static_cast<float*>(audio);
        if (self->fn_)
            self->fn_(out, numFrames);
        else
            std::memset(out, 0, static_cast<std::size_t>(numFrames) * 2 * sizeof(float));
        self->cbFrames_.store(numFrames, std::memory_order_relaxed);

        // Latency tuner: sube un burst el buffer cada vez que aumentan los xruns.
        const std::int32_t x = AAudioStream_getXRunCount(stream);
        if (x >= 0) {
            self->xruns_.store(self->xrunBase_.load(std::memory_order_relaxed) + static_cast<std::uint64_t>(x),
                               std::memory_order_relaxed);
            if (x > self->lastXrunSeen_.load(std::memory_order_relaxed)) {
                self->lastXrunSeen_.store(x, std::memory_order_relaxed);
                const std::int32_t cur = AAudioStream_getBufferSizeInFrames(stream);
                const std::int32_t burst = self->burst_.load(std::memory_order_relaxed);
                const std::int32_t maxBuf = self->maxBuffer_.load(std::memory_order_relaxed);
                if (cur > 0 && burst > 0 && cur < maxBuf)
                    AAudioStream_setBufferSizeInFrames(stream, std::min(cur + burst, maxBuf));
            }
        }

        const auto dt = std::chrono::steady_clock::now() - t0;
        self->cbNanos_.fetch_add(static_cast<std::uint64_t>(
                                     std::chrono::duration_cast<std::chrono::nanoseconds>(dt).count()),
                                 std::memory_order_relaxed);
        self->cbCount_.fetch_add(1, std::memory_order_relaxed);
        return AAUDIO_CALLBACK_RESULT_CONTINUE;
    }

    static void error(AAudioStream*, void* user, aaudio_result_t err) {
        // NO reabrir aquí: se lanza un hilo aparte.
        auto* self = static_cast<AAudioDevice*>(user);
        __android_log_print(ANDROID_LOG_WARN, kTag, "error callback: %s", errText(err).c_str());
        self->onError();
    }
};

AAudioDevice::~AAudioDevice() { stop(); }

void AAudioDevice::setError(const std::string& s) {
    __android_log_print(ANDROID_LOG_INFO, kTag, "%s", s.c_str());
    std::lock_guard<std::mutex> lk(strMu_);
    lastError_ = s;
}

std::string AAudioDevice::lastError() const {
    std::lock_guard<std::mutex> lk(strMu_);
    return lastError_;
}

std::string AAudioDevice::deviceName() const { return "AAudio (id " + std::to_string(deviceId_.load()) + ")"; }

int AAudioDevice::bufferFrames() const {
    const int c = cbFrames_.load();
    return c > 0 ? c : burst_.load();
}

int AAudioDevice::bufferSizeFrames() const {
    std::lock_guard<std::mutex> lk(streamMu_);
    return stream_ ? AAudioStream_getBufferSizeInFrames(stream_) : 0;
}

double AAudioDevice::avgCallbackMicros() const {
    const std::uint64_t n = cbCount_.load();
    return n ? static_cast<double>(cbNanos_.load()) / static_cast<double>(n) / 1000.0 : 0.0;
}

double AAudioDevice::outputLatencyMs() const {
    std::lock_guard<std::mutex> lk(streamMu_);
    if (!stream_) return 0.0;
    const int rate = sampleRate_.load();
    if (rate <= 0) return 0.0;

    // Medido: el frame de posición 'framePos' se presentó en 'timeNs'; el último frame escrito
    // por la app se presentará en timeNs + (escritos - framePos) / rate. Latencia = eso - ahora.
    std::int64_t framePos = 0, timeNs = 0;
    if (AAudioStream_getTimestamp(stream_, CLOCK_MONOTONIC, &framePos, &timeNs) == AAUDIO_OK) {
        const std::int64_t written = AAudioStream_getFramesWritten(stream_);
        const double presentNs =
            static_cast<double>(timeNs) + static_cast<double>(written - framePos) * 1e9 / static_cast<double>(rate);
        const double ms = (presentNs - static_cast<double>(nowNs())) / 1e6;
        if (ms >= 0.0 && ms < 2000.0) return ms;
    }
    // Estimación: frames en cola (tamaño de buffer) + un burst del dispositivo.
    const double frames = static_cast<double>(AAudioStream_getBufferSizeInFrames(stream_)) +
                          static_cast<double>(burst_.load());
    return frames * 1000.0 / static_cast<double>(rate);
}

bool AAudioDevice::openAndStart() {
    AAudioStreamBuilder* b = nullptr;
    aaudio_result_t r = AAudio_createStreamBuilder(&b);
    if (r != AAUDIO_OK) {
        setError("AAudio_createStreamBuilder: " + errText(r));
        return false;
    }
    AAudioStreamBuilder_setDirection(b, AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_FLOAT);
    AAudioStreamBuilder_setChannelCount(b, 2);
    AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setSharingMode(b, cfg_.exclusive ? AAUDIO_SHARING_MODE_EXCLUSIVE : AAUDIO_SHARING_MODE_SHARED);
    if (cfg_.sampleRate > 0) AAudioStreamBuilder_setSampleRate(b, cfg_.sampleRate);
    AAudioStreamBuilder_setDataCallback(b, &Cb::data, this);
    AAudioStreamBuilder_setErrorCallback(b, &Cb::error, this);

    std::string warning;
    AAudioStream* s = nullptr;
    r = AAudioStreamBuilder_openStream(b, &s);
    if (r != AAUDIO_OK && cfg_.exclusive) {
        warning = "aviso: modo exclusivo no disponible (" + errText(r) + "), usando compartido";
        AAudioStreamBuilder_setSharingMode(b, AAUDIO_SHARING_MODE_SHARED);
        s = nullptr;
        r = AAudioStreamBuilder_openStream(b, &s);
    }
    AAudioStreamBuilder_delete(b);
    if (r != AAUDIO_OK) {
        setError("no se pudo abrir el stream AAudio: " + errText(r));
        return false;
    }

    const bool excl = AAudioStream_getSharingMode(s) == AAUDIO_SHARING_MODE_EXCLUSIVE;
    if (cfg_.exclusive && !excl && warning.empty())
        warning = "aviso: se pidió modo exclusivo pero el sistema concedió compartido";

    const std::int32_t burst = AAudioStream_getFramesPerBurst(s);
    const std::int32_t capacity = AAudioStream_getBufferCapacityInFrames(s);
    std::int32_t maxBuf = std::max(burst, std::min(capacity, burst * kMaxBursts));
    std::int32_t initial = cfg_.bufferFrames > 0 ? cfg_.bufferFrames : 2 * burst;
    initial = std::max(burst, std::min(initial, maxBuf));
    AAudioStream_setBufferSizeInFrames(s, initial);

    sampleRate_ = AAudioStream_getSampleRate(s);
    burst_ = burst;
    maxBuffer_ = maxBuf;
    deviceId_ = AAudioStream_getDeviceId(s);
    exclusive_ = excl;
    cbFrames_ = 0;
    lastXrunSeen_ = 0;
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
        setError("no se pudo arrancar el stream AAudio: " + errText(r));
        closeStream();
        return false;
    }
    setError(warning);  // vacío si todo fue bien
    running_ = true;
    return true;
}

void AAudioDevice::closeStream() {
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

bool AAudioDevice::start(const AudioConfig& cfg, RenderFn fn) {
    std::lock_guard<std::mutex> lk(ctlMu_);
    // Reinicia limpio si ya había algo en marcha.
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

    cfg_ = cfg;
    fn_ = std::move(fn);
    xrunBase_ = 0;
    xruns_ = 0;
    cbNanos_ = 0;
    cbCount_ = 0;
    reopening_ = false;
    stopping_ = false;
    if (!openAndStart()) return false;
    return true;
}

void AAudioDevice::stop() {
    std::lock_guard<std::mutex> lk(ctlMu_);
    stopping_ = true;
    std::thread t;
    {
        std::lock_guard<std::mutex> rl(reopenMu_);
        t = std::move(reopenThread_);
    }
    if (t.joinable()) t.join();  // fuera de reopenMu_: el callback de error puede estar esperándolo
    closeStream();
    running_ = false;
}

void AAudioDevice::onError() {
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
        setError("no se pudo lanzar el hilo de reapertura de AAudio");
    }
}

void AAudioDevice::reopenMain() {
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
        if (!openAndStart()) running_ = false;  // el motivo ya está en lastError
    }
    reopening_ = false;
}

}  // namespace mk2::audio
