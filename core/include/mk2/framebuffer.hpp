// Framebuffer RGB888 de 160x80 con primitivas básicas y fuente bitmap 5x7 propia.
#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

#include "mk2/protocol.hpp"

namespace mk2 {

class Framebuffer {
public:
    static constexpr int kWidth = kLcdWidth;
    static constexpr int kHeight = kLcdHeight;

    Framebuffer();

    void clear(Rgb c = {0, 0, 0});
    void setPixel(int x, int y, Rgb c);  // fuera de rango: se ignora
    void fillRect(int x, int y, int w, int h, Rgb c);
    void drawRect(int x, int y, int w, int h, Rgb c);  // contorno de 1 px
    void hline(int x, int y, int len, Rgb c);
    void vline(int x, int y, int len, Rgb c);
    // ASCII 32..126 (otros caracteres se dibujan como '?'). Avance 6*scale, alto 7*scale.
    void drawText(int x, int y, std::string_view text, Rgb c, int scale = 1);
    static int textWidth(std::string_view text, int scale = 1);

    const std::uint8_t* data() const { return px_.data(); }

    // Reducción de color previa a la compresión (para trozos que no caben en el límite).
    enum class Reduction { None, Rgb444, Rgb332 };

    // SysEx completo del trozo `index` (0..5, orden de kLcdChunks). Vacío si no cabe en el
    // formato (cuerpo >= 16384) o el índice es inválido. No aplica kLcdMaxSysexSafe.
    std::vector<std::uint8_t> lcdChunkMessage(int index, Reduction r = Reduction::None) const;

    // 6 SysEx completos (F0..F7) en el orden de envío. Vacío si algún trozo no cabe.
    std::vector<std::vector<std::uint8_t>> toLcdMessages() const;

private:
    std::vector<std::uint8_t> px_;
};

}  // namespace mk2
