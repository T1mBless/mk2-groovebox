// Engine: secuenciador estilo MPC exacto a nivel de muestra + Sampler + metrónomo.
//
// Modelo de hilos
//   - Hilo de audio: SOLO process(). Sin reservas, sin locks, sin E/S, sin excepciones.
//   - Cualquier otro hilo: todos los métodos de control. Cada uno toma `ctlMutex_` (lado
//     productor de la cola SPSC; varios productores se serializan) y encola un comando. El hilo
//     de audio vacía la cola al inicio de process() y ejecuta los comandos EN ORDEN, cada uno en
//     su muestra: los de pad (con timestamp) en el offset calculado desde hostTimeNs; el resto
//     en el offset del comando anterior (normalmente 0).
//   - La UI lee el estado con snapshotStatus() (atomics relaxed, sin locks).
//
// Tiempo
//   - Posición del loop en ticks (double): tickPos. ticksPerSample = bpm*960/(60*rate).
//   - Cada evento (secuencia, noteOff pendiente, click, repeat, fin de loop, cuenta previa) se
//     dispara en su muestra exacta: process() parte el bloque en sub-bloques y llama a
//     Sampler::renderPart entre eventos. Un evento cuyo tick cae en el instante t se dispara en
//     la primera muestra n con tickPos(n) >= tick (tolerancia de 1e-3 muestras por redondeo).
//
// Sonido inmediato de padDown
//   - El golpe suena en el siguiente process(): en el offset obtenido de su timestamp si cae
//     dentro del bloque (hostTimeNs .. hostTimeNs + frames) y en el offset 0 si es anterior
//     (caso normal: el golpe ocurrió entre callbacks). Es independiente de la grabación: el
//     sonido nunca espera a la cuantización. Con note repeat activo los golpes los genera el
//     repeat. Con erase mantenido el pad no suena ni se graba.
//
// Grabación: tick = tickPos(en el instante del golpe) - latComp, ver readme. El instante se
// extrapola con el tempo actual desde la muestra en que se ejecuta el comando.
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

#include "mk2/engine/audio_ring.hpp"
#include "mk2/engine/sampler.hpp"
#include "mk2/engine/sequence.hpp"
#include "mk2/engine/spsc_queue.hpp"

namespace mk2 {

enum class Transport : uint8_t { Stopped, CountIn, Playing, Recording };

// Niveles de undo y de redo (cada uno con snapshots preasignados de la secuencia).
constexpr int kUndoLevels = 16;

// Metrónomo: RecOnly = click en la cuenta previa y mientras se graba (no al reproducir sin grabar);
// Always = también al reproducir. La cuenta previa depende solo de `countIn`.
enum class ClickMode : uint8_t { Off, RecOnly, Always };

struct EngineStatus {
    Transport transport = Transport::Stopped;
    uint32_t tick = 0;          // posición en el loop (0..loopTicks-1)
    uint32_t bar = 1;           // compás (1-based) dentro del loop
    uint32_t beat = 1;          // tiempo 1..4
    uint32_t tickInBeat = 0;    // 0..959
    uint32_t countInBeat = 0;   // 1..4 durante la cuenta previa, 0 fuera
    double tempo = kDefaultTempo;
    uint32_t loopTicks = kDefaultLengthBars * kTicksPerBar;
    int lengthBars = kDefaultLengthBars;
    uint32_t eventCount = 0;
    bool undoAvailable = false;  // undoDepth > 0
    int undoDepth = 0;           // niveles de undo disponibles (0..kUndoLevels)
    int redoDepth = 0;           // niveles de redo disponibles (0..kUndoLevels)
    bool recordArmed = false;
    bool eraseHeld = false;
    bool noteRepeat = false;
    Grid repeatGrid = Grid::Q16;
    bool quantize = false;
    Grid quantizeGrid = Grid::Q16;
    float swing = 50.0f;
    bool clickOn = false;  // clickMode != Off
    ClickMode clickMode = ClickMode::Off;
    bool countIn = true;
    uint32_t droppedEvents = 0;    // eventos descartados por secuencia llena (acumulado)
    uint32_t droppedCommands = 0;  // comandos descartados por cola llena (acumulado)
    // Revision de la secuencia: sube cada vez que cambia (snapshot de undo, undo, redo). Junto con
    // eventCount sirve para detectar cambios sin copiar la secuencia (autosave de Groovebox).
    uint32_t seqRevision = 0;
};

class Engine {
public:
    // Hook de test/diagnóstico (puntero a función, sin coste si es nulo). Se invoca desde el
    // hilo de audio, dentro de process(), con el offset de muestra dentro del bloque.
    enum class HookKind : int { NoteOn, NoteOff, Click };
    // Click: slot = 1 si es el acento (tiempo 1), 0 si no; vel = 0.
    using Hook = void (*)(void* ctx, int offset, HookKind kind, int slot, int vel);
    // Hook de modificadores: se invoca justo despues de cada NoteOn con los HitMods con que suena.
    using ModHook = void (*)(void* ctx, int offset, int slot, const HitMods& mods);

    Engine();
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    Sampler& sampler() { return sampler_; }

    // Con el audio detenido. Reinicia todo (transporte, secuencia, undo, held...).
    void prepare(int sampleRate, int maxBlockFrames);

    // --- Hilo de audio ---
    // hostTimeNs: reloj monótono (QPC en ns) del instante del callback; el mismo reloj que se
    // pasa a padDown/padUp/tapTempo.
    void process(float* outStereo, int frames, int64_t hostTimeNs);

    // --- Control (cualquier hilo salvo el de audio) ---
    void padDown(int slot, uint8_t vel, int64_t hostTimeNs) { padDown(slot, vel, HitMods(), hostTimeNs); }
    // Con modificadores por golpe (tune, corte, length): suenan, se graban con el evento y los repite
    // el note repeat mientras el pad siga mantenido.
    void padDown(int slot, uint8_t vel, const HitMods& mods, int64_t hostTimeNs);
    void padUp(int slot, int64_t hostTimeNs);
    void padPressure(int slot, uint8_t value);  // 0..127; 0 se trata como 1

    void play();           // continúa desde la posición actual
    void playFromStart();
    void stop();           // para sin mover el cabezal
    void stopAndRewind();  // parado: vuelve al inicio y allNotesOff; si no, como stop()
    void setRecordArmed(bool armed);

    void setTempo(double bpm);  // 30..300
    void tapTempo(int64_t hostTimeNs);
    void setLengthBars(int bars);  // 1,2,4,8; solo con el transporte parado

    void setQuantize(bool on, Grid grid);
    void setSwing(float percent);  // 50..75
    // Resolucion de timing del secuenciador: 960 (normal) o 96 (estilo MPC60): los golpes grabados en vivo se
    // redondean a la rejilla de 10 ticks (960/96) tras la cuantizacion. Es la resolucion interna, no una
    // cuantizacion musical; no afecta a lo ya grabado. `prepare` la devuelve a 960.
    void setTimingRes(int res);
    void setNoteRepeat(bool active, Grid grid);
    void setMetronome(ClickMode mode, bool countIn);
    void setMetronome(bool clickOn, bool countIn) {  // compatibilidad: true = Always
        setMetronome(clickOn ? ClickMode::Always : ClickMode::Off, countIn);
    }

    void setErase(bool held);
    void clearSequence();
    void undo();  // hasta kUndoLevels niveles; sin snapshots no hace nada
    void redo();  // rehace lo deshecho; cualquier cambio nuevo vacia la pila de redo
    // Pitch bend en vivo del slot (semitonos, 0 = sin bend); ver Sampler::setSlotPitchBend.
    bool setSlotPitchBend(int slot, float semitones) { return sampler_.setSlotPitchBend(slot, semitones); }
    void setLatencyCompensationMs(double ms);
    void allNotesOff();

    // Mute por slot (tiempo real, por la cola de comandos): un slot silenciado no suena ni en vivo,
    // ni desde la secuencia, ni con repeat, y sus golpes en vivo no se graban.
    void setSlotMute(int slot, bool muted);
    // Estado publicado por el hilo de audio (se actualiza al ejecutarse el comando).
    bool slotMuted(int slot) const {
        if (slot < 0 || slot >= kSlots) return false;
        return (sMute_[static_cast<size_t>(slot >> 6)].load(std::memory_order_relaxed) >> (slot & 63)) & 1u;
    }
    // Mueve el cabezal a `tick` (se limita al loop) sin parar ni arrancar el transporte.
    void locate(uint32_t tick);
    // Borra todos los eventos del slot (con snapshot de undo si habia alguno).
    void eraseSlot(int slot);

    EngineStatus snapshotStatus() const;

    // Contador de disparos por slot (secuencia, repeat y pads), incrementado en el hilo de
    // audio con relaxed. La UI lo compara con su última lectura para destellar los pads.
    uint32_t triggerCount(int slot) const {
        if (slot < 0 || slot >= kSlots) return 0;
        return triggerCount_[static_cast<size_t>(slot)].load(std::memory_order_relaxed);
    }

    // Exportar/importar la secuencia (fuera del audio).
    //   copySequence: incrementa un ticket (atómico) y espera hasta `timeoutMs` a que el hilo de
    //   audio, al inicio de su siguiente process(), copie la secuencia al buffer preasignado
    //   exportBuf_ y publique el ticket servido (release). Las peticiones se serializan con un
    //   mutex. Si vence el timeout (audio parado) devuelve false y `out` no se toca.
    bool copySequence(std::vector<SeqEvent>& out, int timeoutMs = 250);
    //   loadSequence: rellena el buffer preasignado importBuf_ y levanta un flag; el hilo de
    //   audio lo aplica al inicio de su siguiente process() (con snapshot de undo). No espera.
    //   Devuelve false si hay una carga previa sin aplicar. Los eventos se ordenan por tick;
    //   los que tengan tick >= longitud del loop no suenan; lo que exceda 8192 se descarta.
    bool loadSequence(const SeqEvent* events, size_t count);

    // --- Canal de preescucha (browser) ---
    // Un canal de reproduccion independiente de los 128 slots y de las voces del Sampler: una sola voz
    // estereo con volumen fijo de -6 dB (kPreviewGain), remuestreo lineal a la frecuencia del Engine y
    // fades (3 ms de entrada, 15 ms de salida). Tiempo real: el hilo de audio solo mueve shared_ptr por
    // colas SPSC preasignadas (sin reservas, sin locks); el sample soltado vuelve a un hilo de control por
    // una cola de basura, asi que su destructor nunca corre en process(). Los metodos se llaman desde
    // cualquier hilo salvo el de audio.
    //   previewPlay: corta con fade la preescucha anterior (si la hay) y arranca la nueva en el siguiente
    //                process(). Con nullptr equivale a previewStop().
    //   previewStop: corta con fade.
    // Ambos vacian la basura pendiente; collectPreviewGarbage() la vacia sin encolar nada.
    void previewPlay(std::shared_ptr<const Sample> s);
    //   previewPlayRegion: igual, pero solo suena [startFrame, endFrame) del sample (endFrame 0 = hasta el final; frames
    //                of the sample, no del motor), con un fade de salida de 4 ms al llegar al final de la region.
    //                Es lo que usa la audicion de slices de la pagina SAMPLE (sin tocar slots ni secuencia).
    void previewPlayRegion(std::shared_ptr<const Sample> s, uint32_t startFrame, uint32_t endFrame);
    void previewStop();
    void collectPreviewGarbage();
    // Estado publicado por el hilo de audio.
    bool previewActive() const { return sPreviewActive_.load(std::memory_order_relaxed); }
    uint32_t previewStartCount() const { return sPreviewStarts_.load(std::memory_order_relaxed); }
    static constexpr float kPreviewGain = 0.5011872f;  // -6 dB

    // --- Tap del master y referencia de compas (grabador de samples: fuente RESAMPLE y modo SYNC) ---
    // Con el tap activo, process() copia la salida final del bloque a una cola SPSC preasignada (131072 frames
    // estereo, sin reservas ni locks; si se llena descarta y lo cuenta). El consumidor (un hilo de control) lee con
    // masterTap().read(). barCount() sube cada vez que el cabezal cruza el inicio de un compas con el transporte en
    // marcha (tambien al acabar la cuenta previa); barTapPos() es la posicion (masterTap().written()) del frame exacto en
    // que empezo el ultimo compas.
    void setMasterTap(bool on) { tapOn_.store(on, std::memory_order_relaxed); }
    bool masterTapOn() const { return tapOn_.load(std::memory_order_relaxed); }
    StereoRing& masterTap() { return tap_; }
    uint32_t barCount() const { return barCount_.load(std::memory_order_acquire); }
    uint64_t barTapPos() const { return barTapPos_.load(std::memory_order_acquire); }
    int sampleRate() const { return sRate_.load(std::memory_order_relaxed); }

    void setHook(Hook hook, void* ctx) {
        hook_ = hook;
        hookCtx_ = ctx;
    }
    void setModHook(ModHook hook, void* ctx) {
        modHook_ = hook;
        modHookCtx_ = ctx;
    }

private:
    enum class CmdType : uint8_t {
        PadDown, PadUp, PadPressure, Play, PlayFromStart, Stop, StopRewind, Arm, Tempo, Length,
        Quantize, Swing, Repeat, Metro, Erase, Clear, Undo, Redo, LatComp, AllOff, Mute, Locate, EraseSlot, Res
    };
    struct Cmd {
        CmdType type = CmdType::Stop;
        uint8_t vel = 0;
        bool b = false;
        bool b2 = false;
        HitMods mods;
        Grid g = Grid::Q16;
        int i = 0;       // slot / compases
        int64_t t = 0;   // timestamp (pads)
        double d = 0.0;
    };
    struct BlockCmd {
        Cmd c;
        int off = 0;       // muestra de ejecución dentro del bloque
        double offF = 0;   // desplazamiento fraccionario respecto al inicio del bloque (pads)
    };
    struct Pending {
        double remain = 0;  // ticks hasta el noteOff
        int slot = 0;
    };

    static constexpr size_t kCmdCap = 2048;
    static constexpr int kMaxPending = 256;

    void push(const Cmd& c);

    // --- hilo de audio ---
    void exec(const BlockCmd& bc);
    bool fireDue();
    int nextSourceOffset() const;
    void advance(int n);
    void padDownNow(const BlockCmd& bc);
    void padUpNow(const BlockCmd& bc);
    void startTransport(bool fromStart);
    void beginRunning(Transport t);
    void stopNow();
    void refreshRepeat();
    void repeatHit();
    void playNote(int slot, uint8_t vel, const HitMods& mods);
    void releaseNote(int slot);
    void triggerClick(bool accent);
    bool clickActive() const {
        return clickMode_ == ClickMode::Always || (clickMode_ == ClickMode::RecOnly && state_ == Transport::Recording);
    }
    void resyncClick();
    void resyncBar();
    void mixClick(float* out, int n);
    bool recordEvent(int slot, uint8_t vel, const HitMods& mods, uint32_t tick, uint32_t dur, int* idxOut);
    uint32_t quantizeTick(double rawTick) const;
    void snapshotUndo();  // guarda la secuencia actual en la pila de undo y vacia la de redo
    void undoNow();
    void redoNow();
    void resyncCursor();
    void clearRec();
    void publishStatus();
    // Preescucha (hilo de audio)
    struct PrevCmd {
        bool stop = false;
        uint32_t startF = 0, endF = 0;  // region (endF 0 = completo)
        std::shared_ptr<const Sample> s;
    };
    struct PrevVoice {
        std::shared_ptr<const Sample> s;
        double pos = 0.0, step = 1.0;
        double endPos = 0.0;  // 0 = hasta el final del sample; si no, fin de la region (frames del sample)
        float env = 0.0f;
        bool fadingOut = false;
    };
    void pushPreview(PrevCmd&& c);
    void drainPreview();
    void mixPreview(float* out, int n);
    void mixPreviewVoice(PrevVoice& v, float* out, int n);
    void retirePreview(std::shared_ptr<const Sample>&& s);
    void recomputeTps();
    int offsetFor(double ticks) const;
    Sequence& seq() { return *seq_; }
    const Sequence& seq() const { return *seq_; }
    uint32_t loopTicks() const { return static_cast<uint32_t>(bars_) * kTicksPerBar; }
    void emit(HookKind k, int slot, int vel) {
        if (hook_) hook_(hookCtx_, curPos_, k, slot, vel);
    }

    Sampler sampler_;

    // Control
    std::mutex ctlMutex_;
    SpscQueue<Cmd, kCmdCap> cmdQ_;
    int64_t tapLastNs_ = 0;  // estado de tapTempo, protegido por ctlMutex_
    bool tapHasLast_ = false;
    int64_t tapIntervals_[4] = {};
    int tapHave_ = 0, tapW_ = 0;
    std::atomic<uint32_t> droppedCmds_{0};

    // Exportar / importar
    std::mutex exportMutex_;
    std::atomic<uint32_t> exportReq_{0}, exportDone_{0};
    std::unique_ptr<Sequence> exportBuf_;
    std::mutex importMutex_;
    std::atomic<bool> importPending_{false};
    std::unique_ptr<Sequence> importBuf_;

    // Estado del hilo de audio
    // Pila circular de snapshots preasignados (copian solo los eventos usados). Al llenarse se
    // descarta el mas antiguo.
    struct SeqRing {
        std::unique_ptr<Sequence[]> buf;
        int start = 0, count = 0;
        Sequence& pushSlot() {
            if (count == kUndoLevels) {
                start = (start + 1) % kUndoLevels;
                --count;
            }
            Sequence& s = buf[static_cast<size_t>((start + count) % kUndoLevels)];
            ++count;
            return s;
        }
        Sequence& top() { return buf[static_cast<size_t>((start + count - 1) % kUndoLevels)]; }
        void pop() { --count; }
        void clear() { start = count = 0; }
    };
    std::unique_ptr<Sequence> seq_;  // la secuencia actual
    SeqRing undo_, redo_;
    uint32_t undoPass_ = 0;
    bool eraseSnap_ = false;
    std::unique_ptr<BlockCmd[]> blockCmds_;
    int nCmds_ = 0, ci_ = 0;
    Pending pending_[kMaxPending];
    int nPending_ = 0;

    int rate_ = 48000;
    int curPos_ = 0;
    double tempo_ = kDefaultTempo;
    double tps_ = 0.0;  // ticks por muestra
    int bars_ = kDefaultLengthBars;
    Transport state_ = Transport::Stopped;
    bool armed_ = false;
    ClickMode clickMode_ = ClickMode::Off;
    bool countIn_ = true;
    bool quantOn_ = false;
    Grid quantGrid_ = Grid::Q16;
    float swing_ = 50.0f;
    int resStep_ = 1;  // ticks por paso de grabacion (1 = Res 960, 10 = Res 96)
    bool repeatOn_ = false;
    Grid repGrid_ = Grid::Q16;
    bool erase_ = false;
    double latMs_ = 0.0;

    double tickPos_ = 0.0;
    uint32_t nextIdx_ = 0;
    uint32_t pass_ = 1;
    double ciPos_ = 0.0, ciClickNext_ = 0.0;
    double clickNext_ = 0.0;
    bool repArmed_ = false;
    double repNext_ = 0.0;     // tick del loop del siguiente golpe de repeat (transporte en marcha)
    double freeRemain_ = 0.0;  // ticks hasta el siguiente golpe (reloj libre)
    int64_t samplesDone_ = 0;  // muestras procesadas desde prepare (tiempo en muestras)
    double downT_[kSlots] = {};  // instante (en muestras) del padDown grabado
    HitMods heldMods_[kSlots] = {};  // modificadores del golpe que mantiene cada pad (note repeat)

    bool muted_[kSlots] = {};
    bool held_[kSlots] = {};
    uint8_t heldVel_[kSlots] = {};
    uint8_t pressure_[kSlots] = {};  // 0 = ninguna desde el padDown
    int heldCount_ = 0;
    bool recValid_[kSlots] = {};
    uint32_t recTick_[kSlots] = {};
    uint32_t recPass_[kSlots] = {};

    // Click
    int clickLen_ = 0, clickN_ = 0;
    double clickFreq_ = 1000.0;

    uint32_t dropped_ = 0;

    // Estado para la UI
    std::atomic<uint8_t> sTransport_{0};
    std::atomic<uint32_t> sTick_{0}, sCountInBeat_{0}, sEvents_{0}, sDropped_{0};
    std::atomic<int> sUndo_{0}, sRedo_{0};
    std::atomic<double> sTempo_{kDefaultTempo};
    std::atomic<int> sBars_{kDefaultLengthBars};
    std::atomic<uint32_t> sFlags_{0};  // bits: ver publishStatus
    std::atomic<uint32_t> sGrids_{0};  // repeat | quantize << 8
    std::atomic<float> sSwing_{50.0f};
    std::array<std::atomic<uint32_t>, kSlots> triggerCount_;
    std::array<std::atomic<uint64_t>, 2> sMute_{};

    Hook hook_ = nullptr;
    void* hookCtx_ = nullptr;
    ModHook modHook_ = nullptr;
    void* modHookCtx_ = nullptr;

    // Preescucha: cola de comandos (control -> audio) y de basura (audio -> control)
    static constexpr size_t kPrevCmdCap = 32;
    static constexpr size_t kPrevGarbageCap = 64;
    static constexpr int kPrevStuck = 8;
    std::mutex prevMutex_;  // productor de prevQ_ y consumidor de prevGarbage_
    SpscQueue<PrevCmd, kPrevCmdCap> prevQ_;
    SpscQueue<std::shared_ptr<const Sample>, kPrevGarbageCap> prevGarbage_;
    PrevVoice prevA_, prevB_;  // actual y la que se esta apagando (solo hilo de audio)
    std::shared_ptr<const Sample> prevStuck_[kPrevStuck];  // basura que no cupo en la cola (se reintenta)
    std::atomic<bool> sPreviewActive_{false};
    std::atomic<uint32_t> sPreviewStarts_{0};
    StereoRing tap_;
    std::atomic<bool> tapOn_{false};
    std::atomic<uint32_t> barCount_{0};
    std::atomic<uint64_t> barTapPos_{0};
    std::atomic<int> sRate_{48000};
    double barNext_ = 0.0;  // tick del siguiente inicio de compas (solo hilo de audio)
    uint64_t tapBase_ = 0;  // tap_.written() al empezar el bloque
    uint32_t seqRev_ = 0;  // solo hilo de audio
    std::atomic<uint32_t> sSeqRev_{0};
};

}  // namespace mk2
