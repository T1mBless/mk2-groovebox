// Codificador PNG mínimo y sin dependencias: RGB 8 bits.
// Compresión propia: Stored (sin comprimir) o Deflate (LZ77 + Huffman fijo, filtros por fila).
#pragma once

#include <cstdint>
#include <vector>

namespace mk2 {

enum class PngCompression { Stored, Deflate };

// rgb: filas de w*3 bytes separadas por strideBytes. Devuelve vacío si los parámetros son inválidos.
// Stored usa filtro 0 en todas las filas. Deflate elige por fila el filtro (None/Sub/Up/Average/
// Paeth) de menor suma de |valor como int8|; si Deflate no gana a Stored, emite bloques stored.
std::vector<std::uint8_t> encodePngRgb(int w, int h, const std::uint8_t* rgb, int strideBytes,
                                       PngCompression c = PngCompression::Deflate);

}  // namespace mk2
