// Groovebox: toda la lógica de mk2play (MK2 + Engine) como clase portable. Sin Windows ni Android:
// solo C++17 estándar y la librería mk2. El anfitrión (mk2play en Windows, la app Android...)
// abre el audio y el transporte MIDI y se los presta.
//
// Hilos
//   - Audio (del anfitrión): renderAudio() -> Engine::process(out, frames, nowNs()); mide la carga.
//   - Entrada MIDI (del transporte): pads y TODOS los controles del Engine se llaman directamente
//     desde el callback con el mismo reloj que el audio, de modo que el orden de los comandos
//     respeta el orden de los eventos MIDI. Nunca se envía MIDI de salida desde aquí.
//   - UI interno (attachController con startUiThread = true): cola de eventos, LEDs, pads RGB, LCD,
//     jog (volumen), strip (afinación), destellos (también los de la secuencia), collectGarbage.
//   - Acciones del anfitrión (play, stop...): cualquier hilo salvo el de audio.
//   - Trabajador propio (se crea en setMediaLibrary): TODA la E/S y decodificación del browser y de los
//     proyectos (listar carpetas, leer y decodificar WAV, preescucha, guardar/cargar proyectos, autosave) y el
//     BAKE de pads (render offline con un Sampler temporal; se arranca solo aunque no haya biblioteca).
//     Nunca ocurre en el hilo de audio ni en el callback MIDI: estos solo encolan trabajos. Orden de locks:
//     ctlMu -> (smpMu | statusMu | qMu | jobMu); el trabajador no toma ctlMu con otro lock cogido.
//
// Reloj: un único nowNs() (std::chrono::steady_clock: QPC en Windows, CLOCK_MONOTONIC en Android)
// para audio y MIDI. GrooveboxOptions::clock permite inyectar otro (tests).
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "mk2/app/media_library.hpp"
#include "mk2/audio_input.hpp"
#include "mk2/engine/engine.hpp"
#include "mk2/transport.hpp"

namespace mk2::app {

// Reloj monótono en ns, común a audio y MIDI.
std::int64_t nowNs();

// Texto de ayuda de los controles del MK2 ("Controles (MK2, canal 1):" y una línea por control),
// terminado en salto de línea. Lo reutilizan mk2play --help y la app Android.
const char* controlsHelp();

// --- Modelo de paginas (como una MPC): cada modo es una pagina con campos y un foco ---
enum class Mode { Main, SampleEdit, RecIn, Browse, Program, SeqEdit, StepSeq, Song, Mixer, PadMute, TrackMute, NextSeq, Settings, Machine, Fx, BeatFx };
constexpr int kModeCount = 16;
const char* modeId(Mode m);     // "main", "sample", "recin", "browse", "program", "seq", "step", "song", ...
const char* modeTitle(Mode m);  // "MAIN", "SAMPLE", ...
bool modeFromId(const std::string& id, Mode& out);

// El boton del strip recorre AUTO -> TUNE -> VOL -> FILTER -> PITCH -> FX -> THROW -> AUTO (M7 §4b). FOCO (el campo con foco)
// sigue existiendo como valor, pero ya no esta en el ciclo: AUTO lo hace en SAMPLE y el resto de paginas tienen su uso.
// AUTO (por defecto) es contextual: MIXER = vol del canal seleccionado en relativo, FX = mix del slot activo en relativo,
// BEAT FX = ctl del efecto, SAMPLE = cursor, el resto = como TUNE.
enum class StripMode { Tune, Vol, Focus, Filter, Pitch, Fx, Throw, Auto };
const char* stripModeId(StripMode m);  // "tune", "vol", "focus", "filter", "pitch", "fx", "throw", "auto"

// BEAT FX (M7): familia de color del pad 0..15 (0 OFF, 1 REPEAT, 2 TIEMPO, 3 GATE, 4 CHOP, 5 FILTRO, 6 ECHO, 7 LO-FI) y
// etiqueta de lo que controla el strip con ese efecto activo ("WET", "DURATION"...).
// Pagina 2 (SHIFT): pad 0 = OFF (fam 0), pad 1 = LOOPER (fam 8 "LOOP"), el resto vacios (fam 0).
int beatFxFamily(int pad);
int beatFxFamily2(int pad);
const char* beatFxCtlLabel(int pad);
const char* beatFxCtlLabelId(int effectId);  // por id de efecto (0..16): el LOOPER dice "SPEED"
// Ticks (960 PPQ) de la rejilla de quant: 0 OFF, 1 1/16, 2 1/8, 3 1/4, 4 BAR.
int beatFxQuantTicks(int quantIndex);
const char* beatFxQuantName(int quantIndex);  // "OFF", "1/16", "1/8", "1/4", "BAR"

// Tipo de 16 LEVELS: que varia entre los 16 pads (sobre el ultimo slot seleccionado).
enum class Levels16Type { Vel, Tune, Filter, Decay };
const char* levels16TypeId(Levels16Type t);  // "vel", "tune", "filter", "decay"
bool levels16TypeFromId(const std::string& id, Levels16Type& out);

// --- Escalas de 16 LEVELS TUNE ---
// El sample se considera afinado en la raiz C de la octava 0 (tune 0). El pad k (0..15) toca el grado k de
// la escala en orden ascendente, pasando de octava al agotarse los grados:
//   tune = root + 12 * oct + 12 * (k / n) + intervalo[k % n]      (n = notas de la escala), recortado a +-48.
constexpr int kScaleCount = 15;
const char* scaleId(int scale);    // "chromatic", "major", "minor", "harmonic_minor", "melodic_minor", "dorian",
                                   // "phrygian", "lydian", "mixolydian", "locrian", "penta_major", "penta_minor",
                                   // "blues", "hirajoshi", "whole_tone"
const char* scaleName(int scale);  // "CHROMATIC", "MAJOR", "HARM MIN"... (mensajes)
const char* scaleAbbr(int scale);  // 3-4 caracteres: "CHR", "MAJ", "MIN", "HARM"... (campo de MAIN y LCD)
bool scaleFromId(const std::string& id, int& out);
int scaleLength(int scale);                  // notas por octava (grados antes de subir de octava)
int scaleOffset(int scale, int degree);      // semitonos sobre la raiz del grado `degree` >= 0
// Tune del pad k de 16 LEVELS TUNE (ya recortado a +-48). root 0..11 (C..B), oct -2..2.
int scaleTune(int scale, int root, int oct, int k);
const char* rootName(int root);              // "C", "C#", ... "B"
std::string noteLabel(int tune);             // "D3", "C#4": tune 0 = C3 (octava base 3)

struct PageField {
    std::string id, label, value;
    bool editable = false;
};
struct PageView {
    Mode mode = Mode::Main;
    std::string title;
    int focus = 0;
    bool modeMenu = false;  // MODE mantenido en el MK2
    std::vector<PageField> fields;
};

struct GrooveboxOptions {
    double bpm = 90;       // tempo inicial (30..300)
    bool verbose = false;  // un mensaje por golpe de pad (vía log)
    // Mensajes informativos (sin salto de línea final) y avisos (sin el prefijo "AVISO: ").
    // Pueden llamarse desde el hilo de UI o el de MIDI; deben ser rápidos.
    std::function<void(const std::string&)> log;
    std::function<void(const std::string&)> warn;
    // Reloj inyectable en ns (vacío = nowNs()). Se usa en audio, MIDI y UI.
    std::function<std::int64_t()> clock;
};

// --- Browser y proyectos (ver "Contrato browse/proyectos para JNI" en core/README.md) ---
struct BrowseEntryView {
    std::string name;
    bool isDir = false;
    bool isProject = false;  // entrada de la raiz virtual PROYECTOS
    std::uint64_t size = 0;
};

struct BrowseStatus {
    bool available = false;                // hay biblioteca configurada
    int root = 0;                          // indice de la raiz actual en `roots`
    std::string rootName;
    std::vector<std::string> roots;        // nombres de las raices (la ultima, "PROYECTOS", si hay carpeta de proyectos)
    std::vector<std::string> path;         // nombres de carpeta desde la raiz (incluida) hasta la actual
    std::vector<BrowseEntryView> entries;  // ventana de hasta kBrowseWindow entradas alrededor de la seleccion
    int offset = 0;                        // indice (en la lista filtrada) de entries[0]
    int sel = 0;                           // seleccion, en la lista filtrada
    int total = 0;                         // entradas de la lista filtrada
    std::string filter;
    bool busy = false;                     // el trabajador esta ocupado (isBusy())
    bool preview = true;                   // preescucha automatica activada
    std::string error;                     // ultimo error del browser ("" = ninguno)
};
constexpr int kBrowseWindow = 200;

struct ProjectStatus {
    std::string name;    // "" = sin guardar todavia
    bool dirty = false;  // hay cambios desde el ultimo guardado/carga
};

struct ProjectInfo {
    std::string id;    // carpeta del proyecto: lo que se pasa a loadProject
    std::string name;  // para mostrar ("SESION ANTERIOR" para el autosave)
    bool autosave = false;
};

// Maquina de muestreo GLOBAL (ver engine/machine.hpp): lo que muestra la pagina MACHINE.
struct MachineStatus {
    std::string preset = "clean";  // id: clean v1226 v1240 v1644 lofi32 lofi16 lofi8 custom
    std::string name = "CLEAN";    // nombre generico del LCD ("12/26", "LOFI8", "CUSTOM"...)
    float rate = 44100.0f;
    int bits = 0;                  // 0 = OFF
    std::string interp = "herm";   // drop lin herm
    bool aa = false;
    float outlp = 0.0f;            // 0 = OFF
    float drive = 0.0f;            // 0..100 %
    int res = 960;                 // 960 o 96
    bool dither = false;
    float outq = 0.55f;            // Q del filtro de salida 0,50..1,00
};

// Pagina SAMPLE (edicion y troceo del sample del pad seleccionado; ver "Edicion de samples" en core/README.md).
// Con un pad vacio solo vale `slot` (frames = 0).
struct SampleEditStatus {
    int slot = 0;                        // pad seleccionado (absoluto 0..127)
    std::string name;
    std::int64_t frames = 0;             // 0 = no hay sample en el pad
    int rate = 0, channels = 0;
    std::int64_t start = 0, end = 0;     // region, en frames del sample
    std::vector<std::uint32_t> slices;   // puntos de corte (frames), ordenados; el primero es start
    int sel = 0;                         // slice seleccionado
    std::int64_t cursor = 0;
    std::string chop = "equal";          // "equal" | "trans" | "bpm" | "manual" | "live" | "trim"
    int count = 8, sens = 50, bars = 1;  // count 2..64, sens 0..100 %, bars 1..16
    double bpm = 0.0;                    // acidBpm del sample o, si no hay, el de la region como bars compases de 4/4
    int zoom = 1;                        // 1, 2, 4 ... 64
    int dest = 0;                        // primer pad (absoluto) de destino de apply
    std::string amode = "pads";          // "pads" (no destructivo) | "new"
    bool busy = false;                   // analisis de transitorios, apply o crop en curso
    bool cropUndo = false, applyUndo = false;
    // LIVE CHOP (chop == "live"; con otro modo quedan en su valor por defecto). En live `slices` sigue ordenado y su
    // primer elemento es start (sin pad: -1); slicePad es paralelo a slices (pad 0..15 del banco).
    std::vector<int> slicePad;
    bool snap = true;                    // ajuste de cada golpe al transitorio
    bool thru = true;                    // MANUAL / LIVE: pad parado = play desde su region hasta end (false = solo su region)
    bool choke = true;                   // apply: los pads de los cortes comparten grupo de choke y van en MONO
    int liveCount = 0;                   // marcadores colocados
    bool livePlaying = false;            // suena la preescucha LIVE
    std::int64_t playhead = -1;          // cabezal de la preescucha, en frames del sample (-1 = parada)
    bool liveUndo = false;               // hay un marcador que deshacer
    // TRIM (chop == "trim"): el pad ya es un corte de un Sample compartido; start/end = su region, `slices` = solo [start],
    // y los campos de troceo / apply no existen. trimAvail = se puede volver a TRIM desde otro chop. link = mover un
    // borde mueve el borde adyacente del vecino. neighbors = otros pads (slot absoluto) con el mismo Sample y su inicio.
    bool trim = false, trimAvail = false, link = true;
    // STRETCH del pad: modo "off" | "tape" | "beats" | "smooth", largo en compases y estado "off" | "empty" | "tape" |
    // "ready" | "rendering" | "range" (razon fuera de 0,25..4) | "toolong" | "mem". ratio = duracion destino / natural.
    std::string stretch = "off";
    float stretchBars = 1.0f;
    std::string stretchState = "off";
    double stretchRatio = 0.0;
    struct Neighbor {
        int slot = 0;
        std::int64_t frame = 0;
    };
    std::vector<Neighbor> neighbors;
};

// Entrada de audio elegible (la lista la da el anfitrion). id 0 = la de por defecto; es el valor de
// InputConfig::deviceId. type: "builtin", "usb", "wired", "bluetooth"... (informativo).
struct InputDevice {
    int id = 0;
    std::string name;
    std::string type;
};

// Pagina REC IN (samplear; ver "REC IN" en core/README.md).
struct RecInStatus {
    std::string state = "idle";  // idle | armed | recording | processing | done | error
    std::string src = "input";   // input | resample
    std::vector<InputDevice> devices;
    int dev = 0;                 // ID del dispositivo elegido (devices[].id)
    int gain = 0;                // dB, -24..24
    std::string ch = "st";       // mono | st
    std::string mode = "now";    // now | thresh | sync
    int thresh = -24;            // dBFS, -60..0
    std::string len = "free";    // free | 0.5 | 1 | 2 | 4 | 8 | 16 (compases)
    bool cin = false;
    bool mon = false;
    int monvol = -12;            // dB
    int dest = 0;                // slot absoluto efectivo del destino
    bool trim = true, norm = true;
    float peakL = 0.0f, peakR = 0.0f;  // pico de entrada 0..1 (con la ganancia)
    double seconds = 0.0;        // duracion grabada
    double maxSeconds = 300.0;   // duracion reservada (la de `len` o 5 min)
    bool permission = true;
    std::string error;
    std::string note;
    int lastSlot = -1;           // destino de la ultima toma guardada
    bool undoAvailable = false;
};

// Varias secuencias, song, STEP y exportacion (M5-A; ver "Secuencias, STEP, NEXT SEQ, SONG y exportar" en core/README.md).
struct SongStepView {
    int seq = 0;   // 0..15
    int reps = 1;  // 1..16
};

struct SeqStatus {
    int current = 0;                       // secuencia activa 0..15
    int next = -1;                         // en cola (NEXT) o -1
    std::array<bool, 16> used{};           // tiene eventos
    std::array<int, 16> lengths{};         // compases de cada secuencia
    std::array<std::string, 16> names;
    int ppq = 960;
    std::uint32_t loopTicks = 0;           // ticks del loop de la secuencia activa
    std::uint32_t tick = 0;                // posicion en el loop
    std::uint32_t revision = 0;            // cambia con el contenido de la secuencia activa (para volver a pedir seqEvents)
    bool songMode = false, songLoop = false;
    std::vector<SongStepView> song;
    int songPos = 0, songRep = 0;          // paso que suena y repeticion (0-based)
    int songStep = 0;                      // paso en edicion (campo `step` de SONG)
    int stepPad = 0;                       // slot absoluto en edicion en STEP
    int stepBar = 0;                       // PAGINA de 16 pasos (empieza en stepBar*16*paso); con 1/16 coincide con el compas
    int stepGrid = 4;                      // indice de Grid (4 = 1/16)
    bool exporting = false;
    float exportProgress = 0.0f;           // 0..1
    std::string exportPath;                // ruta del ultimo WAV exportado ("" = ninguno)
};

// Mezclador y FX (M6.1; ver docs/m6.1-mixer-pro.md). `ch` = los 16 pads del banco visible.
struct MixerChStatus {
    float vol = 0.0f;   // PadParams::gainDb
    float pan = 0.0f;   // -1..1
    float send[kAux] = {0.0f, 0.0f, 0.0f, 0.0f};  // envios A..D, 0..1
    PadEq eq;           // EQ parametrico de 4 bandas del canal (ver fx.hpp)
    bool solo = false;
    FxType ins[2] = {FxType::Off, FxType::Off};  // tipos de los 2 inserts del pad
};
struct MixerAuxStatus {
    float ret = 0.0f;                  // retorno en dB (-60..+6)
    FxType chain[3] = {FxType::Off, FxType::Off, FxType::Off};
};
struct MixerStatus {
    bool anySolo = false;
    int fxUsed = 0, fxMax = kFxPool;   // slots de efecto ocupados / reserva
    std::array<MixerChStatus, 16> ch{};
    int pgmBank = 0;                   // programa del banco visible
    float pgmVol = 0.0f;               // dB
    FxType pgmIns[2] = {FxType::Off, FxType::Off};
    std::array<MixerAuxStatus, kAux> aux{};
    float masterVol = 0.0f;            // dB (= volumeDb)
    FxType masterChain[4] = {FxType::Off, FxType::Off, FxType::Off, FxType::Off};
    // Destino con foco en la pagina FX (el MK2 y la tablet lo comparten)
    int selChain = kChainAux0, selSlot = 0;
    std::string selLabel;              // "AUX A", "PAD A01", "PGM A", "MASTER"
    float selVol = 0.0f;               // vol / retorno del destino, dB
    std::vector<FxParams> selSlots;    // TODOS los slots de la cadena (tambien los vacios)
    // M8: por cada slot de selSlots, su pagina de parametros activa (1..fxPageCount) y la reduccion de ganancia en dB (>= 0) de
    // un LIMIT o un COMP; y la banda seleccionada del GEQ (0..n-1; la comparten el MK2 y la tablet).
    std::vector<int> selPage;
    std::vector<float> selGr;
    int geqBand = 0;
};

// M8: CPU del Engine y estado de la prueba de estres (statusJson "cpu" y "stress").
struct CpuStatus {
    float load = 0.0f, peak = 0.0f;  // 0..1+ (carga suavizada y pico con retencion de 3 s)
    std::uint32_t overloads = 0;
    std::uint64_t xruns = 0;         // los del dispositivo de audio (setXrunSource); 0 si no hay
    int voiceCap = 32;               // limite de voces vivas (32, 24 o 16)
    std::uint32_t guardEvents = 0;
};
struct StressStatus {
    bool running = false;
    float left = 0.0f;               // segundos que quedan
    bool hasReport = false;          // hay informe de una prueba terminada (los campos de abajo)
    float cpuPeak = 0.0f;
    std::uint32_t overloads = 0;
    std::uint64_t xruns = 0;
    int minVoiceCap = 32;
    std::uint32_t guardEvents = 0;
    int notes = 0;                   // golpes disparados en la ultima prueba (pruebas)
};

// Estado del modo BEAT FX (statusJson "beatfx"). active y pending son ids de efecto (0..16: en la pagina 1 el id es el pad;
// 16 = LOOPER, pad 2 de la pagina 2); -1 = ninguno. held: pila de pads mantenidos, 0..15 = pagina 1 y 16..31 = pagina 2 (pad + 16).
struct BeatFxStatus {
    int active = -1;           // el ultimo efecto pulsado que sigue activo (Engine), -1 = nada
    int pending = -1;          // el ultimo arranque esperando su rejilla
    std::vector<int> activeList;   // M7.2: TODOS los activos (ids de efecto) en el orden de la cadena
    std::vector<int> pendingList;  // M7.2: los pendientes, en el mismo orden
    bool multi = true;             // M7.2: varios efectos a la vez (1 TIEMPO + 3 PROC)
    float ctl = 0.5f;              // M7.2: posicion del strip (0..1) que se aplica al ultimo efecto
    bool ctlTouching = false;      // M7.2: hay un dedo en el strip
    std::vector<int> held;     // pads mantenidos (la pila, el ultimo manda)
    int page = 1;              // pagina que se muestra: la activa (BANK A/B) o, con SHIFT mantenido en el MK2, la otra
    int len = 2;               // longitud del LOOPER: 0..4 = 1/16, 1/8, 1/4, 1/2, BAR
    int quant = 1;             // 0 OFF, 1 1/16, 2 1/8, 3 1/4, 4 BAR
    bool latch = false;
    float wet = 1.0f;          // 0..1
    std::string ctlLabel = "WET";
};

struct GrooveboxStatus {
    // Secuenciador (en vivo)
    Transport transport = Transport::Stopped;
    double bpm = kDefaultTempo;
    int bar = 1, beat = 1, countInBeat = 0;
    int lengthBars = kDefaultLengthBars;
    double loopPos = 0.0;  // posicion normalizada en el loop, 0..1 (barra de progreso)
    float swing = 50.0f;   // 50..75 %
    bool recordArmed = false;
    bool erase = false;          // ERASE mantenido (MK2 o UI)
    bool undoAvailable = false;  // hay algo que deshacer (undoDepth > 0)
    int undoDepth = 0;           // niveles de undo disponibles (0..16)
    int redoDepth = 0;           // niveles de redo disponibles (0..16)
    bool redoAvailable = false;  // redoDepth > 0
    bool quantize = false;
    Grid quantizeGrid = Grid::Q16;
    bool repeat = false;
    Grid repeatGrid = Grid::Q16;
    ClickMode clickMode = ClickMode::Off;
    // Pads
    int bank = 0;  // banco visible 0..7 (A..H)
    bool fullLevel = false;
    bool shift = false;
    int lastPad = -1;       // 0..15 del último golpe (-1 = ninguno), MK2 o anfitrión
    int lastBank = 0;       // banco de ese golpe
    int lastVelocity = 0;   // velocity efectiva (tras FULL LEVEL)
    std::string lastPadName;
    // Audio
    int voices = 0;
    int cpuPercent = 0;  // carga de render suavizada, 0..100
    CpuStatus cpu;       // M8
    StressStatus stress; // M8
    int volumeDb = 0;    // -40..6
    float meterL = 0.0f, meterR = 0.0f;
    bool clip = false;   // CLIP reciente (1 s)
    bool audioOk = true;
    int sampleRate = 48000;
    int bufferFrames = 0;
    double latencyMs = 0.0;
    // Controlador y mensaje temporal del LCD (vacío = ninguno)
    bool controllerConnected = false;
    // M7.1 (reposo): inputSeq = entradas recibidas del MK2 (contador que crece; la tablet lo compara para reiniciar su reposo),
    // idleMs = ms sin entrada del MK2 ni de la tablet (userActivity; 0 sin controlador), saverActive = el LCD muestra el salvapantallas.
    std::uint32_t inputSeq = 0;
    int idleMs = 0;
    bool saverActive = false;
    std::string message;
    // Paginas y pads
    int selectedSlot = 0;                 // slot seleccionado (absoluto 0..127)
    bool baking = false;                  // BAKE / calidad rapida en curso (el trabajador renderiza; message = "BAKING...")
    bool bakeTruncated = false;           // el ultimo BAKE se corto a 5 min ("BAKE: CORTADO A 5 MIN")
    bool unbakeAvailable = false;        // el slot seleccionado tiene respaldo para UNBAKE
    StripMode stripMode = StripMode::Auto;
    bool levels16 = false;
    Levels16Type levels16Type = Levels16Type::Vel;
    int scale = 0;                        // 0..kScaleCount-1 (scaleId), 0 = cromatica
    int root = 0;                         // 0..11 (C..B)
    int oct = 0;                          // -2..+2
    // Etiquetas de los 16 pads ("D3", "E3"...) solo con levels16 y tipo TUNE; si no, vacio.
    std::vector<std::string> levels16Labels;
    // Touch strip FX / THROW (M7 §4b)
    std::string stripTarget;              // "AUX B TIME", "" = sin destino asignado
    bool stripSpring = false;
    int throwAux = 1;                     // 0..3 (A..D)
    BeatFxStatus beatFx;
    int lcdPalette = 0;                  // 0 verde, 1 ambar, 2 azul
    std::array<bool, 16> padMutes{};      // pads silenciados del banco visible
    std::array<bool, kSlots> slotMutes{}; // mutes de los 128 slots (todos los bancos)
    MachineStatus machine;
    SampleEditStatus sampleEdit;
    RecInStatus recIn;
    BrowseStatus browse;
    ProjectStatus project;
    SeqStatus seq;
    MixerStatus mixer;
};

// Datos del sample de un slot (valid = false si esta vacio).
struct SlotSampleInfo {
    bool valid = false;
    std::int64_t frames = 0;
    int sampleRate = 0;
    int channels = 0;
    double seconds = 0.0;
};

class Groovebox {
public:
    explicit Groovebox(GrooveboxOptions opt = {});
    ~Groovebox();  // apaga limpio: para el transporte, corta las notas y suelta el controlador
    Groovebox(const Groovebox&) = delete;
    Groovebox& operator=(const Groovebox&) = delete;

    // --- Audio (el anfitrión abre el dispositivo) ---
    // Con el audio detenido: prepara el Engine (reinicia todo) y reaplica tempo inicial, click en
    // modo "solo al grabar" y la compensación de latencia. Con sampleRate <= 0 usa 48000.
    void prepareAudio(int sampleRate, int maxBlockFrames, double outputLatencyMs);
    void setOutputLatencyMs(double ms);  // seguro con el audio en marcha
    // Latencia de salida (ms) con la que LIVE CHOP retrasa el cabezal al marcar (lo oido, no lo leido); < 0 = sin dato
    // (1 bloque + 10 ms). Seguro desde cualquier hilo; el anfitrion la refresca de vez en cuando.
    void setPreviewLatencyMs(double ms);
    // Hilo de audio: Engine::process(out, frames, nowNs()) + medida de CPU. Sin locks ni reservas.
    void renderAudio(float* outStereo, int frames);
    // false = AUDIO OFF en el LCD y en status(). Por defecto true.
    void setAudioOk(bool ok);

    // --- Kit (tras prepareAudio, o recargar al cambiar la frecuencia) ---
    // Kit sintetizado en los 16 slots del banco (0..7).
    void loadTestKit(int bank = 0);
    // Hasta 16 .wav de `dir` en el banco. Devuelve false si falla la carpeta (errors[0] describe
    // el fallo); si no, errors lleva un mensaje por archivo fallido. `loaded` (opcional) = nº de
    // samples cargados.
    bool loadKitFolder(const std::string& dir, int bank, std::vector<std::string>& errors,
                       int* loaded = nullptr);

    // --- Controlador (el anfitrión abre el transporte y se lo presta; debe sobrevivir al detach) ---
    // Crea el Device, instala el receptor, apaga pads/LEDs, envía el splash y, si startUiThread,
    // arranca el hilo de UI. Con false el anfitrión (o un test) llama a pumpUi(). false si ya hay
    // un controlador o el transporte no está abierto.
    bool attachController(MidiTransport& t, bool startUiThread = true);
    // Para el hilo de UI, apaga pads/LEDs/LCD, quita el receptor. Idempotente. Con deviceGone = true
    // (dispositivo desenchufado) o si el transporte ya no está abierto, se salta la limpieza por MIDI.
    void detachController(bool deviceGone = false);
    // Un paso del bucle de UI (cola de eventos, LEDs, pads, LCD) con el reloj de las opciones.
    // Solo para attachController(t, false); sin controlador solo actualiza el estado.
    void pumpUi();
    // La tablet avisa de un toque: reinicia el reposo (5 min) y quita el salvapantallas del LCD del MK2. Cualquier hilo; barata
    // (la tablet la limita a 1 por segundo).
    void userActivity();

    // Para el transporte y corta las notas (primer paso del apagado; el anfitrión deja pasar
    // ~100 ms antes de parar el audio).
    void silence();

    // --- Acciones desde la UI anfitriona (botones en pantalla) ---
    void play();
    void stop();  // como el botón STOP (un segundo STOP con el transporte parado rebobina)
    void toggleRecord();
    void setBpm(double bpm);
    void setBank(int bank);

    // Golpes y ajustes desde la UI anfitriona (cualquier hilo salvo el de audio; mutex corto, sin
    // bloquear). `slot` es ABSOLUTO (0..127 = banco*16 + pad). hostPadDown sigue el mismo camino que un
    // pad del MK2 (FULL LEVEL, grabacion, repeat, erase, ultimo pad/nombre/velocity en status()).
    void hostPadDown(int slot, int vel);
    void hostPadUp(int slot);
    // Golpe con modificadores explicitos (tune -48..48 st, cutoff 0..255 = 0 el del pad / log 40 Hz..18 kHz,
    // length 0..255 = fraccion del sample). Es para que la tablet aplique ella misma 16 LEVELS (slot =
    // el slot de 16 LEVELS); no reinterpreta el pad con 16 LEVELS. Se graba con los modificadores.
    void hostPadDownMod(int slot, int vel, int tune, int cutoff, int length);
    void hostToggleLevels16();                   // como el boton 16 LEVELS
    bool hostSetLevels16Type(const std::string& id);  // "vel", "tune", "filter", "decay"
    bool hostSetScale(const std::string& id);         // scaleId(); mensaje "SCALE: DORIAN"
    void hostSetRoot(int root);                       // 0..11 (C..B, se normaliza); mensaje "ROOT: D"
    void hostSetOct(int oct);                         // -2..+2 (se recorta); mensaje "OCT: +1"
    // Nombre de la nota del pad k (0..15) de 16 LEVELS TUNE con la escala/raiz/octava actuales ("D3").
    std::string noteName(int k) const;
    void hostPlayFromStart();
    void hostToggleFullLevel();
    // Latch desde la UI; el NOTE REPEAT mantenido del MK2 sigue activandolo (activo si cualquiera lo pide).
    void hostSetNoteRepeat(bool active, Grid g);
    void hostTapTempo();
    void hostSetQuantize(bool on, Grid g);
    void hostSetSwing(float percent);  // 50..75
    void hostSetClickMode(int mode);   // 0 off, 1 rec, 2 on (como SHIFT+TAP)
    void hostUndo();                   // como UNDO: un nivel (hasta 16)
    void hostRedo();                   // como SHIFT+UNDO
    void hostSetErase(bool held);      // como ERASE: true al pulsar, false al soltar
    void hostClearSequence();          // como SHIFT+ERASE (deshacible)
    void hostSetLengthBars(int bars);  // 1/2/4/8, solo parado (en marcha avisa STOP FIRST)

    // --- Varias secuencias, edicion de eventos, song y exportacion (M5-A). Seguras desde cualquier hilo salvo el de
    //     audio; todo va por la cola de comandos del Engine (la edicion actua sobre la secuencia ACTIVA). ---
    void seqSelect(int index);                    // 0..15; parado = ya, en marcha = NEXT al final del loop
    void seqCopy(int src, int dst);               // eventos, longitud y nombre
    void seqClear(int index);
    void seqFork();                               // bifurcar la activa en la siguiente libre ("NO FREE SEQ"); = SHIFT+COPY
    void seqDouble();                             // x2 de longitud y contenido de la activa (un undo lo deshace)
    // Compartir desde otra app: el pad vacio donde caeria (seleccionado, banco actual, demas bancos; -1 = ninguno) y la
    // carga en el, abriendo SAMPLE. Nunca sobrescribe: el destino se vuelve a elegir al terminar de decodificar.
    int freePadSlot() const;
    // Como loadFileToSlot (abre SAMPLE) pero con resultado: devuelve un identificador > 0, -1 (sin biblioteca, id o pad
    // no validos) o -2 (no quedan pads vacios). slot < 0 = un pad vacio, elegido otra vez al terminar de decodificar.
    int loadFileTracked(const std::string& id, const std::string& name, int slot);
    // Resultado de ese identificador: "" mientras no ha terminado, "OK" o el motivo del fallo (se guardan los 16 ultimos).
    std::string loadResult(int ticket) const;
    void seqSetLength(int bars);                  // 1,2,4,8,16,32 de la activa; solo parado ("STOP FIRST")
    void seqSetName(int index, const std::string& name);
    // Eventos de la secuencia activa con fromTick <= tick < toTick (espera al hilo de audio; false si no responde).
    bool seqEvents(int fromTick, int toTick, std::vector<SeqEvent>& out);
    void eventAdd(int slot, int tick, int vel, int durTicks);
    void eventRemove(int slot, int tick);         // +-1 tick
    void eventSetVel(int slot, int tick, int vel);
    void eventMove(int slot, int tick, int newTick);
    void songSetMode(bool on);
    void songSetLoop(bool on);
    void songInsert(int pos, int seq, int reps);
    void songRemove(int pos);
    void songSetCursor(int pos);   // M7.2: mueve el cursor (paso en edicion) del MK2 y de la tablet
    void songMove(int from, int to);  // M7.2: reordena (el paso `from` pasa a `to`; el cursor lo sigue)
    void songUndo();               // M7.2: deshace / rehace las ediciones de la cancion (16 niveles)
    void songRedo();
    void songSet(int pos, int seq, int reps);
    // Renderiza offline en el trabajador: what = "seq" (la secuencia activa x loops, 1..16) o "song" (la lista
    // completa), mas 2 s de cola, a WAV float32 en <projectsDir>/../exports/<proyecto>_<seq|song>_<fecha>.wav.
    void exportWav(const std::string& what, int loops);

    // --- Paginas (la fuente de verdad es Groovebox: el MK2 y la tablet llegan al mismo estado) ---
    void setMode(Mode m);
    bool setModeById(const std::string& id);
    void focusField(int index);                              // solo campos editables
    void adjustField(int index, int delta, bool fine);       // tambien enfoca ese campo
    void fieldDefault(int index);                            // valor por defecto (tambien enfoca)
    void pressEnter();                                       // "enter" del campo con foco
    void toggleSlotMute(int slot);                           // slot absoluto

    // --- BEAT FX (M7 §4; la tablet y el MK2 comparten la misma logica; cualquier hilo salvo el de audio) ---
    // beatFxPad: pulsar / soltar el pad 0..15 como en el modo BEAT FX del MK2 (pila de mantenidos o latch).
    void beatFxPad(int pad, bool down);
    void beatFxPad2(int pad, bool down);                     // pagina 2 (pad 0 OFF, pad 1 LOOPER, el resto vacio)
    void beatFxSetPage(int page);                            // M7.2: pagina activa 1 | 2 (los botones de banco A / B); se guarda en el proyecto
    void beatFxSetMulti(bool on);                            // M7.2: varios efectos a la vez (por defecto ON); cambiarlo suelta todo
    void beatFxSetLen(int index);                            // longitud del LOOPER 0..4 (1/16, 1/8, 1/4, 1/2, BAR)
    void beatFxSetQuant(int index);                          // 0 OFF, 1 1/16, 2 1/8, 3 1/4, 4 BAR
    void beatFxSetLatch(bool on);                            // cambiar de modo suelta el efecto
    void beatFxSetWet(float wet);                            // 0..1
    // Strip de la tablet: siempre a ctl del Engine y, con un efecto cuyo strip es el wet, tambien al wet.
    void beatFxSetCtl(float x, bool touching);

    // --- Probador de LEDs de los botones de banco (DIAG) ---
    // Mientras esta activo, BANK_AE..BANK_DH muestran `value` (0..127); con staircase, el boton i muestra value + i. clearLedProbe
    // devuelve los LEDs de banco normales. La tablet lo apaga al salir de DIAG.
    // `target` = nota (Button) de un unico boton a probar en lugar de los bancos; -1 = los bancos (comportamiento de siempre).
    // Con un boton suelto, `staircase` no aplica y los bancos siguen con su logica normal.
    void setLedProbe(int value, bool staircase = false, int target = -1);
    void clearLedProbe();

    // --- LEDs de reposo ---
    // true (por defecto, TENUE): cada boton con funcion en el contexto actual queda en nivel 1 (tenue) y pasa a 2 al pulsarlo o
    // estar activo. false (APAGADO): el nivel tenue es 0 (comportamiento antiguo: solo se ilumina lo activo).
    void setIdleLedsDim(bool dim);
    bool idleLedsDim() const;

    // --- Touch strip asignable y THROW (M7 §4b) ---
    void setStripSpring(bool on);
    void setThrowAux(int aux);                               // 0..3

    // --- Proyecto nuevo en blanco (M7 §6) ---
    // Vacia todo (pads, secuencias, song, mixer, mutes, BEAT FX), pone un nombre libre PROJ_00N, sin cambios pendientes y
    // con el undo vacio, y autoguarda enseguida. Asincrono (trabajador): esperar con waitIdle(). No pide confirmacion.
    void newProject();
    // Como SHIFT + MODE + pad 1 del MK2: con cambios sin guardar pide "NEW: DISCARD CHANGES? JOG=OK" (el jog confirma);
    // sin cambios lo hace directamente.
    void askNewProject();
    // Primer arranque: no hay ningun proyecto ni autoguardado en disco (o no hay biblioteca). Solo entonces el anfitrion carga
    // el kit de prueba (tras un restoreAutosave() que devolvio false). Lee el disco en el hilo que llama.
    bool isFirstRun() const;

    // --- Mezclador y FX (M6.1-B; paginas MIXER y FX; cualquier hilo salvo el de audio) ---
    // Los cambios de pad van por el mismo camino que PROGRAM (proyecto, dirty y autosave se comportan igual).
    // Cadenas: pad 0..127, programa 128..135, AUX 136..139, MASTER 140 (fx.hpp: kChain*).
    void mixSetVol(int slot, float db);                      // -60..+6
    void mixSetPan(int slot, float pan);                     // -1..1
    void mixSetSend(int slot, int aux, float amount);        // aux 0..3 = A..D; 0..1
    // EQ parametrico del canal. band 0..3: param 0 TYPE (EqType), 1 FREQ Hz (20..20000), 2 GAIN dB (+-18), 3 Q (0,3..10), 4 ON (>= 0,5).
    // band -1: param 4 = EQ del canal ON / bypass, param 5 = valores por defecto (value ignorado).
    void mixSetEq(int slot, int band, int param, float value);
    void mixSetSolo(int slot, bool on);                      // el solo no se guarda en el proyecto
    void pgmSetVol(int bank, float db);                      // vol del programa (banco), -60..+6
    // fxSetType carga fxDefaults(type) (conserva el mix si el slot no estaba en OFF). Devuelve false (y avisa "FX FULL
    // 24/24") si la reserva esta llena o la direccion no vale; no cambia nada.
    bool fxSetType(int chain, int slot, FxType type);
    bool fxSetTypeById(int chain, int slot, const std::string& id);  // "off" .. "vinyl"
    // M8: index 0..31 = p (hasta fxParamCount del tipo), 32 (= kFxParams) = mix; value 0..1.
    void fxSetParam(int chain, int slot, int index, float value);
    // M8: pagina de parametros (1..fxPageCount) del efecto del slot; con un tipo de una sola pagina no hace nada.
    void fxSetPage(int chain, int slot, int page);
    // M8: banda seleccionada del GEQ (0..n-1, se recorta); el foco de la pagina FX del MK2 pasa a la banda (si el destino es un GEQ).
    void geqSelectBand(int band);
    // M8: prueba de estres de `seconds` s (1..60; 0 o menos la cancela): dispara los 16 pads del banco visible a 1/16 con vel 100 sin
    // grabar. El informe queda en status().stress. La avanza el trabajador (o pumpUi()).
    void stressTest(int seconds);
    // M8: el anfitrion presta la lectura de los xruns del audio (AudioDevice::xruns). Se llama desde el hilo de estado y el de
    // control, asi que debe ser segura entre hilos. Vacia = 0.
    void setXrunSource(std::function<std::uint64_t()> fn);
    void fxSwap(int chain, int a, int b);                    // reordena dos slots de la cadena
    void fxSetReturn(int aux, float db);                     // 0..3 = retorno del AUX (-60..+6); 4 = vol master (-40..+6)
    void fxSelect(int chain, int slot);                      // destino con foco en la pagina FX (sincroniza MK2 y tablet)
    // 30 valores: 16 pads del banco, AUX A..D L/R (8), PGM del banco L/R (2), MASTER L/R (2), cpu (0..1), fxUsed.
    void mixerMeters(int bank, float* out30) const;
    void setLcdPalette(int palette);                         // 0 verde, 1 ambar, 2 azul
    void selectSlot(int slot);                               // selecciona sin sonar
    PageView page() const;

    // --- Info de samples (seguro desde cualquier hilo; los picos se calculan fuera del audio) ---
    std::string slotName(int slot) const;  // "" si esta vacio
    SlotSampleInfo slotInfo(int slot) const;
    // El Sample del slot (nullptr si esta vacio). Los pads de un troceo en modo PADS devuelven el MISMO puntero.
    std::shared_ptr<const Sample> slotSample(int slot) const;
    // Pico absoluto por bloque (0..1; estereo = media de canales). false si el slot esta vacio.
    bool slotPeaks(int slot, int buckets, std::vector<float>& out) const;
    // Pico absoluto 0..1 por bloque del rango [fromFrame, toFrame) del sample (se recorta al sample; estereo = media).
    // false (out vacio) si el slot esta vacio o el rango es nulo. buckets se limita a 8192.
    bool slotPeaksRange(int slot, std::int64_t fromFrame, std::int64_t toFrame, int buckets, std::vector<float>& out) const;
    // Disparos acumulados del slot (secuencia, repeat, pads); la UI destella al cambiar.
    std::uint32_t triggerCount(int slot) const;
    // Pone `sample` en el slot absoluto (como si se hubiera cargado del browser: conserva los PadParams salvo
    // start/end, lo selecciona y lo guarda en el proyecto). Ocupa el hueco ya (no es asincrono). false si el slot es
    // invalido, `sample` es nulo/vacio o la cola del Sampler esta llena. Pensado para tests y para el anfitrion.
    bool loadSampleToSlot(int slot, std::shared_ptr<const Sample> sample, const std::string& name);

    // --- Edicion y troceo de samples (pagina SAMPLE; el MK2 y la tablet comparten el mismo estado) ---
    // Operan sobre el sample del pad SELECCIONADO (selectSlot). Cualquier hilo salvo el de audio; el analisis de
    // transitorios, las copias de audio y apply/crop corren en el hilo trabajador (isBusy()/waitIdle()). Con el pad
    // vacio no hacen nada. Los frames se recortan a su rango. Editar los cortes a mano (sliceAdd/Remove/Move/Clear)
    // pasa el troceo a "manual"; el primer corte es siempre start y no se puede quitar.
    void sampleSetStart(std::int64_t frame);
    void sampleSetEnd(std::int64_t frame);
    void sliceAdd(std::int64_t frame);
    void sliceRemove(int index);
    void sliceMove(int index, std::int64_t frame);
    void sliceClear();                       // deja solo el corte de start (modo manual)
    // mode: "equal" | "trans" | "bpm" | "manual" | "live" | "trim" (false si no existe). count 2..64, sens 0..100, bars 1..16.
    bool sampleChop(const std::string& mode, int count, float sens, int bars);
    void sampleSelectSlice(int index);       // tambien mueve el cursor al inicio del slice
    void sampleSetCursor(std::int64_t frame);
    // Asigna los slices a pads desde `destSlot` (absoluto; < 0 = el de status().sampleEdit.dest) en modo "pads" (todos
    // al MISMO Sample con sampleStart/sampleEnd) o "new" (cada slice como sample propio recortado), con UNA entrada de
    // deshacer (campo `undo`). Sin confirmacion. false si el modo no existe.
    bool sampleApply(int destSlot, const std::string& mode);
    void sampleCrop();                       // recorte destructivo a start..end con respaldo de un nivel (campo `undo`)
    // Audicion por el canal de preescucha del Engine (no se graba ni usa slots): index >= 0 = ese slice (y lo
    // selecciona), -1 = la region completa, -2 = parar.
    void sampleAudition(int index);
    // LIVE CHOP (chop "live"; ver sampleChop): la preescucha de start..end por el canal de preescucha (no el transporte).
    //   sampleLiveToggle: lanza / para esa preescucha (PLAY / STOP del MK2).
    //   sampleLiveHit: con la preescucha sonando pone un marcador en el cabezal asignado al pad 0..15 del banco (-1 = el
    //                  primer pad sin marcador; si ya tenia, lo mueve); parada, audiciona la region del pad.
    //   sampleLiveUndo: quita el ultimo marcador colocado (false si no hay).
    //   sampleSetSnap: ajuste de cada golpe al transitorio / cruce por cero (por defecto si).
    void sampleLiveToggle();
    void sampleLiveHit(int pad);
    bool sampleLiveUndo();
    void sampleSetSnap(bool on);
    //   sampleSetThru: campo `pads` (MANUAL / LIVE): true = THRU (un pad con la preescucha parada la lanza desde su
    //                  region y sigue hasta end, como MPC), false = SLICE (solo suena su region).
    //   sampleAuditionSlice: como sampleAudition(index) pero SIEMPRE solo esa region (no lanza el play-through).
    void sampleSetThru(bool on);
    //   sampleSetChoke: campo `choke` (apply): true = los pads que reciben los cortes comparten un grupo de choke libre
    //                   (o el del pad de origen) y van en MONO, asi un trozo corta al anterior; false = POLY sin choke.
    void sampleSetChoke(bool on);
    //   sampleSetLink: campo `link` (solo en TRIM): true (por defecto) = mover start / end del pad mueve tambien el borde
    //                  adyacente de los pads vecinos que comparten su Sample (end de este == start del vecino, +-1 frame).
    //                  sampleChop("trim", ...) entra en TRIM (solo si el pad es un corte; si no se ignora).
    void sampleSetLink(bool on);
    void sampleAuditionSlice(int index);

    // --- STRETCH por pad (slot absoluto) ---
    //   padSetStretch: "off" | "tape" | "beats" | "smooth" (false si no existe). Al activarlo, el largo arranca en el mas
    //                  cercano a la duracion natural de la region al tempo actual.
    //   padSetStretchBars: 0.25, 0.5, 1, 2, 3, 4, 6, 8 o 16 compases (se ajusta al mas cercano).
    //   stretchRenderCount: renders BEATS / SMOOTH completados (pruebas).
    bool padSetStretch(int slot, const std::string& mode);
    bool padSetStretchBars(int slot, float bars);
    std::uint32_t stretchRenderCount() const;

    // --- Biblioteca, browser y proyectos (pagina BROWSE) ---
    // Todo es asincrono: las llamadas encolan trabajo para el hilo trabajador y vuelven. El resultado se lee en
    // status().browse / status().project / status().message; isBusy() dice si queda trabajo y waitIdle() espera.
    // Seguros desde cualquier hilo salvo el de audio. Sin biblioteca, los metodos browse*/saveProject/loadProject
    // no hacen nada. La preescucha solo suena con la pagina BROWSE activa.
    // `lib` se usa solo desde el trabajador (roots() y projectsDir() se llaman una vez aqui); nullptr la quita.
    void setMediaLibrary(std::shared_ptr<MediaLibrary> lib);
    // Nombres de las raices: las de la biblioteca mas "PROYECTOS" (ultima) si hay carpeta de proyectos.
    std::vector<std::string> browseRoots() const;
    bool browseSetRoot(int index);          // cambia de raiz (relista); false si el indice no existe
    // `index` = posicion en la lista FILTRADA (status().browse.offset + i). Carpeta: entra. Audio: lo carga en
    // el pad seleccionado (selectedSlot). Proyecto: lo carga (sin confirmacion: la confirmacion es del MK2).
    bool browseOpen(int index);
    void browseUp();                        // carpeta padre (en una raiz no hace nada)
    bool browseSelect(int index);           // mueve la seleccion y dispara la preescucha (150 ms de espera)
    // Carga la entrada de audio `index` en el slot absoluto `slot` (0..127), lo selecciona y no lo hace sonar.
    bool browseLoadToSlot(int index, int slot);
    // Carga un archivo por su id de biblioteca (p. ej. un WAV recien extraido de un video) en el slot absoluto
    // `slot` (0..127), lo selecciona y no lo hace sonar. Con `openSample`, al terminar bien pasa a la pagina SAMPLE
    // con ese pad. false si no hay biblioteca, el id esta vacio o el slot no existe (la carga en si es asincrona).
    bool loadFileToSlot(const std::string& id, const std::string& name, int slot, bool openSample);
    void browseSetFilter(const std::string& text);  // filtra por nombre (sin distinguir mayusculas)
    void browsePreviewEnabled(bool on);
    // Guarda el proyecto en projectsDir()/<nombre>. Nombre vacio = el actual o PROJ_001, PROJ_002... Devuelve el
    // nombre que se usara ("" si no hay biblioteca). El aviso "SAVED" o el error llegan por status().message.
    std::string saveProject(const std::string& name);
    bool loadProject(const std::string& id);        // id de listProjects(); para el transporte y aplica todo junto
    std::vector<ProjectInfo> listProjects() const;  // lee el disco en el hilo que llama: no usar en el callback MIDI
    std::string currentProjectName() const;
    int lcdSeqHeadPx() const;              // SEQ EDIT: columna 0..127 de la linea de reproduccion del LCD del MK2 (-1 = sin linea); para pruebas
    std::string browseFooter() const;      // pie del LCD del MK2 en BROWSE ("2.53s 44k ST >A06", "PROJ", "DIR")
    bool isBusy() const;                    // el trabajador tiene trabajo en cola o en curso
    bool waitIdle(int timeoutMs = 10000);   // espera a !isBusy() (pruebas); false si vence el tiempo
    // Autosave: cada 60 s (reloj de las opciones) si hay cambios y el transporte esta parado, en
    // projectsDir()/_autosave. flushAutosave() guarda ahora si hay cambios y espera; tambien se llama al
    // detachController() y al destruir. restoreAutosave() carga _autosave si existe ("SESION RESTAURADA").
    void flushAutosave();
    bool restoreAutosave();

    // --- REC IN (pagina "recin"; el MK2 y la tablet comparten el mismo estado) ---
    // El anfitrion presta la entrada de audio (debe sobrevivir al Groovebox) y la lista de dispositivos; la entrada solo
    // se abre mientras la pagina REC IN esta abierta con fuente INPUT o hay una toma en curso, y se cierra despues.
    // Los campos (src, dev, gain, ch, mode, thresh, len, cin, mon, monvol, dest, trim, norm, rec, undo) se editan con
    // adjustField/pressEnter. Seguras desde cualquier hilo salvo el de audio y el callback de captura.
    void setAudioInput(std::shared_ptr<audio::AudioInput> input);
    void setInputDevices(std::vector<InputDevice> devices);  // id 0 = por defecto; vacia = solo "por defecto"
    void setRecPermission(bool granted);                    // sin permiso, armar INPUT da "SIN PERMISO DE MICROFONO"
    void recArm();     // como REC en la pagina: arma/empieza (idle), cancela (armed) o para y guarda (recording)
    void recStop();    // para y guarda la toma en curso (armada = cancela)
    void recCancel();  // cancela sin guardar
    void recFail(const std::string& message);  // el anfitrion no pudo dar soporte a la toma: la cancela con este error
    bool recInputActive() const;               // hay una toma con fuente INPUT armada o grabando (el servicio sube el tipo microphone)
    // Onda 0..1 de lo grabado hasta ahora (o de la ultima toma terminada) en `buckets`; false si no hay toma.
    bool recPeaks(int buckets, std::vector<float>& out) const;
    // Pruebas: espera a que el grabador haya vaciado los anillos de captura y atendido los comandos pendientes.
    bool recWaitIdle(int timeoutMs = 5000);

    GrooveboxStatus status() const;  // copia; solo locks cortos
    Engine& engine();

private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

}  // namespace mk2::app
