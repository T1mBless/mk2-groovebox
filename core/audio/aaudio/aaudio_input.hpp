// Captura de audio Android nativa con AAudio (NDK, API 26+).
//
// - Stream de entrada, PerformanceMode LOW_LATENCY (si cfg.lowLatency), SHARED, callback de datos.
// - Formato float; si el dispositivo entrega I16 se convierte a float con un buffer preasignado
//   (el callback no reserva memoria). Canales: cfg.channels (1 o 2); si el stream trae otro
//   numero se mezcla/duplica (ver audio/input_convert.hpp).
// - Preset de entrada: UNPROCESSED (API 28+, sin AGC ni cancelacion: lo adecuado para samplear);
//   si falla la apertura prueba VOICE_RECOGNITION y despues sin preset, dejando el aviso en
//   lastError() (start() sigue siendo true).
// - Si el sistema cierra el stream (auriculares, cambio de dispositivo) se reabre en un hilo
//   aparte; si falla, running()==false y el motivo queda en lastError().
// - El permiso RECORD_AUDIO lo pide la capa Kotlin antes de llamar a start().
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "mk2/audio_input.hpp"

struct AAudioStreamStruct;  // opaco del NDK (AAudioStream)

namespace mk2::audio {

class AAudioInput final : public AudioInput {
public:
    AAudioInput() = default;
    ~AAudioInput() override;
    AAudioInput(const AAudioInput&) = delete;
    AAudioInput& operator=(const AAudioInput&) = delete;

    bool start(const InputConfig& cfg, CaptureFn fn) override;
    void stop() override;
    bool running() const override { return running_.load(); }
    int sampleRate() const override { return sampleRate_.load(); }
    int channels() const override { return outChannels_.load(); }
    std::string deviceName() const override;
    std::string lastError() const override;
    std::uint64_t overruns() const override { return xruns_.load(); }

    // Informativo
    int inputPreset() const { return preset_.load(); }  // valor AAUDIO_INPUT_PRESET_* efectivo (0 = ninguno)
    int framesPerBurst() const { return burst_.load(); }

private:
    struct Cb;  // callbacks estaticos (acceso a privados)

    bool openAndStart();  // con streamMu_ NO tomado
    void closeStream();   // toma streamMu_
    void onError();       // desde el callback de error
    void reopenMain();    // hilo de reapertura
    void setError(const std::string& s);

    std::mutex ctlMu_;  // serializa start/stop
    mutable std::mutex streamMu_;
    AAudioStreamStruct* stream_ = nullptr;  // protegido por streamMu_

    InputConfig cfg_;
    CaptureFn fn_;

    // Datos del stream abierto; los escribe openAndStart ANTES de requestStart y solo los lee
    // el callback de datos (el stream anterior ya esta cerrado al reabrir).
    bool srcIsI16_ = false;
    int srcChannels_ = 2;
    int outCh_ = 2;
    std::vector<float> work_;  // preasignado: workFrames_ * outCh_
    int workFrames_ = 0;

    std::mutex reopenMu_;
    std::thread reopenThread_;
    std::atomic<bool> stopping_{false};
    std::atomic<bool> reopening_{false};

    std::atomic<bool> running_{false};
    std::atomic<int> sampleRate_{0};
    std::atomic<int> outChannels_{0};
    std::atomic<int> burst_{0};
    std::atomic<int> preset_{0};
    std::atomic<int> deviceId_{-1};
    std::atomic<std::uint64_t> xruns_{0};
    std::atomic<std::uint64_t> xrunBase_{0};  // overruns de streams anteriores (reaperturas)

    mutable std::mutex strMu_;
    std::string lastError_;
};

}  // namespace mk2::audio
