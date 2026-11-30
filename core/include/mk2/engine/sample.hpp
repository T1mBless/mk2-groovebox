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
    // Metadatos que deja loadWav*/loadWavFromMemory (vacios en samples creados a mano).
    std::string warning;       // p. ej. data truncado o en streaming: se cargo hasta el final del archivo
    double acidBpm = 0.0;      // tempo del chunk 'acid' (0 = no hay)
    bool hasLoop = false;      // primer loop del chunk 'smpl' (en frames, end exclusivo/segun el archivo)
    uint32_t loopStart = 0, loopEnd = 0;

    size_t frames() const { return channels > 0 ? data.size() / static_cast<size_t>(channels) : 0; }
};

// Carga un WAV (PCM 8/16/24/32, float 32/64, WAVE_FORMAT_EXTENSIBLE). Con más de 2 canales
// conserva los 2 primeros. Si el archivo no es válido devuelve nullptr y rellena `err`.
// Seguro ante archivos no confiables: toda lectura se comprueba contra el tamaño del buffer.
// Tolera WAV de DAWs y grabadoras: chunks extra antes/despues de data (bext, JUNK, LIST, iXML, smpl, acid, cue),
// fmt de 16/18/40 bytes, data truncado o con tamano 0/0xFFFFFFFF (se usa hasta el final del archivo, con aviso
// en Sample::warning; hace falta al menos 1 frame). smpl (primer loop) y acid (tempo) se guardan en el Sample.
std::shared_ptr<const Sample> loadWav(const std::string& path, std::string& err);
std::shared_ptr<const Sample> loadWavFromMemory(const uint8_t* bytes, size_t size,
                                                const std::string& name, std::string& err);

// Escribe PCM 16 bits (utilidad para tests y depuración). Devuelve false si no pudo escribir.
bool writeWav16(const std::string& path, const Sample& s);

// WAV float de 32 bits (formato 3) completo en memoria / en disco. Sin perdida: loadWav/loadWavFromMemory
// devuelven exactamente los mismos floats (las muestras no finitas se guardan como 0). `path` va en UTF-8
// (en Windows se abre con la ruta ancha). Devuelve false si no pudo escribir.
std::vector<uint8_t> encodeWavFloat32(const Sample& s);
bool writeWavFloat32(const std::string& path, const Sample& s);

}  // namespace mk2
