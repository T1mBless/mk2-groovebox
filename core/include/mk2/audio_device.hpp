// Interfaz abstracta de salida de audio. Las implementaciones viven en audio/.
#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace mk2::audio {

struct AudioConfig {
    int sampleRate = 0;      // 0 = la del dispositivo (mix format)
    int bufferFrames = 0;    // 0 = el mínimo que permita el sistema
    bool exclusive = false;  // modo exclusivo si es posible
};

// Callback de render: rellena 'frames' frames estéreo intercalados float32 [-1,1].
// Se ejecuta en el hilo de audio (tiempo real): no bloquear, no asignar, no lanzar.
using RenderFn = std::function<void(float* interleavedStereo, int frames)>;

class AudioDevice {
public:
    virtual ~AudioDevice() = default;

    // Abre el dispositivo de salida por defecto y arranca el hilo de audio.
    virtual bool start(const AudioConfig& cfg, RenderFn fn) = 0;
    // Idempotente. No llamar desde dentro del RenderFn.
    virtual void stop() = 0;
    virtual bool running() const = 0;
    virtual int sampleRate() const = 0;
    virtual int bufferFrames() const = 0;        // periodo real en frames
    virtual double outputLatencyMs() const = 0;  // estimación (periodo + latencia del stream)
    virtual std::string deviceName() const = 0;
    virtual std::string lastError() const = 0;
    virtual std::uint64_t underruns() const = 0;  // si se puede detectar
    // Xruns reales del backend (M8): AAudio = AAudioStream_getXRunCount acumulado (sobrevive a las reaperturas); WASAPI y
    // el resto, 0 (no tienen equivalente). Seguro de leer desde cualquier hilo.
    virtual std::uint64_t xruns() const { return 0; }
};

}  // namespace mk2::audio
