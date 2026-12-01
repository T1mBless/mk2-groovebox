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
    {"pstup", "PSTUT+"},  {"pstdn", "PSTUT-"},   {"talk", "TALKBOX"},  {"flang", "FLANGER"},
    {"phase", "PHASER"},  {"apan", "AUTOPAN"},   {"riser", "RISER"},   {"down", "DOWNLFT"},
    {"bspin", "BACKSPN"}, {"sgate", "STGATE"},   {"oct", "OCT UP"},    {"ring", "RINGMOD"},
    {"frz", "FREEZE"},    {"roll", "BEATRL"},
};
constexpr double kTwoPi = 6.283185307179586;
// Formantes (F1, F2, F3 en Hz) de las vocales a, e, i, o, u (valores medios de voz masculina, redondeados).
constexpr float kVowels[5][3] = {{730.0f, 1090.0f, 2440.0f}, {530.0f, 1840.0f, 2480.0f}, {270.0f, 2290.0f, 3010.0f},
                                 {570.0f, 840.0f, 2410.0f}, {300.0f, 870.0f, 2240.0f}};
constexpr float kFormantQ[3] = {5.0f, 6.0f, 6.0f};   // Q acotada (<= 8): sin resonancias dolorosas
constexpr float kFormantW[3] = {1.0f, 0.8f, 0.5f};
// Patrones de 16 pasos de 1/16 del STGATE (bit 15 = primer paso).
constexpr uint16_t kGatePatterns[4] = {0xB6D5u,   // 1011 0110 1101 0101
                                       0x9294u,   // 1001 0010 1001 0100
                                       0xEBEDu,   // 1110 1011 1110 1101
                                       0xCCEAu};  // 1100 1100 1110 1010

inline int stepIdx(float x, int n) {
    const int i = static_cast<int>(x * static_cast<float>(n));
    return i < 0 ? 0 : (i >= n ? n - 1 : i);
}
inline float smoothTri(float ph) {  // ventana de grano: smoothstep de un triangulo; w(p) + w(p + 0,5) = 1
    const float t = 1.0f - std::fabs(2.0f * ph - 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Longitud de grano del FREEZE: 25 ms .. 250 ms (exponencial con el strip), acotada para que la base aleatoria quepa en la instantanea.
inline int freezeGrainLen(float cr, int rate, int snapN) {
    const double g = 0.025 * std::pow(10.0, static_cast<double>(cr < 0.0f ? 0.0f : (cr > 1.0f ? 1.0f : cr))) * rate;
    return std::max(64, std::min(static_cast<int>(g), (snapN - 1) * 10 / 13));
}

// Prepara una repeticion del PSTUT (up = sube, si no baja): rejilla segun el strip, velocidad segun la repeticion.
void pstutBegin(float cr, bool up, double spt, int64_t maxLen, int64_t j, int64_t& len, double& rate, double& src0, int64_t& playN, double s0) {
    const int idx = stepIdx(cr, 3);
    const double ticks = idx == 0 ? 480.0 : (idx == 1 ? 240.0 : 120.0);
    int64_t G = std::max<int64_t>(64, std::llround(ticks * spt));
    G = std::min(G, maxLen);
    const double st = static_cast<double>(std::min<int64_t>(j, 12));
    rate = std::exp2((up ? st : -st) / 12.0);
    len = G;
    src0 = s0 - static_cast<double>(G);
    playN = std::min<int64_t>(G, static_cast<int64_t>(std::floor(static_cast<double>(G - 2) / rate)));
}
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

BeatFxId beatFxForPad2(int pad) {
    if (pad < 1 || pad >= 16) return BeatFxId::Off;  // pad 0 = OFF
    return static_cast<BeatFxId>(15 + pad);          // pad 1 = Looper (16), pads 2..15 = ids 17..30
}
bool beatFxPad2Used(int pad) { return pad >= 0 && pad < 16; }
const char* beatFxLenName(int index) { return kLenNames[index < 0 ? 0 : (index >= kLooperLenCount ? kLooperLenCount - 1 : index)]; }
int beatFxLenTicks(int index) { return kLenTicks[index < 0 ? 0 : (index >= kLooperLenCount ? kLooperLenCount - 1 : index)]; }

double looperSpeed(float x) {
    const double t = !(x > 0.0f) ? 0.0 : (x > 1.0f ? 1.0 : static_cast<double>(x));
    if (t <= 0.24) return -2.0 + 2.0 * t / 0.24;
    if (t < 0.26) return 0.0;
    if (t <= 0.5) return (t - 0.26) / 0.24;
    return 1.0 + 2.0 * (t - 0.5);
}

BeatFxCategory beatFxCategory(BeatFxId fx) {
    switch (fx) {
        case BeatFxId::DjFilter: case BeatFxId::Gate8: case BeatFxId::Gate16: case BeatFxId::Crush: case BeatFxId::EchoOut:
        case BeatFxId::Talkbox: case BeatFxId::Flanger: case BeatFxId::Phaser: case BeatFxId::AutoPan: case BeatFxId::StGate:
        case BeatFxId::OctUp: case BeatFxId::RingMod:
            return BeatFxCategory::Proc;
        default: return BeatFxCategory::Time;
    }
}

int beatFxOrder(BeatFxId fx) {
    switch (fx) {
        case BeatFxId::DjFilter: case BeatFxId::Talkbox: return 1;
        case BeatFxId::Flanger: case BeatFxId::Phaser: case BeatFxId::RingMod: case BeatFxId::OctUp: return 2;
        case BeatFxId::Gate8: case BeatFxId::Gate16: case BeatFxId::StGate: case BeatFxId::AutoPan: return 3;
        case BeatFxId::Crush: return 4;
        case BeatFxId::EchoOut: return 5;
        default: return 0;
    }
}

std::vector<int> beatFxChainIds(uint32_t mask) {
    std::vector<int> v;
    for (int g = 0; g <= 5; ++g)
        for (int id = 1; id < kBeatFxCount && id < 32; ++id)
            if ((mask >> id & 1u) && beatFxOrder(static_cast<BeatFxId>(id)) == g) v.push_back(id);
    return v;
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
    if (dl_.size() != static_cast<size_t>(kVoices) * kDlN * 2) dl_.assign(static_cast<size_t>(kVoices) * kDlN * 2, 0.0f);
    const int sn = static_cast<int>(0.4 * rate_);
    if (sn != snapN_ || snap_.empty()) {
        snapN_ = sn;
        snap_.assign(static_cast<size_t>(kVoices) * static_cast<size_t>(snapN_) * 2, 0.0f);
    }
    if (ob_.size() != static_cast<size_t>(kVoices) * kOctN * 2) ob_.assign(static_cast<size_t>(kVoices) * kOctN * 2, 0.0f);
    if (sinT_.empty()) {
        sinT_.resize(1025);
        for (int i = 0; i <= 1024; ++i) sinT_[static_cast<size_t>(i)] = static_cast<float>(std::sin(kTwoPi * i / 1024.0));
    }
    const double sr = static_cast<double>(rate_);
    kFm_ = static_cast<float>(1.0 - std::exp(-8.0 / (0.030 * sr)));
    kE_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.050 * sr)));
    kG_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.020 * sr)));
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
    multi_ = true;
    seqCtr_ = lastSeq_ = 0;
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
        case BeatFxId::BackSpin: return 0.25f;                 // duracion total de 1 pulso
        case BeatFxId::Flanger: return 0.7f / 0.85f;           // feedback 0,7
        case BeatFxId::Phaser: return 0.8f;                    // profundidad
        case BeatFxId::AutoPan: return 0.375f;                 // rejilla 1/8
        case BeatFxId::StGate: return 0.125f;                  // patron 1
        case BeatFxId::OctUp: return 0.9f;                     // +12
        case BeatFxId::Freeze: return 0.505f;                  // grano de ~80 ms
        default: return 0.5f;                                  // PSTUT 1/16, riser 2 compases, down 1 compas, roll 1 compas, ring ~256 Hz a 120 bpm
    }
}

float BeatFx::sinTab(double phase) const {
    phase -= std::floor(phase);
    const double x = phase * 1024.0;
    const int i = static_cast<int>(x);
    const float f = static_cast<float>(x - i);
    const float* t = sinT_.data();
    return t[i] + (t[i + 1] - t[i]) * f;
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

void BeatFx::stopAll() {
    for (Voice& v : v_) makeLeaving(v);
    want_ = BeatFxId::Off;
}

void BeatFx::recomputeLast() {
    const Voice* best = nullptr;
    for (const Voice& v : v_)
        if (v.used && !v.leaving && (!best || v.seq > best->seq)) best = &v;
    want_ = best ? best->id : BeatFxId::Off;
    if (best) lastSeq_ = best->seq;
}

void BeatFx::stop(BeatFxId fx) {
    if (fx == BeatFxId::Off) {
        stopAll();
        return;
    }
    for (Voice& v : v_)
        if (v.used && !v.leaving && v.id == fx) makeLeaving(v);
    recomputeLast();
}

uint32_t BeatFx::activeMask() const {
    uint32_t m = 0;
    for (const Voice& v : v_)
        if (v.used && !v.leaving) m |= 1u << static_cast<unsigned>(v.id);
    return m;
}

void BeatFx::start(BeatFxId fx) { startVoice(fx); }

BeatFx::Voice* BeatFx::startVoice(BeatFxId fx) {
    if (fx == BeatFxId::Off || static_cast<int>(fx) >= kBeatFxCount || hist_.empty()) {
        stopAll();
        return nullptr;
    }
    const bool timeFx = beatFxCategory(fx) == BeatFxCategory::Time;
    bool echoAlive = false;
    for (Voice& v : v_) {
        if (!v.used) continue;
        if (v.id == BeatFxId::EchoOut && fx == BeatFxId::EchoOut) {  // un solo echo: el viejo se retira sin tocar el delay
            v.used = false;
            echoAlive = true;
            continue;
        }
        if (!multi_ || v.id == fx || (timeFx && beatFxCategory(v.id) == BeatFxCategory::Time)) makeLeaving(v);
    }
    if (multi_ && !timeFx) {  // 4.o PROC: sustituye al mas antiguo
        int n = 0;
        Voice* oldest = nullptr;
        for (Voice& v : v_)
            if (v.used && !v.leaving && beatFxCategory(v.id) == BeatFxCategory::Proc) {
                ++n;
                if (!oldest || v.seq < oldest->seq) oldest = &v;
            }
        if (n >= kBeatFxProcSlots && oldest) makeLeaving(*oldest);
    }
    Voice* slot = nullptr;
    for (Voice& v : v_)
        if (!v.used) {
            slot = &v;
            break;
        }
    if (!slot) {  // todas ocupadas (cambios muy rapidos): se roba la mas apagada de las que se van
        for (Voice& v : v_)
            if (v.leaving && (!slot || v.env < slot->env)) slot = &v;
        if (!slot) {
            slot = &v_[0];
            for (Voice& v : v_)
                if (v.env < slot->env) slot = &v;
        }
    }
    *slot = Voice();
    slot->used = true;
    slot->fresh = true;
    slot->id = fx;
    slot->envStep = envIn_;
    slot->seq = ++seqCtr_;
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
    lastSeq_ = slot->seq;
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
    const BeatFxId prevWant = want_;
    const uint32_t prevLast = lastSeq_;
    Voice* s = startVoice(BeatFxId::Looper);
    if (!s) return;
    s->inherit = true;
    s->seq = old.seq;  // sigue siendo el mismo efecto para el orden y el strip
    want_ = prevWant;
    lastSeq_ = prevLast;
    s->cs = old.cs;
    s->cx = old.cx;
    s->ct = old.ct;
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

// Lectura Hermite en un anillo por voz (potencia de 2) con indices absolutos (los mismos que el historial).
void BeatFx::readRing(const float* b, int mask, double p, float& l, float& r) const {
    const double hi = static_cast<double>(wc_) - 3.0;
    if (p > hi) p = hi;
    const double fl = std::floor(p);
    const int64_t i = static_cast<int64_t>(fl);
    const float f = static_cast<float>(p - fl);
    const size_t m = static_cast<size_t>(mask);
    const size_t i0 = static_cast<size_t>(i - 1) & m, i1 = static_cast<size_t>(i) & m;
    const size_t i2 = static_cast<size_t>(i + 1) & m, i3 = static_cast<size_t>(i + 2) & m;
    for (int ch = 0; ch < 2; ++ch) {
        const float y0 = b[2 * i0 + static_cast<size_t>(ch)], y1 = b[2 * i1 + static_cast<size_t>(ch)];
        const float y2 = b[2 * i2 + static_cast<size_t>(ch)], y3 = b[2 * i3 + static_cast<size_t>(ch)];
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
    if (!v.inherit) {
        v.cx = ctlX_;  // el efecto nuevo es el ultimo pulsado: ve el strip
        v.ct = ctlTouch_;
    }
    v.n = 0;
    v.s0 = static_cast<double>(wc_ - 1);  // primera muestra del efecto = la que acaba de entrar
    if (!v.inherit) {
        v.ctlUsed = v.ct;
        v.cs = v.ctlUsed ? v.cx : ctlDefault(v.id);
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
        case BeatFxId::PStutUp:
        case BeatFxId::PStutDn: {
            const float cr = v.ctlUsed ? v.cx : ctlDefault(v.id);
            v.j = 0;
            v.k = 0;
            pstutBegin(cr, v.id == BeatFxId::PStutUp, spt, static_cast<int64_t>(n_) / 4, 0, v.len, v.rate, v.sp, v.eS, v.s0);
            break;
        }
        case BeatFxId::Talkbox:
            v.gN = 1.0f;
            v.eIn = v.eOut = 1e-6f;
            break;
        case BeatFxId::Flanger: {
            // El delay arranca lleno con lo ultimo del historial (si no, el primer eco entraria con un escalon).
            float* dl = dl_.data() + static_cast<size_t>(&v - v_) * kDlN * 2;
            const int64_t a0 = static_cast<int64_t>(v.s0), nn = static_cast<int64_t>(n_);
            for (int64_t a = a0 - kDlN; a < a0; ++a) {
                const size_t hs = static_cast<size_t>(((a % nn) + nn) % nn), d = static_cast<size_t>(a & (kDlN - 1));
                dl[2 * d] = hist_[2 * hs];
                dl[2 * d + 1] = hist_[2 * hs + 1];
            }
            v.k = a0;  // indice absoluto de la siguiente escritura (la muestra actual)
            break;
        }
        case BeatFxId::Riser:
            v.pr = 0.0;
            v.rng = 0x2545F491u;
            v.posA = std::max(v.s0 - 2.0 - 960.0 * spt, static_cast<double>(wc_ - static_cast<int64_t>(n_)) + 8.0);  // 1 pulso de margen
            break;
        case BeatFxId::DownLift:
            v.pr = 0.0;
            v.posA = v.s0 - 2.0;
            break;
        case BeatFxId::BackSpin:
            v.pr = 0.0;
            v.posA = v.s0 - 2.0;
            break;
        case BeatFxId::OctUp: {
            v.eS = std::max<int64_t>(64, std::llround(0.040 * static_cast<double>(rate_)));  // grano ~40 ms
            const float cr = v.ctlUsed ? v.cx : ctlDefault(v.id);
            const double r = cr < 0.3333f ? 0.5 : (cr < 0.6667f ? 1.4983070768766815 : 2.0);
            const double G = static_cast<double>(v.eS);
            v.gph[0] = 0.0;
            v.gph[1] = 0.5;
            v.gl[0] = 3.0 + (r > 1.0 ? (r - 1.0) * G : 0.0);
            v.gl[1] = std::max(3.0, v.gl[0] + (1.0 - r) * 0.5 * G);
            // Anillo de entrada propio (la senal que llega a este PROC): se prerellena con el historial.
            float* ob = ob_.data() + static_cast<size_t>(&v - v_) * kOctN * 2;
            const int64_t nn = static_cast<int64_t>(n_), a1 = static_cast<int64_t>(v.s0);
            for (int64_t a = a1 - kOctN + 1; a <= a1; ++a) {
                const size_t hs = static_cast<size_t>(((a % nn) + nn) % nn), d = static_cast<size_t>(a & (kOctN - 1));
                ob[2 * d] = hist_[2 * hs];
                ob[2 * d + 1] = hist_[2 * hs + 1];
            }
            break;
        }
        case BeatFxId::RingMod: v.ph = 0.0; break;
        case BeatFxId::Freeze: {
            // Instantanea de las ultimas snapN_ muestras hasta la de inicio (inclusive): el sonido congelado no depende de lo que entre despues.
            float* dst = snap_.data() + static_cast<size_t>(&v - v_) * static_cast<size_t>(snapN_) * 2;
            const int64_t first = static_cast<int64_t>(v.s0) - snapN_ + 1;
            size_t src = static_cast<size_t>(((first % static_cast<int64_t>(n_)) + static_cast<int64_t>(n_)) % static_cast<int64_t>(n_));
            int64_t rem = snapN_;
            while (rem > 0) {
                const size_t c = std::min(static_cast<size_t>(rem), n_ - src);
                std::memcpy(dst, hist_.data() + 2 * src, c * 2 * sizeof(float));
                dst += 2 * c;
                rem -= static_cast<int64_t>(c);
                src = 0;
            }
            v.rng = 0x6C8E9CF5u;  // semilla fija
            const float cr = v.ctlUsed ? v.cx : ctlDefault(v.id);
            const int G = freezeGrainLen(cr, rate_, snapN_);
            for (int g = 0; g < 4; ++g) {
                v.rng ^= v.rng << 13;
                v.rng ^= v.rng >> 17;
                v.rng ^= v.rng << 5;
                const float u = static_cast<float>(v.rng >> 8) * (1.0f / 16777216.0f);
                v.grl[g] = G;
                v.grc[g] = g * G / 4;
                v.grb[g] = std::max(0, snapN_ - 1 - G - static_cast<int>(u * 0.3f * static_cast<float>(G)));
            }
            break;
        }
        case BeatFxId::BeatRoll:
            v.pr = 0.0;
            v.j = -1;  // la primera muestra abre la etapa 0
            v.k = 0;
            v.len = 16;
            break;
        default: break;
    }
}

void BeatFx::voiceSample(Voice& v, float xl, float xr, double tick, double tps, float& yl, float& yr) {
    const double spt = 1.0 / tps;
    v.cs += ((v.ctlUsed ? v.cx : ctlDefault(v.id)) - v.cs) * kCtl_;
    if (v.ct) v.ctlUsed = true;
    const float cr = v.ctlUsed ? v.cx : ctlDefault(v.id);  // valor "crudo" del strip (para selecciones por pasos)
    const double sr = static_cast<double>(rate_);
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
                if (v.ct) return v.s0 + (2.0 * static_cast<double>(v.cs) - 1.0) * kPpqD * spt;  // +-1/4 alrededor del inicio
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
                v.phStep = (8000.0 + static_cast<double>(1.0f - amt) * (sr - 8000.0)) / sr;
            }
            v.ph += v.phStep;
            if (v.ph >= 1.0) {
                v.ph -= 1.0;
                const float cl = std::max(-1.5f, std::min(1.5f, xl)), cq = std::max(-1.5f, std::min(1.5f, xr));
                v.held[0] = std::nearbyint(cl * v.lev) / v.lev;
                v.held[1] = std::nearbyint(cq * v.lev) / v.lev;
            }
            yl = v.held[0];
            yr = v.held[1];
            break;
        }
        case BeatFxId::PStutUp:
        case BeatFxId::PStutDn: {
            if (v.k >= v.len) {  // nueva repeticion: un semitono mas (o menos) hasta 12
                ++v.j;
                pstutBegin(cr, v.id == BeatFxId::PStutUp, spt, static_cast<int64_t>(n_) / 4, v.j, v.len, v.rate, v.sp, v.eS, v.s0);
                v.k = 0;
            }
            if (v.k < v.eS) {
                const float F = std::max(8.0f, 0.001f * static_cast<float>(rate_));
                readH(v.sp + static_cast<double>(v.k) * v.rate, yl, yr);
                const float g = std::min(1.0f, static_cast<float>(v.k) / F) * std::min(1.0f, static_cast<float>(v.eS - v.k) / F);
                yl *= g;
                yr *= g;
            } else {
                yl = yr = 0.0f;
            }
            ++v.k;
            break;
        }
        case BeatFxId::Talkbox: {
            if (v.cnt-- <= 0) {
                v.cnt = 7;
                float tgt[3];
                if (v.ctlUsed) {  // posicion manual de vocal: 0..1 recorre a-e-i-o-u
                    const float u = std::max(0.0f, std::min(1.0f, v.cs)) * 4.0f;
                    const int i0 = std::min(3, static_cast<int>(u));
                    const float f = u - static_cast<float>(i0);
                    for (int b = 0; b < 3; ++b) tgt[b] = kVowels[i0][b] + (kVowels[i0 + 1][b] - kVowels[i0][b]) * f;
                } else {          // automatico: una vocal por 1/8
                    const int vi = static_cast<int>(static_cast<int64_t>(std::floor(tick / 480.0)) % 5);
                    for (int b = 0; b < 3; ++b) tgt[b] = kVowels[vi][b];
                }
                for (int b = 0; b < 3; ++b) {
                    v.ff[b] = v.n == 0 ? tgt[b] : v.ff[b] + (tgt[b] - v.ff[b]) * kFm_;
                    v.fc[b] = svfCoef(v.ff[b], kFormantQ[b], sr);
                }
            }
            float ol = 0.0f, orr = 0.0f;
            for (int b = 0; b < 3; ++b) {
                ol += kFormantW[b] * svfTick(v.fs[b], v.fc[b], FilterType::BP, xl);
                orr += kFormantW[b] * svfTick(v.fs[3 + b], v.fc[b], FilterType::BP, xr);
            }
            // Normalizacion de nivel: la ganancia sigue la relacion entre la energia de entrada y la de salida (acotada).
            v.eIn += (0.5f * (xl * xl + xr * xr) - v.eIn) * kE_;
            v.eOut += (0.5f * (ol * ol + orr * orr) - v.eOut) * kE_;
            const float gt = std::min(24.0f, std::sqrt((v.eIn + 1e-8f) / (v.eOut + 1e-8f)));
            v.gN += (gt - v.gN) * kG_;
            yl = softLimit(ol * v.gN);
            yr = softLimit(orr * v.gN);
            break;
        }
        case BeatFxId::Flanger: {
            float* dl = dl_.data() + static_cast<size_t>(&v - v_) * kDlN * 2;
            const int mask = kDlN - 1;
            const float m = 0.5f - 0.5f * sinTab(tick / 3840.0 + 0.25);  // cos(2 pi tick/compas): 0 al inicio del compas
            const double d = std::min(static_cast<double>(kDlN - 4), std::max(4.0, (0.0002 + 0.0078 * static_cast<double>(m)) * sr));
            const double rp = static_cast<double>(v.k) - d;
            const double fl = std::floor(rp);
            const float f = static_cast<float>(rp - fl);
            const size_t a = static_cast<size_t>(static_cast<int64_t>(fl) & mask), b = (a + 1) & static_cast<size_t>(mask);
            const float tl = dl[2 * a] + (dl[2 * b] - dl[2 * a]) * f;
            const float tr = dl[2 * a + 1] + (dl[2 * b + 1] - dl[2 * a + 1]) * f;
            const float fb = 0.85f * std::max(0.0f, std::min(1.0f, v.cs));
            const size_t w = static_cast<size_t>(v.k & mask);
            dl[2 * w] = softLimit(xl + fb * tl);
            dl[2 * w + 1] = softLimit(xr + fb * tr);
            ++v.k;
            yl = softLimit(0.55f * (xl + tl));
            yr = softLimit(0.55f * (xr + tr));
            break;
        }
        case BeatFxId::Phaser: {
            if (v.cnt-- <= 0) {  // barrido de medio compas (1920 ticks), exponencial de 200 Hz a 4 kHz
                v.cnt = 7;
                const float m = 0.5f - 0.5f * sinTab(tick / 1920.0 + 0.25);
                const double hz = 200.0 * std::exp2(4.321928094887362 * static_cast<double>(m));
                const double t = std::tan(kPi * hz / sr);
                v.apc = static_cast<float>((t - 1.0) / (t + 1.0));  // all-pass (a + z^-1)/(1 + a z^-1) con fase -90 grados en hz
            }
            const float depth = std::max(0.0f, std::min(1.0f, v.cs));
            const float fb = 0.5f;
            const float a = v.apc;
            float in0 = xl + fb * v.fbv[0], in1 = xr + fb * v.fbv[1];
            for (int s = 0; s < 8; ++s) {
                const float y0 = a * in0 + v.apz[0][s];
                v.apz[0][s] = in0 - a * y0;
                in0 = y0;
                const float y1 = a * in1 + v.apz[1][s];
                v.apz[1][s] = in1 - a * y1;
                in1 = y1;
                if (std::fabs(v.apz[0][s]) < 1e-20f) v.apz[0][s] = 0.0f;
                if (std::fabs(v.apz[1][s]) < 1e-20f) v.apz[1][s] = 0.0f;
            }
            v.fbv[0] = softLimit(in0);
            v.fbv[1] = softLimit(in1);
            yl = xl + 0.5f * depth * (in0 - xl);
            yr = xr + 0.5f * depth * (in1 - xr);
            break;
        }
        case BeatFxId::AutoPan: {
            if (v.cnt-- <= 0) {  // control cada 8 muestras: posicion suavizada (4 ms) y ganancias de potencia constante
                v.cnt = 7;
                const int gi = stepIdx(cr, 4);
                const double P = gi == 0 ? 960.0 : (gi == 1 ? 480.0 : (gi == 2 ? 240.0 : 120.0));
                const float tgt = -sinTab(tick / (2.0 * P) + 0.25);  // -cos: izquierda en los multiplos pares de la rejilla
                const float k = 1.0f - std::exp(-8.0f / (0.004f * static_cast<float>(rate_)));
                v.pan = v.n == 0 ? tgt : v.pan + (tgt - v.pan) * k;
                const float th = (v.pan + 1.0f) * 0.78539816f;
                v.gL = 1.41421356f * std::cos(th);
                v.gR = 1.41421356f * std::sin(th);
            }
            yl = xl * v.gL;
            yr = xr * v.gR;
            break;
        }
        case BeatFxId::Riser: {
            if (v.cnt-- <= 0) {
                v.cnt = 7;
                const float p = static_cast<float>(v.pr);
                v.rate = std::exp2(7.0 * v.pr / 12.0);                                       // +0 .. +7 semitonos
                v.co = svfCoef(20.0f * std::exp2(6.643856f * p), 0.9f, sr);                  // HP de 20 Hz a 2 kHz
                v.lev = std::exp2((-40.0f + 28.0f * p) * 0.16609640f);                      // ruido de -40 a -12 dB
            }
            readHeads(v, yl, yr);
            stepHeads(v, v.rate);
            if (!v.xfing) {  // lectura mas rapida que la escritura: al acercarse al presente vuelve un pulso atras (crossfade 10 ms)
                const double lag = wc - v.posA, beat = 960.0 * spt;
                if (lag < static_cast<double>(xf10_) + 300.0) jumpHeads(v, v.posA - beat, xf10_);
                else if (lag > lagLimit_) jumpHeads(v, wc - 3.0 - beat, xf10_);
            }
            v.rng ^= v.rng << 13;
            v.rng ^= v.rng >> 17;
            v.rng ^= v.rng << 5;
            const float nl = static_cast<float>(v.rng >> 8) * (2.0f / 16777216.0f) - 1.0f;
            v.rng ^= v.rng << 13;
            v.rng ^= v.rng >> 17;
            v.rng ^= v.rng << 5;
            const float nr = static_cast<float>(v.rng >> 8) * (2.0f / 16777216.0f) - 1.0f;
            yl = softLimit(svfTick(v.sv[0], v.co, FilterType::HP, yl + nl * v.lev));
            yr = softLimit(svfTick(v.sv[1], v.co, FilterType::HP, yr + nr * v.lev));
            const int di = stepIdx(cr, 3);
            const double dur = (di == 0 ? 1.0 : (di == 1 ? 2.0 : 4.0)) * kBarTicks;
            v.pr = std::min(1.0, v.pr + tps / dur);
            break;
        }
        case BeatFxId::DownLift: {
            if (v.cnt-- <= 0) {
                v.cnt = 7;
                const float p = static_cast<float>(v.pr);
                v.rate = std::exp2(-v.pr);                                                  // 0 .. -12 semitonos
                v.co = svfCoef(20000.0f * std::exp2(-6.643856f * p), 0.8f, sr);             // LP de 20 kHz a 200 Hz
            }
            readHeads(v, yl, yr);
            stepHeads(v, v.rate);
            if (!v.xfing && wc - v.posA > lagLimit_) jumpHeads(v, wc - 3.0, xf10_);
            yl = svfTick(v.sv[0], v.co, FilterType::LP, yl);
            yr = svfTick(v.sv[1], v.co, FilterType::LP, yr);
            const int di = stepIdx(cr, 3);
            const double dur = (di == 0 ? 0.5 : (di == 1 ? 1.0 : 2.0)) * kBarTicks;
            v.pr = std::min(1.0, v.pr + tps / dur);
            break;
        }
        case BeatFxId::BackSpin: {
            // Duracion total T (ticks): 1 pulso por defecto; primera mitad: velocidad +1 -> -3; segunda: -3 -> 0 (silencio).
            const double T = 960.0 * std::exp2(3.2 * (static_cast<double>(v.cs) - 0.25));
            const double d1 = 0.5 * T;
            if (v.pr >= T) {
                yl = yr = 0.0f;
                break;
            }
            const double vel = v.pr < d1 ? 1.0 - 4.0 * (v.pr / d1) : -3.0 * (1.0 - (v.pr - d1) / (T - d1));
            readHeads(v, yl, yr);
            const float g = static_cast<float>(std::min(1.0, std::fabs(vel) * 10.0));
            yl *= g;
            yr *= g;
            stepHeads(v, vel);
            v.pr += tps;
            break;
        }
        case BeatFxId::StGate: {
            const int pat = stepIdx(cr, 4);
            const int step = static_cast<int>(static_cast<int64_t>(std::floor(tick / 240.0)) & 15);
            const float tgt = ((kGatePatterns[pat] >> (15 - step)) & 1u) ? 1.0f : 0.0f;
            if (v.gate < tgt) v.gate = std::min(tgt, v.gate + gateStep_);
            else v.gate = std::max(tgt, v.gate - gateStep_);
            yl = xl * v.gate;
            yr = xr * v.gate;
            break;
        }
        case BeatFxId::OctUp: {
            const double r = cr < 0.3333f ? 0.5 : (cr < 0.6667f ? 1.4983070768766815 : 2.0);  // -12, +7, +12
            const double G = static_cast<double>(v.eS), inv = 1.0 / G;
            float* ob = ob_.data() + static_cast<size_t>(&v - v_) * kOctN * 2;
            {
                const size_t d = static_cast<size_t>(static_cast<int64_t>(wc_ - 1) & (kOctN - 1));
                ob[2 * d] = xl;
                ob[2 * d + 1] = xr;
            }
            float al = 0.0f, ar = 0.0f;
            for (int g = 0; g < 2; ++g) {
                v.gl[g] += 1.0 - r;
                v.gph[g] += inv;
                if (v.gph[g] >= 1.0) {
                    v.gph[g] -= 1.0;
                    v.gl[g] = 3.0 + (r > 1.0 ? (r - 1.0) * G : 0.0);
                }
                if (v.gl[g] < 3.0) v.gl[g] = 3.0;
                const float w = smoothTri(static_cast<float>(v.gph[g]));
                float l2, r2;
                readRing(ob, kOctN - 1, wc - v.gl[g], l2, r2);
                al += w * l2;
                ar += w * r2;
            }
            yl = al;
            yr = ar;
            break;
        }
        case BeatFxId::RingMod: {
            if (v.cnt-- <= 0) {  // portadora = 2^(5..9) veces la frecuencia de negra (256 Hz a 120 bpm por defecto) con vibrato lento
                v.cnt = 7;
                const double vib = 1.0 + 0.02 * static_cast<double>(sinTab(tick / 1920.0));
                v.phStep = tps / kPpqD * std::exp2(5.0 + 4.0 * static_cast<double>(v.cs)) * vib;
            }
            const float c = sinTab(v.ph);
            v.ph += v.phStep;
            if (v.ph >= 1.0) v.ph -= 1.0;
            yl = xl * c;
            yr = xr * c;
            break;
        }
        case BeatFxId::Freeze: {
            const float* sn = snap_.data() + static_cast<size_t>(&v - v_) * static_cast<size_t>(snapN_) * 2;
            float al = 0.0f, ar = 0.0f;
            for (int g = 0; g < 4; ++g) {
                if (v.grc[g] >= v.grl[g]) {  // nuevo grano: posicion ligeramente aleatoria (semilla fija por activacion)
                    v.rng ^= v.rng << 13;
                    v.rng ^= v.rng >> 17;
                    v.rng ^= v.rng << 5;
                    const float u = static_cast<float>(v.rng >> 8) * (1.0f / 16777216.0f);
                    const int G = freezeGrainLen(v.cs, rate_, snapN_);
                    v.grl[g] = G;
                    v.grc[g] = 0;
                    v.grb[g] = std::max(0, snapN_ - 1 - G - static_cast<int>(u * 0.3f * static_cast<float>(G)));
                }
                const float w = smoothTri(static_cast<float>(v.grc[g]) / static_cast<float>(v.grl[g]));
                const size_t idx = static_cast<size_t>(v.grb[g] + v.grc[g]);
                al += w * sn[2 * idx];
                ar += w * sn[2 * idx + 1];
                ++v.grc[g];
            }
            yl = 0.5f * al;  // 4 ventanas a 1/4 de desfase suman 2
            yr = 0.5f * ar;
            break;
        }
        case BeatFxId::BeatRoll: {
            const int bi = stepIdx(cr, 3);
            const double dur = (bi == 0 ? 0.5 : (bi == 1 ? 1.0 : 2.0)) * kBarTicks;
            const int64_t stage = std::min<int64_t>(3, static_cast<int64_t>(v.pr * 4.0 + 1e-7));  // + eps: la acumulacion de pr no debe retrasar el limite una muestra
            if (stage != v.j) {  // 1/4 -> 1/8 -> 1/16 -> 1/32 (cada etapa dura un cuarto de la duracion)
                v.j = stage;
                const double ticks = stage == 0 ? 960.0 : (stage == 1 ? 480.0 : (stage == 2 ? 240.0 : 120.0));
                v.len = std::min<int64_t>(static_cast<int64_t>(n_) - 16, std::max<int64_t>(16, std::llround(ticks * spt)));
                v.k = 0;
            }
            if (v.k >= v.len) v.k = 0;
            readH(v.s0 - static_cast<double>(v.len) + static_cast<double>(v.k), yl, yr);
            const float F = std::max(8.0f, 0.001f * static_cast<float>(rate_));  // 1 ms de fundido en cada costura
            const float g = std::min(1.0f, static_cast<float>(v.k) / F) * std::min(1.0f, static_cast<float>(v.len - v.k) / F);
            yl *= g;
            yr *= g;
            ++v.k;
            v.pr = std::min(1.0, v.pr + tps / dur);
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
    // Voces PROC en el orden fijo de la cadena (a igual orden, por ranura). El conjunto no cambia dentro de la llamada.
    int procIdx[kVoices];
    int nProc = 0;
    for (int g = 1; g <= 5; ++g)
        for (int k = 0; k < kVoices; ++k)
            if (v_[k].used && beatFxOrder(v_[k].id) == g) procIdx[nProc++] = k;
    for (int i = 0; i < frames; ++i) {
        const float xl = io[2 * i], xr = io[2 * i + 1];
        hist_[2 * w_] = xl;
        hist_[2 * w_ + 1] = xr;
        if (++w_ >= n_) w_ = 0;
        ++wc_;
        const double tick = ctx.tick + static_cast<double>(i) * tps + kTickEps * tps;

        if (wetCur_ < wetTgt_) wetCur_ = std::min(wetTgt_, wetCur_ + wetStep);
        else if (wetCur_ > wetTgt_) wetCur_ = std::max(wetTgt_, wetCur_ - wetStep);

        float sumT = 0.0f;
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
            if (beatFxCategory(v.id) == BeatFxCategory::Time) sumT += v.env;
        }
        // Etapa TIEMPO: las voces leen el historial en paralelo (crossfade); si suman mas de 1 se normalizan.
        float sl = xl, sr = xr;
        if (sumT > 0.0f) {
            const float wT = sumT > 1.0f ? 1.0f / sumT : 1.0f;
            float acc = 0.0f, ol = 0.0f, orr = 0.0f;
            for (Voice& v : v_) {
                if (!v.used || beatFxCategory(v.id) != BeatFxCategory::Time) continue;
                float yl = 0.0f, yr = 0.0f;
                if (v.seq == lastSeq_) {
                    v.cx = ctlX_;
                    v.ct = ctlTouch_;
                } else {
                    v.ct = false;
                }
                voiceSample(v, xl, xr, tick, tps, yl, yr);
                const float a = v.env * wT;
                acc += a;
                ol += a * yl;
                orr += a * yr;
            }
            sl = xl * (1.0f - acc) + ol;
            sr = xr * (1.0f - acc) + orr;
        }
        // Etapa PROC: cada voz procesa lo que sale de la anterior y se mezcla con su envolvente (crossfade de 5 ms).
        for (int q = 0; q < nProc; ++q) {
            Voice& v = v_[procIdx[q]];
            if (!v.used) continue;
            float yl = 0.0f, yr = 0.0f;
            if (v.seq == lastSeq_) {
                v.cx = ctlX_;
                v.ct = ctlTouch_;
            } else {
                v.ct = false;
            }
            voiceSample(v, sl, sr, tick, tps, yl, yr);
            if (v.env >= 1.0f) {  // sin rodeos: exacto cuando el efecto ya esta del todo dentro
                sl = yl;
                sr = yr;
            } else {
                sl += v.env * (yl - sl);
                sr += v.env * (yr - sr);
            }
        }
        if (wetCur_ >= 1.0f) {
            io[2 * i] = sl;
            io[2 * i + 1] = sr;
        } else {
            io[2 * i] = xl + wetCur_ * (sl - xl);
            io[2 * i + 1] = xr + wetCur_ * (sr - xr);
        }
    }
}

}  // namespace mk2
