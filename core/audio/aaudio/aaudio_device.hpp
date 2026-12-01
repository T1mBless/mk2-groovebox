// Salida de audio Android nativa con AAudio (NDK, API 26+).
//
// - Stream de salida float estéreo, PerformanceMode LOW_LATENCY, callback de datos.
// - Sharing: SHARED por defecto; con cfg.exclusive intenta EXCLUSIVE y, si no se puede,
//   cae a SHARED dejando un aviso en lastError() (el start() sigue siendo true).
// - Latency tuner (como Oboe): el buffer arranca en 2 x framesPerBurst (o cfg.bufferFrames)
//   y crece un burst cada vez que aumenta el contador de xruns, hasta kMaxBursts bursts
//   (o la capacidad del stream si es menor).
// - Si el sistema cierra el stream (auriculares, cambio de dispositivo) se reabre en un
//   hilo aparte; si falla, running()==false y el motivo queda en lastError().
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

#include "mk2/audio_device.hpp"

struct AAudioStreamStruct;  // opaco del NDK (AAudioStream)

namespace mk2::audio {

class AAudioDevice final : public AudioDevice {
public:
    // Máximo del buffer del tuner, en bursts.
    static constexpr int kMaxBursts = 8;

    AAudioDevice() = default;
    ~AAudioDevice() override;
    AAudioDevice(const AAudioDevice&) = delete;
    AAudioDevice& operator=(const AAudioDevice&) = delete;

    bool start(const AudioConfig& cfg, RenderFn fn) override;
    void stop() override;
    bool running() const override { return running_.load(); }
    int sampleRate() const override { return sampleRate_.load(); }
    // Frames por callback efectivos (los del último callback; si aún no hubo, framesPerBurst).
    int bufferFrames() const override;
    // Latencia de salida (ms): con AAudioStream_getTimestamp, instante en que se presentará
    // el último frame escrito menos ahora; si no hay timestamp, (tamaño de buffer + burst) / rate.
    double outputLatencyMs() const override;
    std::string deviceName() const override;
    std::string lastError() const override;
    std::uint64_t underruns() const override { return xruns_.load(); }
    // Xruns reales (AAudioStream_getXRunCount, acumulados entre reaperturas); lo actualiza el callback de datos.
    std::uint64_t xruns() const override { return xruns_.load(std::memory_order_relaxed); }

    // Informativo
    bool isExclusive() const { return exclusive_.load(); }
    int framesPerBurst() const { return burst_.load(); }
    int bufferSizeFrames() const;  // tamaño actual del buffer del stream (lo mueve el tuner)
    double avgCallbackMicros() const;

private:
    struct Cb;  // callbacks estáticos (acceso a privados)

    bool openAndStart();                   // con streamMu_ NO tomado
    void closeStream();                    // toma streamMu_
    void onError();                        // desde el callback de error
    void reopenMain();                     // hilo de reapertura
    void setError(const std::string& s);

    std::mutex ctlMu_;  // serializa start/stop
    mutable std::mutex streamMu_;
    AAudioStreamStruct* stream_ = nullptr;  // protegido por streamMu_

    AudioConfig cfg_;
    RenderFn fn_;

    std::mutex reopenMu_;
    std::thread reopenThread_;
    std::atomic<bool> stopping_{false};
    std::atomic<bool> reopening_{false};

    std::atomic<bool> running_{false};
    std::atomic<bool> exclusive_{false};
    std::atomic<int> sampleRate_{0};
    std::atomic<int> burst_{0};
    std::atomic<int> maxBuffer_{0};
    std::atomic<int> cbFrames_{0};
    std::atomic<int> deviceId_{-1};
    std::atomic<std::uint64_t> xruns_{0};
    std::atomic<std::uint64_t> xrunBase_{0};  // xruns acumulados de streams anteriores (reaperturas)
    std::atomic<int> lastXrunSeen_{0};
    std::atomic<std::uint64_t> cbNanos_{0};
    std::atomic<std::uint64_t> cbCount_{0};

    mutable std::mutex strMu_;
    std::string lastError_;
};

}  // namespace mk2::audio
