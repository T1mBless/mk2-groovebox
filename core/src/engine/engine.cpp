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
      seq_(new Sequence()),
      blockCmds_(new BlockCmd[kCmdCap]) {
    undo_.buf.reset(new Sequence[kUndoLevels]);
    redo_.buf.reset(new Sequence[kUndoLevels]);
    tap_.reserve(1 << 17);
    for (auto& t : triggerCount_) t.store(0, std::memory_order_relaxed);
    recomputeTps();
}

Engine::~Engine() = default;

void Engine::recomputeTps() {
    tps_ = tempo_ * static_cast<double>(kPpq) / (60.0 * static_cast<double>(rate_));
}

void Engine::prepare(int sampleRate, int maxBlockFrames) {
    std::lock_guard<std::mutex> lk(ctlMutex_);
    rate_ = sampleRate > 0 ? sampleRate : 48000;
    sRate_.store(rate_, std::memory_order_relaxed);
    tapOn_.store(false, std::memory_order_relaxed);
    tap_.reset();
    barNext_ = 0.0;
    sampler_.prepare(rate_, maxBlockFrames);
    Cmd c;
    while (cmdQ_.try_pop(c)) {
    }
    seq_->clear();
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
    }
    seqRev_ = 0;
    recomputeTps();
    publishStatus();
}

// ---------------------------------------------------------------------------
// Control (cualquier hilo)
// ---------------------------------------------------------------------------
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
    return s;
}

bool Engine::copySequence(std::vector<SeqEvent>& out, int timeoutMs) {
    std::lock_guard<std::mutex> lk(exportMutex_);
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
        out[2 * i] = std::max(-1.0f, std::min(1.0f, out[2 * i] + s));
        out[2 * i + 1] = std::max(-1.0f, std::min(1.0f, out[2 * i + 1] + s));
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
            sPreviewStarts_.fetch_add(1, std::memory_order_relaxed);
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
    undo_.pushSlot().copyFrom(seq());  // preasignado: solo copia los eventos usados
    redo_.clear();                     // un cambio nuevo invalida el futuro
}

void Engine::undoNow() {
    if (undo_.count == 0) return;
    ++seqRev_;
    redo_.pushSlot().copyFrom(seq());
    seq().copyFrom(undo_.top());
    undo_.pop();
    undoPass_ = 0;
    eraseSnap_ = false;
    resyncCursor();
    clearRec();
}

void Engine::redoNow() {
    if (redo_.count == 0) return;
    ++seqRev_;
    undo_.pushSlot().copyFrom(seq());
    seq().copyFrom(redo_.top());
    redo_.pop();
    undoPass_ = 0;
    eraseSnap_ = false;
    resyncCursor();
    clearRec();
}

void Engine::resyncCursor() {
    const double x = tickPos_ - kEpsDue * tps_;
    nextIdx_ = seq().lowerBound(x <= 0.0 ? 0u : static_cast<uint32_t>(std::ceil(x)));
}

void Engine::clearRec() {
    for (int i = 0; i < kSlots; ++i) recValid_[i] = false;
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
}

void Engine::startTransport(bool fromStart) {
    if (fromStart) {
        if (state_ != Transport::Stopped) stopNow();
        tickPos_ = 0.0;
    } else if (state_ != Transport::Stopped) {
        return;
    }
    if (armed_) {
        if (countIn_) {
            state_ = Transport::CountIn;
            ciPos_ = 0.0;
            ciClickNext_ = 0.0;
            repArmed_ = false;
            nPending_ = 0;
            clearRec();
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
    if (state_ != Transport::Recording) return;  // la cuenta previa y el play no graban
    const double latSamples = latMs_ * 1e-3 * static_cast<double>(rate_);
    const double raw = tickPos_ + (bc.offF - static_cast<double>(curPos_) - latSamples) * tps_;
    const uint32_t tick = quantizeTick(raw);
    if (recordEvent(slot, vel, bc.c.mods, tick, 0, nullptr)) {
        recValid_[slot] = true;
        recTick_[slot] = tick;
        recPass_[slot] = pass_;
        downT_[slot] = static_cast<double>(samplesDone_) + bc.offF;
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
        case CmdType::Length:
            if (state_ == Transport::Stopped && (c.i == 1 || c.i == 2 || c.i == 4 || c.i == 8)) {
                bars_ = c.i;
                if (tickPos_ >= static_cast<double>(loopTicks())) tickPos_ = 0.0;
                resyncCursor();
            }
            break;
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
        case CmdType::Clear:
            if (!seq().empty()) {
                snapshotUndo();
                undoPass_ = 0;
                seq().clear();
                nextIdx_ = 0;
                clearRec();
            }
            break;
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
    } else {
        if (state_ == Transport::CountIn) ciPos_ += dt;
        if (repArmed_) freeRemain_ -= dt;
    }
}

void Engine::process(float* out, int frames, int64_t hostTimeNs) {
    if (!out || frames <= 0) return;
    sampler_.beginBlock();
    tapBase_ = tap_.written();
    drainPreview();

    // Petición de exportación (ver copySequence) y de importación (loadSequence).
    {
        const uint32_t req = exportReq_.load(std::memory_order_acquire);
        if (req != exportDone_.load(std::memory_order_relaxed)) {
            exportBuf_->copyFrom(seq());
            exportDone_.store(req, std::memory_order_release);
        }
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
        sampler_.renderPart(seg, n);
        mixClick(seg, n);
        mixPreview(seg, n);
        advance(n);
        curPos_ = next;
        if (curPos_ >= frames) break;
    }
    samplesDone_ += frames;
    if (tapOn_.load(std::memory_order_relaxed)) tap_.write(out, 2, static_cast<size_t>(frames));
    publishStatus();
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
}

}  // namespace mk2
