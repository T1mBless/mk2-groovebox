#include "mk2/engine/sample.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <new>

namespace mk2 {
namespace {

struct Bytes {
    const uint8_t* p;
    size_t n;
    // true si [off, off+len) cabe en el buffer (sin desbordar).
    bool has(size_t off, size_t len) const { return off <= n && len <= n - off; }
    // Las lecturas asumen has() comprobado antes.
    uint16_t u16(size_t o) const { return static_cast<uint16_t>(p[o] | (p[o + 1] << 8)); }
    uint32_t u32(size_t o) const {
        return static_cast<uint32_t>(p[o]) | (static_cast<uint32_t>(p[o + 1]) << 8) |
               (static_cast<uint32_t>(p[o + 2]) << 16) | (static_cast<uint32_t>(p[o + 3]) << 24);
    }
    bool tagIs(size_t o, const char* t) const { return std::memcmp(p + o, t, 4) == 0; }
};

std::string fourcc(const uint8_t* p) {
    std::string s;
    for (int i = 0; i < 4; ++i) s += (p[i] >= 32 && p[i] < 127) ? static_cast<char>(p[i]) : '?';
    return s;
}

using Conv = float (*)(const uint8_t*);

float conv8(const uint8_t* b) { return (static_cast<int>(b[0]) - 128) / 128.0f; }
float conv16(const uint8_t* b) {
    return static_cast<int16_t>(static_cast<uint16_t>(b[0] | (b[1] << 8))) / 32768.0f;
}
float conv24(const uint8_t* b) {
    int32_t v = static_cast<int32_t>((static_cast<uint32_t>(b[0]) << 8) |
                                     (static_cast<uint32_t>(b[1]) << 16) |
                                     (static_cast<uint32_t>(b[2]) << 24));
    return static_cast<float>(v >> 8) / 8388608.0f;
}
float conv32(const uint8_t* b) {
    const uint32_t u = static_cast<uint32_t>(b[0]) | (static_cast<uint32_t>(b[1]) << 8) |
                       (static_cast<uint32_t>(b[2]) << 16) | (static_cast<uint32_t>(b[3]) << 24);
    return static_cast<float>(static_cast<double>(static_cast<int32_t>(u)) / 2147483648.0);
}
float convF32(const uint8_t* b) {
    const uint32_t u = static_cast<uint32_t>(b[0]) | (static_cast<uint32_t>(b[1]) << 8) |
                       (static_cast<uint32_t>(b[2]) << 16) | (static_cast<uint32_t>(b[3]) << 24);
    float f;
    std::memcpy(&f, &u, 4);
    return std::isfinite(f) ? f : 0.0f;
}
float convF64(const uint8_t* b) {
    uint64_t u = 0;
    for (int i = 7; i >= 0; --i) u = (u << 8) | b[i];
    double d;
    std::memcpy(&d, &u, 8);
    return std::isfinite(d) ? static_cast<float>(d) : 0.0f;
}

}  // namespace

std::shared_ptr<const Sample> loadWavFromMemory(const uint8_t* bytes, size_t size,
                                                const std::string& name, std::string& err) {
    err.clear();
    if (!bytes || size < 12) {
        err = "archivo demasiado pequeño para ser un WAV";
        return nullptr;
    }
    const Bytes b{bytes, size};
    if (!b.tagIs(0, "RIFF")) {
        err = "falta la cabecera RIFF";
        return nullptr;
    }
    if (!b.tagIs(8, "WAVE")) {
        err = "el RIFF no es de tipo WAVE";
        return nullptr;
    }

    bool haveFmt = false, haveData = false;
    unsigned tag = 0, channels = 0, bits = 0;
    uint32_t rate = 0;
    size_t dataOff = 0, dataLen = 0;

    // Politica de chunks (WAV "del mundo real"):
    //   - Se recorren TODOS los chunks (tambien los posteriores a data) para leer smpl y acid; los desconocidos
    //     (bext, JUNK, PAD, LIST/INFO, iXML, cue...) se saltan, con su byte de relleno si el tamano es impar.
    //   - Un chunk que se sale del archivo ANTES de tener fmt y data es un error. Despues, se ignora y se termina.
    //   - data con tamano 0, 0xFFFFFFFF (escritura en streaming) o mayor que lo que queda (grabadoras que
    //     truncan): se usa hasta el final del archivo y se deja un aviso en Sample::warning. Antes se rechazaba.
    bool dataToEof = false;
    std::string warning;
    bool hasLoop = false;
    uint32_t loopStart = 0, loopEnd = 0;
    double acidBpm = 0.0;

    size_t off = 12;
    while (b.has(off, 8)) {
        const uint32_t csize = b.u32(off + 4);
        const size_t body = off + 8;
        const bool isData = b.tagIs(off, "data");
        if (isData && !haveData) {
            dataOff = body;
            if (csize == 0 || csize == 0xFFFFFFFFu || csize > size - body) {
                dataLen = size - body;
                dataToEof = true;
                warning = csize == 0xFFFFFFFFu || csize == 0
                              ? "tamano de data no declarado: se usa hasta el final del archivo"
                              : "data truncado: se carga lo que hay en el archivo";
            } else {
                dataLen = csize;
            }
            haveData = true;
            if (dataToEof) break;
            off = body + static_cast<size_t>(csize) + (csize & 1u);
            continue;
        }
        if (csize > size - body) {
            if (haveFmt && haveData) break;  // chunk final roto: no importa
            err = "el chunk '" + fourcc(bytes + off) +
                  "' excede el tamaño del archivo (truncado o tamaño falso)";
            return nullptr;
        }
        if (b.tagIs(off, "fmt ")) {
            if (!haveFmt) {  // un segundo fmt se ignora
                if (csize < 16) {
                    err = "chunk fmt demasiado corto";
                    return nullptr;
                }
                tag = b.u16(body);
                channels = b.u16(body + 2);
                rate = b.u32(body + 4);
                bits = b.u16(body + 14);
                if (tag == 0xFFFE) {
                    if (csize < 40 || b.u16(body + 16) < 22) {
                        err = "WAVE_FORMAT_EXTENSIBLE con fmt incompleto";
                        return nullptr;
                    }
                    static const uint8_t kGuidTail[14] = {0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80,
                                                          0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};
                    if (std::memcmp(bytes + body + 26, kGuidTail, 14) != 0) {
                        err = "subformat GUID extensible desconocido";
                        return nullptr;
                    }
                    tag = b.u16(body + 24);
                }
                haveFmt = true;
            }
        } else if (b.tagIs(off, "smpl")) {
            // 36 bytes de cabecera (numLoops en +28) y 24 por loop (start en +8, end en +12 del loop).
            if (csize >= 36 + 24 && b.u32(body + 28) >= 1 && !hasLoop) {
                const uint32_t ls = b.u32(body + 36 + 8), le = b.u32(body + 36 + 12);
                if (le > ls) {
                    hasLoop = true;
                    loopStart = ls;
                    loopEnd = le;
                }
            }
        } else if (b.tagIs(off, "acid")) {
            if (csize >= 24) {
                const uint32_t u = b.u32(body + 20);
                float f;
                std::memcpy(&f, &u, 4);
                if (std::isfinite(f) && f >= 20.0f && f <= 999.0f) acidBpm = static_cast<double>(f);
            }
        }
        // Siguiente chunk: tamaño + byte de relleno si es impar. size_t no desborda porque
        // csize <= size - body.
        off = body + static_cast<size_t>(csize) + (csize & 1u);
    }

    if (!haveFmt) {
        err = "falta el chunk fmt";
        return nullptr;
    }
    if (!haveData) {
        err = "falta el chunk data";
        return nullptr;
    }
    if (channels < 1 || channels > 256) {
        err = "número de canales no válido: " + std::to_string(channels);
        return nullptr;
    }
    if (rate < 1 || rate > 1536000) {
        err = "frecuencia de muestreo no válida: " + std::to_string(rate);
        return nullptr;
    }

    Conv conv = nullptr;
    if (tag == 1) {
        if (bits == 8) conv = conv8;
        else if (bits == 16) conv = conv16;
        else if (bits == 24) conv = conv24;
        else if (bits == 32) conv = conv32;
    } else if (tag == 3) {
        if (bits == 32) conv = convF32;
        else if (bits == 64) conv = convF64;
    } else {
        err = "formato WAV no soportado (tag " + std::to_string(tag) + ")";
        return nullptr;
    }
    if (!conv) {
        err = "profundidad de bits no soportada (" + std::to_string(bits) + ") para el formato " +
              std::to_string(tag);
        return nullptr;
    }

    const size_t bps = bits / 8;
    const size_t frameBytes = bps * channels;
    const size_t nFrames = dataLen / frameBytes;
    if (nFrames == 0) {
        err = "el chunk data no contiene ningún frame";
        return nullptr;
    }
    // dataOff + dataLen <= size está garantizado por la comprobación del chunk.
    const size_t outCh = channels >= 2 ? 2 : 1;

    auto s = std::make_shared<Sample>();
    try {
        s->data.resize(nFrames * outCh);
    } catch (const std::bad_alloc&) {
        err = "memoria insuficiente para el sample";
        return nullptr;
    }
    s->name = name;
    s->sampleRate = static_cast<int>(rate);
    s->channels = static_cast<int>(outCh);
    s->warning = warning;
    s->acidBpm = acidBpm;
    if (hasLoop && loopEnd <= nFrames) {  // loop de smpl valido dentro del sample
        s->hasLoop = true;
        s->loopStart = loopStart;
        s->loopEnd = loopEnd;
    }
    const uint8_t* src = bytes + dataOff;
    for (size_t f = 0; f < nFrames; ++f) {
        const uint8_t* fr = src + f * frameBytes;
        for (size_t c = 0; c < outCh; ++c) s->data[f * outCh + c] = conv(fr + c * bps);
    }
    return s;
}

std::shared_ptr<const Sample> loadWav(const std::string& path, std::string& err) {
    err.clear();
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        err = "no se pudo abrir '" + path + "'";
        return nullptr;
    }
    f.seekg(0, std::ios::end);
    const std::streamoff len = f.tellg();
    f.seekg(0, std::ios::beg);
    if (len < 0 || len > (static_cast<std::streamoff>(1) << 30)) {
        err = "tamaño de archivo no válido o demasiado grande";
        return nullptr;
    }
    std::vector<uint8_t> buf;
    try {
        buf.resize(static_cast<size_t>(len));
    } catch (const std::bad_alloc&) {
        err = "memoria insuficiente";
        return nullptr;
    }
    if (len > 0 && !f.read(reinterpret_cast<char*>(buf.data()), len)) {
        err = "error de lectura en '" + path + "'";
        return nullptr;
    }
    std::string stem = std::filesystem::path(path).stem().string();
    return loadWavFromMemory(buf.data(), buf.size(), stem, err);
}

bool writeWav16(const std::string& path, const Sample& s) {
    const size_t n = s.data.size();
    const uint32_t dataBytes = static_cast<uint32_t>(n * 2);
    std::vector<uint8_t> out;
    out.reserve(44 + n * 2);
    auto put32 = [&](uint32_t v) {
        for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(v >> (8 * i)));
    };
    auto put16 = [&](uint16_t v) {
        out.push_back(static_cast<uint8_t>(v));
        out.push_back(static_cast<uint8_t>(v >> 8));
    };
    auto tag = [&](const char* t) { out.insert(out.end(), t, t + 4); };
    const uint16_t ch = static_cast<uint16_t>(s.channels < 1 ? 1 : s.channels);
    tag("RIFF");
    put32(36 + dataBytes);
    tag("WAVE");
    tag("fmt ");
    put32(16);
    put16(1);
    put16(ch);
    put32(static_cast<uint32_t>(s.sampleRate));
    put32(static_cast<uint32_t>(s.sampleRate) * ch * 2);
    put16(static_cast<uint16_t>(ch * 2));
    put16(16);
    tag("data");
    put32(dataBytes);
    for (float v : s.data) {
        float c = std::min(1.0f, std::max(-1.0f, std::isfinite(v) ? v : 0.0f));
        put16(static_cast<uint16_t>(static_cast<int16_t>(std::lrint(c * 32767.0f))));
    }
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    f.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
    return static_cast<bool>(f);
}

std::vector<uint8_t> encodeWavFloat32(const Sample& s) {
    const size_t n = s.data.size();
    const uint16_t ch = static_cast<uint16_t>(s.channels < 1 ? 1 : (s.channels > 2 ? 2 : s.channels));
    const uint32_t dataBytes = static_cast<uint32_t>(n * 4);
    std::vector<uint8_t> out;
    out.reserve(44 + n * 4);
    auto put32 = [&](uint32_t v) {
        for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(v >> (8 * i)));
    };
    auto put16 = [&](uint16_t v) {
        out.push_back(static_cast<uint8_t>(v));
        out.push_back(static_cast<uint8_t>(v >> 8));
    };
    auto tag = [&](const char* t) { out.insert(out.end(), t, t + 4); };
    tag("RIFF");
    put32(36 + dataBytes);
    tag("WAVE");
    tag("fmt ");
    put32(16);
    put16(3);  // IEEE float
    put16(ch);
    put32(static_cast<uint32_t>(s.sampleRate));
    put32(static_cast<uint32_t>(s.sampleRate) * ch * 4);
    put16(static_cast<uint16_t>(ch * 4));
    put16(32);
    tag("data");
    put32(dataBytes);
    for (float v : s.data) {
        if (!std::isfinite(v)) v = 0.0f;
        uint32_t u;
        std::memcpy(&u, &v, 4);
        put32(u);
    }
    return out;
}

bool writeWavFloat32(const std::string& path, const Sample& s) {
    const std::vector<uint8_t> bytes = encodeWavFloat32(s);
    std::ofstream f(std::filesystem::u8path(path), std::ios::binary);
    if (!f) return false;
    f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    f.flush();
    return static_cast<bool>(f);
}

}  // namespace mk2
