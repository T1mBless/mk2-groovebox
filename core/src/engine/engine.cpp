#include "mk2/engine/engine.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>

namespace mk2 {
namespace {

constexpr double kPi = 3.14159265358979323846;
// Tolerancia (en muestras) al decidir en qué muestra cae un evento: por redondeo de doubles
// un tick exacto puede salir como 23999.9999999 o 24000.0000001. El offset se calcula con
// ceil(d - kEpsOff) y "vencido" es d <= kEpsDue (kEpsDue > kEpsOff para que, tras avanzar al
// offset calculado, el evento siempre esté vencido con margen).
constexpr double kEpsOff = 1e-3;
constexpr double kEpsDue = 2e-3;
constexpr double kClickAmp = 0.2512;  // -12 dBFS
constexpr int kBigOffset = 1 << 30;

enum Flag : uint32_t {
    kFUndo = 1u << 0,
    kFArmed = 1u << 1,
    kFErase = 1u << 2,
    kFRepeat = 1u << 3,
    kFQuant = 1u << 4,
    kFClick = 1u << 5,
    kFCountIn = 1u << 6,
    kFClickAlways = 1u << 7,
};

}  // namespace

Engine::Engine()
    : exportBuf_(new Sequence()),
      importBuf_(new Sequence()),
      importBank_(new Sequence[kSequenceCount]),
      seqs_(new Sequence[kSequenceCount]),
      blockCmds_(new BlockCmd[kCmdCap]),
      chains_(new FxChain[kChains]),
      mixBuf_(new float[static_cast<size_t>((kAux + kBanks) * 2 * kMixChunk)]) {
    undo_.buf.reset(new Sequence[kUndoLevels]);
    redo_.buf.reset(new Sequence[kUndoLevels]);
    tap_.reserve(1 << 17);
    for (auto& t : triggerCount_) t.store(0, std::memory_order_relaxed);
    bankMeta_.bars.fill(kDefaultLengthBars);
    for (int i = 0; i < kSequenceCount; ++i) seqBars_[i] = kDefaultLengthBars;
    for (auto& a : sSeqCount_) a.store(0, std::memory_order_relaxed);
    for (auto& a : sSeqBars_) a.store(static_cast<uint32_t>(kDefaultLengthBars), std::memory_order_relaxed);
    for (auto& a : sSong_) a.store(0, std::memory_order_relaxed);
    for (auto& a : sViewOn_) a.store(0, std::memory_order_relaxed);
    for (auto& a : sViewAcc_) a.store(0, std::memory_order_relaxed);
    for (auto& a : sViewCnt_) a.store(0, std::memory_order_relaxed);
    for (auto& a : sMeter_) a.store(0.0f, std::memory_order_relaxed);
    for (auto& a : sPgmDirect_) a.store(true, std::memory_order_relaxed);
    recomputeTps();
    prepareFx();
}

Engine::~Engine() {
    Cmd c;
    while (cmdQ_.try_pop(c))
        if (c.type == CmdType::FxInstall) delete c.eff;  // efectos creados que no llegaron a instalarse
}

void Engine::recomputeTps() {
    tps_ = tempo_ * static_cast<double>(kPpq) / (60.0 * static_cast<double>(rate_));
    sampler_.setTempoBpm(tempo_);  // STRETCH TAPE de los golpes nuevos
}

void Engine::prepare(int sampleRate, int maxBlockFrames) {
    std::lock_guard<std::mutex> lk(ctlMutex_);
    rate_ = sampleRate > 0 ? sampleRate : 48000;
    sRate_.store(rate_, std::memory_order_relaxed);
    tapOn_.store(false, std::memory_order_relaxed);
    tap_.reset();
    barNext_ = 0.0;
    sampler_.prepare(rate_, maxBlockFrames);
    prepareFx();
    Cmd c;
    while (cmdQ_.try_pop(c))
        if (c.type == CmdType::FxInstall) delete c.eff;
    for (int i = 0; i < kSequenceCount; ++i) {
        seqs_[i].clear();
        seqBars_[i] = kDefaultLengthBars;
    }
    cur_ = 0;
    next_ = -1;
    songN_ = songPos_ = songRep_ = 0;
    songMode_ = songLoop_ = songRestart_ = false;
    editSnapValid_ = false;
    editLastT_ = 0;
    bankPending_.store(false, std::memory_order_relaxed);
    undo_.clear();
    redo_.clear();
    undoPass_ = 0;
    eraseSnap_ = false;
    nCmds_ = ci_ = 0;
    nPending_ = 0;
    curPos_ = 0;
    tempo_ = kDefaultTempo;
    bars_ = kDefaultLengthBars;
    state_ = Transport::Stopped;
    armed_ = false;
    clickMode_ = ClickMode::Off;
    countIn_ = true;
    quantOn_ = false;
    quantGrid_ = Grid::Q16;
    swing_ = 50.0f;
    resStep_ = 1;
    repeatOn_ = false;
    repGrid_ = Grid::Q16;
    erase_ = false;
    latMs_ = 0.0;
    tickPos_ = 0.0;
    nextIdx_ = 0;
    pass_ = 1;
    ciPos_ = ciClickNext_ = clickNext_ = repNext_ = freeRemain_ = 0.0;
    repArmed_ = false;
    samplesDone_ = 0;
    sMute_[0].store(0, std::memory_order_relaxed);
    sMute_[1].store(0, std::memory_order_relaxed);
    for (int i = 0; i < kSlots; ++i) {
        muted_[i] = false;
        heldMods_[i] = HitMods();
        held_[i] = false;
        heldVel_[i] = 0;
        pressure_[i] = 0;
        recValid_[i] = false;
    }
    heldCount_ = 0;
    clickN_ = clickLen_ = 0;
    dropped_ = 0;
    droppedCmds_.store(0, std::memory_order_relaxed);
    tapHasLast_ = false;
    tapHave_ = tapW_ = 0;
    importPending_.store(false, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> pl(prevMutex_);
        PrevCmd pc;
        while (prevQ_.try_pop(pc)) {
        }
        std::shared_ptr<const Sample> g;
        while (prevGarbage_.try_pop(g)) {
        }
        prevA_ = PrevVoice();
        prevB_ = PrevVoice();
        for (auto& st : prevStuck_) st.reset();
        sPreviewActive_.store(false, std::memory_order_relaxed);
        sPreviewPos_.store(-1, std::memory_order_relaxed);
    }
    seqRev_ = 0;
    recomputeTps();
    publishStatus();
}

// ---------------------------------------------------------------------------
// Control (cualquier hilo)
// ---------------------------------------------------------------------------
// Mezclador y FX por defecto (AUX A = REVERB, AUX B = DELAY con mix 1, el resto vacio, retornos y vol de programa a
// 0 dB). Con el audio parado. Los efectos viejos se destruyen aqui (hilo de control).
void Engine::prepareFx() {
    std::unique_ptr<FxEffect> g;
    while (fxGarbage_.try_pop(g)) g.reset();
    fxGarbagePending_ = 0;
    for (int c = 0; c < kChains; ++c) {
        chains_[c].prepare(rate_, chainSlots(c));
        for (int sl = 0; sl < kFxMaxSlots; ++sl) fxCtl_[c][sl] = FxParams();
    }
    const FxParams a = fxDefaults(FxType::Reverb), b = fxDefaults(FxType::Delay);
    fxCtl_[kChainAux0][0] = a;
    fxCtl_[kChainAux0 + 1][0] = b;
    chains_[kChainAux0].unit(0).install(fxCreate(a, rate_), a, true);
    chains_[kChainAux0 + 1].unit(0).install(fxCreate(b, rate_), b, true);
    fxUsedCtl_ = 2;
    retStep_ = 1.0f / static_cast<float>(std::max(1, static_cast<int>(0.005 * rate_)));
    for (int k = 0; k < kAux; ++k) {
        auxRetDbCtl_[k] = 0.0f;
        auxCur_[k] = auxTgt_[k] = 1.0f;
        auxIdle_[k] = 2 * rate_;  // sin envios no procesan hasta que llegue senal
    }
    for (int k = 0; k < kBanks; ++k) {
        pgmVolDbCtl_[k] = 0.0f;
        pgmCur_[k] = pgmTgt_[k] = 1.0f;
        pgmIdle_[k] = 2 * rate_;
        sPgmDirect_[static_cast<size_t>(k)].store(true, std::memory_order_relaxed);
    }
    fxFreeTick_ = 0.0;
    beatFx_.prepare(rate_);
    bfxPendMask_ = 0;
    for (double& r : bfxRemain_) r = 0.0;
    bfxOrdCtr_ = 0;
    sBfxActive_.store(0, std::memory_order_relaxed);
    sBfxMask_.store(0, std::memory_order_relaxed);
    sBfxPendMask_.store(0, std::memory_order_relaxed);
    for (int i = 0; i < kMeters; ++i) {
        mtrPk_[i] = mtrVal_[i] = 0.0f;
        sMeter_[static_cast<size_t>(i)].store(0.0f, std::memory_order_relaxed);
    }
    cpuSmooth_ = 0.0f;
    sCpu_.store(0.0f, std::memory_order_relaxed);
    cpuPeakVal_ = 0.0f;
    cpuPeakAge_ = 0.0;
    overloadsN_ = guardN_ = 0;
    guardHi_ = guardLo_ = 0.0;
    guardCap_ = kMaxVoices;
    sCpuPeak_.store(0.0f, std::memory_order_relaxed);
    sOverloads_.store(0, std::memory_order_relaxed);
    sGuardEvents_.store(0, std::memory_order_relaxed);
    sVoiceCap_.store(kMaxVoices, std::memory_order_relaxed);
    sCpuForce_.store(-1.0f, std::memory_order_relaxed);
    for (auto& ga : sFxGr_) ga.store(0.0f, std::memory_order_relaxed);
    for (float& gs : fxGrShadow_) gs = 0.0f;
}

float Engine::fxGr(int chain, int slot) const {
    if (chain < 0 || chain >= kChains || slot < 0 || slot >= chainSlots(chain)) return 0.0f;
    return sFxGr_[static_cast<size_t>(chain) * kFxMaxSlots + static_cast<size_t>(slot)].load(std::memory_order_relaxed);
}

void Engine::drainFxGarbageLocked() {
    std::unique_ptr<FxEffect> g;
    while (fxGarbage_.try_pop(g)) {
        if (fxGarbagePending_ > 0) --fxGarbagePending_;
        g.reset();  // aqui (hilo de control) se destruye el efecto
    }
}

void Engine::collectGarbage() {
    std::lock_guard<std::mutex> lk(ctlMutex_);
    drainFxGarbageLocked();
}

bool Engine::setFx(int chain, int slot, const FxParams& params) {
    if (chain < 0 || chain >= kChains || slot < 0 || slot >= chainSlots(chain)) return false;
    FxParams p = params;
    if (static_cast<uint8_t>(p.type) >= static_cast<uint8_t>(kFxTypeCount)) p.type = FxType::Off;
    for (float& v : p.p) v = !(v > 0.0f) ? 0.0f : (v > 1.0f ? 1.0f : v);
    p.mix = !(p.mix > 0.0f) ? 0.0f : (p.mix > 1.0f ? 1.0f : p.mix);
    std::lock_guard<std::mutex> lk(ctlMutex_);
    FxParams& cur = fxCtl_[chain][slot];
    if (p.type != cur.type) {
        if (cur.type == FxType::Off && fxUsedCtl_ >= kFxPool) return false;  // reserva llena
        if (fxGarbagePending_ >= kFxGarbageCap / 2) drainFxGarbageLocked();
        if (fxGarbagePending_ >= kFxGarbageCap - 2) return false;
        Cmd c;
        c.type = CmdType::FxInstall;
        c.i = chain;
        c.i2 = slot;
        c.fx = p;
        c.eff = fxCreate(p, rate_).release();  // HILO DE CONTROL: aqui se reserva la memoria del efecto
        if (!cmdQ_.try_push(c)) {
            delete c.eff;
            droppedCmds_.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        if (cur.type != FxType::Off) ++fxGarbagePending_;  // el efecto viejo acabara en la cola de basura
        fxUsedCtl_ += (p.type != FxType::Off ? 1 : 0) - (cur.type != FxType::Off ? 1 : 0);
    } else if (p.type != FxType::Off) {
        Cmd c;
        c.type = CmdType::FxUpdate;
        c.i = chain;
        c.i2 = slot;
        c.fx = p;
        if (!cmdQ_.try_push(c)) {
            droppedCmds_.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
    }
    cur = p;
    return true;
}

FxParams Engine::fx(int chain, int slot) const {
    if (chain < 0 || chain >= kChains || slot < 0 || slot >= chainSlots(chain)) return FxParams();
    std::lock_guard<std::mutex> lk(ctlMutex_);
    return fxCtl_[chain][slot];
}

bool Engine::swapFx(int chain, int slotA, int slotB) {
    const int n = chainSlots(chain);
    if (slotA < 0 || slotB < 0 || slotA >= n || slotB >= n || slotA == slotB) return false;
    std::lock_guard<std::mutex> lk(ctlMutex_);
    Cmd c;
    c.type = CmdType::FxSwap;
    c.i = chain;
    c.i2 = slotA;
    c.i3 = slotB;
    if (!cmdQ_.try_push(c)) {
        droppedCmds_.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    std::swap(fxCtl_[chain][slotA], fxCtl_[chain][slotB]);
    return true;
}

int Engine::fxUsed() const {
    std::lock_guard<std::mutex> lk(ctlMutex_);
    return fxUsedCtl_;
}

void Engine::setAuxReturnDb(int aux, float db) {
    if (aux < 0 || aux >= kAux) return;
    db = !(db > -60.0f) ? -60.0f : (db > 6.0f ? 6.0f : db);
    std::lock_guard<std::mutex> lk(ctlMutex_);
    auxRetDbCtl_[aux] = db;
    Cmd c;
    c.type = CmdType::AuxRet;
    c.i = aux;
    c.d = static_cast<double>(db);
    if (!cmdQ_.try_push(c)) droppedCmds_.fetch_add(1, std::memory_order_relaxed);
}

float Engine::auxReturnDb(int aux) const {
    if (aux < 0 || aux >= kAux) return 0.0f;
    std::lock_guard<std::mutex> lk(ctlMutex_);
    return auxRetDbCtl_[aux];
}

void Engine::setProgramVolDb(int bank, float db) {
    if (bank < 0 || bank >= kBanks) return;
    db = !(db > -60.0f) ? -60.0f : (db > 6.0f ? 6.0f : db);
    std::lock_guard<std::mutex> lk(ctlMutex_);
    pgmVolDbCtl_[bank] = db;
    Cmd c;
    c.type = CmdType::PgmVol;
    c.i = bank;
    c.d = static_cast<double>(db);
    if (!cmdQ_.try_push(c)) droppedCmds_.fetch_add(1, std::memory_order_relaxed);
}

float Engine::programVolDb(int bank) const {
    if (bank < 0 || bank >= kBanks) return 0.0f;
    std::lock_guard<std::mutex> lk(ctlMutex_);
    return pgmVolDbCtl_[bank];
}

void Engine::beatFxStart(BeatFxId fx, int quantGrid) {
    Cmd c;
    c.type = CmdType::BfxStart;
    c.i = static_cast<int>(fx);
    c.i2 = quantGrid;
    push(c);
}

void Engine::beatFxStop(BeatFxId fx) {
    Cmd c;
    c.type = CmdType::BfxStop;
    c.i = static_cast<int>(fx);
    push(c);
}

void Engine::beatFxStopAll() {
    Cmd c;
    c.type = CmdType::BfxStop;
    c.i = -1;
    push(c);
}

void Engine::setBeatFxMulti(bool on) {
    Cmd c;
    c.type = CmdType::BfxMulti;
    c.b = on;
    push(c);
}

void Engine::setBeatFxWet(float wet) {
    Cmd c;
    c.type = CmdType::BfxWet;
    c.d = static_cast<double>(!(wet > 0.0f) ? 0.0f : (wet > 1.0f ? 1.0f : wet));
    push(c);
}

void Engine::setBeatFxLen(int index) {
    Cmd c;
    c.type = CmdType::BfxLen;
    c.i = index < 0 ? 0 : (index >= kLooperLenCount ? kLooperLenCount - 1 : index);
    push(c);
}

void Engine::setBeatFxCtl(float x, bool touching) {
    Cmd c;
    c.type = CmdType::BfxCtl;
    c.d = static_cast<double>(!(x > 0.0f) ? 0.0f : (x > 1.0f ? 1.0f : x));
    c.b = touching;
    push(c);
}

float Engine::auxMeter(int aux, int ch) const {
    if (aux < 0 || aux >= kAux || ch < 0 || ch > 1) return 0.0f;
    return sMeter_[static_cast<size_t>(aux * 2 + ch)].load(std::memory_order_relaxed);
}

float Engine::programMeter(int bank, int ch) const {
    if (bank < 0 || bank >= kBanks || ch < 0 || ch > 1) return 0.0f;
    if (sPgmDirect_[static_cast<size_t>(bank)].load(std::memory_order_relaxed)) {  // suma directa: sin bus propio
        float m = 0.0f;
        for (int i = 0; i < kPadsPerBank; ++i) m = std::max(m, sampler_.slotMeter(bank * kPadsPerBank + i));
        return m;
    }
    return sMeter_[static_cast<size_t>(kAux * 2 + bank * 2 + ch)].load(std::memory_order_relaxed);
}

float Engine::masterMeter(int ch) const {
    if (ch < 0 || ch > 1) return 0.0f;
    return sMeter_[static_cast<size_t>(kAux * 2 + kBanks * 2 + ch)].load(std::memory_order_relaxed);
}

void Engine::push(const Cmd& c) {
    std::lock_guard<std::mutex> lk(ctlMutex_);
    if (!cmdQ_.try_push(c)) droppedCmds_.fetch_add(1, std::memory_order_relaxed);
}

void Engine::padDown(int slot, uint8_t vel, const HitMods& mods, int64_t hostTimeNs) {
    if (slot < 0 || slot >= kSlots) return;
    Cmd c;
    c.type = CmdType::PadDown;
    c.i = slot;
    c.vel = vel == 0 ? 1 : (vel > 127 ? 127 : vel);
    c.mods = mods;
    c.mods.tune = static_cast<int8_t>(mods.tune < -kMaxHitTune ? -kMaxHitTune : (mods.tune > kMaxHitTune ? kMaxHitTune : mods.tune));
    c.t = hostTimeNs;
    push(c);
}

void Engine::padUp(int slot, int64_t hostTimeNs) {
    if (slot < 0 || slot >= kSlots) return;
    Cmd c;
    c.type = CmdType::PadUp;
    c.i = slot;
    c.t = hostTimeNs;
    push(c);
}

void Engine::padPressure(int slot, uint8_t value) {
    if (slot < 0 || slot >= kSlots) return;
    Cmd c;
    c.type = CmdType::PadPressure;
    c.i = slot;
    c.vel = value == 0 ? 1 : (value > 127 ? 127 : value);
    push(c);
}

#define MK2_SIMPLE_CMD(fn, ctype)    \
    void Engine::fn() {              \
        Cmd c;                       \
        c.type = CmdType::ctype;     \
        push(c);                     \
    }
MK2_SIMPLE_CMD(play, Play)
MK2_SIMPLE_CMD(playFromStart, PlayFromStart)
MK2_SIMPLE_CMD(stop, Stop)
MK2_SIMPLE_CMD(stopAndRewind, StopRewind)
MK2_SIMPLE_CMD(clearSequence, Clear)
MK2_SIMPLE_CMD(undo, Undo)
MK2_SIMPLE_CMD(redo, Redo)
MK2_SIMPLE_CMD(allNotesOff, AllOff)
#undef MK2_SIMPLE_CMD

void Engine::setRecordArmed(bool armed) {
    Cmd c;
    c.type = CmdType::Arm;
    c.b = armed;
    push(c);
}

void Engine::setTempo(double bpm) {
    Cmd c;
    c.type = CmdType::Tempo;
    c.d = bpm;
    push(c);
}

void Engine::tapTempo(int64_t hostTimeNs) {
    std::lock_guard<std::mutex> lk(ctlMutex_);
    constexpr int64_t kResetNs = 2000000000LL;
    if (tapHasLast_) {
        const int64_t dt = hostTimeNs - tapLastNs_;
        if (dt <= 0 || dt > kResetNs) {
            tapHave_ = tapW_ = 0;  // empieza una serie nueva con este golpe
        } else {
            tapIntervals_[tapW_ & 3] = dt;
            ++tapW_;
            if (tapHave_ < 4) ++tapHave_;
        }
    }
    tapHasLast_ = true;
    tapLastNs_ = hostTimeNs;
    if (tapHave_ == 0) return;
    double sum = 0.0;
    for (int i = 0; i < tapHave_; ++i) sum += static_cast<double>(tapIntervals_[i]);
    const double avgNs = sum / tapHave_;
    Cmd c;
    c.type = CmdType::Tempo;
    c.d = 60.0e9 / avgNs;
    if (!cmdQ_.try_push(c)) droppedCmds_.fetch_add(1, std::memory_order_relaxed);
}

void Engine::setLengthBars(int bars) {
    Cmd c;
    c.type = CmdType::Length;
    c.i = bars;
    push(c);
}

void Engine::setSequenceLength(int index, int bars) {
    Cmd c;
    c.type = CmdType::SeqLen;
    c.i = index;
    c.i2 = bars;
    push(c);
}

void Engine::selectSequence(int index) {
    if (index < 0 || index >= kSequenceCount) return;
    Cmd c;
    c.type = CmdType::SelSeq;
    c.i = index;
    push(c);
}

void Engine::copySequence(int src, int dst) {
    if (src < 0 || src >= kSequenceCount || dst < 0 || dst >= kSequenceCount) return;
    Cmd c;
    c.type = CmdType::CopySeq;
    c.i = src;
    c.i2 = dst;
    push(c);
}

void Engine::clearSequence(int index) {
    if (index < 0 || index >= kSequenceCount) return;
    Cmd c;
    c.type = CmdType::ClearSeq;
    c.i = index;
    push(c);
}

void Engine::forkSequence(int src, int dst) {
    if (src < 0 || src >= kSequenceCount || dst < 0 || dst >= kSequenceCount || src == dst) return;
    Cmd c;
    c.type = CmdType::ForkSeq;
    c.i = src;
    c.i2 = dst;
    push(c);
}

void Engine::doubleSequence() {
    Cmd c;
    c.type = CmdType::DoubleSeq;
    push(c);
}

void Engine::setSongMode(bool on) {
    Cmd c;
    c.type = CmdType::SongMode;
    c.b = on;
    push(c);
}

void Engine::setSongLoop(bool on) {
    Cmd c;
    c.type = CmdType::SongLoop;
    c.b = on;
    push(c);
}

void Engine::songInsert(int pos, int seq, int reps) {
    Cmd c;
    c.type = CmdType::SongIns;
    c.i = pos;
    c.i2 = seq;
    c.i3 = reps;
    push(c);
}

void Engine::songRemove(int pos) {
    Cmd c;
    c.type = CmdType::SongRem;
    c.i = pos;
    push(c);
}

void Engine::songSet(int pos, int seq, int reps) {
    Cmd c;
    c.type = CmdType::SongSet;
    c.i = pos;
    c.i2 = seq;
    c.i3 = reps;
    push(c);
}

void Engine::eventAdd(int slot, uint32_t tick, uint8_t vel, uint32_t durTicks, const HitMods& mods) {
    if (slot < 0 || slot >= kSlots) return;
    Cmd c;
    c.type = CmdType::EvAdd;
    c.i = slot;
    c.u = tick;
    c.u2 = durTicks;
    c.vel = vel;
    c.mods = mods;
    c.mods.tune = static_cast<int8_t>(mods.tune < -kMaxHitTune ? -kMaxHitTune : (mods.tune > kMaxHitTune ? kMaxHitTune : mods.tune));
    push(c);
}

void Engine::eventRemove(int slot, uint32_t tick) {
    if (slot < 0 || slot >= kSlots) return;
    Cmd c;
    c.type = CmdType::EvRem;
    c.i = slot;
    c.u = tick;
    push(c);
}

void Engine::eventSetVel(int slot, uint32_t tick, uint8_t vel) {
    if (slot < 0 || slot >= kSlots) return;
    Cmd c;
    c.type = CmdType::EvVel;
    c.i = slot;
    c.u = tick;
    c.vel = vel;
    push(c);
}

void Engine::eventMove(int slot, uint32_t tick, uint32_t newTick) {
    if (slot < 0 || slot >= kSlots) return;
    Cmd c;
    c.type = CmdType::EvMove;
    c.i = slot;
    c.u = tick;
    c.u2 = newTick;
    push(c);
}

void Engine::stepToggle(int slot, uint32_t tick, uint32_t tol, uint8_t vel) {
    if (slot < 0 || slot >= kSlots) return;
    Cmd c;
    c.type = CmdType::StepToggle;
    c.i = slot;
    c.u = tick;
    c.u2 = tol;
    c.vel = vel;
    push(c);
}

void Engine::stepAccent(int slot, uint32_t tick, uint32_t tol, uint8_t accentVel, uint8_t normalVel) {
    if (slot < 0 || slot >= kSlots) return;
    Cmd c;
    c.type = CmdType::StepAccent;
    c.i = slot;
    c.u = tick;
    c.u2 = tol;
    c.vel = accentVel;
    c.i2 = normalVel;
    push(c);
}

uint32_t Engine::setView(uint32_t fromTick, uint32_t cellTicks) {
    if (cellTicks == 0) cellTicks = 1;
    if (viewFrom_.load(std::memory_order_relaxed) == fromTick && viewCell_.load(std::memory_order_relaxed) == cellTicks)
        return viewReqGen_.load(std::memory_order_relaxed);
    viewFrom_.store(fromTick, std::memory_order_relaxed);
    viewCell_.store(cellTicks, std::memory_order_relaxed);
    return viewReqGen_.fetch_add(1, std::memory_order_acq_rel) + 1;
}

void Engine::setQuantize(bool on, Grid grid) {
    Cmd c;
    c.type = CmdType::Quantize;
    c.b = on;
    c.g = grid;
    push(c);
}

void Engine::setSwing(float percent) {
    Cmd c;
    c.type = CmdType::Swing;
    c.d = static_cast<double>(percent);
    push(c);
}

void Engine::setTimingRes(int res) {
    Cmd c;
    c.type = CmdType::Res;
    c.i = res == 96 ? 96 : 960;
    push(c);
}

void Engine::setNoteRepeat(bool active, Grid grid) {
    Cmd c;
    c.type = CmdType::Repeat;
    c.b = active;
    c.g = grid;
    push(c);
}

void Engine::setMetronome(ClickMode mode, bool countIn) {
    Cmd c;
    c.type = CmdType::Metro;
    c.i = static_cast<int>(mode);
    c.b2 = countIn;
    push(c);
}

void Engine::setErase(bool held) {
    Cmd c;
    c.type = CmdType::Erase;
    c.b = held;
    push(c);
}

void Engine::setSlotMute(int slot, bool muted) {
    if (slot < 0 || slot >= kSlots) return;
    Cmd c;
    c.type = CmdType::Mute;
    c.i = slot;
    c.b = muted;
    push(c);
}

void Engine::locate(uint32_t tick) {
    Cmd c;
    c.type = CmdType::Locate;
    c.d = static_cast<double>(tick);
    push(c);
}

void Engine::eraseSlot(int slot) {
    if (slot < 0 || slot >= kSlots) return;
    Cmd c;
    c.type = CmdType::EraseSlot;
    c.i = slot;
    push(c);
}

void Engine::setLatencyCompensationMs(double ms) {
    Cmd c;
    c.type = CmdType::LatComp;
    c.d = ms;
    push(c);
}

EngineStatus Engine::snapshotStatus() const {
    EngineStatus s;
    const auto rx = std::memory_order_relaxed;
    s.transport = static_cast<Transport>(sTransport_.load(rx));
    s.tick = sTick_.load(rx);
    s.bar = s.tick / kTicksPerBar + 1;
    s.beat = (s.tick % kTicksPerBar) / kPpq + 1;
    s.tickInBeat = s.tick % kPpq;
    s.countInBeat = sCountInBeat_.load(rx);
    s.tempo = sTempo_.load(rx);
    s.lengthBars = sBars_.load(rx);
    s.loopTicks = static_cast<uint32_t>(s.lengthBars) * kTicksPerBar;
    s.eventCount = sEvents_.load(rx);
    const uint32_t f = sFlags_.load(rx);
    s.undoDepth = sUndo_.load(rx);
    s.redoDepth = sRedo_.load(rx);
    s.undoAvailable = s.undoDepth > 0;
    s.recordArmed = (f & kFArmed) != 0;
    s.eraseHeld = (f & kFErase) != 0;
    s.noteRepeat = (f & kFRepeat) != 0;
    s.quantize = (f & kFQuant) != 0;
    s.clickOn = (f & kFClick) != 0;
    s.clickMode = (f & kFClickAlways) ? ClickMode::Always : (s.clickOn ? ClickMode::RecOnly : ClickMode::Off);
    s.countIn = (f & kFCountIn) != 0;
    const uint32_t g = sGrids_.load(rx);
    s.repeatGrid = static_cast<Grid>(g & 0xFF);
    s.quantizeGrid = static_cast<Grid>((g >> 8) & 0xFF);
    s.swing = sSwing_.load(rx);
    s.droppedEvents = sDropped_.load(rx);
    s.droppedCommands = droppedCmds_.load(rx);
    s.seqRevision = sSeqRev_.load(rx);
    // Antes que longitudes y cuentas: quien ve el contador nuevo ve tambien los datos que lo acompanan.
    for (size_t i = 0; i < s.seqLenRev.size(); ++i) s.seqLenRev[i] = sSeqLenRev_[i].load(std::memory_order_acquire);
    s.forkDone = sForkDone_.load(std::memory_order_acquire);
    s.loopEventCount = sLoopCount_.load(rx);
    s.curSeq = sCur_.load(rx);
    s.nextSeq = sNext_.load(rx);
    for (size_t i = 0; i < s.seqEventCount.size(); ++i) {
        s.seqEventCount[i] = sSeqCount_[i].load(rx);
        s.seqBars[i] = static_cast<uint8_t>(sSeqBars_[i].load(rx));
    }
    const uint32_t sf = sSongFlags_.load(rx);
    s.songMode = (sf & 1u) != 0;
    s.songLoop = (sf & 2u) != 0;
    s.songPos = sSongPos_.load(rx);
    s.songRep = sSongRep_.load(rx);
    s.songSteps = std::min(std::max(sSongN_.load(rx), 0), kMaxSongSteps);
    for (int i = 0; i < s.songSteps; ++i) {
        const uint32_t v = sSong_[static_cast<size_t>(i)].load(rx);
        s.song[static_cast<size_t>(i)].seq = static_cast<uint8_t>(v & 0xFF);
        s.song[static_cast<size_t>(i)].reps = static_cast<uint8_t>((v >> 8) & 0xFF);
    }
    return s;
}

bool Engine::copySequence(std::vector<SeqEvent>& out, int timeoutMs) {
    return copySequenceRange(-1, 0, 0xFFFFFFFFu, out, timeoutMs);
}

bool Engine::copySequenceRange(int seq, uint32_t fromTick, uint32_t toTick, std::vector<SeqEvent>& out, int timeoutMs) {
    std::lock_guard<std::mutex> lk(exportMutex_);
    exportSeq_.store(seq, std::memory_order_relaxed);
    exportFrom_.store(fromTick, std::memory_order_relaxed);
    exportTo_.store(toTick, std::memory_order_relaxed);
    const uint32_t req = exportReq_.fetch_add(1, std::memory_order_acq_rel) + 1;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (exportDone_.load(std::memory_order_acquire) != req) {
        if (std::chrono::steady_clock::now() >= deadline) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    const uint32_t n = exportBuf_->size();
    out.resize(n);
    exportBuf_->copyTo(out.data(), n);
    return true;
}

bool Engine::loadSequence(const SeqEvent* events, size_t count) {
    std::lock_guard<std::mutex> lk(importMutex_);
    if (importPending_.load(std::memory_order_acquire)) return false;
    const uint32_t n = count > kMaxSeqEvents ? kMaxSeqEvents : static_cast<uint32_t>(count);
    importBuf_->assign(events, n);
    importPending_.store(true, std::memory_order_release);
    return true;
}

bool Engine::loadBank(const SequenceBank& bank) {
    std::lock_guard<std::mutex> lk(importMutex_);
    if (bankPending_.load(std::memory_order_acquire)) return false;
    for (int i = 0; i < kSequenceCount; ++i) {
        const auto& v = bank.events[static_cast<size_t>(i)];
        const uint32_t n = v.size() > kMaxSeqEvents ? kMaxSeqEvents : static_cast<uint32_t>(v.size());
        importBank_[i].assign(v.data(), n);
        const int b = bank.bars[static_cast<size_t>(i)];
        const bool ok = b == 1 || b == 2 || b == 4 || b == 8 || b == 16 || b == 32;
        bankMeta_.bars[static_cast<size_t>(i)] = ok ? b : kDefaultLengthBars;
    }
    bankMeta_.current = std::min(std::max(bank.current, 0), kSequenceCount - 1);
    bankMeta_.songN = static_cast<int>(std::min<size_t>(bank.song.size(), kMaxSongSteps));
    for (int i = 0; i < bankMeta_.songN; ++i) {
        const SongStep& st = bank.song[static_cast<size_t>(i)];
        bankMeta_.song[i].seq = static_cast<uint8_t>(std::min<int>(st.seq, kSequenceCount - 1));
        bankMeta_.song[i].reps = static_cast<uint8_t>(std::min(std::max<int>(st.reps, 1), kMaxSongReps));
    }
    bankMeta_.songMode = bank.songMode;
    bankMeta_.songLoop = bank.songLoop;
    bankPending_.store(true, std::memory_order_release);
    return true;
}

// ---------------------------------------------------------------------------
// Hilo de audio: utilidades
// ---------------------------------------------------------------------------
int Engine::offsetFor(double ticks) const {
    const double o = std::ceil(ticks / tps_ - kEpsOff);
    if (o < 1.0) return 1;
    if (o > static_cast<double>(kBigOffset)) return kBigOffset;
    return static_cast<int>(o);
}

void Engine::playNote(int slot, uint8_t vel, const HitMods& mods) {
    sampler_.noteOnNow(slot, vel, mods);
    if (slot >= 0 && slot < kSlots) triggerCount_[static_cast<size_t>(slot)].fetch_add(1, std::memory_order_relaxed);
    emit(HookKind::NoteOn, slot, vel);
    if (modHook_) modHook_(modHookCtx_, curPos_, slot, mods);
}

void Engine::releaseNote(int slot) {
    sampler_.noteOffNow(slot);
    emit(HookKind::NoteOff, slot, 0);
}

void Engine::triggerClick(bool accent) {
    clickFreq_ = accent ? 1500.0 : 1000.0;
    clickLen_ = std::max(1, static_cast<int>(0.015 * rate_));  // caída de 15 ms
    clickN_ = 0;
    emit(HookKind::Click, accent ? 1 : 0, 0);
}

void Engine::mixClick(float* out, int n) {
    if (clickN_ >= clickLen_) return;
    const double w = 2.0 * kPi * clickFreq_ / static_cast<double>(rate_);
    const int m = std::min(n, clickLen_ - clickN_);
    for (int i = 0; i < m; ++i, ++clickN_) {
        const double env = 1.0 - static_cast<double>(clickN_) / static_cast<double>(clickLen_);
        const float s = static_cast<float>(kClickAmp * env * std::sin(w * static_cast<double>(clickN_)));
        out[2 * i] += s;  // sin recorte: el soft-clip final (Sampler::finishMix) acota la mezcla
        out[2 * i + 1] += s;
    }
}

// Un trozo de hasta kMixChunk frames: voces/canales -> buses de programa y AUX -> master -> cadena MASTER -> click ->
// vol master + soft-clip.
void Engine::renderChunk(float* out, int m, double lfoTick) {
    FxContext ctx;
    ctx.bpm = tempo_;
    ctx.tick = lfoTick;
    ctx.ticksPerSample = tps_;
    float* base = mixBuf_.get();
    MixIO io;
    io.master = out;
    io.chains = chains_.get();
    io.ctx = ctx;
    for (int a = 0; a < kAux; ++a) io.aux[a] = base + static_cast<size_t>(a) * 2 * kMixChunk;
    for (int b = 0; b < kBanks; ++b) {
        // Sin inserts y a 0 dB el programa suma directo en master (sin bus ni coste).
        const bool proc = chains_[kChainPgm0 + b].active() || pgmCur_[b] != 1.0f || pgmTgt_[b] != 1.0f;
        io.pgm[b] = proc ? base + static_cast<size_t>(kAux + b) * 2 * kMixChunk : nullptr;
        sPgmDirect_[static_cast<size_t>(b)].store(!proc, std::memory_order_relaxed);
    }
    sampler_.renderBuses(io, m);

    const int idleLimit = 2 * rate_;
    constexpr float kSilence = 3.1623e-5f;  // -90 dB
    // Un bus (programa o AUX): cadena de inserts, vol/retorno con rampa y suma en master. `sent` = llego senal este trozo.
    auto mixBus = [&](FxChain& ch, float* bus, bool sent, float& cur, float tgt, int& idle, int mi) {
        const bool act = ch.active();
        bool run;
        if (act) {
            if (sent) idle = 0;
            run = idle < idleLimit || ch.generator();
        } else {
            run = sent;
        }
        float g = cur;
        if (!run) {  // vacio o cola extinta: no procesa (el retorno sigue su rampa)
            const float mv = static_cast<float>(m) * retStep_;
            cur = g < tgt ? std::min(tgt, g + mv) : std::max(tgt, g - mv);
            return;
        }
        if (act) ch.process(bus, bus, m, ctx);
        float pkL = 0.0f, pkR = 0.0f, raw = 0.0f;
        for (int i = 0; i < m; ++i) {
            if (g < tgt) g = std::min(tgt, g + retStep_);
            else if (g > tgt) g = std::max(tgt, g - retStep_);
            const float l = bus[2 * i], r = bus[2 * i + 1];
            raw = std::max(raw, std::max(std::fabs(l), std::fabs(r)));
            out[2 * i] += l * g;
            out[2 * i + 1] += r * g;
            pkL = std::max(pkL, std::fabs(l * g));
            pkR = std::max(pkR, std::fabs(r * g));
        }
        cur = g;
        mtrPk_[mi] = std::max(mtrPk_[mi], pkL);
        mtrPk_[mi + 1] = std::max(mtrPk_[mi + 1], pkR);
        if (act && !sent && !ch.generator()) idle = raw < kSilence ? std::min(idleLimit, idle + m) : 0;
    };
    for (int b = 0; b < kBanks; ++b)
        if (io.pgm[b]) mixBus(chains_[kChainPgm0 + b], io.pgm[b], ((io.pgmMask >> b) & 1) != 0, pgmCur_[b], pgmTgt_[b], pgmIdle_[b], kAux * 2 + b * 2);
    for (int a = 0; a < kAux; ++a)
        mixBus(chains_[kChainAux0 + a], io.aux[a], ((io.auxMask >> a) & 1) != 0, auxCur_[a], auxTgt_[a], auxIdle_[a], a * 2);

    // BEAT FX: sobre la suma de programas y AUX, antes de la cadena MASTER (el metronomo y la preescucha quedan fuera).
    beatFx_.process(out, m, ctx);

    FxChain& mc = chains_[kChainMaster];
    if (mc.active()) mc.process(out, out, m, ctx);
    mixClick(out, m);
    float pkL = 0.0f, pkR = 0.0f;
    sampler_.finishMix(out, m, &pkL, &pkR);
    mtrPk_[kMeters - 2] = std::max(mtrPk_[kMeters - 2], pkL);
    mtrPk_[kMeters - 1] = std::max(mtrPk_[kMeters - 1], pkR);
    // Efectos que acaban de salir de un fundido: a la cola de basura (nunca se destruyen aqui).
    for (int c = 0; c < kChains; ++c)
        for (int sl = 0; sl < chains_[c].slots(); ++sl) drainRetired(chains_[c].unit(sl));
}

void Engine::drainRetired(FxUnit& u) {
    if (!u.hasRetired()) return;
    std::unique_ptr<FxEffect> r = u.takeRetired();
    if (!fxGarbage_.try_push(std::move(r))) u.restoreRetired(std::move(r));  // cola llena (no deberia): se reintenta
}

void Engine::renderSegment(float* out, int n) {
    const bool running = state_ == Transport::Playing || state_ == Transport::Recording;
    const double t0 = running ? tickPos_ : fxFreeTick_;
    for (int off = 0; off < n; off += kMixChunk) {
        const int m = std::min(kMixChunk, n - off);
        renderChunk(out + 2 * static_cast<size_t>(off), m, t0 + static_cast<double>(off) * tps_);
    }
    if (!running) {
        fxFreeTick_ += static_cast<double>(n) * tps_;
        if (fxFreeTick_ >= 61440.0) fxFreeTick_ = std::fmod(fxFreeTick_, 61440.0);  // multiplo de todos los periodos del LFO
    }
}

// ---------------------------------------------------------------------------
// Canal de preescucha
// ---------------------------------------------------------------------------
void Engine::pushPreview(PrevCmd&& c) {
    std::lock_guard<std::mutex> lk(prevMutex_);
    std::shared_ptr<const Sample> g;
    while (prevGarbage_.try_pop(g)) g.reset();  // el destructor corre aqui, en el hilo de control
    prevQ_.try_push(std::move(c));              // cola llena: se descarta (la preescucha es opcional)
}

void Engine::previewPlay(std::shared_ptr<const Sample> s) {
    PrevCmd c;
    c.stop = !s;
    c.s = std::move(s);
    pushPreview(std::move(c));
}

void Engine::previewPlayRegion(std::shared_ptr<const Sample> s, uint32_t startFrame, uint32_t endFrame) {
    PrevCmd c;
    c.stop = !s;
    c.s = std::move(s);
    c.startF = startFrame;
    c.endF = endFrame;
    pushPreview(std::move(c));
}

void Engine::previewStop() {
    PrevCmd c;
    c.stop = true;
    pushPreview(std::move(c));
}

void Engine::collectPreviewGarbage() {
    std::lock_guard<std::mutex> lk(prevMutex_);
    std::shared_ptr<const Sample> g;
    while (prevGarbage_.try_pop(g)) g.reset();
}

// Audio: manda el shared_ptr a la cola de basura (o lo deja en un hueco si esta llena; nunca lo destruye aqui
// salvo que los 8 huecos tambien esten ocupados, lo que exigiria >70 samples sin recoger).
void Engine::retirePreview(std::shared_ptr<const Sample>&& s) {
    if (!s) return;
    if (prevGarbage_.try_push(std::move(s))) return;
    for (auto& st : prevStuck_)
        if (!st) {
            st = std::move(s);
            return;
        }
}

void Engine::drainPreview() {
    for (auto& st : prevStuck_)
        if (st && prevGarbage_.try_push(std::move(st))) st.reset();
    PrevCmd c;
    while (prevQ_.try_pop(c)) {
        retirePreview(std::move(prevB_.s));
        prevB_ = PrevVoice();
        if (prevA_.s) {  // la actual se apaga con fade
            prevB_.s = std::move(prevA_.s);
            prevB_.pos = prevA_.pos;
            prevB_.step = prevA_.step;
            prevB_.endPos = prevA_.endPos;
            prevB_.env = prevA_.env;
            prevB_.fadingOut = true;
            prevA_ = PrevVoice();
        }
        if (!c.stop && c.s && c.s->frames() > 0) {
            prevA_.s = std::move(c.s);
            prevA_.pos = static_cast<double>(c.startF);
            prevA_.endPos = c.endF > 0 ? static_cast<double>(c.endF) : 0.0;
            prevA_.step = prevA_.s->sampleRate > 0 ? static_cast<double>(prevA_.s->sampleRate) / static_cast<double>(rate_) : 1.0;
            prevA_.env = 0.0f;
            prevA_.fadingOut = false;
            // Publica ya el estado (antes del contador): quien vea el contador nuevo ve tambien activo + cabezal
            sPreviewActive_.store(true, std::memory_order_relaxed);
            sPreviewPos_.store(static_cast<int64_t>(c.startF), std::memory_order_relaxed);
            sPreviewStarts_.fetch_add(1, std::memory_order_release);
        } else {
            retirePreview(std::move(c.s));
        }
    }
}

void Engine::mixPreview(float* out, int n) {
    if (!prevA_.s && !prevB_.s) return;
    mixPreviewVoice(prevB_, out, n);
    mixPreviewVoice(prevA_, out, n);
}

void Engine::mixPreviewVoice(PrevVoice& v, float* out, int n) {
    if (!v.s) return;
    const Sample& s = *v.s;
    const size_t frames = s.frames();
    const size_t limit = v.endPos > 0.0 ? std::min(frames, static_cast<size_t>(v.endPos)) : frames;
    const double tail = v.endPos > 0.0 ? std::max(1.0, 0.004 * static_cast<double>(s.sampleRate > 0 ? s.sampleRate : rate_)) : 0.0;
    const float* d = s.data.data();
    const bool st = s.channels >= 2;
    const size_t ch = st ? 2 : 1;
    const float inc = 1.0f / static_cast<float>(std::max(1, static_cast<int>(0.003 * rate_)));
    const float dec = 1.0f / static_cast<float>(std::max(1, static_cast<int>(0.015 * rate_)));
    for (int i = 0; i < n; ++i) {
        const size_t i0 = static_cast<size_t>(v.pos);
        if (i0 >= limit) {
            retirePreview(std::move(v.s));
            v = PrevVoice();
            return;
        }
        const size_t i1 = i0 + 1 < frames ? i0 + 1 : i0;
        const float f = static_cast<float>(v.pos - static_cast<double>(i0));
        const float l = d[i0 * ch] + (d[i1 * ch] - d[i0 * ch]) * f;
        const float r = st ? d[i0 * ch + 1] + (d[i1 * ch + 1] - d[i0 * ch + 1]) * f : l;
        if (v.fadingOut) {
            v.env -= dec;
            if (v.env <= 0.0f) {
                retirePreview(std::move(v.s));
                v = PrevVoice();
                return;
            }
        } else if (v.env < 1.0f) {
            v.env = std::min(1.0f, v.env + inc);
        }
        float g = kPreviewGain * v.env;
        if (tail > 0.0) {  // fade de salida corto al final de la region
            const double rem = static_cast<double>(limit) - v.pos;
            if (rem < tail) g *= static_cast<float>(std::max(0.0, rem) / tail);
        }
        out[2 * i] = std::max(-1.0f, std::min(1.0f, out[2 * i] + l * g));
        out[2 * i + 1] = std::max(-1.0f, std::min(1.0f, out[2 * i + 1] + r * g));
        v.pos += v.step;
    }
}

void Engine::snapshotUndo() {
    ++seqRev_;
    editSnapValid_ = false;
    undo_.pushSlot().copyFrom(seq());  // preasignado: solo copia los eventos usados
    redo_.clear();                     // un cambio nuevo invalida el futuro
}

// Ediciones: la primera deja un snapshot; las siguientes, separadas menos de 500 ms (reloj de muestras), lo comparten.
void Engine::editSnapshot() {
    const int64_t now = samplesDone_ + curPos_;
    const int64_t window = static_cast<int64_t>(rate_) / 2;
    if (editSnapValid_ && now - editLastT_ < window) {
        editLastT_ = now;
        return;
    }
    snapshotUndo();  // pone editSnapValid_ = false
    editSnapValid_ = true;
    editLastT_ = now;
}

void Engine::afterEdit() {
    ++seqRev_;
    resyncCursor();
}

void Engine::undoNow() {
    if (undo_.count == 0) return;
    ++seqRev_;
    redo_.pushSlot().copyFrom(seq());
    const int bars = undo_.topBars();
    seq().copyFrom(undo_.top());
    undo_.pop();
    if (bars > 0) {
        redo_.topBars() = seqBars_[cur_];
        setActiveBarsFromUndo(bars);
    }
    editSnapValid_ = false;
    undoPass_ = 0;
    eraseSnap_ = false;
    resyncCursor();
    clearRec();
}

void Engine::redoNow() {
    if (redo_.count == 0) return;
    ++seqRev_;
    undo_.pushSlot().copyFrom(seq());
    const int bars = redo_.topBars();
    seq().copyFrom(redo_.top());
    redo_.pop();
    if (bars > 0) {
        undo_.topBars() = seqBars_[cur_];
        setActiveBarsFromUndo(bars);
    }
    editSnapValid_ = false;
    undoPass_ = 0;
    eraseSnap_ = false;
    resyncCursor();
    clearRec();
}

// Undo / redo de una secuencia doblada. Si el cabezal queda fuera del loop corto se pliega al mismo punto de la primera
// mitad (mismo contenido): no se sueltan las notas que suenan.
void Engine::setActiveBarsFromUndo(int bars) {
    seqBars_[cur_] = bars;
    bars_ = bars;
    ++seqLenRev_[cur_];
    const double L = static_cast<double>(loopTicks());
    if (tickPos_ >= L) {
        tickPos_ = std::fmod(tickPos_, L);
        if (state_ == Transport::Playing || state_ == Transport::Recording) {
            ++pass_;
            repArmed_ = false;
            resyncClick();
            resyncBar();
        }
    }
    for (int i = 0; i < kSlots; ++i) swMark_[i] = false;
}

void Engine::resyncCursor() {
    const double x = tickPos_ - kEpsDue * tps_;
    nextIdx_ = seq().lowerBound(x <= 0.0 ? 0u : static_cast<uint32_t>(std::ceil(x)));
}

void Engine::clearRec() {
    for (int i = 0; i < kSlots; ++i) recValid_[i] = false;
}

// Cambia la secuencia activa (hilo de audio). Suelta los noteOffs pendientes y vacia el undo y el redo. No toca el
// reloj del click, del compas ni del repeat: si se llama al final del loop (tickPos_ ya envuelto) siguen vigentes.
void Engine::switchSeq(int i) {
    if (i < 0 || i >= kSequenceCount) return;
    next_ = -1;
    if (i == cur_) return;
    for (int k = 0; k < nPending_; ++k) releaseNote(pending_[k].slot);
    nPending_ = 0;
    cur_ = i;
    bars_ = seqBars_[i];
    undo_.clear();
    redo_.clear();
    undoPass_ = 0;
    eraseSnap_ = false;
    editSnapValid_ = false;
    if (tickPos_ >= static_cast<double>(loopTicks())) tickPos_ = std::fmod(tickPos_, static_cast<double>(loopTicks()));
    ++seqRev_;
    clearRec();
    resyncCursor();
    noPrev_ = true;  // secuencia recien cambiada: sin compas anterior (solo importa si el transporte esta en marcha)
}

// Fin del loop (tickPos_ ya envuelto): song o NEXT.
void Engine::onLoopEnd() {
    int target = -1;
    bool stopSong = false;
    if (songMode_ && songN_ > 0) {
        songClamp();
        if (songRestart_) {
            songRestart_ = false;
            songPos_ = 0;
            songRep_ = 0;
        } else if (++songRep_ >= static_cast<int>(song_[songPos_].reps)) {
            songRep_ = 0;
            if (++songPos_ >= songN_) {
                songPos_ = 0;
                if (!songLoop_) stopSong = true;
            }
        }
        target = song_[songPos_].seq;
    } else if (next_ >= 0) {
        target = next_;
    }
    next_ = -1;
    if (stopSong) {
        stopNow();
        tickPos_ = 0.0;
    }
    if (target >= 0 && target != cur_ && !stopSong) {
        // Golpes grabados en los ultimos kPreRollMs de la secuencia que se cierra: pertenecen a la nueva (su tick 0).
        SeqEvent moved[kSlots];
        int nMoved = 0;
        Sequence& old = seq();
        for (int slot = 0; slot < kSlots; ++slot) {
            if (!swMark_[slot]) continue;
            swMark_[slot] = false;
            if (swPass_[slot] + 1 != pass_) continue;  // marca de una pasada anterior (p. ej. tras un Locate)
            for (uint32_t i = old.lowerBound(swTick_[slot]); i < old.size() && old[i].tick == swTick_[slot]; ++i) {
                if (old[i].slot == slot && old[i].pass == swPass_[slot]) {
                    moved[nMoved++] = old[i];
                    old.removeAt(i);
                    break;
                }
            }
        }
        switchSeq(target);
        // El bucle acaba de envolver: los eventos de la nueva secuencia desde el tick 0 ya vencen (tickPos_ puede traer un
        // resto fraccionario de ticks del cambio de bloque; resyncCursor lo trata como salto y se saltaria el tick 0).
        nextIdx_ = 0;
        if (state_ == Transport::Playing || state_ == Transport::Recording) {
            for (int k = 0; k < nMoved; ++k) {
                const SeqEvent& e = moved[k];
                const uint32_t tick = quantizeTick(0.0);
                HitMods hm;
                hm.tune = e.tune;
                hm.cutoff = e.cutoff;
                hm.length = e.length;
                if (recordEvent(e.slot, e.vel, hm, tick, 0, nullptr) && held_[e.slot]) {
                    recValid_[e.slot] = true;  // si sigue pulsado, el padUp fija la duracion
                    recTick_[e.slot] = tick;
                    recPass_[e.slot] = pass_;
                }
            }
        }
    } else if (stopSong) {
        resyncCursor();
    } else if (target >= 0 && target != cur_) {
        switchSeq(target);
    }
    for (int i = 0; i < kSlots; ++i) swMark_[i] = false;
}

void Engine::songClamp() {
    if (songN_ <= 0) {
        songN_ = 0;
        songPos_ = songRep_ = 0;
        return;
    }
    if (songPos_ < 0 || songPos_ >= songN_) {
        songPos_ = songPos_ < 0 ? 0 : songN_ - 1;
        songRep_ = 0;
    }
    const int r = static_cast<int>(song_[songPos_].reps);
    if (songRep_ < 0) songRep_ = 0;
    if (songRep_ >= r) songRep_ = r - 1;
}

void Engine::songInsNow(int pos, int seq, int reps) {
    if (songN_ >= kMaxSongSteps) return;
    pos = std::min(std::max(pos, 0), songN_);
    for (int k = songN_; k > pos; --k) song_[k] = song_[k - 1];
    song_[pos].seq = static_cast<uint8_t>(std::min(std::max(seq, 0), kSequenceCount - 1));
    song_[pos].reps = static_cast<uint8_t>(std::min(std::max(reps, 1), kMaxSongReps));
    ++songN_;
    const bool running = state_ == Transport::Playing || state_ == Transport::Recording;
    if (running && songN_ > 1 && pos <= songPos_) ++songPos_;
    songClamp();
}

void Engine::songRemNow(int pos) {
    if (pos < 0 || pos >= songN_) return;
    for (int k = pos; k + 1 < songN_; ++k) song_[k] = song_[k + 1];
    --songN_;
    const bool running = state_ == Transport::Playing || state_ == Transport::Recording;
    if (running) {
        if (pos < songPos_) --songPos_;
        else if (pos == songPos_) songRep_ = 0;
    }
    songClamp();
}

void Engine::songSetNow(int pos, int seq, int reps) {
    if (pos < 0 || pos >= songN_) return;
    song_[pos].seq = static_cast<uint8_t>(std::min(std::max(seq, 0), kSequenceCount - 1));
    song_[pos].reps = static_cast<uint8_t>(std::min(std::max(reps, 1), kMaxSongReps));
    songClamp();
}

// Tras cambiar la longitud del loop activo en marcha (copiar una secuencia encima): coloca el cabezal dentro del
// loop nuevo y re-sincroniza click, compas, repeat y cursor.
void Engine::relocateAfterLength() {
    const double L = static_cast<double>(loopTicks());
    if (tickPos_ >= L) tickPos_ = std::fmod(tickPos_, L);
    if (state_ == Transport::Playing || state_ == Transport::Recording) {
        for (int i = 0; i < nPending_; ++i) releaseNote(pending_[i].slot);
        nPending_ = 0;
        ++pass_;
        repArmed_ = false;
        resyncClick();
        resyncBar();
    }
    clearRec();
    resyncCursor();
}

void Engine::seqLenNow(int index, int bars) {
    if (!(bars == 1 || bars == 2 || bars == 4 || bars == 8 || bars == 16 || bars == 32)) return;
    if (index < 0) index = cur_;
    if (index >= kSequenceCount) return;
    if (index == cur_) {
        if (state_ != Transport::Stopped) return;  // la activa solo cambia de longitud parada
        seqBars_[index] = bars;
        bars_ = bars;
        if (tickPos_ >= static_cast<double>(loopTicks())) tickPos_ = 0.0;
        resyncCursor();
    } else {
        seqBars_[index] = bars;
    }
}

void Engine::copySeqNow(int src, int dst) {
    if (src < 0 || src >= kSequenceCount || dst < 0 || dst >= kSequenceCount || src == dst) return;
    if (dst == cur_) {
        snapshotUndo();
        undoPass_ = 0;
    }
    seqs_[dst].copyFrom(seqs_[src]);
    seqBars_[dst] = seqBars_[src];
    ++seqRev_;
    if (dst == cur_) {
        bars_ = seqBars_[dst];
        relocateAfterLength();
    }
}

void Engine::selectSeqNow(int i) {
    if (i < 0 || i >= kSequenceCount) return;
    if (state_ == Transport::Stopped || state_ == Transport::CountIn) {
        switchSeq(i);  // parado: ya (tambien cancela un NEXT)
    } else {
        next_ = i == cur_ ? -1 : i;  // en marcha: NEXT al final del loop
    }
}

uint32_t Engine::heldDurTicks(int slot) const {
    if (slot < 0 || slot >= kSlots || !recValid_[slot] || sampler_.padMode(slot) != PadParams::NoteOn) return 0;
    const double L = static_cast<double>(loopTicks());
    const double ticks = (static_cast<double>(samplesDone_ + curPos_) - downT_[slot]) * tps_;
    return static_cast<uint32_t>(std::max(1.0, std::min(L - 1.0, std::round(ticks))));
}

void Engine::forkSeqNow(int src, int dst) {
    ++forkDone_;
    if (src < 0 || src >= kSequenceCount || dst < 0 || dst >= kSequenceCount || src == dst) return;
    Sequence& d = seqs_[dst];
    if (!d.empty()) return;  // nunca sobrescribe
    d.copyFrom(seqs_[src]);
    seqBars_[dst] = seqBars_[src];
    if (src == cur_ && state_ == Transport::Recording) {
        for (int slot = 0; slot < kSlots; ++slot) {
            const uint32_t dur = heldDurTicks(slot);
            if (dur == 0) continue;
            for (uint32_t i = d.lowerBound(recTick_[slot]); i < d.size() && d[i].tick == recTick_[slot]; ++i) {
                if (d[i].slot == slot && d[i].pass == recPass_[slot] && d[i].durTicks == 0) {
                    d.at(i).durTicks = dur;
                    break;
                }
            }
        }
    }
    ++seqRev_;
    if (dst == cur_) {  // carrera: el NEXT hacia `dst` (vacia) ya se cumplio
        bars_ = seqBars_[dst];
        relocateAfterLength();
    }
    selectSeqNow(dst);
}

// Los indices de la primera mitad no cambian (las copias van al final), asi que el cursor sigue valiendo y nada se
// redispara. Las copias llevan pass = 0 para sonar tambien en la pasada en curso.
void Engine::doubleSeqNow() {
    const int bars = seqBars_[cur_];
    Sequence& s = seq();
    const uint32_t L = loopTicks();
    const uint32_t n = s.lowerBound(L);
    ++seqLenRev_[cur_];  // tambien si se rechaza: el anfitrion vuelve a leer la longitud real
    if (bars * 2 > kMaxLengthBars || n * 2 > kMaxSeqEvents) return;
    snapshotUndo();
    undo_.topBars() = bars;
    undoPass_ = 0;
    eraseSnap_ = false;
    s.eraseRange(L, 0xFFFFFFFFu);  // restos ocultos tras el final del loop (no sonaban)
    for (uint32_t i = 0; i < n; ++i) {
        SeqEvent e = s[i];
        if (e.durTicks == 0 && state_ == Transport::Recording && e.slot < kSlots && recValid_[e.slot] &&
            e.tick == recTick_[e.slot] && e.pass == recPass_[e.slot])
            e.durTicks = heldDurTicks(e.slot);
        e.tick += L;
        e.pass = 0;
        s.insert(e);
    }
    nextIdx_ = std::min(nextIdx_, n);
    seqBars_[cur_] = bars * 2;
    bars_ = bars * 2;
    for (int i = 0; i < kSlots; ++i) swMark_[i] = false;  // el fin del loop ya no es el mismo
}

void Engine::clearSeqNow(int i) {
    if (i < 0 || i >= kSequenceCount) return;
    if (i == cur_) {
        if (!seq().empty()) {
            snapshotUndo();
            undoPass_ = 0;
            seq().clear();
            nextIdx_ = 0;
            clearRec();
        }
    } else if (!seqs_[i].empty()) {
        seqs_[i].clear();
        ++seqRev_;
    }
}

// --- Edicion de eventos de la secuencia activa ---
void Engine::evAddNow(int slot, uint32_t tick, uint8_t vel, uint32_t dur, const HitMods& m) {
    if (slot < 0 || slot >= kSlots || tick >= loopTicks()) return;
    Sequence& s = seq();
    if (s.full()) {
        ++dropped_;
        return;
    }
    editSnapshot();
    SeqEvent e;
    e.tick = tick;
    e.slot = static_cast<uint16_t>(slot);
    e.vel = vel == 0 ? 1 : (vel > 127 ? 127 : vel);
    e.durTicks = dur;
    e.pass = 0;
    e.tune = m.tune;
    e.cutoff = m.cutoff;
    e.length = m.length;
    s.insert(e);
    afterEdit();
}

void Engine::evRemNow(int slot, uint32_t tick) {
    const uint32_t lo = tick > 0 ? tick - 1 : 0;
    const uint32_t hi = tick >= 0xFFFFFFF0u ? 0xFFFFFFFFu : tick + 2;
    Sequence& s = seq();
    bool any = false;
    for (uint32_t i = s.lowerBound(lo); i < s.size() && s[i].tick < hi && !any; ++i) any = s[i].slot == slot;
    if (!any) return;
    editSnapshot();
    s.eraseRange(lo, hi, slot);
    afterEdit();
}

void Engine::evVelNow(int slot, uint32_t tick, uint8_t vel) {
    const uint8_t v = vel == 0 ? 1 : (vel > 127 ? 127 : vel);
    const uint32_t lo = tick > 0 ? tick - 1 : 0;
    const uint32_t hi = tick >= 0xFFFFFFF0u ? 0xFFFFFFFFu : tick + 2;
    Sequence& s = seq();
    bool any = false;
    for (uint32_t i = s.lowerBound(lo); i < s.size() && s[i].tick < hi && !any; ++i) any = s[i].slot == slot && s[i].vel != v;
    if (!any) return;
    editSnapshot();
    for (uint32_t i = s.lowerBound(lo); i < s.size() && s[i].tick < hi; ++i)
        if (s[i].slot == slot) s.at(i).vel = v;
    afterEdit();
}

void Engine::evMoveNow(int slot, uint32_t tick, uint32_t newTick) {
    const uint32_t L = loopTicks();
    if (newTick >= L) newTick = L - 1;
    const uint32_t lo = tick > 0 ? tick - 1 : 0;
    const uint32_t hi = tick >= 0xFFFFFFF0u ? 0xFFFFFFFFu : tick + 2;
    Sequence& s = seq();
    constexpr int kMaxMove = 64;
    SeqEvent tmp[kMaxMove];
    int n = 0;
    bool change = false;
    for (uint32_t i = s.lowerBound(lo); i < s.size() && s[i].tick < hi && n < kMaxMove; ++i)
        if (s[i].slot == slot) {
            tmp[n++] = s[i];
            if (s[i].tick != newTick) change = true;
        }
    if (n == 0 || !change) return;
    editSnapshot();
    s.eraseRange(lo, hi, slot);
    for (int k = 0; k < n; ++k) {
        tmp[k].tick = newTick;
        tmp[k].pass = 0;
        s.insert(tmp[k]);
    }
    afterEdit();
}

void Engine::stepToggleNow(const Cmd& c) {
    const int slot = c.i;
    const uint32_t tick = c.u, tol = c.u2;
    const uint32_t lo = tick > tol ? tick - tol : 0;
    const uint32_t hi = tol == 0 ? tick + 1 : tick + tol;
    Sequence& s = seq();
    bool any = false;
    for (uint32_t i = s.lowerBound(lo); i < s.size() && s[i].tick < hi && !any; ++i) any = s[i].slot == slot;
    if (any) {
        editSnapshot();
        s.eraseRange(lo, hi, slot);
        afterEdit();
    } else {
        const uint32_t dur = sampler_.padMode(slot) == PadParams::NoteOn ? tol * 2 : 0u;
        evAddNow(slot, tick, c.vel, dur, HitMods());
    }
}

void Engine::stepAccentNow(const Cmd& c) {
    const int slot = c.i;
    const uint32_t tick = c.u, tol = c.u2;
    const uint8_t accent = c.vel == 0 ? 1 : (c.vel > 127 ? 127 : c.vel);
    const uint8_t normal = static_cast<uint8_t>(std::min(std::max(c.i2, 1), 127));
    const uint32_t lo = tick > tol ? tick - tol : 0;
    const uint32_t hi = tol == 0 ? tick + 1 : tick + tol;
    Sequence& s = seq();
    bool any = false, allAccent = true;
    for (uint32_t i = s.lowerBound(lo); i < s.size() && s[i].tick < hi; ++i)
        if (s[i].slot == slot) {
            any = true;
            if (s[i].vel < accent) allAccent = false;
        }
    if (!any) {
        const uint32_t dur = sampler_.padMode(slot) == PadParams::NoteOn ? tol * 2 : 0u;
        evAddNow(slot, tick, accent, dur, HitMods());
        return;
    }
    const uint8_t target = allAccent ? normal : accent;
    editSnapshot();
    for (uint32_t i = s.lowerBound(lo); i < s.size() && s[i].tick < hi; ++i)
        if (s[i].slot == slot) s.at(i).vel = target;
    afterEdit();
}

// Importacion de las 16 secuencias (loadBank), hilo de audio.
void Engine::applyBank() {
    const BankMeta& m = bankMeta_;
    for (int k = 0; k < nPending_; ++k) releaseNote(pending_[k].slot);
    nPending_ = 0;
    if (m.current == cur_) {
        snapshotUndo();  // la carga de la secuencia activa se puede deshacer
    } else {
        undo_.clear();
        redo_.clear();
        editSnapValid_ = false;
        ++seqRev_;
    }
    for (int i = 0; i < kSequenceCount; ++i) {
        seqs_[i].copyFrom(importBank_[i]);
        seqBars_[i] = m.bars[static_cast<size_t>(i)];
    }
    cur_ = m.current;
    next_ = -1;
    bars_ = seqBars_[cur_];
    songN_ = m.songN;
    for (int i = 0; i < songN_; ++i) song_[i] = m.song[i];
    songMode_ = m.songMode;
    songLoop_ = m.songLoop;
    songPos_ = songRep_ = 0;
    songRestart_ = false;
    undoPass_ = 0;
    eraseSnap_ = false;
    if (tickPos_ >= static_cast<double>(loopTicks())) tickPos_ = 0.0;
    ++seqRev_;
    clearRec();
    resyncCursor();
}

// Vista de pasos: por slot, mascara de celdas con eventos, con acento y cuantos eventos hay en la ventana.
void Engine::publishView() {
    const uint32_t gen = viewReqGen_.load(std::memory_order_acquire);
    if (gen == viewGenSeen_ && viewRevSeen_ == seqRev_) return;
    const uint32_t from = viewFrom_.load(std::memory_order_relaxed);
    const uint32_t cell = std::max<uint32_t>(1, viewCell_.load(std::memory_order_relaxed));
    uint16_t on[kSlots] = {}, acc[kSlots] = {}, cnt[kSlots] = {};
    const Sequence& s = seq();
    const int64_t span = static_cast<int64_t>(cell) * kViewCells;
    const int64_t half = static_cast<int64_t>(cell / 2);
    const uint32_t first = from > cell / 2 ? from - cell / 2 : 0;
    for (uint32_t i = s.lowerBound(first); i < s.size(); ++i) {
        const SeqEvent& e = s[i];
        const int64_t rel = static_cast<int64_t>(e.tick) + half - static_cast<int64_t>(from);
        if (rel >= span) break;
        if (rel < 0 || e.slot >= kSlots) continue;
        const int c = static_cast<int>(rel / static_cast<int64_t>(cell));
        on[e.slot] = static_cast<uint16_t>(on[e.slot] | (1u << c));
        if (e.vel >= kAccentVel) acc[e.slot] = static_cast<uint16_t>(acc[e.slot] | (1u << c));
        if (cnt[e.slot] < 0xFFFF) ++cnt[e.slot];
    }
    for (size_t i = 0; i < static_cast<size_t>(kSlots); ++i) {
        sViewOn_[i].store(on[i], std::memory_order_relaxed);
        sViewAcc_[i].store(acc[i], std::memory_order_relaxed);
        sViewCnt_[i].store(cnt[i], std::memory_order_relaxed);
    }
    viewGenSeen_ = gen;
    viewRevSeen_ = seqRev_;
    sViewGen_.store(gen, std::memory_order_release);
}

uint32_t Engine::quantizeTick(double raw) const {
    const double L = static_cast<double>(loopTicks());
    double t = std::fmod(raw, L);
    if (t < 0.0) t += L;
    double best = t;
    if (quantOn_) {
        const double g = static_cast<double>(gridTicks(quantGrid_));
        const double sw = (quantGrid_ == Grid::Q8 || quantGrid_ == Grid::Q16)
                              ? (static_cast<double>(swing_) - 50.0) / 50.0 * g
                              : 0.0;
        const double k0 = std::floor(t / g);
        double bestD = 1e300;
        for (int dk = -1; dk <= 2; ++dk) {
            const double k = k0 + dk;
            const long long ki = static_cast<long long>(k);
            const double pos = k * g + ((ki & 1) ? sw : 0.0);
            const double d = std::fabs(t - pos);
            if (d < bestD) {
                bestD = d;
                best = pos;
            }
        }
    }
    if (resStep_ > 1) {  // Res 96: la resolucion interna es de 10 ticks (960/96), no cuantizacion musical
        const double q = static_cast<double>(resStep_);
        best = std::floor(best / q + 0.5) * q;
    }
    long long p = std::llround(best) % static_cast<long long>(loopTicks());
    if (p < 0) p += loopTicks();
    return static_cast<uint32_t>(p);
}

bool Engine::recordEvent(int slot, uint8_t vel, const HitMods& mods, uint32_t tick, uint32_t dur, int* idxOut) {
    Sequence& s = seq();
    if (s.full()) {
        ++dropped_;
        return false;
    }
    if (undoPass_ != pass_) {  // primera nota de esta pasada: snapshot para undo
        snapshotUndo();
        undoPass_ = pass_;
    }
    SeqEvent e;
    e.tick = tick;
    e.slot = static_cast<uint16_t>(slot);
    e.vel = vel;
    e.durTicks = dur;
    e.pass = pass_;
    e.tune = mods.tune;
    e.cutoff = mods.cutoff;
    e.length = mods.length;
    const int idx = s.insert(e);
    if (idx < 0) {
        ++dropped_;
        return false;
    }
    if (static_cast<uint32_t>(idx) < nextIdx_) ++nextIdx_;
    ++seqRev_;  // el contenido de la secuencia activa cambio
    if (idxOut) *idxOut = idx;
    return true;
}

// ---------------------------------------------------------------------------
// Transporte
// ---------------------------------------------------------------------------
void Engine::beginRunning(Transport t) {
    state_ = t;
    ++pass_;
    nPending_ = 0;
    clearRec();
    repArmed_ = false;
    if (tickPos_ >= static_cast<double>(loopTicks()) || tickPos_ < 0.0) tickPos_ = 0.0;
    resyncCursor();
    noPrev_ = tickPos_ == 0.0;  // toma desde el inicio: sin compas anterior donde envolver un golpe de tick negativo
    const double x = tickPos_ - kEpsDue * tps_;
    clickNext_ = x <= 0.0 ? 0.0 : std::ceil(x / kPpq) * kPpq;
    resyncBar();
}

void Engine::resyncBar() {
    const double x = tickPos_ - kEpsDue * tps_;
    barNext_ = x <= 0.0 ? 0.0 : std::ceil(x / kTicksPerBar) * kTicksPerBar;
}

void Engine::resyncClick() {
    const double x = tickPos_ - kEpsDue * tps_;
    clickNext_ = x <= 0.0 ? 0.0 : std::ceil(x / kPpq) * kPpq;
}

void Engine::stopNow() {
    for (int i = 0; i < nPending_; ++i) releaseNote(pending_[i].slot);
    nPending_ = 0;
    state_ = Transport::Stopped;
    repArmed_ = false;
    clearRec();
    for (int i = 0; i < kSlots; ++i) preIn_[i] = false;
    if (next_ >= 0) switchSeq(next_);  // un NEXT en cola se aplica al parar
}

// Con songMode ON y una song no vacia, el transporte arranca en el paso de la song (desde el principio si fromStart).
void Engine::songAlign(bool fromStart) {
    if (!(songMode_ && songN_ > 0)) return;
    if (fromStart) {
        songPos_ = 0;
        songRep_ = 0;
    }
    songClamp();
    next_ = -1;
    songRestart_ = false;
    if (song_[songPos_].seq != cur_) switchSeq(song_[songPos_].seq);
}

void Engine::startTransport(bool fromStart) {
    if (fromStart) {
        if (state_ != Transport::Stopped) stopNow();
        tickPos_ = 0.0;
    } else if (state_ != Transport::Stopped) {
        return;
    }
    songAlign(fromStart);
    if (armed_) {
        if (countIn_) {
            state_ = Transport::CountIn;
            ciPos_ = 0.0;
            ciClickNext_ = 0.0;
            repArmed_ = false;
            nPending_ = 0;
            clearRec();
            for (int i = 0; i < kSlots; ++i) preIn_[i] = false;
        } else {
            beginRunning(Transport::Recording);
        }
    } else {
        beginRunning(Transport::Playing);
    }
}

void Engine::refreshRepeat() {
    const bool want = repeatOn_ && !erase_ && heldCount_ > 0;
    if (!want) {
        repArmed_ = false;
        return;
    }
    if (repArmed_) return;
    repArmed_ = true;
    if (state_ == Transport::Playing || state_ == Transport::Recording) {
        const double g = static_cast<double>(gridTicks(repGrid_));
        const double x = tickPos_ - kEpsDue * tps_;
        repNext_ = x <= 0.0 ? 0.0 : std::ceil(x / g) * g;
    } else {
        freeRemain_ = 0.0;  // el primer pad golpea ya y fija la fase del reloj libre
    }
}

void Engine::repeatHit() {
    const bool running = state_ == Transport::Playing || state_ == Transport::Recording;
    const uint32_t g = gridTicks(repGrid_);
    for (int slot = 0; slot < kSlots; ++slot) {
        if (!held_[slot] || muted_[slot]) continue;
        const uint8_t vel = pressure_[slot] ? pressure_[slot] : heldVel_[slot];
        playNote(slot, vel, heldMods_[slot]);
        if (running && state_ == Transport::Recording && repNext_ < static_cast<double>(loopTicks())) {
            const uint32_t dur = sampler_.padMode(slot) == PadParams::NoteOn ? g : 0u;
            recordEvent(slot, vel, heldMods_[slot], static_cast<uint32_t>(repNext_), dur, nullptr);
        }
    }
}

// ---------------------------------------------------------------------------
// Pads
// ---------------------------------------------------------------------------
void Engine::padDownNow(const BlockCmd& bc) {
    const int slot = bc.c.i;
    const uint8_t vel = bc.c.vel;
    if (!held_[slot]) {
        held_[slot] = true;
        ++heldCount_;
    }
    heldVel_[slot] = vel;
    heldMods_[slot] = bc.c.mods;
    pressure_[slot] = 0;
    recValid_[slot] = false;
    if (erase_) return;      // erase: el pad borra, no suena ni se graba
    if (repeatOn_) return;   // los golpes los genera el repeat
    if (muted_[slot]) return;  // silenciado: ni suena ni se graba
    playNote(slot, vel, bc.c.mods);
    const double latSamples = latMs_ * 1e-3 * static_cast<double>(rate_);
    const double latTicks = latSamples * tps_;
    const double dtTicks = (bc.offF - static_cast<double>(curPos_)) * tps_;  // instante del golpe respecto al cabezal del bloque
    if (state_ == Transport::CountIn) {
        // Pre-roll: un golpe en los ultimos kPreRollMs de la cuenta previa (el musico se adelanta al downbeat) se
        // graba en el inicio de la toma. Antes se descartaba: la cuenta previa no graba y el primer golpe se perdia.
        const double rem = static_cast<double>(kTicksPerBar) - (ciPos_ + dtTicks);  // ticks hasta el downbeat
        if (rem <= preRollTicks()) {  // ventana FISICA fija: no se estrecha con la latencia compensada
            preIn_[slot] = true;
            preInVel_[slot] = vel;
            preInMods_[slot] = bc.c.mods;
            preInDownT_[slot] = static_cast<double>(samplesDone_) + bc.offF;
        }
        return;
    }
    if (state_ != Transport::Recording) return;  // el play sin grabar no graba
    const double raw = tickPos_ + dtTicks - latTicks;
    uint32_t tick;
    if (noPrev_ && raw < 0.0 && raw + latTicks >= -preRollTicks()) {
        // Antes del inicio de la toma / de la secuencia recien cambiada no hay compas anterior donde envolver: al 0.
        tick = quantizeTick(0.0);
    } else {
        tick = quantizeTick(raw);
    }
    if (recordEvent(slot, vel, bc.c.mods, tick, 0, nullptr)) {
        recValid_[slot] = true;
        recTick_[slot] = tick;
        recPass_[slot] = pass_;
        downT_[slot] = static_cast<double>(samplesDone_) + bc.offF;
        // Golpe en los ultimos kPreRollMs antes de un cambio de secuencia: se marca para pasarlo a la nueva (onLoopEnd).
        const double L = static_cast<double>(loopTicks());
        if (raw + latTicks >= L - preRollTicks() && raw < L && loopEndTarget() >= 0) {  // ventana FISICA, como el inicio
            swMark_[slot] = true;
            swTick_[slot] = tick;
            swPass_[slot] = pass_;
        }
    }
}

// Ventana de pre-roll en ticks: kPreRollMs, con tope de 1/16 (a tempos altos 80 ms ya serian mas de una semicorchea).
double Engine::preRollTicks() const {
    return std::min(static_cast<double>(gridTicks(Grid::Q16)), kPreRollMs * 1e-3 * static_cast<double>(rate_) * tps_);
}

// Secuencia a la que saltara el motor al acabar el bucle actual (misma logica que onLoopEnd, sin modificar nada);
// -1 si sigue en la misma o el transporte se parara.
int Engine::loopEndTarget() const {
    int target = -1;
    if (songMode_ && songN_ > 0) {
        int pos = std::min(std::max(songPos_, 0), songN_ - 1);
        if (songRestart_) {
            pos = 0;
        } else if (songRep_ + 1 >= static_cast<int>(song_[pos].reps)) {
            if (++pos >= songN_) {
                pos = 0;
                if (!songLoop_) return -1;
            }
        }
        target = song_[pos].seq;
    } else if (next_ >= 0) {
        target = next_;
    }
    return target >= 0 && target != cur_ ? target : -1;
}

// Cierra la cuenta previa: los golpes de pre-roll pasan a la secuencia en el inicio de la toma (ya en la pasada nueva,
// asi que no se redisparan: ya sonaron en vivo).
void Engine::applyPreIn() {
    for (int slot = 0; slot < kSlots; ++slot) {
        if (!preIn_[slot]) continue;
        preIn_[slot] = false;
        if (muted_[slot]) continue;
        const uint32_t tick = quantizeTick(tickPos_);
        if (recordEvent(slot, preInVel_[slot], preInMods_[slot], tick, 0, nullptr) && held_[slot]) {
            recValid_[slot] = true;
            recTick_[slot] = tick;
            recPass_[slot] = pass_;
            downT_[slot] = preInDownT_[slot];
        }
    }
}

void Engine::padUpNow(const BlockCmd& bc) {
    const int slot = bc.c.i;
    if (held_[slot]) {
        held_[slot] = false;
        --heldCount_;
    }
    releaseNote(slot);
    if (!recValid_[slot]) return;
    recValid_[slot] = false;
    if (sampler_.padMode(slot) != PadParams::NoteOn) return;
    const double L = static_cast<double>(loopTicks());
    const double ticks = (static_cast<double>(samplesDone_) + bc.offF - downT_[slot]) * tps_;
    const uint32_t dur = static_cast<uint32_t>(std::max(1.0, std::min(L - 1.0, std::round(ticks))));
    Sequence& s = seq();
    for (uint32_t i = s.lowerBound(recTick_[slot]); i < s.size() && s[i].tick == recTick_[slot]; ++i) {
        if (s[i].slot == slot && s[i].pass == recPass_[slot] && s[i].durTicks == 0) {
            s.at(i).durTicks = dur;
            ++seqRev_;
            break;
        }
    }
}

// ---------------------------------------------------------------------------
// Comandos
// ---------------------------------------------------------------------------
void Engine::exec(const BlockCmd& bc) {
    const Cmd& c = bc.c;
    switch (c.type) {
        case CmdType::PadDown: padDownNow(bc); break;
        case CmdType::PadUp: padUpNow(bc); break;
        case CmdType::PadPressure:
            if (held_[c.i]) pressure_[c.i] = c.vel;
            break;
        case CmdType::Play: startTransport(false); break;
        case CmdType::PlayFromStart: startTransport(true); break;
        case CmdType::Stop: stopNow(); break;
        case CmdType::StopRewind:
            if (state_ == Transport::Stopped) {
                tickPos_ = 0.0;
                resyncCursor();
                sampler_.allNotesOffNow();
                nPending_ = 0;
                songAlign(true);
            } else {
                stopNow();
            }
            break;
        case CmdType::Arm:
            armed_ = c.b;
            if (armed_ && state_ == Transport::Playing) {
                state_ = Transport::Recording;
                resyncClick();
            } else if (!armed_ && state_ == Transport::Recording) {
                state_ = Transport::Playing;
                clearRec();
            } else if (!armed_ && state_ == Transport::CountIn) {
                beginRunning(Transport::Playing);
            }
            break;
        case CmdType::Tempo:
            tempo_ = std::max(kMinTempo, std::min(kMaxTempo, c.d));
            recomputeTps();
            break;
        case CmdType::Length: seqLenNow(-1, c.i); break;
        case CmdType::SeqLen: seqLenNow(c.i, c.i2); break;
        case CmdType::SelSeq: selectSeqNow(c.i); break;
        case CmdType::ForkSeq: forkSeqNow(c.i, c.i2); break;
        case CmdType::DoubleSeq: doubleSeqNow(); break;
        case CmdType::CopySeq: copySeqNow(c.i, c.i2); break;
        case CmdType::ClearSeq: clearSeqNow(c.i); break;
        case CmdType::SongMode:
            if (c.b && !songMode_) {
                songMode_ = true;
                if (state_ == Transport::Playing || state_ == Transport::Recording) songRestart_ = true;
                else songAlign(false);
            } else if (!c.b) {
                songMode_ = false;
                songRestart_ = false;
            }
            break;
        case CmdType::SongLoop: songLoop_ = c.b; break;
        case CmdType::SongIns: songInsNow(c.i, c.i2, c.i3); break;
        case CmdType::SongRem: songRemNow(c.i); break;
        case CmdType::SongSet: songSetNow(c.i, c.i2, c.i3); break;
        case CmdType::EvAdd: evAddNow(c.i, c.u, c.vel, c.u2, c.mods); break;
        case CmdType::EvRem: evRemNow(c.i, c.u); break;
        case CmdType::EvVel: evVelNow(c.i, c.u, c.vel); break;
        case CmdType::EvMove: evMoveNow(c.i, c.u, c.u2); break;
        case CmdType::StepToggle: stepToggleNow(c); break;
        case CmdType::StepAccent: stepAccentNow(c); break;
        case CmdType::FxInstall: {
            std::unique_ptr<FxEffect> e(c.eff);  // el comando cede la propiedad
            if (c.i >= 0 && c.i < kChains && c.i2 >= 0 && c.i2 < chainSlots(c.i)) {
                FxUnit& u = chains_[c.i].unit(c.i2);
                u.install(std::move(e), c.fx);
                drainRetired(u);
                wakeChain(c.i);
            } else if (e) {
                fxGarbage_.try_push(std::move(e));  // direccion invalida: nunca se destruye en el hilo de audio
            }
            break;
        }
        case CmdType::FxUpdate:
            if (c.i >= 0 && c.i < kChains && c.i2 >= 0 && c.i2 < chainSlots(c.i)) {
                chains_[c.i].unit(c.i2).update(c.fx);
                wakeChain(c.i);
            }
            break;
        case CmdType::FxSwap:
            if (c.i >= 0 && c.i < kChains) {
                chains_[c.i].requestSwap(c.i2, c.i3);
                wakeChain(c.i);
            }
            break;
        case CmdType::AuxRet:
            if (c.i >= 0 && c.i < kAux) {
                const float db = static_cast<float>(c.d);
                auxTgt_[c.i] = db <= -59.9f ? 0.0f : std::pow(10.0f, db / 20.0f);
            }
            break;
        case CmdType::PgmVol:
            if (c.i >= 0 && c.i < kBanks) {
                const float db = static_cast<float>(c.d);
                pgmTgt_[c.i] = db <= -59.9f ? 0.0f : std::pow(10.0f, db / 20.0f);
                pgmIdle_[c.i] = 0;
            }
            break;
        case CmdType::BfxStart: {
            const BeatFxId fx = c.i >= 0 && c.i < kBeatFxCount ? static_cast<BeatFxId>(c.i) : BeatFxId::Off;
            if (fx == BeatFxId::Off) {
                bfxPendMask_ = 0;
                beatFx_.stopAll();
                break;
            }
            if (!beatFx_.multi()) bfxPendMask_ = 0;  // sin multi cada arranque sustituye a todo, tambien a los pendientes
            const uint32_t bit = 1u << static_cast<unsigned>(c.i);
            bfxPendMask_ &= ~bit;
            const bool running = state_ == Transport::Playing || state_ == Transport::Recording;
            if (!running || c.i2 <= 0) {
                beatFx_.start(fx);  // transporte parado o sin cuantizar: al instante
                break;
            }
            // Siguiente multiplo de la rejilla desde el cabezal; si ya estamos en el limite (dentro de la tolerancia), ahora.
            const double g = static_cast<double>(c.i2);
            const double m = std::fmod(tickPos_, g);
            const double epsT = kEpsDue * tps_;  // el cabezal puede caer en el limite con un error de redondeo de +-1e-10 ticks
            bfxRemain_[c.i] = m <= epsT ? 0.0 : g - m;
            bfxPendOrd_[c.i] = ++bfxOrdCtr_;
            bfxPendMask_ |= bit;  // fireDue lo lanza en su muestra (en esta misma si ya vencio)
            break;
        }
        case CmdType::BfxStop:
            if (c.i <= 0 || c.i >= kBeatFxCount) {
                bfxPendMask_ = 0;
                beatFx_.stopAll();
            } else {
                bfxPendMask_ &= ~(1u << static_cast<unsigned>(c.i));
                beatFx_.stop(static_cast<BeatFxId>(c.i));
            }
            break;
        case CmdType::BfxMulti: beatFx_.setMulti(c.b); break;
        case CmdType::BfxWet: beatFx_.setWet(static_cast<float>(c.d)); break;
        case CmdType::BfxCtl: beatFx_.setCtl(static_cast<float>(c.d), c.b); break;
        case CmdType::BfxLen: beatFx_.setLen(c.i); break;
        case CmdType::Quantize:
            quantOn_ = c.b;
            quantGrid_ = c.g;
            break;
        case CmdType::Swing:
            swing_ = static_cast<float>(std::max(50.0, std::min(75.0, c.d)));
            break;
        case CmdType::Res: resStep_ = c.i == 96 ? static_cast<int>(kPpq) / 96 : 1; break;
        case CmdType::Repeat:
            repeatOn_ = c.b;
            repGrid_ = c.g;
            repArmed_ = false;
            break;
        case CmdType::Metro: {
            clickMode_ = c.i == 1 ? ClickMode::RecOnly : (c.i == 2 ? ClickMode::Always : ClickMode::Off);
            countIn_ = c.b2;
            resyncClick();
            break;
        }
        case CmdType::Erase:
            erase_ = c.b;
            if (!erase_) eraseSnap_ = false;
            break;
        case CmdType::Clear: clearSeqNow(cur_); break;
        case CmdType::Undo: undoNow(); break;
        case CmdType::Redo: redoNow(); break;
        case CmdType::LatComp: latMs_ = std::max(0.0, std::min(1000.0, c.d)); break;
        case CmdType::AllOff:
            sampler_.allNotesOffNow();
            nPending_ = 0;
            break;
        case CmdType::Mute: {
            if (c.i < 0 || c.i >= kSlots) break;
            muted_[c.i] = c.b;
            sampler_.setSlotSendMuteNow(c.i, c.b);
            const uint64_t bit = 1ull << (c.i & 63);
            auto& w = sMute_[static_cast<size_t>(c.i >> 6)];
            if (c.b) {
                w.fetch_or(bit, std::memory_order_relaxed);
                sampler_.noteOffNow(c.i);
            } else {
                w.fetch_and(~bit, std::memory_order_relaxed);
            }
            break;
        }
        case CmdType::Locate: {
            const double L = static_cast<double>(loopTicks());
            tickPos_ = std::max(0.0, std::min(c.d, L - 1.0));
            if (state_ == Transport::Playing || state_ == Transport::Recording) {
                for (int i = 0; i < nPending_; ++i) releaseNote(pending_[i].slot);
                nPending_ = 0;
                ++pass_;
                clearRec();
                noPrev_ = false;
                repArmed_ = false;
                resyncClick();
                resyncBar();
            }
            resyncCursor();
            break;
        }
        case CmdType::EraseSlot: {
            if (c.i < 0 || c.i >= kSlots) break;
            Sequence& s = seq();
            bool any = false;
            for (uint32_t i = 0; i < s.size() && !any; ++i) any = s[i].slot == c.i;
            if (!any) break;
            snapshotUndo();
            undoPass_ = 0;
            s.eraseSlot(c.i);
            resyncCursor();
            clearRec();
            break;
        }
    }
}

// ---------------------------------------------------------------------------
// Línea de tiempo del bloque
// ---------------------------------------------------------------------------
bool Engine::fireDue() {
    bool any = false;
    while (ci_ < nCmds_ && blockCmds_[ci_].off <= curPos_) {
        exec(blockCmds_[ci_]);
        ++ci_;
        any = true;
    }
    refreshRepeat();
    const double eps = kEpsDue * tps_;
    const bool running = state_ == Transport::Playing || state_ == Transport::Recording;

    // BEAT FX con arranque cuantizado: empieza en la muestra en que vence su limite de rejilla (nextSourceOffset corta el
    // bloque justo ahi) o al instante si el transporte ya no esta en marcha.
    while (bfxPendMask_ != 0) {
        int pick = -1;  // el vencido que se pidio antes (el orden de pedido manda si vencen a la vez)
        for (int i = 1; i < kBeatFxCount; ++i)
            if ((bfxPendMask_ >> i & 1u) && (!running || bfxRemain_[i] <= eps) && (pick < 0 || bfxPendOrd_[i] < bfxPendOrd_[pick])) pick = i;
        if (pick < 0) break;
        bfxPendMask_ &= ~(1u << static_cast<unsigned>(pick));
        beatFx_.start(static_cast<BeatFxId>(pick));
        any = true;
    }

    if (running) {
        const double L = static_cast<double>(loopTicks());
        // 1) noteOffs pendientes (antes que los noteOn del mismo instante)
        for (int i = 0; i < nPending_;) {
            if (pending_[i].remain <= eps) {
                releaseNote(pending_[i].slot);
                pending_[i] = pending_[--nPending_];
                any = true;
            } else {
                ++i;
            }
        }
        // 2) eventos de la secuencia
        Sequence& s = seq();
        while (nextIdx_ < s.size()) {
            const SeqEvent e = s[nextIdx_];
            if (static_cast<double>(e.tick) >= L || static_cast<double>(e.tick) > tickPos_ + eps) break;
            any = true;
            if (erase_ && e.slot < kSlots && held_[e.slot]) {
                if (!eraseSnap_) {
                    snapshotUndo();
                    undoPass_ = 0;
                    eraseSnap_ = true;
                }
                s.removeAt(nextIdx_);
                ++seqRev_;
                continue;
            }
            ++nextIdx_;
            if (e.pass == pass_ || e.slot >= kSlots) continue;  // grabado en esta pasada
            if (muted_[e.slot]) continue;
            playNote(e.slot, e.vel, HitMods{e.tune, e.cutoff, e.length});
            if (e.durTicks > 0 && nPending_ < kMaxPending) {
                pending_[nPending_].remain = static_cast<double>(e.durTicks);
                pending_[nPending_].slot = e.slot;
                ++nPending_;
            }
        }
        // 3) click
        if (clickActive() && clickNext_ < L && clickNext_ <= tickPos_ + eps) {
            triggerClick(std::fmod(clickNext_, static_cast<double>(kTicksPerBar)) == 0.0);
            clickNext_ += kPpq;
            any = true;
        }
        // 4) note repeat alineado al loop
        if (repArmed_ && repNext_ < L && repNext_ <= tickPos_ + eps) {
            repeatHit();
            repNext_ += gridTicks(repGrid_);
            any = true;
        }
        // 4b) inicio de compas (referencia del grabador de samples)
        if (barNext_ < L && barNext_ <= tickPos_ + eps) {
            barTapPos_.store(tapBase_ + static_cast<uint64_t>(curPos_), std::memory_order_release);
            barCount_.fetch_add(1, std::memory_order_release);
            barNext_ += static_cast<double>(kTicksPerBar);
            any = true;
        }
        // 5) fin del loop
        if (L <= tickPos_ + eps) {
            if (barNext_ >= L) barNext_ -= L;
            tickPos_ -= L;
            nextIdx_ = 0;
            ++pass_;
            if (repNext_ >= L) repNext_ -= L;
            if (clickNext_ >= L) clickNext_ -= L;
            any = true;
            noPrev_ = false;  // ya hay un compas anterior (onLoopEnd lo vuelve a poner si cambia de secuencia)
            onLoopEnd();  // song o NEXT: cambia de secuencia en esta misma muestra
        }
    } else if (state_ == Transport::CountIn) {
        const double bar = static_cast<double>(kTicksPerBar);
        if (ciClickNext_ < bar && ciClickNext_ <= ciPos_ + eps) {
            triggerClick(ciClickNext_ == 0.0);
            ciClickNext_ += kPpq;
            any = true;
        }
        if (ciPos_ + eps >= bar) {
            beginRunning(Transport::Recording);
            applyPreIn();
            any = true;
        }
    }
    if (state_ == Transport::Stopped || state_ == Transport::CountIn) {
        if (repArmed_ && freeRemain_ <= eps) {
            repeatHit();
            freeRemain_ += gridTicks(repGrid_);
            any = true;
        }
    }
    return any;
}

int Engine::nextSourceOffset() const {
    int best = kBigOffset;
    auto cand = [&](double ticks) { best = std::min(best, offsetFor(ticks)); };
    if (state_ == Transport::Playing || state_ == Transport::Recording) {
        const double L = static_cast<double>(loopTicks());
        cand(L - tickPos_);
        const Sequence& s = seq();
        if (nextIdx_ < s.size() && static_cast<double>(s[nextIdx_].tick) < L)
            cand(static_cast<double>(s[nextIdx_].tick) - tickPos_);
        for (int i = 0; i < nPending_; ++i) cand(pending_[i].remain);
        if (clickActive() && clickNext_ < L) cand(clickNext_ - tickPos_);
        if (repArmed_ && repNext_ < L) cand(repNext_ - tickPos_);
        if (barNext_ < L) cand(barNext_ - tickPos_);
        for (int i = 1; i < kBeatFxCount; ++i)
            if (bfxPendMask_ >> i & 1u) cand(bfxRemain_[i]);
    } else if (state_ == Transport::CountIn) {
        const double bar = static_cast<double>(kTicksPerBar);
        if (ciClickNext_ < bar) cand(ciClickNext_ - ciPos_);
        cand(bar - ciPos_);
    }
    if ((state_ == Transport::Stopped || state_ == Transport::CountIn) && repArmed_) cand(freeRemain_);
    return best;
}

void Engine::advance(int n) {
    const double dt = static_cast<double>(n) * tps_;
    if (state_ == Transport::Playing || state_ == Transport::Recording) {
        tickPos_ += dt;
        for (int i = 0; i < nPending_; ++i) pending_[i].remain -= dt;
        for (int i = 1; i < kBeatFxCount; ++i)
            if (bfxPendMask_ >> i & 1u) bfxRemain_[i] -= dt;
    } else {
        if (state_ == Transport::CountIn) ciPos_ += dt;
        if (repArmed_) freeRemain_ -= dt;
    }
}

void Engine::process(float* out, int frames, int64_t hostTimeNs) {
    if (!out || frames <= 0) return;
    const auto cpuT0 = std::chrono::steady_clock::now();
    sampler_.beginBlock();
    tapBase_ = tap_.written();
    drainPreview();

    // Petición de exportación (ver copySequence) y de importación (loadSequence).
    {
        const uint32_t req = exportReq_.load(std::memory_order_acquire);
        if (req != exportDone_.load(std::memory_order_relaxed)) {
            const int es = exportSeq_.load(std::memory_order_relaxed);
            const Sequence& src = es >= 0 && es < kSequenceCount ? seqs_[static_cast<size_t>(es)] : seq();
            const uint32_t from = exportFrom_.load(std::memory_order_relaxed);
            const uint32_t to = exportTo_.load(std::memory_order_relaxed);
            const uint32_t lo = src.lowerBound(from), hi = src.lowerBound(to);
            exportBuf_->assign(src.data() + lo, hi > lo ? hi - lo : 0);
            exportDone_.store(req, std::memory_order_release);
        }
    }
    if (bankPending_.load(std::memory_order_acquire)) {
        applyBank();
        bankPending_.store(false, std::memory_order_release);
    }
    if (importPending_.load(std::memory_order_acquire)) {
        snapshotUndo();
        undoPass_ = 0;
        seq().copyFrom(*importBuf_);
        resyncCursor();
        clearRec();
        importPending_.store(false, std::memory_order_release);
    }

    // Vaciar la cola de comandos asignando a cada uno su muestra de ejecución (monótona).
    nCmds_ = 0;
    ci_ = 0;
    int lastOff = 0;
    Cmd c;
    while (nCmds_ < static_cast<int>(kCmdCap) && cmdQ_.try_pop(c)) {
        BlockCmd& b = blockCmds_[nCmds_++];
        b.c = c;
        b.off = lastOff;
        b.offF = static_cast<double>(lastOff);
        if (c.type == CmdType::PadDown || c.type == CmdType::PadUp) {
            double of = static_cast<double>(c.t - hostTimeNs) * 1e-9 * static_cast<double>(rate_);
            if (!(of > -2.0 * rate_ && of < 2.0 * rate_)) of = 0.0;  // timestamp absurdo: ahora
            b.offF = of;
            int o = static_cast<int>(std::floor(of + 0.5));
            o = std::max(0, std::min(frames - 1, o));
            if (o < lastOff) o = lastOff;
            b.off = o;
            lastOff = o;
        }
    }

    curPos_ = 0;
    for (;;) {
        int guard = 0;
        while (fireDue()) {
            if (++guard > 100000) break;  // salvaguarda: nunca debería ocurrir
        }
        int next = frames;
        if (ci_ < nCmds_) next = std::min(next, std::max(blockCmds_[ci_].off, curPos_ + 1));
        const int src = nextSourceOffset();
        if (src < frames - curPos_) next = std::min(next, curPos_ + src);
        const int n = next - curPos_;
        float* seg = out + 2 * static_cast<size_t>(curPos_);
        renderSegment(seg, n);
        mixPreview(seg, n);
        advance(n);
        curPos_ = next;
        if (curPos_ >= frames) break;
    }
    samplesDone_ += frames;
    sampler_.publishMeters(frames);
    {
        const float decay = std::pow(10.0f, -static_cast<float>(frames) / static_cast<float>(rate_));  // 20 dB/s
        for (int i = 0; i < kMeters; ++i) {
            float v = mtrVal_[i] * decay;
            if (mtrPk_[i] > v) v = mtrPk_[i];
            mtrPk_[i] = 0.0f;
            if (v < 1e-6f) v = 0.0f;
            if (v != mtrVal_[i]) {
                mtrVal_[i] = v;
                sMeter_[static_cast<size_t>(i)].store(v, std::memory_order_relaxed);
            }
        }
    }
    if (tapOn_.load(std::memory_order_relaxed)) tap_.write(out, 2, static_cast<size_t>(frames));
    publishStatus();
    {
        // Carga de CPU: tiempo de este callback / duracion del bloque, suavizada (constante de ~10 callbacks).
        const double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - cpuT0).count();
        const double dur = static_cast<double>(frames) / static_cast<double>(rate_);
        double raw = el / dur;
        const float forced = sCpuForce_.load(std::memory_order_relaxed);
        if (forced >= 0.0f) raw = static_cast<double>(forced);
        if (raw > 1.0) sOverloads_.store(++overloadsN_, std::memory_order_relaxed);
        cpuSmooth_ += (static_cast<float>(raw) - cpuSmooth_) * 0.1f;
        sCpu_.store(cpuSmooth_, std::memory_order_relaxed);
        cpuPeakAge_ += dur;
        if (cpuSmooth_ >= cpuPeakVal_ || cpuPeakAge_ >= 3.0) {
            cpuPeakVal_ = cpuSmooth_;
            cpuPeakAge_ = 0.0;
        }
        sCpuPeak_.store(cpuPeakVal_, std::memory_order_relaxed);
        guardStep(cpuSmooth_, dur);
    }
    publishFxGr();
}

// Proteccion de voces (M8 §3): histeresis por tiempo sobre cpuLoad (suavizada). Hilo de audio.
void Engine::guardStep(float cpu, double dur) {
    if (cpu > 0.85f) {
        guardLo_ = 0.0;
        guardHi_ += dur;
        if (guardHi_ > 0.3) {
            guardHi_ = 0.0;
            if (guardCap_ > 16) {
                guardCap_ = guardCap_ > 24 ? 24 : 16;
                sampler_.setVoiceCap(guardCap_);
                sVoiceCap_.store(guardCap_, std::memory_order_relaxed);
                sGuardEvents_.store(++guardN_, std::memory_order_relaxed);
            }
        }
    } else if (cpu < 0.6f) {
        guardHi_ = 0.0;
        guardLo_ += dur;
        if (guardLo_ >= 2.0) {
            guardLo_ = 0.0;
            if (guardCap_ < kMaxVoices) {
                guardCap_ = guardCap_ < 24 ? 24 : kMaxVoices;
                sampler_.setVoiceCap(guardCap_);
                sVoiceCap_.store(guardCap_, std::memory_order_relaxed);
            }
        }
    } else {
        guardHi_ = guardLo_ = 0.0;
    }
}

void Engine::publishFxGr() {
    for (int c = 0; c < kChains; ++c) {
        const FxChain& ch = chains_[c];
        const int n = ch.slots();
        for (int s = 0; s < n; ++s) {
            const float g = ch.unit(s).grDb();
            const size_t k = static_cast<size_t>(c) * kFxMaxSlots + static_cast<size_t>(s);
            if (g != fxGrShadow_[k]) {
                fxGrShadow_[k] = g;
                sFxGr_[k].store(g, std::memory_order_relaxed);
            }
        }
    }
}

void Engine::publishStatus() {
    const auto rx = std::memory_order_relaxed;
    sTransport_.store(static_cast<uint8_t>(state_), rx);
    const double L = static_cast<double>(loopTicks());
    double tp = std::max(0.0, tickPos_);
    if (tp >= L) tp = L - 1.0;
    sTick_.store(static_cast<uint32_t>(tp + 1e-6), rx);
    uint32_t cb = 0;
    if (state_ == Transport::CountIn)
        cb = std::min<uint32_t>(kBeatsPerBar, static_cast<uint32_t>(ciPos_ / kPpq) + 1);
    sCountInBeat_.store(cb, rx);
    sTempo_.store(tempo_, rx);
    sBars_.store(bars_, rx);
    sEvents_.store(seq().size(), rx);
    sDropped_.store(dropped_, rx);
    sUndo_.store(undo_.count, rx);
    sRedo_.store(redo_.count, rx);
    uint32_t f = 0;
    if (undo_.count > 0) f |= kFUndo;
    if (armed_) f |= kFArmed;
    if (erase_) f |= kFErase;
    if (repeatOn_) f |= kFRepeat;
    if (quantOn_) f |= kFQuant;
    if (clickMode_ != ClickMode::Off) f |= kFClick;
    if (clickMode_ == ClickMode::Always) f |= kFClickAlways;
    if (countIn_) f |= kFCountIn;
    sFlags_.store(f, rx);
    sGrids_.store(static_cast<uint32_t>(repGrid_) | (static_cast<uint32_t>(quantGrid_) << 8), rx);
    sSwing_.store(swing_, rx);
    sSeqRev_.store(seqRev_, rx);
    sPreviewActive_.store(prevA_.s != nullptr, rx);
    sPreviewPos_.store(prevA_.s ? static_cast<int64_t>(prevA_.pos) : -1, rx);
    sBfxActive_.store(static_cast<uint8_t>(beatFx_.last()), rx);
    sBfxMask_.store(beatFx_.activeMask(), rx);
    sBfxPendMask_.store(bfxPendMask_, rx);
    sCur_.store(cur_, rx);
    sNext_.store(next_, rx);
    for (size_t i = 0; i < static_cast<size_t>(kSequenceCount); ++i) {
        sSeqCount_[i].store(seqs_[i].size(), rx);
        sSeqBars_[i].store(static_cast<uint32_t>(seqBars_[i]), rx);
        sSeqLenRev_[i].store(seqLenRev_[i], std::memory_order_release);
    }
    sLoopCount_.store(seq().lowerBound(loopTicks()), rx);
    sForkDone_.store(forkDone_, std::memory_order_release);
    sSongFlags_.store((songMode_ ? 1u : 0u) | (songLoop_ ? 2u : 0u), rx);
    sSongPos_.store(songPos_, rx);
    sSongRep_.store(songRep_, rx);
    sSongN_.store(songN_, rx);
    for (int i = 0; i < songN_; ++i)
        sSong_[static_cast<size_t>(i)].store(static_cast<uint32_t>(song_[i].seq) | (static_cast<uint32_t>(song_[i].reps) << 8), rx);
    publishView();
}

}  // namespace mk2
