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
// Varias secuencias (M5-A)
//   - 16 secuencias con memoria preasignada para todas (8192 eventos cada una) y una longitud propia
//     (1, 2, 4, 8, 16 o 32 compases). La ACTIVA es la que suena, graba y se edita.
//   - selectSequence(i): con el transporte parado (o en la cuenta previa) cambia de inmediato; en marcha queda
//     como NEXT y cambia exactamente en la muestra en que acaba el loop actual. Al cambiar se sueltan las notas
//     pendientes (noteOffs) y se VACIAN el undo y el redo (valen solo para la secuencia activa).
//   - Song: lista de hasta 64 pasos {seq, reps}. Con songMode ON, PLAY recorre la lista: cada fin de loop cuenta
//     una repeticion y, al completar las del paso, pasa al siguiente en la misma muestra. Al acabar la lista se
//     para (vuelve al paso 1 y al inicio) o da la vuelta segun songLoop.
//   - Edicion de eventos de la secuencia activa por la cola de comandos (sin reservas): cada edicion o grupo de
//     ediciones separadas menos de 500 ms (reloj de muestras) comparte UN snapshot de undo.
//
// Mezclador y FX (M6 / M6.1; contrato docs/m6.1-mixer-pro.md)
//   - Cada trozo de process() (entre eventos, como arriba, de hasta 1024 frames) se mezcla asi: Sampler::renderBuses
//     (voces y canales de los pads: EQ -> 2 inserts -> vol/pan) -> buses de PROGRAMA (8, vol + 2 inserts; sin inserts y a
//     0 dB el banco suma directo en master) y buses de envio AUX A..D (cadena de 3 slots + retorno) -> master -> cadena
//     MASTER (4 slots) -> metronomo -> vol master + soft-clip (Sampler::finishMix). La preescucha se suma despues y no
//     pasa por FX. Todo el estado de los FX avanza por muestra, asi que la salida es la misma sea cual sea el troceo.
//   - Un AUX o programa con efectos, sin envios activos y con la salida < -90 dB durante 2 s no procesa; un slot en OFF
//     no cuesta nada.
//   - Memoria de los efectos bajo demanda: setFx crea el efecto ya preparado EN EL HILO DE CONTROL y lo pasa por la cola
//     de comandos; el hilo de audio lo intercambia con un fundido de ~8 ms y devuelve el viejo por una cola de basura que
//     libera collectGarbage() (mismo patron que Sampler::setSample). El hilo de audio nunca reserva ni libera memoria.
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
#include "mk2/engine/beatfx.hpp"
#include "mk2/engine/fx.hpp"
#include "mk2/engine/sampler.hpp"
#include "mk2/engine/sequence.hpp"
#include "mk2/engine/spsc_queue.hpp"

namespace mk2 {

enum class Transport : uint8_t { Stopped, CountIn, Playing, Recording };

// Paso de la song: la secuencia `seq` (0..15) suena `reps` (1..16) veces.
struct SongStep {
    uint8_t seq = 0;
    uint8_t reps = 1;
};

// Contenido de las 16 secuencias y de la song para cargarlos de golpe (proyectos): ver Engine::loadBank.
struct SequenceBank {
    std::array<std::vector<SeqEvent>, kSequenceCount> events;
    std::array<int, kSequenceCount> bars;  // 1, 2, 4, 8, 16 o 32
    int current = 0;                       // secuencia activa
    std::vector<SongStep> song;
    bool songMode = false, songLoop = false;
    SequenceBank() { bars.fill(kDefaultLengthBars); }
};

// Celdas de la "vista de pasos" (ver Engine::setView).
constexpr int kViewCells = 16;
// Velocity que cuenta como acento en la vista de pasos.
constexpr int kAccentVel = 127;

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
    // Varias secuencias y song (publicado por el hilo de audio)
    int curSeq = 0;                                 // secuencia activa 0..15
    int nextSeq = -1;                               // en cola (NEXT), -1 = ninguna
    std::array<uint32_t, kSequenceCount> seqEventCount{};  // eventos de cada secuencia
    std::array<uint8_t, kSequenceCount> seqBars{};         // longitud de cada secuencia en compases
    bool songMode = false, songLoop = false;
    int songPos = 0, songRep = 0;                   // paso que suena y repeticion (0-based)
    int songSteps = 0;
    std::array<SongStep, kMaxSongSteps> song{};
    // Bifurcar / doblar
    uint32_t loopEventCount = 0;  // eventos de la activa dentro del loop (tick < loopTicks)
    uint32_t forkDone = 0;        // cuantos forkSequence ha ejecutado ya el hilo de audio
    // Sube cuando el propio Engine cambia (o rechaza cambiar) la longitud de esa secuencia: doblar y su undo/redo.
    std::array<uint32_t, kSequenceCount> seqLenRev{};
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
    void setLengthBars(int bars);  // 1,2,4,8,16,32 de la secuencia activa; solo con el transporte parado
    // Longitud de la secuencia `index` (< 0 = la activa). La activa solo cambia con el transporte parado; las demas
    // en cualquier momento.
    void setSequenceLength(int index, int bars);

    // --- Varias secuencias, NEXT y song (por la cola de comandos) ---
    void selectSequence(int index);              // parado: ya; en marcha: NEXT al final del loop (misma secuencia = cancela)
    void copySequence(int src, int dst);         // eventos y longitud (undo solo si dst es la activa)
    void clearSequence(int index);               // la activa con undo; las demas sin undo
    // Bifurcar: copia `src` en `dst` (solo si `dst` no tiene eventos: nunca sobrescribe) y la selecciona como
    // selectSequence (parado: ya; en marcha: NEXT), todo en el mismo instante. Grabando, las notas mantenidas quedan en la
    // copia con la duracion que llevan. No toca el armado. Cada llamada sube EngineStatus::forkDone al ejecutarse.
    void forkSequence(int src, int dst);
    // Doblar la activa: longitud x2 y la segunda mitad repite la primera, sin mover el cabezal ni cortar voces. Un solo
    // undo devuelve longitud y eventos. Si no cabe (32 compases o 8192 eventos) no cambia nada.
    void doubleSequence();
    void setSongMode(bool on);
    void setSongLoop(bool on);
    void songInsert(int pos, int seq, int reps); // pos 0..n (se recorta); ignorado con 64 pasos
    void songRemove(int pos);
    void songSet(int pos, int seq, int reps);

    // --- Edicion de eventos de la secuencia ACTIVA (por la cola; aptos para tiempo real) ---
    // Cada edicion (o grupo de ediciones separadas menos de 500 ms) deja UN snapshot de undo. `tick` debe caer dentro del
    // loop (si no, se ignora). Quitar, cambiar la velocity y mover actuan sobre los eventos de ese slot en ese tick
    // +-1 tick. eventMove recorta newTick al loop.
    void eventAdd(int slot, uint32_t tick, uint8_t vel, uint32_t durTicks, const HitMods& mods = HitMods());
    void eventRemove(int slot, uint32_t tick);
    void eventSetVel(int slot, uint32_t tick, uint8_t vel);
    void eventMove(int slot, uint32_t tick, uint32_t newTick);
    // Paso de un step sequencer: si hay eventos del slot en [tick - tol, tick + tol) los borra; si no, crea uno en
    // `tick` con `vel` (con durTicks = 2*tol si el pad es NoteOn). stepAccent: con eventos pasa su velocity a
    // `accentVel` o, si ya la tenian, a `normalVel`; sin eventos crea el paso con `accentVel`.
    void stepToggle(int slot, uint32_t tick, uint32_t tol, uint8_t vel);
    void stepAccent(int slot, uint32_t tick, uint32_t tol, uint8_t accentVel, uint8_t normalVel);

    // --- Vista de pasos para la UI (sin copiar la secuencia) ---
    // Tras setView, el hilo de audio publica por cada slot que celdas de las 16 de `cellTicks` ticks desde `fromTick`
    // (la celda c cubre [fromTick + c*cell - cell/2, fromTick + c*cell + cell/2)) tienen eventos, cuales con acento y
    // cuantos eventos hay en total en la ventana. Se recalcula cuando cambia la vista o la secuencia. Devuelve la
    // generacion pedida: viewGeneration() >= esa generacion indica que lo publicado ya es de esa vista.
    uint32_t setView(uint32_t fromTick, uint32_t cellTicks);
    uint32_t viewGeneration() const { return sViewGen_.load(std::memory_order_acquire); }
    uint16_t viewMask(int slot) const { return viewSlot(sViewOn_, slot); }
    uint16_t viewAccent(int slot) const { return viewSlot(sViewAcc_, slot); }
    uint16_t viewCount(int slot) const { return viewSlot(sViewCnt_, slot); }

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

    // --- Mezclador y FX (M6.1; por la cola de comandos, seguros desde cualquier hilo de control) ---
    // Cadenas: pad 0..127 (2 slots), programa 128..135 (2), AUX 136..139 (3), MASTER 140 (4); ver fx.hpp (kChain*).
    // setFx: false si la direccion no es valida, si el tipo pasa de OFF a otro y ya hay kFxPool slots ocupados, o si la
    // cola de comandos/basura esta llena (en todos esos casos no cambia nada). Los parametros se limitan a su rango.
    // Un cambio de tipo crea el efecto aqui (reserva memoria); un cambio solo de parametros o de mix no reserva.
    bool setFx(int chain, int slot, const FxParams& params);
    FxParams fx(int chain, int slot) const;  // copia del lado de control (lo ultimo pedido con setFx)
    // Reordena dos slots de la cadena sin cortes audibles (la parte humeda de ambos baja 4 ms y vuelve 4 ms). false si
    // la direccion no es valida o los slots coinciden.
    bool swapFx(int chain, int slotA, int slotB);
    int fxUsed() const;  // slots ocupados (tipo != OFF), 0..kFxPool
    // Retorno del AUX (0..3) en dB (-60..+6; -60 = silencio) y vol del programa (banco 0..7) en dB (-60..+6).
    void setAuxReturnDb(int aux, float db);
    float auxReturnDb(int aux) const;
    void setProgramVolDb(int bank, float db);
    float programVolDb(int bank) const;
    // Libera, en el hilo que llama, los efectos que el hilo de audio ya solto (cola de basura de setFx/swap).
    void collectGarbage();

    // --- BEAT FX (M7; contrato docs/m7-beatfx.md; por la cola de comandos, seguros desde cualquier hilo de control) ---
    // Efectos ritmicos sobre la suma de programas y AUX (antes de la cadena MASTER). beatFxStart: con el transporte en marcha
    // y quantGrid > 0 (ticks de la rejilla, 960 PPQ) espera al siguiente multiplo de quantGrid del cabezal y empieza en esa
    // muestra exacta (un limite mas de los cortes del bloque); con el transporte parado, en cuenta previa o con quantGrid <= 0
    // empieza al instante. Off equivale a beatFxStopAll(). M7.2 (docs/m7.2-beatfx-multi.md): con multi (por defecto) hay 1 ranura
    // TIEMPO y 3 PROC en cadena de orden fijo y cada arranque se cuantiza por su cuenta; sin multi cada arranque sustituye a todo.
    // beatFxStop(id): saca ese efecto (o cancela su arranque pendiente); beatFxStopAll(): todos y todos los pendientes (inmediato,
    // crossfade de 5 ms). wet 0..1 (por defecto 1), para todo el bloque. ctl 0..1 = posicion del strip, aplicado al ULTIMO efecto
    // pulsado que siga activo (touching: el dedo esta puesto; SCRATCH lo usa).
    void beatFxStart(BeatFxId fx, int quantGrid);
    void beatFxStop(BeatFxId fx);
    void beatFxStopAll();
    void setBeatFxMulti(bool on);
    void setBeatFxWet(float wet);
    void setBeatFxCtl(float x, bool touching);
    // Longitud del LOOPER 0..4 (1/16, 1/8, 1/4, 1/2, BAR). Con el LOOPER sonando recaptura en vivo (crossfade de 5 ms).
    void setBeatFxLen(int index);
    // Publicados por el hilo de audio al final de cada process(): lo que suena y si hay un arranque esperando su rejilla.
    // beatFxActive() == beatFxLast() (compatibilidad); las mascaras llevan un bit por id (hasta 32 efectos).
    BeatFxId beatFxLast() const { return static_cast<BeatFxId>(sBfxActive_.load(std::memory_order_relaxed)); }
    BeatFxId beatFxActive() const { return beatFxLast(); }
    uint32_t beatFxActiveMask() const { return sBfxMask_.load(std::memory_order_relaxed); }
    uint32_t beatFxPendingMask() const { return sBfxPendMask_.load(std::memory_order_relaxed); }
    bool beatFxPending() const { return beatFxPendingMask() != 0; }
    // Medidores (lineales, legibles desde cualquier hilo, caida de ~20 dB/s, actualizados una vez por callback).
    // slotMeter: pico post-fader del pad. auxMeter: salida del AUX tras el retorno. programMeter: salida del programa
    // tras su vol (con el programa en suma directa es el maximo de los slotMeter de sus 16 pads, igual en L y R).
    // masterMeter: salida final tras vol master y soft-clip. ch 0 = L, 1 = R.
    float slotMeter(int slot) const { return sampler_.slotMeter(slot); }
    float auxMeter(int aux, int ch) const;
    float programMeter(int bank, int ch) const;
    float masterMeter(int ch) const;
    // Fraccion del tiempo del callback (frames / frecuencia) que usa process(), suavizada (1 = tiempo real justo).
    float cpuLoad() const { return sCpu_.load(std::memory_order_relaxed); }

    // --- CPU y estres (M8, §3; legibles desde cualquier hilo) ---
    // Pico de cpuLoad con retencion de 3 s (tras 3 sin superarlo, baja al valor actual).
    float cpuPeak() const { return sCpuPeak_.load(std::memory_order_relaxed); }
    // Callbacks en los que process() tardo mas que la duracion del bloque (desde prepare).
    uint32_t overloads() const { return sOverloads_.load(std::memory_order_relaxed); }
    // Proteccion de voces: si cpuLoad pasa de 0,85 durante mas de 300 ms el limite de voces vivas baja un escalon
    // (32 -> 24 -> 16) y las mas viejas que sobran salen con fundido; tras 2 s por debajo de 0,6 sube un escalon. Nunca toca
    // los efectos. voiceCap = limite actual; guardEvents = cuantas bajadas (desde prepare).
    int voiceCap() const { return sVoiceCap_.load(std::memory_order_relaxed); }
    uint32_t guardEvents() const { return sGuardEvents_.load(std::memory_order_relaxed); }
    // Reduccion de ganancia en dB (>= 0) de un LIMIT o un COMP en esa cadena y slot (0 en el resto o si no existe).
    // La publica el hilo de audio una vez por callback.
    float fxGr(int chain, int slot) const;
    // SOLO PRUEBAS: sustituye la medida de CPU de cada callback (fraccion del bloque) por `load`; negativo = medir de verdad.
    void setCpuLoadOverrideForTest(float load) { sCpuForce_.store(load, std::memory_order_relaxed); }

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
    //   copySequenceRange: igual, pero de la secuencia `seq` (< 0 = la activa) y solo los eventos con
    //   fromTick <= tick < toTick (toTick = 0xFFFFFFFF = hasta el final). Mismo protocolo y mismas garantias.
    bool copySequenceRange(int seq, uint32_t fromTick, uint32_t toTick, std::vector<SeqEvent>& out, int timeoutMs = 250);
    //   loadSequence: rellena el buffer preasignado importBuf_ y levanta un flag; el hilo de
    //   audio lo aplica al inicio de su siguiente process() (con snapshot de undo). No espera.
    //   Devuelve false si hay una carga previa sin aplicar. Los eventos se ordenan por tick;
    //   los que tengan tick >= longitud del loop no suenan; lo que exceda 8192 se descarta.
    bool loadSequence(const SeqEvent* events, size_t count);
    //   loadBank: sustituye las 16 secuencias (contenido y longitud), la activa, la song, songMode y songLoop de una
    //   vez, al inicio del siguiente process(). Para el undo: si la activa no cambia deja un snapshot; si cambia lo
    //   vacia. Devuelve false si hay una carga previa sin aplicar. Las longitudes invalidas pasan a 2 compases.
    bool loadBank(const SequenceBank& bank);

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
    uint32_t previewStartCount() const { return sPreviewStarts_.load(std::memory_order_acquire); }
    // Cabezal de la preescucha en FRAMES DEL SAMPLE (ya descontado el remuestreo a la frecuencia del motor: es la
    // posicion de lectura de la voz principal al final del ultimo bloque); -1 si no suena nada. Lo publica process().
    int64_t previewPlayhead() const { return sPreviewPos_.load(std::memory_order_relaxed); }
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
        Quantize, Swing, Repeat, Metro, Erase, Clear, Undo, Redo, LatComp, AllOff, Mute, Locate, EraseSlot, Res,
        SelSeq, CopySeq, ClearSeq, SeqLen, SongMode, SongLoop, SongIns, SongRem, SongSet,
        EvAdd, EvRem, EvVel, EvMove, StepToggle, StepAccent, FxInstall, FxUpdate, FxSwap, AuxRet, PgmVol,
        BfxStart, BfxStop, BfxWet, BfxCtl, BfxLen, BfxMulti, ForkSeq, DoubleSeq
    };
    struct Cmd {
        CmdType type = CmdType::Stop;
        uint8_t vel = 0;
        bool b = false;
        bool b2 = false;
        HitMods mods;
        Grid g = Grid::Q16;
        int i = 0;       // slot / compases
        int i2 = 0, i3 = 0;  // argumentos extra de las ediciones (tick, vel, secuencia...)
        uint32_t u = 0, u2 = 0;
        int64_t t = 0;   // timestamp (pads)
        double d = 0.0;
        FxParams fx;     // FxInstall, FxUpdate (i = cadena, i2 = slot; FxSwap: i2/i3 = slots; AuxRet/PgmVol: i = indice, d = dB)
        FxEffect* eff = nullptr;  // FxInstall: efecto nuevo ya creado (lo posee el comando; nullptr = OFF)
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
    void renderSegment(float* out, int n);
    void renderChunk(float* out, int n, double lfoTick);
    void prepareFx();
    void drainRetired(FxUnit& u);
    void wakeChain(int chain) {  // un cambio en la cadena despierta su AUX / programa dormido
        if (chain >= kChainAux0 && chain < kChainMaster) auxIdle_[chain - kChainAux0] = 0;
        else if (chain >= kChainPgm0 && chain < kChainAux0) pgmIdle_[chain - kChainPgm0] = 0;
    }
    void drainFxGarbageLocked();
    bool recordEvent(int slot, uint8_t vel, const HitMods& mods, uint32_t tick, uint32_t dur, int* idxOut);
    uint32_t quantizeTick(double rawTick) const;
    void snapshotUndo();  // guarda la secuencia actual en la pila de undo y vacia la de redo
    void editSnapshot();  // snapshot de una edicion: agrupa las seguidas (< 500 ms)
    void afterEdit();
    void switchSeq(int i);
    void songAlign(bool fromStart);
    void onLoopEnd();
    int loopEndTarget() const;
    double preRollTicks() const;
    void applyPreIn();
    void relocateAfterLength();
    void copySeqNow(int src, int dst);
    void selectSeqNow(int i);
    void forkSeqNow(int src, int dst);
    void doubleSeqNow();
    uint32_t heldDurTicks(int slot) const;  // NoteOn grabado y aun pulsado: duracion hasta ahora (0 = no aplica)
    void setActiveBarsFromUndo(int bars);
    void clearSeqNow(int i);
    void seqLenNow(int index, int bars);
    void songInsNow(int pos, int seq, int reps);
    void songRemNow(int pos);
    void songSetNow(int pos, int seq, int reps);
    void songClamp();
    void evAddNow(int slot, uint32_t tick, uint8_t vel, uint32_t dur, const HitMods& m);
    void evRemNow(int slot, uint32_t tick);
    void evVelNow(int slot, uint32_t tick, uint8_t vel);
    void evMoveNow(int slot, uint32_t tick, uint32_t newTick);
    void stepToggleNow(const Cmd& c);
    void stepAccentNow(const Cmd& c);
    void applyBank();
    void publishView();
    static uint16_t viewSlot(const std::array<std::atomic<uint16_t>, kSlots>& a, int slot) {
        if (slot < 0 || slot >= kSlots) return 0;
        return a[static_cast<size_t>(slot)].load(std::memory_order_relaxed);
    }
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
    Sequence& seq() { return seqs_[static_cast<size_t>(cur_)]; }
    const Sequence& seq() const { return seqs_[static_cast<size_t>(cur_)]; }
    uint32_t loopTicks() const { return static_cast<uint32_t>(bars_) * kTicksPerBar; }
    void emit(HookKind k, int slot, int vel) {
        if (hook_) hook_(hookCtx_, curPos_, k, slot, vel);
    }

    Sampler sampler_;

    // Control
    mutable std::mutex ctlMutex_;
    SpscQueue<Cmd, kCmdCap> cmdQ_;
    static constexpr size_t kFxGarbageCap = 512;
    FxParams fxCtl_[kChains][kFxMaxSlots];  // copia del lado de control (protegida por ctlMutex_)
    int fxUsedCtl_ = 0;
    size_t fxGarbagePending_ = 0;    // efectos que acabaran en la cola de basura (protegido por ctlMutex_)
    float auxRetDbCtl_[kAux] = {};
    float pgmVolDbCtl_[kBanks] = {};
    int64_t tapLastNs_ = 0;  // estado de tapTempo, protegido por ctlMutex_
    bool tapHasLast_ = false;
    int64_t tapIntervals_[4] = {};
    int tapHave_ = 0, tapW_ = 0;
    std::atomic<uint32_t> droppedCmds_{0};

    // Exportar / importar
    std::mutex exportMutex_;
    std::atomic<uint32_t> exportReq_{0}, exportDone_{0};
    std::atomic<int> exportSeq_{-1};
    std::atomic<uint32_t> exportFrom_{0}, exportTo_{0xFFFFFFFFu};
    std::unique_ptr<Sequence> exportBuf_;
    std::mutex importMutex_;
    std::atomic<bool> importPending_{false};
    std::unique_ptr<Sequence> importBuf_;
    // Importacion de las 16 secuencias (loadBank)
    struct BankMeta {
        std::array<int, kSequenceCount> bars;
        int current = 0;
        int songN = 0;
        SongStep song[kMaxSongSteps];
        bool songMode = false, songLoop = false;
    };
    std::atomic<bool> bankPending_{false};
    std::unique_ptr<Sequence[]> importBank_;
    BankMeta bankMeta_;

    // Estado del hilo de audio
    // Pila circular de snapshots preasignados (copian solo los eventos usados). Al llenarse se
    // descarta el mas antiguo.
    struct SeqRing {
        std::unique_ptr<Sequence[]> buf;
        int start = 0, count = 0;
        int bars[kUndoLevels] = {};  // longitud a restaurar con ese snapshot (0 = no tocar la longitud)
        Sequence& pushSlot() {
            if (count == kUndoLevels) {
                start = (start + 1) % kUndoLevels;
                --count;
            }
            Sequence& s = buf[static_cast<size_t>((start + count) % kUndoLevels)];
            bars[(start + count) % kUndoLevels] = 0;
            ++count;
            return s;
        }
        Sequence& top() { return buf[static_cast<size_t>((start + count - 1) % kUndoLevels)]; }
        int& topBars() { return bars[(start + count - 1) % kUndoLevels]; }
        void pop() { --count; }
        void clear() { start = count = 0; }
    };
    std::unique_ptr<Sequence[]> seqs_;  // las 16 secuencias; la activa es seqs_[cur_]
    int cur_ = 0, next_ = -1;
    int seqBars_[kSequenceCount] = {};
    uint32_t forkDone_ = 0;
    uint32_t seqLenRev_[kSequenceCount] = {};
    SongStep song_[kMaxSongSteps];
    int songN_ = 0, songPos_ = 0, songRep_ = 0;
    bool songMode_ = false, songLoop_ = false, songRestart_ = false;
    SeqRing undo_, redo_;
    bool editSnapValid_ = false;  // el snapshot de la cima del undo es de una edicion reciente
    int64_t editLastT_ = 0;       // muestra (samplesDone_ + curPos_) de la ultima edicion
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

    // Pre-roll: un golpe hasta kPreRollMs ANTES del inicio de una toma no se pierde ni se envuelve al final del bucle.
    //  - cuenta previa: se guarda en preIn_ y se graba en el inicio de la toma al acabar la cuenta (applyPreIn);
    //  - tick negativo al inicio de la toma o de una secuencia recien cambiada (noPrev_): se graba en el tick 0;
    //  - golpe justo antes de un cambio de secuencia: se marca (swMark_) y onLoopEnd lo pasa al tick 0 de la nueva.
    static constexpr double kPreRollMs = 80.0;
    bool noPrev_ = false;
    bool preIn_[kSlots] = {};
    uint8_t preInVel_[kSlots] = {};
    HitMods preInMods_[kSlots] = {};
    double preInDownT_[kSlots] = {};
    bool swMark_[kSlots] = {};
    uint32_t swTick_[kSlots] = {};
    uint32_t swPass_[kSlots] = {};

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

    // Mezclador y FX (hilo de audio)
    static constexpr int kMixChunk = kMixFrames;  // frames por pasada de FX (buses preasignados)
    std::unique_ptr<FxChain[]> chains_;     // kChains cadenas (pads, programas, AUX, MASTER)
    SpscQueue<std::unique_ptr<FxEffect>, kFxGarbageCap> fxGarbage_;  // audio -> control
    std::unique_ptr<float[]> mixBuf_;       // 4 buses AUX + 8 buses de programa (estereo intercalado)
    float auxCur_[kAux], auxTgt_[kAux];     // retornos AUX (lineal)
    float pgmCur_[kBanks], pgmTgt_[kBanks]; // vol de los programas (lineal)
    float retStep_ = 1.0f / 240.0f;
    int auxIdle_[kAux] = {};                // muestras seguidas sin envio y con salida < -90 dB
    int pgmIdle_[kBanks] = {};
    double fxFreeTick_ = 0.0;               // reloj del LFO con el transporte parado
    BeatFx beatFx_;                         // BEAT FX (hilo de audio)
    uint32_t bfxPendMask_ = 0;              // arranques esperando su limite de rejilla (bit = id)
    double bfxRemain_[kBeatFxCount] = {};   // ticks hasta ese limite (bajan con el transporte en marcha)
    uint32_t bfxPendOrd_[kBeatFxCount] = {};  // orden de pedido (para lanzar en orden si vencen a la vez)
    uint32_t bfxOrdCtr_ = 0;
    std::atomic<uint8_t> sBfxActive_{0};
    std::atomic<uint32_t> sBfxMask_{0};
    std::atomic<uint32_t> sBfxPendMask_{0};
    static constexpr int kMeters = kAux * 2 + kBanks * 2 + 2;  // AUX L/R, PGM L/R, MASTER L/R
    float mtrPk_[kMeters] = {};             // picos del callback actual
    float mtrVal_[kMeters] = {};
    std::array<std::atomic<float>, kMeters> sMeter_{};
    std::array<std::atomic<bool>, kBanks> sPgmDirect_{};
    std::atomic<float> sCpu_{0.0f};
    float cpuSmooth_ = 0.0f;
    // M8: estadisticas de CPU, proteccion de voces y GR de los efectos
    void guardStep(float cpu, double dur);
    void publishFxGr();
    std::atomic<float> sCpuPeak_{0.0f};
    std::atomic<uint32_t> sOverloads_{0};
    std::atomic<uint32_t> sGuardEvents_{0};
    std::atomic<int> sVoiceCap_{kMaxVoices};
    std::atomic<float> sCpuForce_{-1.0f};
    float cpuPeakVal_ = 0.0f;
    double cpuPeakAge_ = 0.0;
    uint32_t overloadsN_ = 0, guardN_ = 0;
    double guardHi_ = 0.0, guardLo_ = 0.0;
    int guardCap_ = kMaxVoices;
    std::array<std::atomic<float>, static_cast<size_t>(kChains) * kFxMaxSlots> sFxGr_{};
    float fxGrShadow_[static_cast<size_t>(kChains) * kFxMaxSlots] = {};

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
    std::atomic<int64_t> sPreviewPos_{-1};
    StereoRing tap_;
    std::atomic<bool> tapOn_{false};
    std::atomic<uint32_t> barCount_{0};
    std::atomic<uint64_t> barTapPos_{0};
    std::atomic<int> sRate_{48000};
    double barNext_ = 0.0;  // tick del siguiente inicio de compas (solo hilo de audio)
    uint64_t tapBase_ = 0;  // tap_.written() al empezar el bloque
    uint32_t seqRev_ = 0;  // solo hilo de audio
    std::atomic<uint32_t> sSeqRev_{0};
    // Estado publicado: varias secuencias, song y vista de pasos
    std::atomic<int> sCur_{0}, sNext_{-1};
    std::array<std::atomic<uint32_t>, kSequenceCount> sSeqCount_;
    std::array<std::atomic<uint32_t>, kSequenceCount> sSeqBars_;
    std::array<std::atomic<uint32_t>, kSequenceCount> sSeqLenRev_{};
    std::atomic<uint32_t> sForkDone_{0}, sLoopCount_{0};
    std::atomic<uint32_t> sSongFlags_{0};  // bit 0 mode, bit 1 loop
    std::atomic<int> sSongPos_{0}, sSongRep_{0}, sSongN_{0};
    std::array<std::atomic<uint32_t>, kMaxSongSteps> sSong_;  // seq | reps << 8
    std::atomic<uint32_t> viewFrom_{0}, viewCell_{240}, viewReqGen_{0};
    std::atomic<uint32_t> sViewGen_{0};
    std::array<std::atomic<uint16_t>, kSlots> sViewOn_, sViewAcc_, sViewCnt_;
    uint32_t viewGenSeen_ = 0, viewRevSeen_ = 0xFFFFFFFFu;  // solo hilo de audio
};

}  // namespace mk2
