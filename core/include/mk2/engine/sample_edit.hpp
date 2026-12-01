// Edicion y troceo de samples (M3): funciones puras y OFFLINE (reservan memoria y pueden tardar): se llaman desde el
// trabajador del Groovebox, nunca desde el hilo de audio ni desde el callback MIDI.
//
// Todos los puntos de corte son frames del sample (no de la frecuencia del motor). Un "troceo" devuelve la lista de
// puntos de corte ordenada, estrictamente creciente, que SIEMPRE empieza por `start` (el primer slice arranca en start
// y cada slice acaba donde empieza el siguiente; el ultimo acaba en `end`).
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "mk2/engine/sample.hpp"

namespace mk2 {

constexpr int kMinSliceMs = 30;      // longitud minima de un slice detectado
constexpr int kMaxSlices = 64;       // tope de slices (detector y edicion manual)
constexpr int kZeroCrossMs = 2;      // radio del ajuste al cruce por cero

// `count` partes iguales dentro de [start, end). Sin duplicados (con regiones muy cortas salen menos).
std::vector<std::uint32_t> chopEqual(std::uint32_t start, std::uint32_t end, int count);

// Rejilla de `bars` compases de 4/4 en 16avos (bars*16 pasos). Con bpm > 0 cada paso dura rate*60/bpm/4 frames (los que
// pasen de `end` se descartan); con bpm <= 0 la region se reparte en bars*16 pasos iguales. Los pasos se agrupan segun
// `count` (grupo = round(pasos / count), minimo 1): count 16 con bars 1 son semicorcheas, count 8 corcheas...
std::vector<std::uint32_t> chopBpm(std::uint32_t start, std::uint32_t end, int rate, double bpm, int bars, int count);

// Detector de transitorios (onsets) sobre [start, end): envolvente de energia en ventanas de 4 ms (cada 1 ms) de la senal
// mono con un filtro de preenfasis, subida en dB respecto al maximo de los 12 ms anteriores, umbral adaptativo segun
// `sens` (0..100: sube el umbral de subida y de nivel al bajar la sensibilidad) y media local de la subida, seleccion
// de los `maxOnsets` mas fuertes con distancia minima de kMinSliceMs entre ellos y con los extremos, refinado al primer
// frame que supera el 15 % del pico y ajuste al cruce por cero mas cercano (+-kZeroCrossMs). No incluye `start`.
// `cancel` (opcional) se consulta de vez en cuando: si devuelve true se abandona y se devuelve vacio.
std::vector<std::uint32_t> detectOnsets(const Sample& s, std::uint32_t start, std::uint32_t end, int sens, int maxOnsets,
                                        const std::function<bool()>& cancel = {});

// start + detectOnsets(...) con como maximo `count` slices en total (tope kMaxSlices).
std::vector<std::uint32_t> chopTransients(const Sample& s, std::uint32_t start, std::uint32_t end, int count, int sens,
                                          const std::function<bool()>& cancel = {});

// Frame del cruce por cero (de la mezcla mono) mas cercano a `frame` dentro de +-radius, sin salir de [lo, hi].
std::uint32_t nearestZeroCrossing(const Sample& s, std::uint32_t frame, std::uint32_t lo, std::uint32_t hi, int radius);

// Ajuste de un golpe de LIVE CHOP (hilo de control; coste acotado: ~60 ms de audio). `t` es el frame donde estaba el
// cabezal al golpear; busca el transitorio mas fuerte en [t - kLiveSnapBeforeMs, t + kLiveSnapAfterMs] (energia en
// bloques de 1 ms con preenfasis, ventana de 4 ms, subida en dB respecto al maximo de los 12 ms anteriores; "claro" si la
// subida pasa de kLiveSnapRiseDb y hay nivel audible). Con transitorio: primer frame que supera el 15 % del pico de los
// 10 ms siguientes, retrasado hasta el cruce por cero ANTERIOR mas cercano (hasta kLiveZeroMs hacia atras). Sin
// transitorio: cruce por cero mas cercano a `t` (+-kLiveZeroMs). El resultado queda siempre en [lo, hi] (hi inclusive).
// `onset` (opcional) dice si hubo transitorio claro.
constexpr int kLiveSnapBeforeMs = 40, kLiveSnapAfterMs = 5, kLiveZeroMs = 3;
constexpr float kLiveSnapRiseDb = 9.0f;
std::uint32_t snapLiveHit(const Sample& s, std::uint32_t t, std::uint32_t lo, std::uint32_t hi, bool* onset = nullptr);

// Copia de los frames [from, to) (a la misma frecuencia y canales). nullptr si el rango esta vacio o fuera del sample.
std::shared_ptr<Sample> extractFrames(const Sample& s, std::uint32_t from, std::uint32_t to);

// Picos absolutos 0..1 por bloque de [from, to) (estereo = media de canales). El rango se recorta al sample.
// Devuelve false (y out vacio) si el rango recortado esta vacio o buckets <= 0. buckets se limita a 8192.
bool peaksRange(const Sample& s, std::int64_t from, std::int64_t to, int buckets, std::vector<float>& out);

}  // namespace mk2
