// STRETCH por pad: la region [sampleStart, sampleEnd) pasa a durar un numero exacto de compases (4/4) al tempo del proyecto.
//   TAPE    solo cambia la velocidad de lectura (cambia el tono); lo aplica Sampler::startVoice en vivo, sin render.
//   BEATS   mantiene el tono; copia cada ataque sin estirar y reparte el estiramiento entre ataques (WSOLA corto).
//   SMOOTH  mantiene el tono; WSOLA de ventana larga para material sostenido.
// stretchRender() NO es de tiempo real (reserva memoria): se llama desde el trabajador del Groovebox, el export o el BAKE.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>

#include "mk2/engine/sample.hpp"

namespace mk2 {

enum class StretchMode : std::uint8_t { Off, Tape, Beats, Smooth };

// Largos elegibles, en compases de 4/4.
constexpr int kStretchLenCount = 9;
constexpr float kStretchLens[kStretchLenCount] = {0.25f, 0.5f, 1.0f, 2.0f, 3.0f, 4.0f, 6.0f, 8.0f, 16.0f};
// Razon = duracion destino / duracion natural de la region.
constexpr double kStretchMinRatio = 0.25;
constexpr double kStretchMaxRatio = 4.0;
// Tope de la duracion destino de un render (BEATS / SMOOTH): 90 s = ~35 MB en estereo a 48 kHz. TAPE no tiene tope.
constexpr double kStretchMaxSeconds = 90.0;

enum class StretchFit { Ok, Range, TooLong };

int stretchLenIndex(float bars);   // indice del largo mas cercano (en escala logaritmica)
float stretchSnapBars(float bars);  // ese largo
double stretchTargetSeconds(float bars, double bpm);
// Razon destino / natural (0 si los datos no valen).
double stretchRatio(std::size_t regionFrames, int sampleRate, float bars, double bpm);
StretchFit stretchCheck(StretchMode mode, std::size_t regionFrames, int sampleRate, float bars, double bpm);
// Largo cuya duracion queda mas cerca (en escala logaritmica) de la natural de la region.
float stretchDefaultBars(std::size_t regionFrames, int sampleRate, double bpm);
// Resuelve sampleStart / sampleEnd (0 = hasta el final) contra un sample de `frames`; false si la region esta vacia.
bool stretchRegion(std::uint32_t padStart, std::uint32_t padEnd, std::size_t frames, std::uint32_t& start, std::uint32_t& end);

// Render de una region. Mantiene vivo el sample de origen (la clave por puntero no puede reutilizarse).
struct StretchRender {
    std::shared_ptr<const Sample> src;
    std::uint32_t start = 0, end = 0;  // region de origen, en frames de src
    double length = 0.0;               // duracion exacta en frames (fraccionaria; audio.frames() = ceil)
    Sample audio;                      // misma frecuencia y canales que src
};

// Estira src[start, end) a `dstFrames` frames (de la frecuencia del sample). Beats o Smooth. nullptr si los datos no valen o
// `cancel` devuelve true.
std::shared_ptr<const StretchRender> stretchRender(const std::shared_ptr<const Sample>& src, std::uint32_t start,
                                                   std::uint32_t end, StretchMode mode, double dstFrames,
                                                   const std::function<bool()>& cancel = {});

}  // namespace mk2
