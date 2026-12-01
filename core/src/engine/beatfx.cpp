#include "mk2/engine/beatfx.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace mk2 {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kPpqD = 960.0;
constexpr double kBarTicks = 3840.0;
constexpr double kTickEps = 2e-3;  // en muestras: tolerancia al decidir la rejilla (igual que el secuenciador)

struct Info {
    const char* id;
    const char* name;
};
constexpr Info kInfo[kBeatFxCount] = {
    {"off", "OFF"},       {"rep4", "RPT 1/4"},    {"rep8", "RPT 1/8"},   {"rep16", "RPT 1/16"},
    {"rep32", "RPT 1/32"}, {"rep16t", "RPT 16T"}, {"rev", "REVERSE"},    {"tstop", "TAPESTP"},
    {"half", "HALF"},     {"scr", "SCRATCH"},     {"gate8", "GATE 8"},   {"gate16", "GATE16"},
    {"chop", "CHOP"},     {"djflt", "DJ FILT"},   {"echo", "ECHOOUT"},   {"crush", "LO-FI"},
    {"looper", "LOOPER"},
};
constexpr int kPage1Pads = 16;
constexpr int kLenTicks[kLooperLenCount] = {240, 480, 960, 1920, 3840};
constexpr const char* kLenNames[kLooperLenCount] = {"1/16", "1/8", "1/4", "1/2", "BAR"};

// Suave por encima de 1 (asintota en 2): acota la realimentacion del echo.
inline float softLimit(float x) {
    const float a = std::fabs(x);
    if (a <= 1.0f) return x;
    const float u = a - 1.0f;
    const float y = 1.0f + u / (1.0f + u);
    return x < 0.0f ? -y : y;
}

inline int clampPad(int pad) { return pad < 0 ? 0 : (pad >= kPage1Pads ? kPage1Pads - 1 : pad); }

}  // namespace

const char* beatFxId(BeatFxId fx) {
    const int i = static_cast<int>(fx);
    return kInfo[i >= 0 && i < kBeatFxCount ? i : 0].id;
}

const char* beatFxName(BeatFxId fx) {
    const int i = static_cast<int>(fx);
    return kInfo[i >= 0 && i < kBeatFxCount ? i : 0].name;
}

BeatFxId beatFxForPad(int pad) {
    if (pad < 0 || pad >= kPage1Pads) return BeatFxId::Off;
    return static_cast<BeatFxId>(clampPad(pad));
}

BeatFxId beatFxForPad2(int pad) { return pad == 1 ? BeatFxId::Looper : BeatFxId::Off; }
bool beatFxPad2Used(int pad) { return pad == 0 || pad == 1; }
const char* beatFxLenName(int index) { return kLenNames[index < 0 ? 0 : (index >= kLooperLenCount ? kLooperLenCount - 1 : index)]; }
int beatFxLenTicks(int index) { return kLenTicks[index < 0 ? 0 : (index >= kLooperLenCount ? kLooperLenCount - 1 : index)]; }

double looperSpeed(float x) {
    const double t = !(x > 0.0f) ? 0.0 : (x > 1.0f ? 1.0 : static_cast<double>(x));
    if (t <= 0.24) return -2.0 + 2.0 * t / 0.24;
    if (t < 0.26) return 0.0;
    if (t <= 0.5) return (t - 0.26) / 0.24;
    return 1.0 + 2.0 * (t - 0.5);
}

BeatFx::BeatFx() = default;

void BeatFx::prepare(int sampleRate) {
    rate_ = sampleRate > 0 ? sampleRate : 48000;
    const size_t n = static_cast<size_t>(kHistorySeconds * rate_);
    if (n != n_) {
        n_ = n;
        hist_.assign(n_ * 2, 0.0f);
    }
    const size_t ne = static_cast<size_t>(2 * rate_);
    if (ne != ne_) {
        ne_ = ne;
        echo_.assign(ne_ * 2, 0.0f);
    }
    if (lb_[0].size() != n_ * 2) {
        lb_[0].assign(n_ * 2, 0.0f);
        lb_[1].assign(n_ * 2, 0.0f);
    }
    const double sr = static_cast<double>(rate_);
    envIn_ = static_cast<float>(1.0 / std::max(1.0, 0.005 * sr));
    envOut_ = envIn_;
    envOutEcho_ = static_cast<float>(1.0 / std::max(1.0, 0.050 * sr));
    gateStep_ = static_cast<float>(1.0 / std::max(1.0, 0.002 * sr));
    kCtl_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.005 * sr)));
    kRate_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.002 * sr)));
    kScr_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.003 * sr)));
    xf10_ = std::max(1, static_cast<int>(0.010 * sr));
    xL_ = std::max(1, static_cast<int>(0.003 * sr));
    kLv_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.020 * sr)));
    lagLimit_ = static_cast<double>(n_) - 4.0 - 2.0 * xf10_ - 64.0;
    reset();
}

void BeatFx::reset() {
    if (!hist_.empty()) std::fill(hist_.begin(), hist_.end(), 0.0f);
    if (!echo_.empty()) std::fill(echo_.begin(), echo_.end(), 0.0f);
    wc_ = static_cast<int64_t>(n_);
    w_ = 0;
    ew_ = 0;
    edly_ = 0.0;
    for (Voice& v : v_) v = Voice();
    want_ = BeatFxId::Off;
    wetTgt_ = wetCur_ = 1.0f;
    ctlX_ = 0.5f;
    ctlTouch_ = false;
    lenIdx_ = 2;
}

bool BeatFx::idle() const {
    for (const Voice& v : v_)
        if (v.used) return false;
    return true;
}

void BeatFx::setWet(float wet) { wetTgt_ = !(wet > 0.0f) ? 0.0f : (wet > 1.0f ? 1.0f : wet); }

void BeatFx::setCtl(float x, bool touching) {
    ctlX_ = !(x > 0.0f) ? 0.0f : (x > 1.0f ? 1.0f : x);
    ctlTouch_ = touching;
}

float BeatFx::ctlDefault(BeatFxId id) const {
    switch (id) {
        case BeatFxId::TapeStop: return 0.25f;  // 0,5 * 16^0,25 = 1 pulso
        case BeatFxId::Gate8:
        case BeatFxId::Gate16: return 1.0f;     // profundidad total
        case BeatFxId::DjFilter:
        case BeatFxId::Scratch: return 0.5f;
        case BeatFxId::EchoOut: return 0.6f / 0.85f;  // feedback 0,6
        case BeatFxId::Crush: return 1.0f;
        default: return 0.5f;
    }
}

void BeatFx::makeLeaving(Voice& v) {
    if (!v.used || v.leaving) return;
    if (v.fresh) {  // nunca llego a sonar
        v.used = false;
        return;
    }
    v.leaving = true;
    v.envStep = -(v.id == BeatFxId::EchoOut ? envOutEcho_ : envOut_);
}

void BeatFx::stop() {
    for (Voice& v : v_) makeLeaving(v);
    want_ = BeatFxId::Off;
}

void BeatFx::start(BeatFxId fx) { startVoice(fx); }

BeatFx::Voice* BeatFx::startVoice(BeatFxId fx) {
    if (fx == BeatFxId::Off || static_cast<int>(fx) >= kBeatFxCount || hist_.empty()) {
        stop();
        return nullptr;
    }
    bool echoAlive = false;
    for (Voice& v : v_) {
        if (v.used && v.id == BeatFxId::EchoOut && fx == BeatFxId::EchoOut) {  // un solo echo: el viejo se retira sin tocar el delay
            v.used = false;
            echoAlive = true;
            continue;
        }
        makeLeaving(v);
    }
    Voice* slot = nullptr;
    for (Voice& v : v_)
        if (!v.used) {
            slot = &v;
            break;
        }
    if (!slot) {  // todas ocupadas (cambios muy rapidos): se roba la mas apagada
        slot = &v_[0];
        for (Voice& v : v_)
            if (v.env < slot->env) slot = &v;
    }
    *slot = Voice();
    slot->used = true;
    slot->fresh = true;
    slot->id = fx;
    slot->envStep = envIn_;
    if (fx == BeatFxId::EchoOut && !echoAlive && !echo_.empty()) {
        std::fill(echo_.begin(), echo_.end(), 0.0f);
        ew_ = 0;
    }
    if (fx == BeatFxId::Looper) {  // banco de bucle que no use otra voz viva (la que se desvanece conserva el suyo)
        bool taken[2] = {false, false};
        for (const Voice& o : v_)
            if (&o != slot && o.used && o.id == BeatFxId::Looper) taken[o.lbuf & 1] = true;
        slot->lbuf = !taken[0] ? 0 : (!taken[1] ? 1 : 0);
    }
    want_ = fx;
    return slot;
}

void BeatFx::setLen(int index) {
    const int idx = index < 0 ? 0 : (index >= kLooperLenCount ? kLooperLenCount - 1 : index);
    if (idx == lenIdx_) return;
    lenIdx_ = idx;
    const Voice* cur = nullptr;
    for (const Voice& v : v_)
        if (v.used && !v.leaving && !v.fresh && v.id == BeatFxId::Looper) cur = &v;
    if (!cur) return;
    const Voice old = *cur;  // start() puede retirar o robar el slot
    Voice* s = startVoice(BeatFxId::Looper);
    if (!s) return;
    s->inherit = true;
    s->cs = old.cs;
    s->ctlUsed = old.ctlUsed;
    s->lv = old.lv;
}

// ---------------------------------------------------------------------------
// Historial
// ---------------------------------------------------------------------------
void BeatFx::writeOnly(const float* io, int frames) {
    size_t w = w_;
    size_t rem = static_cast<size_t>(frames);
    const float* src = io;
    while (rem > 0) {
        const size_t c = std::min(rem, n_ - w);
        std::memcpy(hist_.data() + 2 * w, src, c * 2 * sizeof(float));
        src += 2 * c;
        w += c;
        if (w == n_) w = 0;
        rem -= c;
    }
    w_ = w;
    wc_ += frames;
}

// Lectura Hermite (Catmull-Rom) en la posicion absoluta p. Se acota a lo ya escrito: nunca pasa de la ultima muestra menos
// 2 (el cuarto punto) ni de lo que el circular aun conserva.
void BeatFx::readH(double p, float& l, float& r) const {
    const double hi = static_cast<double>(wc_) - 3.0;
    const double lo = static_cast<double>(wc_ - static_cast<int64_t>(n_)) + 4.0;
    if (p > hi) p = hi;
    if (p < lo) p = lo;
    const double fl = std::floor(p);
    const int64_t i = static_cast<int64_t>(fl);
    const float f = static_cast<float>(p - fl);
    const int64_t n = static_cast<int64_t>(n_);
    const float* h = hist_.data();
    size_t i0 = static_cast<size_t>((i - 1) % n);
    size_t i1 = i0 + 1 >= n_ ? i0 + 1 - n_ : i0 + 1;
    if (f == 0.0f) {
        l = h[2 * i1];
        r = h[2 * i1 + 1];
        return;
    }
    size_t i2 = i1 + 1 >= n_ ? i1 + 1 - n_ : i1 + 1;
    size_t i3 = i2 + 1 >= n_ ? i2 + 1 - n_ : i2 + 1;
    for (int ch = 0; ch < 2; ++ch) {
        const float y0 = h[2 * i0 + static_cast<size_t>(ch)], y1 = h[2 * i1 + static_cast<size_t>(ch)];
        const float y2 = h[2 * i2 + static_cast<size_t>(ch)], y3 = h[2 * i3 + static_cast<size_t>(ch)];
        const float c1 = 0.5f * (y2 - y0);
        const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
        const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
        (ch == 0 ? l : r) = ((c3 * f + c2) * f + c1) * f + y1;
    }
}

void BeatFx::readHeads(const Voice& v, float& l, float& r) const {
    readH(v.posA, l, r);
    if (v.xfing) {
        float l2, r2;
        readH(v.posB, l2, r2);
        l += (l2 - l) * v.xf;
        r += (r2 - r) * v.xf;
    }
}

void BeatFx::stepHeads(Voice& v, double rate) const {
    v.posA += rate;
    if (v.xfing) {
        v.posB += rate;
        v.xf += v.xfStep;
        if (v.xf >= 1.0f) {
            v.posA = v.posB;
            v.xfing = false;
        }
    }
}

void BeatFx::jumpHeads(Voice& v, double to, int xfadeSamples) const {
    if (v.xfing) v.posA = v.posB;
    v.posB = to;
    v.xf = 0.0f;
    v.xfStep = 1.0f / static_cast<float>(std::max(1, xfadeSamples));
    v.xfing = true;
}

// Lectura del bucle del LOOPER en la fase p (0 <= p < L), Hermite de 4 puntos. El banco guarda las muestras q = -xL_-2 .. L+2 en
// los indices q + xL_ + 2. Costura: en los ultimos xL_ de la fase se mezcla (potencia constante) con q - L, las muestras que
// precedian al bucle; asi el final enlaza con el principio en cualquier direccion y velocidad.
void BeatFx::readLoop(const float* b, double p, int64_t L, float& l, float& r) const {
    auto at = [&](double q, float& ol, float& orr) {
        const double fl = std::floor(q);
        const int64_t j = static_cast<int64_t>(fl) + xL_ + 2;
        const float f = static_cast<float>(q - fl);
        const float* h = b + 2 * (j - 1);  // j - 1 .. j + 2
        if (f == 0.0f) {
            ol = h[2];
            orr = h[3];
            return;
        }
        for (int ch = 0; ch < 2; ++ch) {
            const float y0 = h[ch], y1 = h[2 + ch], y2 = h[4 + ch], y3 = h[6 + ch];
            const float c1 = 0.5f * (y2 - y0);
            const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
            const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
            (ch == 0 ? ol : orr) = ((c3 * f + c2) * f + c1) * f + y1;
        }
    };
    at(p, l, r);
    const double seam = static_cast<double>(L - xL_);
    if (p >= seam) {
        const float a = static_cast<float>((p - seam) / static_cast<double>(xL_));
        float l2, r2;
        at(p - static_cast<double>(L), l2, r2);
        const float ga = std::cos(a * 1.57079633f), gb = std::sin(a * 1.57079633f);  // potencia constante, sin picos de pendiente
        l = l * ga + l2 * gb;
        r = r * ga + r2 * gb;
    }
}

// ---------------------------------------------------------------------------
// Efectos
// ---------------------------------------------------------------------------
void BeatFx::initVoice(Voice& v, double tps) {
    v.fresh = false;
    v.n = 0;
    v.s0 = static_cast<double>(wc_ - 1);  // primera muestra del efecto = la que acaba de entrar
    if (!v.inherit) {
        v.ctlUsed = ctlTouch_;
        v.cs = v.ctlUsed ? ctlX_ : ctlDefault(v.id);
    }
    v.cnt = 0;
    const double spt = 1.0 / tps;
    switch (v.id) {
        case BeatFxId::Rep4:
        case BeatFxId::Rep8:
        case BeatFxId::Rep16:
        case BeatFxId::Rep32:
        case BeatFxId::Rep16T: {
            const double ticks = v.id == BeatFxId::Rep4 ? 960.0 : v.id == BeatFxId::Rep8 ? 480.0 : v.id == BeatFxId::Rep16 ? 240.0
                               : v.id == BeatFxId::Rep32 ? 120.0 : 160.0;
            v.len = std::max<int64_t>(16, std::llround(ticks * spt));
            v.len = std::min<int64_t>(v.len, static_cast<int64_t>(n_) - 16);
            v.k = 0;
            break;
        }
        case BeatFxId::Rev: v.posA = v.s0 - 1.0; break;
        case BeatFxId::TapeStop:
            v.posA = v.s0 - 2.0;
            v.rate = 1.0;
            break;
        case BeatFxId::Half: v.posA = v.s0 - 2.0; break;
        case BeatFxId::Scratch: {
            v.len = std::max<int64_t>(16, std::llround(480.0 * spt));
            v.posA = v.sp = v.s0 - 0.5 * static_cast<double>(v.len);  // fase 0 del baby scratch
            break;
        }
        case BeatFxId::Chop: {
            v.eS = std::max<int64_t>(16, std::llround(480.0 * spt));
            v.eS = std::min<int64_t>(v.eS, (static_cast<int64_t>(n_) - 64) / 8);
            v.chopBase = v.s0 - 8.0 * static_cast<double>(v.eS);
            v.rng = 0x9E3779B9u;  // semilla fija por activacion
            v.slotIdx = -1;       // la primera muestra abre una rebanada
            break;
        }
        case BeatFxId::EchoOut:
            v.dryG = 1.0f;
            v.dryStep = static_cast<float>(tps / kPpqD);
            edly_ = std::min(static_cast<double>(ne_) - 8.0, 360.0 * spt);
            break;
        case BeatFxId::Crush: v.ph = 1.0; break;
        case BeatFxId::Looper: {
            // Captura del bucle: las L muestras que acaban 2 antes de la ultima escrita, mas la pre-roll de la costura y 3 de
            // guarda a cada lado; copia a un banco propio porque el historial (8 s) se sobrescribe mientras el bucle suena.
            const int64_t X = xL_;
            int64_t L = std::llround(static_cast<double>(kLenTicks[lenIdx_]) * spt);
            L = std::max<int64_t>(4 * X, std::min<int64_t>(L, static_cast<int64_t>(n_) - X - 128));
            v.len = L;
            const int64_t M = L + X + 5;
            const int64_t first = static_cast<int64_t>(v.s0) - L - X - 4;  // indice absoluto de la primera muestra
            size_t src = static_cast<size_t>(first % static_cast<int64_t>(n_));
            float* dst = lb_[v.lbuf & 1].data();
            int64_t rem = M;
            while (rem > 0) {
                const size_t c = std::min(static_cast<size_t>(rem), n_ - src);
                std::memcpy(dst, hist_.data() + 2 * src, c * 2 * sizeof(float));
                dst += 2 * c;
                rem -= static_cast<int64_t>(c);
                src = 0;
            }
            v.lph = 0.0;
            if (!v.inherit) v.lv = looperSpeed(v.cs);
            break;
        }
        default: break;
    }
}

void BeatFx::voiceSample(Voice& v, float xl, float xr, double tick, double tps, float& yl, float& yr) {
    const double spt = 1.0 / tps;
    v.cs += ((v.ctlUsed ? ctlX_ : ctlDefault(v.id)) - v.cs) * kCtl_;
    if (ctlTouch_) v.ctlUsed = true;
    const double wc = static_cast<double>(wc_);
    switch (v.id) {
        case BeatFxId::Rep4:
        case BeatFxId::Rep8:
        case BeatFxId::Rep16:
        case BeatFxId::Rep32:
        case BeatFxId::Rep16T:
            readH(v.s0 - static_cast<double>(v.len) + static_cast<double>(v.k), yl, yr);
            if (++v.k >= v.len) v.k = 0;
            break;
        case BeatFxId::Rev:
            readHeads(v, yl, yr);
            stepHeads(v, -1.0);
            if (!v.xfing && wc - v.posA > lagLimit_) jumpHeads(v, wc - 3.0, xf10_);
            break;
        case BeatFxId::TapeStop: {
            const double dur = 0.5 * std::exp2(4.0 * static_cast<double>(v.cs)) * kPpqD * spt;  // muestras
            const double tgt = static_cast<double>(v.n) >= dur ? 0.0 : 1.0 - static_cast<double>(v.n) / dur;
            v.rate += (tgt - v.rate) * static_cast<double>(kRate_);
            if (static_cast<double>(v.n) > dur + 0.02 * rate_) {  // ya parado: silencio
                yl = yr = 0.0f;
                break;
            }
            readHeads(v, yl, yr);
            const float g = static_cast<float>(std::min(1.0, v.rate * 10.0));
            yl *= g;
            yr *= g;
            stepHeads(v, v.rate);
            if (!v.xfing && wc - v.posA > lagLimit_) jumpHeads(v, wc - 3.0, xf10_);
            break;
        }
        case BeatFxId::Half: {
            const int64_t bi = static_cast<int64_t>(std::floor(tick / kBarTicks));
            if (v.n == 0) {
                v.barIdx = bi;
            } else if (bi != v.barIdx) {  // cada compas vuelve al presente con un crossfade de 10 ms
                v.barIdx = bi;
                jumpHeads(v, wc - 3.0, xf10_);
            }
            readHeads(v, yl, yr);
            stepHeads(v, 0.5);
            if (!v.xfing && wc - v.posA > lagLimit_) jumpHeads(v, wc - 3.0, xf10_);
            break;
        }
        case BeatFxId::Scratch: {
            const double W = 0.5 * static_cast<double>(v.len);
            auto target = [&]() {
                if (ctlTouch_) return v.s0 + (2.0 * static_cast<double>(v.cs) - 1.0) * kPpqD * spt;  // +-1/4 alrededor del inicio
                const double ph = static_cast<double>(v.n % v.len) / static_cast<double>(v.len);
                return v.s0 - W * (1.0 + std::cos(2.0 * kPi * ph)) * 0.5;
            };
            double T = target();
            const double lo = wc - static_cast<double>(n_) + 4.0 + 64.0;
            if (T < lo) {  // el ancla se salio del historial: se reancla al presente con crossfade
                v.s0 = wc - 1.0;
                T = target();
                jumpHeads(v, T, xf10_);
                v.sp = T;
            }
            if (T > wc - 3.0) T = wc - 3.0;
            double d = (T - v.sp) * static_cast<double>(kScr_);
            d = std::max(-4.0, std::min(4.0, d));
            v.sp += d;
            readHeads(v, yl, yr);
            const float g = static_cast<float>(std::min(1.0, std::fabs(d) * 6.0));  // disco parado = silencio
            yl *= g;
            yr *= g;
            stepHeads(v, d);
            break;
        }
        case BeatFxId::Gate8:
        case BeatFxId::Gate16: {
            const double P = v.id == BeatFxId::Gate8 ? 480.0 : 240.0;
            const double ph = tick - std::floor(tick / P) * P;
            const float tgt = ph < 0.5 * P ? 1.0f : 1.0f - v.cs;
            if (v.gate < tgt) v.gate = std::min(tgt, v.gate + gateStep_);
            else v.gate = std::max(tgt, v.gate - gateStep_);
            yl = xl * v.gate;
            yr = xr * v.gate;
            break;
        }
        case BeatFxId::Chop: {
            const int64_t si = static_cast<int64_t>(std::floor(tick / 480.0));
            if (si != v.slotIdx) {
                v.slotIdx = si;
                v.rng = v.rng * 1664525u + 1013904223u;
                const int k = static_cast<int>((v.rng >> 24) & 7u);
                v.slicePos = v.chopBase + static_cast<double>(k) * static_cast<double>(v.eS);
                v.sliceN = 0;
            }
            readH(v.slicePos, yl, yr);
            const float fade = static_cast<float>(std::max(1.0, 0.002 * rate_));
            const float a = std::min(1.0f, static_cast<float>(v.sliceN) / fade);
            const float b = std::max(0.0f, std::min(1.0f, static_cast<float>(v.eS - v.sliceN) / fade));
            yl *= a * b;
            yr *= a * b;
            v.slicePos += 1.0;
            ++v.sliceN;
            break;
        }
        case BeatFxId::Looper: {
            v.lv += (looperSpeed(v.cs) - v.lv) * static_cast<double>(kLv_);
            readLoop(lb_[v.lbuf & 1].data(), v.lph, v.len, yl, yr);
            const float g = static_cast<float>(std::min(1.0, std::fabs(v.lv) * 8.0));  // parado = silencio, sin continua
            yl *= g;
            yr *= g;
            v.lph += v.lv;
            const double Ld = static_cast<double>(v.len);
            if (v.lph >= Ld) v.lph -= Ld;
            else if (v.lph < 0.0) v.lph += Ld;
            if (v.lph >= Ld || v.lph < 0.0) v.lph = 0.0;  // nunca por velocidades extremas
            break;
        }
        case BeatFxId::DjFilter: {
            if (v.cnt-- <= 0) {
                v.cnt = 15;
                const float u = (v.cs - 0.5f) * 2.0f;
                float hz;
                if (u <= 0.0f) {
                    v.ft = FilterType::LP;
                    hz = 20000.0f * std::pow(0.004f, -u);  // hasta 80 Hz
                } else {
                    v.ft = FilterType::HP;
                    hz = 20.0f * std::pow(300.0f, u);      // hasta 6 kHz
                }
                v.co = svfCoef(hz, 0.9f, static_cast<double>(rate_));
            }
            yl = svfTick(v.sv[0], v.co, v.ft, xl);
            yr = svfTick(v.sv[1], v.co, v.ft, xr);
            break;
        }
        case BeatFxId::EchoOut: {
            v.dryG = std::max(0.0f, v.dryG - v.dryStep);
            const float il = xl * v.dryG, ir = xr * v.dryG;
            const double tgt = std::min(static_cast<double>(ne_) - 8.0, 360.0 * spt);  // 1/8 con puntillo
            edly_ += (tgt - edly_) * 0.0008;
            double rp = static_cast<double>(ew_) - edly_;
            if (rp < 0.0) rp += static_cast<double>(ne_);
            const double fl = std::floor(rp);
            const float f = static_cast<float>(rp - fl);
            size_t a = static_cast<size_t>(fl);
            if (a >= ne_) a -= ne_;
            const size_t b = a + 1 >= ne_ ? 0 : a + 1;
            const float* e = echo_.data();
            const float tl = e[2 * a] + (e[2 * b] - e[2 * a]) * f;
            const float tr = e[2 * a + 1] + (e[2 * b + 1] - e[2 * a + 1]) * f;
            v.lp[0] += (tl - v.lp[0]) * 0.45f;  // amortiguacion de la realimentacion
            v.lp[1] += (tr - v.lp[1]) * 0.45f;
            const float fb = 0.85f * v.cs;
            echo_[2 * ew_] = softLimit(il + fb * v.lp[0]);
            echo_[2 * ew_ + 1] = softLimit(ir + fb * v.lp[1]);
            if (++ew_ >= ne_) ew_ = 0;
            yl = il + tl;
            yr = ir + tr;
            break;
        }
        case BeatFxId::Crush: {
            if (v.cnt-- <= 0) {
                v.cnt = 15;
                const float amt = v.cs;
                v.lev = std::exp2(6.0f + (1.0f - amt) * 10.0f - 1.0f);
                const double sr = static_cast<double>(rate_);
                v.phStep = (8000.0 + static_cast<double>(1.0f - amt) * (sr - 8000.0)) / sr;
            }
            v.ph += v.phStep;
            if (v.ph >= 1.0) {
                v.ph -= 1.0;
                const float cl = std::max(-1.5f, std::min(1.5f, xl)), cr = std::max(-1.5f, std::min(1.5f, xr));
                v.held[0] = std::nearbyint(cl * v.lev) / v.lev;
                v.held[1] = std::nearbyint(cr * v.lev) / v.lev;
            }
            yl = v.held[0];
            yr = v.held[1];
            break;
        }
        default:
            yl = xl;
            yr = xr;
            break;
    }
    ++v.n;
}

void BeatFx::process(float* io, int frames, const FxContext& ctx) {
    if (!io || frames <= 0 || hist_.empty()) return;
    if (idle()) {
        wetCur_ = wetTgt_;
        writeOnly(io, frames);
        return;
    }
    const double tps = ctx.ticksPerSample > 1e-9 ? ctx.ticksPerSample : 1e-9;
    const float wetStep = envIn_;
    for (int i = 0; i < frames; ++i) {
        const float xl = io[2 * i], xr = io[2 * i + 1];
        hist_[2 * w_] = xl;
        hist_[2 * w_ + 1] = xr;
        if (++w_ >= n_) w_ = 0;
        ++wc_;
        const double tick = ctx.tick + static_cast<double>(i) * tps + kTickEps * tps;

        if (wetCur_ < wetTgt_) wetCur_ = std::min(wetTgt_, wetCur_ + wetStep);
        else if (wetCur_ > wetTgt_) wetCur_ = std::max(wetTgt_, wetCur_ - wetStep);

        float sum = 0.0f;
        for (Voice& v : v_) {
            if (!v.used) continue;
            if (v.fresh) initVoice(v, tps);
            v.env += v.envStep;
            if (v.leaving) {
                if (v.env <= 0.0f) {
                    v.used = false;
                    continue;
                }
            } else if (v.env >= 1.0f) {
                v.env = 1.0f;
                v.envStep = 0.0f;
            }
            sum += v.env;
        }
        const float wet = sum > 1.0f ? wetCur_ / sum : wetCur_;
        float acc = 0.0f, ol = 0.0f, orr = 0.0f;
        for (Voice& v : v_) {
            if (!v.used) continue;
            float yl = 0.0f, yr = 0.0f;
            voiceSample(v, xl, xr, tick, tps, yl, yr);
            const float a = v.env * wet;
            acc += a;
            ol += a * yl;
            orr += a * yr;
        }
        io[2 * i] = xl * (1.0f - acc) + ol;
        io[2 * i + 1] = xr * (1.0f - acc) + orr;
    }
}

}  // namespace mk2
