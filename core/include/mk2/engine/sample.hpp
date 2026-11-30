// Sample en memoria (float intercalado) y carga/escritura de WAV.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace mk2 {

struct Sample {
    std::string name;
    int sampleRate = 44100;
    int channels = 1;          // 1 o 2
    std::vector<float> data;   // intercalado: L R L R ... (o mono)

    size_t frames() const { return channels > 0 ? data.size() / static_cast<size_t>(channels) : 0; }
};

// Carga un WAV (PCM 8/16/24/32, float 32/64, WAVE_FORMAT_EXTENSIBLE). Con más de 2 canales
// conserva los 2 primeros. Si el archivo no es válido devuelve nullptr y rellena `err`.
// Seguro ante archivos no confiables: toda lectura se comprueba contra el tamaño del buffer.
std::shared_ptr<const Sample> loadWav(const std::string& path, std::string& err);
std::shared_ptr<const Sample> loadWavFromMemory(const uint8_t* bytes, size_t size,
                                                const std::string& name, std::string& err);

// Escribe PCM 16 bits (utilidad para tests y depuración). Devuelve false si no pudo escribir.
bool writeWav16(const std::string& path, const Sample& s);

}  // namespace mk2
