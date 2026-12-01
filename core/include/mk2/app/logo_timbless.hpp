// Logo "TIMBLESS" en pixel art propio (82x12, '#' = pixel encendido). Compartido por el LCD del MK2 (lcd_c.hpp) y la copia
// de la tablet: android/app/src/main/java/dev/mk2/groovebox/ui/components/TimblessLogo.kt. DEBEN MANTENERSE IGUALES (si
// cambias este patron, cambia tambien el de Kotlin; tests/test_groovebox.cpp comprueba dimensiones y que no este vacio).
#pragma once

#include <cstdint>
#include <utility>
#include <vector>

namespace mk2::app::logo {

constexpr int kW = 82;
constexpr int kH = 12;

// Una cadena por fila: '#' = pixel, '.' = vacio. Letras cursivas de trazo doble con una linea de subrayado.
inline constexpr const char* kRows[kH] = {
    "...##########..##..##........##..########...##........########...#######...#######",
    "..##########..##..###......###..##.....##..##........########..########..########.",
    "......##......##..####....####..##.....##..##........##........##........##.......",
    "......##......##..##.##..##.##..##.....##..##........##........##........##.......",
    ".....##......##..##..####..##..########...##........######.....######....######...",
    ".....##......##..##...##...##..########...##........######.....######....######...",
    ".....##......##..##........##..##.....##..##........##..............##........##..",
    "....##......##..##........##..##.....##..##........##..............##........##...",
    "....##......##..##........##..##.....##..########..########..########..########...",
    "....##......##..##........##..########...########..########..#######...#######....",
    "..................................................................................",
    "####..############################################################################"
};

inline bool on(int x, int y) { return x >= 0 && x < kW && y >= 0 && y < kH && kRows[y][x] == '#'; }

inline int litCount() {
    int n = 0;
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) n += on(x, y) ? 1 : 0;
    return n;
}

// Orden de aparicion pixel a pixel: rank[y * kW + x] = posicion (0..litCount()-1) del pixel; -1 si esta apagado.
// Barajado de Fisher-Yates con semilla fija (determinista).
inline const std::vector<int>& revealRank() {
    static const std::vector<int> rank = [] {
        std::vector<int> cells;
        for (int y = 0; y < kH; ++y)
            for (int x = 0; x < kW; ++x)
                if (on(x, y)) cells.push_back(y * kW + x);
        std::uint32_t s = 0x7131B1E5u;
        for (size_t i = cells.size(); i > 1; --i) {
            s = s * 1664525u + 1013904223u;
            std::swap(cells[i - 1], cells[(s >> 8) % i]);
        }
        std::vector<int> r(static_cast<size_t>(kW * kH), -1);
        for (size_t i = 0; i < cells.size(); ++i) r[static_cast<size_t>(cells[i])] = static_cast<int>(i);
        return r;
    }();
    return rank;
}

}  // namespace mk2::app::logo
