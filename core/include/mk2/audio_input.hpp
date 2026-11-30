// Interfaz abstracta de captura de audio (entrada). Las implementaciones viven en audio/.
#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace mk2::audio {

struct InputConfig {
    int sampleRate = 0;      // 0 = la del dispositivo
    int channels = 2;        // 1 o 2 (si el dispositivo da mono y piden 2, se duplica)
    int deviceId = 0;        // 0 = por defecto. Android: id de AudioDeviceInfo (lo elige Kotlin).
                             // Windows: posicion 1..N en WasapiInput::listDevices()
    bool lowLatency = true;
};

// Callback de captura: frames intercalados float32 [-1,1], 'channels' = 1 o 2 (los pedidos).
// Se ejecuta en el hilo de captura (tiempo real): no bloquear, no asignar, no lanzar.
// El puntero solo es valido durante la llamada.
using CaptureFn = std::function<void(const float* interleaved, int frames, int channels)>;

class AudioInput {
public:
    virtual ~AudioInput() = default;

    // Abre el dispositivo de entrada y arranca la captura. Si falla, lastError() dice por que.
    virtual bool start(const InputConfig& cfg, CaptureFn fn) = 0;
    // Idempotente. No llamar desde dentro del CaptureFn.
    virtual void stop() = 0;
    virtual bool running() const = 0;
    virtual int sampleRate() const = 0;
    virtual int channels() const = 0;  // canales entregados al callback (1 o 2)
    virtual std::string deviceName() const = 0;
    virtual std::string lastError() const = 0;  // avisos de fallback o el motivo del fallo
    virtual std::uint64_t overruns() const = 0;  // tomas perdidas, si se puede detectar
};

}  // namespace mk2::audio
