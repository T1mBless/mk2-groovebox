// Filtro de estado variable TPT (Simper / Zavalishin) de 12 dB/oct: LP, HP y BP.
// Solo cabecera, sin reservas ni estado global: seguro en el hilo de audio.
//
//   coeficientes: g = tan(pi*fc/sr), k = 1/Q, a1 = 1/(1+g(g+k)), a2 = g*a1, a3 = g*a2
//   por muestra:  v3 = x - s2; v1 = a1*s1 + a2*v3; v2 = s2 + a2*s1 + a3*v3;
//                 s1 = 2*v1 - s1; s2 = 2*v2 - s2
//   salidas:      LP = v2, BP = k*v1 (pico a ganancia 1), HP = x - k*v1 - v2
// Es incondicionalmente estable para g > 0 y k > 0 (aqui k >= 1/12).
#pragma once

#include <cmath>
#include <cstdint>

namespace mk2 {

enum class FilterType : uint8_t { Off = 0, LP = 1, HP = 2, BP = 3 };

constexpr float kFilterMinHz = 20.0f;
constexpr float kFilterMaxHz = 20000.0f;

// reso 0..1 -> Q de 0,5 a 12 (exponencial: 0,5 * 24^reso).
inline float resoToQ(float reso) {
    const float r = reso < 0.0f ? 0.0f : (reso > 1.0f ? 1.0f : reso);
    return 0.5f * std::pow(24.0f, r);
}

struct SvfCoef {
    float a1 = 1.0f, a2 = 0.0f, a3 = 0.0f, k = 2.0f;
};

struct SvfState {
    float s1 = 0.0f, s2 = 0.0f;
};

inline SvfCoef svfCoef(float hz, float q, double sampleRate) {
    double fmax = 0.45 * sampleRate;
    if (fmax > static_cast<double>(kFilterMaxHz)) fmax = static_cast<double>(kFilterMaxHz);
    double fc = static_cast<double>(hz);
    if (!(fc >= static_cast<double>(kFilterMinHz))) fc = static_cast<double>(kFilterMinHz);  // incluye NaN
    if (fc > fmax) fc = fmax;
    const double g = std::tan(3.14159265358979323846 * fc / sampleRate);
    const double kk = 1.0 / static_cast<double>(q < 0.1f ? 0.1f : q);
    const double a1 = 1.0 / (1.0 + g * (g + kk));
    SvfCoef c;
    c.a1 = static_cast<float>(a1);
    c.a2 = static_cast<float>(g * a1);
    c.a3 = static_cast<float>(g * g * a1);
    c.k = static_cast<float>(kk);
    return c;
}

inline float svfTick(SvfState& s, const SvfCoef& c, FilterType t, float x) {
    const float v3 = x - s.s2;
    const float v1 = c.a1 * s.s1 + c.a2 * v3;
    const float v2 = s.s2 + c.a2 * s.s1 + c.a3 * v3;
    s.s1 = 2.0f * v1 - s.s1;
    s.s2 = 2.0f * v2 - s.s2;
    // Evita denormales cuando la entrada se queda en silencio.
    if (std::fabs(s.s1) < 1e-20f) s.s1 = 0.0f;
    if (std::fabs(s.s2) < 1e-20f) s.s2 = 0.0f;
    switch (t) {
        case FilterType::LP: return v2;
        case FilterType::BP: return c.k * v1;
        case FilterType::HP: return x - c.k * v1 - v2;
        default: return x;
    }
}

}  // namespace mk2
