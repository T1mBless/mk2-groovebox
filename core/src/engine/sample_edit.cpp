#include "mk2/engine/sample_edit.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace mk2 {
namespace {

inline float monoAt(const Sample& s, size_t f) {
    const float* d = s.data.data();
    return s.channels >= 2 ? 0.5f * (d[f * 2] + d[f * 2 + 1]) : d[f];
}

struct Cand {
    std::uint32_t pos;
    float strength;
};

}  // namespace

std::vector<std::uint32_t> chopEqual(std::uint32_t start, std::uint32_t end, int count) {
    std::vector<std::uint32_t> v;
    v.push_back(start);
    if (end <= start) return v;
    count = std::min(std::max(count, 1), 4096);
    const std::uint64_t len = static_cast<std::uint64_t>(end) - start;
    for (int i = 1; i < count; ++i) {
        const auto p = static_cast<std::uint32_t>(start + len * static_cast<std::uint64_t>(i) / static_cast<std::uint64_t>(count));
        if (p > v.back() && p < end) v.push_back(p);
    }
    return v;
}

std::vector<std::uint32_t> chopBpm(std::uint32_t start, std::uint32_t end, int rate, double bpm, int bars, int count) {
    std::vector<std::uint32_t> v;
    v.push_back(start);
    if (end <= start) return v;
    bars = std::min(std::max(bars, 1), 16);
    count = std::min(std::max(count, 1), 4096);
    const int steps = bars * 16;
    const double len = static_cast<double>(end - start);
    const double stepFrames = (bpm > 0.0 && rate > 0) ? static_cast<double>(rate) * 60.0 / bpm / 4.0 : len / steps;
    const int group = std::max(1, static_cast<int>(std::lround(static_cast<double>(steps) / count)));
    for (int i = group; i < steps; i += group) {
        const double p = static_cast<double>(start) + std::floor(static_cast<double>(i) * stepFrames + 0.5);
        if (p >= static_cast<double>(end)) break;
        const auto q = static_cast<std::uint32_t>(p);
        if (q > v.back()) v.push_back(q);
    }
    return v;
}

std::uint32_t nearestZeroCrossing(const Sample& s, std::uint32_t frame, std::uint32_t lo, std::uint32_t hi, int radius) {
    const size_t frames = s.frames();
    if (frames < 2) return frame;
    hi = static_cast<std::uint32_t>(std::min<size_t>(hi, frames - 1));
    if (hi <= lo) return frame;
    frame = std::min(std::max(frame, lo), hi);
    for (int d = 0; d <= radius; ++d) {
        for (int sgn = 0; sgn < 2; ++sgn) {
            if (d == 0 && sgn == 1) continue;
            const std::int64_t p = sgn == 0 ? static_cast<std::int64_t>(frame) - d : static_cast<std::int64_t>(frame) + d;
            if (p < static_cast<std::int64_t>(lo) || p + 1 > static_cast<std::int64_t>(hi)) continue;
            const float a = monoAt(s, static_cast<size_t>(p)), b = monoAt(s, static_cast<size_t>(p) + 1);
            if (a == 0.0f || (a < 0.0f) != (b < 0.0f) || b == 0.0f) {
                const std::int64_t q = std::fabs(a) <= std::fabs(b) ? p : p + 1;
                return static_cast<std::uint32_t>(q);
            }
        }
    }
    return frame;
}

std::vector<std::uint32_t> detectOnsets(const Sample& s, std::uint32_t start, std::uint32_t end, int sens, int maxOnsets,
                                        const std::function<bool()>& cancel) {
    std::vector<std::uint32_t> out;
    const size_t frames = s.frames();
    if (end > frames) end = static_cast<std::uint32_t>(frames);
    if (start >= end || s.sampleRate <= 0 || maxOnsets <= 0) return out;
    const int rate = s.sampleRate;
    const size_t minDist = static_cast<size_t>(std::max(1, rate * kMinSliceMs / 1000));
    const size_t n = static_cast<size_t>(end - start);
    if (n < 2 * minDist) return out;
    sens = std::min(std::max(sens, 0), 100);
    const double sn = sens / 100.0;
    const size_t hop = static_cast<size_t>(std::max(1, rate / 1000));
    const size_t nb = n / hop;
    if (nb < 24) return out;

    // 1) Energia por bloque de 1 ms de la senal mono con preenfasis y[n] = x[n] - 0.97 x[n-1]
    std::vector<float> b(nb);
    float prev = monoAt(s, start);
    for (size_t k = 0; k < nb; ++k) {
        if ((k & 4095) == 0 && cancel && cancel()) return {};
        double sum = 0.0;
        const size_t f0 = static_cast<size_t>(start) + k * hop;
        for (size_t i = 0; i < hop; ++i) {
            const float x = monoAt(s, f0 + i);
            const float y = x - 0.97f * prev;
            prev = x;
            sum += static_cast<double>(y) * y;
        }
        b[k] = static_cast<float>(sum / static_cast<double>(hop));
    }
    // 2) Ventana de 4 bloques hacia delante (4 ms) y nivel en dB relativo al maximo (piso a -50 dB)
    const size_t nw = nb - 3;
    std::vector<float> w(nw);
    float maxW = 0.0f;
    for (size_t k = 0; k < nw; ++k) {
        w[k] = 0.25f * (b[k] + b[k + 1] + b[k + 2] + b[k + 3]);
        maxW = std::max(maxW, w[k]);
    }
    if (!(maxW > 1e-12f)) return out;
    const double eps = static_cast<double>(maxW) * 1e-5;
    const double ref = 10.0 * std::log10(static_cast<double>(maxW) + eps);
    std::vector<float> L(nw);
    for (size_t k = 0; k < nw; ++k) L[k] = static_cast<float>(10.0 * std::log10(static_cast<double>(w[k]) + eps) - ref);
    b.clear();
    b.shrink_to_fit();
    // 3) Subida respecto al maximo de los 12 bloques anteriores
    std::vector<float> O(nw, 0.0f);
    for (size_t k = 1; k < nw; ++k) {
        float m = L[k - 1];
        for (size_t j = k >= 12 ? k - 12 : 0; j < k; ++j) m = std::max(m, L[j]);
        O[k] = std::max(0.0f, L[k] - m);
    }
    std::vector<double> pre(nw + 1, 0.0);
    for (size_t k = 0; k < nw; ++k) pre[k + 1] = pre[k] + O[k];
    // 4) Umbral adaptativo: suelo de subida + multiplo de la media local de la subida (+-200 ms)
    const double riseDb = 12.0 - 8.0 * sn;
    const double gateDb = -18.0 - 32.0 * sn;
    const double mult = 2.0 - 1.5 * sn;
    const size_t half = 200;
    std::vector<Cand> cands;
    for (size_t k = 1; k < nw; ++k) {
        if ((k & 8191) == 0 && cancel && cancel()) return {};
        const double o = O[k];
        if (o < riseDb) continue;
        const size_t a = k >= half ? k - half : 0, e = std::min(nw, k + half + 1);
        const double mean = (pre[e] - pre[a]) / static_cast<double>(e - a);
        if (o < riseDb + mult * mean) continue;
        bool isMax = true;
        for (size_t j = k >= 6 ? k - 6 : 0; j <= std::min(nw - 1, k + 6) && isMax; ++j)
            if (O[j] > O[k] || (O[j] == O[k] && j < k)) isMax = false;
        if (!isMax) continue;
        float pk = -100.0f;
        for (size_t j = k; j < std::min(nw, k + 11); ++j) pk = std::max(pk, L[j]);
        if (pk < gateDb) continue;
        // 5) Refinado en frames: primer frame que supera el 15 % del pico de los 10 ms siguientes al bloque de ataque
        const size_t blockA = static_cast<size_t>(start) + (k + 3) * hop;
        const size_t lo = k >= 1 ? static_cast<size_t>(start) + (k + 2) * hop : blockA;
        const size_t hiPk = std::min<size_t>(end, blockA + static_cast<size_t>(rate / 100) + 1);
        float peak = 0.0f;
        for (size_t f = blockA; f < hiPk; ++f) peak = std::max(peak, std::fabs(monoAt(s, f)));
        size_t pos = blockA;
        if (peak > 0.0f)
            for (size_t f = lo; f < hiPk; ++f)
                if (std::fabs(monoAt(s, f)) >= 0.15f * peak) {
                    pos = f;
                    break;
                }
        // 6) Cruce por cero mas cercano (+-2 ms) sin salir de la region
        const int zr = std::max(1, rate * kZeroCrossMs / 1000);
        const std::uint32_t zc = nearestZeroCrossing(s, static_cast<std::uint32_t>(pos), start + 1, end - 1, zr);
        cands.push_back({zc, static_cast<float>(o)});
    }
    // 7) Los mas fuertes primero, con distancia minima entre ellos y con los extremos
    std::stable_sort(cands.begin(), cands.end(), [](const Cand& x, const Cand& y) { return x.strength > y.strength; });
    for (const Cand& c : cands) {
        if (static_cast<int>(out.size()) >= maxOnsets) break;
        if (c.pos < start + minDist || c.pos + minDist > end) continue;
        bool ok = true;
        for (std::uint32_t q : out) {
            const size_t d = c.pos > q ? c.pos - q : q - c.pos;
            if (d < minDist) {
                ok = false;
                break;
            }
        }
        if (ok) out.push_back(c.pos);
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<std::uint32_t> chopTransients(const Sample& s, std::uint32_t start, std::uint32_t end, int count, int sens,
                                          const std::function<bool()>& cancel) {
    count = std::min(std::max(count, 1), kMaxSlices);
    std::vector<std::uint32_t> v;
    v.push_back(start);
    for (std::uint32_t p : detectOnsets(s, start, end, sens, count - 1, cancel)) v.push_back(p);
    return v;
}

std::uint32_t snapLiveHit(const Sample& s, std::uint32_t t, std::uint32_t lo, std::uint32_t hi, bool* onset) {
    if (onset) *onset = false;
    const size_t frames = s.frames();
    if (frames == 0 || s.sampleRate <= 0) return t;
    if (hi >= frames) hi = static_cast<std::uint32_t>(frames - 1);
    if (lo > hi) return t;
    t = std::min(std::max(t, lo), hi);
    const std::int64_t rate = s.sampleRate;
    const std::int64_t hop = std::max<std::int64_t>(1, rate / 1000);
    const std::int64_t w0 = std::max<std::int64_t>(lo, static_cast<std::int64_t>(t) - kLiveSnapBeforeMs * hop);
    const std::int64_t w1 = std::min<std::int64_t>(hi, static_cast<std::int64_t>(t) + kLiveSnapAfterMs * hop);
    const std::int64_t a0 = std::max<std::int64_t>(0, w0 - 16 * hop);  // contexto previo para la subida
    const std::int64_t endF = std::min<std::int64_t>(static_cast<std::int64_t>(frames), w1 + 4 * hop);
    const std::int64_t nbl = (endF - a0) / hop;
    std::uint32_t res = 0;
    bool found = false;
    if (nbl >= 8) {
        const size_t nb = static_cast<size_t>(nbl);
        std::vector<float> b(nb);
        float prev = monoAt(s, static_cast<size_t>(a0));
        for (size_t k = 0; k < nb; ++k) {
            double sum = 0.0;
            const size_t f0 = static_cast<size_t>(a0) + k * static_cast<size_t>(hop);
            for (std::int64_t i = 0; i < hop; ++i) {
                const float x = monoAt(s, f0 + static_cast<size_t>(i));
                const float y = x - 0.97f * prev;
                prev = x;
                sum += static_cast<double>(y) * y;
            }
            b[k] = static_cast<float>(sum / static_cast<double>(hop));
        }
        const size_t nw = nb - 3;
        std::vector<float> L(nw), W(nw);
        for (size_t k = 0; k < nw; ++k) {
            W[k] = 0.25f * (b[k] + b[k + 1] + b[k + 2] + b[k + 3]);
            L[k] = static_cast<float>(10.0 * std::log10(static_cast<double>(W[k]) + 1e-9));
        }
        float bestRise = kLiveSnapRiseDb;
        std::int64_t bestDist = 0;
        std::int64_t bestK = -1;
        for (size_t k = 1; k < nw; ++k) {
            const std::int64_t att = a0 + static_cast<std::int64_t>(k + 3) * hop;  // bloque de ataque de la ventana k
            if (att + hop <= w0 || att > w1) continue;
            if (W[k] < 1e-5f && (k + 3 >= nw || W[k + 3] < 1e-5f)) continue;  // sin nivel audible
            float m = L[k - 1];
            for (size_t j = k >= 12 ? k - 12 : 0; j < k; ++j) m = std::max(m, L[j]);
            const float rise = L[k] - m;
            const std::int64_t dist = std::llabs(att - static_cast<std::int64_t>(t));
            if (rise > bestRise || (rise == bestRise && bestK >= 0 && dist < bestDist)) {
                bestRise = rise;
                bestDist = dist;
                bestK = static_cast<std::int64_t>(k);
            }
        }
        if (bestK >= 0) {
            // Refinado: primer frame que supera el 15 % del pico en los ~14 ms desde el inicio de la ventana de ataque
            const std::int64_t fa = a0 + bestK * hop;
            const std::int64_t fb = std::min<std::int64_t>(static_cast<std::int64_t>(frames), fa + 14 * hop);
            float peak = 0.0f;
            for (std::int64_t f = fa; f < fb; ++f) peak = std::max(peak, std::fabs(monoAt(s, static_cast<size_t>(f))));
            std::int64_t pos = fa + 3 * hop;
            if (peak > 0.0f)
                for (std::int64_t f = fa; f < fb; ++f)
                    if (std::fabs(monoAt(s, static_cast<size_t>(f))) >= 0.15f * peak) {
                        pos = f;
                        break;
                    }
            // Cruce por cero ANTERIOR mas cercano (nunca despues del ataque)
            const std::int64_t zr = std::max<std::int64_t>(1, rate * kLiveZeroMs / 1000);
            std::int64_t out = pos;
            for (std::int64_t p = pos - 1; p >= pos - zr && p >= 0; --p) {
                const float x = monoAt(s, static_cast<size_t>(p)), y = monoAt(s, static_cast<size_t>(p) + 1);
                if (x == 0.0f || (x < 0.0f) != (y < 0.0f) || y == 0.0f) {
                    out = std::min(pos, std::fabs(x) <= std::fabs(y) ? p : p + 1);
                    break;
                }
            }
            res = static_cast<std::uint32_t>(std::min<std::int64_t>(std::max<std::int64_t>(out, lo), hi));
            found = true;
        }
    }
    if (onset) *onset = found;
    if (found) return res;
    return nearestZeroCrossing(s, t, lo, hi, static_cast<int>(std::max<std::int64_t>(1, rate * kLiveZeroMs / 1000)));
}

std::shared_ptr<Sample> extractFrames(const Sample& s, std::uint32_t from, std::uint32_t to) {
    const size_t frames = s.frames();
    if (to > frames) to = static_cast<std::uint32_t>(frames);
    if (from >= to || s.channels <= 0) return nullptr;
    auto o = std::make_shared<Sample>();
    o->name = s.name;
    o->sampleRate = s.sampleRate;
    o->channels = s.channels;
    const size_t ch = static_cast<size_t>(s.channels);
    o->data.assign(s.data.begin() + static_cast<std::ptrdiff_t>(from * ch), s.data.begin() + static_cast<std::ptrdiff_t>(to * ch));
    return o;
}

bool peaksRange(const Sample& s, std::int64_t from, std::int64_t to, int buckets, std::vector<float>& out) {
    out.clear();
    const std::int64_t frames = static_cast<std::int64_t>(s.frames());
    from = std::max<std::int64_t>(from, 0);
    to = std::min(to, frames);
    if (buckets <= 0 || to <= from || s.channels <= 0) return false;
    buckets = std::min(buckets, 8192);
    const size_t nb = static_cast<size_t>(buckets);
    const size_t ch = static_cast<size_t>(s.channels);
    const std::uint64_t len = static_cast<std::uint64_t>(to - from);
    const float* d = s.data.data();
    out.assign(nb, 0.0f);
    for (size_t k = 0; k < nb; ++k) {
        const std::uint64_t a = static_cast<std::uint64_t>(from) + k * len / nb;
        const std::uint64_t e = std::min<std::uint64_t>(static_cast<std::uint64_t>(to), std::max(a + 1, static_cast<std::uint64_t>(from) + (k + 1) * len / nb));
        float pk = 0.0f;
        if (ch >= 2) {
            for (std::uint64_t f = a; f < e; ++f) pk = std::max(pk, std::fabs(0.5f * (d[f * ch] + d[f * ch + 1])));
        } else {
            for (std::uint64_t f = a; f < e; ++f) pk = std::max(pk, std::fabs(d[f]));
        }
        out[k] = std::min(pk, 1.0f);
    }
    return true;
}

}  // namespace mk2
