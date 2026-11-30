// Captura de audio WASAPI (Windows): dispositivo de entrada (por defecto o elegido por
// posicion), modo compartido dirigido por eventos (IAudioClient3 con periodo bajo si existe y
// cfg.lowLatency). Hilo propio con MMCSS "Pro Audio" y buffers preasignados. El formato de
// mezcla (float, PCM16/24/32) se convierte a float intercalado de 1 o 2 canales.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "mk2/audio_input.hpp"

namespace mk2::audio {

struct InputDeviceInfo {
    int id = 0;            // 1..N: valor para InputConfig::deviceId
    bool isDefault = false;
    std::string name;      // nombre amistoso (UTF-8)
    int sampleRate = 0;    // formato del motor compartido (0 si no se pudo leer)
    int channels = 0;
    int bits = 0;
    bool isFloat = false;
};

class WasapiInput final : public AudioInput {
public:
    WasapiInput() = default;
    ~WasapiInput() override;
    WasapiInput(const WasapiInput&) = delete;
    WasapiInput& operator=(const WasapiInput&) = delete;

    bool start(const InputConfig& cfg, CaptureFn fn) override;
    void stop() override;
    bool running() const override { return running_.load(); }
    int sampleRate() const override { return sampleRate_.load(); }
    int channels() const override { return outChannels_.load(); }
    std::string deviceName() const override;
    std::string lastError() const override;
    std::uint64_t overruns() const override { return overruns_.load(); }

    // Informativo
    int bufferFrames() const { return bufferFrames_.load(); }  // periodo del motor en frames
    bool usedClient3() const { return usedClient3_.load(); }

    // Enumera los dispositivos de captura activos SIN abrir ningun stream (solo
    // IMMDeviceEnumerator + propiedades del endpoint; no captura audio). El orden define
    // InputConfig::deviceId (1..N).
    static std::vector<InputDeviceInfo> listDevices(std::string* error = nullptr);

private:
    void threadMain(InputConfig cfg);
    void setError(const std::string& s);
    void signalReady(bool ok);

    std::mutex ctlMu_;  // serializa start/stop
    std::thread thread_;
    void* stopEvent_ = nullptr;  // HANDLE

    CaptureFn fn_;
    std::atomic<bool> running_{false};
    std::atomic<bool> stopFlag_{false};
    std::atomic<int> sampleRate_{0};
    std::atomic<int> outChannels_{0};
    std::atomic<int> bufferFrames_{0};
    std::atomic<std::uint64_t> overruns_{0};
    std::atomic<bool> usedClient3_{false};

    mutable std::mutex strMu_;
    std::string deviceName_;
    std::string lastError_;
    bool callbackErrorReported_ = false;  // solo el hilo de captura

    std::mutex readyMu_;
    std::condition_variable readyCv_;
    bool ready_ = false;
    bool readyOk_ = false;
};

}  // namespace mk2::audio
