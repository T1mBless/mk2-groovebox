// Kit de batería sintetizado en código (sin archivos) para probar el motor.
//
// Orden de los 16 sonidos (slot = índice):
//   0 kick, 1 snare, 2 clap, 3 rim, 4 hat cerrado, 5 hat abierto, 6 tom alto, 7 tom medio,
//   8 tom bajo, 9 cowbell, 10 shaker, 11 crash, 12-15 bajo C2, Eb2, F2, G2.
//
// Parámetros por defecto sugeridos (PadParams):
//   - hat cerrado (4) y hat abierto (5): chokeGroup = 1 (el cerrado corta al abierto).
//   - bajos (12..15): poly = false (monofónicos) y, si se quiere sostener, mode = NoteOn.
//   - el resto: valores por defecto (OneShot, poly).
#pragma once

#include <array>
#include <memory>

#include "mk2/engine/sample.hpp"

namespace mk2 {

// Cada sample es mono, dura entre 0,1 y 1 s, está normalizado a -1 dBFS y tiene nombre.
std::array<std::shared_ptr<const Sample>, 16> makeTestKit(int sampleRate);

}  // namespace mk2
