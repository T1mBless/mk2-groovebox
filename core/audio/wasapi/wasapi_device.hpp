// Salida de audio WASAPI (Windows): modo compartido por eventos (IAudioClient3 si existe)
// o exclusivo. Hilo de audio propio con MMCSS "Pro Audio".
#pragma once

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "mk2/audio_device.hpp"

namespace mk2::audio {

class WasapiDevice final : public AudioDevice {
public:
    WasapiDevice() = default;
    ~WasapiDevice() override;
    WasapiDevice(const WasapiDevice&) = delete;
    WasapiDevice& operator=(const WasapiDevice&) = delete;

    bool start(const AudioConfig& cfg, RenderFn fn) override;
    void stop() override;
    bool running() const override { return running_.load(); }
    int sampleRate() const override { return sampleRate_.load(); }
    int bufferFrames() const override { return bufferFrames_.load(); }
    double outputLatencyMs() const override { return latencyMs_.load(); }
    std::string deviceName() const override;
    std::string lastError() const override;
    std::uint64_t underruns() const override { return underruns_.load(); }
    std::uint64_t xruns() const override { return 0; }  // WASAPI no tiene un equivalente de AAudioStream_getXRunCount

    // Informativo: true si se usó IAudioClient3 (periodo bajo) y modo exclusivo.
    bool usedClient3() const { return usedClient3_.load(); }
    bool isExclusive() const { return exclusive_.load(); }

private:
    void threadMain(AudioConfig cfg);
    void setError(const std::string& s);
    void signalReady(bool ok);

    std::mutex ctlMu_;  // serializa start/stop
    std::thread thread_;
    void* stopEvent_ = nullptr;  // HANDLE

    RenderFn fn_;
    std::atomic<bool> running_{false};
    std::atomic<bool> stopFlag_{false};
    std::atomic<int> sampleRate_{0};
    std::atomic<int> bufferFrames_{0};
    std::atomic<double> latencyMs_{0.0};
    std::atomic<std::uint64_t> underruns_{0};
    std::atomic<bool> usedClient3_{false};
    std::atomic<bool> exclusive_{false};

    mutable std::mutex strMu_;
    std::string deviceName_;
    std::string lastError_;
    bool renderErrorReported_ = false;  // solo el hilo de audio

    std::mutex readyMu_;
    std::condition_variable readyCv_;
    bool ready_ = false;
    bool readyOk_ = false;
};

}  // namespace mk2::audio
