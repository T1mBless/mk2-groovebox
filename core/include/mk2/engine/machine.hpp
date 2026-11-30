// "Maquinas" de muestreo: el caracter de samplers vintage (aliasing, resolucion de bits, filtros de
// reconstruccion, saturacion) aplicado POR VOZ al render del Sampler. Es caracter, no emulacion de circuitos:
// los presets son aproximaciones razonables inspiradas en esas maquinas, no medidas.
//
// Cadena por voz (solo con una maquina distinta de CLEAN; con CLEAN el coste es cero):
//   1. Lectura a la frecuencia virtual R: la voz produce UNA muestra nueva por cada tick de R y mantiene
//      el valor entre ticks (sample & hold: aliasing e imagenes tipicas).
//   2. Interpolacion de lectura: DROP (el piso, sin interpolar), LIN o HERM.
//   3. Anti-alias opcional: LP de 4 polos a ~0,45*R antes del muestreo a R.
//   4. Cuantizacion a N bits (4..16; 0 = sin cuantizar), con dither TPDF opcional.
//   5. Filtro de salida (reconstruccion): LP de 2 polos (0 = sin filtro).
//   6. Drive: saturacion tipo tanh con compensacion de nivel (0..100 %).
//
// Inspiraciones (solo en comentarios): SP-1200 (12/26), MPC60 (12/40), MPC3000 (16/44W), SP-202 (LOFI32/16/8).
#pragma once

#include <cstdint>
#include <cstring>

namespace mk2 {

enum class MachineInterp : uint8_t { Drop = 0, Lin = 1, Herm = 2 };

// Indices de preset (PadParams::machine usa -1 = GLOBAL, o uno de estos).
constexpr int kMachineGlobal = -1;
constexpr int kMachineClean = 0;
constexpr int kMachineCustom = 7;
constexpr int kMachineCount = 8;

constexpr float kMachineMinRate = 4000.0f;
constexpr float kMachineMaxRate = 48000.0f;
constexpr float kMachineMaxOutLp = 20000.0f;
constexpr float kMachineMinOutLp = 1000.0f;

struct MachineParams {
    int preset = kMachineClean;  // 0..kMachineCount-1
    float rate = 44100.0f;       // R, Hz (4000..48000)
    int bits = 0;                // 0 = sin cuantizar, 4..16
    MachineInterp interp = MachineInterp::Herm;
    bool aa = false;
    float outLpHz = 0.0f;        // 0 = sin filtro; si no 1000..20000
    float drive = 0.0f;          // 0..100 %
    int res = 960;               // resolucion del secuenciador: 960 o 96 (la usa el Groovebox, no el Sampler)
    bool dither = false;         // TPDF
};

struct MachinePreset {
    const char* id;    // "clean", "v1226"...
    const char* name;  // nombre generico del LCD
    MachineParams p;
};

inline const MachinePreset& machinePreset(int i) {
    static const MachinePreset k[kMachineCount] = {
        {"clean", "CLEAN", {0, 44100.0f, 0, MachineInterp::Herm, false, 0.0f, 0.0f, 960, false}},
        {"v1226", "12/26", {1, 26040.0f, 12, MachineInterp::Drop, false, 13000.0f, 15.0f, 960, false}},
        {"v1240", "12/40", {2, 40000.0f, 12, MachineInterp::Lin, true, 16000.0f, 10.0f, 96, false}},
        {"v1644", "16/44W", {3, 44100.0f, 16, MachineInterp::Herm, true, 18000.0f, 20.0f, 960, false}},
        {"lofi32", "LOFI32", {4, 32000.0f, 16, MachineInterp::Lin, true, 14000.0f, 5.0f, 960, false}},
        {"lofi16", "LOFI16", {5, 16000.0f, 16, MachineInterp::Lin, true, 7000.0f, 5.0f, 960, false}},
        {"lofi8", "LOFI8", {6, 8000.0f, 12, MachineInterp::Drop, false, 3800.0f, 10.0f, 960, false}},
        {"custom", "CUSTOM", {7, 44100.0f, 0, MachineInterp::Herm, false, 0.0f, 0.0f, 960, false}},
    };
    return k[i < 0 ? 0 : (i >= kMachineCount ? kMachineCount - 1 : i)];
}

inline bool machinePresetFromId(const char* id, int& out) {
    for (int i = 0; i < kMachineCount; ++i)
        if (std::strcmp(id, machinePreset(i).id) == 0) {
            out = i;
            return true;
        }
    return false;
}

inline const char* machineInterpId(MachineInterp m) {
    return m == MachineInterp::Drop ? "drop" : (m == MachineInterp::Lin ? "lin" : "herm");
}

// Recorta todos los campos a su rango valido (NaN incluido).
inline MachineParams machineClamp(MachineParams m) {
    if (m.preset < 0 || m.preset >= kMachineCount) m.preset = kMachineClean;
    if (!(m.rate >= kMachineMinRate)) m.rate = kMachineMinRate;
    if (m.rate > kMachineMaxRate) m.rate = kMachineMaxRate;
    if (m.bits != 0) m.bits = m.bits < 4 ? 4 : (m.bits > 16 ? 16 : m.bits);
    if (static_cast<uint8_t>(m.interp) > 2) m.interp = MachineInterp::Herm;
    if (!(m.outLpHz > 0.0f)) m.outLpHz = 0.0f;
    else if (m.outLpHz < kMachineMinOutLp) m.outLpHz = kMachineMinOutLp;
    else if (m.outLpHz > kMachineMaxOutLp) m.outLpHz = kMachineMaxOutLp;
    if (!(m.drive > 0.0f)) m.drive = 0.0f;
    else if (m.drive > 100.0f) m.drive = 100.0f;
    m.res = m.res == 96 ? 96 : 960;
    return m;
}

}  // namespace mk2
