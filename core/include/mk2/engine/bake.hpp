// "Hornear" (BAKE) el sonido de un pad: render OFFLINE del sample tal como suena hoy, con lo marcado en BakeOptions,
// para sustituirlo por el resultado (remuestreo estilo SP-202). Es de lo mas parecido a un "freeze".
//
// Hilos: bakeRender() NO es de tiempo real (reserva memoria y puede tardar segundos). Se llama desde el trabajador
// del Groovebox, nunca desde el hilo de audio ni desde el callback MIDI. Usa una instancia PROPIA y temporal de
// Sampler: no toca el del motor, asi que el audio en marcha no ve ninguna reserva ni bloqueo.
//
// Fidelidad: reutiliza el codigo de la voz (startVoice/renderVoice), asi que el resultado es el mismo que produce
// el motor en vivo para un golpe del pad con vel 127, velSens 0, ganancia 0 dB y pan central (con el nivel
// compensado: el pan central en mono resta 3 dB, que aqui se devuelven).
#pragma once

#include <cstddef>
#include <memory>
#include <string>

#include "mk2/engine/machine.hpp"
#include "mk2/engine/sample.hpp"
#include "mk2/engine/sampler.hpp"

namespace mk2 {

struct BakeOptions {
    bool tune = true;        // la afinacion del pad (cambia la duracion)
    bool mach = true;        // la maquina efectiva del pad (la suya o la global)
    bool filt = false;       // el filtro del pad con su envolvente
    bool trim = true;        // inicio y fin
    bool env = false;        // la envolvente de amplitud (note-on completo con su release)
    bool normalize = false;  // pico a -1 dBFS al terminar
    double bpm = 0.0;        // tempo del proyecto para el STRETCH del pad (0 = no aplicar)
};

// true si el STRETCH del pad se aplica (hay modo, region valida y razon / duracion dentro de los limites). En ese caso
// bakeRender hornea SIEMPRE la region estirada (el llamador debe poner o.trim = true para bakeResetParams).
bool bakeStretches(const PadParams& pad, size_t frames, int sampleRate, double bpm);

constexpr double kBakeMaxSeconds = 300.0;  // limite del render (5 min a la frecuencia del motor)

// Calidades rapidas estilo SP-202: HI-FI = lofi32, STD = lofi16, LONG = 11025 Hz / 12 bits / LIN / AA / OutLP 4800,
// LO-FI = lofi8.
constexpr int kBakeQualityCount = 4;
const char* bakeQualityName(int q);  // "HI-FI", "STD", "LONG", "LO-FI"
// Devuelve el valor de PadParams::machine que aplica esa calidad. Para LONG (CUSTOM) rellena `global` con sus
// campos, que son los que lee un pad CUSTOM; en los demas deja `global` como estaba.
int bakeQualityMachine(int q, MachineParams& global);

// Renderiza el sample `src` del pad `pad` con la maquina GLOBAL `global`, a `engineRate` Hz, conservando mono o
// estereo. Devuelve nullptr con `err` ("EMPTY", "NOTHING TO BAKE"...) si no hay nada que renderizar. El nombre
// del resultado queda vacio (lo pone el llamador). Solo se hornea lo marcado; lo demas se renderiza neutro
// (tune 0, maquina CLEAN, filtro Off, trim completo, ADSR neutro).
std::shared_ptr<Sample> bakeRender(const std::shared_ptr<const Sample>& src, const PadParams& pad,
                                   const MachineParams& global, int engineRate, const BakeOptions& o, std::string& err,
                                   bool* truncated = nullptr);  // truncated = true si se corto a kBakeMaxSeconds

// Reinicia en `p` los parametros ya horneados para que el pad suene IGUAL con el sample nuevo: tune 0, maquina
// CLEAN, filtro Off, start/end 0, ADSR neutro y STRETCH OFF. Lo no horneado se conserva; start/end (si no se hornea el trim) se
// reescalan por newFrames/oldFrames porque el sample cambio de duracion.
void bakeResetParams(PadParams& p, const BakeOptions& o, size_t oldFrames, size_t newFrames);

// "kick" -> "kick~1"; "kick~1" -> "kick~2".
std::string bakeNextName(const std::string& name);

}  // namespace mk2
