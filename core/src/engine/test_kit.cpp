#include "mk2/engine/test_kit.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace mk2 {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;

struct Rng {
    uint32_t s = 0x1234567u;
    double next() {  // -1..1
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        return (static_cast<double>(s) / 4294967295.0) * 2.0 - 1.0;
    }
};

using Buf = std::vector<double>;

Buf make(double seconds, int sr) {
    return Buf(static_cast<size_t>(seconds * sr), 0.0);
}

// Filtro de un polo: paso bajo con corte aproximado fc.
struct OnePole {
    double a = 0.0, z = 0.0;
    OnePole(double fc, int sr) : a(1.0 - std::exp(-kTwoPi * fc / sr)) {}
    double lp(double x) { return z += a * (x - z); }
    double hp(double x) { return x - lp(x); }
};

std::shared_ptr<const Sample> finish(const char* name, Buf b, int sr) {
    // Fade-in de 0,5 ms y fade-out de 4 ms para evitar clics; normaliza a -1 dBFS.
    const size_t n = b.size();
    const size_t fi = std::min<size_t>(n, static_cast<size_t>(0.0005 * sr));
    const size_t fo = std::min<size_t>(n, static_cast<size_t>(0.004 * sr));
    for (size_t i = 0; i < fi; ++i) b[i] *= static_cast<double>(i) / static_cast<double>(fi);
    for (size_t i = 0; i < fo; ++i) b[n - 1 - i] *= static_cast<double>(i) / static_cast<double>(fo);
    double peak = 0.0;
    for (double v : b) peak = std::max(peak, std::fabs(v));
    const double target = std::pow(10.0, -1.0 / 20.0);
    const double k = peak > 1e-12 ? target / peak : 0.0;
    auto s = std::make_shared<Sample>();
    s->name = name;
    s->sampleRate = sr;
    s->channels = 1;
    s->data.resize(n);
    for (size_t i = 0; i < n; ++i) s->data[i] = static_cast<float>(b[i] * k);
    return s;
}

// Seno con caída exponencial de pitch: f(t) = fEnd + (fStart - fEnd) * exp(-t/tauP).
Buf pitchSweep(double secs, int sr, double fStart, double fEnd, double tauP, double tauA) {
    Buf b = make(secs, sr);
    double ph = 0.0;
    for (size_t i = 0; i < b.size(); ++i) {
        const double t = static_cast<double>(i) / sr;
        const double f = fEnd + (fStart - fEnd) * std::exp(-t / tauP);
        ph += kTwoPi * f / sr;
        b[i] = std::sin(ph) * std::exp(-t / tauA);
    }
    return b;
}

Buf kick(int sr) {
    Buf b = pitchSweep(0.45, sr, 160.0, 45.0, 0.035, 0.14);
    for (size_t i = 0; i < std::min<size_t>(b.size(), static_cast<size_t>(0.003 * sr)); ++i)
        b[i] += 0.3 * std::sin(kTwoPi * 1500.0 * i / sr) * (1.0 - static_cast<double>(i) / (0.003 * sr));
    return b;
}

Buf snare(int sr) {
    Buf b = make(0.28, sr);
    Rng r;
    OnePole hp(1500.0, sr), lp(9000.0, sr);
    for (size_t i = 0; i < b.size(); ++i) {
        const double t = static_cast<double>(i) / sr;
        const double tone = std::sin(kTwoPi * 190.0 * t) * std::exp(-t / 0.05) * 0.6;
        const double nz = lp.lp(hp.hp(r.next())) * std::exp(-t / 0.07);
        b[i] = tone + nz;
    }
    return b;
}

Buf clap(int sr) {
    Buf b = make(0.3, sr);
    Rng r;
    OnePole hp(900.0, sr), lp(5000.0, sr);
    for (size_t i = 0; i < b.size(); ++i) {
        const double t = static_cast<double>(i) / sr;
        double env = std::exp(-t / 0.09) * 0.7;
        for (int k = 0; k < 3; ++k) {  // tres ráfagas cortas antes de la cola
            const double tk = t - 0.011 * k;
            if (tk >= 0.0 && tk < 0.009) env += std::exp(-tk / 0.003);
        }
        b[i] = lp.lp(hp.hp(r.next())) * env;
    }
    return b;
}

Buf rim(int sr) {
    Buf b = make(0.12, sr);
    Rng r;
    for (size_t i = 0; i < b.size(); ++i) {
        const double t = static_cast<double>(i) / sr;
        b[i] = (std::sin(kTwoPi * 1750.0 * t) * 0.6 + std::sin(kTwoPi * 480.0 * t) * 0.5) *
                   std::exp(-t / 0.012) +
               0.2 * r.next() * std::exp(-t / 0.002);
    }
    return b;
}

Buf hat(int sr, double secs, double tau) {
    Buf b = make(secs, sr);
    Rng r;
    OnePole hp1(6000.0, sr), hp2(6000.0, sr);
    for (size_t i = 0; i < b.size(); ++i) {
        const double t = static_cast<double>(i) / sr;
        // Ruido + seis ondas cuadradas inarmónicas (sonido metálico).
        double m = 0.0;
        static const double fr[6] = {2000.0, 3010.0, 4170.0, 5430.0, 6790.0, 8230.0};
        for (double f : fr) m += (std::sin(kTwoPi * f * t) > 0.0 ? 1.0 : -1.0);
        b[i] = hp2.hp(hp1.hp(0.6 * r.next() + 0.1 * m)) * std::exp(-t / tau);
    }
    return b;
}

Buf tom(int sr, double f0) {
    return pitchSweep(0.42, sr, f0 * 1.5, f0, 0.04, 0.16);
}

Buf cowbell(int sr) {
    Buf b = make(0.35, sr);
    OnePole lp(4500.0, sr);
    for (size_t i = 0; i < b.size(); ++i) {
        const double t = static_cast<double>(i) / sr;
        const double sq = (std::sin(kTwoPi * 540.0 * t) > 0.0 ? 1.0 : -1.0) +
                          (std::sin(kTwoPi * 810.0 * t) > 0.0 ? 1.0 : -1.0);
        b[i] = lp.lp(sq) * (0.6 * std::exp(-t / 0.015) + 0.4 * std::exp(-t / 0.12));
    }
    return b;
}

Buf shaker(int sr) {
    Buf b = make(0.16, sr);
    Rng r;
    OnePole hp(4000.0, sr), lp(11000.0, sr);
    for (size_t i = 0; i < b.size(); ++i) {
        const double x = static_cast<double>(i) / static_cast<double>(b.size());
        const double env = std::pow(std::sin(kPi * std::pow(x, 0.6)), 2.0);
        b[i] = lp.lp(hp.hp(r.next())) * env;
    }
    return b;
}

Buf bass(int sr, double f) {
    Buf b = make(0.6, sr);
    OnePole lp(900.0, sr);
    for (size_t i = 0; i < b.size(); ++i) {
        const double t = static_cast<double>(i) / sr;
        double saw = 0.0;
        for (int k = 1; k <= 12 && k * f < sr * 0.45; ++k)
            saw += std::sin(kTwoPi * f * k * t) / k;
        const double env = std::min(1.0, t / 0.004) * std::exp(-t / 0.35);
        b[i] = lp.lp(saw) * env;
    }
    return b;
}

}  // namespace

std::array<std::shared_ptr<const Sample>, 16> makeTestKit(int sampleRate) {
    const int sr = sampleRate > 0 ? sampleRate : 48000;
    std::array<std::shared_ptr<const Sample>, 16> k;
    k[0] = finish("kick", kick(sr), sr);
    k[1] = finish("snare", snare(sr), sr);
    k[2] = finish("clap", clap(sr), sr);
    k[3] = finish("rim", rim(sr), sr);
    k[4] = finish("hat_closed", hat(sr, 0.1, 0.02), sr);
    k[5] = finish("hat_open", hat(sr, 0.6, 0.18), sr);
    k[6] = finish("tom_hi", tom(sr, 220.0), sr);
    k[7] = finish("tom_mid", tom(sr, 150.0), sr);
    k[8] = finish("tom_lo", tom(sr, 100.0), sr);
    k[9] = finish("cowbell", cowbell(sr), sr);
    k[10] = finish("shaker", shaker(sr), sr);
    k[11] = finish("crash", hat(sr, 1.0, 0.35), sr);
    k[12] = finish("bass_C2", bass(sr, 65.41), sr);
    k[13] = finish("bass_Eb2", bass(sr, 77.78), sr);
    k[14] = finish("bass_F2", bass(sr, 87.31), sr);
    k[15] = finish("bass_G2", bass(sr, 98.00), sr);
    return k;
}

}  // namespace mk2
