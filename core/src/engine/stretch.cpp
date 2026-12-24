#include "mk2/engine/stretch.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include "mk2/engine/sample_edit.hpp"
#include "mk2/engine/sequence.hpp"

namespace mk2 {
namespace {

constexpr double kPi = 3.14159265358979323846;

// Ventanas y margen de busqueda (ms): BEATS corto para no emborronar, SMOOTH largo para material sostenido.
constexpr double kBeatsWinMs = 30.0, kBeatsSearchMs = 12.0;
constexpr double kSmoothWinMs = 90.0, kSmoothSearchMs = 25.0;
constexpr double kAttackMs = 40.0;  // BEATS: tramo del ataque que se copia tal cual
constexpr double kPreMs = 2.0;      // margen antes del ataque detectado
constexpr double kJoinMs = 3.0;     // fundido hacia el siguiente ataque

struct Wsola {
    const float* in = nullptr;  // region de origen (intercalada)
    float* out = nullptr;
    int ch = 1;
    std::int64_t win = 0, search = 0;
    const std::function<bool()>* cancel = nullptr;

    // Parecido normalizado entre in[cand..] e in[ref..] (suma de los dos canales: la MISMA alineacion para L y R).
    double score(std::int64_t cand, std::int64_t ref, std::int64_t len, std::int64_t dec) const {
        double xy = 0.0, yy = 0.0;
        for (std::int64_t i = 0; i < len; i += dec)
            for (int c = 0; c < ch; ++c) {
                const double y = in[(cand + i) * ch + c];
                xy += y * in[(ref + i) * ch + c];
                yy += y * y;
            }
        return xy / std::sqrt(yy + 1e-9);
    }

    // Estira in[ia, ib) sobre out[oa, ob) (out a cero). El primer grano arranca en ia con peso 1: continua lo que haya antes.
    bool run(std::int64_t ia, std::int64_t ib, std::int64_t oa, std::int64_t ob) const {
        const std::int64_t inLen = ib - ia, outLen = ob - oa;
        if (inLen <= 0 || outLen <= 0) return true;
        const double q = static_cast<double>(inLen) / static_cast<double>(outLen);
        const std::int64_t w = std::min(win, inLen) & ~std::int64_t{1};
        if (w < 8) {  // tramo minimo: remuestreo al vecino
            for (std::int64_t i = 0; i < outLen; ++i) {
                const std::int64_t s = ia + std::min(inLen - 1, static_cast<std::int64_t>(static_cast<double>(i) * q));
                for (int c = 0; c < ch; ++c) out[(oa + i) * ch + c] = in[s * ch + c];
            }
            return true;
        }
        const std::int64_t hop = w / 2, maxPos = ib - w;
        std::vector<float> hann(static_cast<size_t>(w));  // periodica: h[i] + h[i + hop] = 1
        for (std::int64_t i = 0; i < w; ++i)
            hann[static_cast<size_t>(i)] = static_cast<float>(0.5 - 0.5 * std::cos(2.0 * kPi * static_cast<double>(i) / static_cast<double>(w)));
        std::int64_t prev = ia;
        for (std::int64_t k = 0, o = 0; o < outLen; ++k, o += hop) {
            if ((k & 15) == 0 && *cancel && (*cancel)()) return false;
            std::int64_t pos = ia;
            if (k > 0) {
                const std::int64_t natural = prev + hop;  // continuacion natural del grano anterior
                const std::int64_t ideal = std::min(std::max(ia + static_cast<std::int64_t>(std::llround(static_cast<double>(o) * q)), ia), maxPos);
                const std::int64_t lo = std::max(ia, ideal - search), hi = std::min(maxPos, ideal + search);
                pos = ideal;
                // Busqueda gruesa (1 de cada 4 candidatos y muestras) y ajuste fino alrededor del mejor.
                const std::int64_t dec = hop >= 64 ? 4 : 1;
                double best = score(ideal, natural, hop, dec);
                for (std::int64_t c = lo; c <= hi; c += 4) {
                    const double s = score(c, natural, hop, dec);
                    if (s > best) best = s, pos = c;
                }
                const std::int64_t mid = pos;
                best = score(mid, natural, hop, 1);
                const auto tryAt = [&](std::int64_t c) {
                    if (c < lo || c > hi) return;
                    const double s = score(c, natural, hop, 1);
                    if (s > best) best = s, pos = c;
                };
                for (std::int64_t d = 1; d <= 3; ++d) {
                    tryAt(mid - d);
                    tryAt(mid + d);
                }
                if (natural >= lo && natural <= hi) tryAt(natural);
            }
            const std::int64_t n = std::min(w, outLen - o);
            for (std::int64_t i = 0; i < n; ++i) {
                const float g = (k == 0 && i < hop) ? 1.0f : hann[static_cast<size_t>(i)];
                for (int c = 0; c < ch; ++c) out[(oa + o + i) * ch + c] += g * in[(pos + i) * ch + c];
            }
            prev = pos;
        }
        return true;
    }
};

bool renderBeats(const Wsola& ws, const Sample& src, std::uint32_t start, std::uint32_t end, std::int64_t m, double ratio) {
    const std::int64_t n = static_cast<std::int64_t>(end - start);
    const double sr = static_cast<double>(src.sampleRate);
    const std::int64_t pre = static_cast<std::int64_t>(kPreMs * 0.001 * sr), attack = static_cast<std::int64_t>(kAttackMs * 0.001 * sr),
                       join = static_cast<std::int64_t>(kJoinMs * 0.001 * sr);
    // Anclas (entrada, salida): el ataque de salida cae en la posicion proporcional exacta.
    std::vector<std::int64_t> a(1, 0), b(1, 0);
    for (std::uint32_t o : detectOnsets(src, start, end, 50, 1024, *ws.cancel)) {
        const std::int64_t rel = static_cast<std::int64_t>(o - start);
        const std::int64_t ia = rel - pre;
        const std::int64_t ob = static_cast<std::int64_t>(std::llround(static_cast<double>(rel) * ratio)) - pre;
        if (ia > a.back() + 8 && ia < n && ob > b.back() + 8 && ob < m) {
            a.push_back(ia);
            b.push_back(ob);
        }
    }
    a.push_back(n);
    b.push_back(m);
    const int ch = ws.ch;
    for (size_t s = 0; s + 1 < a.size(); ++s) {
        const std::int64_t aa = a[s], ab = a[s + 1], ba = b[s], bb = b[s + 1];
        const std::int64_t inLen = ab - aa, outLen = bb - ba;
        std::int64_t head = std::min(attack, std::min(inLen, outLen));
        if (outLen > inLen) head = std::min(head, inLen / 2);  // al estirar, el cuerpo necesita material
        for (std::int64_t i = 0; i < head * ch; ++i) ws.out[ba * ch + i] = ws.in[aa * ch + i];
        if (!ws.run(aa + head, ab, ba + head, bb)) return false;
        const std::int64_t x = std::min(join, std::min(outLen / 2, inLen));
        for (std::int64_t i = 0; i < x; ++i) {
            const float g = static_cast<float>(i + 1) / static_cast<float>(x);
            for (int c = 0; c < ch; ++c) {
                float& y = ws.out[(bb - x + i) * ch + c];
                y += (ws.in[(ab - x + i) * ch + c] - y) * g;
            }
        }
    }
    return true;
}

}  // namespace

int stretchLenIndex(float bars) {
    if (!(bars > 0.0f)) return 2;  // 1 compas
    int best = 0;
    double bd = 1e30;
    for (int i = 0; i < kStretchLenCount; ++i) {
        const double d = std::fabs(std::log(static_cast<double>(bars) / static_cast<double>(kStretchLens[i])));
        if (d < bd) bd = d, best = i;
    }
    return best;
}
float stretchSnapBars(float bars) { return kStretchLens[stretchLenIndex(bars)]; }

double stretchTargetSeconds(float bars, double bpm) {
    return bpm > 0.0 ? static_cast<double>(bars) * static_cast<double>(kBeatsPerBar) * 60.0 / bpm : 0.0;
}
double stretchRatio(std::size_t regionFrames, int sampleRate, float bars, double bpm) {
    if (regionFrames == 0 || sampleRate <= 0) return 0.0;
    return stretchTargetSeconds(bars, bpm) * static_cast<double>(sampleRate) / static_cast<double>(regionFrames);
}
StretchFit stretchCheck(StretchMode mode, std::size_t regionFrames, int sampleRate, float bars, double bpm) {
    const double r = stretchRatio(regionFrames, sampleRate, bars, bpm);
    if (!(r >= kStretchMinRatio - 1e-9 && r <= kStretchMaxRatio + 1e-9)) return StretchFit::Range;
    if (mode != StretchMode::Tape && stretchTargetSeconds(bars, bpm) > kStretchMaxSeconds + 1e-9) return StretchFit::TooLong;
    return StretchFit::Ok;
}
float stretchDefaultBars(std::size_t regionFrames, int sampleRate, double bpm) {
    if (regionFrames == 0 || sampleRate <= 0 || !(bpm > 0.0)) return 1.0f;
    const double natural = static_cast<double>(regionFrames) / static_cast<double>(sampleRate);
    return stretchSnapBars(static_cast<float>(natural / stretchTargetSeconds(1.0f, bpm)));
}
bool stretchRegion(std::uint32_t padStart, std::uint32_t padEnd, std::size_t frames, std::uint32_t& start, std::uint32_t& end) {
    const std::size_t e = padEnd > 0 ? std::min<std::size_t>(padEnd, frames) : frames;
    if (padStart >= e) return false;
    start = padStart;
    end = static_cast<std::uint32_t>(std::min<std::size_t>(e, 0xFFFFFFFFu));
    return true;
}

std::shared_ptr<const StretchRender> stretchRender(const std::shared_ptr<const Sample>& src, std::uint32_t start,
                                                   std::uint32_t end, StretchMode mode, double dstFrames,
                                                   const std::function<bool()>& cancel) {
    if (!src || src->channels < 1 || src->channels > 2 || src->sampleRate <= 0) return nullptr;
    if (start >= end || end > src->frames() || !(dstFrames > 0.0) || dstFrames > 1e9) return nullptr;
    if (mode != StretchMode::Beats && mode != StretchMode::Smooth) return nullptr;
    const std::int64_t n = static_cast<std::int64_t>(end - start);
    const std::int64_t m = std::max<std::int64_t>(1, static_cast<std::int64_t>(std::ceil(dstFrames - 1e-6)));
    const int ch = src->channels;
    const double sr = static_cast<double>(src->sampleRate);

    auto r = std::make_shared<StretchRender>();
    r->src = src;
    r->start = start;
    r->end = end;
    r->length = dstFrames;
    r->audio.name = src->name;
    r->audio.sampleRate = src->sampleRate;
    r->audio.channels = ch;
    r->audio.data.assign(static_cast<size_t>(m * ch), 0.0f);

    const float* in = src->data.data() + static_cast<size_t>(start) * static_cast<size_t>(ch);
    if (std::fabs(dstFrames - static_cast<double>(n)) < 0.5) {  // razon 1: copia
        std::copy(in, in + static_cast<size_t>(std::min(n, m) * ch), r->audio.data.begin());
        return r;
    }
    const bool beats = mode == StretchMode::Beats;
    Wsola ws;
    ws.in = in;
    ws.out = r->audio.data.data();
    ws.ch = ch;
    ws.win = static_cast<std::int64_t>((beats ? kBeatsWinMs : kSmoothWinMs) * 0.001 * sr);
    ws.search = static_cast<std::int64_t>((beats ? kBeatsSearchMs : kSmoothSearchMs) * 0.001 * sr);
    ws.cancel = &cancel;
    const bool ok = beats ? renderBeats(ws, *src, start, end, m, dstFrames / static_cast<double>(n)) : ws.run(0, n, 0, m);
    if (!ok || (cancel && cancel())) return nullptr;
    return r;
}

}  // namespace mk2
