#include "mk2/engine/fx.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <utility>
#include <vector>

namespace mk2 {
namespace {

constexpr double kPi = 3.14159265358979323846;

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
// tanh racional (exacta en 0, +-1 desde |x| >= 3, monotona y sin NaN).
inline float fastTanh(float x) {
    if (x >= 3.0f) return 1.0f;
    if (x <= -3.0f) return -1.0f;
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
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
constexpr int kRevLines = 8;
const int kRevBase[8] = {1327, 1481, 1613, 1789, 1931, 2053, 2243, 2377};
const int kApBase[2] = {211, 337};
const float kRevInSign[8] = {1, 1, -1, 1, -1, -1, 1, -1};
const float kRevOutL[8] = {1, -1, 1, 1, -1, 1, -1, -1};
const float kRevOutR[8] = {1, 1, -1, -1, 1, -1, -1, 1};

// DRIVE: BITS = OFF, 12..4 (10 pasos); RATE = OFF, 22k, 16k, 11k, 8k, 6k (6 pasos).
constexpr int kDriveBitSteps = 10;
constexpr int kDriveRateSteps = 6;
const char* const kDriveBitLabels[kDriveBitSteps] = {"OFF", "12", "11", "10", "9", "8", "7", "6", "5", "4"};
const char* const kDriveRateLabels[kDriveRateSteps] = {"OFF", "22k", "16k", "11k", "8k", "6k"};
const float kDriveRateHz[kDriveRateSteps] = {0.0f, 22050.0f, 16000.0f, 11025.0f, 8000.0f, 6000.0f};

// COMP (M8): ATTACK 0,1..100 ms (log; por defecto 5 ms = el valor fijo de antes) y KNEE (0..12 dB que se SUMAN a los 6 dB de
// rodilla de M6: con KNEE = 0 la rodilla es la de siempre).
constexpr float kCompAtkDef = 0.56632333f;  // log(5 / 0,1) / log(1000)
constexpr float kCompKneeBase = 6.0f;
constexpr float kCompKneeMax = 12.0f;
double compAtkMs(float v) { return 0.1 * std::pow(1000.0, static_cast<double>(clamp01(v))); }

// GEQ (M8): bandas, etiquetas y Q. Un GEQ de n bandas usa p[0..n-1] (+-12 dB, 0,5 = 0 dB) y p[n] = OUT (+-12 dB).
constexpr int kGeq10N = 10, kGeq31N = 31;
constexpr float kGeq10Q = 1.41421356f;  // 1 octava
constexpr float kGeq31Q = 4.31847305f;  // 1/3 de octava
constexpr float kGeqMaxDb = 12.0f;
constexpr double kGeqMaxFrac = 0.45;    // las bandas por encima de 0,45 fs no se procesan
const float kGeq10Hz[kGeq10N] = {31.5f, 63.0f, 125.0f, 250.0f, 500.0f, 1000.0f, 2000.0f, 4000.0f, 8000.0f, 16000.0f};
const float kGeq31Hz[kGeq31N] = {20.0f,   25.0f,   31.5f,   40.0f,   50.0f,   63.0f,   80.0f,   100.0f,  125.0f,  160.0f,  200.0f,
                                 250.0f,  315.0f,  400.0f,  500.0f,  630.0f,  800.0f,  1000.0f, 1250.0f, 1600.0f, 2000.0f, 2500.0f,
                                 3150.0f, 4000.0f, 5000.0f, 6300.0f, 8000.0f, 10000.0f, 12500.0f, 16000.0f, 20000.0f};
const char* const kGeq10Lbl[kGeq10N] = {"31", "63", "125", "250", "500", "1K", "2K", "4K", "8K", "16K"};
const char* const kGeq31Lbl[kGeq31N] = {"20",  "25",  "31",  "40",  "50",  "63",   "80",   "100",  "125",   "160",  "200",
                                        "250", "315", "400", "500", "630", "800",  "1K",   "1.25K", "1.6K", "2K",   "2.5K", "3.15K",
                                        "4K",  "5K",  "6.3K", "8K", "10K", "12.5K", "16K", "20K"};
inline double geqDb(float v) {
    const double d = (static_cast<double>(clamp01(v)) - 0.5) * 2.0 * static_cast<double>(kGeqMaxDb);
    return std::fabs(d) < 1e-3 ? 0.0 : d;  // una banda a 0 dB (con la tolerancia de un fader) no se procesa
}
inline int geqBandsOf(FxType t) { return t == FxType::Geq10 ? kGeq10N : (t == FxType::Geq31 ? kGeq31N : 0); }
inline const float* geqHzOf(FxType t) { return t == FxType::Geq10 ? kGeq10Hz : kGeq31Hz; }
inline float geqQOf(FxType t) { return t == FxType::Geq10 ? kGeq10Q : kGeq31Q; }

// LIMIT (M8): GAIN 0..+18 dB, CEIL -12..0 dBFS, RELEASE 10..1000 ms (log), anticipacion de 1,5 ms.
constexpr float kLimitMaxGainDb = 18.0f;
constexpr float kLimitCeilMinDb = -12.0f;
constexpr double kLimitLookMs = 1.5;
double limitRelMs(float v) { return 10.0 * std::pow(100.0, static_cast<double>(clamp01(v))); }

// Coeficientes (b0 b1 b2 a1 a2 normalizados) de un pico RBJ de ganancia `db` a `f0` Hz con Q dado.
void peakCoef(double f0, double q, double db, double sr, double c[5]) {
    const double A = std::pow(10.0, db / 40.0);
    const double w0 = 2.0 * kPi * f0 / sr;
    const double cs = std::cos(w0), sn = std::sin(w0);
    const double alpha = sn / (2.0 * q);
    const double b0 = 1.0 + alpha * A, b1 = -2.0 * cs, b2 = 1.0 - alpha * A;
    const double a0 = 1.0 + alpha / A, a1 = -2.0 * cs, a2 = 1.0 - alpha / A;
    const double inv = 1.0 / a0;
    c[0] = b0 * inv;
    c[1] = b1 * inv;
    c[2] = b2 * inv;
    c[3] = a1 * inv;
    c[4] = a2 * inv;
}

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
std::string dbText(double db) {
    if (std::fabs(db) < 0.05) return "0.0dB";
    return fmt("%+.1fdB", db);
}
double cutHz(float v) { return 20.0 * std::pow(1000.0, static_cast<double>(clamp01(v))); }
double reverbSec(float v) { return 0.3 * std::pow(10.0 / 0.3, static_cast<double>(clamp01(v))); }
double eqDb(float v) { return (static_cast<double>(clamp01(v)) - 0.5) * 30.0; }
double eqHz(float v) { return 200.0 * std::pow(40.0, static_cast<double>(clamp01(v))); }
double chorusHz(float v) { return 0.1 * std::pow(50.0, static_cast<double>(clamp01(v))); }
double driveToneHz(float v) { return 1000.0 * std::pow(20.0, static_cast<double>(clamp01(v))); }

std::atomic<int> g_alive{0};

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
            f.p[4] = kCompAtkDef;  // 5 ms
            f.p[5] = 0.0f;         // KNEE 0 = rodilla de 6 dB de siempre
            break;
        case FxType::Eq:
            f.p[0] = 0.5f;  // LOW 0 dB
            f.p[1] = 0.5f;  // MID 0 dB
            f.p[2] = static_cast<float>(std::log(1000.0 / 200.0) / std::log(40.0));  // 1 kHz
            f.p[3] = 0.5f;  // HIGH 0 dB
            break;
        case FxType::Chorus:
            f.p[0] = 0.35f;  // ~0,7 Hz
            f.p[1] = 0.50f;
            f.p[2] = 0.0f;
            f.p[3] = 0.80f;
            f.mix = 0.5f;
            break;
        case FxType::Drive:
            f.p[0] = 0.0f;  // 0 dB
            f.p[1] = 1.0f;  // 20 kHz
            f.p[2] = 0.0f;  // BITS OFF
            f.p[3] = 0.0f;  // RATE OFF
            break;
        case FxType::Geq10:
        case FxType::Geq31: break;  // todas las bandas y OUT a 0 dB (0,5)
        case FxType::Limit:
            f.p[0] = 0.0f;    // GAIN 0 dB
            f.p[1] = 0.975f;  // CEIL -0,3 dBFS
            f.p[2] = 0.5f;    // RELEASE 100 ms
            f.p[3] = 0.0f;    // reservado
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
        case FxType::Eq: return "eq";
        case FxType::Chorus: return "chorus";
        case FxType::Drive: return "drive";
        case FxType::Geq10: return "geq10";
        case FxType::Geq31: return "geq31";
        case FxType::Limit: return "limit";
        case FxType::Off: break;
    }
    return "off";
}

bool fxTypeFromId(const std::string& id, FxType& out) {
    static const FxType all[] = {FxType::Off,   FxType::Delay, FxType::Reverb, FxType::Filter, FxType::Vinyl,
                                 FxType::Comp,  FxType::Eq,    FxType::Chorus, FxType::Drive,
                                 FxType::Geq10, FxType::Geq31, FxType::Limit};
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
        case FxType::Eq: return "EQ";
        case FxType::Chorus: return "CHORUS";
        case FxType::Drive: return "DRIVE";
        case FxType::Geq10: return "GEQ10";
        case FxType::Geq31: return "GEQ31";
        case FxType::Limit: return "LIMIT";
        case FxType::Off: break;
    }
    return "OFF";
}

int fxParamCount(FxType t) {
    switch (t) {
        case FxType::Off: return 0;
        case FxType::Comp: return 6;
        case FxType::Geq10: return kGeq10N + 1;
        case FxType::Geq31: return kGeq31N + 1;
        case FxType::Limit: return 3;
        default: break;
    }
    return static_cast<int>(t) >= 0 && static_cast<int>(t) < kFxTypeCount ? 4 : 0;
}

int fxPageCount(FxType t) { return (fxParamCount(t) + kFxPageParams - 1) / kFxPageParams; }

namespace {
// COMP almacenado: 0 THR, 1 RATIO, 2 REL, 3 GAIN, 4 ATK, 5 KNEE. Presentado: THR RATIO ATK REL | GAIN KNEE.
constexpr int kCompDisp[6] = {0, 1, 4, 2, 3, 5};
constexpr int kCompInv[6] = {0, 1, 3, 4, 2, 5};
}  // namespace

int fxParamAt(FxType t, int displaySlot) {
    return t == FxType::Comp && displaySlot >= 0 && displaySlot < 6 ? kCompDisp[displaySlot] : displaySlot;
}

int fxParamSlot(FxType t, int storedIndex) {
    return t == FxType::Comp && storedIndex >= 0 && storedIndex < 6 ? kCompInv[storedIndex] : storedIndex;
}

int fxGeqBands(FxType t) { return geqBandsOf(t); }

float fxGeqBandHz(FxType t, int band) {
    const int n = geqBandsOf(t);
    return band >= 0 && band < n ? geqHzOf(t)[band] : 0.0f;
}

const char* fxParamName(FxType t, int i) {
    if (i < 0 || i >= fxParamCount(t)) return "";
    switch (t) {
        case FxType::Geq10: return i == kGeq10N ? "OUT" : kGeq10Lbl[i];
        case FxType::Geq31: return i == kGeq31N ? "OUT" : kGeq31Lbl[i];
        case FxType::Limit: {
            static const char* const n[3] = {"GAIN", "CEIL", "REL"};
            return n[i];
        }
        default: break;
    }
    static const char* const names[kFxTypesM6][6] = {
        {"", "", "", "", "", ""},
        {"TIME", "FDBK", "TONE", "PING", "", ""},
        {"SIZE", "DAMP", "PRE", "WIDTH", "", ""},
        {"CUT", "RES", "TYPE", "LFO", "", ""},
        {"CRACK", "NOISE", "WOW", "AGE", "", ""},
        {"THR", "RATIO", "REL", "GAIN", "ATK", "KNEE"},
        {"LOW", "MID", "FREQ", "HIGH", "", ""},
        {"RATE", "DEPTH", "FDBK", "WIDTH", "", ""},
        {"DRIVE", "TONE", "BITS", "RATE", "", ""},
    };
    const int ti = static_cast<int>(t);
    if (ti < 0 || ti >= kFxTypesM6) return "";
    return names[ti][i];
}

int fxParamSteps(FxType t, int i) {
    if (t == FxType::Delay && i == 0) return kDelaySteps;
    if (t == FxType::Filter && i == 2) return kFilterTypes;
    if (t == FxType::Filter && i == 3) return kLfoSteps;
    if (t == FxType::Drive && i == 2) return kDriveBitSteps;
    if (t == FxType::Drive && i == 3) return kDriveRateSteps;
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
            if (i == 4) {
                const double ms = compAtkMs(v);
                return ms < 9.95 ? fmt("%.1fms", ms) : fmt("%.0fms", ms);
            }
            if (i == 5) return fmt("%.0fdB", std::round(static_cast<double>(v) * static_cast<double>(kCompKneeMax)));
            break;
        case FxType::Eq:
            if (i == 0 || i == 1 || i == 3) return dbText(eqDb(v));
            if (i == 2) return hzText(eqHz(v));
            break;
        case FxType::Chorus:
            if (i == 0) return fmt("%.1fHz", chorusHz(v));
            if (i == 1) return pct(v);
            if (i == 2) return fmt("%.0f%%", std::round(static_cast<double>(v) * 70.0));
            if (i == 3) return pct(v);
            break;
        case FxType::Drive:
            if (i == 0) return fmt("%.0fdB", std::round(static_cast<double>(v) * 30.0));
            if (i == 1) return hzText(driveToneHz(v));
            if (i == 2) return kDriveBitLabels[stepIndex(v, kDriveBitSteps)];
            if (i == 3) return kDriveRateLabels[stepIndex(v, kDriveRateSteps)];
            break;
        case FxType::Geq10:
        case FxType::Geq31:
            if (i >= 0 && i <= geqBandsOf(t)) return dbText(geqDb(v));
            break;
        case FxType::Limit:
            if (i == 0) return dbText(static_cast<double>(v) * static_cast<double>(kLimitMaxGainDb));
            if (i == 1) return dbText(static_cast<double>(kLimitCeilMinDb) * (1.0 - static_cast<double>(v)));
            if (i == 2) {
                const double ms = limitRelMs(v);
                return ms >= 995.0 ? fmt("%.1fs", ms / 1000.0) : fmt("%.0fms", ms);
            }
            break;
        case FxType::Off: break;
    }
    return std::string();
}

// ---------------------------------------------------------------------------
// FxEffect y la base de los efectos por muestra (CRTP: sin virtuales en el bucle por muestra)
// ---------------------------------------------------------------------------
FxEffect::FxEffect() { g_alive.fetch_add(1, std::memory_order_relaxed); }
FxEffect::~FxEffect() { g_alive.fetch_sub(1, std::memory_order_relaxed); }
int fxEffectsAlive() { return g_alive.load(std::memory_order_relaxed); }

namespace {

template <class D, int N = 4>  // N = parametros que suaviza (los que usa el tipo)
class FxBase : public FxEffect {
public:
    void setParams(const float p[kFxParams]) override {
        for (int i = 0; i < N; ++i) tgt_[i] = clamp01(p[i]);
    }
    void reset() override {
        static_cast<D*>(this)->resetState();
        ctlLeft_ = 0;
    }
    const float* render(const float* in, int frames, const FxContext& ctx) override {
        D& d = *static_cast<D*>(this);
        bool bad = false;
        for (int i = 0; i < frames; ++i) {
            for (int k = 0; k < N; ++k) {  // parametros suavizados por muestra
                const float df = tgt_[k] - cur_[k];
                cur_[k] = std::fabs(df) < 1e-6f ? tgt_[k] : cur_[k] + df * pCoef_;
            }
            if (--ctlLeft_ < 0) {
                d.updateCtl(ctx, ctx.tick + static_cast<double>(i) * ctx.ticksPerSample);
                ctlLeft_ = kCtlPeriod - 1;
            }
            const size_t o = static_cast<size_t>(i) * 2;
            float wl = 0.0f, wr = 0.0f;
            d.tick(in[o], in[o + 1], wl, wr);
            wl = softLimit(wl);
            wr = softLimit(wr);
            if (!(wl > -16.0f && wl < 16.0f)) {
                wl = 0.0f;
                bad = true;
            }
            if (!(wr > -16.0f && wr < 16.0f)) {
                wr = 0.0f;
                bad = true;
            }
            wet_[o] = wl;
            wet_[o + 1] = wr;
        }
        if (bad) {
            const int keep = ctlLeft_;
            reset();
            ctlLeft_ = keep;
        }
        return wet_;
    }

protected:
    static constexpr int kCtlPeriod = 16;  // muestras entre recalculos de coeficientes
    void init(const FxParams& p, int sampleRate) {
        rate_ = sampleRate > 8000 ? sampleRate : 48000;
        rateF_ = static_cast<float>(rate_);
        pCoef_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.010 * static_cast<double>(rate_))));
        for (int i = 0; i < N; ++i) tgt_[i] = cur_[i] = clamp01(p.p[i]);
    }
    int rate_ = 48000;
    float rateF_ = 48000.0f;
    float tgt_[N] = {};
    float cur_[N] = {};
    float pCoef_ = 0.001f;
    int ctlLeft_ = 0;
    float wet_[2 * kFxMaxFrames] = {};
};

// --- DELAY ---------------------------------------------------------------
class Delay final : public FxBase<Delay> {
public:
    Delay(const FxParams& p, int sr) {
        init(p, sr);
        dGlide_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.050 * static_cast<double>(rate_))));
        dSize_ = static_cast<int>(kDelayMaxSec * rateF_) + 8;
        for (auto& b : dBuf_) b.assign(static_cast<size_t>(dSize_), 0.0f);
        resetState();
    }
    FxType type() const override { return FxType::Delay; }
    void resetState() {
        for (auto& b : dBuf_) std::fill(b.begin(), b.end(), 0.0f);
        dW_ = 0;
        dLp_[0] = dLp_[1] = 0.0f;
        dTimeInit_ = false;
    }
    void updateCtl(const FxContext& ctx, double) {
        const double sr = static_cast<double>(rate_);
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
    }
    inline void tick(float l, float r, float& wl, float& wr) {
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

private:
    std::vector<float> dBuf_[2];
    int dSize_ = 0, dW_ = 0;
    float dTime_ = 1.0f, dTimeTgt_ = 1.0f;
    bool dTimeInit_ = false;
    float dGlide_ = 0.0f;
    float dFb_ = 0.0f, dLpA_ = 1.0f, dPing_ = 0.0f;
    float dLp_[2] = {0, 0};
};

// --- REVERB --------------------------------------------------------------
class Reverb final : public FxBase<Reverb> {
public:
    Reverb(const FxParams& p, int sr) {
        init(p, sr);
        dGlide_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.050 * static_cast<double>(rate_))));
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
        resetState();
    }
    FxType type() const override { return FxType::Reverb; }
    void resetState() {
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
    }
    void updateCtl(const FxContext&, double) {
        const double sr = static_cast<double>(rate_);
        const double rt = reverbSec(cur_[0]);
        for (int i = 0; i < kRevLines; ++i)
            rG_[i] = static_cast<float>(std::exp(-6.907755 * static_cast<double>(rLen_[i]) / (rt * sr)));
        rDamp_ = cur_[1] * 0.85f;
        pdTgt_ = std::min(cur_[2] * 0.2f * rateF_, static_cast<float>(pdSize_ - 3));
        rWidth_ = cur_[3];
    }
    inline void tick(float l, float r, float& wl, float& wr) {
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

private:
    std::vector<float> rBuf_;  // todas las lineas seguidas
    int rOff_[kRevLines] = {}, rSize_[kRevLines] = {}, rW_[kRevLines] = {};
    float rLen_[kRevLines] = {};
    float rPh_[kRevLines] = {}, rInc_[kRevLines] = {};
    float rDepth_ = 0.0f;
    float rG_[kRevLines] = {}, rLp_[kRevLines] = {};
    float rDamp_ = 0.0f, rWidth_ = 0.0f;
    std::vector<float> pdBuf_;
    int pdSize_ = 0, pdW_ = 0;
    float pdTime_ = 0.0f, pdTgt_ = 0.0f;
    std::vector<float> apBuf_[2];
    int apSize_[2] = {}, apW_[2] = {};
    float rDc_[2] = {0, 0};
    float dGlide_ = 0.0f;
};

// --- FILTER --------------------------------------------------------------
class Filter final : public FxBase<Filter> {
public:
    Filter(const FxParams& p, int sr) {
        init(p, sr);
        resetState();
    }
    FxType type() const override { return FxType::Filter; }
    void resetState() { fS_[0] = fS_[1] = SvfState(); }
    void updateCtl(const FxContext&, double tickPos) {
        static const FilterType types[kFilterTypes] = {FilterType::LP, FilterType::BP, FilterType::HP};
        fType_ = types[stepIndex(tgt_[2], kFilterTypes)];
        fLfoPer_ = kLfoTicks[stepIndex(tgt_[3], kLfoSteps)];
        double hz = cutHz(cur_[0]);
        if (fLfoPer_ > 0.0f) {
            double ph = tickPos / static_cast<double>(fLfoPer_);
            ph -= std::floor(ph);
            hz *= std::exp2(1.5 * std::sin(6.283185307179586 * ph));
        }
        const float q = 0.5f * std::pow(kFilterQMax / 0.5f, cur_[1]);
        fC_ = svfCoef(static_cast<float>(hz), q, static_cast<double>(rate_));
    }
    inline void tick(float l, float r, float& wl, float& wr) {
        wl = svfTick(fS_[0], fC_, fType_, l);
        wr = svfTick(fS_[1], fC_, fType_, r);
    }

private:
    SvfCoef fC_;
    SvfState fS_[2];
    FilterType fType_ = FilterType::LP;
    float fLfoPer_ = 0.0f;
};

// --- VINYL ---------------------------------------------------------------
class Vinyl final : public FxBase<Vinyl> {
public:
    Vinyl(const FxParams& p, int sr) {
        init(p, sr);
        vSize_ = static_cast<int>(0.030f * rateF_) + 8;
        for (auto& b : vBuf_) b.assign(static_cast<size_t>(vSize_), 0.0f);
        resetState();
    }
    FxType type() const override { return FxType::Vinyl; }
    bool generator() const override { return true; }
    void resetState() {
        for (auto& b : vBuf_) std::fill(b.begin(), b.end(), 0.0f);
        vW_ = 0;
        vWowPh_ = 0.0f;
        vFlutPh_ = 0.37f;
        vCr_[0] = vCr_[1] = 0.0f;
        vHissLp_[0] = vHissLp_[1] = vRumLp_[0] = vRumLp_[1] = 0.0f;
        vHp_[0] = vHp_[1] = vLp_[0] = vLp_[1] = SvfState();
        vEnv_ = 0.0f;
    }
    void updateCtl(const FxContext&, double) {
        const double sr = static_cast<double>(rate_);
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
    }
    inline void tick(float l, float r, float& wl, float& wr) {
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

private:
    uint32_t rng_ = 0x2545F491u;
    std::vector<float> vBuf_[2];
    int vSize_ = 0, vW_ = 0;
    float vWowPh_ = 0.0f, vFlutPh_ = 0.0f, vWowInc_ = 0.0f, vFlutInc_ = 0.0f;
    float vWowD_ = 0.0f, vFlutD_ = 0.0f;
    uint32_t vThr_ = 0;  // umbral de 32 bits de un evento de crackle por muestra
    float vAmp_ = 0.0f;
    float vCr_[2] = {0, 0};
    float vHissLp_[2] = {0, 0}, vRumLp_[2] = {0, 0};
    float vRumA_ = 0.0f, vHissA_ = 0.0f;
    SvfCoef vHpC_, vLpC_;
    SvfState vHp_[2], vLp_[2];
    float vAge_ = 0.0f, vSatK_ = 1.0f, vCompThr_ = 0.0f, vCompSlope_ = 0.0f, vEnv_ = 0.0f;
};

// --- COMP ----------------------------------------------------------------
class Comp final : public FxBase<Comp, 6> {
public:
    Comp(const FxParams& p, int sr) {
        init(p, sr);
        resetState();
    }
    FxType type() const override { return FxType::Comp; }
    float grDb() const override { return cGr_; }
    void resetState() {
        cEnv_ = 0.0f;
        cGr_ = 0.0f;
    }
    void updateCtl(const FxContext&, double) {
        const double sr = static_cast<double>(rate_);
        cThrDb_ = -cur_[0] * 40.0f;
        const float ratio = std::pow(20.0f, cur_[1]);
        cSlope_ = 1.0f - 1.0f / ratio;
        const double relMs = 30.0 * std::pow(1000.0 / 30.0, static_cast<double>(cur_[2]));
        cRel_ = static_cast<float>(1.0 - std::exp(-1.0 / (relMs * 0.001 * sr)));
        // ATTACK: con el valor por defecto, exactamente los 5 ms fijos de antes.
        const double atkSec = std::fabs(cur_[4] - kCompAtkDef) < 1e-6f ? 0.005 : compAtkMs(cur_[4]) * 0.001;
        cAtk_ = static_cast<float>(1.0 - std::exp(-1.0 / (atkSec * sr)));
        cMakeup_ = std::pow(10.0f, cur_[3] * 24.0f / 20.0f);
        // KNEE: se suma a la rodilla de 6 dB; con 0 es la de siempre (hw = 3, w2 = 12).
        const float kw = kCompKneeBase + cur_[5] * kCompKneeMax;
        cHw_ = 0.5f * kw;
        cW2_ = 2.0f * kw;
    }
    inline void tick(float l, float r, float& wl, float& wr) {
        const float lvl = std::max(std::fabs(l), std::fabs(r));
        cEnv_ += (lvl - cEnv_) * (lvl > cEnv_ ? cAtk_ : cRel_);
        cEnv_ = flush(cEnv_);
        float grDb = 0.0f;
        if (cEnv_ > 1e-6f) {
            const float over = 20.0f * std::log10(cEnv_) - cThrDb_;
            if (over >= cHw_) grDb = cSlope_ * over;  // rodilla de 6 dB (+ KNEE)
            else if (over > -cHw_) grDb = cSlope_ * (over + cHw_) * (over + cHw_) / cW2_;
        }
        cGr_ = grDb;
        const float g = std::exp(-grDb * 0.11512925f) * cMakeup_;
        wl = l * g;
        wr = r * g;
    }

private:
    float cThrDb_ = 0.0f, cSlope_ = 0.0f, cMakeup_ = 1.0f;
    float cAtk_ = 0.0f, cRel_ = 0.0f, cEnv_ = 0.0f;
    float cHw_ = 3.0f, cW2_ = 12.0f, cGr_ = 0.0f;
};

// --- CHORUS (flanger con FDBK alto) --------------------------------------
class Chorus final : public FxBase<Chorus> {
public:
    Chorus(const FxParams& p, int sr) {
        init(p, sr);
        glide_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.050 * static_cast<double>(rate_))));
        size_ = static_cast<int>(0.050f * rateF_) + 8;
        for (auto& b : buf_) b.assign(static_cast<size_t>(size_), 0.0f);
        resetState();
    }
    FxType type() const override { return FxType::Chorus; }
    void resetState() {
        for (auto& b : buf_) std::fill(b.begin(), b.end(), 0.0f);
        w_ = 0;
        ph_ = 0.0f;
        baseInit_ = false;
    }
    void updateCtl(const FxContext&, double) {
        inc_ = static_cast<float>(chorusHz(cur_[0])) / rateF_;
        fb_ = cur_[2] * 0.7f;
        width_ = cur_[3] * 0.5f;  // desfase del LFO derecho: 0..media vuelta
        // Con FDBK alto el retardo base se acorta (de 12 ms a 2,5 ms): suena a flanger.
        const float baseMs = 12.0f - 9.5f * (fb_ / 0.7f);
        baseTgt_ = baseMs * 0.001f * rateF_;
        modTgt_ = cur_[1] * 0.85f * baseTgt_;
        if (!baseInit_) {
            base_ = baseTgt_;
            mod_ = modTgt_;
            baseInit_ = true;
        }
    }
    inline void tick(float l, float r, float& wl, float& wr) {
        base_ += (baseTgt_ - base_) * glide_;
        mod_ += (modTgt_ - mod_) * glide_;
        ph_ += inc_;
        if (ph_ >= 1.0f) ph_ -= 1.0f;
        float pr = ph_ + width_;
        if (pr >= 1.0f) pr -= 1.0f;
        const float maxD = static_cast<float>(size_ - 3);
        float dl = base_ + mod_ * softSine(ph_);
        float dr = base_ + mod_ * softSine(pr);
        dl = dl < 1.0f ? 1.0f : (dl > maxD ? maxD : dl);
        dr = dr < 1.0f ? 1.0f : (dr > maxD ? maxD : dr);
        const float yl = readFrac(buf_[0].data(), size_, w_, dl);
        const float yr = readFrac(buf_[1].data(), size_, w_, dr);
        buf_[0][static_cast<size_t>(w_)] = flush(l + fb_ * yl);
        buf_[1][static_cast<size_t>(w_)] = flush(r + fb_ * yr);
        if (++w_ >= size_) w_ = 0;
        wl = yl;
        wr = yr;
    }

private:
    std::vector<float> buf_[2];
    int size_ = 0, w_ = 0;
    float ph_ = 0.0f, inc_ = 0.0f, fb_ = 0.0f, width_ = 0.0f;
    float base_ = 0.0f, mod_ = 0.0f, baseTgt_ = 0.0f, modTgt_ = 0.0f, glide_ = 0.0f;
    bool baseInit_ = false;
};

// --- DRIVE ---------------------------------------------------------------
class Drive final : public FxBase<Drive> {
public:
    Drive(const FxParams& p, int sr) {
        init(p, sr);
        resetState();
    }
    FxType type() const override { return FxType::Drive; }
    void resetState() {
        tLp_[0] = tLp_[1] = SvfState();
        acc_ = 1.0f;
        hl_ = hr_ = 0.0f;
    }
    void updateCtl(const FxContext&, double) {
        gain_ = std::pow(10.0f, cur_[0] * 30.0f / 20.0f);
        comp_ = std::pow(gain_, -0.25f);
        amount_ = std::min(1.0f, cur_[0] * 10.0f);  // los primeros 3 dB entran suavemente: 0 dB = limpio
        toneOn_ = cur_[1] < 0.995f;
        if (toneOn_) tC_ = svfCoef(static_cast<float>(driveToneHz(cur_[1])), 0.7071f, static_cast<double>(rate_));
        const int bi = stepIndex(tgt_[2], kDriveBitSteps);
        bits_ = bi == 0 ? 0 : 13 - bi;
        const int ri = stepIndex(tgt_[3], kDriveRateSteps);
        rateInc_ = ri == 0 ? 0.0f : std::min(1.0f, kDriveRateHz[ri] / rateF_);
    }
    inline void tick(float l, float r, float& wl, float& wr) {
        float x[2] = {l, r};
        for (int c = 0; c < 2; ++c) {
            if (amount_ > 0.0f) {
                const float s = fastTanh(gain_ * x[c]) * comp_;
                x[c] += (s - x[c]) * amount_;
            }
            if (bits_ > 0) {
                const float L = static_cast<float>(1 << (bits_ - 1));
                float q = std::floor(x[c] * L + 0.5f);
                q = q < -L ? -L : (q > L - 1.0f ? L - 1.0f : q);
                x[c] = q / L;
            }
        }
        if (rateInc_ > 0.0f) {
            acc_ += rateInc_;
            if (acc_ >= 1.0f) {
                acc_ -= 1.0f;
                hl_ = x[0];
                hr_ = x[1];
            }
            x[0] = hl_;
            x[1] = hr_;
        }
        if (toneOn_) {
            x[0] = svfTick(tLp_[0], tC_, FilterType::LP, x[0]);
            x[1] = svfTick(tLp_[1], tC_, FilterType::LP, x[1]);
        }
        wl = x[0];
        wr = x[1];
    }

private:
    float gain_ = 1.0f, comp_ = 1.0f, amount_ = 0.0f;
    bool toneOn_ = false;
    SvfCoef tC_;
    SvfState tLp_[2];
    int bits_ = 0;
    float rateInc_ = 0.0f, acc_ = 1.0f, hl_ = 0.0f, hr_ = 0.0f;
};

// --- EQ (efecto: 3 bandas del Eq3) ---------------------------------------
class EqFx final : public FxEffect {
public:
    EqFx(const FxParams& p, int sr) {
        eq_.prepare(sr);
        apply(p.p, true);
    }
    FxType type() const override { return FxType::Eq; }
    void setParams(const float p[kFxParams]) override { apply(p, false); }
    void reset() override { eq_.reset(); }
    const float* render(const float* in, int frames, const FxContext&) override {
        const size_t n = static_cast<size_t>(frames) * 2;
        std::copy(in, in + n, wet_);
        eq_.process(wet_, frames);
        for (size_t i = 0; i < n; ++i)
            if (!(wet_[i] > -16.0f && wet_[i] < 16.0f)) {  // salvaguarda (NaN o explosion): reinicia el filtro
                eq_.reset();
                std::fill(wet_, wet_ + n, 0.0f);
                break;
            }
        return wet_;
    }

private:
    void apply(const float* p, bool snap) {
        eq_.setTargets(static_cast<float>(eqDb(p[0])), static_cast<float>(eqDb(p[1])), static_cast<float>(eqHz(p[2])),
                       static_cast<float>(eqDb(p[3])), snap);
    }
    Eq3 eq_;
    float wet_[2 * kFxMaxFrames] = {};
};


// --- GEQ 10 / GEQ 31 (ecualizador grafico: un pico RBJ en serie por banda) -----------
// Cada banda a 0 dB (objetivo y valor actual) no se procesa: con todas planas y OUT a 0 dB la salida es la entrada bit a bit.
// La ganancia de cada banda y OUT se suavizan (10 ms) con un contador de 16 muestras propio, asi que una banda que entra o
// sale de 0 dB lo hace con una rampa sin clics y el resultado no depende del troceo del bloque.
class Geq final : public FxEffect {
public:
    Geq(FxType t, const FxParams& p, int sr) : type_(t) {
        rate_ = sr > 8000 ? sr : 48000;
        n_ = geqBandsOf(t);
        hz_ = geqHzOf(t);
        q_ = static_cast<double>(geqQOf(t));
        maxHz_ = kGeqMaxFrac * static_cast<double>(rate_);
        coef_ = static_cast<float>(1.0 - std::exp(-static_cast<double>(kCtl) / (0.010 * static_cast<double>(rate_))));
        apply(p.p, true);
    }
    FxType type() const override { return type_; }
    void setParams(const float p[kFxParams]) override { apply(p, false); }
    void reset() override { resetState(); }
    const float* render(const float* in, int frames, const FxContext&) override {
        const size_t n = static_cast<size_t>(frames) * 2;
        std::copy(in, in + n, wet_);
        process(wet_, frames);
        for (size_t i = 0; i < n; ++i)
            if (!(wet_[i] > -1000.0f && wet_[i] < 1000.0f)) {  // salvaguarda (NaN o explosion): reinicia los filtros
                resetState();
                std::fill(wet_, wet_ + n, 0.0f);
                break;
            }
        return wet_;
    }

private:
    static constexpr int kCtl = 16;
    static constexpr int kMaxBands = 31;
    void resetState() {
        for (auto& b : z_)
            for (auto& c : b) c[0] = c[1] = 0.0f;
        ctl_ = 0;
    }
    void refreshOn() {
        for (int b = 0; b < n_; ++b) {
            const bool on = curDb_[b] != 0.0f || tgtDb_[b] != 0.0f;
            if (on_[b] && !on)
                for (auto& c : z_[b]) c[0] = c[1] = 0.0f;
            on_[b] = on;
        }
        const bool oo = outCur_ != 0.0f || outTgt_ != 0.0f;
        if (outOn_ && !oo) {
            outGain_ = 1.0f;
            outStep_ = 0.0f;
        }
        outOn_ = oo;
    }
    void recalc(int b) {
        double c[5];
        peakCoef(static_cast<double>(hz_[b]), q_, static_cast<double>(curDb_[b]), static_cast<double>(rate_), c);
        for (int k = 0; k < 5; ++k) c_[b][k] = static_cast<float>(c[k]);
    }
    void apply(const float* p, bool snap) {
        bool wasOn[kMaxBands];
        for (int b = 0; b < n_; ++b) wasOn[b] = on_[b];
        for (int b = 0; b < n_; ++b) tgtDb_[b] = static_cast<double>(hz_[b]) > maxHz_ ? 0.0f : static_cast<float>(geqDb(p[b]));
        outTgt_ = static_cast<float>(geqDb(p[n_]));
        if (snap) {
            for (int b = 0; b < n_; ++b) curDb_[b] = tgtDb_[b];
            outCur_ = outTgt_;
            outGain_ = std::pow(10.0f, outCur_ / 20.0f);
            outStep_ = 0.0f;
        }
        refreshOn();
        for (int b = 0; b < n_; ++b)
            if (on_[b] && (snap || !wasOn[b])) recalc(b);
    }
    void ctlTick() {
        for (int b = 0; b < n_; ++b) {
            if (curDb_[b] == tgtDb_[b]) continue;
            curDb_[b] += (tgtDb_[b] - curDb_[b]) * coef_;
            if (std::fabs(tgtDb_[b] - curDb_[b]) < 0.005f) curDb_[b] = tgtDb_[b];
            recalc(b);
        }
        if (outCur_ != outTgt_) {
            outCur_ += (outTgt_ - outCur_) * coef_;
            if (std::fabs(outTgt_ - outCur_) < 0.005f) outCur_ = outTgt_;
        }
        refreshOn();
        if (outOn_) outStep_ = (std::pow(10.0f, outCur_ / 20.0f) - outGain_) * (1.0f / static_cast<float>(kCtl));
    }
    void process(float* buf, int frames) {
        bool any = outOn_;
        for (int b = 0; b < n_ && !any; ++b) any = on_[b];
        if (!any || frames <= 0) return;
        int i = 0;
        while (i < frames) {
            if (ctl_ <= 0) {
                ctl_ = kCtl;
                ctlTick();
            }
            const int n = std::min(frames - i, ctl_);
            float* p = buf + 2 * static_cast<size_t>(i);
            for (int b = 0; b < n_; ++b) {
                if (!on_[b]) continue;
                const float b0 = c_[b][0], b1 = c_[b][1], b2 = c_[b][2], a1 = c_[b][3], a2 = c_[b][4];
                for (int ch = 0; ch < 2; ++ch) {
                    float z1 = z_[b][ch][0], z2 = z_[b][ch][1];
                    for (int k = 0; k < n; ++k) {
                        const float x = p[2 * k + ch];
                        const float y = b0 * x + z1;
                        z1 = b1 * x - a1 * y + z2;
                        z2 = b2 * x - a2 * y;
                        p[2 * k + ch] = y;
                    }
                    z_[b][ch][0] = flush(z1);
                    z_[b][ch][1] = flush(z2);
                }
            }
            if (outOn_)
                for (int k = 0; k < n; ++k) {
                    p[2 * k] *= outGain_;
                    p[2 * k + 1] *= outGain_;
                    outGain_ += outStep_;
                }
            ctl_ -= n;
            i += n;
        }
    }

    FxType type_;
    int rate_ = 48000;
    int n_ = 0;
    const float* hz_ = nullptr;
    double q_ = 1.0, maxHz_ = 0.0;
    float coef_ = 0.03f;
    float tgtDb_[kMaxBands] = {}, curDb_[kMaxBands] = {};
    bool on_[kMaxBands] = {};
    float outTgt_ = 0.0f, outCur_ = 0.0f, outGain_ = 1.0f, outStep_ = 0.0f;
    bool outOn_ = false;
    float c_[kMaxBands][5] = {};
    float z_[kMaxBands][2][2] = {};
    int ctl_ = 0;
    float wet_[2 * kFxMaxFrames] = {};
};

// --- LIMIT (limitador con anticipacion y techo verdadero) ------------------------------
// La entrada (con GAIN) pasa por una linea de retardo de N muestras (1,5 ms). Para cada muestra, la ganancia necesaria es
// min(1, techo / pico). Un minimo deslizante sobre N + 1 muestras, una relajacion de un polo (RELEASE) que nunca supera ese
// minimo y una media movil de N muestras (la rampa de ataque, lineal y suave) dan una ganancia G que, aplicada a la muestra
// ya retardada, es <= techo / pico en cada muestra: ningun pico pasa del techo a la tasa interna. Con G = 1 la salida es la
// entrada retardada N muestras (limpia).
class Limit final : public FxBase<Limit, 3> {
public:
    Limit(const FxParams& p, int sr) {
        init(p, sr);
        n_ = std::max(8, static_cast<int>(std::lround(kLimitLookMs * 0.001 * static_cast<double>(rate_))));
        w_ = n_ + 1;
        cap_ = w_ + 2;
        dly_.assign(static_cast<size_t>(n_) * 2, 0.0f);
        dqVal_.assign(static_cast<size_t>(cap_), 1.0f);
        dqIdx_.assign(static_cast<size_t>(cap_), 0);
        bx_.assign(static_cast<size_t>(n_), 1.0f);
        invN_ = 1.0 / static_cast<double>(n_);
        resetState();
        updateCtl(FxContext(), 0.0);
    }
    FxType type() const override { return FxType::Limit; }
    float grDb() const override { return grDb_; }
    int latencySamples() const override { return n_; }
    void resetState() {
        std::fill(dly_.begin(), dly_.end(), 0.0f);
        std::fill(bx_.begin(), bx_.end(), 1.0f);
        dw_ = 0;
        head_ = 0;
        cnt_ = 0;
        t_ = 0;
        bp_ = 0;
        sum_ = static_cast<double>(n_);
        env_ = 1.0f;
        minG_ = 1.0f;
        grDb_ = 0.0f;
    }
    void updateCtl(const FxContext&, double) {
        gain_ = std::pow(10.0f, cur_[0] * kLimitMaxGainDb / 20.0f);
        ceil_ = std::pow(10.0f, (kLimitCeilMinDb * (1.0f - cur_[1])) / 20.0f) * 0.9999f;  // margen de redondeo (-0,001 dB)
        const double relMs = limitRelMs(cur_[2]);
        rel_ = static_cast<float>(1.0 - std::exp(-1.0 / (relMs * 0.001 * static_cast<double>(rate_))));
        grDb_ = minG_ < 1.0f ? -20.0f * std::log10(minG_) : 0.0f;
        minG_ = 1.0f;
    }
    inline void tick(float l, float r, float& wl, float& wr) {
        const float xl = l * gain_, xr = r * gain_;
        const float pk = std::max(std::fabs(xl), std::fabs(xr));
        const float need = pk > ceil_ ? ceil_ / pk : 1.0f;
        // Minimo deslizante de `need` sobre las ultimas w_ muestras.
        while (cnt_ > 0) {
            int bk = head_ + cnt_ - 1;
            if (bk >= cap_) bk -= cap_;
            if (dqVal_[static_cast<size_t>(bk)] < need) break;
            --cnt_;
        }
        int pos = head_ + cnt_;
        if (pos >= cap_) pos -= cap_;
        dqVal_[static_cast<size_t>(pos)] = need;
        dqIdx_[static_cast<size_t>(pos)] = t_;
        ++cnt_;
        while (dqIdx_[static_cast<size_t>(head_)] <= t_ - w_) {
            if (++head_ >= cap_) head_ = 0;
            --cnt_;
        }
        ++t_;
        const float m = dqVal_[static_cast<size_t>(head_)];
        // Relajacion: baja a `m` de golpe y vuelve a 1 con un polo.
        const float rec = env_ + (1.0f - env_) * rel_;
        env_ = m < rec ? m : rec;
        // Media movil de n_ muestras = rampa de ataque.
        sum_ += static_cast<double>(env_) - static_cast<double>(bx_[static_cast<size_t>(bp_)]);
        bx_[static_cast<size_t>(bp_)] = env_;
        if (++bp_ >= n_) bp_ = 0;
        const float g = static_cast<float>(sum_ * invN_);
        // Linea de retardo de la senal con ganancia.
        float* d = &dly_[static_cast<size_t>(dw_) * 2];
        const float dl = d[0], dr = d[1];
        d[0] = xl;
        d[1] = xr;
        if (++dw_ >= n_) dw_ = 0;
        float yl = dl * g, yr = dr * g;
        yl = yl > ceil_ ? ceil_ : (yl < -ceil_ ? -ceil_ : yl);  // red de seguridad (techo que baja con muestras ya dentro)
        yr = yr > ceil_ ? ceil_ : (yr < -ceil_ ? -ceil_ : yr);
        if (g < minG_) minG_ = g;
        wl = yl;
        wr = yr;
    }

private:
    int n_ = 72, w_ = 73, cap_ = 75;
    std::vector<float> dly_, dqVal_, bx_;
    std::vector<int64_t> dqIdx_;
    int dw_ = 0, head_ = 0, cnt_ = 0, bp_ = 0;
    int64_t t_ = 0;
    double sum_ = 0.0, invN_ = 0.0;
    float env_ = 1.0f, minG_ = 1.0f, grDb_ = 0.0f;
    float gain_ = 1.0f, ceil_ = 1.0f, rel_ = 0.001f;
};

}  // namespace

std::unique_ptr<FxEffect> fxCreate(const FxParams& p, int sampleRate) {
    switch (p.type) {
        case FxType::Delay: return std::unique_ptr<FxEffect>(new Delay(p, sampleRate));
        case FxType::Reverb: return std::unique_ptr<FxEffect>(new Reverb(p, sampleRate));
        case FxType::Filter: return std::unique_ptr<FxEffect>(new Filter(p, sampleRate));
        case FxType::Vinyl: return std::unique_ptr<FxEffect>(new Vinyl(p, sampleRate));
        case FxType::Comp: return std::unique_ptr<FxEffect>(new Comp(p, sampleRate));
        case FxType::Eq: return std::unique_ptr<FxEffect>(new EqFx(p, sampleRate));
        case FxType::Chorus: return std::unique_ptr<FxEffect>(new Chorus(p, sampleRate));
        case FxType::Drive: return std::unique_ptr<FxEffect>(new Drive(p, sampleRate));
        case FxType::Geq10:
        case FxType::Geq31: return std::unique_ptr<FxEffect>(new Geq(p.type, p, sampleRate));
        case FxType::Limit: return std::unique_ptr<FxEffect>(new Limit(p, sampleRate));
        case FxType::Off: break;
    }
    return nullptr;
}

void fxGeqResponse(FxType t, const float* params, const float* freqs, float* outDb, int n, int sampleRate) {
    if (!outDb || n <= 0) return;
    const int nb = geqBandsOf(t);
    if (nb == 0 || !params || !freqs) {
        for (int i = 0; i < n; ++i) outDb[i] = 0.0f;
        return;
    }
    const double sr = sampleRate > 8000 ? static_cast<double>(sampleRate) : 48000.0;
    double c[31][5];
    int act[31];
    int na = 0;
    for (int b = 0; b < nb; ++b) {
        if (static_cast<double>(geqHzOf(t)[b]) > kGeqMaxFrac * sr) continue;
        const double db = geqDb(params[b]);
        if (db == 0.0) continue;
        peakCoef(static_cast<double>(geqHzOf(t)[b]), static_cast<double>(geqQOf(t)), db, sr, c[na]);
        act[na++] = b;
    }
    const double outG = geqDb(params[nb]);
    for (int i = 0; i < n; ++i) {
        const double w = 2.0 * kPi * static_cast<double>(freqs[i]) / sr;
        const double c1 = std::cos(w), s1 = std::sin(w), c2 = std::cos(2.0 * w), s2 = std::sin(2.0 * w);
        double db = outG;
        for (int k = 0; k < na; ++k) {
            const double nr = c[k][0] + c[k][1] * c1 + c[k][2] * c2, ni = -(c[k][1] * s1 + c[k][2] * s2);
            const double dr = 1.0 + c[k][3] * c1 + c[k][4] * c2, di = -(c[k][3] * s1 + c[k][4] * s2);
            const double den = dr * dr + di * di;
            if (den > 1e-30) db += 10.0 * std::log10((nr * nr + ni * ni) / den);
        }
        outDb[i] = static_cast<float>(db);
    }
}

// ---------------------------------------------------------------------------
// FxUnit
// ---------------------------------------------------------------------------
FxUnit::FxUnit() = default;

void FxUnit::prepare(int sampleRate) {
    rate_ = sampleRate > 8000 ? sampleRate : 48000;
    const double sr = static_cast<double>(rate_);
    pCoef_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.010 * sr)));
    fadeStep_ = static_cast<float>(1.0 / (0.008 * sr));
}

void FxUnit::install(std::unique_ptr<FxEffect> eff, const FxParams& p, bool immediate) {
    mixTgt_ = clamp01(p.mix);
    if (immediate) {  // control / audio parado: se destruye aqui
        old_.reset();
        cur_ = std::move(eff);
        fn_ = cur_ ? 1.0f : 0.0f;
        fo_ = 0.0f;
        mixCur_ = mixTgt_;
        return;
    }
    if (!cur_ && !old_) mixCur_ = mixTgt_;  // slot vacio: el mix entra ya (no hay nada que suavizar)
    if (old_) {  // otro cambio antes de acabar el fundido anterior: el viejo se retira ya
        if (retired_) retired_.reset();
        retired_ = std::move(old_);
    }
    if (cur_) {
        old_ = std::move(cur_);
        fo_ = fn_;
    } else {
        fo_ = 0.0f;
    }
    cur_ = std::move(eff);
    fn_ = 0.0f;
}

void FxUnit::update(const FxParams& p) {
    mixTgt_ = clamp01(p.mix);
    if (cur_) cur_->setParams(p.p);
}

void FxUnit::setParams(const FxParams& in, bool immediate) {
    FxParams p = in;
    if (static_cast<uint8_t>(p.type) >= static_cast<uint8_t>(kFxTypeCount)) p.type = FxType::Off;
    for (float& v : p.p) v = clamp01(v);
    p.mix = clamp01(p.mix);
    if (p.type == type() && !immediate) {
        update(p);
        return;
    }
    install(fxCreate(p, rate_), p, immediate);
}

void FxUnit::reset() {
    if (cur_) cur_->reset();
}

void FxUnit::settle() {
    mixCur_ = mixTgt_;
    if (cur_) fn_ = 1.0f;
    if (old_) {
        fo_ = 0.0f;
        if (!retired_) retired_ = std::move(old_);
    }
}

void FxUnit::clear() {
    cur_.reset();
    old_.reset();
    retired_.reset();
    mixTgt_ = mixCur_ = 1.0f;
    fn_ = 1.0f;
    fo_ = 0.0f;
}

void FxUnit::exchange(FxUnit& o) {
    cur_.swap(o.cur_);
    old_.swap(o.old_);
    retired_.swap(o.retired_);
    std::swap(mixTgt_, o.mixTgt_);
    std::swap(mixCur_, o.mixCur_);
    std::swap(fn_, o.fn_);
    std::swap(fo_, o.fo_);
}

void FxUnit::process(const float* in, float* out, int frames, const FxContext& ctx, float gain0, float gainStep) {
    if (frames <= 0) return;
    const size_t total = static_cast<size_t>(frames) * 2;
    if (!cur_ && !old_) {
        if (in != out) std::copy(in, in + total, out);
        return;
    }
    FxContext c = ctx;
    for (int pos = 0; pos < frames; pos += kFxMaxFrames) {
        const int n = std::min(kFxMaxFrames, frames - pos);
        c.tick = ctx.tick + static_cast<double>(pos) * ctx.ticksPerSample;
        const float* ip = in + 2 * static_cast<size_t>(pos);
        float* op = out + 2 * static_cast<size_t>(pos);
        const float* wn = cur_ ? cur_->render(ip, n, c) : nullptr;
        const float* wo = old_ ? old_->render(ip, n, c) : nullptr;
        for (int i = 0; i < n; ++i) {
            const float md = mixTgt_ - mixCur_;
            mixCur_ = std::fabs(md) < 1e-6f ? mixTgt_ : mixCur_ + md * pCoef_;
            if (cur_ && fn_ < 1.0f) fn_ = std::min(1.0f, fn_ + fadeStep_);
            if (fo_ > 0.0f) fo_ = std::max(0.0f, fo_ - fadeStep_);
            const float g = gain0 + gainStep * static_cast<float>(pos + i);
            const float m = mixCur_ * g;
            const size_t o = static_cast<size_t>(i) * 2;
            float wetL = 0.0f, wetR = 0.0f;
            float wsum = 0.0f;
            if (wn) {
                wetL += fn_ * wn[o];
                wetR += fn_ * wn[o + 1];
                wsum += fn_;
            }
            if (wo) {
                wetL += fo_ * wo[o];
                wetR += fo_ * wo[o + 1];
                wsum += fo_;
            }
            const float dry = 1.0f - m * wsum;
            const float il = ip[o], ir = ip[o + 1];
            op[o] = il * dry + m * wetL;
            op[o + 1] = ir * dry + m * wetR;
        }
        if (old_ && fo_ <= 0.0f && !retired_) retired_ = std::move(old_);
    }
}

// ---------------------------------------------------------------------------
// FxChain
// ---------------------------------------------------------------------------
void FxChain::prepare(int sampleRate, int slots) {
    slots_ = slots < 1 ? 1 : (slots > kFxMaxSlots ? kFxMaxSlots : slots);
    rate_ = sampleRate > 8000 ? sampleRate : 48000;
    swapLen_ = std::max(1, static_cast<int>(0.004 * rate_));
    swapPending_ = false;
    swapPhase_ = 0;
    for (auto& u : units_) {
        u.clear();
        u.prepare(rate_);
    }
}

void FxChain::settle() {
    if (swapPending_) {
        units_[swapA_].exchange(units_[swapB_]);
        swapPending_ = false;
        swapPhase_ = 0;
    }
    for (int i = 0; i < slots_; ++i) units_[i].settle();
}

void FxChain::requestSwap(int a, int b) {
    if (a < 0 || b < 0 || a >= slots_ || b >= slots_ || a == b) return;
    if (swapPending_) {  // termina el anterior de golpe
        units_[swapA_].exchange(units_[swapB_]);
        swapPending_ = false;
    }
    if (!units_[a].active() && !units_[b].active()) return;  // nada que oir
    if (!units_[a].active() || !units_[b].active()) {
        // Un lado vacio: el otro simplemente cambia de sitio; se hace con el mismo dip.
    }
    swapA_ = a;
    swapB_ = b;
    swapPhase_ = 1;
    swapLeft_ = swapLen_;
    swapPending_ = true;
}

void FxChain::processRaw(const float* in, float* out, int frames, const FxContext& ctx, float g0, float gStep) {
    const float* src = in;
    bool any = false;
    for (int i = 0; i < slots_; ++i) {
        FxUnit& u = units_[i];
        if (!u.active()) continue;
        if (swapPending_ && (i == swapA_ || i == swapB_)) u.process(src, out, frames, ctx, g0, gStep);
        else u.process(src, out, frames, ctx);
        src = out;
        any = true;
    }
    if (!any && in != out) std::copy(in, in + static_cast<size_t>(frames) * 2, out);
}

void FxChain::process(const float* in, float* out, int frames, const FxContext& ctx) {
    if (frames <= 0) return;
    if (!swapPending_) {
        processRaw(in, out, frames, ctx, 1.0f, 0.0f);
        return;
    }
    const float inv = 1.0f / static_cast<float>(swapLen_);
    int done = 0;
    while (done < frames) {
        if (!swapPending_) {
            FxContext c = ctx;
            c.tick += static_cast<double>(done) * ctx.ticksPerSample;
            processRaw(in + 2 * static_cast<size_t>(done), out + 2 * static_cast<size_t>(done), frames - done, c, 1.0f, 0.0f);
            return;
        }
        const int n = std::min(frames - done, swapLeft_);
        FxContext c = ctx;
        c.tick += static_cast<double>(done) * ctx.ticksPerSample;
        if (swapPhase_ == 1) processRaw(in + 2 * static_cast<size_t>(done), out + 2 * static_cast<size_t>(done), n, c,
                                        static_cast<float>(swapLeft_) * inv, -inv);
        else processRaw(in + 2 * static_cast<size_t>(done), out + 2 * static_cast<size_t>(done), n, c,
                        static_cast<float>(swapLen_ - swapLeft_) * inv, inv);
        done += n;
        swapLeft_ -= n;
        if (swapLeft_ <= 0) {
            if (swapPhase_ == 1) {
                units_[swapA_].exchange(units_[swapB_]);
                swapPhase_ = 2;
                swapLeft_ = swapLen_;
            } else {
                swapPending_ = false;
                swapPhase_ = 0;
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Eq3
// ---------------------------------------------------------------------------
void Eq3::prepare(int sampleRate) {
    rate_ = sampleRate > 8000 ? sampleRate : 48000;
    coef_ = static_cast<float>(1.0 - std::exp(-static_cast<double>(kCtl) / (0.010 * static_cast<double>(rate_))));
    for (int b = 0; b < 3; ++b) tgtDb_[b] = curDb_[b] = 0.0f;
    tgtHz_ = curHz_ = 1000.0f;
    reset();
    refreshOn();
}

void Eq3::reset() {
    for (auto& b : z_)
        for (auto& c : b) c[0] = c[1] = 0.0f;
    ctl_ = 0;
}

void Eq3::refreshOn() {
    for (int b = 0; b < 3; ++b) {
        const bool on = curDb_[b] != 0.0f || tgtDb_[b] != 0.0f;
        if (on_[b] && !on)
            for (auto& c : z_[b]) c[0] = c[1] = 0.0f;
        on_[b] = on;
    }
}

void Eq3::setTargets(float lowDb, float midDb, float midHz, float highDb, bool snap) {
    auto cl = [](float v, float lo, float hi) { return !(v == v) ? 0.0f : (v < lo ? lo : (v > hi ? hi : v)); };
    tgtDb_[0] = cl(lowDb, -kMaxDb, kMaxDb);
    tgtDb_[1] = cl(midDb, -kMaxDb, kMaxDb);
    tgtDb_[2] = cl(highDb, -kMaxDb, kMaxDb);
    tgtHz_ = cl(midHz, 200.0f, 8000.0f);
    if (tgtHz_ < 200.0f) tgtHz_ = 200.0f;
    const bool wasOn[3] = {on_[0], on_[1], on_[2]};
    if (snap) {
        for (int b = 0; b < 3; ++b) curDb_[b] = tgtDb_[b];
        curHz_ = tgtHz_;
    }
    refreshOn();
    for (int b = 0; b < 3; ++b)
        if (on_[b] && (snap || !wasOn[b])) recalc(b);
}

void Eq3::recalc(int band) {
    const double sr = static_cast<double>(rate_);
    const double db = static_cast<double>(curDb_[band]);
    const double A = std::pow(10.0, db / 40.0);
    double f0 = band == 0 ? static_cast<double>(kLowHz) : (band == 2 ? static_cast<double>(kHighHz) : static_cast<double>(curHz_));
    f0 = std::min(f0, 0.45 * sr);
    const double w0 = 2.0 * kPi * f0 / sr;
    const double cs = std::cos(w0), sn = std::sin(w0);
    double b0, b1, b2, a0, a1, a2;
    if (band == 1) {
        const double alpha = sn / (2.0 * static_cast<double>(kMidQ));
        b0 = 1.0 + alpha * A;
        b1 = -2.0 * cs;
        b2 = 1.0 - alpha * A;
        a0 = 1.0 + alpha / A;
        a1 = -2.0 * cs;
        a2 = 1.0 - alpha / A;
    } else {
        const double alpha = sn * 0.70710678118654752;  // shelf con S = 1
        const double tsa = 2.0 * std::sqrt(A) * alpha;
        if (band == 0) {
            b0 = A * ((A + 1.0) - (A - 1.0) * cs + tsa);
            b1 = 2.0 * A * ((A - 1.0) - (A + 1.0) * cs);
            b2 = A * ((A + 1.0) - (A - 1.0) * cs - tsa);
            a0 = (A + 1.0) + (A - 1.0) * cs + tsa;
            a1 = -2.0 * ((A - 1.0) + (A + 1.0) * cs);
            a2 = (A + 1.0) + (A - 1.0) * cs - tsa;
        } else {
            b0 = A * ((A + 1.0) + (A - 1.0) * cs + tsa);
            b1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cs);
            b2 = A * ((A + 1.0) + (A - 1.0) * cs - tsa);
            a0 = (A + 1.0) - (A - 1.0) * cs + tsa;
            a1 = 2.0 * ((A - 1.0) - (A + 1.0) * cs);
            a2 = (A + 1.0) - (A - 1.0) * cs - tsa;
        }
    }
    const double inv = 1.0 / a0;
    c_[band][0] = static_cast<float>(b0 * inv);
    c_[band][1] = static_cast<float>(b1 * inv);
    c_[band][2] = static_cast<float>(b2 * inv);
    c_[band][3] = static_cast<float>(a1 * inv);
    c_[band][4] = static_cast<float>(a2 * inv);
}

void Eq3::process(float* buf, int frames) {
    if (!(on_[0] | on_[1] | on_[2]) || frames <= 0) return;
    int i = 0;
    while (i < frames) {
        if (ctl_ <= 0) {
            ctl_ = kCtl;
            for (int b = 0; b < 3; ++b) {
                if (curDb_[b] == tgtDb_[b]) continue;
                curDb_[b] += (tgtDb_[b] - curDb_[b]) * coef_;
                if (std::fabs(tgtDb_[b] - curDb_[b]) < 0.005f) curDb_[b] = tgtDb_[b];
                recalc(b);
            }
            if (curHz_ != tgtHz_) {
                const float lr = std::log2(tgtHz_ / curHz_);
                curHz_ = std::fabs(lr) < 0.001f ? tgtHz_ : curHz_ * std::exp2(lr * coef_);
                if (on_[1]) recalc(1);
            }
            refreshOn();
        }
        const int n = std::min(frames - i, ctl_);
        float* p = buf + 2 * static_cast<size_t>(i);
        for (int b = 0; b < 3; ++b) {
            if (!on_[b]) continue;
            const float b0 = c_[b][0], b1 = c_[b][1], b2 = c_[b][2], a1 = c_[b][3], a2 = c_[b][4];
            for (int ch = 0; ch < 2; ++ch) {
                float z1 = z_[b][ch][0], z2 = z_[b][ch][1];
                for (int k = 0; k < n; ++k) {
                    const float x = p[2 * k + ch];
                    const float y = b0 * x + z1;
                    z1 = b1 * x - a1 * y + z2;
                    z2 = b2 * x - a2 * y;
                    p[2 * k + ch] = y;
                }
                z_[b][ch][0] = flush(z1);
                z_[b][ch][1] = flush(z2);
            }
        }
        ctl_ -= n;
        i += n;
    }
}

// ---------------------------------------------------------------------------
// EQ parametrico del canal (PadEq / ParamEq)
// ---------------------------------------------------------------------------
static EqBand eqDefaultBand(int i) {
    EqBand b;
    switch (i) {
        case 0: b.type = EqType::LowShelf; b.freq = 100.0f; b.q = 0.7071f; break;
        case 1: b.type = EqType::Bell; b.freq = 400.0f; b.q = 1.0f; break;
        case 2: b.type = EqType::Bell; b.freq = 2500.0f; b.q = 1.0f; break;
        default: b.type = EqType::HighShelf; b.freq = 8000.0f; b.q = 0.7071f; break;
    }
    return b;
}

void PadEq::setDefaultBand(int i) { band[i] = eqDefaultBand(i); }

void PadEq::setDefaults() {
    on = true;
    for (int i = 0; i < kEqBands; ++i) setDefaultBand(i);
}

const char* eqTypeId(EqType t) {
    static const char* const n[kEqTypes] = {"lowcut", "lowshelf", "bell", "highshelf", "highcut", "notch"};
    const int i = static_cast<int>(t);
    return i >= 0 && i < kEqTypes ? n[i] : "bell";
}

bool eqTypeFromId(const std::string& id, EqType& out) {
    for (int i = 0; i < kEqTypes; ++i)
        if (id == eqTypeId(static_cast<EqType>(i))) {
            out = static_cast<EqType>(i);
            return true;
        }
    return false;
}

const char* eqTypeName(EqType t) {
    static const char* const n[kEqTypes] = {"LOW CUT", "LOW SHELF", "BELL", "HIGH SHELF", "HIGH CUT", "NOTCH"};
    const int i = static_cast<int>(t);
    return i >= 0 && i < kEqTypes ? n[i] : "BELL";
}

const char* eqTypeShort(EqType t) {
    static const char* const n[kEqTypes] = {"LCUT", "LSH", "BELL", "HSH", "HCUT", "NTCH"};
    const int i = static_cast<int>(t);
    return i >= 0 && i < kEqTypes ? n[i] : "BELL";
}

void eqSanitize(PadEq& e) {
    auto cl = [](float v, float lo, float hi, float def) { return !(v == v) ? def : (v < lo ? lo : (v > hi ? hi : v)); };
    for (int i = 0; i < kEqBands; ++i) {
        const EqBand d = eqDefaultBand(i);
        EqBand& b = e.band[i];
        if (static_cast<int>(b.type) >= kEqTypes) b.type = d.type;
        b.freq = cl(b.freq, kEqMinHz, kEqMaxHz, d.freq);
        b.gainDb = cl(b.gainDb, -kEqMaxDb, kEqMaxDb, 0.0f);
        b.q = cl(b.q, kEqMinQ, kEqMaxQ, d.q);
    }
}

bool eqBandNeeded(const EqBand& b) {
    return b.on && (!eqTypeHasGain(b.type) || std::fabs(b.gainDb) > 0.005f);
}

bool eqIsFlat(const PadEq& e) {
    if (!e.on) return true;
    for (const EqBand& b : e.band)
        if (eqBandNeeded(b)) return false;
    return true;
}

void eqBandCoefs(const EqBand& bd, double sr, double out[5]) {
    const double fmax = 0.45 * sr;
    double f0 = static_cast<double>(bd.freq);
    f0 = f0 < static_cast<double>(kEqMinHz) ? static_cast<double>(kEqMinHz) : (f0 > fmax ? fmax : f0);
    const double q = std::min(std::max(static_cast<double>(bd.q), static_cast<double>(kEqMinQ)), static_cast<double>(kEqMaxQ));
    const double w0 = 2.0 * kPi * f0 / sr;
    const double cs = std::cos(w0), sn = std::sin(w0);
    const double alpha = sn / (2.0 * q);
    const double db = std::min(std::max(static_cast<double>(bd.gainDb), -static_cast<double>(kEqMaxDb)), static_cast<double>(kEqMaxDb));
    const double A = std::pow(10.0, db / 40.0);
    double b0 = 1, b1 = 0, b2 = 0, a0 = 1, a1 = 0, a2 = 0;
    switch (bd.type) {
        case EqType::LowCut:
            b0 = (1.0 + cs) * 0.5;
            b1 = -(1.0 + cs);
            b2 = b0;
            a0 = 1.0 + alpha;
            a1 = -2.0 * cs;
            a2 = 1.0 - alpha;
            break;
        case EqType::HighCut:
            b0 = (1.0 - cs) * 0.5;
            b1 = 1.0 - cs;
            b2 = b0;
            a0 = 1.0 + alpha;
            a1 = -2.0 * cs;
            a2 = 1.0 - alpha;
            break;
        case EqType::Notch:
            b0 = 1.0;
            b1 = -2.0 * cs;
            b2 = 1.0;
            a0 = 1.0 + alpha;
            a1 = -2.0 * cs;
            a2 = 1.0 - alpha;
            break;
        case EqType::Bell:
            b0 = 1.0 + alpha * A;
            b1 = -2.0 * cs;
            b2 = 1.0 - alpha * A;
            a0 = 1.0 + alpha / A;
            a1 = -2.0 * cs;
            a2 = 1.0 - alpha / A;
            break;
        case EqType::LowShelf: {
            const double tsa = 2.0 * std::sqrt(A) * alpha;
            b0 = A * ((A + 1.0) - (A - 1.0) * cs + tsa);
            b1 = 2.0 * A * ((A - 1.0) - (A + 1.0) * cs);
            b2 = A * ((A + 1.0) - (A - 1.0) * cs - tsa);
            a0 = (A + 1.0) + (A - 1.0) * cs + tsa;
            a1 = -2.0 * ((A - 1.0) + (A + 1.0) * cs);
            a2 = (A + 1.0) + (A - 1.0) * cs - tsa;
            break;
        }
        case EqType::HighShelf: {
            const double tsa = 2.0 * std::sqrt(A) * alpha;
            b0 = A * ((A + 1.0) + (A - 1.0) * cs + tsa);
            b1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cs);
            b2 = A * ((A + 1.0) + (A - 1.0) * cs - tsa);
            a0 = (A + 1.0) - (A - 1.0) * cs + tsa;
            a1 = 2.0 * ((A - 1.0) - (A + 1.0) * cs);
            a2 = (A + 1.0) - (A - 1.0) * cs - tsa;
            break;
        }
    }
    const double inv = 1.0 / a0;
    out[0] = b0 * inv;
    out[1] = b1 * inv;
    out[2] = b2 * inv;
    out[3] = a1 * inv;
    out[4] = a2 * inv;
}

double eqResponseDb(const PadEq& e, double hz, double sr) {
    if (!e.on) return 0.0;
    const double w = 2.0 * kPi * hz / sr;
    const double c1 = std::cos(w), s1 = std::sin(w), c2 = std::cos(2.0 * w), s2 = std::sin(2.0 * w);
    double db = 0.0;
    for (const EqBand& b : e.band) {
        if (!eqBandNeeded(b)) continue;
        double c[5];
        eqBandCoefs(b, sr, c);
        // H(e^jw) = (b0 + b1 z^-1 + b2 z^-2) / (1 + a1 z^-1 + a2 z^-2)
        const double nr = c[0] + c[1] * c1 + c[2] * c2, ni = -(c[1] * s1 + c[2] * s2);
        const double dr = 1.0 + c[3] * c1 + c[4] * c2, di = -(c[3] * s1 + c[4] * s2);
        const double n2 = nr * nr + ni * ni, d2 = dr * dr + di * di;
        db += 10.0 * std::log10(std::max(n2, 1e-30) / std::max(d2, 1e-30));
    }
    return db;
}

void ParamEq::prepare(int sampleRate) {
    rate_ = sampleRate > 8000 ? sampleRate : 48000;
    coef_ = static_cast<float>(1.0 - std::exp(-static_cast<double>(kCtl) / (0.010 * static_cast<double>(rate_))));
    mStep_ = static_cast<float>(1.0 / (0.006 * static_cast<double>(rate_)));
    for (Band& b : b_) b = Band();
    ctl_ = 0;
}

void ParamEq::reset() {
    for (Band& b : b_) {
        for (auto& c : b.z) c[0] = c[1] = 0.0f;
    }
    ctl_ = 0;
}

void ParamEq::setTargets(const PadEq& in, bool snap) {
    PadEq e = in;
    eqSanitize(e);
    for (int i = 0; i < kEqBands; ++i) {
        Band& b = b_[i];
        b.tgt = e.band[i];
        b.tgt.on = e.on && e.band[i].on;
        b.wanted = eqBandNeeded(b.tgt);
        if (snap) {
            if (b.wanted) {
                activate(b);
                b.m = b.mTgt = 1.0f;
            } else {
                b.act = false;
                b.m = b.mTgt = 0.0f;
                for (auto& c : b.z) c[0] = c[1] = 0.0f;
            }
        }
    }
}

void ParamEq::activate(Band& b) {
    b.curType = b.tgt.type;
    b.curFreq = b.tgt.freq;
    b.curGain = b.tgt.gainDb;
    b.curQ = b.tgt.q;
    for (auto& c : b.z) c[0] = c[1] = 0.0f;
    b.act = true;
    recalc(b);
}

void ParamEq::recalc(Band& b) {
    EqBand e;
    e.type = b.curType;
    e.freq = b.curFreq;
    e.gainDb = b.curGain;
    e.q = b.curQ;
    double c[5];
    eqBandCoefs(e, static_cast<double>(rate_), c);
    for (int k = 0; k < 5; ++k) b.c[k] = static_cast<float>(c[k]);
}

void ParamEq::tick() {
    for (Band& b : b_) {
        bool want = b.wanted;
        if (b.act && want && b.tgt.type != b.curType) want = false;  // cambio de tipo: sale el viejo y vuelve a entrar el nuevo
        if (want && !b.act) {
            activate(b);
            b.m = 0.0f;
        }
        b.mTgt = want ? 1.0f : 0.0f;
        if (!b.act) continue;
        bool ch = false;
        if (b.curGain != b.tgt.gainDb) {
            b.curGain += (b.tgt.gainDb - b.curGain) * coef_;
            if (std::fabs(b.tgt.gainDb - b.curGain) < 0.005f) b.curGain = b.tgt.gainDb;
            ch = true;
        }
        if (b.curFreq != b.tgt.freq) {
            const float lr = std::log2(b.tgt.freq / b.curFreq);
            b.curFreq = std::fabs(lr) < 0.001f ? b.tgt.freq : b.curFreq * std::exp2(lr * coef_);
            ch = true;
        }
        if (b.curQ != b.tgt.q) {
            b.curQ += (b.tgt.q - b.curQ) * coef_;
            if (std::fabs(b.tgt.q - b.curQ) < 0.001f) b.curQ = b.tgt.q;
            ch = true;
        }
        if (ch && b.curType == b.tgt.type) recalc(b);
    }
}

void ParamEq::runBand(Band& b, float* p, int n) {
    const float b0 = b.c[0], b1 = b.c[1], b2 = b.c[2], a1 = b.c[3], a2 = b.c[4];
    float m = b.m;
    const float mT = b.mTgt;
    if (m == mT && m == 1.0f) {
        for (int ch = 0; ch < 2; ++ch) {
            float z1 = b.z[ch][0], z2 = b.z[ch][1];
            for (int k = 0; k < n; ++k) {
                const float x = p[2 * k + ch];
                const float y = b0 * x + z1;
                z1 = b1 * x - a1 * y + z2;
                z2 = b2 * x - a2 * y;
                p[2 * k + ch] = y;
            }
            b.z[ch][0] = flush(z1);
            b.z[ch][1] = flush(z2);
        }
    } else {
        float z1l = b.z[0][0], z2l = b.z[0][1], z1r = b.z[1][0], z2r = b.z[1][1];
        for (int k = 0; k < n; ++k) {
            if (m < mT) m = std::min(mT, m + mStep_);
            else if (m > mT) m = std::max(mT, m - mStep_);
            const float xl = p[2 * k], xr = p[2 * k + 1];
            const float yl = b0 * xl + z1l;
            z1l = b1 * xl - a1 * yl + z2l;
            z2l = b2 * xl - a2 * yl;
            const float yr = b0 * xr + z1r;
            z1r = b1 * xr - a1 * yr + z2r;
            z2r = b2 * xr - a2 * yr;
            p[2 * k] = xl + m * (yl - xl);
            p[2 * k + 1] = xr + m * (yr - xr);
        }
        b.z[0][0] = flush(z1l);
        b.z[0][1] = flush(z2l);
        b.z[1][0] = flush(z1r);
        b.z[1][1] = flush(z2r);
        b.m = m;
    }
    // salvaguarda: un estado no finito o enorme reinicia el filtro de la banda
    for (auto& c : b.z)
        if (!(std::fabs(c[0]) < 1e6f && std::fabs(c[1]) < 1e6f)) c[0] = c[1] = 0.0f;
    if (b.m == 0.0f && b.mTgt == 0.0f) {
        b.act = false;
        for (auto& c : b.z) c[0] = c[1] = 0.0f;
    }
}

void ParamEq::process(float* buf, int frames) {
    if (frames <= 0 || !active()) return;
    int i = 0;
    while (i < frames) {
        if (ctl_ <= 0) {
            ctl_ = kCtl;
            tick();
        }
        const int n = std::min(frames - i, ctl_);
        float* p = buf + 2 * static_cast<size_t>(i);
        for (Band& b : b_)
            if (b.act) runBand(b, p, n);
        ctl_ -= n;
        i += n;
    }
}

}  // namespace mk2
