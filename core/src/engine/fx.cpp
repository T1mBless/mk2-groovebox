#include "mk2/engine/fx.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace mk2 {
namespace {

inline float clamp01(float v) { return !(v > 0.0f) ? 0.0f : (v > 1.0f ? 1.0f : v); }  // NaN -> 0
inline float flush(float x) { return std::fabs(x) < 1e-20f ? 0.0f : x; }
inline uint32_t xorshift(uint32_t& s) {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}
// Uniforme en [-1, 1).
inline float rnd(uint32_t& s) { return static_cast<float>(xorshift(s) >> 8) * (1.0f / 8388608.0f) - 1.0f; }
// Seno aproximado y suave (C1) con fase 0..1 -> -1..1 (para LFO baratos de modulacion).
inline float softSine(float ph) {
    const float tri = 1.0f - 4.0f * std::fabs(ph - 0.5f);  // triangulo -1..1 (ph = 0.5 -> 1)
    return tri * (2.0f - std::fabs(tri));
}
// Limitador suave de la salida de cada efecto: identidad hasta +-1, tope en +-1,5 (derivada continua).
inline float softLimit(float x) {
    const float a = std::fabs(x);
    if (a <= 1.0f) return x;
    const float y = 1.0f + 0.5f * std::tanh((a - 1.0f) * 2.0f);
    return x < 0.0f ? -y : y;
}
// Lectura con interpolacion lineal a `d` muestras detras de la posicion de escritura `w` (d en [0, size-2]).
inline float readFrac(const float* b, int size, int w, float d) {
    float rp = static_cast<float>(w) - d;
    if (rp < 0.0f) rp += static_cast<float>(size);
    int i0 = static_cast<int>(rp);
    if (i0 >= size) i0 -= size;
    const float f = rp - static_cast<float>(i0);
    const int i1 = i0 + 1 == size ? 0 : i0 + 1;
    return b[i0] + (b[i1] - b[i0]) * f;
}
inline int stepIndex(float v, int n) {
    const int i = static_cast<int>(std::lround(static_cast<double>(clamp01(v)) * static_cast<double>(n - 1)));
    return i < 0 ? 0 : (i > n - 1 ? n - 1 : i);
}
inline float stepValue(int idx, int n) { return static_cast<float>(idx) / static_cast<float>(n - 1); }

// DELAY: duracion en negras de cada paso de TIME.
constexpr int kDelaySteps = 10;
const float kDelayBeats[kDelaySteps] = {0.125f, 1.0f / 6.0f, 0.25f, 1.0f / 3.0f, 0.5f, 0.75f, 1.0f, 1.5f, 2.0f, 4.0f};
const char* const kDelayLabels[kDelaySteps] = {"1/32", "1/16T", "1/16", "1/8T", "1/8", "1/8D", "1/4", "1/4D", "1/2", "1 BAR"};
constexpr float kDelayMaxSec = 3.0f;

// FILTER
constexpr int kFilterTypes = 3;
const char* const kFilterTypeLabels[kFilterTypes] = {"LP", "BP", "HP"};
constexpr int kLfoSteps = 8;
const char* const kLfoLabels[kLfoSteps] = {"OFF", "4 BAR", "2 BAR", "1 BAR", "1/2", "1/4", "1/8", "1/16"};
const float kLfoTicks[kLfoSteps] = {0.0f, 15360.0f, 7680.0f, 3840.0f, 1920.0f, 960.0f, 480.0f, 240.0f};
constexpr float kFilterQMax = 6.0f;  // Q 0,5..6 (el contrato decia 12: acotada para evitar ring)

// REVERB: longitudes base de las 8 lineas a 48 kHz (primos de 28 a 50 ms) y de los 2 difusores de entrada.
const int kRevBase[8] = {1327, 1481, 1613, 1789, 1931, 2053, 2243, 2377};
const int kApBase[2] = {211, 337};
const float kRevInSign[8] = {1, 1, -1, 1, -1, -1, 1, -1};
const float kRevOutL[8] = {1, -1, 1, 1, -1, 1, -1, -1};
const float kRevOutR[8] = {1, 1, -1, -1, 1, -1, -1, 1};

std::string fmt(const char* f, double a) {
    char b[48];
    std::snprintf(b, sizeof b, f, a);
    return b;
}
std::string pct(float v) { return fmt("%.0f%%", std::round(static_cast<double>(clamp01(v)) * 100.0)); }
std::string hzText(double hz) {
    if (hz >= 9950.0) return fmt("%.0fkHz", hz / 1000.0);
    if (hz >= 995.0) return fmt("%.1fkHz", hz / 1000.0);
    return fmt("%.0fHz", hz);
}
double cutHz(float v) { return 20.0 * std::pow(1000.0, static_cast<double>(clamp01(v))); }
double reverbSec(float v) { return 0.3 * std::pow(10.0 / 0.3, static_cast<double>(clamp01(v))); }

}  // namespace

// ---------------------------------------------------------------------------
// Tipos, nombres y textos
// ---------------------------------------------------------------------------
FxParams fxDefaults(FxType t) {
    FxParams f;
    f.type = t;
    f.mix = 1.0f;
    switch (t) {
        case FxType::Delay:
            f.p[0] = stepValue(4, kDelaySteps);  // 1/8
            f.p[1] = 0.40f;
            f.p[2] = 0.70f;
            f.p[3] = 0.50f;
            break;
        case FxType::Reverb:
            f.p[0] = 0.50f;  // ~1,7 s
            f.p[1] = 0.40f;
            f.p[2] = 0.10f;
            f.p[3] = 0.80f;
            break;
        case FxType::Filter:
            f.p[0] = 0.60f;
            f.p[1] = 0.25f;
            f.p[2] = 0.0f;  // LP
            f.p[3] = 0.0f;  // LFO OFF
            break;
        case FxType::Vinyl:
            f.p[0] = 0.30f;
            f.p[1] = 0.30f;
            f.p[2] = 0.20f;
            f.p[3] = 0.30f;
            break;
        case FxType::Comp:
            f.p[0] = 0.50f;
            f.p[1] = 0.40f;
            f.p[2] = 0.40f;
            f.p[3] = 0.20f;
            break;
        case FxType::Off: break;
    }
    return f;
}

const char* fxTypeId(FxType t) {
    switch (t) {
        case FxType::Delay: return "delay";
        case FxType::Reverb: return "reverb";
        case FxType::Filter: return "filter";
        case FxType::Vinyl: return "vinyl";
        case FxType::Comp: return "comp";
        case FxType::Off: break;
    }
    return "off";
}

bool fxTypeFromId(const std::string& id, FxType& out) {
    static const FxType all[] = {FxType::Off, FxType::Delay, FxType::Reverb, FxType::Filter, FxType::Vinyl, FxType::Comp};
    for (FxType t : all)
        if (id == fxTypeId(t)) {
            out = t;
            return true;
        }
    return false;
}

const char* fxTypeName(FxType t) {
    switch (t) {
        case FxType::Delay: return "DELAY";
        case FxType::Reverb: return "REVERB";
        case FxType::Filter: return "FILTER";
        case FxType::Vinyl: return "VINYL";
        case FxType::Comp: return "COMP";
        case FxType::Off: break;
    }
    return "OFF";
}

const char* fxParamName(FxType t, int i) {
    static const char* const names[6][kFxParams] = {
        {"", "", "", ""},
        {"TIME", "FDBK", "TONE", "PING"},
        {"SIZE", "DAMP", "PRE", "WIDTH"},
        {"CUT", "RES", "TYPE", "LFO"},
        {"CRACK", "NOISE", "WOW", "AGE"},
        {"THR", "RATIO", "REL", "GAIN"},
    };
    const int ti = static_cast<int>(t);
    if (ti < 0 || ti > 5 || i < 0 || i >= kFxParams) return "";
    return names[ti][i];
}

int fxParamSteps(FxType t, int i) {
    if (t == FxType::Delay && i == 0) return kDelaySteps;
    if (t == FxType::Filter && i == 2) return kFilterTypes;
    if (t == FxType::Filter && i == 3) return kLfoSteps;
    return 0;
}

std::string fxParamText(FxType t, int i, float v, double /*bpm*/) {
    v = clamp01(v);
    switch (t) {
        case FxType::Delay:
            if (i == 0) return kDelayLabels[stepIndex(v, kDelaySteps)];
            if (i == 1) return fmt("%.0f%%", std::round(static_cast<double>(v) * 95.0));
            if (i == 2) return hzText(500.0 * std::pow(40.0, static_cast<double>(v)));
            if (i == 3) return pct(v);
            break;
        case FxType::Reverb:
            if (i == 0) return fmt("%.1fs", reverbSec(v));
            if (i == 1) return pct(v);
            if (i == 2) return fmt("%.0fms", std::round(static_cast<double>(v) * 200.0));
            if (i == 3) return pct(v);
            break;
        case FxType::Filter:
            if (i == 0) return hzText(cutHz(v));
            if (i == 1) return fmt("Q%.1f", 0.5 * std::pow(static_cast<double>(kFilterQMax) / 0.5, static_cast<double>(v)));
            if (i == 2) return kFilterTypeLabels[stepIndex(v, kFilterTypes)];
            if (i == 3) return kLfoLabels[stepIndex(v, kLfoSteps)];
            break;
        case FxType::Vinyl:
            if (i >= 0 && i < 4) return pct(v);
            break;
        case FxType::Comp:
            if (i == 0) {
                const double th = std::round(static_cast<double>(v) * 40.0);
                return th > 0.0 ? fmt("-%.0fdB", th) : std::string("0dB");
            }
            if (i == 1) return fmt("%.1f:1", std::pow(20.0, static_cast<double>(v)));
            if (i == 2) {
                const double ms = 30.0 * std::pow(1000.0 / 30.0, static_cast<double>(v));
                return ms >= 995.0 ? fmt("%.1fs", ms / 1000.0) : fmt("%.0fms", ms);
            }
            if (i == 3) {
                const double g = std::round(static_cast<double>(v) * 24.0);
                return g > 0.0 ? fmt("+%.0fdB", g) : std::string("0dB");
            }
            break;
        case FxType::Off: break;
    }
    return std::string();
}

// ---------------------------------------------------------------------------
// FxUnit: preparacion y parametros
// ---------------------------------------------------------------------------
FxUnit::FxUnit() = default;

void FxUnit::prepare(int sampleRate, int /*maxBlockFrames*/) {
    rate_ = sampleRate > 8000 ? sampleRate : 48000;
    rateF_ = static_cast<float>(rate_);
    const double sr = static_cast<double>(rate_);
    pCoef_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.010 * sr)));
    dGlide_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.050 * sr)));
    fadeStep_ = static_cast<float>(1.0 / (0.008 * sr));

    dSize_ = static_cast<int>(kDelayMaxSec * rateF_) + 8;
    for (auto& b : dBuf_) b.assign(static_cast<size_t>(dSize_), 0.0f);

    const float scale = rateF_ / 48000.0f;
    int total = 0;
    rDepth_ = std::max(2.0f, 0.0004f * rateF_);
    for (int i = 0; i < kRevLines; ++i) {
        const int len = std::max(64, static_cast<int>(std::lround(kRevBase[i] * scale)));
        rLen_[i] = static_cast<float>(len);
        rSize_[i] = len + static_cast<int>(std::ceil(rDepth_)) + 4;
        rOff_[i] = total;
        total += rSize_[i];
    }
    rBuf_.assign(static_cast<size_t>(total), 0.0f);
    pdSize_ = static_cast<int>(0.2f * rateF_) + 8;
    pdBuf_.assign(static_cast<size_t>(pdSize_), 0.0f);
    for (int i = 0; i < 2; ++i) {
        apSize_[i] = std::max(8, static_cast<int>(std::lround(kApBase[i] * scale)));
        apBuf_[i].assign(static_cast<size_t>(apSize_[i]), 0.0f);
    }
    vSize_ = static_cast<int>(0.030f * rateF_) + 8;
    for (auto& b : vBuf_) b.assign(static_cast<size_t>(vSize_), 0.0f);

    prepared_ = true;
    setParams(FxParams(), true);
}

void FxUnit::reset() {
    for (auto& b : dBuf_) std::fill(b.begin(), b.end(), 0.0f);
    dW_ = 0;
    dLp_[0] = dLp_[1] = 0.0f;
    dTimeInit_ = false;
    std::fill(rBuf_.begin(), rBuf_.end(), 0.0f);
    std::fill(pdBuf_.begin(), pdBuf_.end(), 0.0f);
    for (auto& b : apBuf_) std::fill(b.begin(), b.end(), 0.0f);
    pdW_ = apW_[0] = apW_[1] = 0;
    pdTime_ = pdTgt_ = 0.0f;
    rDc_[0] = rDc_[1] = 0.0f;
    for (int i = 0; i < kRevLines; ++i) {
        rW_[i] = 0;
        rLp_[i] = 0.0f;
        // Fases iniciales y velocidades distintas por linea (0,08..0,29 Hz).
        rPh_[i] = static_cast<float>(i) * 0.125f;
        rInc_[i] = (0.08f + 0.03f * static_cast<float>(i)) / rateF_;
    }
    fS_[0] = fS_[1] = SvfState();
    for (auto& b : vBuf_) std::fill(b.begin(), b.end(), 0.0f);
    vW_ = 0;
    vWowPh_ = 0.0f;
    vFlutPh_ = 0.37f;
    vCr_[0] = vCr_[1] = 0.0f;
    vHissLp_[0] = vHissLp_[1] = vRumLp_[0] = vRumLp_[1] = 0.0f;
    vHp_[0] = vHp_[1] = vLp_[0] = vLp_[1] = SvfState();
    vEnv_ = 0.0f;
    cEnv_ = 0.0f;
    ctlLeft_ = 0;
}

void FxUnit::setupType(FxType t) {
    type_ = t;
    reset();
    fade_ = 0.0f;  // fade in
}

void FxUnit::setParams(const FxParams& in, bool immediate) {
    FxParams p = in;
    if (static_cast<uint8_t>(p.type) > static_cast<uint8_t>(FxType::Comp)) p.type = FxType::Off;
    for (float& v : p.p) v = clamp01(v);
    p.mix = clamp01(p.mix);
    mixTgt_ = p.mix;
    if (!prepared_) return;
    auto load = [&](const FxParams& q) {
        for (int i = 0; i < kFxParams; ++i) tgt_[i] = cur_[i] = q.p[i];
    };
    if (immediate) {
        switching_ = false;
        pendingType_ = FxType::Off;
        setupType(p.type);
        load(p);
        fade_ = p.type == FxType::Off ? 0.0f : 1.0f;
        mixCur_ = mixTgt_;
        return;
    }
    if (p.type == type_) {
        switching_ = false;  // cancela un cambio pendiente: vuelve a entrar con el fade in
        pendingType_ = FxType::Off;
        for (int i = 0; i < kFxParams; ++i) tgt_[i] = p.p[i];
        return;
    }
    if (type_ == FxType::Off) {  // no hay nada que apagar: entra directamente
        switching_ = false;
        pendingType_ = FxType::Off;
        setupType(p.type);
        load(p);
        return;
    }
    switching_ = true;  // fade out del actual; el nuevo entra al acabar
    pendingType_ = p.type;
    pend_ = p;
}

// ---------------------------------------------------------------------------
// Coeficientes de control (cada kCtlPeriod muestras)
// ---------------------------------------------------------------------------
void FxUnit::updateCtl(const FxContext& ctx, double tick) {
    const double sr = static_cast<double>(rate_);
    switch (type_) {
        case FxType::Delay: {
            const double bpm = ctx.bpm >= 20.0 ? (ctx.bpm <= 400.0 ? ctx.bpm : 400.0) : 20.0;
            double smp = static_cast<double>(kDelayBeats[stepIndex(tgt_[0], kDelaySteps)]) * 60.0 / bpm * sr;
            const double maxS = static_cast<double>(kDelayMaxSec) * sr;
            while (smp > maxS) smp *= 0.5;  // no cabe: se divide entre 2 hasta que quepa
            if (smp < 1.0) smp = 1.0;
            dTimeTgt_ = static_cast<float>(smp);
            if (!dTimeInit_) {
                dTime_ = dTimeTgt_;
                dTimeInit_ = true;
            }
            dFb_ = cur_[1] * 0.95f;
            const double fc = std::min(500.0 * std::pow(40.0, static_cast<double>(cur_[2])), 0.45 * sr);
            dLpA_ = static_cast<float>(1.0 - std::exp(-6.283185307179586 * fc / sr));
            dPing_ = cur_[3];
            break;
        }
        case FxType::Reverb: {
            const double rt = reverbSec(cur_[0]);
            for (int i = 0; i < kRevLines; ++i)
                rG_[i] = static_cast<float>(std::exp(-6.907755 * static_cast<double>(rLen_[i]) / (rt * sr)));
            rDamp_ = cur_[1] * 0.85f;
            pdTgt_ = std::min(cur_[2] * 0.2f * rateF_, static_cast<float>(pdSize_ - 3));
            rWidth_ = cur_[3];
            break;
        }
        case FxType::Filter: {
            static const FilterType types[kFilterTypes] = {FilterType::LP, FilterType::BP, FilterType::HP};
            fType_ = types[stepIndex(tgt_[2], kFilterTypes)];
            fLfoPer_ = kLfoTicks[stepIndex(tgt_[3], kLfoSteps)];
            double hz = cutHz(cur_[0]);
            if (fLfoPer_ > 0.0f) {
                double ph = tick / static_cast<double>(fLfoPer_);
                ph -= std::floor(ph);
                hz *= std::exp2(1.5 * std::sin(6.283185307179586 * ph));
            }
            const float q = 0.5f * std::pow(kFilterQMax / 0.5f, cur_[1]);
            fC_ = svfCoef(static_cast<float>(hz), q, sr);
            break;
        }
        case FxType::Vinyl: {
            const float cr = cur_[0], nz = cur_[1], wow = cur_[2], age = cur_[3];
            const double rate = static_cast<double>(cr) * static_cast<double>(cr) * 50.0 / sr;  // eventos/muestra
            vThr_ = static_cast<uint32_t>(std::min(rate, 0.5) * 4294967296.0 * 0.999);
            vAmp_ = cr * 0.35f;
            vHissA_ = nz * 0.008f;
            vRumA_ = nz * 0.6f;
            vWowD_ = wow * 0.0025f * rateF_;
            vFlutD_ = wow * 0.0002f * rateF_;
            vWowInc_ = 0.5f / rateF_;
            vFlutInc_ = 6.0f / rateF_;
            vAge_ = age;
            const double hp = 30.0 * std::pow(250.0 / 30.0, static_cast<double>(age));
            const double lp = 18000.0 * std::pow(0.25, static_cast<double>(age));
            vHpC_ = svfCoef(static_cast<float>(hp), 0.7071f, sr);
            vLpC_ = svfCoef(static_cast<float>(lp), 0.7071f, sr);
            vSatK_ = 1.0f + 2.0f * age;
            vCompSlope_ = age * 0.5f;
            vCompThr_ = 0.125f;  // -18 dBFS
            break;
        }
        case FxType::Comp: {
            cThrDb_ = -cur_[0] * 40.0f;
            const float ratio = std::pow(20.0f, cur_[1]);
            cSlope_ = 1.0f - 1.0f / ratio;
            const double relMs = 30.0 * std::pow(1000.0 / 30.0, static_cast<double>(cur_[2]));
            cRel_ = static_cast<float>(1.0 - std::exp(-1.0 / (relMs * 0.001 * sr)));
            cAtk_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.005 * sr)));
            cMakeup_ = std::pow(10.0f, cur_[3] * 24.0f / 20.0f);
            break;
        }
        case FxType::Off: break;
    }
}

// ---------------------------------------------------------------------------
// Algoritmos (una muestra)
// ---------------------------------------------------------------------------
void FxUnit::tickDelay(float l, float r, float& wl, float& wr) {
    dTime_ += (dTimeTgt_ - dTime_) * dGlide_;
    if (std::fabs(dTimeTgt_ - dTime_) < 0.01f) dTime_ = dTimeTgt_;
    float d = dTime_;
    const float maxD = static_cast<float>(dSize_ - 3);
    d = d < 1.0f ? 1.0f : (d > maxD ? maxD : d);
    const float dl = readFrac(dBuf_[0].data(), dSize_, dW_, d);
    const float dr = readFrac(dBuf_[1].data(), dSize_, dW_, d);
    dLp_[0] = flush(dLp_[0] + (dl - dLp_[0]) * dLpA_);
    dLp_[1] = flush(dLp_[1] + (dr - dLp_[1]) * dLpA_);
    const float pp = dPing_;
    // Ping-pong: la realimentacion se cruza (pp = 1) y la entrada entra solo por el canal izquierdo (mono).
    const float fbL = dFb_ * (dLp_[0] * (1.0f - pp) + dLp_[1] * pp);
    const float fbR = dFb_ * (dLp_[1] * (1.0f - pp) + dLp_[0] * pp);
    const float mono = 0.5f * (l + r);
    const float inL = l * (1.0f - pp) + mono * pp;
    const float inR = r * (1.0f - pp);
    dBuf_[0][static_cast<size_t>(dW_)] = flush(inL + fbL);
    dBuf_[1][static_cast<size_t>(dW_)] = flush(inR + fbR);
    if (++dW_ >= dSize_) dW_ = 0;
    wl = dl;
    wr = dr;
}

void FxUnit::tickReverb(float l, float r, float& wl, float& wr) {
    // Predelay mono con deslizamiento.
    pdTime_ += (pdTgt_ - pdTime_) * dGlide_;
    if (std::fabs(pdTgt_ - pdTime_) < 0.01f) pdTime_ = pdTgt_;
    pdBuf_[static_cast<size_t>(pdW_)] = 0.5f * (l + r);
    float x = readFrac(pdBuf_.data(), pdSize_, pdW_, pdTime_);
    if (++pdW_ >= pdSize_) pdW_ = 0;
    // Dos difusores Schroeder (g = 0,6) para esparcir los transitorios.
    constexpr float kAp = 0.6f;
    for (int a = 0; a < 2; ++a) {
        float* b = apBuf_[a].data();
        const float del = b[apW_[a]];
        const float v = x + kAp * del;
        b[apW_[a]] = flush(v);
        x = del - kAp * v;
        if (++apW_[a] >= apSize_[a]) apW_[a] = 0;
    }
    // Lineas con modulacion, damping y ganancia de decay.
    float y[kRevLines];
    for (int i = 0; i < kRevLines; ++i) {
        rPh_[i] += rInc_[i];
        if (rPh_[i] >= 1.0f) rPh_[i] -= 1.0f;
        const float d = rLen_[i] + rDepth_ * softSine(rPh_[i]);
        const float v = readFrac(rBuf_.data() + rOff_[i], rSize_[i], rW_[i], d);
        rLp_[i] = flush(v * (1.0f - rDamp_) + rLp_[i] * rDamp_);
        y[i] = rLp_[i] * rG_[i];
    }
    // Salidas (antes de mezclar): suma con signos distintos por canal.
    float tl = 0.0f, tr = 0.0f;
    for (int i = 0; i < kRevLines; ++i) {
        tl += kRevOutL[i] * y[i];
        tr += kRevOutR[i] * y[i];
    }
    // Matriz Hadamard 8x8 (ortogonal: no anade ganancia) por mariposas.
    for (int h = 1; h < kRevLines; h <<= 1)
        for (int j = 0; j < kRevLines; j += h << 1)
            for (int k = j; k < j + h; ++k) {
                const float a = y[k], b = y[k + h];
                y[k] = a + b;
                y[k + h] = a - b;
            }
    constexpr float kNorm = 0.35355339f;  // 1/sqrt(8)
    for (int i = 0; i < kRevLines; ++i) {
        const float w = flush(y[i] * kNorm + x * kRevInSign[i] * 0.5f);
        rBuf_[static_cast<size_t>(rOff_[i] + rW_[i])] = w;
        if (++rW_[i] >= rSize_[i]) rW_[i] = 0;
    }
    tl *= 0.25f;
    tr *= 0.25f;
    const float m = 0.5f * (tl + tr), s = 0.5f * (tl - tr) * rWidth_;
    wl = m + s;
    wr = m - s;
}

void FxUnit::tickFilter(float l, float r, float& wl, float& wr) {
    wl = svfTick(fS_[0], fC_, fType_, l);
    wr = svfTick(fS_[1], fC_, fType_, r);
}

void FxUnit::tickVinyl(float l, float r, float& wl, float& wr) {
    float in[2] = {l, r};
    float out[2];
    // Wow y flutter: linea corta con lectura interpolada. Con WOW = 0 el retardo es 0 (paso directo).
    vWowPh_ += vWowInc_;
    if (vWowPh_ >= 1.0f) vWowPh_ -= 1.0f;
    vFlutPh_ += vFlutInc_;
    if (vFlutPh_ >= 1.0f) vFlutPh_ -= 1.0f;
    float dly = vWowD_ * (1.0f + softSine(vWowPh_)) + vFlutD_ * (1.0f + softSine(vFlutPh_));
    const float maxD = static_cast<float>(vSize_ - 3);
    dly = dly < 0.0f ? 0.0f : (dly > maxD ? maxD : dly);
    const float a = vAge_;
    float linkEnv = 0.0f;
    for (int c = 0; c < 2; ++c) {
        vBuf_[c][static_cast<size_t>(vW_)] = in[c];
        float x = readFrac(vBuf_[c].data(), vSize_, vW_, dly);
        // AGE: EQ lo-fi (paso alto + paso bajo), saturacion y compresion suave.
        x = svfTick(vHp_[c], vHpC_, FilterType::HP, x);
        x = svfTick(vLp_[c], vLpC_, FilterType::LP, x);
        if (a > 1e-4f) x = (1.0f - a) * x + a * std::tanh(vSatK_ * x) / vSatK_;
        out[c] = x;
        linkEnv = std::max(linkEnv, std::fabs(x));
    }
    if (++vW_ >= vSize_) vW_ = 0;
    if (vCompSlope_ > 0.0f) {
        vEnv_ += (linkEnv - vEnv_) * (linkEnv > vEnv_ ? 0.005f * 4.0f : 0.0004f);
        vEnv_ = flush(vEnv_);
        if (vEnv_ > vCompThr_) {
            const float g = std::pow(vEnv_ / vCompThr_, -vCompSlope_);
            out[0] *= g;
            out[1] *= g;
        }
    }
    // Ruido de superficie: crackle (impulsos con caida rapida), siseo y rumble.
    for (int c = 0; c < 2; ++c) {
        float n = 0.0f;
        if (vThr_ != 0u) {
            if (xorshift(rng_) < vThr_) {
                const float u = 0.5f * (rnd(rng_) + 1.0f);
                vCr_[c] = (xorshift(rng_) & 1u ? 1.0f : -1.0f) * vAmp_ * (0.05f + u * u * u);
            }
            n += vCr_[c];
            vCr_[c] = flush(vCr_[c] * 0.7f);
        }
        if (vHissA_ > 0.0f) {
            vHissLp_[c] += (rnd(rng_) - vHissLp_[c]) * 0.6f;  // LP suave: sin el extremo mas agudo
            n += vHissLp_[c] * vHissA_;
            vRumLp_[c] += (rnd(rng_) - vRumLp_[c]) * (6.2831853f * 50.0f / rateF_);
            vRumLp_[c] = flush(vRumLp_[c]);
            n += vRumLp_[c] * vRumA_;
        }
        out[c] += n;
    }
    wl = out[0];
    wr = out[1];
}

void FxUnit::tickComp(float l, float r, float& wl, float& wr) {
    const float lvl = std::max(std::fabs(l), std::fabs(r));
    cEnv_ += (lvl - cEnv_) * (lvl > cEnv_ ? cAtk_ : cRel_);
    cEnv_ = flush(cEnv_);
    float grDb = 0.0f;
    if (cEnv_ > 1e-6f) {
        const float over = 20.0f * std::log10(cEnv_) - cThrDb_;
        if (over >= 3.0f) grDb = cSlope_ * over;  // rodilla de 6 dB
        else if (over > -3.0f) grDb = cSlope_ * (over + 3.0f) * (over + 3.0f) / 12.0f;
    }
    const float g = std::exp(-grDb * 0.11512925f) * cMakeup_;
    wl = l * g;
    wr = r * g;
}

// ---------------------------------------------------------------------------
// Proceso
// ---------------------------------------------------------------------------
void FxUnit::process(const float* in, float* out, int frames, const FxContext& ctx) {
    if (frames <= 0) return;
    const size_t n = static_cast<size_t>(frames) * 2;
    if (!prepared_ || (type_ == FxType::Off && !switching_)) {
        if (insert_) {
            if (in != out) std::copy(in, in + n, out);
        } else {
            std::fill(out, out + n, 0.0f);
        }
        return;
    }
    bool bad = false;
    for (int i = 0; i < frames; ++i) {
        // Parametros suavizados por muestra.
        for (int k = 0; k < kFxParams; ++k) {
            const float d = tgt_[k] - cur_[k];
            cur_[k] = std::fabs(d) < 1e-6f ? tgt_[k] : cur_[k] + d * pCoef_;
        }
        const float md = mixTgt_ - mixCur_;
        mixCur_ = std::fabs(md) < 1e-6f ? mixTgt_ : mixCur_ + md * pCoef_;
        if (--ctlLeft_ < 0) {
            updateCtl(ctx, ctx.tick + static_cast<double>(i) * ctx.ticksPerSample);
            ctlLeft_ = kCtlPeriod - 1;
        }
        // Cambio de tipo: fade out -> reinicio del nuevo -> fade in.
        if (switching_) {
            fade_ -= fadeStep_;
            if (fade_ <= 0.0f) {
                switching_ = false;
                setupType(pendingType_);
                for (int k = 0; k < kFxParams; ++k) tgt_[k] = cur_[k] = pend_.p[k];
                pendingType_ = FxType::Off;
                if (type_ == FxType::Off) {  // el resto del bloque: paso directo o silencio
                    for (int j = i; j < frames; ++j) {
                        const size_t o = static_cast<size_t>(j) * 2;
                        out[o] = insert_ ? in[o] : 0.0f;
                        out[o + 1] = insert_ ? in[o + 1] : 0.0f;
                    }
                    return;
                }
                updateCtl(ctx, ctx.tick + static_cast<double>(i) * ctx.ticksPerSample);
                ctlLeft_ = kCtlPeriod - 1;
            }
        } else if (fade_ < 1.0f) {
            fade_ = std::min(1.0f, fade_ + fadeStep_);
        }
        const size_t o = static_cast<size_t>(i) * 2;
        const float l = in[o], r = in[o + 1];
        float wl = 0.0f, wr = 0.0f;
        switch (type_) {
            case FxType::Delay: tickDelay(l, r, wl, wr); break;
            case FxType::Reverb: tickReverb(l, r, wl, wr); break;
            case FxType::Filter: tickFilter(l, r, wl, wr); break;
            case FxType::Vinyl: tickVinyl(l, r, wl, wr); break;
            case FxType::Comp: tickComp(l, r, wl, wr); break;
            case FxType::Off: break;
        }
        wl = softLimit(wl);
        wr = softLimit(wr);
        const float m = mixCur_ * fade_;
        float ol, orr;
        if (insert_) {
            ol = l * (1.0f - m) + wl * m;
            orr = r * (1.0f - m) + wr * m;
        } else {
            ol = wl * m;
            orr = wr * m;
        }
        if (!(ol > -16.0f && ol < 16.0f)) {
            ol = 0.0f;
            bad = true;
        }
        if (!(orr > -16.0f && orr < 16.0f)) {
            orr = 0.0f;
            bad = true;
        }
        out[o] = ol;
        out[o + 1] = orr;
    }
    if (bad) {
        const int keep = ctlLeft_;
        reset();
        ctlLeft_ = keep;
    }
}

}  // namespace mk2
