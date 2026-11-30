// Conversion de formatos de captura a float32 intercalado (portable, sin dependencias de
// plataforma, sin reservas de memoria: apta para el hilo de audio). Little-endian.
//
// Escalado: entero con signo / 2^(bits-1). Asi -fondo de escala = -1.0 exacto y +maximo queda
// justo por debajo de 1.0 (I16: 32767/32768). I16 e I24 son exactos en float32; I32 se redondea
// al float mas cercano (INT32_MAX da 1.0, nunca mas). El float de entrada pasa tal cual.
//
// Canales (srcCh -> dstCh, dstCh 1 o 2):
//   1 -> 1 copia; 1 -> 2 duplica; 2 -> 1 media (L+R)/2; 2 -> 2 copia;
//   N>2 -> 2 toma los canales 0 y 1; N>2 -> 1 media de los canales 0 y 1.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace mk2::audio::inconv {

enum class SampleFormat { F32, I16, I24, I32 };  // I24 = empaquetado en 3 bytes

inline int bytesPerSample(SampleFormat f) {
    switch (f) {
        case SampleFormat::F32: return 4;
        case SampleFormat::I16: return 2;
        case SampleFormat::I24: return 3;
        case SampleFormat::I32: return 4;
    }
    return 0;
}

inline float i16ToFloat(std::int16_t s) { return static_cast<float>(s) * (1.0f / 32768.0f); }
// 's' con signo ya extendido, rango [-8388608, 8388607]
inline float i24ToFloat(std::int32_t s) { return static_cast<float>(s) * (1.0f / 8388608.0f); }
inline float i32ToFloat(std::int32_t s) {
    return static_cast<float>(static_cast<double>(s) * (1.0 / 2147483648.0));
}

// Lee 3 bytes little-endian con extension de signo.
inline std::int32_t readI24(const std::uint8_t* p) {
    const std::uint32_t v = static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
                            (static_cast<std::uint32_t>(p[2]) << 16);
    return static_cast<std::int32_t>(v ^ 0x800000u) - 0x800000;
}

namespace detail {

struct RdF32 {
    static constexpr int kBytes = 4;
    float operator()(const std::uint8_t* p) const {
        float v;
        std::memcpy(&v, p, 4);
        return v;
    }
};
struct RdI16 {
    static constexpr int kBytes = 2;
    float operator()(const std::uint8_t* p) const {
        std::int16_t v;
        std::memcpy(&v, p, 2);
        return i16ToFloat(v);
    }
};
struct RdI24 {
    static constexpr int kBytes = 3;
    float operator()(const std::uint8_t* p) const { return i24ToFloat(readI24(p)); }
};
struct RdI32 {
    static constexpr int kBytes = 4;
    float operator()(const std::uint8_t* p) const {
        std::int32_t v;
        std::memcpy(&v, p, 4);
        return i32ToFloat(v);
    }
};

template <class Rd>
inline void run(const std::uint8_t* src, int srcCh, int frames, float* dst, int dstCh) {
    const Rd rd;
    const std::size_t stride = static_cast<std::size_t>(srcCh) * Rd::kBytes;
    for (int i = 0; i < frames; ++i) {
        const std::uint8_t* f = src + static_cast<std::size_t>(i) * stride;
        const float a = rd(f);
        const float b = srcCh >= 2 ? rd(f + Rd::kBytes) : a;
        if (dstCh == 1) {
            dst[i] = srcCh == 1 ? a : 0.5f * (a + b);
        } else {
            dst[2 * i] = a;
            dst[2 * i + 1] = b;
        }
    }
}

}  // namespace detail

// Convierte 'frames' frames intercalados de 'srcCh' canales y formato 'fmt' a float32
// intercalado de 'dstCh' (1 o 2) canales. Devuelve false (sin escribir) si los parametros
// no son validos. 'src' no necesita alineacion.
inline bool convertInterleaved(const void* src, SampleFormat fmt, int srcCh, int frames, float* dst, int dstCh) {
    if (!src || !dst || srcCh < 1 || frames < 0 || (dstCh != 1 && dstCh != 2)) return false;
    const auto* s = static_cast<const std::uint8_t*>(src);
    if (fmt == SampleFormat::F32 && srcCh == dstCh) {  // camino directo
        std::memcpy(dst, s, static_cast<std::size_t>(frames) * static_cast<std::size_t>(dstCh) * sizeof(float));
        return true;
    }
    switch (fmt) {
        case SampleFormat::F32: detail::run<detail::RdF32>(s, srcCh, frames, dst, dstCh); return true;
        case SampleFormat::I16: detail::run<detail::RdI16>(s, srcCh, frames, dst, dstCh); return true;
        case SampleFormat::I24: detail::run<detail::RdI24>(s, srcCh, frames, dst, dstCh); return true;
        case SampleFormat::I32: detail::run<detail::RdI32>(s, srcCh, frames, dst, dstCh); return true;
    }
    return false;
}

}  // namespace mk2::audio::inconv
