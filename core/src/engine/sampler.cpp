#include "mk2/engine/sampler.hpp"

#include <algorithm>
#include <cmath>

namespace mk2 {
namespace {

constexpr double kPi = 3.14159265358979323846;

float clampf(float v, float lo, float hi) {
    if (!(v == v)) return lo < 0.0f && hi > 0.0f ? 0.0f : lo;  // NaN
    return v < lo ? lo : (v > hi ? hi : v);
}

// Interpolación Hermite cúbica de 4 puntos (Catmull-Rom). Bordes seguros: los índices
// fuera de [0, n-1] se saturan al primer/último frame. Requiere 0 <= idx < n.
inline float hermite(const float* d, int64_t n, int ch, int c, int64_t idx, float f) {
    const float y1 = d[idx * ch + c];
    const float y0 = idx >= 1 ? d[(idx - 1) * ch + c] : y1;
    const float y2 = idx + 1 < n ? d[(idx + 1) * ch + c] : d[(n - 1) * ch + c];
    const float y3 = idx + 2 < n ? d[(idx + 2) * ch + c] : d[(n - 1) * ch + c];
    const float c1 = 0.5f * (y2 - y0);
    const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
    const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * f + c2) * f + c1) * f + y1;
}

// Lectura segun la interpolacion de la maquina. Requiere 0 <= idx < n con idx = floor(p).
inline float readInterp(const float* d, int64_t n, int ch, int c, double p, MachineInterp mi) {
    const int64_t idx = static_cast<int64_t>(p);
    const float f = static_cast<float>(p - static_cast<double>(idx));
    switch (mi) {
        case MachineInterp::Drop: return d[idx * ch + c];
        case MachineInterp::Lin: {
            const float y1 = d[idx * ch + c];
            const float y2 = idx + 1 < n ? d[(idx + 1) * ch + c] : y1;
            return y1 + (y2 - y1) * f;
        }
        default: return hermite(d, n, ch, c, idx, f);
    }
}

// tanh racional (exacta en 0, +-1 desde |x| >= 3, monotona y sin NaN).
inline float fastTanh(float x) {
    if (x >= 3.0f) return 1.0f;
    if (x <= -3.0f) return -1.0f;
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

inline uint32_t xorshift(uint32_t& s) {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}

// Cuantiza a `bits` (4..16): 2^bits codigos (-L..L-1). Con dither suma ruido TPDF de +-1 LSB antes de redondear.
inline float quantizeBits(float x, int bits, bool dither, uint32_t& rng) {
    const float L = static_cast<float>(1 << (bits - 1));
    float t = x * L;
    if (dither) {
        const float u1 = static_cast<float>(xorshift(rng) >> 8) * (1.0f / 16777216.0f);
        const float u2 = static_cast<float>(xorshift(rng) >> 8) * (1.0f / 16777216.0f);
        t += u1 - u2;
    }
    float q = std::floor(t + 0.5f);
    if (q < -L) q = -L;
    else if (q > L - 1.0f) q = L - 1.0f;
    return q / L;
}

// Soft-clip: identidad hasta 0.9; por encima, tanh suave que tiende a 1.0 (derivada continua).
inline float softClip(float x) {
    const float a = std::fabs(x);
    if (a <= 0.9f) return x;
    const float y = 0.9f + 0.1f * std::tanh((a - 0.9f) * 10.0f);
    return x < 0.0f ? -y : y;
}

}  // namespace

Sampler::Sampler() = default;
Sampler::~Sampler() = default;

// ---------------------------------------------------------------------------
// Lado de control
// ---------------------------------------------------------------------------
void Sampler::prepare(int sampleRate, int /*maxBlockFrames*/) {
    // Todo el estado del motor tiene tamaño fijo, así que maxBlockFrames no necesita buffers.
    // Debe llamarse con el audio detenido.
    std::lock_guard<std::mutex> lk(ctlMutex_);
    sampleRate_ = sampleRate > 0 ? sampleRate : 48000;
    fadeSamples_ = std::max(1, static_cast<int>(std::lround(0.003 * sampleRate_)));
    masterStep_ = 1.0f / static_cast<float>(std::max(1, static_cast<int>(0.005 * sampleRate_)));
    ctlCoefCut_ = 1.0f - std::exp(-static_cast<float>(kCtlPeriod) / (0.002f * static_cast<float>(sampleRate_)));
    ctlCoefBend_ = 1.0f - std::exp(-static_cast<float>(kCtlPeriod) / (0.005f * static_cast<float>(sampleRate_)));
    machWetStep_ = 1.0f / static_cast<float>(std::max(1, static_cast<int>(0.004 * sampleRate_)));
    for (auto& b : slotBend_) b = 0.0f;
    for (int i = 0; i < kSlots; ++i) {
        sendMute_[i] = false;
        slotPk_[i] = 0.0f;
        slotMeterVal_[i] = 0.0f;
        slotMeter_[static_cast<size_t>(i)].store(0.0f, std::memory_order_relaxed);
    }
    for (auto& v : voices_) v.active = false;
    activeVoices_.store(0, std::memory_order_relaxed);
}

bool Sampler::pushCommand(Command&& c) {
    return cmdQueue_.try_push(std::move(c));
}

bool Sampler::setSample(int slot, std::shared_ptr<const Sample> sample) {
    if (slot < 0 || slot >= kSlots) return false;
    std::lock_guard<std::mutex> lk(ctlMutex_);
    if (garbageOutstanding_ >= kGarbageCap) {
        // Vaciar la basura ya soltada (equivale a collectGarbage con el lock tomado).
        std::shared_ptr<const Sample> g;
        while (garbage_.try_pop(g)) {
            if (garbageOutstanding_ > 0) --garbageOutstanding_;
            g.reset();
        }
        if (garbageOutstanding_ >= kGarbageCap) return false;
    }
    Command c;
    c.type = CmdType::SetSample;
    c.slot = slot;
    c.sample = std::move(sample);
    if (!pushCommand(std::move(c))) return false;
    ++garbageOutstanding_;
    return true;
}

bool Sampler::setPadParams(int slot, const PadParams& params) {
    if (slot < 0 || slot >= kSlots) return false;
    Command c;
    c.type = CmdType::SetParams;
    c.slot = slot;
    c.params = params;
    PadParams& p = c.params;
    if (p.machine < kMachineGlobal || p.machine >= kMachineCount) p.machine = kMachineGlobal;
    p.gainDb = clampf(p.gainDb, -96.0f, 24.0f);
    p.pan = clampf(p.pan, -1.0f, 1.0f);
    p.sendA = clampf(p.sendA, 0.0f, 1.0f);
    p.sendB = clampf(p.sendB, 0.0f, 1.0f);
    p.tuneSemis = clampf(p.tuneSemis, -24.0f, 24.0f);
    p.attackMs = clampf(p.attackMs, 0.0f, 60000.0f);
    p.decayMs = clampf(p.decayMs, 0.0f, 60000.0f);
    p.releaseMs = clampf(p.releaseMs, 0.0f, 60000.0f);
    p.sustain = clampf(p.sustain, 0.0f, 1.0f);
    p.velSens = clampf(p.velSens, 0.0f, 1.0f);
    if (p.chokeGroup < 0) p.chokeGroup = 0;
    p.cutoffHz = clampf(p.cutoffHz, kFilterMinHz, kFilterMaxHz);
    p.reso = clampf(p.reso, 0.0f, 1.0f);
    p.filterEnvAmt = clampf(p.filterEnvAmt, -4.0f, 4.0f);
    p.filterEnvDecayMs = clampf(p.filterEnvDecayMs, 1.0f, 60000.0f);
    if (static_cast<uint8_t>(p.filterType) > static_cast<uint8_t>(FilterType::BP)) p.filterType = FilterType::Off;
    std::lock_guard<std::mutex> lk(ctlMutex_);
    return pushCommand(std::move(c));
}

bool Sampler::setMachine(const MachineParams& m) {
    Command c;
    c.type = CmdType::SetMachine;
    c.mach = machineClamp(m);
    std::lock_guard<std::mutex> lk(ctlMutex_);
    return pushCommand(std::move(c));
}

bool Sampler::noteOn(int slot, uint8_t velocity, const HitMods& mods) {
    if (velocity == 0) return noteOff(slot);
    if (slot < 0 || slot >= kSlots) return false;
    Command c;
    c.type = CmdType::NoteOn;
    c.slot = slot;
    c.vel = velocity > 127 ? 127 : velocity;
    c.mods = mods;
    std::lock_guard<std::mutex> lk(ctlMutex_);
    return pushCommand(std::move(c));
}

bool Sampler::noteOff(int slot) {
    if (slot < 0 || slot >= kSlots) return false;
    Command c;
    c.type = CmdType::NoteOff;
    c.slot = slot;
    std::lock_guard<std::mutex> lk(ctlMutex_);
    return pushCommand(std::move(c));
}

bool Sampler::setSlotPitchBend(int slot, float semitones) {
    if (slot < 0 || slot >= kSlots) return false;
    Command c;
    c.type = CmdType::SetBend;
    c.slot = slot;
    c.f = clampf(semitones, -24.0f, 24.0f);
    std::lock_guard<std::mutex> lk(ctlMutex_);
    return pushCommand(std::move(c));
}

bool Sampler::allNotesOff() {
    Command c;
    c.type = CmdType::AllOff;
    std::lock_guard<std::mutex> lk(ctlMutex_);
    return pushCommand(std::move(c));
}

void Sampler::setMasterGainDb(float db) {
    db = clampf(db, -96.0f, 24.0f);
    masterTarget_.store(std::pow(10.0f, db / 20.0f), std::memory_order_relaxed);
}

void Sampler::collectGarbage() {
    std::lock_guard<std::mutex> lk(ctlMutex_);
    std::shared_ptr<const Sample> g;
    while (garbage_.try_pop(g)) {
        if (garbageOutstanding_ > 0) --garbageOutstanding_;
        g.reset();  // aquí (hilo de control) se destruye el Sample si era la última referencia
    }
}

// ---------------------------------------------------------------------------
// Hilo de audio
// ---------------------------------------------------------------------------
int Sampler::liveVoices() const {
    int n = 0;
    for (const auto& v : voices_)
        if (v.active && !v.fading) ++n;
    return n;
}

void Sampler::fadeKill(Voice& v) {
    if (!v.active || v.fading) return;
    v.fading = true;
    v.fadeTotal = fadeSamples_;
    v.fadeLeft = fadeSamples_;
}

void Sampler::releaseVoice(Voice& v) {
    if (v.stage == Stage::Release) return;
    v.stage = Stage::Release;
    v.relDec = v.level / static_cast<float>(std::max(1, v.relSamples));
}

void Sampler::releaseSlot(int slot) {
    for (auto& v : voices_)
        if (v.active && !v.fading && v.slot == slot && v.mode == PadParams::NoteOn)
            releaseVoice(v);
}

void Sampler::startVoice(int slot, uint8_t vel, const HitMods& mods) {
    Slot& s = slots_[slot];
    if (!s.sample) return;
    const Sample* smp = s.sample.get();
    const size_t frames = smp->frames();
    if (frames == 0 || smp->channels < 1) return;
    const PadParams& p = s.params;

    const size_t end = (p.sampleEnd > 0) ? std::min<size_t>(p.sampleEnd, frames) : frames;
    const size_t start = p.sampleStart;
    if (start >= end) return;

    // Choke y modo mono: cortan voces ya existentes con fade de 3 ms.
    for (auto& v : voices_) {
        if (!v.active || v.fading) continue;
        if (p.chokeGroup > 0 && v.slot != slot && v.chokeGroup == p.chokeGroup) fadeKill(v);
        else if (!p.poly && v.slot == slot) fadeKill(v);
    }

    // Robo: como máximo kMaxVoices voces "vivas"; la más antigua pasa a fade de salida.
    if (liveVoices() >= kMaxVoices) {
        Voice* oldest = nullptr;
        for (auto& v : voices_)
            if (v.active && !v.fading && (!oldest || v.age < oldest->age)) oldest = &v;
        if (oldest) fadeKill(*oldest);
    }
    // Hueco en el pool: uno libre, o si no hay (muchas voces en fade) se corta en seco la
    // voz en fade más antigua.
    Voice* slotV = nullptr;
    for (auto& v : voices_)
        if (!v.active) {
            slotV = &v;
            break;
        }
    if (!slotV) {
        for (auto& v : voices_)
            if (v.fading && (!slotV || v.age < slotV->age)) slotV = &v;
        if (!slotV) return;  // imposible: con 64 activas y <=31 vivas hay fading
    }

    Voice& v = *slotV;
    v = Voice();
    v.active = true;
    v.slot = slot;
    v.mode = p.mode;
    v.chokeGroup = p.chokeGroup;
    v.sample = smp;
    v.age = ++voiceCounter_;
    v.pos = static_cast<double>(start);
    v.endPos = static_cast<double>(end);
    const int modTune = mods.tune < -kMaxHitTune ? -kMaxHitTune : (mods.tune > kMaxHitTune ? kMaxHitTune : static_cast<int>(mods.tune));
    v.stepBase = (static_cast<double>(smp->sampleRate) / static_cast<double>(sampleRate_)) *
                 std::pow(2.0, (static_cast<double>(p.tuneSemis) + static_cast<double>(modTune)) / 12.0);
    v.bend = slotBend_[slot];
    v.step = v.bend != 0.0f ? v.stepBase * std::exp2(static_cast<double>(v.bend) / 12.0) : v.stepBase;
    v.cutMod = mods.cutoff ? cutoffFromByte(mods.cutoff) : 0.0f;
    v.lenRelSamples = std::max(1, static_cast<int>(0.010 * static_cast<double>(sampleRate_)));
    if (mods.length > 0 && mods.length < 255) {
        const double outSamples = (v.endPos - v.pos) / v.step;
        v.lenLeft = std::max<int64_t>(1, static_cast<int64_t>(outSamples * static_cast<double>(mods.length) / 255.0));
    }
    v.ctlLeft = 0;

    // Ganancia: dB * velocity * pan.
    const float velN = static_cast<float>(vel) / 127.0f;
    const float velGain = 1.0f + (std::pow(velN, 1.6f) - 1.0f) * p.velSens;
    const float gain = std::pow(10.0f, p.gainDb / 20.0f) * velGain;
    const double ang = (static_cast<double>(p.pan) + 1.0) * kPi / 4.0;
    float pl = static_cast<float>(std::cos(ang));
    float pr = static_cast<float>(std::sin(ang));
    if (smp->channels >= 2) {
        // Estéreo: balance con centro en ganancia unidad (sqrt2 compensa la ley -3 dB).
        pl = std::min(1.0f, pl * 1.41421356f);
        pr = std::min(1.0f, pr * 1.41421356f);
    }
    v.gl = gain * pl;
    v.gr = gain * pr;

    // ADSR (lineal).
    const double sr = static_cast<double>(sampleRate_);
    const double atk = p.attackMs * 0.001 * sr;
    const double dec = p.decayMs * 0.001 * sr;
    v.sustain = p.sustain;
    v.relSamples = std::max(1, static_cast<int>(p.releaseMs * 0.001 * sr));
    v.atkInc = atk > 0.0 ? static_cast<float>(1.0 / atk) : 0.0f;
    v.decDec = dec > 0.0 ? static_cast<float>((1.0 - p.sustain) / dec) : 0.0f;
    if (atk > 0.0) {
        v.level = 0.0f;
        v.stage = Stage::Attack;
    } else if (dec > 0.0) {
        v.level = 1.0f;
        v.stage = Stage::Decay;
    } else {
        v.level = p.sustain;
        v.stage = Stage::Sustain;
    }
}

void Sampler::applySetSample(int slot, std::shared_ptr<const Sample>&& np) {
    Slot& s = slots_[slot];
    std::shared_ptr<const Sample> old = std::move(s.sample);
    s.sample = std::move(np);
    const Sample* op = old.get();

    // Las voces de este slot que leen el sample viejo se detienen con fade.
    bool used = false;
    if (op) {
        for (auto& v : voices_) {
            if (v.active && v.slot == slot && v.sample == op) {
                fadeKill(v);
                used = true;
            }
        }
    }
    if (!used) {
        garbage_.try_push(std::move(old));  // nunca llena (ver cabecera); `old` nulo si no había
        return;
    }
    // El sample viejo debe seguir vivo mientras dure el fade: se aparca en retired_.
    for (auto& r : retired_) {
        if (!r) {
            r = std::move(old);
            return;
        }
    }
    // retired_ lleno (caso patológico): corte en seco de las voces que lo usan y fuera.
    for (auto& v : voices_)
        if (v.active && v.sample == op) v.active = false;
    garbage_.try_push(std::move(old));
}

void Sampler::sweepRetired() {
    for (auto& r : retired_) {
        if (!r) continue;
        const Sample* p = r.get();
        bool inUse = false;
        for (const auto& v : voices_)
            if (v.active && v.sample == p) {
                inUse = true;
                break;
            }
        if (!inUse) garbage_.try_push(std::move(r));  // r queda nulo si se movió
    }
}

void Sampler::applyCommand(Command& c) {
    switch (c.type) {
        case CmdType::NoteOn: startVoice(c.slot, c.vel, c.mods); break;
        case CmdType::NoteOff: releaseSlot(c.slot); break;
        case CmdType::AllOff: allNotesOffNow(); break;
        case CmdType::SetSample: applySetSample(c.slot, std::move(c.sample)); break;
        case CmdType::SetParams: slots_[c.slot].params = c.params; break;
        case CmdType::SetBend: slotBend_[c.slot] = c.f; break;
        case CmdType::SetMachine: gMach_ = c.mach; break;
    }
}

// Recalcula (cada kCtlPeriod muestras) el pitch bend y los coeficientes del filtro de la voz. Lee los
// parametros VIVOS del slot: un cambio de corte/reso/tipo en el pad alcanza a las voces que suenan.
void Sampler::updateVoiceCtl(Voice& v) {
    const PadParams& p = slots_[v.slot].params;

    // Envios a los buses FX (suavizados ~5 ms; un slot silenciado no envia).
    {
        const bool mu = sendMute_[v.slot];
        const float tA = mu ? 0.0f : p.sendA, tB = mu ? 0.0f : p.sendB;
        if (!v.sInit) {
            v.sInit = true;
            v.sa = tA;
            v.sb = tB;
        } else {
            v.sa += (tA - v.sa) * ctlCoefBend_;
            v.sb += (tB - v.sb) * ctlCoefBend_;
            if (std::fabs(tA - v.sa) < 1e-4f) v.sa = tA;
            if (std::fabs(tB - v.sb) < 1e-4f) v.sb = tB;
        }
    }

    const float tb = slotBend_[v.slot];
    if (v.bend != tb) {
        v.bend += (tb - v.bend) * ctlCoefBend_;
        if (std::fabs(tb - v.bend) < 1e-3f) v.bend = tb;
        v.step = v.stepBase * std::exp2(static_cast<double>(v.bend) / 12.0);
    }
    updateMachineCtl(v);

    FilterType t = p.filterType;
    if (t == FilterType::Off && v.cutMod > 0.0f) t = FilterType::LP;
    if (t == FilterType::Off) {
        v.fType = FilterType::Off;
        v.fInit = false;
        return;
    }
    if (v.fType == FilterType::Off) {  // el filtro se acaba de activar: estado limpio
        v.fl = SvfState();
        v.fr = SvfState();
        v.fInit = false;
    }
    v.fType = t;

    // Envolvente AD del filtro: ataque de 1 ms y decay configurable (lineal).
    const double sr = static_cast<double>(sampleRate_);
    if (v.fEnvAtk) {
        v.fEnv += static_cast<float>(kCtlPeriod / (0.001 * sr));
        if (v.fEnv >= 1.0f) {
            v.fEnv = 1.0f;
            v.fEnvAtk = false;
        }
    } else if (v.fEnv > 0.0f) {
        v.fEnv -= static_cast<float>(kCtlPeriod / (static_cast<double>(p.filterEnvDecayMs) * 0.001 * sr));
        if (v.fEnv < 0.0f) v.fEnv = 0.0f;
    }

    const float base = v.cutMod > 0.0f ? v.cutMod : p.cutoffHz;
    const float hiHz = static_cast<float>(std::min(static_cast<double>(kFilterMaxHz), 0.45 * sr));
    const float lo = std::log2(kFilterMinHz), hi = std::log2(hiHz);
    float target = std::log2(base < kFilterMinHz ? kFilterMinHz : base);
    if (p.filterEnvAmt != 0.0f) target += p.filterEnvAmt * v.fEnv;
    target = target < lo ? lo : (target > hi ? hi : target);
    if (!v.fInit) {
        v.fLog2 = target;
        v.fInit = true;
    } else {
        v.fLog2 += (target - v.fLog2) * ctlCoefCut_;
        if (std::fabs(target - v.fLog2) < 1e-4f) v.fLog2 = target;
    }
    if (v.fLog2 != v.fLastLog2 || p.reso != v.fLastReso) {
        v.fLastLog2 = v.fLog2;
        v.fLastReso = p.reso;
        v.fc = svfCoef(std::exp2(v.fLog2), resoToQ(p.reso), sr);
    }
}

// Maquina efectiva de un pad: -1 = global; CUSTOM = campos globales; otro = tabla fija. `active` = no es CLEAN.
const MachineParams& Sampler::resolveMachine(int padMachine, bool& active) const {
    int idx = padMachine;
    if (idx < 0 || idx >= kMachineCount) idx = gMach_.preset;
    active = idx != kMachineClean;
    if (idx == kMachineCustom) return gMach_;
    return machinePreset(idx).p;
}

// Cada kCtlPeriod muestras: lee la maquina VIVA del pad y prepara coeficientes y suavizados de la voz.
void Sampler::updateMachineCtl(Voice& v) {
    bool act = false;
    const MachineParams& m = resolveMachine(slots_[v.slot].params.machine, act);
    const bool first = !v.mSeen;
    v.mSeen = true;
    v.mWetTarget = act ? 1.0f : 0.0f;
    if (!act) return;  // si aun suena en fade-out conserva sus ultimos parametros
    const double sr = static_cast<double>(sampleRate_);
    if (!v.mActive) {
        v.mActive = true;
        if (first) v.mWet = 1.0f;  // voz nueva: el transitorio ya sale por la maquina
        v.mAcc = 1.0;              // el primer tick cae en la primera muestra
        v.hl = v.hr = v.pyl = v.pyr = 0.0f;
        v.aaL1 = v.aaL2 = v.aaR1 = v.aaR2 = SvfState();
        v.oRun = false;
        v.oL = v.oR = SvfState();
        v.dRun = false;
        v.dCur = 0.0f;
        v.mAaRate = -1.0f;
        v.rng = static_cast<uint32_t>(0x9E3779B9u * static_cast<uint32_t>(v.age + 1)) | 1u;
    }
    const double rate = static_cast<double>(m.rate);
    v.mRatio = rate / sr;
    v.mInvRatio = sr / rate;
    v.mInterp = m.interp;
    v.mBits = m.bits;
    v.mDither = m.dither;
    if (m.aa) {
        if (!v.mAA || v.mAaRate != m.rate) {  // LP de 4 polos, dos secciones de Q baja (sin ringing) a 0,45*R (tope 0,27*motor)
            v.mAaRate = m.rate;
            const float fcAa = std::min(kMachineAaFc * m.rate, kMachineAaMaxRel * static_cast<float>(sr));
            v.aaC1 = svfCoef(fcAa, kMachineAaQ1, sr);
            v.aaC2 = svfCoef(fcAa, kMachineAaQ2, sr);
        }
    } else {
        v.aaL1 = v.aaL2 = v.aaR1 = v.aaR2 = SvfState();
        v.mAaRate = -1.0f;
    }
    v.mAA = m.aa;

    // Filtro de salida: corte suavizado en log2; 0 = abierto y, una vez abierto, fuera de la cadena.
    const float hiOpen = std::log2(static_cast<float>(std::min(static_cast<double>(kFilterMaxHz), 0.45 * sr)));
    if (m.outLpHz > 0.0f) {
        const float target = std::min(std::max(std::log2(m.outLpHz), std::log2(kFilterMinHz)), hiOpen);
        if (!v.oRun) {
            v.oRun = true;
            v.oLog2 = hiOpen;
            v.oLastLog2 = -1.0f;
            v.oL = v.oR = SvfState();
        }
        v.oLog2 += (target - v.oLog2) * ctlCoefCut_;
        if (std::fabs(target - v.oLog2) < 1e-4f) v.oLog2 = target;
    } else if (v.oRun) {
        v.oLog2 += (hiOpen - v.oLog2) * ctlCoefCut_;
        if (hiOpen - v.oLog2 < 1e-3f) {
            v.oRun = false;
            v.oL = v.oR = SvfState();
        }
    }
    if (v.oRun && (v.oLog2 != v.oLastLog2 || m.outQ != v.oLastQ)) {
        v.oLastLog2 = v.oLog2;
        v.oLastQ = m.outQ;
        v.oC = svfCoef(std::exp2(v.oLog2), m.outQ, sr);
    }

    // Drive suavizado: k = 5*d; y = tanh(k x) / sqrt(k tanh(k)) (ganancia de pequena senal -> 1 con d -> 0).
    const float dT = std::min(std::max(m.drive, 0.0f), 100.0f) * 0.01f;
    v.dCur += (dT - v.dCur) * ctlCoefCut_;
    if (std::fabs(dT - v.dCur) < 1e-3f) v.dCur = dT;
    v.dRun = v.dCur > 0.0f;
    if (v.dRun) {
        const float k = std::max(5.0f * v.dCur, 1e-3f);
        v.dK = k;
        v.dComp = 1.0f / std::sqrt(k * fastTanh(k));
    }
}

// Cadena de la maquina sobre la lectura de la voz en esta muestra del motor; devuelve l/r procesados.
//   Con AA ON: lectura a la frecuencia del motor -> LP a 0,45*R -> muestreo en los ticks de R (interpolacion
//   lineal entre dos muestras filtradas consecutivas). Con AA OFF: la lectura se hace en la posicion EXACTA de
//   cada tick (pos + step*s, s = fraccion de muestra), asi el aliasing es el del muestreo directo a R sin
//   jitter; el avance de fase por tick es step*motor/R = srcRate/R * 2^(tune/12).
void Sampler::renderMachine(Voice& v, const float* d, int64_t n, int ch, bool stereo, float& l, float& r) {
    float xl = 0.0f, xr = 0.0f;
    if (v.mAA) {
        xl = readInterp(d, n, ch, 0, v.pos, v.mInterp);
        xl = svfTick(v.aaL2, v.aaC2, FilterType::LP, svfTick(v.aaL1, v.aaC1, FilterType::LP, xl));
        if (stereo) {
            xr = readInterp(d, n, ch, 1, v.pos, v.mInterp);
            xr = svfTick(v.aaR2, v.aaC2, FilterType::LP, svfTick(v.aaR1, v.aaC1, FilterType::LP, xr));
        }
    }
    double s = (1.0 - v.mAcc) * v.mInvRatio;  // instante del primer tick dentro de esta muestra
    v.mAcc += v.mRatio;
    int guard = 8;
    while (v.mAcc >= 1.0 && guard-- > 0) {
        v.mAcc -= 1.0;
        float tl, tr = 0.0f;
        if (v.mAA) {
            const float sf = static_cast<float>(s < 0.0 ? 0.0 : (s > 1.0 ? 1.0 : s));
            tl = v.pyl + (xl - v.pyl) * sf;
            if (stereo) tr = v.pyr + (xr - v.pyr) * sf;
        } else {
            double p = v.pos + v.step * s;
            if (p >= v.endPos) p = v.endPos - 1e-4;
            if (p < 0.0) p = 0.0;
            tl = readInterp(d, n, ch, 0, p, v.mInterp);
            if (stereo) tr = readInterp(d, n, ch, 1, p, v.mInterp);
        }
        if (v.mBits > 0) {
            tl = quantizeBits(tl, v.mBits, v.mDither, v.rng);
            if (stereo) tr = quantizeBits(tr, v.mBits, v.mDither, v.rng);
        }
        v.hl = tl;
        v.hr = stereo ? tr : tl;
        s += v.mInvRatio;
    }
    if (v.mAcc >= 1.0) v.mAcc = 1.0 - 1e-9;  // no acumular ticks perdidos
    v.pyl = xl;
    v.pyr = xr;

    l = v.hl;
    r = v.hr;
    if (v.oRun) {
        l = svfTick(v.oL, v.oC, FilterType::LP, l);
        r = stereo ? svfTick(v.oR, v.oC, FilterType::LP, r) : l;
    }
    if (v.dRun) {
        const float k = v.dK, c = v.dComp;
        l = fastTanh(k * l) * c;
        l = l > 1.0f ? 1.0f : (l < -1.0f ? -1.0f : l);
        if (stereo) {
            r = fastTanh(k * r) * c;
            r = r > 1.0f ? 1.0f : (r < -1.0f ? -1.0f : r);
        } else {
            r = l;
        }
    }
}

void Sampler::renderVoice(Voice& v, float* dry, float* sendA, float* sendB, int frames) {
    const Sample* s = v.sample;
    const float* d = s->data.data();
    const int64_t n = static_cast<int64_t>(s->frames());
    const int ch = s->channels;
    const bool stereo = ch >= 2;

    for (int i = 0; i < frames; ++i) {
        if (v.pos >= v.endPos) {
            v.active = false;
            return;
        }
        if (--v.ctlLeft < 0) {
            updateVoiceCtl(v);
            v.ctlLeft = kCtlPeriod - 1;
        }
        // "length" del golpe: release de 10 ms al agotarse.
        if (v.lenLeft > 0 && --v.lenLeft == 0 && v.stage != Stage::Release) {
            v.relSamples = v.lenRelSamples;
            releaseVoice(v);
        }
        // Envolvente ADSR.
        switch (v.stage) {
            case Stage::Attack:
                v.level += v.atkInc;
                if (v.level >= 1.0f) {
                    v.level = 1.0f;
                    v.stage = Stage::Decay;
                }
                break;
            case Stage::Decay:
                v.level -= v.decDec;
                if (v.level <= v.sustain) {
                    v.level = v.sustain;
                    v.stage = Stage::Sustain;
                }
                break;
            case Stage::Sustain:
                if (v.level <= 1e-5f) {  // sustain 0: la voz ya no suena
                    v.active = false;
                    return;
                }
                break;
            case Stage::Release:
                v.level -= v.relDec;
                if (v.level <= 0.0f) {
                    v.active = false;
                    return;
                }
                break;
        }
        float g = v.level;
        if (v.fading) {
            g *= static_cast<float>(v.fadeLeft) / static_cast<float>(v.fadeTotal);
            if (--v.fadeLeft <= 0) v.active = false;  // esta es la última muestra
        }

        float l, r;
        if (v.mWetTarget > 0.0f || v.mWet > 0.0f) {
            // Maquina de muestreo (crossfade de ~4 ms al activarla o quitarla en una voz que suena).
            if (v.mWet < v.mWetTarget) v.mWet = std::min(v.mWetTarget, v.mWet + machWetStep_);
            else if (v.mWet > v.mWetTarget) v.mWet = std::max(v.mWetTarget, v.mWet - machWetStep_);
            renderMachine(v, d, n, ch, stereo, l, r);
            if (v.mWet < 1.0f) {
                const int64_t idx = static_cast<int64_t>(v.pos);
                const float f = static_cast<float>(v.pos - static_cast<double>(idx));
                const float dl = hermite(d, n, ch, 0, idx, f);
                const float dr = stereo ? hermite(d, n, ch, 1, idx, f) : dl;
                l = dl + (l - dl) * v.mWet;
                r = dr + (r - dr) * v.mWet;
            }
            if (v.mWet <= 0.0f && v.mWetTarget <= 0.0f) v.mActive = false;
        } else {
            const int64_t idx = static_cast<int64_t>(v.pos);
            const float f = static_cast<float>(v.pos - static_cast<double>(idx));
            l = hermite(d, n, ch, 0, idx, f);
            r = stereo ? hermite(d, n, ch, 1, idx, f) : l;
        }
        if (v.fType != FilterType::Off) {
            l = svfTick(v.fl, v.fc, v.fType, l);
            r = stereo ? svfTick(v.fr, v.fc, v.fType, r) : l;
        }
        const float ol = l * g * v.gl;  // post-fader, post-pan
        const float orr = r * g * v.gr;
        dry[2 * i] += ol;
        dry[2 * i + 1] += orr;
        const float ap = std::max(std::fabs(ol), std::fabs(orr));
        if (ap > slotPk_[v.slot]) slotPk_[v.slot] = ap;
        if (sendA && v.sa > 0.0f) {
            sendA[2 * i] += ol * v.sa;
            sendA[2 * i + 1] += orr * v.sa;
            sendMask_ |= 1;
        }
        if (sendB && v.sb > 0.0f) {
            sendB[2 * i] += ol * v.sb;
            sendB[2 * i + 1] += orr * v.sb;
            sendMask_ |= 2;
        }
        v.pos += v.step;
        if (!v.active) return;
    }
}

void Sampler::allNotesOffNow() {
    for (auto& v : voices_) {
        if (!v.active) continue;
        if (v.mode == PadParams::NoteOn) releaseVoice(v);
        else fadeKill(v);
    }
}

void Sampler::noteOnNow(int slot, uint8_t velocity, const HitMods& mods) {
    if (slot < 0 || slot >= kSlots) return;
    if (velocity == 0) {
        releaseSlot(slot);
        return;
    }
    startVoice(slot, velocity > 127 ? 127 : velocity, mods);
}

void Sampler::noteOffNow(int slot) {
    if (slot < 0 || slot >= kSlots) return;
    releaseSlot(slot);
}

PadParams::PlayMode Sampler::padMode(int slot) const {
    if (slot < 0 || slot >= kSlots) return PadParams::OneShot;
    return slots_[slot].params.mode;
}

void Sampler::beginBlock() {
    // Comandos pendientes (lock-free). `c` se reutiliza: tras applyCommand su shared_ptr
    // está movido (nulo), así que la asignación por movimiento del siguiente pop no libera.
    Command c;
    while (cmdQueue_.try_pop(c)) applyCommand(c);
    blkPkL_ = 0.0f;
    blkPkR_ = 0.0f;
    blkClipped_ = false;
}

void Sampler::render(float* out, int frames) {
    beginBlock();
    renderPart(out, frames);
    publishMeters(frames);
}

void Sampler::renderPart(float* out, int frames) {
    if (!out || frames <= 0) return;
    renderBuses(out, nullptr, nullptr, frames);
    finishMix(out, frames);
}

int Sampler::renderBuses(float* dry, float* sendA, float* sendB, int frames) {
    if (!dry || frames <= 0) return 0;
    const size_t n = static_cast<size_t>(frames) * 2;
    std::fill(dry, dry + n, 0.0f);
    if (sendA) std::fill(sendA, sendA + n, 0.0f);
    if (sendB) std::fill(sendB, sendB + n, 0.0f);
    sendMask_ = 0;
    for (auto& v : voices_)
        if (v.active) renderVoice(v, dry, sendA, sendB, frames);
    sweepRetired();
    activeVoices_.store(liveVoices(), std::memory_order_relaxed);
    return sendMask_;
}

// Master: pendiente fija por muestra + soft-clip, in situ, y estadisticas de la salida final.
void Sampler::finishMix(float* out, int frames, float* peakOutL, float* peakOutR) {
    if (!out || frames <= 0) return;
    const float target = masterTarget_.load(std::memory_order_relaxed);
    float g = masterCur_;
    float pkL = 0.0f, pkR = 0.0f, pre = 0.0f;
    for (int i = 0; i < frames; ++i) {
        if (g < target) g = std::min(target, g + masterStep_);
        else if (g > target) g = std::max(target, g - masterStep_);
        const float l = out[2 * i] * g;
        const float r = out[2 * i + 1] * g;
        pre = std::max(pre, std::max(std::fabs(l), std::fabs(r)));
        const float ol = softClip(l);
        const float orr = softClip(r);
        out[2 * i] = ol;
        out[2 * i + 1] = orr;
        pkL = std::max(pkL, std::fabs(ol));
        pkR = std::max(pkR, std::fabs(orr));
    }
    masterCur_ = g;
    if (pre > 1.0f && !blkClipped_) {
        blkClipped_ = true;
        clippedBlocks_.fetch_add(1, std::memory_order_relaxed);
    }
    blkPkL_ = std::max(blkPkL_, pkL);
    blkPkR_ = std::max(blkPkR_, pkR);
    peakL_.store(blkPkL_, std::memory_order_relaxed);
    peakR_.store(blkPkR_, std::memory_order_relaxed);
    if (peakOutL) *peakOutL = pkL;
    if (peakOutR) *peakOutR = pkR;
}

void Sampler::setSlotSendMuteNow(int slot, bool muted) {
    if (slot < 0 || slot >= kSlots) return;
    sendMute_[slot] = muted;
}

void Sampler::publishMeters(int frames) {
    const float decay = std::pow(10.0f, -static_cast<float>(frames) / static_cast<float>(sampleRate_));  // 20 dB/s
    for (int i = 0; i < kSlots; ++i) {
        float m = slotMeterVal_[i] * decay;
        if (slotPk_[i] > m) m = slotPk_[i];
        slotPk_[i] = 0.0f;
        if (m < 1e-6f) m = 0.0f;
        if (m != slotMeterVal_[i]) {
            slotMeterVal_[i] = m;
            slotMeter_[static_cast<size_t>(i)].store(m, std::memory_order_relaxed);
        }
    }
}

}  // namespace mk2
