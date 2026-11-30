// Carga una carpeta de .wav como kit de 16 pads.
#pragma once

#include <array>
#include <memory>
#include <string>
#include <vector>

#include "mk2/engine/sample.hpp"

namespace mk2 {

struct KitLoadResult {
    // Índice = posición del .wav en el orden alfabético de la carpeta (los 16 primeros).
    // Un archivo que falla deja su posición con nullptr y nombre vacío.
    std::array<std::shared_ptr<const Sample>, 16> samples;
    std::array<std::string, 16> names;
    std::vector<std::string> errors;  // un mensaje por archivo que falló ("archivo: motivo")
};

// Carga hasta 16 .wav de `dir` ordenados por nombre. `err` describe un fallo de la carpeta
// (no existe, no se puede listar); los errores por archivo van en result.errors.
KitLoadResult loadKitFolder(const std::string& dir, std::string& err);

}  // namespace mk2
