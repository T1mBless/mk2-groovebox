// Groovebox: lógica de mk2play (ver include/mk2/app/groovebox.hpp para el modelo de hilos).
#include "mk2/app/groovebox.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <limits>
#include <cmath>
#include <cstdlib>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <ctime>
#include <functional>
#include <mutex>
#include <thread>

#include "mk2/app/lcd_c.hpp"
#include "mk2/app/mk2play_ui.hpp"
#include "mk2/device.hpp"
#include "mk2/engine/bake.hpp"
#include "mk2/engine/kit_loader.hpp"
#include "mk2/engine/sample_edit.hpp"
#include "mk2/engine/sampler.hpp"
#include "mk2/engine/test_kit.hpp"
#include "mk2/framebuffer.hpp"
#include "mk2/protocol.hpp"
#include "project_io.hpp"
#include "sample_recorder.hpp"

namespace mk2::app {

std::int64_t nowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

const char* controlsHelp() {
    return "Controles (MK2, canal 1):\n"
           "  Pads            golpes (con grabacion, note repeat y erase); presion = velocity del repeat\n"
           "  MODE (mantenido) + pad  cambia de pagina (1 MAIN .. 9 MIXER .. 13 MACH, 14 FX, 15 BEAT FX, 16 AJUSTES); el LCD muestra el mapa\n"
           "  SHIFT + MODE + pad 1  proyecto nuevo en blanco (con cambios sin guardar pide confirmacion con el jog)\n"
           "  MAIN / BROWSE / PROGRAM SELECT  van a su pagina; PAD MUTE alterna el modo mute\n"
           "  BROWSE          jog = mueve (SHIFT o jog pulsado +-8); pulsar jog (al soltar) = entra / carga en el pad / pide LOAD? (2a pulsacion\n"
           "                  carga el proyecto); SHIFT + pulsar jog = preescucha on/off; < > = carpeta padre / entra;\n"
           "                  PLUS / MINUS = cambia de raiz; golpear un pad = carga el archivo en ESE pad;\n"
           "                  SHIFT + BROWSE = guardar proyecto (jog = OK, cualquier otra tecla cancela)\n"
           "  < >  (NUDGE)    mueven el foco entre los campos de la pagina\n"
           "  Jog             ajusta el campo con foco; SHIFT + jog = fino; jog pulsado + girar = paso grueso;\n"
           "                  pulsar jog (al soltar, si no se giro) = enter; SHIFT + pulsar = valor por defecto;\n"
           "                  girar rapido (>6 pasos en 100 ms) = x4 en campos numericos; TAP + jog = BPM +-1\n"
           "  PLUS / MINUS    +-1 paso en el campo con foco (Loop solo con el transporte parado)\n"
           "  SAMPLE START/END  pagina PROGRAM con el foco en Start / End\n"
           "  REC IN          (MODE+pad 3) REC = armar/empezar/parar y guardar la toma de audio; STOP = cancelar;\n"
           "                  pulsar el jog en el campo rec = REC; con la toma lista (DONE), pulsar el jog abre SAMPLE\n"
           "  TUNE (mantenido) + jog o strip  afina el pad seleccionado\n"
           "  COPY (mantenido) + pad A + pad B  copia el pad A (sample y parametros) al B\n"
           "  ERASE (mantenido) + pad  parado: borra todos los eventos del pad; en marcha: al pasar el cabezal\n"
           "  16 LEVELS       los 16 pads tocan el ultimo pad variando VEL / TUNE / FILTER / DECAY;\n"
           "                  SHIFT + 16 LEVELS recorre el tipo\n"
           "  LOCATE / << / >>  al inicio / un compas atras / un compas adelante\n"
           "  Boton del strip recorre AUTO -> TUNE -> VOL -> FILTER -> PITCH -> FX -> THROW (que controla el strip);\n"
           "                  en FX, SHIFT + tocar el strip en MIXER / FX asigna el campo con foco\n"
           "  BANK A-E/B-F/C-G/D-H  banco A-D; con SHIFT, E-H\n"
           "  FULL LEVEL      velocity fija 127\n"
           "  PLAY / PLAY START / STOP / RECORD / OVERDUB  transporte (como siempre)\n"
           "  UNDO            deshace (hasta 16 niveles); SHIFT + UNDO = rehace; SHIFT + ERASE = borra la secuencia\n"
           "  SEQ/STEP/NEXT SEQ/SONG  (MODE + pad 6 / 7 / 12 / 8) secuencias, pasos (pads = pasos, SHIFT + pad = acento,\n"
           "                  < > = pagina, SHIFT + < > = foco), cola de secuencias con los pads y song; el jog en `seq` cambia de secuencia\n"
           "  TAP TEMPO       marca el tempo; SHIFT + TAP = click Off -> Rec -> On\n"
           "  QUANTIZE        activa/desactiva el quantize de grabacion\n"
           "  NOTE REPEAT     mantenido = repeat; SHIFT + NOTE REPEAT = fijo/libre\n"
           "  Touch strip     con QUANTIZE o NOTE REPEAT mantenido elige el grid (1/4 .. 1/32T)\n";
}

const char* modeId(Mode m) {
    static const char* const n[kModeCount] = {"main",  "sample", "recin",     "browse",   "program", "seq",     "step",
                                              "song",  "mixer",  "padmute", "trackmute", "nextseq", "settings", "machine", "fx", "beatfx"};
    const int i = static_cast<int>(m);
    return i >= 0 && i < kModeCount ? n[i] : "main";
}
const char* modeTitle(Mode m) {
    static const char* const n[kModeCount] = {"MAIN", "SAMPLE", "REC IN",   "BROWSE",     "PROGRAM",  "SEQ EDIT", "STEP SEQ",
                                              "SONG", "MIXER",  "PAD MUTE", "TRACK MUTE", "NEXT SEQ", "SETTINGS", "MACHINE", "FX", "BEAT FX"};
    const int i = static_cast<int>(m);
    return i >= 0 && i < kModeCount ? n[i] : "MAIN";
}
bool modeFromId(const std::string& id, Mode& out) {
    for (int i = 0; i < kModeCount; ++i)
        if (id == modeId(static_cast<Mode>(i))) {
            out = static_cast<Mode>(i);
            return true;
        }
    return false;
}
const char* stripModeId(StripMode m) {
    switch (m) {
        case StripMode::Tune: return "tune";
        case StripMode::Vol: return "vol";
        case StripMode::Focus: return "focus";
        case StripMode::Filter: return "filter";
        case StripMode::Pitch: return "pitch";
        case StripMode::Fx: return "fx";
        case StripMode::Throw: return "throw";
        case StripMode::Auto: return "auto";
    }
    return "tune";
}

int beatFxFamily(int pad) {
    static const int fam[16] = {0, 1, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 4, 5, 6, 7};
    return pad >= 0 && pad < 16 ? fam[pad] : 0;
}
int beatFxFamily2(int pad) {
    // OFF, LOOPER (8), PSTUT+/- (11 PITCH), TALKBOX/FLANGER/PHASER/AUTOPAN (9 MOD), RISER/DOWNLFT (10 BUILD), BACKSPN (2 TIEMPO),
    // STGATE (3 GATE), OCT UP (11), RINGMOD (9), FREEZE (6 ECHO), BEATRL (1 REPEAT)
    static const int fam[16] = {0, 8, 11, 11, 9, 9, 9, 9, 10, 10, 2, 3, 11, 9, 6, 1};
    return pad >= 0 && pad < 16 ? fam[pad] : 0;
}
const char* beatFxCtlLabel(int pad) { return beatFxCtlLabelId(pad >= 0 && pad < 16 ? pad : 0); }
const char* beatFxCtlLabelId(int effectId) {
    switch (effectId >= 0 && effectId < kBeatFxCount ? static_cast<BeatFxId>(effectId) : BeatFxId::Off) {
        case BeatFxId::Looper: return "SPEED";
        case BeatFxId::PStutUp: case BeatFxId::PStutDn: case BeatFxId::AutoPan: return "GRID";
        case BeatFxId::Talkbox: return "VOWEL";
        case BeatFxId::Flanger: return "FEEDBACK";
        case BeatFxId::Phaser: return "DEPTH";
        case BeatFxId::Riser: case BeatFxId::DownLift: case BeatFxId::BackSpin: case BeatFxId::BeatRoll: return "DURATION";
        case BeatFxId::StGate: return "PATTERN";
        case BeatFxId::OctUp: return "INTERVAL";
        case BeatFxId::RingMod: return "FREQ";
        case BeatFxId::Freeze: return "GRAIN";
        case BeatFxId::TapeStop: return "DURATION";
        case BeatFxId::Scratch: return "POSITION";
        case BeatFxId::Gate8:
        case BeatFxId::Gate16: return "DEPTH";
        case BeatFxId::DjFilter: return "CUTOFF";
        case BeatFxId::EchoOut: return "FEEDBACK";
        case BeatFxId::Crush: return "AMOUNT";
        default: return "WET";
    }
}
int beatFxQuantTicks(int q) {
    switch (q) {
        case 1: return static_cast<int>(kPpq / 4);   // 1/16
        case 2: return static_cast<int>(kPpq / 2);   // 1/8
        case 3: return static_cast<int>(kPpq);       // 1/4
        case 4: return static_cast<int>(kTicksPerBar);
        default: return 0;
    }
}
const char* beatFxQuantName(int q) {
    static const char* const n[5] = {"OFF", "1/16", "1/8", "1/4", "BAR"};
    return n[q >= 0 && q < 5 ? q : 0];
}
const char* levels16TypeId(Levels16Type t) {
    switch (t) {
        case Levels16Type::Vel: return "vel";
        case Levels16Type::Tune: return "tune";
        case Levels16Type::Filter: return "filter";
        case Levels16Type::Decay: return "decay";
    }
    return "vel";
}
bool levels16TypeFromId(const std::string& id, Levels16Type& out) {
    for (int i = 0; i < 4; ++i)
        if (id == levels16TypeId(static_cast<Levels16Type>(i))) {
            out = static_cast<Levels16Type>(i);
            return true;
        }
    return false;
}

namespace {
struct ScaleDef {
    const char* id;
    const char* name;
    const char* abbr;
    int n;
    int iv[12];
};
const ScaleDef kScales[kScaleCount] = {
    {"chromatic", "CHROMATIC", "CHR", 12, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11}},
    {"major", "MAJOR", "MAJ", 7, {0, 2, 4, 5, 7, 9, 11}},
    {"minor", "MINOR", "MIN", 7, {0, 2, 3, 5, 7, 8, 10}},
    {"harmonic_minor", "HARM MIN", "HARM", 7, {0, 2, 3, 5, 7, 8, 11}},
    {"melodic_minor", "MEL MIN", "MELM", 7, {0, 2, 3, 5, 7, 9, 11}},
    {"dorian", "DORIAN", "DORI", 7, {0, 2, 3, 5, 7, 9, 10}},
    {"phrygian", "PHRYGIAN", "PHRY", 7, {0, 1, 3, 5, 7, 8, 10}},
    {"lydian", "LYDIAN", "LYDI", 7, {0, 2, 4, 6, 7, 9, 11}},
    {"mixolydian", "MIXOLYD", "MIXO", 7, {0, 2, 4, 5, 7, 9, 10}},
    {"locrian", "LOCRIAN", "LOCR", 7, {0, 1, 3, 5, 6, 8, 10}},
    {"penta_major", "PENTA MAJ", "PMAJ", 5, {0, 2, 4, 7, 9}},
    {"penta_minor", "PENTA MIN", "PMIN", 5, {0, 3, 5, 7, 10}},
    {"blues", "BLUES", "BLUE", 6, {0, 3, 5, 6, 7, 10}},
    {"hirajoshi", "HIRAJOSHI", "HIRA", 5, {0, 2, 3, 7, 8}},
    {"whole_tone", "WHOLE TONE", "WHOL", 6, {0, 2, 4, 6, 8, 10}},
};
const ScaleDef& scaleDef(int s) { return kScales[std::min(std::max(s, 0), kScaleCount - 1)]; }
}  // namespace

const char* scaleId(int scale) { return scaleDef(scale).id; }
const char* scaleName(int scale) { return scaleDef(scale).name; }
const char* scaleAbbr(int scale) { return scaleDef(scale).abbr; }
bool scaleFromId(const std::string& id, int& out) {
    for (int i = 0; i < kScaleCount; ++i)
        if (id == kScales[i].id) {
            out = i;
            return true;
        }
    return false;
}
int scaleLength(int scale) { return scaleDef(scale).n; }
int scaleOffset(int scale, int degree) {
    const ScaleDef& d = scaleDef(scale);
    const int g = std::max(degree, 0);
    return 12 * (g / d.n) + d.iv[g % d.n];
}
int scaleTune(int scale, int root, int oct, int k) {
    const int t = std::min(std::max(root, 0), 11) + 12 * std::min(std::max(oct, -2), 2) + scaleOffset(scale, k);
    return std::min(std::max(t, -kMaxHitTune), kMaxHitTune);
}
const char* rootName(int root) {
    static const char* const n[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    return n[std::min(std::max(root, 0), 11)];
}
std::string noteLabel(int tune) {
    const int pc = ((tune % 12) + 12) % 12;
    const int octave = 3 + (tune - pc) / 12;
    return std::string(rootName(pc)) + std::to_string(octave);
}

namespace {

constexpr std::int64_t kMs = 1000000LL;
constexpr std::int64_t kSec = 1000000000LL;
constexpr int kFlashMs = 120;
constexpr int kMsgMs = 1500;

// --- Colores ---
Rgb mkRgb(int r, int g, int b) {
    auto c = [](int v) { return static_cast<std::uint8_t>(std::min(std::max(v, 0), 127)); };
    return {c(r), c(g), c(b)};
}

Rgb scaled(Rgb c, float k) {
    return mkRgb(static_cast<int>(std::lround(c.r * k)), static_cast<int>(std::lround(c.g * k)),
                 static_cast<int>(std::lround(c.b * k)));
}

Rgb hueColor(int index, int count) {  // HSV con S=1, V=1 -> 0..127
    const float h = 6.0f * static_cast<float>(index) / static_cast<float>(count);
    const int i = static_cast<int>(h);
    const float f = h - static_cast<float>(i);
    const float q = 1.0f - f;
    float r = 0, g = 0, b = 0;
    switch (i % 6) {
        case 0: r = 1; g = f; break;
        case 1: r = q; g = 1; break;
        case 2: g = 1; b = f; break;
        case 3: g = q; b = 1; break;
        case 4: r = f; b = 1; break;
        default: r = 1; b = q; break;
    }
    return mkRgb(static_cast<int>(r * 127), static_cast<int>(g * 127), static_cast<int>(b * 127));
}

Rgb testKitHue(int i) {
    if (i <= 3) return mkRgb(127, 40, 0);                                   // kick/snare/clap/rim
    if (i == 4 || i == 5 || i == 10 || i == 11) return mkRgb(127, 110, 0);  // hats/shaker/crash
    if (i <= 8) return mkRgb(0, 127, 30);                                   // toms
    if (i == 9) return mkRgb(0, 110, 127);                                  // cowbell
    return mkRgb(60, 30, 127);                                              // bajos
}

bool sameRgb(const Rgb& a, const Rgb& b) { return a.r == b.r && a.g == b.g && a.b == b.b; }

int stripToLed(float semis) {
    return std::min(std::max(static_cast<int>(std::lround((semis + 12.0f) / 24.0f * 8.0f)), 0), 8);
}

float stripToSemis(int pos14) {
    const float x = static_cast<float>(pos14) / static_cast<float>(kStripMax) * 2.0f - 1.0f;
    const float s = std::min(std::max(x * 12.0f, -12.0f), 12.0f);
    return std::fabs(s) < 0.3f ? 0.0f : s;
}

// Corte del strip en modo FILTER: 40 Hz .. 18 kHz, logaritmico (x 0..1).
double stripToCutoffHz(double x) { return 40.0 * std::pow(450.0, std::min(std::max(x, 0.0), 1.0)); }

std::string cutText(double hz) {
    char b[24];
    if (hz >= 1000.0) std::snprintf(b, sizeof b, "%.1fk", hz / 1000.0);
    else std::snprintf(b, sizeof b, "%ld", std::lround(hz / 10.0) * 10L);
    return b;
}

const char* lv16Abbr(Levels16Type t) {
    switch (t) {
        case Levels16Type::Vel: return "VEL";
        case Levels16Type::Tune: return "TUNE";
        case Levels16Type::Filter: return "FILT";
        case Levels16Type::Decay: return "DECAY";
    }
    return "VEL";
}

// Posición del strip (0..16383) -> uno de los 8 grids, en el orden de los LEDs.
Grid stripToGrid(int pos14) {
    const int z = std::min(std::max(pos14, 0), kStripMax) * kGridCount / (kStripMax + 1);
    return static_cast<Grid>(std::min(z, kGridCount - 1));
}

int nextBars(int cur, int dir) {
    static const int v[6] = {1, 2, 4, 8, 16, 32};
    int i = 0;
    for (int k = 0; k < 6; ++k)
        if (v[k] == cur) i = k;
    return v[std::min(std::max(i + dir, 0), 5)];
}

std::string slotLabel(int slot) {
    char b[8];
    std::snprintf(b, sizeof b, "%c%02d", 'A' + std::min(std::max(slot / kPadsPerBank, 0), 7), slot % kPadsPerBank + 1);
    return b;
}

std::string fmt(const char* f, double v) {
    char b[48];
    std::snprintf(b, sizeof b, f, v);
    return b;
}

// Granularidad del ajuste con el jog: normal, fina (SHIFT) o gruesa (jog pulsado mientras se gira).
enum class Gran { Normal, Fine, Coarse };
// Enumeraciones y listas: el paso grueso salta 4 opciones (en listas cortas llega al extremo).
inline int enumStep(int d, Gran g) { return g == Gran::Coarse ? d * 4 : d; }
// Elige el paso segun la granularidad (normal, fino, grueso).
template <class T>
inline T pick(Gran g, T normal, T fine, T coarse) { return g == Gran::Fine ? fine : (g == Gran::Coarse ? coarse : normal); }

// Aceleracion del jog: mas de kJogAccelSteps pasos en kJogAccelWindowNs multiplican x kJogAccelMul el paso NORMAL
// de los campos numericos continuos (no en enumeraciones ni en la navegacion del browser).
constexpr int kJogAccelSteps = 6;
constexpr std::int64_t kJogAccelWindowNs = 100000000LL;  // 100 ms
constexpr int kJogAccelMul = 4;

// Campo de una pagina (vive solo mientras se construye la lista; las funciones capturan `this`).
struct Field {
    std::string id, label, value;
    bool editable = true;
    std::function<void(int, Gran)> adjust;  // delta, granularidad
    std::function<void()> setDefault;
    std::function<void()> enter;
    std::function<void(double)> norm;  // 0..1 (strip en modo FOCO)
};

struct PadVis {
    bool flash = false;
    bool held = false;
    int vel = 0;
    std::int64_t hitAt = 0;
};

struct QItem {
    Event e;
    int slot = -1;    // slot golpeado/soltado (pads)
    int vel = 0;      // velocity efectiva (tras FULL LEVEL)
    std::string msg;  // mensaje temporal para el LCD (si no está vacío, el evento se ignora)
};

// ---- Browser y proyectos: tipos auxiliares ----
constexpr int kPreviewDebounceMs = 150;
constexpr int kMaxLoadSeconds = 300;  // limite de carga: 5 minutos de audio
constexpr int kMaxLoadByIdSeconds = 600;  // loadFileToSlot (audio extraido de un video): 10 minutos
constexpr std::int64_t kAutosaveNs = 60 * kSec;
constexpr std::int64_t kConfirmNs = 10 * kSec;
// LEDs bicolor de los botones de banco (CONFIRMED en hardware con el probador de DIAG): 0 apagado, 1 blanco tenue, 2 rojo tenue,
// 3 blanco pleno, 4 rojo pleno. Banco A-D = blanco pleno, E-H = rojo pleno, fijos (sin parpadeo).
constexpr int kBankLedLow = 3;
constexpr int kBankLedHigh = 4;

// M7.1: arranque, reposo y creditos del LCD del MK2.
constexpr std::int64_t kIntroMs = 1500;          // el logo se dibuja pixel a pixel al conectar
constexpr std::int64_t kIntroStepMs = 66;        // ~15 fps durante el arranque (cada frame son 6 SysEx de < 1 KB)
constexpr std::int64_t kIdleMs = 5 * 60 * 1000;  // sin entrada (MK2 ni tablet) durante 5 min = salvapantallas
constexpr std::int64_t kSaverStepMs = 100;       // el logo avanza 1 px por frame a la tasa normal de refresco del LCD (100 ms)
constexpr float kSaverPadDim = 0.06f;            // LEDs de pads tenues durante el reposo (se restauran al despertar)

std::string upperAscii(std::string s) {
    for (char& c : s)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    return s;
}
std::string lowerAscii(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}
std::string stemOf(const std::string& name) {
    const size_t dot = name.find_last_of('.');
    return dot == std::string::npos || dot == 0 ? name : name.substr(0, dot);
}
bool isWavName(const std::string& name) {
    const size_t dot = name.find_last_of('.');
    if (dot == std::string::npos) return false;
    const std::string e = lowerAscii(name.substr(dot + 1));
    return e == "wav" || e == "wave";
}
std::string sizeText(std::uint64_t b) {
    char t[24];
    if (b >= 1024ull * 1024) std::snprintf(t, sizeof t, "%.1fMB", static_cast<double>(b) / (1024.0 * 1024.0));
    else std::snprintf(t, sizeof t, "%lluKB", static_cast<unsigned long long>((b + 1023) / 1024));
    return t;
}

// Hash FNV-1a de 64 bits para detectar cambios del proyecto (dirty).
struct Fnv {
    std::uint64_t h = 1469598103934665603ull;
    void u(std::uint64_t v) {
        for (int i = 0; i < 8; ++i) {
            h ^= (v >> (8 * i)) & 0xFF;
            h *= 1099511628211ull;
        }
    }
    void d(double v) {
        std::uint64_t b;
        std::memcpy(&b, &v, 8);
        u(b);
    }
    void s(const std::string& x) {
        for (unsigned char c : x) {
            h ^= c;
            h *= 1099511628211ull;
        }
        u(x.size());
    }
};

// BAKE: bits de "que hornear" (Ctl::bakeMask).
constexpr int kBkTune = 1, kBkMach = 2, kBkFilt = 4, kBkTrim = 8, kBkEnv = 16;
constexpr int kBkAll = kBkTune | kBkMach | kBkFilt | kBkTrim | kBkEnv;
constexpr int kBkDefault = kBkTune | kBkMach | kBkTrim;
// Combinaciones tipicas que recorre el campo `bwhat` (la primera es la de por defecto).
constexpr int kBkPresets[] = {kBkDefault, kBkAll, kBkMach, kBkTune, kBkFilt, kBkTrim, kBkMach | kBkFilt,
                              kBkTune | kBkMach | kBkFilt | kBkTrim, 0};
constexpr int kBkPresetCount = static_cast<int>(sizeof kBkPresets / sizeof kBkPresets[0]);

// Respaldo de un pad antes del ultimo BAKE (un nivel por pad). Protegido por smpMu.
struct BakeUndo {
    bool valid = false;
    std::shared_ptr<const Sample> sample;
    std::string name, src;
    PadParams params;
    int seq = 0;  // orden de la operacion (crop): para que el campo `undo` deshaga la mas reciente
};

// --- Edicion de samples (pagina SAMPLE) ---
// Trim = el pad ya es un corte (sub-rango de un Sample compartido): no se trocea, solo se ajusta su region.
enum class SeChop { Equal, Trans, Bpm, Manual, Live, Trim };
struct SeUndoPad {
    int slot = 0;
    std::shared_ptr<const Sample> sample;
    std::string name, src;
    PadParams params;
    Rgb hue;
};
struct SeApplyUndo {
    bool valid = false;
    int seq = 0;
    std::vector<SeUndoPad> pads;
};
struct SeState {
    int slot = -1;
    std::shared_ptr<const Sample> smp;
    std::int64_t start = 0, end = 0, cursor = 0;
    std::vector<std::uint32_t> slices;  // frames de INICIO de cada slice; el primero es start
    int sel = 0;
    int zoomIdx = 0;  // zoom = 1 << zoomIdx (1..64)
    SeChop chop = SeChop::Equal;
    // TRIM: trimOk = el pad seleccionado es un sub-rango del sample (se fija al sincronizar y dura mientras se queda en
    // el pad, aunque la region se estire hasta el sample entero). Con trimOk el chop efectivo pasa a Trim y el troceo
    // "global" que tenia el usuario se guarda en savedChop (hasSaved) para devolverlo al ir a un pad que no es corte.
    bool trimOk = false;
    bool hasSaved = false;
    SeChop savedChop = SeChop::Equal;
    bool link = true;  // TRIM: mover un borde mueve tambien el borde adyacente del pad vecino
    int count = 8, sens = 50, bars = 1;
    int destSlot = -1;  // -1 = automatico (pad 1 del banco siguiente)
    bool amodeNew = false;
    bool chopBusy = false;  // analisis de transitorios en curso
    std::uint32_t gen = 0;  // generacion: invalida analisis viejos
    SeApplyUndo applyUndo;
    // LIVE CHOP: `slices` sigue ordenado en el tiempo y su primer elemento es start; slicePad es paralelo a slices (pad
    // 0..15 del banco, solo con chop == Live): el de start vale -1 hasta que el primer pad golpeado reclama esa region.
    std::vector<int> slicePad;
    bool snap = true;              // ajuste de cada golpe al transitorio / cruce por cero
    bool thru = true;              // MANUAL / LIVE: un pad con la preescucha parada la lanza desde su region y sigue hasta end
    bool choke = true;             // apply: los pads de los cortes comparten grupo de choke y van en MONO (un trozo a la vez)
    std::int64_t liveFrom = 0;     // frame donde arranco la preescucha en curso
    bool liveOn = false;           // la preescucha de la region completa la lanzo LIVE y sigue sonando
    std::uint32_t liveStarts = 0;  // previewStartCount() al lanzarla (para saber si el audio ya la arranco)
    struct LiveHit {
        int pad = 0;
        std::int64_t prev = -1;   // posicion anterior del marcador de ese pad (-1 = no tenia)
        int kind = 0;             // 0 = marcador LIVE, 1 = el primer pad reclama la region de start, 2 = corte MANUAL
        std::int64_t frame = -1;  // kind 2: frame del corte anadido
    };
    std::int64_t follow = -1;       // con LIVE sonando: la vista (zoom) sigue al cabezal en vez de al cursor
    std::vector<LiveHit> liveHist;  // historial de golpes (para UNDO), acotado
};
constexpr int kLiveHistMax = 64;
constexpr int kSeCountMin = 2, kSeCountMax = 64;

// Destino del touch strip en modo FX (M7 §4b). kind 0 = ninguno.
//   1 parametro de FX: a = cadena, b = slot, c = indice (0..3 = p1..p4, 4 = mix)
//   2 retorno de AUX (a = 0..3)   3 vol de programa (a = banco)   4 vol master
//   5 vol de pad (a = slot)   6 pan de pad (a = slot)   7 envio de pad (a = slot, b = aux)
//   8 EQ de pad (a = slot, b = banda 0..3, c = parametro como en mixSetEq: 1 FREQ, 2 GAIN, 3 Q); nativo = Hz, dB, Q
struct StripTgt {
    int kind = 0, a = 0, b = 0, c = 0;
};
constexpr int kTgFxParam = 1, kTgAuxRet = 2, kTgPgmVol = 3, kTgMasterVol = 4, kTgPadVol = 5, kTgPadPan = 6, kTgPadSend = 7,
              kTgPadEq = 8;
// Rampa de vuelta (SPRING y THROW): cada elemento lleva su destino y los valores nativos de origen y destino.
struct RampItem {
    StripTgt t;
    float from = 0.0f, to = 0.0f;
};
struct ThrowSaved {
    int slot = 0, aux = 0;
    float prior = 0.0f;
};
constexpr std::int64_t kSpringMs = 150, kThrowMs = 100;

// --- STRETCH (ver stretch.hpp) ---
constexpr std::int64_t kStretchDebounceMs = 250;              // se renderiza tras este tiempo sin cambios
constexpr std::size_t kStretchMemBytes = 256u * 1024u * 1024u;  // tope de la memoria de TODOS los renders distintos

// Lo que identifica un render: sample de origen, region, modo y duracion. Vacia (sin src) = no hace falta render.
struct StretchKey {
    std::shared_ptr<const Sample> src;
    std::uint32_t start = 0, end = 0;
    StretchMode mode = StretchMode::Off;
    double len = 0.0;  // duracion destino en frames de src
    bool operator==(const StretchKey& o) const {
        return src == o.src && start == o.start && end == o.end && mode == o.mode && len == o.len;
    }
    bool operator!=(const StretchKey& o) const { return !(*this == o); }
};
enum class StretchState { Off, Empty, Tape, Ready, Pending, Range, TooLong, Mem };
const char* stretchStateId(StretchState s) {
    static const char* const n[8] = {"off", "empty", "tape", "ready", "rendering", "range", "toolong", "mem"};
    return n[static_cast<int>(s)];
}
const char* stretchModeId(StretchMode m) {
    static const char* const n[4] = {"off", "tape", "beats", "smooth"};
    return n[static_cast<int>(m) & 3];
}
std::string stretchBarsText(float bars) {  // "1/4", "1/2", "2"
    if (bars < 0.3f) return "1/4";
    if (bars < 0.9f) return "1/2";
    return std::to_string(static_cast<int>(std::lround(bars)));
}
struct StretchInfo {
    StretchState state = StretchState::Off;
    double ratio = 0.0;
    StretchKey key;  // solo BEATS / SMOOTH dentro de los limites
};
// Que le pasa a un pad con STRETCH a este tempo (sin mirar lo instalado).
StretchInfo stretchInfoOf(const PadParams& p, const std::shared_ptr<const Sample>& smp, double bpm) {
    StretchInfo r;
    if (p.stretchMode == StretchMode::Off) return r;
    std::uint32_t a = 0, b = 0;
    if (!smp || !stretchRegion(p.sampleStart, p.sampleEnd, smp->frames(), a, b)) {
        r.state = StretchState::Empty;
        return r;
    }
    r.ratio = stretchRatio(b - a, smp->sampleRate, p.stretchBars, bpm);
    const StretchFit fit = stretchCheck(p.stretchMode, b - a, smp->sampleRate, p.stretchBars, bpm);
    if (fit != StretchFit::Ok) {
        r.state = fit == StretchFit::Range ? StretchState::Range : StretchState::TooLong;
    } else if (p.stretchMode == StretchMode::Tape) {
        r.state = StretchState::Tape;
    } else {
        r.state = StretchState::Pending;
        r.key.src = smp;
        r.key.start = a;
        r.key.end = b;
        r.key.mode = p.stretchMode;
        r.key.len = r.ratio * static_cast<double>(b - a);
    }
    return r;
}
struct StretchPad {
    StretchKey want, inst;                        // lo que hace falta / lo instalado en el Sampler
    std::shared_ptr<const StretchRender> render;  // lo instalado (el Sampler tiene su propia referencia)
    std::int64_t since = 0;                       // cuando cambio `want` (debounce)
    StretchState warned = StretchState::Off;      // ultimo aviso dado en el LCD
    float warnedBars = 0.0f;
    bool mem = false;                             // no cabe en kStretchMemBytes
};

struct ConfirmState {
    int kind = 0;  // 0 ninguna, 1 guardar proyecto, 2 cargar proyecto, 3 BAKE, 4 calidad rapida (arg = calidad), 5 apply, 6 crop,
                   // 7..10 secuencias, 11 proyecto nuevo
    int slot = -1, arg = 0;
    std::string id, text;
    std::int64_t until = 0;
};

struct BEntry {
    LibEntry e;
    bool project = false;  // entrada de la raiz virtual PROYECTOS
    bool audio = false;    // archivo de audio (no carpeta ni proyecto)
};
struct BLevel {
    std::string dirId, name;
    int sel = 0;  // seleccion recordada (indice en entries) al entrar en una subcarpeta
};
struct BrowseState {
    std::vector<LibRoot> roots;  // las de la biblioteca; la raiz virtual PROYECTOS es la siguiente
    int rootIdx = 0;
    std::vector<BLevel> stack;
    std::vector<BEntry> entries;
    std::vector<int> view;  // indices en entries tras el filtro
    int sel = 0;            // indice en view
    std::string filter;
    bool previewOn = true;
    bool listed = false;
    std::string error;
    std::uint32_t gen = 0;      // generacion de la peticion de listado (descarta resultados viejos)
    std::uint32_t prevGen = 0;  // generacion de la seleccion (descarta preescuchas viejas)
    bool reqPending = false;    // preescucha pendiente de que pasen 150 ms
    std::string reqId, reqName;
    std::int64_t reqDue = 0;
    std::string infoId;  // datos de la ultima preescucha decodificada (pie del LCD)
    double infoSecs = 0.0;
    int infoRate = 0, infoCh = 0;
};

// Respaldo de un nivel del destino de la ultima grabacion (campo `undo` de REC IN). Protegido por ctlMu.
struct RecUndo {
    bool valid = false;
    int slot = 0;
    std::shared_ptr<const Sample> prev, recorded;
    std::string name, src;
    PadParams params;
    Rgb hue;
};

enum class JobKind { List, LoadSlot, Save, LoadProject, Autosave, AutoName, Bake, SeChop, SeApply, SeCrop, Export, New, Stretch };
struct Job {
    JobKind kind = JobKind::List;
    std::string id, name;
    int slot = 0, vel = 100, restoreSel = 0;
    int quality = -1, bakeMask = 0;  // Bake: calidad rapida (-1 = BAKE normal) y "que hornear"
    bool bakeNorm = false;
    bool play = false, projects = false;
    bool openSample = false;  // LoadSlot: al cargar bien, pasa a la pagina SAMPLE con ese pad
    int maxSeconds = kMaxLoadSeconds;  // LoadSlot: limite de duracion
    bool freeSlot = false;             // LoadSlot: el destino se decide al cargar y nunca pisa un pad ocupado
    int ticket = 0;                    // LoadSlot: > 0 = alguien espera el resultado (ver loadResult)
    std::uint32_t gen = 0;
    // Edicion de samples (SeApply / SeCrop): el sample, los frames de inicio de los slices y el fin de la region
    std::shared_ptr<const Sample> smp;
    std::vector<std::uint32_t> pts;
    std::int64_t rangeEnd = 0;
    int dest = 0;
    bool amodeNew = false;
    bool choke = false;       // SeApply: los pads de destino comparten un grupo de choke libre y van en MONO
    std::vector<int> padOff;  // LIVE: pad (0..15) de cada corte de pts; vacio = pads consecutivos desde dest
};

struct BrowseLcd {
    bool noLib = false, loading = false;
    std::string folder;
    std::vector<std::string> lines;
    int sel = -1;
    std::string footer;
};

// Estado del mezclador que vive en el Engine (M6.1): las cadenas de efectos, los retornos de los AUX y el vol de los
// programas. El Engine lo pierde con prepare() y el export crea otro, asi que esta copia es la fuente de verdad: se
// re-aplica entera con applyMix().
struct MixCtl {
    FxParams fxc[kChains][kFxMaxSlots];  // [cadena][slot]: solo valen los slots < chainSlots(cadena)
    float auxRet[kAux] = {0.0f, 0.0f, 0.0f, 0.0f};
    float pgmVol[kBanks] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
    MixCtl() {  // como Engine::prepare: AUX A = REVERB, AUX B = DELAY
        fxc[kChainAux0][0] = fxDefaults(FxType::Reverb);
        fxc[kChainAux0 + 1][0] = fxDefaults(FxType::Delay);
    }
};

// Aplica un MixCtl entero a un Engine. Primero los slots que quedan en OFF (liberan la reserva de 24) y luego el resto.
// Devuelve cuantos slots no se pudieron instalar (reserva llena o cola llena).
int applyMix(Engine& e, const MixCtl& m) {
    int failed = 0;
    for (int pass = 0; pass < 2; ++pass)
        for (int c = 0; c < kChains; ++c)
            for (int s = 0; s < chainSlots(c); ++s) {
                const FxParams& f = m.fxc[c][s];
                if ((f.type == FxType::Off) != (pass == 0)) continue;
                if (!e.setFx(c, s, f)) ++failed;
            }
    for (int a = 0; a < kAux; ++a) e.setAuxReturnDb(a, m.auxRet[a]);
    for (int b = 0; b < kBanks; ++b) e.setProgramVolDb(b, m.pgmVol[b]);
    return failed;
}

// Estado de los controles del Engine. Protegido por Impl::ctlMu.
struct Ctl {
    bool armed = false;
    bool overdubMode = false;  // la grabacion en curso se armo con OVERDUB (solo para el LED); REC la apaga
    bool userStopped = false;  // el último STOP dejó el transporte parado
    // Espejo de los niveles de undo/redo para el mensaje "UNDO n/16" (el Engine los publica desde el
    // hilo de audio; aqui se anticipan las pulsaciones que aun no ha procesado).
    int undoSeen = -1, redoSeen = -1, undoEff = 0, redoEff = 0;
    bool tapHeld = false;
    bool quantHeld = false, quantStripTouched = false, quantOn = false;
    bool repeatHeld = false, repeatLatch = false;
    Grid qGrid = Grid::Q16;  // grid de quantize
    Grid rGrid = Grid::Q16;  // grid de note repeat (el strip del MK2 fija ambos)
    ClickMode click = ClickMode::RecOnly;
    double bpm = kDefaultTempo;
    std::int64_t bpmAt = 0;  // reloj de la última edición de BPM
    std::array<int, 16> lastPressure{};
    double swing = 50.0;
    int volDb = 0;
    // Paginas y pads
    Mode mode = Mode::Main, prevMode = Mode::Main;
    std::array<int, kModeCount> focus{{0, 0, 0, 0, 3, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0}};  // por pagina (PROGRAM: Tune; MIXER: pan, porque el strip AUTO ya mueve el vol)
    int selectedSlot = 0;
    StripMode strip = StripMode::Auto;
    bool levels16 = false;
    Levels16Type lv16 = Levels16Type::Vel;
    int levelsSlot = 0;
    int scale = 0, root = 0, oct = 0;  // escala de 16 LEVELS TUNE (indice, C..B = 0..11, -2..+2)
    MachineParams mach;                // maquina de muestreo GLOBAL (preset + campos CUSTOM + Res + dither)
    // Strip: PITCH relativo al primer contacto y mensaje de corte
    bool stripTouch = false, pitchRefValid = false;
    double pitchRef = 0.0;
    int bendSlot = -1;
    double lastBend = 0.0;
    std::string lastCutMsg;
    int palette = 0;
    bool modeHeld = false, modeUsed = false, copyHeld = false, tuneHeld = false, eraseHeld = false;
    int copyA = -1;
    std::array<int, 16> trimHeld{};      // TRIM: slot + 1 que mantiene cada pad fisico (0 = ninguno)
    std::array<bool, kSlots> trimTapped{};  // TRIM: slots tocados desde la tablet (no tienen suelta)
    int lastTuneMsg = 1000;
    std::array<bool, kSlots> muted{};  // mute del usuario (lo que se guarda y se muestra)
    // Mezclador y FX (M6-B). El solo no se guarda; effMute = ultimo mute EFECTIVO enviado al Engine.
    std::array<bool, kSlots> solo{}, effMute{};
    MixCtl mx;                             // cadenas, retornos de los AUX y vol de los programas
    int fxLoc = 2;                         // destino de la pagina FX: 0 PAD, 1 PGM, 2 AUX, 3 MST
    int fxPgm = 0, fxAux = 0;              // programa (banco) y AUX elegidos (PAD sigue al pad seleccionado)
    int fxSlot = 0;                        // slot de la cadena con foco (0-based)
    int fxPage[kChains][kFxMaxSlots] = {};  // M8: pagina de parametros activa (0 = la 1) de cada slot
    int geqBand = 0;                       // M8: banda seleccionada del GEQ (la comparten el MK2 y la tablet)
    int eqBand = 0;                        // MIXER: banda (0..3) del EQ parametrico del canal que editan los campos eq* del MK2
    ConfirmState confirm;  // SHIFT+BROWSE (guardar) o proyecto seleccionado (cargar), esperando el jog
    // Jog pulsado (nota 111): mantenerlo y girar = paso grueso; "pulsar" actua AL SOLTAR y solo si no se giro.
    bool jogHeld = false, jogTurned = false, jogShift = false;  // jogShift: SHIFT al pulsar
    bool aboutOpen = false;  // AJUSTES > ACERCA DE: el LCD muestra los creditos; cualquier boton o pad vuelve
    std::array<std::int64_t, 8> jogT{};  // instantes de los ultimos pasos del jog (anillo) para la aceleracion
    int jogTN = 0;                       // pasos registrados (acumulado; indice = jogTN % 8)
    // BAKE (pagina PROGRAM): que hornear (kBk*), normalizar y calidad rapida elegida (0..3)
    int bakeMask = kBkDefault;
    bool bakeNorm = false;
    int bakeQual = 0;
    RecParams rp;  // pagina REC IN
    // Varias secuencias, STEP, SONG y exportar (M5-A)
    std::array<std::string, kSequenceCount> seqNames;  // nombres ("SEQ01"...)
    std::array<int, kSequenceCount> seqBars{};         // espejo de las longitudes (el Engine las aplica por la cola)
    int seqWant = -1;                                  // ultima secuencia pedida que el Engine aun no ha publicado
    std::uint32_t forkIssued = 0;                      // bifurcaciones pedidas al Engine
    std::array<std::uint32_t, kSequenceCount> forkTicket{};  // destino reservado hasta que forkDone alcance su numero
    std::array<std::uint32_t, kSequenceCount> seqLenRevSeen{};
    int viewPage = 0;                                  // pagina de 16 pasos visible (SEQ y STEP)
    bool viewFollow = true;                            // SEQ EDIT sigue al compas que suena; un cambio a mano lo apaga hasta el siguiente PLAY
    Grid viewGrid = Grid::Q16;
    std::uint32_t viewGen = 0;                         // generacion pedida de la vista del Engine
    int stepSlot = -1;                                 // pad en edicion de STEP (-1 = el seleccionado)
    int svel = 100;
    bool svelHit = false;
    int copyDst = -1;                                  // destino del COPY de SEQ (-1 = la siguiente)
    int exLoops = 1;
    std::vector<SongStep> song;                        // espejo de la song del Engine
    std::vector<std::vector<SongStep>> songUndoV, songRedoV;  // M7.2: undo / redo de la cancion (la pila del Engine no la cubre): 16 niveles
    bool songMode = false, songLoop = false;
    int songCur = 0;                                   // paso en edicion
    std::array<int, 6> recent{{-1, -1, -1, -1, -1, -1}};  // ultimos slots tocados, el mas reciente primero
    std::string exportPath;
    // BEAT FX (M7 §4)
    int bfQuant = 1;            // 0 OFF, 1 1/16, 2 1/8, 3 1/4, 4 BAR
    bool bfLatch = false;
    float bfWet = 1.0f;         // 0..1
    // Los pads de BEAT FX se codifican 0..15 = pagina 1 y 16..31 = pagina 2 (pad + 16; 0 y 16 son OFF).
    std::vector<int> bfHeld;    // pila de pads mantenidos; el ultimo manda
    std::vector<int> bfLatchedV;  // pads enganchados (latch); sin MULTI, como mucho uno
    std::vector<int> bfOn;      // pads cuyo efecto esta pedido al Engine (en orden de pulsacion; el ultimo = el del strip)
    bool bfMulti = true;        // M7.2: varios efectos a la vez (1 TIEMPO + 3 PROC)
    int bfPageSel = 1;          // M7.2: pagina activa (1 | 2); SHIFT muestra la otra mientras se mantiene
    bool bfCtlTouch = false;    // M7.2: dedo en el strip (para el JSON ctlTouching)
    int bfEmptyBtn = -1;        // M7.2: boton de banco (2 = C, 3 = D) que parpadea tras "PAGE EMPTY"
    std::int64_t bfEmptyUntil = 0;
    int bfReq = -1;             // ultimo pad pedido al Engine (para el "pendiente" de la UI)
    float bfCtlX = 0.5f;
    int bfLen = 2;              // longitud del LOOPER: 0..4 = 1/16, 1/8, 1/4, 1/2, BAR
    std::array<int, 16> bfDownEnc{{-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1}};  // codigo de pad con el que se pulso cada pad fisico (-1 = ninguno): el pad se suelta en su pagina
    // Touch strip FX / THROW (M7 §4b)
    StripTgt stripTarget;
    bool stripSpring = false;
    int throwAux = 1;                       // 0..3 (A..D), por defecto B
    bool autoRefValid = false;              // AUTO relativo: referencia del toque actual (posicion y valor al tocar)
    double autoRefX = 0.0;
    float autoRefVal = 0.0f;
    int autoRefKey = -1;                    // canal / slot al que pertenece la referencia (si cambia, se vuelve a tomar)
    bool stripLearnTouch = false;           // el toque actual es SHIFT + toque (asignar): sus posiciones se ignoran
    bool fxTouching = false;                // modo FX: hay un valor "de antes" guardado para SPRING
    float fxBefore = 0.0f;
    std::vector<ThrowSaved> throwSaved;     // THROW: valores de envio de antes de tocar
    std::vector<RampItem> ramp;             // vuelta en curso
    std::int64_t rampT0 = 0, rampDur = 0;
};

// Estado del hilo de UI. Protegido por Impl::uiMu.
struct UiRt {
    std::array<PadVis, 16> vis{};
    std::array<Rgb, 16> lastPads{};
    bool padsForce = true;
    std::int64_t lastPadSend = 0;
    std::array<int, 128> ledShown{};  // solo se envia lo que cambia (allLedsOff los dejo a 0)
    std::array<std::uint8_t, kStripLedCount> stripShown{};
    bool stripShownValid = false;
    std::array<std::uint8_t, kGridCount> gridShown{};
    std::array<std::uint32_t, 16> lastTrig{};
    int shownBank = -1;
    int lastVel = 0;
    std::string tempMsg;
    std::int64_t msgUntil = 0;
    lcdc::Model drawn;
    bool haveDrawn = false;
    int waveSlot = -1;
    std::shared_ptr<const Sample> wavePtr;
    std::vector<std::uint8_t> wave;
    std::shared_ptr<const Sample> seSmp;  // onda de la pagina SAMPLE (cache por sample y vista)
    std::int64_t seVs = -1, seVl = -1;
    std::vector<std::uint8_t> seWave;
    int selTrigSlot = -1;
    std::uint32_t selTrig = 0;
    std::int64_t selHitAt = 0;
    float meterL = 0, meterR = 0;
    std::uint64_t lastClipped = 0;
    std::int64_t clipUntil = 0;
    std::int64_t lastLoop = 0, lastGc = 0, lastDraw = 0, splashEnd = 0;
    bool introOn = false;           // animacion de arranque en curso
    std::int64_t introStart = 0;
    bool saverWasOn = false;        // salvapantallas mostrado en el paso anterior
    std::int64_t saverLast = 0;
    lcdc::SaverState saver;
    bool helpShown = false;
    bool skippedWarned = false;
};

// Copia de la pagina y del estado de pads para el hilo de UI (se toma con ctlMu).
struct PageSnap {
    PageView view;
    int selectedSlot = 0, levelsSlot = 0, palette = 0;
    StripMode strip = StripMode::Tune;
    int recThreshDb = -24, recDevIdx = 0;
    bool levels16 = false, tuneHeld = false, copyHeld = false, overdub = false;
    Levels16Type lv16 = Levels16Type::Vel;
    int scaleLen = 12;  // notas de la escala (los pads raiz son k % scaleLen == 0)
    std::array<bool, kSlots> muted{}, noteOn{}, solo{};
    bool anySolo = false;
    PadParams selParams;
    double selStretchSecs = 0.0;  // duracion (a tune 0) del pad seleccionado si el STRETCH se aplica
    lcdc::Model sm;       // datos de SEQ / STEP / NEXT SEQ / SONG (LCD y LEDs)
    bool blink = false;
    bool about = false;                 // creditos abiertos
    int bfActive = -1, bfPending = -1;  // BEAT FX: id de efecto (0..30) que suena (el ultimo pulsado) / espera
    std::uint32_t bfActMask = 0, bfPendMask = 0;  // BEAT FX: TODOS los activos / pendientes (bit = id de efecto)
    std::string bfChain;                // BEAT FX: la cadena activa escrita
    int bfPage = 1;                     // BEAT FX: pagina mostrada (la activa, o la otra con SHIFT)
    int bfPageActive = 1;               // BEAT FX: pagina activa (LEDs de banco)
    int bfEmptyBtn = -1;                // BEAT FX: boton de banco C/D que parpadea ("PAGE EMPTY")
    bool stripFxValid = false;          // modo FX con destino: los LEDs del strip muestran su valor
    double stripFxNorm = 0.0;
    Rgb stepHue;          // color del pad en edicion de STEP
    std::string confirm;  // texto de la confirmacion pendiente ("" = ninguna)
    BrowseLcd bl;
    // Pagina SAMPLE
    struct SeLcd {
        bool valid = false;
        bool trim = false;             // chop == TRIM
        int slot = 0;
        std::vector<std::pair<int, std::int64_t>> nb;  // TRIM: otros pads con el mismo Sample (slot, frame de inicio)
        std::uint16_t cutPads = 0;     // TRIM: pads del banco visible que son cortes (LEDs)
        std::shared_ptr<const Sample> smp;
        std::int64_t vs = 0, vl = 1, start = 0, end = 0, cursor = 0;
        std::vector<std::uint32_t> slices;
        int sel = 0;
        bool live = false;             // chop == LIVE
        std::vector<int> slicePad;     // paralelo a slices (LIVE)
        std::int64_t playhead = -1;    // cabezal de la preescucha LIVE (-1 = parada)
        Rgb hue;                       // color del sample (LEDs de los pads)
    } se;
};

// Parte del estado publicable que solo conoce el hilo de UI.
struct UiCache {
    int lastPad = -1;
    int lastBank = 0;
    int lastVel = 0;
    std::string name;
    float meterL = 0, meterR = 0;
    bool clip = false;
    std::string message;
    int seqHeadPx = -1;  // linea de reproduccion del LCD de SEQ EDIT (ultimo modelo dibujado)
};

}  // namespace

struct Groovebox::Impl {
    explicit Impl(GrooveboxOptions o) : opt(std::move(o)) {
        for (auto& a : padSlot) a = -1;
        resetCtl();
        applyEngineDefaults();
        resetBaseline();
        SampleRecorder::Callbacks cb;
        cb.onStart = [this] { recOnStart(); };
        cb.onFinish = [this](std::shared_ptr<Sample> smp, int dest, std::string& err) {
            return recCommit(std::move(smp), dest, err);
        };
        cb.onEnd = [this](bool saved) { recOnEnd(saved); };
        rec.setCallbacks(std::move(cb));
    }

    ~Impl() {
        rec.shutdown();  // el grabador llama a recCommit: primero el
        {   // desde aqui nadie puede volver a arrancar el trabajador (stretchTick corre tambien en el hilo de UI)
            std::lock_guard<std::mutex> lk(ctlMu);
            closing = true;
        }
        stopWorker();      // primero el trabajador: ya no hay mas E/S
        finalAutosave();   // guarda lo pendiente (sin esperar al audio mas de 100 ms)
        silence();
        detach(false);
        engine.sampler().collectGarbage();
        engine.collectPreviewGarbage();
    }

    // "Sin cambios" = el estado actual (al construir y tras prepareAudio).
    void resetBaseline() {
        std::lock_guard<std::mutex> lk(ctlMu);
        savedSig = autoSig = computeSigLocked();
    }

    // ---- Utilidades ----
    std::int64_t clock() const { return opt.clock ? opt.clock() : nowNs(); }
    void log(const std::string& m) const {
        if (opt.log) opt.log(m);
    }
    void warn(const std::string& m) const {
        if (opt.warn) opt.warn(m);
    }

    void resetCtl() {
        std::lock_guard<std::mutex> lk(ctlMu);
        ctl = Ctl{};
        ctl.bpm = opt.bpm > 0.0 ? opt.bpm : kDefaultTempo;
        ctl.lastPressure.fill(-1);
        for (int i = 0; i < kSequenceCount; ++i) {
            char nm[16];
            std::snprintf(nm, sizeof nm, "SEQ%02d", i + 1);
            ctl.seqNames[static_cast<size_t>(i)] = nm;
            ctl.seqBars[static_cast<size_t>(i)] = kDefaultLengthBars;
        }
    }

    void applyEngineDefaults() {
        if (opt.bpm > 0.0) engine.setTempo(opt.bpm);
        engine.setMetronome(ClickMode::RecOnly, true);  // como la MPC: click al grabar y en la cuenta previa
        applyMachineDefaults();
        std::lock_guard<std::mutex> lk(ctlMu);
        applyMixAllLocked();  // Engine::prepare restablece los FX: se vuelven a aplicar los de ctl
    }

    // ---- Audio ----
    void prepareAudio(int sampleRate, int maxBlockFrames, double latencyMs) {
        rec.cancel();
        engine.prepare(sampleRate, maxBlockFrames);
        rate = sampleRate > 0 ? sampleRate : 48000;
        bufFrames = maxBlockFrames;
        latency = latencyMs;
        engine.setLatencyCompensationMs(latencyMs);
        resetCtl();
        applyEngineDefaults();
        engine.sampler().setMasterGainDb(0.0f);
        resetBaseline();
    }

    void render(float* out, int frames) {
        const auto t0 = std::chrono::steady_clock::now();
        engine.process(out, frames, clock());
        rec.mixMonitor(out, frames, rate.load(std::memory_order_relaxed));
        const auto t1 = std::chrono::steady_clock::now();
        const double sec = std::chrono::duration<double>(t1 - t0).count();
        const int r = rate.load(std::memory_order_relaxed);
        const double dur = static_cast<double>(frames) / static_cast<double>(r > 0 ? r : 48000);
        const float l = static_cast<float>(sec / dur);
        const float prev = load.load(std::memory_order_relaxed);
        load.store(prev * 0.9f + l * 0.1f, std::memory_order_relaxed);
    }

    // ---- Kit ----
    void storeSample(int slot, std::shared_ptr<const Sample> smp, const std::string& name, Rgb hue) {
        std::lock_guard<std::mutex> lk(smpMu);
        samples[static_cast<size_t>(slot)] = std::move(smp);
        bakeUndo[static_cast<size_t>(slot)] = BakeUndo();  // cualquier cambio de sample invalida el respaldo del BAKE
        cropUndo[static_cast<size_t>(slot)] = BakeUndo();  // ... y el del CROP
        srcs[static_cast<size_t>(slot)].clear();
        names[static_cast<size_t>(slot)] = name;
        hues[static_cast<size_t>(slot)] = hue;
    }
    Rgb hueAt(int slot) const {
        std::lock_guard<std::mutex> lk(smpMu);
        return hues[static_cast<size_t>(slot)];
    }
    std::string nameAt(int slot) const {
        if (slot < 0 || slot >= kSlots) return {};
        std::lock_guard<std::mutex> lk(smpMu);
        return names[static_cast<size_t>(slot)];
    }
    bool peaks(int slot, int buckets, std::vector<float>& out) const {
        out.clear();
        const auto s = sampleAt(slot);
        if (!s || buckets <= 0) return false;
        const size_t frames = s->frames();
        if (frames == 0) return false;
        buckets = std::min(buckets, 8192);
        const size_t nb = static_cast<size_t>(buckets);
        const size_t ch = static_cast<size_t>(s->channels);
        const float* d = s->data.data();
        out.assign(nb, 0.0f);
        for (size_t b = 0; b < nb; ++b) {
            const size_t a = b * frames / nb;
            const size_t e = std::min(frames, std::max(a + 1, (b + 1) * frames / nb));
            float pk = 0.0f;
            if (ch >= 2) {
                for (size_t f = a; f < e; ++f) pk = std::max(pk, std::fabs(0.5f * (d[f * ch] + d[f * ch + 1])));
            } else {
                for (size_t f = a; f < e; ++f) pk = std::max(pk, std::fabs(d[f]));
            }
            out[b] = std::min(pk, 1.0f);
        }
        return true;
    }

    std::shared_ptr<const Sample> sampleAt(int slot) const {
        if (slot < 0 || slot >= kSlots) return nullptr;
        std::lock_guard<std::mutex> lk(smpMu);
        return samples[static_cast<size_t>(slot)];
    }

    // Ultimo golpe (MIDI o anfitrion) para status(). Se llama con ctlMu tomado.
    void noteHit(int slot, int vel) {
        std::string nm;
        {
            std::lock_guard<std::mutex> lk(smpMu);
            nm = names[static_cast<size_t>(slot)];
        }
        std::lock_guard<std::mutex> sl(statusMu);
        cache.lastPad = slot % kPadsPerBank;
        cache.lastBank = slot / kPadsPerBank;
        cache.lastVel = vel;
        cache.name = std::move(nm);
    }

    // Golpe y modificadores de un pad en 16 LEVELS (k = pad 0..15 del banco; hitVel = velocity del golpe).
    struct LevelHit {
        int vel = 100;
        HitMods mods;
    };
    LevelHit levelsHit(int k, int hitVel) const {
        LevelHit h;
        h.vel = std::min(std::max(hitVel, 1), 127);
        switch (ctl.lv16) {
            case Levels16Type::Vel: h.vel = (k + 1) * 8 - 1; break;
            case Levels16Type::Tune:  // grado k de la escala (CHROM, C, oct 0: +k st, pad 1 = tono original)
                h.mods.tune = static_cast<std::int8_t>(scaleTune(ctl.scale, ctl.root, ctl.oct, k));
                break;
            case Levels16Type::Filter:  // 80 Hz .. ~14,5 kHz en pasos de media octava
                h.mods.cutoff = cutoffToByte(static_cast<float>(80.0 * std::pow(2.0, k * 0.5)));
                break;
            case Levels16Type::Decay:
                h.mods.length = static_cast<std::uint8_t>(std::min(255L, std::max(1L, std::lround((k + 1) * 255.0 / 16.0))));
                break;
        }
        return h;
    }

    // Golpe desde la UI anfitriona (ctlMu tomado): `padIdx` es el pad 0..15 que destella.
    void hostHit(int target, int padIdx, int v, const HitMods& mods) {
        noteRecentLocked(target);
        engine.padDown(target, static_cast<std::uint8_t>(v), mods, clock());
        noteHit(target, v);
        QItem it;
        it.e.kind = EventKind::Pad;
        it.e.pad = padIdx;
        it.e.pressed = true;
        it.slot = target;
        it.vel = v;
        enqueue(std::move(it));
    }

    // Golpe desde la UI anfitriona: mismo camino que un pad del MK2 (slot absoluto 0..127).
    // Con 16 LEVELS activo, el pad k del banco toca el slot de 16 LEVELS con el tipo activo
    // (VEL: velocity (k+1)*8-1; TUNE/FILTER/DECAY: modificadores del golpe con la velocity recibida).
    void hostPadDown(int slot, int vel) {
        if (slot < 0 || slot >= kSlots) return;
        std::lock_guard<std::mutex> lk(ctlMu);
        int v = fullLevel.load() ? 127 : std::min(std::max(vel, 1), 127);
        int target = slot;
        HitMods mods;
        if (ctl.levels16) {
            target = ctl.levelsSlot;
            const LevelHit h = levelsHit(slot % kPadsPerBank, fullLevel.load() ? 127 : (vel > 0 ? vel : 100));
            v = h.vel;
            mods = h.mods;
        } else {
            ctl.selectedSlot = slot;
        }
        hostHit(target, slot % kPadsPerBank, v, mods);
    }
    void hostPadDownMod(int slot, int vel, int tune, int cutoff, int length) {
        if (slot < 0 || slot >= kSlots) return;
        std::lock_guard<std::mutex> lk(ctlMu);
        int v = std::min(std::max(vel, 1), 127);
        if (fullLevel.load() && !ctl.levels16) v = 127;
        HitMods mods;
        mods.tune = static_cast<std::int8_t>(std::min(std::max(tune, -kMaxHitTune), kMaxHitTune));
        mods.cutoff = static_cast<std::uint8_t>(std::min(std::max(cutoff, 0), 255));
        mods.length = static_cast<std::uint8_t>(std::min(std::max(length, 0), 255));
        if (!ctl.levels16) ctl.selectedSlot = slot;
        hostHit(slot, slot % kPadsPerBank, v, mods);
    }
    void hostPadUp(int slot) {
        if (slot < 0 || slot >= kSlots) return;
        std::lock_guard<std::mutex> lk(ctlMu);
        const int target = ctl.levels16 ? ctl.levelsSlot : slot;
        engine.padUp(target, clock());
        QItem it;
        it.e.kind = EventKind::Pad;
        it.e.pad = slot % kPadsPerBank;
        it.e.pressed = false;
        it.slot = target;
        enqueue(std::move(it));
    }

    void installTestKit(int base) {
        Sampler& sampler = engine.sampler();
        const auto kit = makeTestKit(rate.load());
        for (int i = 0; i < 16; ++i) {
            const int slot = base + i;
            PadParams p;
            if (i == 4 || i == 5) p.chokeGroup = 1;
            if (i >= 12) {
                p.poly = false;
                p.mode = PadParams::NoteOn;
                p.releaseMs = 80.0f;
            }
            if (!sampler.setSample(slot, kit[static_cast<size_t>(i)]))
                warn("setSample(" + std::to_string(slot) + ") descartado");
            else
                storeSample(slot, kit[static_cast<size_t>(i)], kit[static_cast<size_t>(i)]->name, testKitHue(i));
            sampler.setPadParams(slot, p);
            std::lock_guard<std::mutex> lk(ctlMu);
            padParams[static_cast<size_t>(slot)] = p;
        }
    }

    void loadTestKit(int bk) {
        if (bk < 0 || bk >= kBanks) return;
        installTestKit(bk * kPadsPerBank);
        engine.sampler().collectGarbage();
    }

    bool loadKitFolder(const std::string& dir, int bk, std::vector<std::string>& errors, int* loaded) {
        errors.clear();
        if (loaded) *loaded = 0;
        if (bk < 0 || bk >= kBanks) {
            errors.push_back("banco invalido");
            return false;
        }
        std::string err;
        KitLoadResult kit = ::mk2::loadKitFolder(dir, err);
        if (!err.empty()) {
            errors.push_back(err);
            return false;
        }
        errors = kit.errors;
        Sampler& sampler = engine.sampler();
        int n = 0;
        for (int i = 0; i < 16; ++i) {
            const auto idx = static_cast<size_t>(i);
            if (!kit.samples[idx]) continue;
            ++n;
            const int slot = bk * kPadsPerBank + i;
            const std::string nm = kit.names[idx].empty() ? kit.samples[idx]->name : kit.names[idx];
            if (!sampler.setSample(slot, kit.samples[idx]))
                warn("setSample(" + std::to_string(slot) + ") descartado");
            else
                storeSample(slot, kit.samples[idx], nm, hueColor(i, 16));
            sampler.setPadParams(slot, PadParams());
            std::lock_guard<std::mutex> lk(ctlMu);
            padParams[static_cast<size_t>(slot)] = PadParams();
        }
        sampler.collectGarbage();
        if (loaded) *loaded = n;
        return true;
    }

    // ---- Cola hacia el hilo de UI ----
    void enqueue(QItem&& q) {
        std::lock_guard<std::mutex> lk(qMu);
        if (queue.size() >= 4096) queue.pop_front();
        queue.push_back(std::move(q));
        qCv.notify_one();
    }
    void say(const std::string& m) {
        {  // sin controlador no hay hilo de UI: el mensaje se publica directamente
            std::lock_guard<std::mutex> sl(statusMu);
            hostMsg = m;
            hostMsgUntil = clock() + kMsgMs * kMs;
        }
        QItem q;
        q.msg = m;
        enqueue(std::move(q));
    }

    // ---- Controles (requieren ctlMu) ----
    void applyRepeat() { engine.setNoteRepeat(ctl.repeatHeld || ctl.repeatLatch, ctl.rGrid); }

    bool isRunning() const { return engine.snapshotStatus().transport != Transport::Stopped; }

    void doPlay() {
        ctl.userStopped = false;
        ctl.viewFollow = true;
        engine.play();
    }
    void doStop() {
        const bool running = engine.snapshotStatus().transport != Transport::Stopped;
        if (!running || ctl.userStopped) {
            engine.stopAndRewind();
            say("REWIND");
        } else {
            engine.stop();
        }
        ctl.userStopped = true;
    }
    void doRecord() {
        ctl.armed = !ctl.armed;
        ctl.overdubMode = false;
        engine.setRecordArmed(ctl.armed);
        say(ctl.armed ? "REC ARMED" : "REC OFF");
    }
    double currentBpm(std::int64_t t) const {
        return (t - ctl.bpmAt < 400 * kMs) ? ctl.bpm : engine.snapshotStatus().tempo;
    }
    void doSetBpm(double bpm, std::int64_t t, bool announce = true) {
        bpm = std::min(std::max(std::round(bpm * 10.0) / 10.0, kMinTempo), kMaxTempo);
        ctl.bpm = bpm;
        ctl.bpmAt = t;
        engine.setTempo(bpm);
        if (announce) {
            char b[32];
            std::snprintf(b, sizeof(b), "TEMPO %.1f", bpm);
            say(b);
        }
    }

    // ---- Undo / redo (ctlMu) ----
    void syncUndoMirror() {
        const EngineStatus st = engine.snapshotStatus();
        if (st.undoDepth != ctl.undoSeen || st.redoDepth != ctl.redoSeen) {  // el audio ya proceso algo
            ctl.undoSeen = st.undoDepth;
            ctl.redoSeen = st.redoDepth;
            ctl.undoEff = st.undoDepth;
            ctl.redoEff = st.redoDepth;
        }
    }
    void doUndo() {
        syncUndoMirror();
        engine.undo();  // sin niveles el Engine no hace nada
        if (ctl.undoEff > 0) {
            --ctl.undoEff;
            ctl.redoEff = std::min(ctl.redoEff + 1, kUndoLevels);
        }
        say("UNDO " + std::to_string(ctl.undoEff) + "/" + std::to_string(kUndoLevels));
    }
    void doRedo() {
        syncUndoMirror();
        engine.redo();
        if (ctl.redoEff > 0) {
            --ctl.redoEff;
            ctl.undoEff = std::min(ctl.undoEff + 1, kUndoLevels);
        }
        say("REDO");
    }
    void doClear() {
        engine.clearSequence();
        say("CLEAR");
    }

    // ---- 16 LEVELS (ctlMu) ----
    void toggleLevels16() {
        ctl.levels16 = !ctl.levels16;
        if (ctl.levels16) ctl.levelsSlot = ctl.selectedSlot;
        say(ctl.levels16 ? "16 LEVELS " + slotLabel(ctl.levelsSlot) : std::string("16 LEVELS OFF"));
    }
    void setLevels16Type(Levels16Type t) {
        ctl.lv16 = t;
        say(std::string("16L: ") + (t == Levels16Type::Filter ? "FILTER" : lv16Abbr(t)));
    }
    // Los tres reciben el valor ya normalizado a su rango y solo hablan si cambia (el strip los repite).
    void setScaleIdx(int i) {  // ctlMu; circular
        i = ((i % kScaleCount) + kScaleCount) % kScaleCount;
        if (i == ctl.scale) return;
        ctl.scale = i;
        say(std::string("SCALE: ") + scaleName(ctl.scale));
    }
    void setRoot(int r) {  // ctlMu; circular C..B
        r = ((r % 12) + 12) % 12;
        if (r == ctl.root) return;
        ctl.root = r;
        say(std::string("ROOT: ") + rootName(ctl.root));
    }
    void setOct(int o) {  // ctlMu
        o = std::min(std::max(o, -2), 2);
        if (o == ctl.oct) return;
        ctl.oct = o;
        char b[16];
        std::snprintf(b, sizeof b, "OCT: %+d", ctl.oct);
        say(b);
    }

    std::string noteNameLocked(int k) const {  // ctlMu; k = pad 0..15
        return noteLabel(scaleTune(ctl.scale, ctl.root, ctl.oct, std::min(std::max(k, 0), 15)));
    }

    // ---- Pitch bend del strip (ctlMu) ----
    void releaseBend() {
        if (ctl.bendSlot >= 0) engine.setSlotPitchBend(ctl.bendSlot, 0.0f);
        ctl.bendSlot = -1;
        ctl.lastBend = 0.0;
        ctl.pitchRefValid = false;
    }

    // ---- Paginas y campos (ctlMu) ----
    void setModeLocked(Mode m) {
        if (m == ctl.mode) return;
        if (ctl.mode == Mode::Browse) brLeaveLocked();
        if (ctl.mode == Mode::SampleEdit) {
            trimReleaseLocked();
            se.liveOn = false;
            engine.previewStop();  // la audicion de slices acaba al salir de la pagina
        }
        if (ctl.mode == Mode::BeatFx) bfLeaveLocked();           // lo mantenido se para; lo enganchado sigue
        const bool wasRec = ctl.mode == Mode::RecIn;
        ctl.aboutOpen = false;
        ctl.prevMode = ctl.mode;
        ctl.mode = m;
        ctl.copyA = -1;
        if (m == Mode::Browse) brEnterPageLocked();
        if (wasRec) {  // el resultado (DONE / ERROR) se queda solo mientras se ve la pagina
            const RecState rs = rec.state();
            if (rs == RecState::Done || rs == RecState::Error) rec.clearResult();
        }
        if (wasRec || m == Mode::RecIn) recSyncLocked();
    }
    void setVolDb(int v) {
        ctl.volDb = std::min(std::max(v, -40), 6);
        engine.sampler().setMasterGainDb(static_cast<float>(ctl.volDb));
    }
    void setSwingValue(double v) {
        ctl.swing = std::min(std::max(v, 50.0), 75.0);
        engine.setSwing(static_cast<float>(ctl.swing));
    }
    int tcIndex() const { return ctl.quantOn ? 1 + static_cast<int>(ctl.qGrid) : 0; }
    void setTcIndex(int i) {
        i = std::min(std::max(i, 0), kGridCount);
        if (i == 0) {
            ctl.quantOn = false;
        } else {
            ctl.quantOn = true;
            ctl.qGrid = static_cast<Grid>(i - 1);
        }
        engine.setQuantize(ctl.quantOn, ctl.qGrid);
    }
    static int clickIdx(ClickMode m) { return m == ClickMode::Off ? 0 : m == ClickMode::RecOnly ? 1 : 2; }
    void setClickIdx(int i) {
        i = std::min(std::max(i, 0), 2);
        ctl.click = i == 0 ? ClickMode::Off : i == 1 ? ClickMode::RecOnly : ClickMode::Always;
        engine.setMetronome(ctl.click, true);
    }
    // ---- Maquina de muestreo (ctlMu) ----
    void applyMachine() {
        engine.sampler().setMachine(ctl.mach);
        engine.setTimingRes(ctl.mach.res);
    }
    // Estado de arranque (constructor y prepareAudio: el Engine se reinicia y vuelve a Res 960).
    void applyMachineDefaults() {
        MachineParams m;
        {
            std::lock_guard<std::mutex> lk(ctlMu);
            m = ctl.mach;
        }
        engine.sampler().setMachine(m);
        engine.setTimingRes(m.res);
    }
    // Preset de la maquina GLOBAL. Un preset fijo copia sus valores a los campos (punto de partida de CUSTOM) y
    // su Res; CUSTOM conserva los campos actuales. El dither es una opcion aparte y no cambia.
    void selectMachinePreset(int i) {
        i = std::min(std::max(i, 0), kMachineCount - 1);
        if (i != ctl.mach.preset) {
            if (i == kMachineCustom) {
                ctl.mach.preset = kMachineCustom;
            } else {
                const bool dith = ctl.mach.dither;
                ctl.mach = machinePreset(i).p;
                ctl.mach.dither = dith;
            }
        }
        applyMachine();
        say(std::string("MACH: ") + machinePreset(ctl.mach.preset).name);
    }
    // Edita un campo de la maquina; con un preset fijo la maquina pasa a CUSTOM conservando los valores.
    template <class F>
    void editMachine(F f, bool toCustom = true) {
        f(ctl.mach);
        if (toCustom && ctl.mach.preset != kMachineCustom) {
            ctl.mach.preset = kMachineCustom;
            say("MACH: CUSTOM");
        }
        ctl.mach = machineClamp(ctl.mach);
        applyMachine();
    }
    void setMachineRes(int res) {
        const int r = res == 96 ? 96 : 960;
        ctl.mach.res = r;
        applyMachine();
        say("RES: " + std::to_string(r));
    }

    void setLoopBars(int bars) {
        const EngineStatus st = engine.snapshotStatus();
        const int idx = seqBelievedLocked(st);
        if (bars == ctl.seqBars[static_cast<size_t>(idx)]) return;
        if (st.transport != Transport::Stopped) {
            say("STOP FIRST");
            return;
        }
        ctl.seqBars[static_cast<size_t>(idx)] = bars;
        engine.setSequenceLength(idx, bars);
        say("LEN " + std::to_string(bars) + (bars == 1 ? " BAR" : " BARS"));
    }
    void selectSlotLocked(int slot) {
        if (slot >= 0 && slot < kSlots) ctl.selectedSlot = slot;
    }
    void selectPadDelta(int d) {
        const int base = bank.load() * kPadsPerBank;
        const int p = std::min(std::max(ctl.selectedSlot % kPadsPerBank + d, 0), kPadsPerBank - 1);
        ctl.selectedSlot = base + p;
    }
    template <class F>
    void editPad(int slot, F f) {
        PadParams& p = padParams[static_cast<size_t>(slot)];
        f(p);
        engine.sampler().setPadParams(slot, p);
        if (p.stretchMode != StretchMode::Off) startWorker();  // el render y sus reintentos van en el trabajador
        stretchRefreshLocked(slot, clock());  // quita ya el render que deja de valer y avisa si no se puede aplicar
    }

    // ---- STRETCH (ctlMu salvo stretchTick / jobStretch) ----
    // Al activar, el largo arranca en el valor mas cercano a la duracion natural de la region al tempo actual.
    void setStretchModeLocked(int slot, StretchMode m) {
        const auto smp = sampleAt(slot);
        editPad(slot, [&](PadParams& q) {
            std::uint32_t a = 0, b = 0;
            if (q.stretchMode == StretchMode::Off && m != StretchMode::Off && smp &&
                stretchRegion(q.sampleStart, q.sampleEnd, smp->frames(), a, b))
                q.stretchBars = stretchDefaultBars(b - a, smp->sampleRate, currentBpm(clock()));
            q.stretchMode = m;
        });
    }
    StretchInfo stretchInfoLocked(int slot) const {
        const auto k = static_cast<size_t>(slot);
        StretchInfo r = stretchInfoOf(padParams[k], sampleAt(slot), currentBpm(clock()));
        if (r.state == StretchState::Pending) {
            if (stretch[k].inst == r.key) r.state = StretchState::Ready;
            else if (stretch[k].mem) r.state = StretchState::Mem;
        }
        return r;
    }
    // Pone al dia lo que hace falta en el slot; quita el render que ya no se usa y avisa de lo que no se puede aplicar.
    StretchInfo stretchRefreshLocked(int slot, std::int64_t now) {
        const auto k = static_cast<size_t>(slot);
        StretchPad& sp = stretch[k];
        const PadParams& p = padParams[k];
        if (p.stretchMode == StretchMode::Off && !sp.render && !sp.want.src && sp.warned == StretchState::Off) return {};
        StretchInfo in = stretchInfoOf(p, sampleAt(slot), currentBpm(now));
        if (in.key != sp.want) {
            sp.want = in.key;
            sp.since = now;
            sp.mem = false;
            stretchGen[k].fetch_add(1);
        }
        if (!sp.want.src && sp.render && engine.sampler().setStretch(slot, nullptr)) {
            sp.render.reset();
            sp.inst = StretchKey();
        }
        const bool bad = in.state == StretchState::Range || in.state == StretchState::TooLong;
        if (bad && (sp.warned != in.state || sp.warnedBars != p.stretchBars)) {
            char b[64];
            if (in.state == StretchState::Range) std::snprintf(b, sizeof b, "STRETCH %s: OUT OF RANGE x%.2f", slotLabel(slot).c_str(), in.ratio);
            else std::snprintf(b, sizeof b, "STRETCH %s: MAX %.0fS", slotLabel(slot).c_str(), kStretchMaxSeconds);
            say(b);
        }
        sp.warned = bad ? in.state : StretchState::Off;
        sp.warnedBars = p.stretchBars;
        return in;
    }
    // Memoria de los renders distintos instalados, sin contar el de `skip`.
    std::size_t stretchBytesLocked(int skip) const {
        std::vector<const StretchRender*> seen;
        std::size_t n = 0;
        for (int i = 0; i < kSlots; ++i) {
            const StretchRender* r = stretch[static_cast<size_t>(i)].render.get();
            if (i == skip || !r || std::find(seen.begin(), seen.end(), r) != seen.end()) continue;
            seen.push_back(r);
            n += r->audio.data.size() * sizeof(float);
        }
        return n;
    }
    static std::size_t stretchKeyBytes(const StretchKey& k) {
        return static_cast<std::size_t>(k.len + 1.0) * static_cast<std::size_t>(k.src->channels) * sizeof(float);
    }
    // El slot necesita render ya (want distinto de lo instalado, estable y con sitio).
    bool stretchDueLocked(int slot, std::int64_t now) {
        StretchPad& sp = stretch[static_cast<size_t>(slot)];
        if (!sp.want.src || sp.want == sp.inst || now - sp.since < kStretchDebounceMs * kMs) return false;
        for (const StretchPad& o : stretch)
            if (o.render && o.inst == sp.want) {  // identico a otro pad: se comparte, no ocupa mas
                sp.mem = false;
                return true;
            }
        const bool fits = stretchBytesLocked(slot) + stretchKeyBytes(sp.want) <= kStretchMemBytes;
        if (!fits && !sp.mem) say("STRETCH " + slotLabel(slot) + ": MEM FULL");
        sp.mem = !fits;
        return fits;
    }
    // Tick de control (sin ctlMu): detecta cambios de tempo, region, sample, modo o largo y encola el render.
    void stretchTick() {
        std::lock_guard<std::mutex> lk(ctlMu);
        const std::int64_t now = clock();
        bool due = false;
        for (int i = 0; i < kSlots; ++i) {
            stretchRefreshLocked(i, now);
            if (!stretchQueued && stretchDueLocked(i, now)) due = true;
        }
        if (due) {
            stretchQueued = true;
            startWorker();
            Job j;
            j.kind = JobKind::Stretch;
            post(std::move(j));
        }
    }
    void jobStretch() {
        for (;;) {
            StretchKey key;
            std::shared_ptr<const StretchRender> r;
            std::uint32_t gen = 0;
            int slot = -1;
            {
                std::lock_guard<std::mutex> lk(ctlMu);
                const std::int64_t now = clock();
                for (int i = 0; i < kSlots && slot < 0 && workerRun.load(); ++i) {
                    stretchRefreshLocked(i, now);
                    if (stretchDueLocked(i, now)) slot = i;
                }
                if (slot < 0) {
                    stretchQueued = false;
                    return;
                }
                key = stretch[static_cast<size_t>(slot)].want;
                gen = stretchGen[static_cast<size_t>(slot)].load();
                for (const StretchPad& o : stretch)
                    if (o.render && o.inst == key) r = o.render;
            }
            if (!r) {
                const auto cancel = [this, slot, gen] { return stretchGen[static_cast<size_t>(slot)].load() != gen || !workerRun.load(); };
                try {
                    r = stretchRender(key.src, key.start, key.end, key.mode, key.len, cancel);
                } catch (const std::bad_alloc&) {
                    std::lock_guard<std::mutex> lk(ctlMu);
                    stretch[static_cast<size_t>(slot)].since = clock() + 5 * kSec;  // se reintenta mas tarde
                    say("STRETCH: MEM FULL");
                    continue;
                }
                if (!r) {  // cancelado (hay una peticion mas nueva) o no se pudo: no insistir en bucle
                    std::lock_guard<std::mutex> lk(ctlMu);
                    if (stretchGen[static_cast<size_t>(slot)].load() == gen) stretch[static_cast<size_t>(slot)].since = clock() + 5 * kSec;
                    continue;
                }
                stretchRenders.fetch_add(1);
            }
            std::lock_guard<std::mutex> lk(ctlMu);
            const std::int64_t now = clock();
            bool full = false;
            for (int i = 0; i < kSlots; ++i) {  // obsoleto = ningun pad quiere ya esta clave: se descarta
                stretchRefreshLocked(i, now);
                StretchPad& sp = stretch[static_cast<size_t>(i)];
                if (sp.want != key || sp.inst == key) continue;
                if (!engine.sampler().setStretch(i, r)) {
                    full = true;
                    break;
                }
                sp.render = r;
                sp.inst = key;
            }
            engine.sampler().collectGarbage();
            if (full) {  // cola llena: el siguiente tick lo vuelve a intentar
                stretchQueued = false;
                return;
            }
        }
    }

    // ---- Mezclador, SOLO y FX (M6.1-B; ctlMu) ----
    bool anySoloLocked() const {
        for (bool b : ctl.solo)
            if (b) return true;
        return false;
    }
    // Mute efectivo = mute del usuario o (hay algun solo y este slot no lo tiene). Solo se envia al Engine lo que cambia.
    void refreshMutesLocked() {
        const bool any = anySoloLocked();
        for (int i = 0; i < kSlots; ++i) {
            const auto k = static_cast<size_t>(i);
            const bool eff = ctl.muted[k] || (any && !ctl.solo[k]);
            if (eff != ctl.effMute[k]) {
                ctl.effMute[k] = eff;
                engine.setSlotMute(i, eff);
            }
        }
    }
    void setMuteLocked(int slot, bool m) {
        if (slot < 0 || slot >= kSlots) return;
        ctl.muted[static_cast<size_t>(slot)] = m;
        refreshMutesLocked();
        say(std::string(m ? "MUTE " : "UNMUTE ") + slotLabel(slot));
    }
    void setSoloLocked(int slot, bool on) {
        if (slot < 0 || slot >= kSlots) return;
        ctl.solo[static_cast<size_t>(slot)] = on;
        refreshMutesLocked();
        say(std::string(on ? "SOLO " : "UNSOLO ") + slotLabel(slot));
    }
    void selectChannelLocked(int slot) {  // ch de MIXER: el banco visible sigue al canal
        slot = std::min(std::max(slot, 0), kSlots - 1);
        ctl.selectedSlot = slot;
        if (slot / kPadsPerBank != bank.load()) setBankLocked(slot / kPadsPerBank);
    }
    // PadParams de MIXER por editPad (el mismo camino que PROGRAM).
    void mixVolLocked(int slot, float db) {
        editPad(slot, [&](PadParams& q) { q.gainDb = std::min(6.0f, std::max(-60.0f, std::round(db * 10.0f) / 10.0f)); });
    }
    void mixPanLocked(int slot, float pan) {
        editPad(slot, [&](PadParams& q) { q.pan = std::min(1.0f, std::max(-1.0f, std::round(pan * 50.0f) / 50.0f)); });
    }
    void mixSendLocked(int slot, int aux, float v) {
        v = std::min(1.0f, std::max(0.0f, std::round(v * 100.0f) / 100.0f));
        const int k = std::min(std::max(aux, 0), kAux - 1);
        editPad(slot, [&](PadParams& q) { q.send[k] = v; });
    }
    static float eqDbClamp(float v) { return std::min(kEqMaxDb, std::max(-kEqMaxDb, std::round(v * 10.0f) / 10.0f)); }
    // EQ parametrico del canal. band 0..3 = banda; param 0 TYPE (indice de EqType), 1 FREQ Hz (20..20000), 2 GAIN dB (+-18), 3 Q (0,3..10),
    // 4 ON (>= 0,5). band -1 = el EQ entero: param 4 = ON general (bypass si 0), param 5 = restaurar los valores por defecto.
    void mixEqLocked(int slot, int band, int param, float v) {
        if (!(v == v)) return;
        if (band == -1) {
            if (param == 4) editPad(slot, [&](PadParams& q) { q.eq.on = v >= 0.5f; });
            else if (param == 5) editPad(slot, [&](PadParams& q) { q.eq.setDefaults(); });
            return;
        }
        if (band < 0 || band >= kEqBands) return;
        editPad(slot, [&](PadParams& q) {
            EqBand& b = q.eq.band[band];
            switch (param) {
                case 0: b.type = static_cast<EqType>(std::min(kEqTypes - 1, std::max(0, static_cast<int>(std::lround(v))))); break;
                case 1: b.freq = std::min(kEqMaxHz, std::max(kEqMinHz, std::round(v * 10.0f) / 10.0f)); break;
                case 2: b.gainDb = eqDbClamp(v); break;
                case 3: b.q = std::min(kEqMaxQ, std::max(kEqMinQ, std::round(v * 100.0f) / 100.0f)); break;
                case 4: b.on = v >= 0.5f; break;
                default: break;
            }
        });
    }
    static float eqHzStep(float hz, int d, Gran g) {  // paso logaritmico: 1/12 de octava (fino 1/48, grueso 1/3)
        const double oct = pick(g, 1.0 / 12.0, 1.0 / 48.0, 1.0 / 3.0);
        const double f = static_cast<double>(kEqMinHz) * std::pow(2.0, std::log2(static_cast<double>(hz) / kEqMinHz) + d * oct);
        return static_cast<float>(std::round(std::min(static_cast<double>(kEqMaxHz), std::max(static_cast<double>(kEqMinHz), f))));
    }
    // Normalizados 0..1 del strip y del jog absoluto (FREQ y Q logaritmicos, GAIN lineal).
    static float eqFreqFromNorm(double x) { return static_cast<float>(std::round(kEqMinHz * std::pow(kEqMaxHz / kEqMinHz, std::min(1.0, std::max(0.0, x))))); }
    static double eqFreqToNorm(double hz) { return std::log(std::max(hz, static_cast<double>(kEqMinHz)) / kEqMinHz) / std::log(kEqMaxHz / kEqMinHz); }
    static float eqQFromNorm(double x) { return static_cast<float>(std::round(kEqMinQ * std::pow(kEqMaxQ / kEqMinQ, std::min(1.0, std::max(0.0, x))) * 100.0) / 100.0); }
    static double eqQToNorm(double q) { return std::log(std::max(q, static_cast<double>(kEqMinQ)) / kEqMinQ) / std::log(kEqMaxQ / kEqMinQ); }
    static float eqGainFromNorm(double x) { return static_cast<float>(std::round((-kEqMaxDb + std::min(1.0, std::max(0.0, x)) * 2.0 * kEqMaxDb) * 2.0) / 2.0); }
    static std::string eqQText(float q) { return fmt("%.2f", static_cast<double>(q)); }
    int eqBandLocked() const { return std::min(std::max(ctl.eqBand, 0), kEqBands - 1); }
    static std::string eqDbText(float v) {  // "+3.5", "-15", "+0"
        std::string s = fmt("%+.1f", static_cast<double>(v));
        if (s.size() > 2 && s.compare(s.size() - 2, 2, ".0") == 0) s.resize(s.size() - 2);
        return s;
    }
    static std::string eqHzText(float hz) { return hz < 1000.0f ? fmt("%.0f", static_cast<double>(hz)) : fmt("%.1fk", static_cast<double>(hz) / 1000.0); }
    static std::string eqHzField(float hz) { return hz < 1000.0f ? fmt("%.0fHz", static_cast<double>(hz)) : fmt("%.2fkHz", static_cast<double>(hz) / 1000.0); }

    void pgmVolLocked(int bk, float db) {
        if (bk < 0 || bk >= kBanks) return;
        db = std::min(6.0f, std::max(-60.0f, std::round(db * 10.0f) / 10.0f));
        ctl.mx.pgmVol[bk] = db;
        engine.setProgramVolDb(bk, db);
    }
    void auxReturnLocked(int aux, float db) {
        if (aux < 0 || aux >= kAux) return;
        db = std::min(6.0f, std::max(-60.0f, std::round(db * 10.0f) / 10.0f));
        ctl.mx.auxRet[aux] = db;
        engine.setAuxReturnDb(aux, db);
    }
    // Re-aplica TODO el estado del mezclador de ctl al Engine (cadenas, retornos, vol de programas): tras prepare() y al cargar.
    void applyMixAllLocked() { applyMix(engine, ctl.mx); }

    // ---- Destino de la pagina FX ----
    // Orden de los tipos en el campo `type` (el mismo que los chips de la tablet).
    // M8: los 12 tipos, en el orden de los chips de la tablet.
    static constexpr FxType kFxOrder[kFxTypeCount] = {FxType::Off,   FxType::Eq,     FxType::Geq10, FxType::Geq31,  FxType::Comp,   FxType::Limit,
                                                       FxType::Filter, FxType::Drive, FxType::Chorus, FxType::Delay, FxType::Reverb, FxType::Vinyl};
    static int fxOrderIndex(FxType t) {
        for (int i = 0; i < kFxTypeCount; ++i)
            if (kFxOrder[i] == t) return i;
        return 0;
    }
    static constexpr int kFxMixIdx = kFxParams;  // M8: fxSetParam(index = 32) es el mix
    static bool isGeqType(FxType t) { return t == FxType::Geq10 || t == FxType::Geq31; }
    // Pagina activa (1..fxPageCount) del slot.
    int fxPageLocked(int chain, int slot) const {
        if (chain < 0 || chain >= kChains || slot < 0 || slot >= kFxMaxSlots) return 1;
        const int pc = std::max(1, fxPageCount(ctl.mx.fxc[chain][slot].type));
        return std::min(std::max(ctl.fxPage[chain][slot] + 1, 1), pc);
    }
    void setFxPageLocked(int chain, int slot, int page) {
        if (chain < 0 || chain >= kChains || slot < 0 || slot >= chainSlots(chain)) return;
        const int pc = std::max(1, fxPageCount(ctl.mx.fxc[chain][slot].type));
        ctl.fxPage[chain][slot] = std::min(std::max(page, 1), pc) - 1;
    }
    // GEQ: banda efectiva (0..n-1) para el tipo, y el texto "1k +3.5dB" de la banda (o "OUT +0.0dB" con idx = n).
    int geqBandLocked(FxType t) const { return std::min(std::max(ctl.geqBand, 0), std::max(fxGeqBands(t), 1) - 1); }
    static double geqDbOf(float p) { return (static_cast<double>(p) - 0.5) * 24.0; }
    static std::string geqBandText(const FxParams& fp, int band) {
        const double hz = static_cast<double>(fxGeqBandHz(fp.type, band));
        char b[40];
        if (hz >= 1000.0) std::snprintf(b, sizeof b, "%gk %+.1fdB", hz / 1000.0, geqDbOf(fp.p[band]));
        else std::snprintf(b, sizeof b, "%g %+.1fdB", hz, geqDbOf(fp.p[band]));
        return b;
    }
    // Paginas genericas del slot con foco (los GEQ tienen su propia vista: 1) y cambio de pagina con SHIFT + < >.
    int fxPagesHereLocked() const {
        const FxType t = ctl.mx.fxc[fxChainLocked()][fxSlotLocked()].type;
        return isGeqType(t) ? 1 : fxPageCount(t);
    }
    void fxPageDeltaLocked(int d) {
        const int c = fxChainLocked(), s = fxSlotLocked();
        const int before = fxPageLocked(c, s);
        setFxPageLocked(c, s, before + d);
        const int now = fxPageLocked(c, s);
        say("PAGE " + std::to_string(now) + "/" + std::to_string(fxPageCount(ctl.mx.fxc[c][s].type)));
    }
    // El destino con foco de la pagina FX es un GEQ.
    bool fxGeqActiveLocked() const { return isGeqType(ctl.mx.fxc[fxChainLocked()][fxSlotLocked()].type); }
    // Suma deltaDb (redondeado a 0,1 dB, +-12) al parametro idx de un GEQ (banda u OUT).
    void geqGainLocked(int chain, int slot, int idx, double deltaDb) {
        const double db = std::min(12.0, std::max(-12.0, std::round((geqDbOf(ctl.mx.fxc[chain][slot].p[idx]) + deltaDb) * 10.0) / 10.0));
        setFxParamLocked(chain, slot, idx, db == 0.0 ? 0.5f : static_cast<float>(0.5 + db / 24.0));
    }
    // Banda elegida (pad, jog con SHIFT, tablet): se recorta al GEQ del destino y el foco pasa al campo `band`.
    void geqSelectBandLocked(int band, bool focusIt) {
        const FxType t = ctl.mx.fxc[fxChainLocked()][fxSlotLocked()].type;
        const int n = std::max(fxGeqBands(t), 1);
        ctl.geqBand = std::min(std::max(band, 0), n - 1);
        if (focusIt && isGeqType(t)) {
            const int i = fieldIndex(Mode::Fx, "band");
            ctl.focus[static_cast<size_t>(Mode::Fx)] = i;
        }
    }
    static const char* locName(int l) {
        static const char* const n[4] = {"PAD", "PGM", "AUX", "MST"};
        return n[std::min(std::max(l, 0), 3)];
    }
    // chain del destino: PAD sigue al pad seleccionado.
    int fxChainLocked() const {
        switch (ctl.fxLoc) {
            case 0: return std::min(std::max(ctl.selectedSlot, 0), kSlots - 1);
            case 1: return kChainPgm0 + std::min(std::max(ctl.fxPgm, 0), kBanks - 1);
            case 3: return kChainMaster;
            default: return kChainAux0 + std::min(std::max(ctl.fxAux, 0), kAux - 1);
        }
    }
    int fxSlotLocked() const { return std::min(std::max(ctl.fxSlot, 0), chainSlots(fxChainLocked()) - 1); }
    static std::string chainLabel(int chain) {
        if (chain < kChainPgm0) return "PAD " + slotLabel(chain);
        if (chain < kChainAux0) return std::string("PGM ") + static_cast<char>('A' + chain - kChainPgm0);
        if (chain < kChainMaster) return std::string("AUX ") + static_cast<char>('A' + chain - kChainAux0);
        return "MASTER";
    }
    void setFxLocLocked(int l) {
        ctl.fxLoc = std::min(std::max(l, 0), 3);
        ctl.fxSlot = fxSlotLocked();
    }
    void fxSelectLocked(int chain, int slot) {
        if (chain < 0 || chain >= kChains) return;
        if (chain < kChainPgm0) {
            ctl.fxLoc = 0;
            selectChannelLocked(chain);
        } else if (chain < kChainAux0) {
            ctl.fxLoc = 1;
            ctl.fxPgm = chain - kChainPgm0;
        } else if (chain < kChainMaster) {
            ctl.fxLoc = 2;
            ctl.fxAux = chain - kChainAux0;
        } else {
            ctl.fxLoc = 3;
        }
        ctl.fxSlot = std::min(std::max(slot, 0), chainSlots(chain) - 1);
    }

    // Cambiar de tipo carga los valores de arranque del tipo; el mix se conserva si el slot ya tenia un efecto.
    // false (y aviso) si la direccion no vale o la reserva de 24 efectos esta llena: no cambia nada.
    bool setFxTypeLocked(int chain, int slot, FxType t) {
        if (chain < 0 || chain >= kChains || slot < 0 || slot >= chainSlots(chain)) return false;
        if (static_cast<int>(t) < 0 || static_cast<int>(t) >= kFxTypeCount) return false;
        FxParams& cur = ctl.mx.fxc[chain][slot];
        if (cur.type == t) return true;
        FxParams np = fxDefaults(t);
        if (cur.type != FxType::Off && t != FxType::Off) np.mix = cur.mix;
        if (!engine.setFx(chain, slot, np)) {
            say("FX FULL " + std::to_string(kFxPool) + "/" + std::to_string(kFxPool));
            return false;
        }
        cur = np;
        ctl.fxPage[chain][slot] = 0;  // M8: un tipo nuevo empieza en su pagina 1 (y un GEQ en la banda 1)
        if (isGeqType(t)) ctl.geqBand = 0;
        say("FX " + chainLabel(chain) + " " + std::to_string(slot + 1) + ": " + fxTypeName(t));
        return true;
    }
    // index 0..31 = p, 32 (kFxMixIdx) = mix. Los escalonados se ajustan al paso mas cercano.
    void setFxParamLocked(int chain, int slot, int index, float v) {
        if (chain < 0 || chain >= kChains || slot < 0 || slot >= chainSlots(chain) || index < 0 || index > kFxMixIdx) return;
        v = !(v > 0.0f) ? 0.0f : (v > 1.0f ? 1.0f : v);
        FxParams np = ctl.mx.fxc[chain][slot];
        if (index == kFxMixIdx) {
            np.mix = v;
        } else {
            const int n = fxParamSteps(np.type, index);
            if (n > 1) v = static_cast<float>(std::lround(static_cast<double>(v) * (n - 1))) / static_cast<float>(n - 1);
            np.p[index] = v;
        }
        if (engine.setFx(chain, slot, np)) ctl.mx.fxc[chain][slot] = np;
    }
    void stepFxParamLocked(int chain, int slot, int i, int d, Gran g) {
        const FxParams cur = ctl.mx.fxc[chain][slot];
        const int n = fxParamSteps(cur.type, i);
        float v;
        if (n > 1) {  // escalonado: de paso en paso (el grueso salta 4)
            const int idx = std::min(std::max(static_cast<int>(std::lround(cur.p[i] * (n - 1))) + enumStep(d, g), 0), n - 1);
            v = static_cast<float>(idx) / static_cast<float>(n - 1);
        } else {
            const int pm = static_cast<int>(std::lround(cur.p[i] * 1000.0f)) + d * pick(g, 20, 5, 100);
            v = static_cast<float>(std::min(std::max(pm, 0), 1000)) / 1000.0f;
        }
        setFxParamLocked(chain, slot, i, v);
    }
    // Intercambia dos slots de la cadena (Engine con fundido + el espejo de ctl). No toca la seleccion.
    bool swapFxLocked(int chain, int a, int b) {
        if (chain < 0 || chain >= kChains) return false;
        if (!engine.swapFx(chain, a, b)) return false;
        std::swap(ctl.mx.fxc[chain][a], ctl.mx.fxc[chain][b]);
        std::swap(ctl.fxPage[chain][a], ctl.fxPage[chain][b]);
        return true;
    }
    // Vol o retorno del destino: PAD = vol del pad, PGM = vol del programa, AUX = retorno, MASTER = vol master (entero).
    float fxReturnLocked(int chain) const {
        if (chain < kChainPgm0) return padParams[static_cast<size_t>(chain)].gainDb;
        if (chain < kChainAux0) return ctl.mx.pgmVol[chain - kChainPgm0];
        if (chain < kChainMaster) return ctl.mx.auxRet[chain - kChainAux0];
        return static_cast<float>(ctl.volDb);
    }
    void setFxReturnChainLocked(int chain, float db) {
        if (chain < kChainPgm0) mixVolLocked(chain, db);
        else if (chain < kChainAux0) pgmVolLocked(chain - kChainPgm0, db);
        else if (chain < kChainMaster) auxReturnLocked(chain - kChainAux0, db);
        else setVolDb(static_cast<int>(std::lround(db)));
    }

    // ---- BEAT FX (M7 §4) ----
    // Efectos cuyo strip es el wet (el resto usa el strip como ctl propio: duracion, posicion, profundidad...).
    static bool bfCtlIsWet(BeatFxId id) {
        switch (id) {
            case BeatFxId::Rep4: case BeatFxId::Rep8: case BeatFxId::Rep16: case BeatFxId::Rep32: case BeatFxId::Rep16T:
            case BeatFxId::Rev: case BeatFxId::Half: case BeatFxId::Chop: return true;
            default: return false;
        }
    }
    // El pendiente "principal": el ultimo pad pedido si sigue pendiente; si no, el de mayor id pendiente.
    int bfPendingIdLocked(std::uint32_t mask) const {
        if (mask == 0) return -1;
        if (ctl.bfReq >= 0) {
            const int id = static_cast<int>(bfIdOf(ctl.bfReq));
            if (id > 0 && (mask >> id & 1u)) return id;
        }
        for (int id = kBeatFxCount - 1; id > 0; --id)
            if (mask >> id & 1u) return id;
        return -1;
    }
    static BeatFxId bfIdOf(int enc) { return enc >= 16 ? beatFxForPad2(enc - 16) : beatFxForPad(enc); }
    bool bfLooperOnLocked() const {
        for (int p : ctl.bfOn)
            if (bfIdOf(p) == BeatFxId::Looper) return true;
        return false;
    }
    // Pagina mostrada: la activa o, con SHIFT mantenido, la otra (momentaneo).
    int bfShownPageLocked() const { return (ctl.bfPageSel == 2) != shift.load() ? 2 : 1; }
    bool bfLatchedHasLocked(int pad) const { return std::find(ctl.bfLatchedV.begin(), ctl.bfLatchedV.end(), pad) != ctl.bfLatchedV.end(); }
    void bfStartLocked(int pad) {
        ctl.bfOn.erase(std::remove(ctl.bfOn.begin(), ctl.bfOn.end(), pad), ctl.bfOn.end());
        ctl.bfOn.push_back(pad);
        ctl.bfReq = pad;
        engine.beatFxStart(bfIdOf(pad), beatFxQuantTicks(ctl.bfQuant));
    }
    // MULTI: saca solo el efecto de ese pad (los demas siguen).
    void bfStopOneLocked(int pad) {
        ctl.bfOn.erase(std::remove(ctl.bfOn.begin(), ctl.bfOn.end(), pad), ctl.bfOn.end());
        ctl.bfReq = ctl.bfOn.empty() ? -1 : ctl.bfOn.back();
        engine.beatFxStop(bfIdOf(pad));
    }
    void bfStopLocked() {
        ctl.bfReq = -1;
        ctl.bfOn.clear();
        engine.beatFxStopAll();
    }
    void bfPadDownLocked(int pad) {
        if (pad < 0 || pad > 31) return;
        if (pad >= 16 && !beatFxPad2Used(pad - 16)) return;  // pagina 2: los pads vacios no hacen nada
        if (pad == 0 || pad == 16) {  // OFF: suelta todo (mantenidos y enganchados)
            ctl.bfHeld.clear();
            ctl.bfLatchedV.clear();
            bfStopLocked();
            return;
        }
        if (std::find(ctl.bfHeld.begin(), ctl.bfHeld.end(), pad) != ctl.bfHeld.end()) return;  // ya pulsado
        ctl.bfHeld.push_back(pad);
        if (ctl.bfMulti) {  // cada pad es independiente: mantener, o enganchar con latch (sin la pila de "vuelve al anterior")
            if (ctl.bfLatch) {
                if (bfLatchedHasLocked(pad)) {
                    ctl.bfLatchedV.erase(std::remove(ctl.bfLatchedV.begin(), ctl.bfLatchedV.end(), pad), ctl.bfLatchedV.end());
                    bfStopOneLocked(pad);
                } else {
                    ctl.bfLatchedV.push_back(pad);
                    bfStartLocked(pad);
                }
            } else {
                bfStartLocked(pad);
            }
            return;
        }
        if (ctl.bfLatch) {  // sin MULTI: un solo efecto, el ultimo gana
            if (!ctl.bfLatchedV.empty() && ctl.bfLatchedV.back() == pad) {  // el mismo pad lo suelta
                ctl.bfLatchedV.clear();
                bfStopLocked();
            } else {
                ctl.bfLatchedV.assign(1, pad);
                bfStartLocked(pad);
            }
        } else {
            bfStartLocked(pad);
        }
    }
    void bfPadUpLocked(int pad) {
        const auto it = std::find(ctl.bfHeld.begin(), ctl.bfHeld.end(), pad);
        if (it == ctl.bfHeld.end()) return;
        ctl.bfHeld.erase(it);
        if (ctl.bfLatch) return;  // enganchado: soltar el pad no hace nada
        if (ctl.bfMulti) {
            bfStopOneLocked(pad);
            return;
        }
        if (!ctl.bfHeld.empty()) bfStartLocked(ctl.bfHeld.back());  // vuelve al anterior que siga pulsado
        else bfStopLocked();
    }
    void bfSetQuantLocked(int i) { ctl.bfQuant = std::min(std::max(i, 0), 4); }
    void bfSetLenLocked(int i) {
        ctl.bfLen = std::min(std::max(i, 0), kLooperLenCount - 1);
        engine.setBeatFxLen(ctl.bfLen);
    }
    void bfSetLatchLocked(bool on) {
        if (on == ctl.bfLatch) return;
        if (!ctl.bfHeld.empty() || !ctl.bfLatchedV.empty()) bfStopLocked();  // cambiar de modo suelta el efecto
        ctl.bfHeld.clear();
        ctl.bfLatchedV.clear();
        ctl.bfLatch = on;
    }
    // MULTI ON/OFF: cambiarlo suelta todo (vuelve a un solo efecto o a la cadena en paralelo desde cero).
    void bfSetMultiLocked(bool on) {
        if (on == ctl.bfMulti) return;
        ctl.bfHeld.clear();
        ctl.bfLatchedV.clear();
        bfStopLocked();
        ctl.bfMulti = on;
        engine.setBeatFxMulti(on);
    }
    // Pagina activa (BANK A = 1, BANK B = 2). Los efectos que suenan siguen sonando; cada pad se suelta en la pagina en que se pulso.
    void bfSetPageLocked(int page) { ctl.bfPageSel = page == 2 ? 2 : 1; }
    void bfSetWetLocked(float w) {
        ctl.bfWet = !(w > 0.0f) ? 0.0f : (w > 1.0f ? 1.0f : w);
        engine.setBeatFxWet(ctl.bfWet);
    }
    // Strip en BEAT FX: siempre a ctl (lo aplica el Engine al ultimo efecto pulsado) y, con un efecto cuyo strip es el wet, tambien al wet.
    void bfCtlLocked(float x, bool touching) {
        x = !(x > 0.0f) ? 0.0f : (x > 1.0f ? 1.0f : x);
        ctl.bfCtlX = x;
        ctl.bfCtlTouch = touching;
        engine.setBeatFxCtl(x, touching);
        if (touching && ctl.bfReq >= 0 && bfCtlIsWet(bfIdOf(ctl.bfReq))) bfSetWetLocked(x);
    }
    // Salir del modo: lo enganchado sigue sonando; lo mantenido se para (los pads soltados despues ya no cuentan).
    void bfLeaveLocked() {
        const bool held = !ctl.bfHeld.empty();
        ctl.bfHeld.clear();
        ctl.bfDownEnc.fill(-1);
        ctl.bfCtlTouch = false;
        if (ctl.bfMulti) {
            const std::vector<int> on = ctl.bfOn;
            for (int pad : on)
                if (!bfLatchedHasLocked(pad)) bfStopOneLocked(pad);
        } else if (held && ctl.bfLatchedV.empty()) {
            bfStopLocked();
        }
    }
    // Proyecto nuevo / cargado: BEAT FX parado y sin pads mantenidos.
    void bfResetLocked() {
        ctl.bfHeld.clear();
        ctl.bfLatchedV.clear();
        bfStopLocked();
    }
    void beatFxFields(std::vector<Field>& f) {
        {
            Field x = mk("quant", "Quant", beatFxQuantName(ctl.bfQuant));
            x.adjust = [this](int d, Gran g) { bfSetQuantLocked(ctl.bfQuant + enumStep(d, g)); };
            x.setDefault = [this] { bfSetQuantLocked(1); };
            x.norm = [this](double v) { bfSetQuantLocked(std::min(4, static_cast<int>(v * 5))); };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("latch", "Latch", ctl.bfLatch ? "ON" : "OFF");
            x.adjust = [this](int d, Gran) { bfSetLatchLocked(d > 0); };
            x.setDefault = [this] { bfSetLatchLocked(false); };
            x.enter = [this] { bfSetLatchLocked(!ctl.bfLatch); };
            x.norm = [this](double v) { bfSetLatchLocked(v >= 0.5); };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("wet", "Wet", fmt("%.0f%%", static_cast<double>(ctl.bfWet) * 100.0));
            x.adjust = [this](int d, Gran g) {
                const int pc = static_cast<int>(std::lround(ctl.bfWet * 100.0f)) + d * pick(g, 5, 1, 25);
                bfSetWetLocked(static_cast<float>(std::min(100, std::max(0, pc))) / 100.0f);
            };
            x.setDefault = [this] { bfSetWetLocked(1.0f); };
            x.norm = [this](double v) { bfSetWetLocked(static_cast<float>(std::round(v * 100.0) / 100.0)); };
            f.push_back(std::move(x));
        }
        {  // longitud del LOOPER (con el LOOPER activo el jog la cambia directamente, tenga el foco que tenga)
            Field x = mk("len", "Len", beatFxLenName(ctl.bfLen));
            x.adjust = [this](int d, Gran g) { bfSetLenLocked(ctl.bfLen + enumStep(d, g)); };
            x.setDefault = [this] { bfSetLenLocked(2); };
            x.norm = [this](double v) { bfSetLenLocked(std::min(kLooperLenCount - 1, static_cast<int>(v * kLooperLenCount))); };
            f.push_back(std::move(x));
        }
    }

    // ---- Touch strip asignable (FX) y THROW (M7 §4b) ----
    bool tgValid(const StripTgt& t) const {
        switch (t.kind) {
            case kTgFxParam: return t.a >= 0 && t.a < kChains && t.b >= 0 && t.b < chainSlots(t.a) && t.c >= 0 && t.c <= kFxMixIdx;
            case kTgAuxRet: return t.a >= 0 && t.a < kAux;
            case kTgPgmVol: return t.a >= 0 && t.a < kBanks;
            case kTgMasterVol: return true;
            case kTgPadVol:
            case kTgPadPan: return t.a >= 0 && t.a < kSlots;
            case kTgPadSend: return t.a >= 0 && t.a < kSlots && t.b >= 0 && t.b < kAux;
            case kTgPadEq: return t.a >= 0 && t.a < kSlots && t.b >= 0 && t.b < kEqBands && t.c >= 1 && t.c <= 3;
            default: return false;
        }
    }
    // Valor nativo del destino (dB, -1..1, 0..1, Hz...).
    float tgGet(const StripTgt& t) const {
        switch (t.kind) {
            case kTgFxParam: return t.c == kFxMixIdx ? ctl.mx.fxc[t.a][t.b].mix : ctl.mx.fxc[t.a][t.b].p[t.c];
            case kTgAuxRet: return ctl.mx.auxRet[t.a];
            case kTgPgmVol: return ctl.mx.pgmVol[t.a];
            case kTgMasterVol: return static_cast<float>(ctl.volDb);
            case kTgPadVol: return padParams[static_cast<size_t>(t.a)].gainDb;
            case kTgPadPan: return padParams[static_cast<size_t>(t.a)].pan;
            case kTgPadSend: return padParams[static_cast<size_t>(t.a)].send[t.b];
            case kTgPadEq: {
                const EqBand& e = padParams[static_cast<size_t>(t.a)].eq.band[t.b];
                return t.c == 1 ? e.freq : (t.c == 2 ? e.gainDb : e.q);
            }
            default: return 0.0f;
        }
    }
    // Mismos caminos que los campos (proyecto, dirty y undo se comportan igual).
    void tgSet(const StripTgt& t, float v) {
        switch (t.kind) {
            case kTgFxParam: setFxParamLocked(t.a, t.b, t.c, v); break;
            case kTgAuxRet: auxReturnLocked(t.a, v); break;
            case kTgPgmVol: pgmVolLocked(t.a, v); break;
            case kTgMasterVol: setVolDb(static_cast<int>(std::lround(v))); break;
            case kTgPadVol: mixVolLocked(t.a, v); break;
            case kTgPadPan: mixPanLocked(t.a, v); break;
            case kTgPadSend: mixSendLocked(t.a, t.b, v); break;
            case kTgPadEq: mixEqLocked(t.a, t.b, t.c, v); break;
            default: break;
        }
    }
    float tgFromNorm(const StripTgt& t, double x) const {
        x = std::min(std::max(x, 0.0), 1.0);
        switch (t.kind) {
            case kTgFxParam:
            case kTgPadSend: return static_cast<float>(x);
            case kTgAuxRet:
            case kTgPgmVol:
            case kTgPadVol: return static_cast<float>(std::round(-60.0 + x * 66.0));
            case kTgMasterVol: return static_cast<float>(std::round(-40.0 + x * 46.0));
            case kTgPadPan: return static_cast<float>(std::round(-50.0 + x * 100.0) / 50.0);
            case kTgPadEq:
                return t.c == 1 ? eqFreqFromNorm(x) : (t.c == 2 ? eqGainFromNorm(x) : eqQFromNorm(x));
            default: return 0.0f;
        }
    }
    double tgToNorm(const StripTgt& t) const {
        const double v = tgGet(t);
        double x = 0.0;
        switch (t.kind) {
            case kTgFxParam:
            case kTgPadSend: x = v; break;
            case kTgAuxRet:
            case kTgPgmVol:
            case kTgPadVol: x = (v + 60.0) / 66.0; break;
            case kTgMasterVol: x = (v + 40.0) / 46.0; break;
            case kTgPadPan: x = (v + 1.0) / 2.0; break;
            case kTgPadEq: x = t.c == 1 ? eqFreqToNorm(v) : (t.c == 2 ? (v + kEqMaxDb) / (2.0 * kEqMaxDb) : eqQToNorm(v)); break;
            default: break;
        }
        return std::min(std::max(x, 0.0), 1.0);
    }
    std::string tgText(const StripTgt& t) const {
        if (!tgValid(t)) return std::string();
        static const char* const eq[4] = {"", "FREQ", "GAIN", "Q"};
        switch (t.kind) {
            case kTgFxParam: {
                const FxParams& fp = ctl.mx.fxc[t.a][t.b];
                std::string nm = t.c == kFxMixIdx ? std::string("MIX") : upperAscii(fxParamName(fp.type, t.c));
                if (nm.empty()) nm = "P" + std::to_string(t.c + 1);
                return chainLabel(t.a) + (t.b > 0 ? " " + std::to_string(t.b + 1) : std::string()) + " " + nm;
            }
            case kTgAuxRet: return chainLabel(kChainAux0 + t.a) + " RET";
            case kTgPgmVol: return chainLabel(kChainPgm0 + t.a) + " VOL";
            case kTgMasterVol: return "MASTER VOL";
            case kTgPadVol: return chainLabel(t.a) + " VOL";
            case kTgPadPan: return chainLabel(t.a) + " PAN";
            case kTgPadSend: return chainLabel(t.a) + " SEND " + static_cast<char>('A' + t.b);
            case kTgPadEq: return chainLabel(t.a) + " EQ" + std::to_string(t.b + 1) + " " + eq[t.c];
            default: return std::string();
        }
    }
    // Campo con foco de MIXER o FX -> destino asignable (false si no es numerico).
    bool tgFromFocus(StripTgt& out) {
        out = StripTgt();
        if (ctl.mode != Mode::Mixer && ctl.mode != Mode::Fx) return false;
        const auto f = buildFields(ctl.mode);
        const int i = ctl.focus[static_cast<size_t>(ctl.mode)];
        if (i < 0 || i >= static_cast<int>(f.size())) return false;
        const std::string& id = f[static_cast<size_t>(i)].id;
        if (ctl.mode == Mode::Mixer) {
            const int s = ctl.selectedSlot;
            if (id == "vol") out = {kTgPadVol, s, 0, 0};
            else if (id == "pan") out = {kTgPadPan, s, 0, 0};
            else if (id == "snda" || id == "sndb" || id == "sndc" || id == "sndd") out = {kTgPadSend, s, id[3] - 'a', 0};
            else if (id == "eqfrq") out = {kTgPadEq, s, eqBandLocked(), 1};
            else if (id == "eqgain") out = {kTgPadEq, s, eqBandLocked(), 2};
            else if (id == "eqq") out = {kTgPadEq, s, eqBandLocked(), 3};
        } else {
            const int chain = fxChainLocked(), sl = fxSlotLocked();
            const FxParams& fp = ctl.mx.fxc[chain][sl];
            if (id.size() == 2 && id[0] == 'p' && id[1] >= '1' && id[1] <= '4') {
                // M8: el de la pagina activa (posicion de presentacion -> indice almacenado; COMP: THR RATIO ATK REL | GAIN KNEE)
                const int k = fxParamAt(fp.type, (fxPageLocked(chain, sl) - 1) * kFxPageParams + (id[1] - '1'));
                if (fp.type != FxType::Off && fxParamName(fp.type, k)[0] != 0) out = {kTgFxParam, chain, sl, k};
            } else if (id == "band") {
                if (isGeqType(fp.type)) out = {kTgFxParam, chain, sl, geqBandLocked(fp.type)};
            } else if (id == "out") {
                if (isGeqType(fp.type)) out = {kTgFxParam, chain, sl, fxGeqBands(fp.type)};
            } else if (id == "mix") {
                if (fp.type != FxType::Off) out = {kTgFxParam, chain, sl, kFxMixIdx};
            } else if (id == "ret") {
                if (chain < kChainPgm0) out = {kTgPadVol, chain, 0, 0};
                else if (chain < kChainAux0) out = {kTgPgmVol, chain - kChainPgm0, 0, 0};
                else if (chain < kChainMaster) out = {kTgAuxRet, chain - kChainAux0, 0, 0};
                else out = {kTgMasterVol, 0, 0, 0};
            }
        }
        return out.kind != 0;
    }
    // SHIFT + tocar el strip en MIXER / FX: asigna el campo con foco y pasa el strip a FX.
    void stripLearnLocked() {
        StripTgt t;
        if (!tgFromFocus(t)) {
            say("STRIP: NO ASIGNABLE");
            return;
        }
        finishRampLocked();
        ctl.fxTouching = false;
        ctl.stripTarget = t;
        ctl.strip = StripMode::Fx;
        ctl.lastCutMsg.clear();
        say("STRIP: " + tgText(t));
    }
    // ---- Rampas de vuelta (SPRING 150 ms, THROW 100 ms): las avanza el tick de control (UI o trabajador), nunca el audio ----
    void startRampLocked(std::vector<RampItem> items, std::int64_t ms) {
        finishRampLocked();
        if (items.empty()) return;
        ctl.ramp = std::move(items);
        ctl.rampT0 = clock();
        ctl.rampDur = ms * kMs;
        rampOn = true;
    }
    void finishRampLocked() {
        for (const RampItem& r : ctl.ramp) tgSet(r.t, r.to);
        ctl.ramp.clear();
        rampOn = false;
    }
    void rampTickLocked(std::int64_t now) {
        if (ctl.ramp.empty()) {
            rampOn = false;
            return;
        }
        const double f = ctl.rampDur > 0 ? static_cast<double>(now - ctl.rampT0) / static_cast<double>(ctl.rampDur) : 1.0;
        if (f >= 1.0) {
            finishRampLocked();
            return;
        }
        for (const RampItem& r : ctl.ramp) tgSet(r.t, r.from + (r.to - r.from) * static_cast<float>(std::max(f, 0.0)));
    }
    // Se suelta el dedo del strip (o se cambia de modo / se desconecta): vuelven SPRING y THROW, y BEAT FX deja de "tocar".
    void stripReleaseLocked() {
        ctl.bfCtlTouch = false;
        if (ctl.mode == Mode::BeatFx) engine.setBeatFxCtl(ctl.bfCtlX, false);
        if (ctl.fxTouching) {
            ctl.fxTouching = false;
            if (ctl.stripSpring && tgValid(ctl.stripTarget)) {
                RampItem r;
                r.t = ctl.stripTarget;
                r.from = tgGet(r.t);
                r.to = ctl.fxBefore;
                startRampLocked({r}, kSpringMs);
            }
        }
        if (!ctl.throwSaved.empty()) {
            std::vector<RampItem> items;
            for (const ThrowSaved& ts : ctl.throwSaved) {
                RampItem r;
                r.t = StripTgt{kTgPadSend, ts.slot, ts.aux, 0};
                r.from = tgGet(r.t);
                r.to = ts.prior;
                items.push_back(r);
            }
            ctl.throwSaved.clear();
            startRampLocked(std::move(items), kThrowMs);
        }
    }
    void stripFxApplyLocked(double x) {
        if (!tgValid(ctl.stripTarget)) return;
        if (!ctl.fxTouching) {
            finishRampLocked();
            ctl.fxTouching = true;
            ctl.fxBefore = tgGet(ctl.stripTarget);
        }
        tgSet(ctl.stripTarget, tgFromNorm(ctl.stripTarget, x));
        showStripPos(static_cast<int>(std::lround(tgToNorm(ctl.stripTarget) * 8.0)), 1);
    }
    void stripThrowApplyLocked(double x) {
        const int aux = std::min(std::max(ctl.throwAux, 0), kAux - 1);
        std::vector<int> slots;
        if (shift.load()) {
            for (int i = 0; i < kPadsPerBank; ++i) slots.push_back(bank.load() * kPadsPerBank + i);
        } else {
            slots.push_back(ctl.selectedSlot);
        }
        for (int s : slots) {
            bool known = false;
            for (const ThrowSaved& ts : ctl.throwSaved)
                if (ts.slot == s && ts.aux == aux) known = true;
            if (known) continue;
            if (ctl.throwSaved.empty()) finishRampLocked();
            ThrowSaved ts;
            ts.slot = s;
            ts.aux = aux;
            ts.prior = padParams[static_cast<size_t>(s)].send[aux];
            ctl.throwSaved.push_back(ts);
        }
        for (int s : slots) mixSendLocked(s, aux, static_cast<float>(x));
        showStripPos(static_cast<int>(std::lround(x * 8.0)), 1);
    }

    // Pagina MIXER: canal (el pad seleccionado) con vol, pan, 4 envios, EQ parametrico de 4 bandas, mute y solo.
    void mixerFields(std::vector<Field>& f) {
        const int s = ctl.selectedSlot;
        const PadParams p = padParams[static_cast<size_t>(s)];
        {
            Field x = mk("ch", "Ch", slotLabel(s));
            x.adjust = [this](int d, Gran g) { selectChannelLocked(ctl.selectedSlot + d * pick(g, 1, 1, 16)); };
            x.norm = [this](double v) { selectChannelLocked(std::min(kSlots - 1, static_cast<int>(v * kSlots))); };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("vol", "Vol", fmt("%+.1fdB", p.gainDb));
            x.adjust = [this, s](int d, Gran g) {
                mixVolLocked(s, padParams[static_cast<size_t>(s)].gainDb + static_cast<float>(d) * pick(g, 1.0f, 0.1f, 10.0f));
            };
            x.setDefault = [this, s] { mixVolLocked(s, 0.0f); };
            x.norm = [this, s](double v) { mixVolLocked(s, static_cast<float>(std::round(-60.0 + v * 66.0))); };
            f.push_back(std::move(x));
        }
        {
            const int u = static_cast<int>(std::lround(p.pan * 50.0));
            Field x = mk("pan", "Pan", u == 0 ? std::string("C") : (u < 0 ? "L" : "R") + std::to_string(std::abs(u)));
            x.adjust = [this, s](int d, Gran g) {
                const int cu = static_cast<int>(std::lround(padParams[static_cast<size_t>(s)].pan * 50.0));
                mixPanLocked(s, static_cast<float>(std::min(50, std::max(-50, cu + d * pick(g, 2, 1, 20)))) / 50.0f);
            };
            x.setDefault = [this, s] { mixPanLocked(s, 0.0f); };
            x.norm = [this, s](double v) { mixPanLocked(s, static_cast<float>(std::round(-50.0 + v * 100.0)) / 50.0f); };
            f.push_back(std::move(x));
        }
        static const char* const sid[kAux] = {"snda", "sndb", "sndc", "sndd"};
        static const char* const slab[kAux] = {"SndA", "SndB", "SndC", "SndD"};
        for (int a = 0; a < kAux; ++a) {
            Field x = mk(sid[a], slab[a], fmt("%.0f%%", static_cast<double>(p.send[a]) * 100.0));
            x.adjust = [this, s, a](int d, Gran g) {
                const PadParams& q = padParams[static_cast<size_t>(s)];
                const int pc = static_cast<int>(std::lround(q.send[a] * 100.0f)) + d * pick(g, 5, 1, 25);
                mixSendLocked(s, a, static_cast<float>(std::min(100, std::max(0, pc))) / 100.0f);
            };
            x.setDefault = [this, s, a] { mixSendLocked(s, a, 0.0f); };
            x.norm = [this, s, a](double v) { mixSendLocked(s, a, static_cast<float>(v)); };
            f.push_back(std::move(x));
        }
        {  // EQ parametrico de 4 bandas: banda seleccionada (ctl.eqBand), TYPE, FREQ, GAIN, Q, ON de la banda y ON general (bypass)
            const int bd = eqBandLocked();
            const EqBand& e = p.eq.band[bd];
            {
                Field x = mk("eqband", "EqBand", std::to_string(bd + 1));
                x.adjust = [this](int d, Gran) { ctl.eqBand = std::min(std::max(eqBandLocked() + d, 0), kEqBands - 1); };
                x.setDefault = [this] { ctl.eqBand = 0; };
                x.norm = [this](double v) { ctl.eqBand = std::min(kEqBands - 1, static_cast<int>(std::min(std::max(v, 0.0), 1.0) * kEqBands)); };
                f.push_back(std::move(x));
            }
            {
                Field x = mk("eqtype", "EqType", eqTypeName(e.type));
                x.adjust = [this, s, bd](int d, Gran g) {
                    const int cur = static_cast<int>(padParams[static_cast<size_t>(s)].eq.band[bd].type);
                    mixEqLocked(s, bd, 0, static_cast<float>(std::min(std::max(cur + enumStep(d, g), 0), kEqTypes - 1)));
                };
                x.setDefault = [this, s, bd] { mixEqLocked(s, bd, 0, static_cast<float>(static_cast<int>(PadEq().band[bd].type))); };
                x.norm = [this, s, bd](double v) {
                    mixEqLocked(s, bd, 0, static_cast<float>(std::min(kEqTypes - 1, static_cast<int>(std::min(std::max(v, 0.0), 1.0) * kEqTypes))));
                };
                f.push_back(std::move(x));
            }
            {
                Field x = mk("eqfrq", "EqFrq", eqHzField(e.freq));
                x.adjust = [this, s, bd](int d, Gran g) { mixEqLocked(s, bd, 1, eqHzStep(padParams[static_cast<size_t>(s)].eq.band[bd].freq, d, g)); };
                x.setDefault = [this, s, bd] { mixEqLocked(s, bd, 1, PadEq().band[bd].freq); };
                x.norm = [this, s, bd](double v) { mixEqLocked(s, bd, 1, eqFreqFromNorm(v)); };
                f.push_back(std::move(x));
            }
            {
                const bool hasGain = eqTypeHasGain(e.type);
                Field x = mk("eqgain", "EqGain", hasGain ? fmt("%+.1fdB", static_cast<double>(e.gainDb)) : std::string("--"), hasGain);
                if (hasGain) {
                    x.adjust = [this, s, bd](int d, Gran g) {
                        mixEqLocked(s, bd, 2, padParams[static_cast<size_t>(s)].eq.band[bd].gainDb + static_cast<float>(d) * pick(g, 0.5f, 0.1f, 5.0f));
                    };
                    x.setDefault = [this, s, bd] { mixEqLocked(s, bd, 2, 0.0f); };
                    x.norm = [this, s, bd](double v) { mixEqLocked(s, bd, 2, eqGainFromNorm(v)); };
                }
                f.push_back(std::move(x));
            }
            {
                Field x = mk("eqq", "EqQ", eqQText(e.q));
                x.adjust = [this, s, bd](int d, Gran g) {
                    mixEqLocked(s, bd, 3, padParams[static_cast<size_t>(s)].eq.band[bd].q + static_cast<float>(d) * pick(g, 0.1f, 0.01f, 1.0f));
                };
                x.setDefault = [this, s, bd] { mixEqLocked(s, bd, 3, PadEq().band[bd].q); };
                x.norm = [this, s, bd](double v) { mixEqLocked(s, bd, 3, eqQFromNorm(v)); };
                f.push_back(std::move(x));
            }
            {
                Field x = mk("eqbon", "BandOn", e.on ? "ON" : "OFF");
                x.adjust = [this, s, bd](int d, Gran) { mixEqLocked(s, bd, 4, d > 0 ? 1.0f : 0.0f); };
                x.setDefault = [this, s, bd] { mixEqLocked(s, bd, 4, 1.0f); };
                x.enter = [this, s, bd] { mixEqLocked(s, bd, 4, padParams[static_cast<size_t>(s)].eq.band[bd].on ? 0.0f : 1.0f); };
                x.norm = [this, s, bd](double v) { mixEqLocked(s, bd, 4, v >= 0.5 ? 1.0f : 0.0f); };
                f.push_back(std::move(x));
            }
            {
                Field x = mk("eqon", "EqOn", p.eq.on ? "ON" : "OFF");
                x.adjust = [this, s](int d, Gran) { mixEqLocked(s, -1, 4, d > 0 ? 1.0f : 0.0f); };
                x.setDefault = [this, s] { mixEqLocked(s, -1, 4, 1.0f); };
                x.enter = [this, s] { mixEqLocked(s, -1, 4, padParams[static_cast<size_t>(s)].eq.on ? 0.0f : 1.0f); };
                x.norm = [this, s](double v) { mixEqLocked(s, -1, 4, v >= 0.5 ? 1.0f : 0.0f); };
                f.push_back(std::move(x));
            }
        }
        {
            Field x = mk("mute", "Mute", ctl.muted[static_cast<size_t>(s)] ? "ON" : "OFF");
            x.adjust = [this, s](int d, Gran) { setMuteLocked(s, d > 0); };
            x.setDefault = [this, s] { setMuteLocked(s, false); };
            x.enter = [this, s] { setMuteLocked(s, !ctl.muted[static_cast<size_t>(s)]); };
            x.norm = [this, s](double v) { setMuteLocked(s, v >= 0.5); };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("solo", "Solo", ctl.solo[static_cast<size_t>(s)] ? "ON" : "OFF");
            x.adjust = [this, s](int d, Gran) { setSoloLocked(s, d > 0); };
            x.setDefault = [this, s] { setSoloLocked(s, false); };
            x.enter = [this, s] { setSoloLocked(s, !ctl.solo[static_cast<size_t>(s)]); };
            x.norm = [this, s](double v) { setSoloLocked(s, v >= 0.5); };
            f.push_back(std::move(x));
        }
        {  // SPRING del strip FX: al soltar, el destino vuelve a su valor de antes (M7 §4b)
            Field x = mk("spring", "Spring", ctl.stripSpring ? "ON" : "OFF");
            x.adjust = [this](int d, Gran) { ctl.stripSpring = d > 0; };
            x.setDefault = [this] { ctl.stripSpring = false; };
            x.enter = [this] { ctl.stripSpring = !ctl.stripSpring; };
            x.norm = [this](double v) { ctl.stripSpring = v >= 0.5; };
            f.push_back(std::move(x));
        }
        {  // AUX destino del THROW (A..D)
            Field x = mk("throw", "Throw", std::string(1, static_cast<char>('A' + std::min(std::max(ctl.throwAux, 0), kAux - 1))));
            x.adjust = [this](int d, Gran g) { ctl.throwAux = std::min(std::max(ctl.throwAux + enumStep(d, g), 0), kAux - 1); };
            x.setDefault = [this] { ctl.throwAux = 1; };
            x.norm = [this](double v) { ctl.throwAux = std::min(kAux - 1, static_cast<int>(v * kAux)); };
            f.push_back(std::move(x));
        }
    }

    // Pagina FX: destino (loc + idx), slot de su cadena, tipo, 4 parametros, mix y vol / retorno del destino.
    void fxFields(std::vector<Field>& f) {
        const int chain = fxChainLocked();
        const int n = chainSlots(chain);
        const int sl = fxSlotLocked();
        const FxParams fp = ctl.mx.fxc[chain][sl];
        const double bpm = currentBpm(clock());
        {
            Field x = mk("loc", "Loc", locName(ctl.fxLoc));
            x.adjust = [this](int d, Gran g) { setFxLocLocked(ctl.fxLoc + enumStep(d, g)); };
            x.setDefault = [this] { setFxLocLocked(2); };
            x.norm = [this](double v) { setFxLocLocked(std::min(3, static_cast<int>(v * 4))); };
            f.push_back(std::move(x));
        }
        if (ctl.fxLoc != 3) {  // MST no tiene indice
            const std::string v = ctl.fxLoc == 0 ? slotLabel(ctl.selectedSlot)
                                                 : std::string(1, static_cast<char>('A' + (ctl.fxLoc == 1 ? ctl.fxPgm : ctl.fxAux)));
            Field x = mk("idx", "Idx", v);
            x.adjust = [this](int d, Gran g) {
                if (ctl.fxLoc == 0) {
                    selectChannelLocked(ctl.selectedSlot + d * pick(g, 1, 1, 16));
                } else if (ctl.fxLoc == 1) {
                    ctl.fxPgm = std::min(std::max(ctl.fxPgm + enumStep(d, g), 0), kBanks - 1);
                } else {
                    ctl.fxAux = std::min(std::max(ctl.fxAux + enumStep(d, g), 0), kAux - 1);
                }
                ctl.fxSlot = fxSlotLocked();
            };
            x.setDefault = [this] {
                if (ctl.fxLoc == 1) ctl.fxPgm = 0;
                else if (ctl.fxLoc == 2) ctl.fxAux = 0;
            };
            x.norm = [this](double v) {
                if (ctl.fxLoc == 0) selectChannelLocked(std::min(kSlots - 1, static_cast<int>(v * kSlots)));
                else if (ctl.fxLoc == 1) ctl.fxPgm = std::min(kBanks - 1, static_cast<int>(v * kBanks));
                else ctl.fxAux = std::min(kAux - 1, static_cast<int>(v * kAux));
                ctl.fxSlot = fxSlotLocked();
            };
            f.push_back(std::move(x));
        }
        {  // slot: el jog elige; SHIFT + jog intercambia con el vecino en ese sentido (swapFx) y la seleccion lo sigue
            Field x = mk("slot", "Slot", std::to_string(sl + 1) + "/" + std::to_string(n));
            x.adjust = [this, chain, n, sl](int d, Gran g) {
                if (g == Gran::Fine) {
                    int cur = sl;
                    for (int k = 0; k < std::abs(d); ++k) {
                        const int o = cur + (d > 0 ? 1 : -1);
                        if (o < 0 || o >= n || !swapFxLocked(chain, cur, o)) break;
                        cur = o;
                    }
                    ctl.fxSlot = cur;
                } else {
                    ctl.fxSlot = std::min(std::max(sl + enumStep(d, g), 0), n - 1);
                }
            };
            x.setDefault = [this] { ctl.fxSlot = 0; };
            x.norm = [this, n](double v) { ctl.fxSlot = std::min(n - 1, static_cast<int>(v * n)); };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("type", "Type", fxTypeName(fp.type));
            x.adjust = [this, chain, sl](int d, Gran g) {
                const int t = std::min(std::max(fxOrderIndex(ctl.mx.fxc[chain][sl].type) + enumStep(d, g), 0), kFxTypeCount - 1);
                setFxTypeLocked(chain, sl, kFxOrder[t]);
            };
            x.setDefault = [this, chain, sl] {
                setFxTypeLocked(chain, sl,
                                sl == 0 && chain == kChainAux0 ? FxType::Reverb : (sl == 0 && chain == kChainAux0 + 1 ? FxType::Delay : FxType::Off));
            };
            x.norm = [this, chain, sl](double v) {
                setFxTypeLocked(chain, sl, kFxOrder[std::min(kFxTypeCount - 1, static_cast<int>(v * kFxTypeCount))]);
            };
            f.push_back(std::move(x));
        }
        const int pages = fxPageCount(fp.type);
        const int pg = fxPageLocked(chain, sl);
        if (isGeqType(fp.type)) {
            // GEQ (M8 §4): una banda seleccionada (`band`: el jog cambia su ganancia, SHIFT + jog recorre las bandas) y OUT.
            const int nb = fxGeqBands(fp.type);
            const int band = geqBandLocked(fp.type);
            {
                Field x = mk("band", "Band", geqBandText(fp, band));
                x.adjust = [this, chain, sl, band](int d, Gran g) {
                    if (g == Gran::Fine) geqSelectBandLocked(band + d, false);
                    else geqGainLocked(chain, sl, band, d * (g == Gran::Coarse ? 3.0 : 0.5));
                };
                x.setDefault = [this, chain, sl, band] { setFxParamLocked(chain, sl, band, 0.5f); };
                x.norm = [this, chain, sl, band](double v) {
                    setFxParamLocked(chain, sl, band, static_cast<float>(std::round(std::min(std::max(v, 0.0), 1.0) * 240.0) / 240.0));
                };
                f.push_back(std::move(x));
            }
            {
                Field x = mk("out", "Out", fxParamText(fp.type, nb, fp.p[nb], bpm));
                x.adjust = [this, chain, sl, nb](int d, Gran g) { geqGainLocked(chain, sl, nb, d * (g == Gran::Coarse ? 3.0 : (g == Gran::Fine ? 0.1 : 0.5))); };
                x.setDefault = [this, chain, sl, nb] { setFxParamLocked(chain, sl, nb, 0.5f); };
                x.norm = [this, chain, sl, nb](double v) {
                    setFxParamLocked(chain, sl, nb, static_cast<float>(std::round(std::min(std::max(v, 0.0), 1.0) * 240.0) / 240.0));
                };
                f.push_back(std::move(x));
            }
        } else {
            if (pages > 1) {  // M8: tipos con mas de 4 parametros (COMP): pagina de parametros
                Field x = mk("page", "Page", std::to_string(pg) + "/" + std::to_string(pages));
                x.adjust = [this, chain, sl](int d, Gran g) { setFxPageLocked(chain, sl, fxPageLocked(chain, sl) + enumStep(d, g)); };
                x.setDefault = [this, chain, sl] { setFxPageLocked(chain, sl, 1); };
                x.norm = [this, chain, sl, pages](double v) { setFxPageLocked(chain, sl, std::min(pages - 1, static_cast<int>(v * pages)) + 1); };
                f.push_back(std::move(x));
            }
            for (int k = 0; k < kFxPageParams; ++k) {
                const int slotIdx = (pg - 1) * kFxPageParams + k;  // posicion de presentacion del campo pK
                const bool inRange = slotIdx < fxParamCount(fp.type);
                const int i = inRange ? fxParamAt(fp.type, slotIdx) : slotIdx;  // parametro almacenado que muestra
                const std::string nm = fxParamName(fp.type, i);
                const bool ok = fp.type != FxType::Off && !nm.empty();
                const char id[3] = {'p', static_cast<char>('1' + k), 0};
                Field x = mk(id, ok ? nm.c_str() : "-", ok ? fxParamText(fp.type, i, fp.p[i], bpm) : std::string("-"), ok);
                if (ok) {
                    x.adjust = [this, chain, sl, i](int d, Gran g) { stepFxParamLocked(chain, sl, i, d, g); };
                    x.setDefault = [this, chain, sl, i] { setFxParamLocked(chain, sl, i, fxDefaults(ctl.mx.fxc[chain][sl].type).p[i]); };
                    x.norm = [this, chain, sl, i](double v) { setFxParamLocked(chain, sl, i, static_cast<float>(v)); };
                }
                f.push_back(std::move(x));
            }
        }
        {
            Field x = mk("mix", "Mix", fmt("%.0f%%", static_cast<double>(fp.mix) * 100.0));
            x.adjust = [this, chain, sl](int d, Gran g) {
                const int pc = static_cast<int>(std::lround(ctl.mx.fxc[chain][sl].mix * 100.0f)) + d * pick(g, 5, 1, 25);
                setFxParamLocked(chain, sl, kFxMixIdx, static_cast<float>(std::min(100, std::max(0, pc))) / 100.0f);
            };
            x.setDefault = [this, chain, sl] { setFxParamLocked(chain, sl, kFxMixIdx, 1.0f); };
            x.norm = [this, chain, sl](double v) { setFxParamLocked(chain, sl, kFxMixIdx, static_cast<float>(v)); };
            f.push_back(std::move(x));
        }
        {
            const bool mst = chain == kChainMaster;
            Field x = mk("ret", chain >= kChainAux0 && chain < kChainMaster ? "Ret" : "Vol",
                         fmt("%+.1fdB", static_cast<double>(fxReturnLocked(chain))));
            x.adjust = [this, chain, mst](int d, Gran g) {
                const float cur = fxReturnLocked(chain);
                if (mst) setFxReturnChainLocked(chain, cur + static_cast<float>(d * pick(g, 1, 1, 10)));
                else setFxReturnChainLocked(chain, cur + static_cast<float>(d) * pick(g, 1.0f, 0.1f, 10.0f));
            };
            x.setDefault = [this, chain] { setFxReturnChainLocked(chain, 0.0f); };
            x.norm = [this, chain, mst](double v) {
                setFxReturnChainLocked(chain, static_cast<float>(mst ? std::round(-40.0 + v * 46.0) : std::round(-60.0 + v * 66.0)));
            };
            f.push_back(std::move(x));
        }
    }

    static Field mk(const char* id, const char* label, std::string value, bool editable = true) {
        Field f;
        f.id = id;
        f.label = label;
        f.value = std::move(value);
        f.editable = editable;
        return f;
    }

    void mainFields(std::vector<Field>& f) {
        const std::int64_t t = clock();
        {
            Field x = mk("tempo", "Tempo", fmt("%05.1f", currentBpm(t)));
            x.adjust = [this](int d, Gran g) {
                const std::int64_t n = clock();
                doSetBpm(currentBpm(n) + d * pick(g, 1.0, 0.1, 10.0), n, false);
            };
            x.setDefault = [this] { doSetBpm(kDefaultTempo, clock(), false); };
            x.norm = [this](double v) { doSetBpm(50.0 + v * 150.0, clock(), false); };
            f.push_back(std::move(x));
        }
        {
            const int curBars = ctl.seqBars[static_cast<size_t>(seqBelievedLocked(engine.snapshotStatus()))];
            Field x = mk("loop", "Loop", std::to_string(curBars));
            x.adjust = [this](int d, Gran g) {
                const int cb = ctl.seqBars[static_cast<size_t>(seqBelievedLocked(engine.snapshotStatus()))];
                setLoopBars(nextBars(cb, enumStep(d, g)));
            };
            x.setDefault = [this] { setLoopBars(kDefaultLengthBars); };
            x.norm = [this](double v) {
                static const int b[6] = {1, 2, 4, 8, 16, 32};
                setLoopBars(b[std::min(5, static_cast<int>(v * 6))]);
            };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("tc", "Tc", ctl.quantOn ? std::string(mk2playui::gridName(ctl.qGrid)) : std::string("OFF"));
            x.adjust = [this](int d, Gran g) { setTcIndex(tcIndex() + enumStep(d, g)); };
            x.setDefault = [this] { setTcIndex(0); };
            x.norm = [this](double v) { setTcIndex(std::min(kGridCount, static_cast<int>(v * (kGridCount + 1)))); };
            f.push_back(std::move(x));
        }
        {
            const bool whole = std::fabs(ctl.swing - std::round(ctl.swing)) < 0.01;
            Field x = mk("swing", "Swing", fmt(whole ? "%.0f" : "%.1f", ctl.swing));
            x.adjust = [this](int d, Gran g) { setSwingValue(ctl.swing + d * pick(g, 1.0, 0.5, 10.0)); };
            x.setDefault = [this] { setSwingValue(50.0); };
            x.norm = [this](double v) { setSwingValue(std::round(50.0 + v * 25.0)); };
            f.push_back(std::move(x));
        }
        {
            static const char* const n[3] = {"OFF", "REC", "ON"};
            Field x = mk("click", "Click", n[clickIdx(ctl.click)]);
            x.adjust = [this](int d, Gran g) { setClickIdx(clickIdx(ctl.click) + enumStep(d, g)); };
            x.setDefault = [this] { setClickIdx(1); };
            x.norm = [this](double v) { setClickIdx(std::min(2, static_cast<int>(v * 3))); };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("vol", "Vol", fmt("%+.1fdB", ctl.volDb));
            x.adjust = [this](int d, Gran g) { setVolDb(ctl.volDb + d * pick(g, 1, 1, 10)); };
            x.setDefault = [this] { setVolDb(0); };
            x.norm = [this](double v) { setVolDb(static_cast<int>(std::lround(-40.0 + v * 46.0))); };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("pad", "Pad", slotLabel(ctl.selectedSlot));
            x.adjust = [this](int d, Gran g) { selectPadDelta(enumStep(d, g)); };
            x.norm = [this](double v) {
                ctl.selectedSlot = bank.load() * kPadsPerBank + std::min(15, static_cast<int>(v * 16));
            };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("l16", "16L", lv16Abbr(ctl.lv16));
            x.adjust = [this](int d, Gran g) {
                const int i = std::min(std::max(static_cast<int>(ctl.lv16) + enumStep(d, g), 0), 3);
                ctl.lv16 = static_cast<Levels16Type>(i);
            };
            x.setDefault = [this] { ctl.lv16 = Levels16Type::Vel; };
            x.norm = [this](double v) { ctl.lv16 = static_cast<Levels16Type>(std::min(3, static_cast<int>(v * 4))); };
            f.push_back(std::move(x));
        }
        {  // escala de 16 LEVELS TUNE (el jog da la vuelta)
            Field x = mk("scale", "Scale", scaleAbbr(ctl.scale));
            x.adjust = [this](int d, Gran g) { setScaleIdx(ctl.scale + enumStep(d, g)); };
            x.setDefault = [this] { setScaleIdx(0); };
            x.norm = [this](double v) { setScaleIdx(std::min(kScaleCount - 1, static_cast<int>(v * kScaleCount))); };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("root", "Root", rootName(ctl.root));
            x.adjust = [this](int d, Gran g) { setRoot(ctl.root + enumStep(d, g)); };
            x.setDefault = [this] { setRoot(0); };
            x.norm = [this](double v) { setRoot(std::min(11, static_cast<int>(v * 12))); };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("oct", "Oct", fmt("%+.0f", ctl.oct));
            x.adjust = [this](int d, Gran g) { setOct(ctl.oct + enumStep(d, g)); };
            x.setDefault = [this] { setOct(0); };
            x.norm = [this](double v) { setOct(std::min(2, static_cast<int>(v * 5)) - 2); };
            f.push_back(std::move(x));
        }
        {  // maquina de muestreo global
            f.push_back(machPresetField());
        }
        f.push_back(seqSelectField());  // al final: no mueve los indices anteriores
    }

    Field machPresetField() {
        Field x = mk("mach", "Mach", machinePreset(ctl.mach.preset).name);
        x.adjust = [this](int d, Gran g) { selectMachinePreset(ctl.mach.preset + enumStep(d, g)); };
        x.setDefault = [this] { selectMachinePreset(kMachineClean); };
        x.norm = [this](double v) { selectMachinePreset(std::min(kMachineCount - 1, static_cast<int>(v * kMachineCount))); };
        return x;
    }

    // Pagina MACHINE: maquina global con todos sus parametros (editar uno con un preset fijo pasa a CUSTOM).
    void machineFields(std::vector<Field>& f) {
        const MachineParams m = ctl.mach;
        f.push_back(machPresetField());
        {
            Field x = mk("rate", "Rate", fmt("%.0fHz", m.rate));
            x.adjust = [this](int d, Gran g) {
                editMachine([&](MachineParams& q) {  // normal 100 Hz, fino 10, grueso 500
                    q.rate = static_cast<float>(std::round(static_cast<double>(q.rate) + d * pick(g, 100.0, 10.0, 500.0)));
                });
            };
            x.setDefault = [this] { editMachine([](MachineParams& q) { q.rate = 44100.0f; }); };
            x.norm = [this](double v) {
                editMachine([&](MachineParams& q) {
                    q.rate = static_cast<float>(
                        std::round((kMachineMinRate + v * (kMachineMaxRate - kMachineMinRate)) / 10.0) * 10.0);
                });
            };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("bits", "Bits", m.bits == 0 ? std::string("OFF") : std::to_string(m.bits));
            x.adjust = [this](int d, Gran g) {
                editMachine([&](MachineParams& q) {
                    const int idx = q.bits == 0 ? 0 : q.bits - 3;  // 0 = OFF, 1..13 = 4..16 bits
                    const int n = std::min(std::max(idx + enumStep(d, g), 0), 13);
                    q.bits = n == 0 ? 0 : n + 3;
                });
            };
            x.setDefault = [this] { editMachine([](MachineParams& q) { q.bits = 0; }); };
            x.norm = [this](double v) {
                editMachine([&](MachineParams& q) {
                    const int n = std::min(13, static_cast<int>(v * 14));
                    q.bits = n == 0 ? 0 : n + 3;
                });
            };
            f.push_back(std::move(x));
        }
        {
            static const char* const n[3] = {"DROP", "LIN", "HERM"};
            Field x = mk("interp", "Interp", n[std::min(2, static_cast<int>(m.interp))]);
            x.adjust = [this](int d, Gran g) {
                editMachine([&](MachineParams& q) {
                    q.interp = static_cast<MachineInterp>(std::min(2, std::max(0, static_cast<int>(q.interp) + enumStep(d, g))));
                });
            };
            x.setDefault = [this] { editMachine([](MachineParams& q) { q.interp = MachineInterp::Herm; }); };
            x.norm = [this](double v) {
                editMachine([&](MachineParams& q) { q.interp = static_cast<MachineInterp>(std::min(2, static_cast<int>(v * 3))); });
            };
            f.push_back(std::move(x));
        }
        {  // lista (ON, OFF): +1 avanza hacia OFF
            Field x = mk("aa", "AA", m.aa ? "ON" : "OFF");
            x.adjust = [this](int d, Gran) { editMachine([&](MachineParams& q) { q.aa = d < 0; }); };
            x.setDefault = [this] { editMachine([](MachineParams& q) { q.aa = false; }); };
            x.norm = [this](double v) { editMachine([&](MachineParams& q) { q.aa = v < 0.5; }); };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("outlp", "OutLP", m.outLpHz <= 0.0f ? std::string("OFF") : fmt("%.0fHz", m.outLpHz));
            x.adjust = [this](int d, Gran g) {
                editMachine([&](MachineParams& q) {
                    const double step = pick(g, 250.0, 25.0, 500.0);  // grueso 500 Hz
                    if (q.outLpHz <= 0.0f) {
                        if (d > 0) q.outLpHz = kMachineMinOutLp;
                        return;
                    }
                    const double v = std::round(static_cast<double>(q.outLpHz) / step) * step + d * step;
                    if (v < static_cast<double>(kMachineMinOutLp)) q.outLpHz = d < 0 ? 0.0f : kMachineMinOutLp;
                    else q.outLpHz = static_cast<float>(std::min(v, static_cast<double>(kMachineMaxOutLp)));
                });
            };
            x.setDefault = [this] { editMachine([](MachineParams& q) { q.outLpHz = 0.0f; }); };
            x.norm = [this](double v) {
                editMachine([&](MachineParams& q) {
                    q.outLpHz = v < 0.05 ? 0.0f
                                         : static_cast<float>(std::round((kMachineMinOutLp + v * (kMachineMaxOutLp - kMachineMinOutLp)) / 100.0) * 100.0);
                });
            };
            f.push_back(std::move(x));
        }
        {  // Q del filtro de salida (0,50..1,00): normal 0,02, fino 0,01, grueso 0,10
            Field x = mk("outq", "OutQ", fmt("%.2f", m.outQ));
            x.adjust = [this](int d, Gran g) {
                editMachine([&](MachineParams& q) {
                    const double v = std::round((static_cast<double>(q.outQ) + d * pick(g, 0.02, 0.01, 0.10)) * 100.0) / 100.0;
                    q.outQ = static_cast<float>(std::min(static_cast<double>(kMachineMaxOutQ), std::max(static_cast<double>(kMachineMinOutQ), v)));
                });
            };
            x.setDefault = [this] { editMachine([](MachineParams& q) { q.outQ = kMachineDefaultOutQ; }); };
            x.norm = [this](double v) {
                editMachine([&](MachineParams& q) {
                    q.outQ = static_cast<float>(std::round((kMachineMinOutQ + v * (kMachineMaxOutQ - kMachineMinOutQ)) * 100.0) / 100.0);
                });
            };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("drive", "Drive", fmt("%.0f%%", m.drive));
            x.adjust = [this](int d, Gran g) {
                editMachine([&](MachineParams& q) {
                    q.drive = static_cast<float>(
                        std::min(100.0, std::max(0.0, std::round(static_cast<double>(q.drive)) + d * pick(g, 5.0, 1.0, 25.0))));
                });
            };
            x.setDefault = [this] { editMachine([](MachineParams& q) { q.drive = 0.0f; }); };
            x.norm = [this](double v) { editMachine([&](MachineParams& q) { q.drive = static_cast<float>(std::round(v * 100.0)); }); };
            f.push_back(std::move(x));
        }
        {  // lista (960, 96); no cambia el preset
            Field x = mk("res", "Res", std::to_string(m.res));
            x.adjust = [this](int d, Gran) { setMachineRes(d > 0 ? 96 : 960); };
            x.setDefault = [this] { setMachineRes(960); };
            x.norm = [this](double v) { setMachineRes(v < 0.5 ? 960 : 96); };
            f.push_back(std::move(x));
        }
        {  // lista (ON, OFF); no cambia el preset
            Field x = mk("dither", "Dither", m.dither ? "ON" : "OFF");
            x.adjust = [this](int d, Gran) { editMachine([&](MachineParams& q) { q.dither = d < 0; }, false); };
            x.setDefault = [this] { editMachine([](MachineParams& q) { q.dither = false; }, false); };
            x.norm = [this](double v) { editMachine([&](MachineParams& q) { q.dither = v < 0.5; }, false); };
            f.push_back(std::move(x));
        }
    }

    // =========================================================================
    // Varias secuencias, STEP, NEXT SEQ, SONG y exportar (M5-A). Todo con ctlMu tomado salvo jobExport.
    // =========================================================================
    static std::string seqNum(int i) {
        char b[8];
        std::snprintf(b, sizeof b, "%02d", i + 1);
        return b;
    }
    void noteRecentLocked(int slot) {
        if (slot < 0 || slot >= kSlots) return;
        int pos = static_cast<int>(ctl.recent.size()) - 1;
        for (size_t i = 0; i < ctl.recent.size(); ++i)
            if (ctl.recent[i] == slot) pos = static_cast<int>(i);
        for (int i = pos; i > 0; --i) ctl.recent[static_cast<size_t>(i)] = ctl.recent[static_cast<size_t>(i - 1)];
        ctl.recent[0] = slot;
    }

    // Longitudes que el Engine ha cambiado por su cuenta (doblar y su undo/redo): se copian al espejo.
    void seqSyncBarsLocked(const EngineStatus& st) {
        for (size_t i = 0; i < static_cast<size_t>(kSequenceCount); ++i)
            if (st.seqLenRev[i] != ctl.seqLenRevSeen[i]) {
                ctl.seqLenRevSeen[i] = st.seqLenRev[i];
                ctl.seqBars[i] = st.seqBars[i];
            }
    }

    // Secuencia pedida pero aun no publicada por el Engine: se descarta cuando ya la ha alcanzado o puesto en cola.
    void seqReconcileLocked(const EngineStatus& st) {
        seqSyncBarsLocked(st);
        if (ctl.seqWant < 0) return;
        if ((st.curSeq == ctl.seqWant && st.nextSeq < 0) || st.nextSeq == ctl.seqWant) ctl.seqWant = -1;
    }
    static bool seqRunning(const EngineStatus& st) {
        return st.transport == Transport::Playing || st.transport == Transport::Recording;
    }
    // Secuencia activa (cur) y en cola (next) tal como las ve el usuario, adelantando lo que el Engine aun no ha publicado.
    void seqShownLocked(const EngineStatus& st, int& cur, int& next) {
        seqReconcileLocked(st);
        cur = st.curSeq;
        next = st.nextSeq;
        if (ctl.seqWant >= 0) {
            if (seqRunning(st)) next = ctl.seqWant != st.curSeq ? ctl.seqWant : -1;
            else {
                cur = ctl.seqWant;
                next = -1;
            }
        }
    }
    // Indice de la secuencia sobre la que actuan las ediciones de longitud.
    int seqBelievedLocked(const EngineStatus& st) {
        int cur, next;
        seqShownLocked(st, cur, next);
        return cur;
    }
    void selectSeqLocked(int idx) {
        idx = std::min(std::max(idx, 0), kSequenceCount - 1);
        const EngineStatus st = engine.snapshotStatus();
        seqReconcileLocked(st);
        engine.selectSequence(idx);
        ctl.seqWant = idx;
        say((seqRunning(st) && idx != st.curSeq ? "NEXT " : "SEQ ") + seqNum(idx));
    }
    void seqAdjustLocked(int d) {
        const EngineStatus st = engine.snapshotStatus();
        seqReconcileLocked(st);
        const int base = ctl.seqWant >= 0 ? ctl.seqWant : (st.nextSeq >= 0 ? st.nextSeq : st.curSeq);
        selectSeqLocked(base + d);
    }
    std::string seqFieldValueLocked() {
        const EngineStatus st = engine.snapshotStatus();
        int cur, next;
        seqShownLocked(st, cur, next);
        std::string v = seqNum(cur) + (st.seqEventCount[static_cast<size_t>(cur)] > 0 ? "*" : "");
        if (next >= 0) v += ">" + seqNum(next);
        return v;
    }
    void seqCopyLocked(int src, int dst) {
        if (src < 0 || src >= kSequenceCount || dst < 0 || dst >= kSequenceCount) return;
        if (src == dst) {
            say("COPY SAME SEQ");
            return;
        }
        engine.copySequence(src, dst);
        ctl.seqBars[static_cast<size_t>(dst)] = ctl.seqBars[static_cast<size_t>(src)];
        ctl.seqNames[static_cast<size_t>(dst)] = ctl.seqNames[static_cast<size_t>(src)];
        say("COPIED " + seqNum(src) + ">" + seqNum(dst));
    }
    static std::string defaultSeqName(int i) { return "SEQ" + seqNum(i); }
    // Libre = sin eventos, sin nombre propio y no reservada por una bifurcacion que el Engine aun no ha ejecutado.
    bool seqFreeLocked(const EngineStatus& st, int i) const {
        const auto k = static_cast<size_t>(i);
        if (st.seqEventCount[k] > 0 || ctl.seqNames[k] != defaultSeqName(i)) return false;
        return static_cast<std::int32_t>(ctl.forkTicket[k] - st.forkDone) <= 0;
    }
    // BIFURCAR: la activa se copia en la siguiente libre y se pasa a ella (parado: ya; sonando: NEXT).
    void seqForkLocked() {
        const EngineStatus st = engine.snapshotStatus();
        const int src = seqBelievedLocked(st);
        int dst = -1;
        for (int k = 1; k < kSequenceCount && dst < 0; ++k) {
            const int i = (src + k) % kSequenceCount;
            if (seqFreeLocked(st, i)) dst = i;
        }
        if (dst < 0) {
            say("NO FREE SEQ");
            return;
        }
        const auto s = static_cast<size_t>(src), d = static_cast<size_t>(dst);
        ctl.forkTicket[d] = ++ctl.forkIssued;
        ctl.seqBars[d] = ctl.seqBars[s];
        ctl.seqNames[d] = ctl.seqNames[s] == defaultSeqName(src) ? defaultSeqName(dst) : ctl.seqNames[s];
        engine.forkSequence(src, dst);
        ctl.seqWant = dst;
        say("FORK " + seqNum(src) + ">" + seqNum(dst));
    }
    // DOBLAR (x2) la activa. El Engine vuelve a comprobar los topes: nada se hace a medias.
    void seqDoubleLocked() {
        const EngineStatus st = engine.snapshotStatus();
        const int idx = seqBelievedLocked(st);
        const int bars = ctl.seqBars[static_cast<size_t>(idx)];
        if (bars * 2 > kMaxLengthBars) {
            say("X2: MAX " + std::to_string(kMaxLengthBars) + " BARS");
            return;
        }
        const std::uint32_t n = st.curSeq == idx ? st.loopEventCount : st.seqEventCount[static_cast<size_t>(idx)];
        if (n * 2 > kMaxSeqEvents) {
            say("X2: SEQ FULL");
            return;
        }
        ctl.seqBars[static_cast<size_t>(idx)] = bars * 2;
        engine.doubleSequence();
        say("X2 " + std::to_string(bars * 2) + " BARS");
    }
    void seqClearLocked(int idx) {
        if (idx < 0 || idx >= kSequenceCount) return;
        engine.clearSequence(idx);
        say("CLEARED " + seqNum(idx));
    }
    int copyDstLocked(int src) const { return ctl.copyDst >= 0 ? ctl.copyDst : (src + 1) % kSequenceCount; }

    // ---- Vista de pasos (SEQ y STEP): pagina de 16 pasos del grid ----
    std::uint32_t pageTicksLocked() const { return 16u * gridTicks(ctl.viewGrid); }
    int pageCountLocked(std::uint32_t loopTicks) const {
        const std::uint32_t pt = pageTicksLocked();
        return static_cast<int>(std::max<std::uint32_t>(1, (loopTicks + pt - 1) / pt));
    }
    void applyViewLocked(const EngineStatus& st) {
        ctl.viewPage = std::min(std::max(ctl.viewPage, 0), pageCountLocked(st.loopTicks) - 1);
        ctl.viewGen = engine.setView(static_cast<std::uint32_t>(ctl.viewPage) * pageTicksLocked(), gridTicks(ctl.viewGrid));
    }
    void setViewPageLocked(int p) {
        const EngineStatus st = engine.snapshotStatus();
        if (seqRunning(st) && std::max(p, 0) != ctl.viewPage) ctl.viewFollow = false;  // cambio a mano sonando: deja de seguir
        ctl.viewPage = std::max(p, 0);
        applyViewLocked(st);
    }
    // SEQ EDIT con el transporte en marcha: la pagina visible sigue al compas que suena (pagina = 16 pasos de la rejilla;
    // con 1/16 es el compas). Parado se rearma el seguimiento y la pagina no se toca. Solo lee el estado ya publicado.
    void seqFollowLocked(const EngineStatus& st) {
        if (!seqRunning(st)) {
            ctl.viewFollow = true;
            return;
        }
        if (!ctl.viewFollow || st.loopTicks == 0) return;
        ctl.viewPage = std::min(static_cast<int>(st.tick / pageTicksLocked()), pageCountLocked(st.loopTicks) - 1);
    }
    void setViewGridLocked(int g) {
        g = std::min(std::max(g, 0), kGridCount - 1);
        const std::uint32_t startTick = static_cast<std::uint32_t>(ctl.viewPage) * pageTicksLocked();
        ctl.viewGrid = static_cast<Grid>(g);
        ctl.viewPage = static_cast<int>(startTick / pageTicksLocked());
        applyViewLocked(engine.snapshotStatus());
    }
    int stepSlotLocked() const { return ctl.stepSlot >= 0 ? ctl.stepSlot : ctl.selectedSlot; }

    // Cambia de banco (ctlMu tomado). En STEP el pad en edicion pasa al mismo pad del banco nuevo.
    void setBankLocked(int nb) {
        nb = std::min(std::max(nb, 0), kBanks - 1);
        if (ctl.mode == Mode::StepSeq) ctl.stepSlot = nb * 16 + stepSlotLocked() % 16;
        if (nb != bank.load()) trimReleaseLocked();
        bank = nb;
    }

    // Golpe de un pad en la pagina STEP: alterna el paso k de la pagina visible para el pad en edicion (o su acento).
    void stepHitLocked(int k, int hitVel, bool accent) {
        const EngineStatus st = engine.snapshotStatus();
        applyViewLocked(st);
        const std::uint32_t g = gridTicks(ctl.viewGrid);
        const std::uint32_t tick = static_cast<std::uint32_t>(ctl.viewPage) * 16u * g + static_cast<std::uint32_t>(k) * g;
        if (tick >= st.loopTicks) {
            say("OUT OF LOOP");
            return;
        }
        const int slot = stepSlotLocked();
        const auto v = static_cast<std::uint8_t>(ctl.svelHit ? std::min(std::max(hitVel, 1), 127) : ctl.svel);
        const std::uint32_t tol = std::max<std::uint32_t>(1, g / 2);
        if (accent) engine.stepAccent(slot, tick, tol, 127, v);
        else engine.stepToggle(slot, tick, tol, v);
    }
    void stepPageDeltaLocked(int d) {
        const int before = ctl.viewPage;
        setViewPageLocked(ctl.viewPage + d);
        say("PAGE " + std::to_string(ctl.viewPage + 1) + (before == ctl.viewPage ? " (END)" : ""));
    }

    // ---- Song (espejo en Groovebox + comandos al Engine) ----
    static constexpr size_t kSongUndoLevels = 16;
    // Antes de cada edicion: instantanea de la lista (y se pierde el redo).
    void songSnapLocked() {
        ctl.songUndoV.push_back(ctl.song);
        if (ctl.songUndoV.size() > kSongUndoLevels) ctl.songUndoV.erase(ctl.songUndoV.begin());
        ctl.songRedoV.clear();
    }
    // Reescribe la cancion del Engine con `v` (quita todo e inserta; las ordenes van en cola y se ejecutan en orden).
    void songApplyLocked(const std::vector<SongStep>& v) {
        for (size_t i = ctl.song.size(); i > 0; --i) engine.songRemove(static_cast<int>(i - 1));
        for (size_t i = 0; i < v.size(); ++i) engine.songInsert(static_cast<int>(i), v[i].seq, v[i].reps);
        ctl.song = v;
        ctl.songCur = std::min(std::max(ctl.songCur, 0), std::max(0, static_cast<int>(ctl.song.size()) - 1));
    }
    void songUndoLocked() {
        if (ctl.songUndoV.empty()) {
            say("SONG: NOTHING TO UNDO");
            return;
        }
        ctl.songRedoV.push_back(ctl.song);
        const std::vector<SongStep> v = ctl.songUndoV.back();
        ctl.songUndoV.pop_back();
        songApplyLocked(v);
        say("SONG UNDO " + std::to_string(ctl.songUndoV.size()));
    }
    void songRedoLocked() {
        if (ctl.songRedoV.empty()) {
            say("SONG: NOTHING TO REDO");
            return;
        }
        ctl.songUndoV.push_back(ctl.song);
        const std::vector<SongStep> v = ctl.songRedoV.back();
        ctl.songRedoV.pop_back();
        songApplyLocked(v);
        say("SONG REDO");
    }
    // Reordenar (tablet: pulsacion larga y arrastre): el paso `from` pasa a la posicion `to`; el cursor lo sigue. Un solo nivel de undo.
    void songMoveLocked(int from, int to) {
        const int n = static_cast<int>(ctl.song.size());
        if (from < 0 || from >= n || to < 0 || to >= n || from == to) return;
        songSnapLocked();
        const SongStep s = ctl.song[static_cast<size_t>(from)];
        ctl.song.erase(ctl.song.begin() + from);
        ctl.song.insert(ctl.song.begin() + to, s);
        engine.songRemove(from);
        engine.songInsert(to, s.seq, s.reps);
        ctl.songCur = to;
    }
    void songSetCursorLocked(int pos) {
        ctl.songCur = std::min(std::max(pos, 0), std::max(0, static_cast<int>(ctl.song.size()) - 1));
    }
    // Pad 1..16 en SONG: anade el paso (secuencia = pad) con 1 repeticion DESPUES del cursor (en una cancion vacia, el primero;
    // con el cursor al final, al final); con SHIFT, ANTES del cursor. El cursor pasa al paso nuevo.
    void songPadLocked(int seq, bool before) {
        const int n = static_cast<int>(ctl.song.size());
        if (n >= kMaxSongSteps) {
            say("SONG FULL");
            return;
        }
        const int cur = std::min(std::max(ctl.songCur, 0), std::max(0, n - 1));
        const int at = n == 0 ? 0 : (before ? cur : cur + 1);
        songInsertLocked(at, seq, 1);
        if (static_cast<int>(ctl.song.size()) > n) {
            ctl.songCur = at;
            say("STEP " + std::to_string(at + 1) + " SEQ" + seqNum(seq));
        }
    }
    void songDeleteCursorLocked() {
        if (ctl.song.empty()) {
            say("SONG EMPTY");
            return;
        }
        const int at = std::min(std::max(ctl.songCur, 0), static_cast<int>(ctl.song.size()) - 1);
        songRemoveLocked(at);
        say("STEP " + std::to_string(at + 1) + " DELETED");
    }
    // + / -: repeticiones del paso del cursor (1..kMaxSongReps)
    void songRepsDeltaLocked(int d) {
        if (ctl.song.empty()) return;
        const SongStep& s = ctl.song[static_cast<size_t>(std::min(std::max(ctl.songCur, 0), static_cast<int>(ctl.song.size()) - 1))];
        const int r = std::min(std::max(static_cast<int>(s.reps) + d, 1), kMaxSongReps);
        if (r == s.reps) return;
        songSetLocked(ctl.songCur, s.seq, r);
        say("STEP " + std::to_string(ctl.songCur + 1) + " x" + std::to_string(r));
    }
    void songInsertLocked(int pos, int seq, int reps) {
        if (ctl.song.size() >= static_cast<size_t>(kMaxSongSteps)) {
            say("SONG FULL");
            return;
        }
        songSnapLocked();
        pos = std::min(std::max(pos, 0), static_cast<int>(ctl.song.size()));
        SongStep st;
        st.seq = static_cast<std::uint8_t>(std::min(std::max(seq, 0), kSequenceCount - 1));
        st.reps = static_cast<std::uint8_t>(std::min(std::max(reps, 1), kMaxSongReps));
        ctl.song.insert(ctl.song.begin() + pos, st);
        engine.songInsert(pos, seq, reps);
    }
    void songRemoveLocked(int pos) {
        if (pos < 0 || pos >= static_cast<int>(ctl.song.size())) return;
        songSnapLocked();
        ctl.song.erase(ctl.song.begin() + pos);
        engine.songRemove(pos);
        ctl.songCur = std::min(std::max(ctl.songCur, 0), std::max(0, static_cast<int>(ctl.song.size()) - 1));
    }
    void songSetLocked(int pos, int seq, int reps) {
        if (pos < 0 || pos >= static_cast<int>(ctl.song.size())) return;
        songSnapLocked();
        SongStep& st = ctl.song[static_cast<size_t>(pos)];
        st.seq = static_cast<std::uint8_t>(std::min(std::max(seq, 0), kSequenceCount - 1));
        st.reps = static_cast<std::uint8_t>(std::min(std::max(reps, 1), kMaxSongReps));
        engine.songSet(pos, seq, reps);
    }
    void songModeLocked(bool on) {
        ctl.songMode = on;
        engine.setSongMode(on);
        say(on ? "SONG ON" : "SONG OFF");
    }
    void songLoopLocked(bool on) {
        ctl.songLoop = on;
        engine.setSongLoop(on);
        say(on ? "SONG LOOP ON" : "SONG LOOP OFF");
    }

    // ---- Confirmaciones de estas paginas: 7 copiar secuencia, 8 borrar secuencia, 9 exportar secuencia, 10 exportar song, 12 doblar ----
    void askConfirmLocked(int kind, int slot, int arg, const std::string& text) {
        if (ctl.confirm.kind == kind && ctl.confirm.slot == slot && ctl.confirm.arg == arg && clock() <= ctl.confirm.until) {
            runConfirmLocked();  // tablet: el segundo ENTER en el mismo campo confirma
            return;
        }
        ctl.confirm = ConfirmState();
        ctl.confirm.kind = kind;
        ctl.confirm.slot = slot;
        ctl.confirm.arg = arg;
        ctl.confirm.text = text;
        ctl.confirm.until = clock() + kConfirmNs;
        say(text);
    }
    void exportLocked(const std::string& what, int loops) {
        if (what != "seq" && what != "song") return;
        if (exporting.load()) {
            say("EXPORTING...");
            return;
        }
        if (!lib || projDir.empty()) {
            say("SIN BIBLIOTECA");
            return;
        }
        if (what == "song" && ctl.song.empty()) {
            say("SONG EMPTY");
            return;
        }
        exporting = true;
        exportProgress = 0.0f;
        Job j;
        j.kind = JobKind::Export;
        j.id = what;
        j.slot = std::min(std::max(loops, 1), 16);
        say("EXPORT 0%");
        post(std::move(j));
    }

    // ---- Campos ----
    Field seqSelectField() {
        Field x = mk("seq", "Seq", seqFieldValueLocked());
        x.adjust = [this](int d, Gran g) { seqAdjustLocked(enumStep(d, g)); };
        x.setDefault = [this] { selectSeqLocked(0); };
        x.norm = [this](double v) { selectSeqLocked(std::min(15, static_cast<int>(v * 16))); };
        return x;
    }
    Field lenField() {
        const EngineStatus st = engine.snapshotStatus();
        const int idx = seqBelievedLocked(st);
        Field x = mk("len", "Len", std::to_string(ctl.seqBars[static_cast<size_t>(idx)]));
        x.adjust = [this](int d, Gran g) {
            const int i = seqBelievedLocked(engine.snapshotStatus());
            setLoopBars(nextBars(ctl.seqBars[static_cast<size_t>(i)], enumStep(d, g)));
        };
        x.setDefault = [this] { setLoopBars(kDefaultLengthBars); };
        x.norm = [this](double v) {
            static const int b[6] = {1, 2, 4, 8, 16, 32};
            setLoopBars(b[std::min(5, static_cast<int>(v * 6))]);
        };
        return x;
    }
    Field viewBarField() {
        const EngineStatus st = engine.snapshotStatus();
        const int pages = pageCountLocked(st.loopTicks);
        Field x = mk("bar", "Bar", std::to_string(std::min(ctl.viewPage, pages - 1) + 1) + "/" + std::to_string(pages));
        x.adjust = [this](int d, Gran g) { setViewPageLocked(ctl.viewPage + enumStep(d, g)); };
        x.setDefault = [this] { setViewPageLocked(0); };
        x.norm = [this](double v) {
            const int n = pageCountLocked(engine.snapshotStatus().loopTicks);
            setViewPageLocked(std::min(n - 1, static_cast<int>(v * n)));
        };
        return x;
    }
    Field viewGridField() {
        Field x = mk("grid", "Grid", mk2playui::gridName(ctl.viewGrid));
        x.adjust = [this](int d, Gran g) { setViewGridLocked(static_cast<int>(ctl.viewGrid) + enumStep(d, g)); };
        x.setDefault = [this] { setViewGridLocked(static_cast<int>(Grid::Q16)); };
        x.norm = [this](double v) { setViewGridLocked(std::min(kGridCount - 1, static_cast<int>(v * kGridCount))); };
        return x;
    }

    void seqFields(std::vector<Field>& f) {
        f.push_back(seqSelectField());
        f.push_back(lenField());
        f.push_back(viewBarField());
        f.push_back(viewGridField());
        const int src = seqBelievedLocked(engine.snapshotStatus());
        {
            Field x = mk("copy", "Copy", seqNum(src) + ">" + seqNum(copyDstLocked(src)));
            x.adjust = [this](int d, Gran g) {
                const int s = seqBelievedLocked(engine.snapshotStatus());
                ctl.copyDst = std::min(std::max(copyDstLocked(s) + enumStep(d, g), 0), kSequenceCount - 1);
            };
            x.setDefault = [this] { ctl.copyDst = -1; };
            x.enter = [this] {
                const int s = seqBelievedLocked(engine.snapshotStatus());
                const int dst = copyDstLocked(s);
                askConfirmLocked(7, s, dst, "COPY " + seqNum(s) + ">" + seqNum(dst) + "? JOG=OK");
            };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("clear", "Clear", "JOG=CLR");
            x.enter = [this] {
                const int s = seqBelievedLocked(engine.snapshotStatus());
                askConfirmLocked(8, s, 0, "CLEAR " + seqNum(s) + "? JOG=OK");
            };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("export", "Export", exporting.load() ? "EXPORTING" : "JOG=EXP");
            x.enter = [this] { askConfirmLocked(9, 0, ctl.exLoops, "EXPORT SEQ x" + std::to_string(ctl.exLoops) + "? JOG=OK"); };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("exloops", "ExLoops", std::to_string(ctl.exLoops));
            x.adjust = [this](int d, Gran g) { ctl.exLoops = std::min(std::max(ctl.exLoops + d * pick(g, 1, 1, 4), 1), 16); };
            x.setDefault = [this] { ctl.exLoops = 1; };
            x.norm = [this](double v) { ctl.exLoops = 1 + std::min(15, static_cast<int>(v * 16)); };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("double", "x2", "JOG=x2");
            x.enter = [this] {
                const int s = seqBelievedLocked(engine.snapshotStatus());
                askConfirmLocked(12, s, 0, "X2 " + seqNum(s) + "? JOG=OK");
            };
            f.push_back(std::move(x));
        }
    }

    void stepFields(std::vector<Field>& f) {
        {
            Field x = mk("stepPad", "Pad", slotLabel(stepSlotLocked()));
            x.adjust = [this](int d, Gran g) {
                ctl.stepSlot = std::min(std::max(stepSlotLocked() + enumStep(d, g), 0), kSlots - 1);
            };
            x.setDefault = [this] { ctl.stepSlot = -1; };
            x.norm = [this](double v) { ctl.stepSlot = bank.load() * kPadsPerBank + std::min(15, static_cast<int>(v * 16)); };
            f.push_back(std::move(x));
        }
        f.push_back(viewBarField());
        f.push_back(viewGridField());
        {
            Field x = mk("svel", "SVel", std::to_string(ctl.svel));
            x.adjust = [this](int d, Gran g) { ctl.svel = std::min(std::max(ctl.svel + d * pick(g, 1, 1, 10), 1), 127); };
            x.setDefault = [this] { ctl.svel = 100; };
            x.norm = [this](double v) { ctl.svel = 1 + static_cast<int>(std::lround(v * 126.0)); };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("svelmode", "SVMode", ctl.svelHit ? "HIT" : "FIX");
            x.adjust = [this](int d, Gran) { ctl.svelHit = d > 0; };
            x.setDefault = [this] { ctl.svelHit = false; };
            x.enter = [this] { ctl.svelHit = !ctl.svelHit; };
            x.norm = [this](double v) { ctl.svelHit = v >= 0.5; };
            f.push_back(std::move(x));
        }
        f.push_back(lenField());
    }

    void nextSeqFields(std::vector<Field>& f) { f.push_back(seqSelectField()); }

    // AJUSTES (MODE + 16): por ahora solo los creditos; el jog (pulsar) abre la pantalla ACERCA DE en el LCD del MK2.
    void settingsFields(std::vector<Field>& f) {
        Field x = mk("about", "Acerca", "TIMBLESS");
        x.enter = [this] { ctl.aboutOpen = true; };
        f.push_back(std::move(x));
    }

    void songFields(std::vector<Field>& f) {
        const int n = static_cast<int>(ctl.song.size());
        ctl.songCur = std::min(std::max(ctl.songCur, 0), std::max(0, n - 1));
        const int pos = ctl.songCur;
        {
            char b[24];
            if (n > 0) std::snprintf(b, sizeof b, "%02d/%02d", pos + 1, n);
            else std::snprintf(b, sizeof b, "--");
            Field x = mk("step", "Step", b);
            x.adjust = [this](int d, Gran g) {
                const int m = static_cast<int>(ctl.song.size());
                ctl.songCur = std::min(std::max(ctl.songCur + enumStep(d, g), 0), std::max(0, m - 1));
            };
            x.setDefault = [this] { ctl.songCur = 0; };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("sseq", "SSeq", n > 0 ? seqNum(ctl.song[static_cast<size_t>(pos)].seq) : std::string("--"));
            x.adjust = [this](int d, Gran g) {
                if (ctl.song.empty()) return;
                const SongStep& s = ctl.song[static_cast<size_t>(ctl.songCur)];
                songSetLocked(ctl.songCur, std::min(std::max(s.seq + enumStep(d, g), 0), kSequenceCount - 1), s.reps);
            };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("reps", "Reps", n > 0 ? std::to_string(ctl.song[static_cast<size_t>(pos)].reps) : std::string("--"));
            x.adjust = [this](int d, Gran g) {
                if (ctl.song.empty()) return;
                const SongStep& s = ctl.song[static_cast<size_t>(ctl.songCur)];
                songSetLocked(ctl.songCur, s.seq, std::min(std::max(static_cast<int>(s.reps) + d * pick(g, 1, 1, 4), 1), kMaxSongReps));
            };
            x.setDefault = [this] {
                if (!ctl.song.empty()) songSetLocked(ctl.songCur, ctl.song[static_cast<size_t>(ctl.songCur)].seq, 1);
            };
            f.push_back(std::move(x));
        }
        {  // inserta DESPUES del paso en edicion (en una lista vacia, el primero) con su secuencia (o la activa) y reps
            Field x = mk("insert", "Insert", "JOG=INS");
            x.enter = [this] {
                const EngineStatus st = engine.snapshotStatus();
                int seq = seqBelievedLocked(st), reps = 1, at = 0;
                if (!ctl.song.empty()) {
                    seq = ctl.song[static_cast<size_t>(ctl.songCur)].seq;
                    reps = ctl.song[static_cast<size_t>(ctl.songCur)].reps;
                    at = ctl.songCur + 1;
                }
                const size_t before = ctl.song.size();
                songInsertLocked(at, seq, reps);
                if (ctl.song.size() > before) {
                    ctl.songCur = at;
                    say("STEP " + std::to_string(at + 1) + " ADDED");
                }
            };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("delete", "Delete", "JOG=DEL");
            x.enter = [this] {
                if (ctl.song.empty()) return;
                const int at = ctl.songCur;
                songRemoveLocked(at);
                say("STEP " + std::to_string(at + 1) + " DELETED");
            };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("songmode", "SongMode", ctl.songMode ? "ON" : "OFF");
            x.adjust = [this](int d, Gran) { songModeLocked(d > 0); };
            x.setDefault = [this] { songModeLocked(false); };
            x.enter = [this] { songModeLocked(!ctl.songMode); };
            x.norm = [this](double v) { songModeLocked(v >= 0.5); };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("songloop", "SongLoop", ctl.songLoop ? "ON" : "OFF");
            x.adjust = [this](int d, Gran) { songLoopLocked(d > 0); };
            x.setDefault = [this] { songLoopLocked(false); };
            x.enter = [this] { songLoopLocked(!ctl.songLoop); };
            x.norm = [this](double v) { songLoopLocked(v >= 0.5); };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("export", "Export", exporting.load() ? "EXPORTING" : "JOG=EXP");
            x.enter = [this] { askConfirmLocked(10, 0, 0, "EXPORT SONG? JOG=OK"); };
            f.push_back(std::move(x));
        }
    }

    // Datos de las paginas SEQ / STEP / NEXT SEQ / SONG para el LCD y los LEDs de los pads (ctlMu).
    void fillSeqPageLocked(PageSnap& ps) {
        lcdc::Model& m = ps.sm;
        const EngineStatus st = engine.snapshotStatus();
        int cur, next;
        seqShownLocked(st, cur, next);
        const bool running = seqRunning(st);
        const std::uint32_t g = gridTicks(ctl.viewGrid), pt = 16u * g;
        const std::string curName = ctl.seqNames[static_cast<size_t>(cur)];
        ps.blink = (clock() / (125 * kMs)) % 2 == 0;
        if (ctl.mode == Mode::SeqEdit || ctl.mode == Mode::StepSeq) {
            if (ctl.mode == Mode::SeqEdit) seqFollowLocked(st);
            applyViewLocked(st);
            const bool ok = engine.viewGeneration() >= ctl.viewGen;
            const int pages = pageCountLocked(st.loopTicks);
            if (running && st.loopTicks > 0) {
                const std::int64_t rel = static_cast<std::int64_t>(st.tick) - static_cast<std::int64_t>(ctl.viewPage) * pt;
                if (rel >= 0 && rel < static_cast<std::int64_t>(pt)) {
                    m.sqHead = static_cast<int>(rel / g);
                    m.sqHeadPx = static_cast<int>(rel * 128 / static_cast<std::int64_t>(pt));  // linea exacta sobre las 128 columnas de la rejilla
                }
            }
            auto cells = [&](int slot, std::array<std::uint8_t, 16>& out) {
                const std::uint16_t on = engine.viewMask(slot), acc = engine.viewAccent(slot);
                for (int k = 0; k < 16; ++k)
                    out[static_cast<size_t>(k)] = ((on >> k) & 1u) ? (((acc >> k) & 1u) ? 2 : 1) : 0;
            };
            if (ctl.mode == Mode::SeqEdit) {
                std::array<int, 6> pick6{{-1, -1, -1, -1, -1, -1}};
                int n = 0;
                if (ok) {
                    std::vector<std::pair<int, int>> byCount;  // (-cuenta, slot)
                    for (int s = 0; s < kSlots; ++s)
                        if (engine.viewCount(s) > 0) byCount.emplace_back(-static_cast<int>(engine.viewCount(s)), s);
                    std::sort(byCount.begin(), byCount.end());
                    for (size_t i = 0; i < byCount.size() && n < 6; ++i) pick6[static_cast<size_t>(n++)] = byCount[i].second;
                    for (int r : ctl.recent) {  // y, si faltan, los ultimos tocados
                        if (n >= 6 || r < 0) continue;
                        if (std::find(pick6.begin(), pick6.begin() + n, r) == pick6.begin() + n) pick6[static_cast<size_t>(n++)] = r;
                    }
                }
                for (int row = 0; row < n; ++row) {
                    m.sqNames[static_cast<size_t>(row)] = slotLabel(pick6[static_cast<size_t>(row)]);
                    cells(pick6[static_cast<size_t>(row)], m.sqGrid[static_cast<size_t>(row)]);
                }
                m.titleLeft = "SEQ " + seqNum(cur) + " " + curName;
                m.titleRight = "BAR " + std::to_string(std::min(ctl.viewPage, pages - 1) + 1) + "/" + std::to_string(pages);
            } else {
                const int slot = stepSlotLocked();
                if (ok) cells(slot, m.stSteps);
                ps.stepHue = hueAt(slot);
                const std::string nm = nameAt(slot);
                m.titleLeft = "STEP " + slotLabel(slot) + (nm.empty() ? std::string() : " " + nm);
                m.titleRight = "B" + std::to_string(std::min(ctl.viewPage, pages - 1) + 1) + " " + mk2playui::gridName(ctl.viewGrid);
            }
        } else if (ctl.mode == Mode::NextSeq) {
            m.nsCur = cur;
            m.nsNext = next;
            for (int i = 0; i < kSequenceCount; ++i) m.nsUsed[static_cast<size_t>(i)] = st.seqEventCount[static_cast<size_t>(i)] > 0;
            m.nsCurName = curName;
            m.nsNextName = next >= 0 ? ctl.seqNames[static_cast<size_t>(next)] : std::string();
            m.nsPx = st.loopTicks > 0 ? static_cast<int>(static_cast<std::uint64_t>(st.tick) * 154 / st.loopTicks) : 0;
            char b[24];
            std::snprintf(b, sizeof b, "B%03d.%d", std::min(static_cast<int>(st.bar), 999), std::min(static_cast<int>(st.beat), 4));
            m.titleLeft = "NEXT SEQ";
            m.titleRight = b;
        } else if (ctl.mode == Mode::Song) {
            const int n = static_cast<int>(ctl.song.size());
            const int curStep = std::min(std::max(ctl.songCur, 0), std::max(0, n - 1));
            const int top = std::min(std::max(curStep - 2, 0), std::max(0, n - 5));
            for (int i = 0; i < 5 && top + i < n; ++i) {
                const SongStep& s = ctl.song[static_cast<size_t>(top + i)];
                char b[48];
                std::snprintf(b, sizeof b, "%02d SEQ%02d x%d %s", top + i + 1, s.seq + 1, s.reps, ctl.seqNames[s.seq].c_str());
                m.sgLines.push_back(b);
            }
            if (n == 0) m.sgLines.push_back("(SONG VACIA)");
            m.sgSel = n > 0 ? curStep - top : -1;
            m.sgPlay = (running && st.songMode && n > 0 && st.songPos >= top && st.songPos < top + 5) ? st.songPos - top : -1;
            for (int i = 0; i < kSequenceCount; ++i) m.sgUsed[static_cast<size_t>(i)] = st.seqEventCount[static_cast<size_t>(i)] > 0;
            m.sgCurSeq = n > 0 ? ctl.song[static_cast<size_t>(curStep)].seq : -1;
            m.sgPlaySeq = (running && st.songMode && n > 0 && st.songPos >= 0 && st.songPos < n) ? ctl.song[static_cast<size_t>(st.songPos)].seq : -1;
            m.titleLeft = "SONG";
            m.titleRight = ctl.songMode ? (ctl.songLoop ? "ON LOOP" : "ON") : "OFF";
        }
    }

    // Exportacion offline (trabajador): ver "Exportar" en core/README.md.
    static std::string stampNow() {
        const std::time_t t = std::time(nullptr);
        std::tm tmv{};
#ifdef _WIN32
        localtime_s(&tmv, &t);
#else
        localtime_r(&t, &tmv);
#endif
        char b[32];
        std::strftime(b, sizeof b, "%Y%m%d-%H%M%S", &tmv);
        return b;
    }
    // <projectsDir>/../exports; si no se puede crear, <projectsDir>/exports. "" si no hay forma.
    static std::string exportsDirFor(std::string projDir) {
        namespace fs = std::filesystem;
        while (projDir.size() > 1 && (projDir.back() == '/' || projDir.back() == '\\')) projDir.pop_back();
        std::error_code ec;
        const fs::path base = fs::u8path(projDir);
        const fs::path parent = base.parent_path();
        if (!parent.empty()) {
            const fs::path p = parent / "exports";
            fs::create_directories(p, ec);
            if (!ec && fs::is_directory(p, ec)) return p.u8string();
        }
        ec.clear();
        const fs::path p = base / "exports";
        fs::create_directories(p, ec);
        return !ec && fs::is_directory(p, ec) ? p.u8string() : std::string();
    }
    void exportFail(const std::string& why) {
        std::lock_guard<std::mutex> lk(ctlMu);
        say("EXPORT FAILED: " + why);
    }
    void jobExport(const Job& j) {
        namespace fs = std::filesystem;
        struct Done {  // exporting = false pase lo que pase
            std::atomic<bool>& b;
            ~Done() { b.store(false); }
        } done{exporting};
        const bool isSong = j.id == "song";
        const int loops = std::min(std::max(j.slot, 1), 16);
        std::array<PadParams, kSlots> pads;
        std::array<std::shared_ptr<const Sample>, kSlots> smps;
        MachineParams gm;
        std::array<bool, kSlots> mut{};
        int volDb = 0;
        auto mixc = std::make_unique<MixCtl>();
        std::string proj, dir;
        std::vector<SongStep> song;
        {
            std::lock_guard<std::mutex> lk(ctlMu);
            pads = padParams;
            gm = ctl.mach;
            for (int i = 0; i < kSlots; ++i)  // mutes EFECTIVOS (con solo)
                mut[static_cast<size_t>(i)] = ctl.muted[static_cast<size_t>(i)] || (anySoloLocked() && !ctl.solo[static_cast<size_t>(i)]);
            volDb = ctl.volDb;
            *mixc = ctl.mx;
            song = ctl.song;
            dir = projDir;
            proj = sanitizeProjectName(!curProject.empty() ? curProject : (autoName.empty() ? std::string("PROJ") : autoName));
            if (proj.empty()) proj = "PROJ";
            std::lock_guard<std::mutex> sl(smpMu);
            smps = samples;
        }
        const EngineStatus st = engine.snapshotStatus();
        SequenceBank sbank;
        std::array<bool, kSequenceCount> need{};
        if (isSong) {
            if (song.empty()) {
                exportFail("SONG EMPTY");
                return;
            }
            for (const SongStep& s : song) need[s.seq] = true;
            sbank.song = song;
            sbank.songMode = true;
            sbank.songLoop = false;
            sbank.current = song[0].seq;
        } else {
            need[static_cast<size_t>(st.curSeq)] = true;
            sbank.current = st.curSeq;
        }
        for (int i = 0; i < kSequenceCount; ++i) {
            sbank.bars[static_cast<size_t>(i)] = st.seqBars[static_cast<size_t>(i)];
            if (need[static_cast<size_t>(i)] && !engine.copySequenceRange(i, 0, 0xFFFFFFFFu, sbank.events[static_cast<size_t>(i)], 3000)) {
                exportFail("NO SE PUDO LEER LA SECUENCIA");
                return;
            }
        }
        const int sr = rate.load() > 0 ? rate.load() : 48000;
        const double tps = st.tempo * static_cast<double>(kPpq) / (60.0 * static_cast<double>(sr));
        double totalTicks = 0.0;
        if (isSong) {
            for (const SongStep& s : song)
                totalTicks += static_cast<double>(s.reps) * sbank.bars[s.seq] * static_cast<double>(kTicksPerBar);
        } else {
            totalTicks = static_cast<double>(loops) * sbank.bars[static_cast<size_t>(st.curSeq)] * static_cast<double>(kTicksPerBar);
        }
        const std::int64_t endFrame = static_cast<std::int64_t>(std::ceil(totalTicks / tps - 2e-3));
        const std::int64_t totalFrames = endFrame + 2LL * sr;  // + 2 s de cola
        if (totalFrames > 1200LL * sr) {
            exportFail("MAS DE 20 MIN");
            return;
        }
        const std::string xdir = exportsDirFor(dir);
        if (xdir.empty()) {
            exportFail("SIN CARPETA EXPORTS");
            return;
        }
        std::string name = proj + "_" + (isSong ? "song" : "seq") + "_" + stampNow();
        fs::path path = fs::u8path(xdir) / fs::u8path(name + ".wav");
        for (int k = 2; fs::exists(path) && k < 1000; ++k) path = fs::u8path(xdir) / fs::u8path(name + "_" + std::to_string(k) + ".wav");
        // Motor offline PROPIO (no toca el del audio): mismos samples, PadParams, mutes y maquina.
        constexpr int kExBlock = 512;
        auto eng = std::make_unique<Engine>();
        eng->prepare(sr, kExBlock);
        {
            Sampler& sm = eng->sampler();
            for (int i = 0; i < kSlots; ++i) {
                if (smps[static_cast<size_t>(i)]) sm.setSample(i, smps[static_cast<size_t>(i)]);
                sm.setPadParams(i, pads[static_cast<size_t>(i)]);
            }
            sm.setMachine(gm);
            sm.setMasterGainDb(static_cast<float>(volDb));
            // STRETCH al tempo del export: se reusa el render instalado o se hace aqui (los identicos, una vez)
            std::vector<std::pair<StretchKey, std::shared_ptr<const StretchRender>>> done2;
            for (int i = 0; i < kSlots; ++i) {
                const auto k = static_cast<size_t>(i);
                const StretchKey key = stretchInfoOf(pads[k], smps[k], st.tempo).key;
                if (!key.src) continue;
                std::shared_ptr<const StretchRender> r;
                for (const auto& d : done2)
                    if (d.first == key) r = d.second;
                if (!r) {
                    std::lock_guard<std::mutex> lk(ctlMu);
                    for (const StretchPad& o : stretch)
                        if (o.render && o.inst == key) r = o.render;
                }
                if (!r) r = stretchRender(key.src, key.start, key.end, key.mode, key.len);
                if (!r) continue;
                done2.emplace_back(key, r);
                sm.setStretch(i, r);
            }
        }
        for (int i = 0; i < kSlots; ++i)
            if (mut[static_cast<size_t>(i)]) eng->setSlotMute(i, true);
        applyMix(*eng, *mixc);  // despues de prepare (que restablece los FX): cadenas, retornos y vol de programas
        eng->setTempo(st.tempo);
        eng->setMetronome(ClickMode::Off, false);
        eng->loadBank(sbank);
        std::vector<float> buf(static_cast<size_t>(kExBlock) * 2);
        std::int64_t ns = 0;
        for (int i = 0; i < 24; ++i) {  // 0,25 s en silencio: aplica los comandos y deja asentar la ganancia master
            eng->process(buf.data(), kExBlock, ns);
            ns += 1000000;
        }
        eng->playFromStart();
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        if (!f) {
            exportFail("NO SE PUDO CREAR EL ARCHIVO");
            return;
        }
        Sample hdr;
        hdr.sampleRate = sr;
        hdr.channels = 2;
        const std::vector<std::uint8_t> head = encodeWavFloat32(hdr);  // 44 bytes con tamanos 0
        f.write(reinterpret_cast<const char*>(head.data()), static_cast<std::streamsize>(head.size()));
        std::int64_t doneFrames = 0;
        bool stopped = false, aborted = false;
        int lastPct = 0;
        while (doneFrames < totalFrames) {
            if (!workerRun.load()) {
                aborted = true;
                break;
            }
            if (!stopped && doneFrames >= endFrame) {
                eng->stop();  // fin de la secuencia / song: las voces siguen sonando hasta apagarse (cola)
                stopped = true;
            }
            const std::int64_t want = (stopped ? totalFrames : endFrame) - doneFrames;
            const int n = static_cast<int>(std::min<std::int64_t>(kExBlock, want));
            eng->process(buf.data(), n, ns);
            ns += 1000000;
            for (int i = 0; i < n * 2; ++i)
                if (!std::isfinite(buf[static_cast<size_t>(i)])) buf[static_cast<size_t>(i)] = 0.0f;
            f.write(reinterpret_cast<const char*>(buf.data()), static_cast<std::streamsize>(static_cast<size_t>(n) * 8));
            doneFrames += n;
            const float prog = static_cast<float>(static_cast<double>(doneFrames) / static_cast<double>(totalFrames));
            exportProgress = prog;
            const int pct = static_cast<int>(prog * 100.0f);
            if (pct >= lastPct + 5 && pct < 100) {
                lastPct = pct;
                std::lock_guard<std::mutex> lk(ctlMu);
                say("EXPORT " + std::to_string(pct) + "%");
            }
        }
        if (!aborted) {  // tamanos de RIFF y data
            const std::uint64_t dataBytes = static_cast<std::uint64_t>(totalFrames) * 8;
            auto put32 = [&](std::streamoff at, std::uint32_t v) {
                f.seekp(at);
                char b[4] = {static_cast<char>(v & 0xFF), static_cast<char>((v >> 8) & 0xFF), static_cast<char>((v >> 16) & 0xFF),
                             static_cast<char>((v >> 24) & 0xFF)};
                f.write(b, 4);
            };
            put32(4, static_cast<std::uint32_t>(36 + dataBytes));
            put32(40, static_cast<std::uint32_t>(dataBytes));
        }
        f.flush();
        const bool good = !aborted && static_cast<bool>(f);
        f.close();
        if (!good) {
            std::error_code ec;
            fs::remove(path, ec);
            if (!aborted) exportFail("ERROR DE ESCRITURA");
            return;
        }
        exportProgress = 1.0f;
        std::lock_guard<std::mutex> lk(ctlMu);
        ctl.exportPath = path.u8string();
        say("EXPORTED " + path.filename().u8string());
    }

    void programFields(std::vector<Field>& f) {
        const int s = ctl.selectedSlot;
        const PadParams p = padParams[static_cast<size_t>(s)];
        const auto smp = sampleAt(s);
        const std::int64_t frames = smp ? static_cast<std::int64_t>(smp->frames()) : 0;
        const int sr = smp && smp->sampleRate > 0 ? smp->sampleRate : 1;
        {
            Field x = mk("pad", "Pad", slotLabel(s));
            x.adjust = [this](int d, Gran g) { selectPadDelta(enumStep(d, g)); };
            x.norm = [this](double v) {
                ctl.selectedSlot = bank.load() * kPadsPerBank + std::min(15, static_cast<int>(v * 16));
            };
            f.push_back(std::move(x));
        }
        {
            std::string nm = nameAt(s);
            f.push_back(mk("sample", "Sample", nm.empty() ? std::string("-") : nm, false));
        }
        f.push_back(mk("len", "Len", fmt("%.3f", static_cast<double>(frames) / sr), false));
        {
            Field x = mk("tune", "Tune", fmt("%+05.1f", p.tuneSemis));
            x.adjust = [this, s](int d, Gran g) {
                editPad(s, [&](PadParams& q) {
                    q.tuneSemis = static_cast<float>(
                        std::min(24.0, std::max(-24.0, std::round((q.tuneSemis + d * pick(g, 1.0, 0.1, 12.0)) * 10.0) / 10.0)));
                });
            };
            x.setDefault = [this, s] { editPad(s, [](PadParams& q) { q.tuneSemis = 0.0f; }); };
            x.norm = [this, s](double v) {
                editPad(s, [&](PadParams& q) { q.tuneSemis = static_cast<float>(std::round((-24.0 + v * 48.0) * 10.0) / 10.0); });
            };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("vol", "Vol", fmt("%+.1fdB", p.gainDb));
            x.adjust = [this, s](int d, Gran g) {
                editPad(s, [&](PadParams& q) {
                    q.gainDb = static_cast<float>(
                        std::min(12.0, std::max(-60.0, std::round((q.gainDb + d * pick(g, 1.0, 0.1, 10.0)) * 10.0) / 10.0)));
                });
            };
            x.setDefault = [this, s] { editPad(s, [](PadParams& q) { q.gainDb = 0.0f; }); };
            x.norm = [this, s](double v) {
                editPad(s, [&](PadParams& q) { q.gainDb = static_cast<float>(std::round(-60.0 + v * 72.0)); });
            };
            f.push_back(std::move(x));
        }
        {
            const int u = static_cast<int>(std::lround(p.pan * 50.0));
            Field x = mk("pan", "Pan", u == 0 ? std::string("C") : (u < 0 ? "L" : "R") + std::to_string(std::abs(u)));
            x.adjust = [this, s](int d, Gran g) {
                editPad(s, [&](PadParams& q) {
                    const int cu = static_cast<int>(std::lround(q.pan * 50.0));
                    q.pan = static_cast<float>(std::min(50, std::max(-50, cu + d * pick(g, 2, 1, 20)))) / 50.0f;
                });
            };
            x.setDefault = [this, s] { editPad(s, [](PadParams& q) { q.pan = 0.0f; }); };
            x.norm = [this, s](double v) {
                editPad(s, [&](PadParams& q) { q.pan = static_cast<float>(std::round(-50.0 + v * 100.0)) / 50.0f; });
            };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("mode", "Mode", p.mode == PadParams::NoteOn ? "NOTEON" : "ONESHOT");
            x.adjust = [this, s](int d, Gran) {
                editPad(s, [&](PadParams& q) { q.mode = d > 0 ? PadParams::NoteOn : PadParams::OneShot; });
            };
            x.setDefault = [this, s] { editPad(s, [](PadParams& q) { q.mode = PadParams::OneShot; }); };
            x.norm = [this, s](double v) {
                editPad(s, [&](PadParams& q) { q.mode = v >= 0.5 ? PadParams::NoteOn : PadParams::OneShot; });
            };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("poly", "Poly", p.poly ? "POLY" : "MONO");
            x.adjust = [this, s](int d, Gran) { editPad(s, [&](PadParams& q) { q.poly = d < 0; }); };
            x.setDefault = [this, s] { editPad(s, [](PadParams& q) { q.poly = true; }); };
            x.norm = [this, s](double v) { editPad(s, [&](PadParams& q) { q.poly = v < 0.5; }); };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("choke", "Choke", p.chokeGroup == 0 ? std::string("OFF") : std::to_string(p.chokeGroup));
            x.adjust = [this, s](int d, Gran g) {
                editPad(s, [&](PadParams& q) { q.chokeGroup = std::min(8, std::max(0, q.chokeGroup + enumStep(d, g))); });
            };
            x.setDefault = [this, s] { editPad(s, [](PadParams& q) { q.chokeGroup = 0; }); };
            x.norm = [this, s](double v) {
                editPad(s, [&](PadParams& q) { q.chokeGroup = std::min(8, static_cast<int>(v * 9)); });
            };
            f.push_back(std::move(x));
        }
        // Envolvente: atk, dec, rel (ms) y sus (%).
        struct EnvDef {
            const char* id;
            const char* label;
            float PadParams::*m;
            double maxv, step, def;
        };
        static const EnvDef kEnv[3] = {{"atk", "Atk", &PadParams::attackMs, 2000.0, 10.0, 0.0},
                                  {"dec", "Dec", &PadParams::decayMs, 2000.0, 10.0, 0.0},
                                  {"rel", "Rel", &PadParams::releaseMs, 5000.0, 10.0, 30.0}};
        auto msField = [&](const EnvDef& ms) {
            Field x = mk(ms.id, ms.label, fmt("%.0fms", p.*ms.m));
            const EnvDef* m = &ms;
            x.adjust = [this, s, m](int d, Gran g) {
                editPad(s, [&](PadParams& q) {  // normal 10 ms, fino 1, grueso 100
                    q.*(m->m) = static_cast<float>(
                        std::min(m->maxv, std::max(0.0, std::round(q.*(m->m) + d * pick(g, m->step, 1.0, m->step * 10.0)))));
                });
            };
            x.setDefault = [this, s, m] { editPad(s, [&](PadParams& q) { q.*(m->m) = static_cast<float>(m->def); }); };
            x.norm = [this, s, m](double v) {
                editPad(s, [&](PadParams& q) { q.*(m->m) = static_cast<float>(std::round(v * m->maxv)); });
            };
            return x;
        };
        f.push_back(msField(kEnv[0]));
        f.push_back(msField(kEnv[1]));
        auto pctField = [&](const char* id, const char* label, float PadParams::*mem, double def) {
            Field x = mk(id, label, fmt("%.0f%%", p.*mem * 100.0f));
            x.adjust = [this, s, mem](int d, Gran g) {
                editPad(s, [&](PadParams& q) {
                    const double pc = std::round(q.*mem * 100.0) + d * pick(g, 5, 1, 25);
                    q.*mem = static_cast<float>(std::min(100.0, std::max(0.0, pc)) / 100.0);
                });
            };
            x.setDefault = [this, s, mem, def] { editPad(s, [&](PadParams& q) { q.*mem = static_cast<float>(def); }); };
            x.norm = [this, s, mem](double v) {
                editPad(s, [&](PadParams& q) { q.*mem = static_cast<float>(std::round(v * 100.0) / 100.0); });
            };
            return x;
        };
        f.push_back(pctField("sus", "Sus", &PadParams::sustain, 1.0));
        f.push_back(msField(kEnv[2]));
        {
            const std::int64_t en = p.sampleEnd > 0 ? std::min<std::int64_t>(p.sampleEnd, frames) : frames;
            Field x = mk("start", "Start", smp ? fmt("%.3f", static_cast<double>(p.sampleStart) / sr) : std::string("-"));
            x.adjust = [this, s, frames, sr](int d, Gran g) {
                if (frames <= 0) return;
                const std::int64_t step = std::max<std::int64_t>(1, pick<std::int64_t>(g, sr / 100, sr / 1000, sr / 10));  // 10 ms / 1 ms / 100 ms
                editPad(s, [&](PadParams& q) {
                    const std::int64_t e = q.sampleEnd > 0 ? std::min<std::int64_t>(q.sampleEnd, frames) : frames;
                    const std::int64_t v = std::min(std::max<std::int64_t>(static_cast<std::int64_t>(q.sampleStart) + d * step, 0),
                                                    std::max<std::int64_t>(0, e - 1));
                    q.sampleStart = static_cast<std::uint32_t>(v);
                });
            };
            x.setDefault = [this, s] { editPad(s, [](PadParams& q) { q.sampleStart = 0; }); };
            x.norm = [this, s, frames](double v) {
                if (frames <= 0) return;
                editPad(s, [&](PadParams& q) {
                    const std::int64_t e = q.sampleEnd > 0 ? std::min<std::int64_t>(q.sampleEnd, frames) : frames;
                    q.sampleStart = static_cast<std::uint32_t>(static_cast<double>(std::max<std::int64_t>(0, e - 1)) * v);
                });
            };
            f.push_back(std::move(x));
            Field y = mk("end", "End", smp ? fmt("%.3f", static_cast<double>(en) / sr) : std::string("-"));
            y.adjust = [this, s, frames, sr](int d, Gran g) {
                if (frames <= 0) return;
                const std::int64_t step = std::max<std::int64_t>(1, pick<std::int64_t>(g, sr / 100, sr / 1000, sr / 10));
                editPad(s, [&](PadParams& q) {
                    const std::int64_t e = q.sampleEnd > 0 ? std::min<std::int64_t>(q.sampleEnd, frames) : frames;
                    const std::int64_t v = std::min(std::max<std::int64_t>(e + d * step, static_cast<std::int64_t>(q.sampleStart) + 1), frames);
                    q.sampleEnd = v >= frames ? 0u : static_cast<std::uint32_t>(v);
                });
            };
            y.setDefault = [this, s] { editPad(s, [](PadParams& q) { q.sampleEnd = 0; }); };
            y.norm = [this, s, frames](double v) {
                if (frames <= 0) return;
                editPad(s, [&](PadParams& q) {
                    const std::int64_t lo = static_cast<std::int64_t>(q.sampleStart) + 1;
                    const std::int64_t e = lo + static_cast<std::int64_t>(static_cast<double>(frames - lo) * v);
                    q.sampleEnd = e >= frames ? 0u : static_cast<std::uint32_t>(e);
                });
            };
            f.push_back(std::move(y));
        }
        f.push_back(pctField("velsens", "VelSens", &PadParams::velSens, 1.0));
        // Filtro por pad
        {
            static const char* const n[4] = {"OFF", "LP", "HP", "BP"};
            Field x = mk("ftype", "FType", n[std::min(3, static_cast<int>(p.filterType))]);
            x.adjust = [this, s](int d, Gran g) {
                editPad(s, [&](PadParams& q) {
                    q.filterType = static_cast<FilterType>(std::min(3, std::max(0, static_cast<int>(q.filterType) + enumStep(d, g))));
                });
            };
            x.setDefault = [this, s] { editPad(s, [](PadParams& q) { q.filterType = FilterType::Off; }); };
            x.norm = [this, s](double v) {
                editPad(s, [&](PadParams& q) { q.filterType = static_cast<FilterType>(std::min(3, static_cast<int>(v * 4))); });
            };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("cutoff", "Cutoff",
                         p.cutoffHz >= 1000.0f ? fmt("%.1fkHz", p.cutoffHz / 1000.0) : fmt("%.0fHz", p.cutoffHz));
            x.adjust = [this, s](int d, Gran g) {  // un clic = un tercio de octava (fino: un doceavo; grueso: una octava)
                editPad(s, [&](PadParams& q) {
                    const double hz = static_cast<double>(q.cutoffHz) * std::pow(2.0, d * pick(g, 4.0, 1.0, 12.0) / 12.0);
                    q.cutoffHz = static_cast<float>(std::min(20000.0, std::max(20.0, hz)));
                });
            };
            x.setDefault = [this, s] { editPad(s, [](PadParams& q) { q.cutoffHz = 20000.0f; }); };
            x.norm = [this, s](double v) {
                editPad(s, [&](PadParams& q) { q.cutoffHz = static_cast<float>(20.0 * std::pow(1000.0, std::min(std::max(v, 0.0), 1.0))); });
            };
            f.push_back(std::move(x));
        }
        f.push_back(pctField("reso", "Reso", &PadParams::reso, 0.0));
        {
            Field x = mk("fenv", "FEnv", fmt("%+.1foct", p.filterEnvAmt));
            x.adjust = [this, s](int d, Gran g) {
                editPad(s, [&](PadParams& q) {
                    q.filterEnvAmt = static_cast<float>(
                        std::min(4.0, std::max(-4.0, std::round((q.filterEnvAmt + d * pick(g, 0.5, 0.1, 2.0)) * 10.0) / 10.0)));
                });
            };
            x.setDefault = [this, s] { editPad(s, [](PadParams& q) { q.filterEnvAmt = 0.0f; }); };
            x.norm = [this, s](double v) {
                editPad(s, [&](PadParams& q) { q.filterEnvAmt = static_cast<float>(std::round((-4.0 + v * 8.0) * 10.0) / 10.0); });
            };
            f.push_back(std::move(x));
        }
        {
            static const EnvDef kFdec = {"fdecay", "FDec", &PadParams::filterEnvDecayMs, 5000.0, 10.0, 200.0};
            f.push_back(msField(kFdec));
        }
        {  // maquina del pad: GLOBAL (-1) o un preset (CUSTOM usa los parametros CUSTOM globales)
            Field x = mk("mach", "Mach", p.machine < 0 ? std::string("GLOBAL") : std::string(machinePreset(p.machine).name));
            auto setM = [this, s](int v) {
                editPad(s, [&](PadParams& q) { q.machine = std::min(std::max(v, kMachineGlobal), kMachineCount - 1); });
                const int m = padParams[static_cast<size_t>(s)].machine;
                say(std::string("MACH: ") + (m < 0 ? "GLOBAL" : machinePreset(m).name));
            };
            x.adjust = [this, s, setM](int d, Gran g) { setM(padParams[static_cast<size_t>(s)].machine + enumStep(d, g)); };
            x.setDefault = [setM] { setM(kMachineGlobal); };
            x.norm = [setM](double v) { setM(std::min(kMachineCount, static_cast<int>(v * (kMachineCount + 1))) - 1); };
            f.push_back(std::move(x));
        }
        bakeFields(f, s);
        stretchFields(f, s);
    }

    // ---- STRETCH (al FINAL de PROGRAM y de SAMPLE/TRIM para no mover indices) ----
    void stretchFields(std::vector<Field>& f, int s) {
        const PadParams& p = padParams[static_cast<size_t>(s)];
        const bool on = p.stretchMode != StretchMode::Off;
        {
            static const char* const n[4] = {"OFF", "TAPE", "BEATS", "SMOOTH"};
            Field x = mk("stretch", "Stretch", n[static_cast<int>(p.stretchMode) & 3]);
            x.adjust = [this, s](int d, Gran g) {
                const int cur = static_cast<int>(padParams[static_cast<size_t>(s)].stretchMode);
                setStretchModeLocked(s, static_cast<StretchMode>(std::min(3, std::max(0, cur + enumStep(d, g)))));
            };
            x.setDefault = [this, s] { setStretchModeLocked(s, StretchMode::Off); };
            x.norm = [this, s](double v) { setStretchModeLocked(s, static_cast<StretchMode>(std::min(3, std::max(0, static_cast<int>(v * 4))))); };
            f.push_back(std::move(x));
        }
        {
            std::string v = "-";
            if (on) {
                const StretchInfo in = stretchInfoLocked(s);
                v = stretchBarsText(p.stretchBars) + "BAR";
                if (in.state == StretchState::Pending) v += " ...";
                else if (in.state == StretchState::Ready || in.state == StretchState::Tape) v += fmt(" x%.2f", in.ratio);
                else if (in.state == StretchState::Range) v += " RANGE";
                else if (in.state == StretchState::TooLong) v += " >90S";
                else if (in.state == StretchState::Mem) v += " MEM";
            }
            Field x = mk("slen", "SLen", v, on);
            auto setIdx = [this, s](int i) {
                editPad(s, [&](PadParams& q) { q.stretchBars = kStretchLens[std::min(std::max(i, 0), kStretchLenCount - 1)]; });
            };
            x.adjust = [this, s, setIdx](int d, Gran g) {
                setIdx(stretchLenIndex(padParams[static_cast<size_t>(s)].stretchBars) + enumStep(d, g));
            };
            x.setDefault = [this, s] {  // el mas cercano a la duracion natural
                const StretchMode m = padParams[static_cast<size_t>(s)].stretchMode;
                setStretchModeLocked(s, StretchMode::Off);
                setStretchModeLocked(s, m);
            };
            x.norm = [setIdx](double v2) { setIdx(static_cast<int>(v2 * kStretchLenCount)); };
            f.push_back(std::move(x));
        }
    }

    // ---- BAKE (campos al FINAL de PROGRAM para no mover indices) ----
    static std::string bakeMaskText(int mask) {
        if (mask == kBkAll) return "ALL";
        if (mask == 0) return "NONE";
        static const struct {
            int bit;
            const char* t;
        } k[] = {{kBkTune, "TUN"}, {kBkMach, "MCH"}, {kBkFilt, "FLT"}, {kBkTrim, "TRM"}, {kBkEnv, "ENV"}};
        std::string r;
        for (const auto& e : k)
            if (mask & e.bit) r += (r.empty() ? "" : "+") + std::string(e.t);
        return r;
    }
    BakeOptions bakeOptionsLocked() const {
        BakeOptions o;
        o.tune = (ctl.bakeMask & kBkTune) != 0;
        o.mach = (ctl.bakeMask & kBkMach) != 0;
        o.filt = (ctl.bakeMask & kBkFilt) != 0;
        o.trim = (ctl.bakeMask & kBkTrim) != 0;
        o.env = (ctl.bakeMask & kBkEnv) != 0;
        o.normalize = ctl.bakeNorm;
        return o;
    }
    bool unbakeAvailable(int slot) const {
        if (slot < 0 || slot >= kSlots) return false;
        std::lock_guard<std::mutex> lk(smpMu);
        return bakeUndo[static_cast<size_t>(slot)].valid;
    }
    void bakeFields(std::vector<Field>& f, int s) {
        {  // que hornear: recorre combinaciones tipicas; los 5 campos de abajo afinan bit a bit
            Field x = mk("bwhat", "BkWhat", bakeMaskText(ctl.bakeMask));
            x.adjust = [this](int d, Gran g) {
                int i = -1;
                for (int k = 0; k < kBkPresetCount; ++k)
                    if (kBkPresets[k] == ctl.bakeMask) i = k;
                if (i < 0) i = d > 0 ? -1 : kBkPresetCount;  // mascara a medida: entra por el extremo
                i = std::min(std::max(i + enumStep(d, g), 0), kBkPresetCount - 1);
                ctl.bakeMask = kBkPresets[i];
            };
            x.setDefault = [this] { ctl.bakeMask = kBkDefault; };
            f.push_back(std::move(x));
        }
        auto bit = [&](const char* id, const char* label, int mask) {
            Field x = mk(id, label, (ctl.bakeMask & mask) ? "ON" : "OFF");
            x.adjust = [this, mask](int d, Gran) { ctl.bakeMask = d > 0 ? (ctl.bakeMask | mask) : (ctl.bakeMask & ~mask); };
            x.setDefault = [this, mask] {
                ctl.bakeMask = (kBkDefault & mask) ? (ctl.bakeMask | mask) : (ctl.bakeMask & ~mask);
            };
            f.push_back(std::move(x));
        };
        bit("btune", "BkTune", kBkTune);
        bit("bmach", "BkMach", kBkMach);
        bit("bfilt", "BkFilt", kBkFilt);
        bit("btrim", "BkTrim", kBkTrim);
        bit("benv", "BkEnv", kBkEnv);
        {
            Field x = mk("bnorm", "BkNorm", ctl.bakeNorm ? "ON" : "OFF");
            x.adjust = [this](int d, Gran) { ctl.bakeNorm = d > 0; };
            x.setDefault = [this] { ctl.bakeNorm = false; };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("bake", "BAKE", baking.load() ? "BAKING..." : "JOG=BAKE");
            x.enter = [this, s] { askBakeLocked(s, -1); };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("quality", "Qual", bakeQualityName(ctl.bakeQual));
            x.adjust = [this](int d, Gran g) {
                ctl.bakeQual = std::min(std::max(ctl.bakeQual + enumStep(d, g), 0), kBakeQualityCount - 1);
            };
            x.setDefault = [this] { ctl.bakeQual = 0; };
            x.enter = [this, s] { askBakeLocked(s, ctl.bakeQual); };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("unbake", "Unbake", unbakeAvailable(s) ? "JOG=UNDO" : "-");
            x.enter = [this, s] { doUnbakeLocked(s); };
            f.push_back(std::move(x));
        }
    }

    // =========================================================================
    // Edicion y troceo de samples (pagina SAMPLE). Todo con ctlMu tomado salvo los jobSe* del trabajador.
    // =========================================================================
    std::int64_t seFramesLocked() const { return se.smp ? static_cast<std::int64_t>(se.smp->frames()) : 0; }
    int seZoomVal() const { return 1 << se.zoomIdx; }
    bool seBusyLocked() const { return se.chopBusy || seWork.load() > 0; }
    int seDestLocked() const {  // primer pad de destino: el indicado o el pad 1 del banco siguiente (o el actual)
        if (se.destSlot >= 0) return se.destSlot;
        const int bk = std::min(std::max(se.slot, 0), kSlots - 1) / kPadsPerBank;
        return (bk + 1 < kBanks ? bk + 1 : bk) * kPadsPerBank;
    }
    // Vista: 1/zoom del sample centrada en el cursor.
    void seView(std::int64_t& vs, std::int64_t& vl) const {
        const std::int64_t fr = std::max<std::int64_t>(1, seFramesLocked());
        vl = std::max<std::int64_t>(1, fr / seZoomVal());
        vs = std::min(std::max<std::int64_t>((se.liveOn && se.follow >= 0 ? se.follow : se.cursor) - vl / 2, 0), std::max<std::int64_t>(0, fr - vl));
    }
    // Paso de start / end / cursor (frames): depende del zoom (normal ~ 1 columna del LCD, fino, grueso x10).
    std::int64_t seStep(Gran g) const {
        std::int64_t vs, vl;
        seView(vs, vl);
        const std::int64_t normal = std::max<std::int64_t>(1, vl / 200);
        return pick<std::int64_t>(g, normal, std::max<std::int64_t>(1, vl / 4000), normal * 10);
    }
    double seBpmLocked() const {
        if (!se.smp || se.smp->sampleRate <= 0) return 0.0;
        if (se.smp->acidBpm > 0.0) return se.smp->acidBpm;
        const double secs = static_cast<double>(se.end - se.start) / se.smp->sampleRate;
        return secs > 0.0 ? se.bars * 4.0 * 60.0 / secs : 0.0;
    }
    static const char* seChopId(SeChop c) {
        static const char* const n[6] = {"equal", "trans", "bpm", "manual", "live", "trim"};
        return n[static_cast<int>(c)];
    }
    bool seFreeFormLocked() const { return se.chop == SeChop::Manual || se.chop == SeChop::Live; }  // cortes editables a mano

    // Recalcula los slices segun el troceo. EQUAL / BPM / MANUAL al instante; TRANS en el trabajador (placeholder = solo
    // start hasta que acabe; cada llamada invalida el analisis anterior y el trabajador lo cancela).
    void seRecomputeLocked(bool fresh) {
        ++se.gen;
        seGenA = se.gen;
        se.chopBusy = false;
        if (fresh) {
            seLiveStopLocked();
            se.liveHist.clear();
        }
        if (!se.smp) {
            se.slices.clear();
            se.slicePad.clear();
            se.sel = 0;
            return;
        }
        const auto st = static_cast<std::uint32_t>(se.start), en = static_cast<std::uint32_t>(se.end);
        switch (se.chop) {
            case SeChop::Live: {  // conserva los marcadores (con su pad) que sigan dentro de la region
                std::vector<std::uint32_t> v(1, st);
                std::vector<int> vp(1, -1);
                if (!fresh && se.slicePad.size() == se.slices.size() && !se.slices.empty()) vp[0] = se.slicePad[0];
                if (!fresh && se.slicePad.size() == se.slices.size())
                    for (size_t i = 1; i < se.slices.size(); ++i) {
                        const std::uint32_t p = se.slices[i];
                        if (p > st && p < en && p > v.back()) {
                            v.push_back(p);
                            vp.push_back(se.slicePad[i]);
                        }
                    }
                se.slices = std::move(v);
                se.slicePad = std::move(vp);
                break;
            }
            case SeChop::Trim: se.slices.assign(1, st); break;  // sin trocear: solo el inicio de la region
            case SeChop::Equal: se.slices = chopEqual(st, en, se.count); break;
            case SeChop::Bpm: se.slices = chopBpm(st, en, se.smp->sampleRate, se.smp->acidBpm, se.bars, se.count); break;
            case SeChop::Manual: {
                std::vector<std::uint32_t> v;
                v.push_back(st);
                if (!fresh)
                    for (std::uint32_t p : se.slices)
                        if (p > st && p < en && p > v.back()) v.push_back(p);
                se.slices = v;
                break;
            }
            case SeChop::Trans: {
                se.slices.assign(1, st);
                se.chopBusy = true;
                Job j;
                j.kind = JobKind::SeChop;
                j.gen = se.gen;
                startWorker();
                post(std::move(j));
                break;
            }
        }
        if (se.chop != SeChop::Live) se.slicePad.clear();
        se.sel = std::min(std::max(se.sel, 0), std::max(0, static_cast<int>(se.slices.size()) - 1));
    }
    // Sincroniza el estado con el pad seleccionado (nuevo pad o sample distinto: region y troceo desde cero).
    void seSyncLocked() {
        const int slot = ctl.selectedSlot;
        const auto smp = sampleAt(slot);
        if (se.slot == slot && se.smp == smp) return;
        se.slot = slot;
        se.smp = smp;
        se.sel = 0;
        // Un pad que no es corte devuelve el troceo global que el usuario tenia antes de entrar en TRIM
        const auto leaveTrim = [this] {
            se.trimOk = false;
            if (se.hasSaved) {
                se.chop = se.savedChop;
                se.hasSaved = false;
            } else if (se.chop == SeChop::Trim) {
                se.chop = SeChop::Equal;
            }
        };
        if (!smp || smp->frames() == 0) {
            se.smp = nullptr;
            se.start = se.end = se.cursor = 0;
            leaveTrim();
            seRecomputeLocked(true);
            return;
        }
        const std::int64_t fr = static_cast<std::int64_t>(smp->frames());
        const PadParams& p = padParams[static_cast<size_t>(slot)];
        se.start = p.sampleStart < fr ? static_cast<std::int64_t>(p.sampleStart) : 0;
        se.end = p.sampleEnd > 0 ? std::min<std::int64_t>(p.sampleEnd, fr) : fr;
        if (se.end <= se.start) {
            se.start = 0;
            se.end = fr;
        }
        se.cursor = se.start;
        if (se.start > 0 || se.end < fr) {  // el pad ya es un corte: se ajusta, no se vuelve a trocear
            se.trimOk = true;
            if (!se.hasSaved) {
                se.savedChop = se.chop == SeChop::Trim ? SeChop::Equal : se.chop;
                se.hasSaved = true;
            }
            se.chop = SeChop::Trim;
        } else {
            leaveTrim();
        }
        seRecomputeLocked(true);
    }
    // Otros pads (cualquier banco) que comparten el MISMO Sample y son un corte (sub-rango): slot y region.
    struct SeNb {
        int slot = 0;
        std::int64_t a = 0, b = 0;
    };
    std::vector<SeNb> seNeighborsLocked() const {
        std::vector<SeNb> v;
        if (!se.smp) return v;
        const std::int64_t fr = seFramesLocked();
        std::lock_guard<std::mutex> lk(smpMu);
        for (int s = 0; s < kSlots; ++s) {
            if (s == se.slot || samples[static_cast<size_t>(s)] != se.smp) continue;
            const PadParams& q = padParams[static_cast<size_t>(s)];
            SeNb n;
            n.slot = s;
            n.a = q.sampleStart;
            n.b = q.sampleEnd > 0 ? std::min<std::int64_t>(q.sampleEnd, fr) : fr;
            if (n.a >= n.b || (n.a == 0 && n.b >= fr)) continue;  // vacio o region completa: no es un corte
            v.push_back(n);
        }
        return v;
    }
    void seToManualLocked() {
        if (seFreeFormLocked()) return;  // MANUAL y LIVE ya admiten edicion a mano
        se.chop = SeChop::Manual;
        ++se.gen;  // cancela un analisis en curso
        seGenA = se.gen;
        se.chopBusy = false;
    }
    // Start / End de la REGION = inicio / fin con que suena el pad: se escriben tambien en sus PadParams por el mismo
    // camino que PROGRAM (editPad: llega al Sampler y se guarda en el proyecto). 0 en End = hasta el final del sample.
    // No toca seSyncLocked (solo re-sincroniza si cambia el slot o el sample), asi que no borra el troceo.
    void sePushRegionLocked() {
        if (!se.smp || se.slot < 0 || se.slot >= kSlots) return;
        const std::int64_t fr = seFramesLocked();
        const auto st = static_cast<std::uint32_t>(std::max<std::int64_t>(0, se.start));
        const std::uint32_t en = se.end >= fr ? 0u : static_cast<std::uint32_t>(se.end);
        const PadParams& cur = padParams[static_cast<size_t>(se.slot)];
        if (cur.sampleStart == st && cur.sampleEnd == en) return;
        editPad(se.slot, [&](PadParams& q) {
            q.sampleStart = st;
            q.sampleEnd = en;
        });
    }
    void seSetStartLocked(std::int64_t f) {
        seSyncLocked();
        if (!se.smp) return;
        f = std::min(std::max<std::int64_t>(f, 0), se.end - 1);
        // LINK (TRIM): el final de los vecinos adyacentes (su fin == mi inicio, +-1 frame) sigue a mi inicio y no cruza
        // el inicio de ese vecino
        std::vector<int> linked;
        if (se.chop == SeChop::Trim && se.link) {
            for (const SeNb& n : seNeighborsLocked())
                if (std::llabs(n.b - se.start) <= 1) {
                    linked.push_back(n.slot);
                    f = std::max(f, n.a + 1);
                }
            f = std::min(f, se.end - 1);
        }
        if (f == se.start) return;
        se.start = f;
        sePushRegionLocked();
        for (int s : linked) editPad(s, [&](PadParams& q) { q.sampleEnd = static_cast<std::uint32_t>(f); });
        if (seFreeFormLocked()) {
            const bool live = se.chop == SeChop::Live && se.slicePad.size() == se.slices.size();
            std::vector<std::uint32_t> v(1, static_cast<std::uint32_t>(f));
            std::vector<int> vp(1, live ? se.slicePad[0] : -1);
            for (size_t i = 1; i < se.slices.size(); ++i)
                if (se.slices[i] > v.back()) {
                    v.push_back(se.slices[i]);
                    vp.push_back(live ? se.slicePad[i] : -1);
                }
            se.slices = v;
            if (se.chop == SeChop::Live) se.slicePad = vp;
            se.sel = std::min(se.sel, static_cast<int>(se.slices.size()) - 1);
        } else {
            seRecomputeLocked(false);
        }
    }
    void seSetEndLocked(std::int64_t f) {
        seSyncLocked();
        if (!se.smp) return;
        f = std::min(std::max<std::int64_t>(f, se.start + 1), seFramesLocked());
        // LINK (TRIM): el inicio de los vecinos adyacentes (su inicio == mi final, +-1 frame) sigue a mi final y no cruza
        // el final de ese vecino
        std::vector<int> linked;
        if (se.chop == SeChop::Trim && se.link) {
            for (const SeNb& n : seNeighborsLocked())
                if (std::llabs(n.a - se.end) <= 1) {
                    linked.push_back(n.slot);
                    f = std::min(f, n.b - 1);
                }
            f = std::max(f, se.start + 1);
        }
        if (f == se.end) return;
        se.end = f;
        sePushRegionLocked();
        for (int s : linked) editPad(s, [&](PadParams& q) { q.sampleStart = static_cast<std::uint32_t>(f); });
        if (seFreeFormLocked()) {
            while (se.slices.size() > 1 && static_cast<std::int64_t>(se.slices.back()) >= f) {
                se.slices.pop_back();
                if (se.slicePad.size() > se.slices.size()) se.slicePad.pop_back();
            }
            se.sel = std::min(se.sel, static_cast<int>(se.slices.size()) - 1);
        } else {
            seRecomputeLocked(false);
        }
    }
    // ---- Start / End del slice seleccionado (el ultimo pad golpeado, o el campo slice) ----
    // En MANUAL / LIVE con cortes (2+ slices), los campos Start y End editan los bordes del slice seleccionado (cortes
    // enlazados: mover el final de uno mueve el inicio del siguiente). El inicio del 1.º y el final del ultimo son la
    // region entera, sin poder pasar por encima de otro corte. En EQUAL/TRANS/BPM los cortes salen de la region, asi
    // que Start / End siguen siendo la region (y se vuelve a trocear); para retocar uno, pasar a MANUAL los conserva.
    bool seChoppedLocked() const {
        return se.smp && seFreeFormLocked() && se.slices.size() >= 2 && se.sel >= 0 && se.sel < static_cast<int>(se.slices.size());
    }
    bool seSelInnerStartLocked() const { return seChoppedLocked() && se.sel > 0; }
    bool seSelInnerEndLocked() const { return seChoppedLocked() && se.sel + 1 < static_cast<int>(se.slices.size()); }
    std::int64_t seSelStartLocked() const { return seSelInnerStartLocked() ? static_cast<std::int64_t>(se.slices[static_cast<size_t>(se.sel)]) : se.start; }
    std::int64_t seSelEndLocked() const { return seSelInnerEndLocked() ? static_cast<std::int64_t>(se.slices[static_cast<size_t>(se.sel) + 1]) : se.end; }
    // Rango valido del borde: Start entre el inicio del slice anterior y el final del propio; End entre el inicio
    // propio y el final del siguiente. Sin trocear (o en el borde exterior de EQUAL/TRANS/BPM) = la region de siempre.
    std::pair<std::int64_t, std::int64_t> seSelStartRangeLocked() const {
        if (seSelInnerStartLocked()) return {static_cast<std::int64_t>(se.slices[static_cast<size_t>(se.sel) - 1]) + 1, seSelEndLocked() - 1};
        if (seChoppedLocked()) return {0, static_cast<std::int64_t>(se.slices[1]) - 1};  // no borra cortes
        return {0, se.end - 1};
    }
    std::pair<std::int64_t, std::int64_t> seSelEndRangeLocked() {
        const std::int64_t fr = seFramesLocked();
        if (seSelInnerEndLocked()) {
            const size_t n = static_cast<size_t>(se.sel) + 2;
            return {seSelStartLocked() + 1, (n < se.slices.size() ? static_cast<std::int64_t>(se.slices[n]) : se.end) - 1};
        }
        if (seChoppedLocked()) return {static_cast<std::int64_t>(se.slices.back()) + 1, fr};
        return {se.start + 1, fr};
    }
    void seSetSelStartLocked(std::int64_t f) {
        seSyncLocked();
        if (!se.smp) return;
        const auto [lo, hi] = seSelStartRangeLocked();
        if (hi < lo) return;
        f = std::min(std::max(f, lo), hi);
        if (!seSelInnerStartLocked()) {
            const int keep = se.sel;
            seSetStartLocked(f);
            se.sel = std::min(std::max(keep, 0), std::max(0, static_cast<int>(se.slices.size()) - 1));
            se.cursor = se.start;
            return;
        }
        const int i = se.sel;
        seMoveLocked(i, f);
        se.cursor = se.slices[static_cast<size_t>(i)];
    }
    void seSetSelEndLocked(std::int64_t f) {
        seSyncLocked();
        if (!se.smp) return;
        const auto [lo, hi] = seSelEndRangeLocked();
        if (hi < lo) return;
        f = std::min(std::max(f, lo), hi);
        if (!seSelInnerEndLocked()) {
            const int keep = se.sel;
            seSetEndLocked(f);
            se.sel = std::min(std::max(keep, 0), std::max(0, static_cast<int>(se.slices.size()) - 1));
            se.cursor = se.end;
            return;
        }
        const int i = se.sel;
        seMoveLocked(i + 1, f);
        se.sel = i;  // sigue seleccionado el mismo slice
        se.cursor = se.slices[static_cast<size_t>(i) + 1];
    }
    void seSetCursorLocked(std::int64_t f) {
        seSyncLocked();
        if (!se.smp) return;
        se.cursor = std::min(std::max<std::int64_t>(f, 0), seFramesLocked());
    }
    void seSelectLocked(int i) {
        seSyncLocked();
        if (!se.smp || se.slices.empty()) return;
        se.sel = std::min(std::max(i, 0), static_cast<int>(se.slices.size()) - 1);
        se.cursor = se.slices[static_cast<size_t>(se.sel)];
    }
    void seAddLocked(std::int64_t f) {
        seSyncLocked();
        if (!se.smp || se.chop == SeChop::Trim) return;  // TRIM no trocea (para cortar, cambiar el chop)
        if (f <= se.start || f >= se.end) {
            say("OUT OF REGION");
            return;
        }
        const auto p = static_cast<std::uint32_t>(f);
        auto it = std::lower_bound(se.slices.begin(), se.slices.end(), p);
        if (it != se.slices.end() && *it == p) {
            se.sel = static_cast<int>(it - se.slices.begin());
            return;
        }
        if (static_cast<int>(se.slices.size()) >= kMaxSlices) {
            say("MAX SLICES");
            return;
        }
        seToManualLocked();
        if (se.chop == SeChop::Live) {  // LIVE: el corte nuevo se asigna al primer pad libre
            const int pad = seLiveFreePadLocked();
            if (pad < 0) {
                say("NO FREE PAD");
                return;
            }
            se.sel = seLiveInsertLocked(p, pad);
            return;
        }
        it = se.slices.insert(it, p);
        se.sel = static_cast<int>(it - se.slices.begin());
    }
    // ---- LIVE CHOP / corte secuencial: marcadores asignados a pads ----
    int seLivePadAtLocked(int pad) const {  // indice del corte del pad (0 = la region de start) o -1
        if (se.slicePad.size() != se.slices.size()) return -1;
        for (size_t i = 0; i < se.slicePad.size(); ++i)
            if (se.slicePad[i] == pad) return static_cast<int>(i);
        return -1;
    }
    int seLiveFreePadLocked() const {  // primer pad 0..15 sin region (-1 si estan los 16)
        for (int p = 0; p < kPadsPerBank; ++p)
            if (seLivePadAtLocked(p) < 0) return p;
        return -1;
    }
    int seLiveCountLocked() const {  // regiones con pad (LIVE)
        if (se.chop != SeChop::Live || se.slicePad.size() != se.slices.size()) return 0;
        int n = 0;
        for (int p : se.slicePad) n += p >= 0 ? 1 : 0;
        return n;
    }
    // Inserta el marcador de `pad` en `f` manteniendo el orden temporal (si ya hay uno en ese frame, desplaza al
    // siguiente libre). Devuelve su indice.
    int seLiveInsertLocked(std::uint32_t f, int pad) {
        if (se.slicePad.size() != se.slices.size()) se.slicePad.assign(se.slices.size(), -1);
        auto it = std::lower_bound(se.slices.begin(), se.slices.end(), f);
        while (it != se.slices.end() && *it == f) {
            ++f;
            it = std::lower_bound(se.slices.begin(), se.slices.end(), f);
        }
        const auto idx = it - se.slices.begin();
        se.slices.insert(it, f);
        se.slicePad.insert(se.slicePad.begin() + idx, pad);
        return static_cast<int>(idx);
    }
    void seLiveStopLocked() {
        if (!se.liveOn) return;
        se.liveOn = false;
        engine.previewStop();
    }
    // Cabezal de la preescucha (PLAY de la pagina SAMPLE, en cualquier troceo) en frames del sample, o -1 si no suena.
    // Justo tras lanzarla (el audio aun no la ha arrancado) vale start; si acabo sola (llego al final) la deja parada.
    std::int64_t seLivePlayheadLocked() {
        const std::int64_t h = seLivePlayheadRawLocked();
        se.follow = h;
        return h;
    }
    std::int64_t seLivePlayheadRawLocked() {
        if (!se.liveOn) return -1;
        if (engine.previewStartCount() == se.liveStarts) return se.liveFrom;
        const std::int64_t p = engine.previewPlayhead();
        if (p < 0 || !engine.previewActive()) {
            se.liveOn = false;
            return -1;
        }
        // Lo que el usuario OYE ahora: el cabezal de lectura menos la latencia de salida (en frames del sample; la
        // preescucha no cambia de tono, asi que ms * frecuencia del sample)
        const std::int64_t back = static_cast<std::int64_t>(std::llround(seLiveLatencyMsLocked() * 0.001 * (se.smp ? se.smp->sampleRate : 0)));
        return std::max<std::int64_t>(p - back, se.liveFrom);
    }
    double seLiveLatencyMsLocked() const {
        const double l = liveLatMs.load();
        if (l >= 0.0) return l;
        return (rate.load() > 0 ? 1000.0 * bufFrames.load() / rate.load() : 0.0) + 10.0;  // sin dato: 1 bloque + 10 ms
    }
    bool seLivePlayingLocked() { return seLivePlayheadLocked() >= 0; }
    // En la pagina SAMPLE (sin MODE pulsado): PLAY / STOP / UNDO actuan sobre la preescucha, no sobre el transporte
    bool seLiveHereLocked() {
        if (ctl.mode != Mode::SampleEdit || ctl.modeHeld) return false;
        seSyncLocked();
        return true;
    }
    void seLiveToggleLocked() {
        seSyncLocked();
        if (seLivePlayingLocked()) {
            seLiveStopLocked();
            say("PLAY STOP");
            return;
        }
        if (!se.smp) {
            say("EMPTY PAD");
            return;
        }
        seLivePlayFromLocked(se.start);
        say("PLAY");
    }
    // Lanza la preescucha desde `from` hasta end (no se para al acabar la region del pad) con cabezal.
    void seLivePlayFromLocked(std::int64_t from) {
        const std::int64_t fr = seFramesLocked();
        se.liveFrom = std::min(std::max(from, se.start), std::max<std::int64_t>(se.start, se.end - 1));
        se.liveStarts = engine.previewStartCount();
        se.liveOn = true;
        engine.previewPlayRegion(se.smp, static_cast<std::uint32_t>(se.liveFrom), se.end >= fr ? 0u : static_cast<std::uint32_t>(se.end));
    }
    // MANUAL / LIVE con la preescucha PARADA y pads = THRU (como MPC): el pad lanza la preescucha desde el inicio de su
    // region y sigue hasta end (el cabezal se queda en marcha; STOP o PLAY la paran). Devuelve true si lo gestiona.
    //  MANUAL: pad n con slice n -> desde su inicio.
    //  LIVE: sin pads asignados el primero reclama start y arranca desde start; con pads, el asignado arranca desde
    //        su corte; un pad libre no hace nada ("NO SLICE n").
    bool seLiveThruLocked(int pad) {
        if (!se.smp || (se.chop != SeChop::Live && se.chop != SeChop::Manual)) return false;
        const std::string none = "NO SLICE " + std::to_string(pad + 1);
        if (se.chop == SeChop::Manual) {
            if (pad >= static_cast<int>(se.slices.size())) {
                say(none);
                return true;
            }
            seSelectLocked(pad);
            seLivePlayFromLocked(se.slices[static_cast<size_t>(pad)]);
            return true;
        }
        if (se.slicePad.size() != se.slices.size()) se.slicePad.assign(se.slices.size(), -1);
        if (seLiveCountLocked() == 0 && !se.slices.empty()) {  // primer pad: reclama start y arranca
            se.slicePad[0] = pad;
            SeState::LiveHit h;
            h.pad = pad;
            h.kind = 1;
            seLivePushHistLocked(h);
            seSelectLocked(0);
            seLivePlayFromLocked(se.slices[0]);
            return true;
        }
        const int i = seLivePadAtLocked(pad);
        if (i < 0) {
            say(none);
            return true;
        }
        seSelectLocked(i);
        seLivePlayFromLocked(se.slices[static_cast<size_t>(i)]);
        return true;
    }
    void seLivePushHistLocked(const SeState::LiveHit& h) {
        se.liveHist.push_back(h);
        if (static_cast<int>(se.liveHist.size()) > kLiveHistMax) se.liveHist.erase(se.liveHist.begin());
    }
    // Frame del golpe: el cabezal OIDO, recortado a (start, end) y ajustado (snap) al ataque / cruce por cero.
    // Devuelve -1 si la region es demasiado pequena.
    std::int64_t seHitFrameLocked(std::int64_t head) const {
        const std::int64_t lo = se.start + 1, hi = se.end - 1;
        if (hi < lo) return -1;
        std::int64_t f = std::min(std::max(head, lo), hi);
        if (se.snap) {
            const std::uint32_t r = snapLiveHit(*se.smp, static_cast<std::uint32_t>(f), static_cast<std::uint32_t>(lo), static_cast<std::uint32_t>(hi));
            f = std::min(std::max<std::int64_t>(r, lo), hi);
        }
        return f;
    }
    // MANUAL secuencial (como MPC): cada golpe (cualquier pad) con la preescucha sonando anade un corte en el cabezal.
    // Los cortes siguen en orden temporal, asi que insertar en medio renumera los pads siguientes.
    bool seManualChopLocked(std::int64_t head) {
        const std::int64_t f0 = seHitFrameLocked(head);
        if (f0 < 0) return true;
        if (static_cast<int>(se.slices.size()) >= kMaxSlices) {
            say("MAX SLICES");
            return true;
        }
        auto f = static_cast<std::uint32_t>(f0);
        auto it = std::lower_bound(se.slices.begin(), se.slices.end(), f);
        while (it != se.slices.end() && *it == f) {
            ++f;
            it = std::lower_bound(se.slices.begin(), se.slices.end(), f);
        }
        if (static_cast<std::int64_t>(f) >= se.end) return true;
        const auto idx = it - se.slices.begin();
        se.slices.insert(it, f);
        se.sel = static_cast<int>(idx);
        se.cursor = f;
        SeState::LiveHit h;
        h.kind = 2;
        h.frame = f;
        seLivePushHistLocked(h);
        return true;
    }
    // Golpe de un pad (0..15; -1 = boton CHOP de la tablet: siempre corta) mientras suena la preescucha.
    // Como MPC: un pad que YA tiene region salta y reproduce desde su inicio (para seguir cortando desde ahi);
    // solo un pad sin region pone un corte nuevo en el cabezal.
    //  MANUAL: pad n con slice n -> salta a el; pad sin slice -> corte nuevo (secuencial: toma el numero que le toque).
    //  LIVE: el PRIMER pad reclama la region que empieza en start (sin corte); un pad libre pone su corte en el
    //        cabezal; uno asignado salta a su corte.
    // Devuelve false si no suena o el troceo no es MANUAL / LIVE (el llamador audiciona el pad).
    bool seLiveHitLocked(int pad) {
        if (se.chop != SeChop::Live && se.chop != SeChop::Manual) return false;
        const std::int64_t head = seLivePlayheadLocked();
        if (head < 0 || !se.smp) return false;
        if (se.chop == SeChop::Manual) {
            if (pad >= 0 && pad < static_cast<int>(se.slices.size())) {
                seSelectLocked(pad);
                seLivePlayFromLocked(se.slices[static_cast<size_t>(pad)]);
                return true;
            }
            return seManualChopLocked(head);
        }
        if (se.slicePad.size() != se.slices.size()) se.slicePad.assign(se.slices.size(), -1);
        if (pad >= 0 && seLiveCountLocked() > 0) {
            const int at = seLivePadAtLocked(pad);
            if (at >= 0) {  // pad con region: salta a ella
                seSelectLocked(at);
                seLivePlayFromLocked(se.slices[static_cast<size_t>(at)]);
                return true;
            }
        }
        if (pad < 0) pad = seLiveFreePadLocked();
        if (pad < 0) {
            say("NO FREE PAD");
            return true;
        }
        SeState::LiveHit h;
        h.pad = pad;
        if (seLiveCountLocked() == 0 && !se.slices.empty()) {  // primer pad: region de start
            se.slicePad[0] = pad;
            h.kind = 1;
            se.sel = 0;
            se.cursor = se.slices[0];
            seLivePushHistLocked(h);
            return true;
        }
        const std::int64_t f = seHitFrameLocked(head);
        if (f < 0) return true;
        se.sel = seLiveInsertLocked(static_cast<std::uint32_t>(f), pad);
        se.cursor = se.slices[static_cast<size_t>(se.sel)];
        seLivePushHistLocked(h);
        return true;
    }
    // UNDO: deshace el ultimo golpe (corte MANUAL, marcador LIVE, reclamo del primer pad o un reemplazo).
    bool seLiveUndoLocked() {
        seSyncLocked();
        if (se.chop != SeChop::Live && se.chop != SeChop::Manual) return false;
        while (!se.liveHist.empty()) {
            const SeState::LiveHit h = se.liveHist.back();
            se.liveHist.pop_back();
            if (h.kind == 2) {
                if (se.chop != SeChop::Manual) continue;
                int i = -1;
                for (size_t k = 1; k < se.slices.size(); ++k)
                    if (static_cast<std::int64_t>(se.slices[k]) == h.frame) i = static_cast<int>(k);
                if (i < 0) continue;  // ya lo quitaron a mano
                se.slices.erase(se.slices.begin() + i);
                se.sel = std::min(se.sel, static_cast<int>(se.slices.size()) - 1);
                say("CHOP UNDONE");
                return true;
            }
            if (se.chop != SeChop::Live || se.slicePad.size() != se.slices.size()) continue;
            if (h.kind == 1) {
                if (se.slicePad[0] != h.pad) continue;
                se.slicePad[0] = -1;
                say("MARKER UNDONE");
                return true;
            }
            const int i = seLivePadAtLocked(h.pad);
            if (i <= 0) continue;  // ya lo quitaron a mano
            se.slices.erase(se.slices.begin() + i);
            se.slicePad.erase(se.slicePad.begin() + i);
            if (h.prev == se.start) se.slicePad[0] = h.pad;
            else if (h.prev > se.start && h.prev < se.end) seLiveInsertLocked(static_cast<std::uint32_t>(h.prev), h.pad);
            se.sel = std::min(se.sel, static_cast<int>(se.slices.size()) - 1);
            say("MARKER UNDONE");
            return true;
        }
        return false;
    }
    void seRemoveLocked(int i) {
        seSyncLocked();
        if (!se.smp || se.chop == SeChop::Trim || i <= 0 || i >= static_cast<int>(se.slices.size())) return;  // el corte 0 (start) no se quita
        seToManualLocked();
        se.slices.erase(se.slices.begin() + i);
        if (se.slicePad.size() > static_cast<size_t>(i)) se.slicePad.erase(se.slicePad.begin() + i);
        se.sel = std::min(se.sel >= i ? se.sel - 1 : se.sel, static_cast<int>(se.slices.size()) - 1);
    }
    void seRemoveNearestLocked() {  // SHIFT + pulsar el jog en el campo slice: quita el corte mas cercano al cursor
        seSyncLocked();
        int best = -1;
        std::int64_t bd = 0;
        for (size_t i = 1; i < se.slices.size(); ++i) {
            const std::int64_t d = std::llabs(static_cast<std::int64_t>(se.slices[i]) - se.cursor);
            if (best < 0 || d < bd) {
                best = static_cast<int>(i);
                bd = d;
            }
        }
        if (best < 0) {
            say("NO CUT");
            return;
        }
        seRemoveLocked(best);
    }
    void seMoveLocked(int i, std::int64_t f) {
        seSyncLocked();
        if (!se.smp || i < 0 || i >= static_cast<int>(se.slices.size())) return;
        if (i == 0) {
            seSetStartLocked(f);
            return;
        }
        if (se.chop == SeChop::Trim) return;
        const std::int64_t lo = static_cast<std::int64_t>(se.slices[static_cast<size_t>(i) - 1]) + 1;
        const std::int64_t hi = (i + 1 < static_cast<int>(se.slices.size()) ? static_cast<std::int64_t>(se.slices[static_cast<size_t>(i) + 1]) : se.end) - 1;
        if (hi < lo) return;
        seToManualLocked();
        se.slices[static_cast<size_t>(i)] = static_cast<std::uint32_t>(std::min(std::max(f, lo), hi));
        se.sel = i;
    }
    void seClearLocked() {
        seSyncLocked();
        if (!se.smp || se.chop == SeChop::Trim) return;
        seToManualLocked();
        se.slices.assign(1, static_cast<std::uint32_t>(se.start));
        if (se.chop == SeChop::Live) se.slicePad.assign(1, -1);
        se.liveHist.clear();
        se.sel = 0;
    }
    void seSetChopLocked(SeChop c, int count, int sens, int bars) {
        seSyncLocked();
        se.count = std::min(std::max(count, kSeCountMin), kSeCountMax);
        se.sens = std::min(std::max(sens, 0), 100);
        se.bars = std::min(std::max(bars, 1), 16);
        if (c == SeChop::Trim && !se.trimOk) c = se.chop == SeChop::Trim ? SeChop::Equal : se.chop;  // TRIM solo en un corte
        const bool changed = c != se.chop;
        const bool wasLive = se.chop == SeChop::Live;
        se.chop = c;
        if (wasLive && changed) seLiveStopLocked();
        if (changed && c != SeChop::Trim) trimReleaseLocked();
        if (changed) se.liveHist.clear();
        // Entrar en LIVE empieza sin marcadores; salir de LIVE a MANUAL conserva los cortes (sin pads)
        seRecomputeLocked(changed && c == SeChop::Live);
    }
    void seSetZoomIdxLocked(int i) {
        seSyncLocked();
        se.zoomIdx = std::min(std::max(i, 0), 6);
    }

    // ---- Audicion por el canal de preescucha del Engine (no toca slots ni secuencia ni grabacion) ----
    void seAuditionLocked(int index, bool sliceOnly = false) {
        if (index == -2) {
            se.liveOn = false;
            engine.previewStop();
            return;
        }
        seSyncLocked();
        if (!se.smp) {
            say("EMPTY PAD");
            return;
        }
        if (index >= 0 && seLiveHitLocked(index)) return;  // MANUAL / LIVE con la preescucha sonando: el golpe corta
        if (index >= 0 && !sliceOnly && se.thru && seLiveThruLocked(index)) return;  // parada + THRU: pad = play desde ahi
        if (se.chop == SeChop::Live && index >= 0) {  // LIVE: el indice es un pad del banco; parado = audiciona su region
            const int i = seLivePadAtLocked(index);
            if (i < 0) {
                say("NO SLICE " + std::to_string(index + 1));
                return;
            }
            index = i;
        }
        se.liveOn = false;
        const std::int64_t fr = seFramesLocked();
        std::int64_t a = se.start, b = se.end;
        if (index >= 0) {
            if (index >= static_cast<int>(se.slices.size())) {
                say("NO SLICE " + std::to_string(index + 1));
                return;
            }
            a = se.slices[static_cast<size_t>(index)];
            b = index + 1 < static_cast<int>(se.slices.size()) ? static_cast<std::int64_t>(se.slices[static_cast<size_t>(index) + 1]) : se.end;
            seSelectLocked(index);
        }
        engine.previewPlayRegion(se.smp, static_cast<std::uint32_t>(a), b >= fr ? 0u : static_cast<std::uint32_t>(b));
    }
    void seAuditionPadLocked(int pad, bool sliceOnly = false) { seAuditionLocked(pad, sliceOnly); }

    // ---- TRIM: los pads del banco tocan de verdad (Sampler: PadParams, stretch, choke, mono) y no se graban ----
    bool seTrimLocked() {
        seSyncLocked();
        return se.chop == SeChop::Trim;
    }
    // Mismo criterio de "corte" que seNeighborsLocked: sub-rango no vacio del sample.
    bool slotIsCutLocked(int slot, const Sample& smp) const {
        const std::int64_t fr = static_cast<std::int64_t>(smp.frames());
        const PadParams& q = padParams[static_cast<size_t>(slot)];
        const std::int64_t a = q.sampleStart;
        const std::int64_t b = q.sampleEnd > 0 ? std::min<std::int64_t>(q.sampleEnd, fr) : fr;
        return a < b && (a > 0 || b < fr);
    }
    // Golpe en un slot: vacio = nada; si es un corte pasa a ser el seleccionado; en mute no suena. true = disparado.
    bool seTrimHitLocked(int slot, int vel) {
        const auto smp = sampleAt(slot);
        if (!smp || smp->frames() == 0) return false;
        if (slotIsCutLocked(slot, *smp)) {
            ctl.selectedSlot = slot;
            seSyncLocked();
        }
        if (ctl.effMute[static_cast<size_t>(slot)]) return false;
        engine.sampler().noteOn(slot, static_cast<std::uint8_t>(vel));
        noteHit(slot, vel);
        return true;
    }
    void seTrimTapLocked(int slot) {
        if (seTrimHitLocked(slot, fullLevel.load() ? 127 : 100)) ctl.trimTapped[static_cast<size_t>(slot)] = true;
    }
    // Suelta lo que TRIM dejo sonando en NOTE ON (al cambiar de pagina, banco o troceo).
    void trimReleaseLocked() {
        for (int& h : ctl.trimHeld) {
            if (h > 0) engine.sampler().noteOff(h - 1);
            h = 0;
        }
        for (int s = 0; s < kSlots; ++s) {
            bool& t = ctl.trimTapped[static_cast<size_t>(s)];
            if (t) engine.sampler().noteOff(s);
            t = false;
        }
    }

    // ---- Apply / crop / undo ----
    bool seUndoAvailableLocked() {
        if (!se.liveHist.empty()) return true;
        if (se.applyUndo.valid) return true;
        std::lock_guard<std::mutex> lk(smpMu);
        return ctl.selectedSlot >= 0 && cropUndo[static_cast<size_t>(ctl.selectedSlot)].valid;
    }
    void seApplyLocked(int dest, bool newMode) {
        seSyncLocked();
        if (!se.smp) {
            say("EMPTY PAD");
            return;
        }
        if (seBusyLocked()) {
            say("BUSY");
            return;
        }
        if (se.chop == SeChop::Trim) {
            say("TRIM: CHANGE CHOP");
            return;
        }
        se.amodeNew = newMode;
        if (dest >= 0) se.destSlot = std::min(dest, kSlots - 1);
        Job j;
        j.kind = JobKind::SeApply;
        j.slot = se.slot;
        j.dest = seDestLocked();
        j.amodeNew = newMode;
        j.choke = se.choke;
        if (se.chop == SeChop::Live) {  // cada marcador va a SU pad del banco de destino; el tramo start..1er marcador no se usa
            if (seLiveCountLocked() == 0) {
                say("NO MARKERS");
                return;
            }
            seLiveStopLocked();
            se.liveHist.clear();  // desde aqui UNDO deshace el apply
            j.dest = seDestLocked() / kPadsPerBank * kPadsPerBank;
            const std::ptrdiff_t from = se.slicePad[0] >= 0 ? 0 : 1;  // la region de start solo si un pad la reclamo
            j.pts.assign(se.slices.begin() + from, se.slices.end());
            j.padOff.assign(se.slicePad.begin() + from, se.slicePad.end());
        } else {
            j.pts = se.slices;
        }
        j.rangeEnd = se.end;
        j.smp = se.smp;
        ++seWork;
        say("APPLYING...");
        startWorker();
        post(std::move(j));
    }
    void seCropLocked() {
        seSyncLocked();
        if (!se.smp) {
            say("EMPTY PAD");
            return;
        }
        if (seBusyLocked()) {
            say("BUSY");
            return;
        }
        if (se.start == 0 && se.end == seFramesLocked()) {
            say("NOTHING TO CROP");
            return;
        }
        Job j;
        j.kind = JobKind::SeCrop;
        j.slot = se.slot;
        j.pts.assign(1, static_cast<std::uint32_t>(se.start));
        j.rangeEnd = se.end;
        j.smp = se.smp;
        ++seWork;
        say("CROPPING...");
        startWorker();
        post(std::move(j));
    }
    // Pide confirmacion en el MK2 ("APPLY 8>B01? JOG=OK"); con la misma confirmacion ya pedida (segundo ENTER de la
    // tablet, o el jog del MK2 que la resuelve en confirmIntercept) ejecuta.
    void seAskLocked(int kind) {
        seSyncLocked();
        if (!se.smp) {
            say("EMPTY PAD");
            return;
        }
        if (ctl.confirm.kind == kind && ctl.confirm.slot == se.slot && clock() <= ctl.confirm.until) {
            runConfirmLocked();
            return;
        }
        if (seBusyLocked()) {
            say("BUSY");
            return;
        }
        std::string text;
        if (kind == 5) {
            if (se.chop == SeChop::Trim) {
                say("TRIM: CHANGE CHOP");
                return;
            }
            const bool live = se.chop == SeChop::Live;
            if (live && seLiveCountLocked() == 0) {
                say("NO MARKERS");
                return;
            }
            const int dest = live ? seDestLocked() / kPadsPerBank * kPadsPerBank : seDestLocked();
            const int n = live ? seLiveCountLocked() : std::min(static_cast<int>(se.slices.size()), kSlots - dest);
            text = "APPLY " + std::to_string(n) + ">" + slotLabel(dest) + "? JOG=OK";
        } else {
            if (se.start == 0 && se.end == seFramesLocked()) {
                say("NOTHING TO CROP");
                return;
            }
            text = "CROP " + slotLabel(se.slot) + "? JOG=OK";
        }
        ctl.confirm = ConfirmState();
        ctl.confirm.kind = kind;
        ctl.confirm.slot = se.slot;
        ctl.confirm.text = text;
        ctl.confirm.until = clock() + kConfirmNs;
        say(text);
    }
    // Campo `undo`: deshace la operacion mas reciente (apply de la pagina o crop del pad seleccionado), sin confirmacion.
    void seUndoLocked() {
        seSyncLocked();
        if (seBusyLocked()) {
            say("BUSY");
            return;
        }
        BakeUndo cu;
        {
            std::lock_guard<std::mutex> lk(smpMu);
            if (ctl.selectedSlot >= 0) cu = cropUndo[static_cast<size_t>(ctl.selectedSlot)];
        }
        if (!se.applyUndo.valid && !cu.valid) {
            say("NOTHING TO UNDO");
            return;
        }
        Sampler& sm = engine.sampler();
        if (se.applyUndo.valid && (!cu.valid || se.applyUndo.seq >= cu.seq)) {
            const SeApplyUndo u = se.applyUndo;
            se.applyUndo = SeApplyUndo();
            int n = 0;
            for (const SeUndoPad& p : u.pads) {
                if (!sm.setSample(p.slot, p.sample)) {
                    failLocked("COLA LLENA");
                    break;
                }
                storeSample(p.slot, p.sample, p.name, p.hue);
                setSrc(p.slot, p.src);
                padParams[static_cast<size_t>(p.slot)] = p.params;
                sm.setPadParams(p.slot, p.params);
                if (++n % 16 == 0) sm.collectGarbage();
            }
            say("APPLY UNDONE");
        } else {
            const int slot = ctl.selectedSlot;
            if (!sm.setSample(slot, cu.sample)) {
                failLocked("COLA LLENA");
                return;
            }
            padParams[static_cast<size_t>(slot)] = cu.params;
            sm.setPadParams(slot, cu.params);
            storeSample(slot, cu.sample, cu.name, hueAt(slot));  // limpia el respaldo (un nivel)
            setSrc(slot, cu.src);
            say("CROP UNDONE");
        }
        sm.collectGarbage();
    }

    // ---- Trabajador ----
    void jobSeChop(const Job& j) {
        std::shared_ptr<const Sample> smp;
        std::uint32_t st = 0, en = 0;
        int count = 8, sens = 50;
        {
            std::lock_guard<std::mutex> lk(ctlMu);
            if (j.gen != se.gen || !se.smp) return;
            smp = se.smp;
            st = static_cast<std::uint32_t>(se.start);
            en = static_cast<std::uint32_t>(se.end);
            count = se.count;
            sens = se.sens;
        }
        const std::uint32_t gen = j.gen;
        const auto cancel = [this, gen] { return seGenA.load() != gen || !workerRun.load(); };
        std::vector<std::uint32_t> pts = chopTransients(*smp, st, en, count, sens, cancel);
        if (cancel()) return;
        std::lock_guard<std::mutex> lk(ctlMu);
        if (j.gen != se.gen || se.smp != smp) return;
        se.slices = std::move(pts);
        se.chopBusy = false;
        se.sel = std::min(se.sel, static_cast<int>(se.slices.size()) - 1);
    }
    struct SeWorkGuard {
        std::atomic<int>& n;
        ~SeWorkGuard() { --n; }
    };
    void jobSeApply(const Job& j) {
        SeWorkGuard guard{seWork};
        const std::size_t n = j.padOff.empty() ? std::min<std::size_t>(j.pts.size(), static_cast<std::size_t>(kSlots - j.dest))
                                               : std::min(j.pts.size(), j.padOff.size());
        // slot de destino del corte i: consecutivo desde dest, o (LIVE) el pad asignado dentro del banco de dest
        const auto slotOf = [&j](std::size_t i) { return std::min(j.dest + (j.padOff.empty() ? static_cast<int>(i) : j.padOff[i]), kSlots - 1); };
        std::vector<std::shared_ptr<const Sample>> parts;  // modo NEW: las copias de audio, aqui y no en el hilo de control
        if (j.amodeNew) {
            for (std::size_t i = 0; i < n; ++i) {
                const std::uint32_t a = j.pts[i];
                const std::uint32_t b = i + 1 < j.pts.size() ? j.pts[i + 1] : static_cast<std::uint32_t>(j.rangeEnd);
                std::shared_ptr<Sample> part = extractFrames(*j.smp, a, b);
                if (!part) {
                    fail("APPLY: SLICE VACIO");
                    return;
                }
                parts.push_back(std::move(part));
            }
        }
        {
            std::lock_guard<std::mutex> lk(ctlMu);
            if (sampleAt(j.slot) != j.smp) {
                say("APPLY CANCELLED");
                return;
            }
            PadParams tpl = padParams[static_cast<size_t>(j.slot)];
            tpl.stretchMode = StretchMode::Off;  // los trozos nuevos suenan sin STRETCH (UNDO devuelve el anterior)
            if (j.choke) {
                // Los trozos se cortan entre si (y cada uno a si mismo): grupo de choke compartido + MONO. Se usa el
                // grupo del pad de origen si ya tiene uno; si no, el primero (1..8) que no use ningun otro pad.
                int grp = tpl.chokeGroup;
                if (grp <= 0) {
                    std::array<bool, 9> used{};
                    std::vector<bool> isDest(kSlots, false);
                    for (std::size_t i = 0; i < n; ++i) isDest[static_cast<size_t>(slotOf(i))] = true;
                    for (int s = 0; s < kSlots; ++s) {
                        const int g = padParams[static_cast<size_t>(s)].chokeGroup;
                        if (!isDest[static_cast<size_t>(s)] && g >= 1 && g <= 8) used[static_cast<size_t>(g)] = true;
                    }
                    grp = 8;
                    for (int g = 1; g <= 8; ++g)
                        if (!used[static_cast<size_t>(g)]) {
                            grp = g;
                            break;
                        }
                }
                tpl.chokeGroup = grp;
                tpl.poly = false;
            }
            const std::string base = nameAt(j.slot);
            const Rgb hue = hueAt(j.slot);
            std::string srcPath;
            {
                std::lock_guard<std::mutex> sl(smpMu);
                srcPath = srcs[static_cast<size_t>(j.slot)];
            }
            const std::int64_t frames = static_cast<std::int64_t>(j.smp->frames());
            SeApplyUndo u;
            for (std::size_t i = 0; i < n; ++i) {
                const int slot = slotOf(i);
                SeUndoPad up;
                up.slot = slot;
                up.sample = sampleAt(slot);
                up.name = nameAt(slot);
                {
                    std::lock_guard<std::mutex> sl(smpMu);
                    up.src = srcs[static_cast<size_t>(slot)];
                }
                up.params = padParams[static_cast<size_t>(slot)];
                up.hue = hueAt(slot);
                u.pads.push_back(std::move(up));
            }
            Sampler& sm = engine.sampler();
            sm.collectGarbage();
            int done = 0;
            for (std::size_t i = 0; i < n; ++i) {
                const int slot = slotOf(i);
                const std::uint32_t a = j.pts[i];
                const std::int64_t b = i + 1 < j.pts.size() ? static_cast<std::int64_t>(j.pts[i + 1]) : j.rangeEnd;
                PadParams np = tpl;
                std::shared_ptr<const Sample> ptr;
                if (j.amodeNew) {
                    ptr = parts[i];
                    np.sampleStart = 0;
                    np.sampleEnd = 0;
                } else {  // no destructivo: el MISMO Sample, cada pad con su start / end
                    ptr = j.smp;
                    np.sampleStart = a;
                    np.sampleEnd = b >= frames ? 0u : static_cast<std::uint32_t>(b);
                }
                if (!sm.setSample(slot, ptr)) {
                    failLocked("COLA LLENA");
                    break;
                }
                storeSample(slot, ptr, base + " #" + std::to_string(j.padOff.empty() ? static_cast<int>(i) + 1 : j.padOff[i] + 1), hue);
                setSrc(slot, srcPath);
                padParams[static_cast<size_t>(slot)] = np;
                sm.setPadParams(slot, np);
                ++done;
                if (done % 16 == 0) sm.collectGarbage();
            }
            u.pads.resize(static_cast<std::size_t>(done));
            u.valid = done > 0;
            u.seq = ++seOpSeq;
            se.applyUndo = std::move(u);
            say("APPLIED " + std::to_string(done) + ">" + slotLabel(j.dest) +
                (j.choke && done > 0 ? " CHK" + std::to_string(tpl.chokeGroup) : std::string()));
        }
        engine.sampler().collectGarbage();
    }
    void jobSeCrop(const Job& j) {
        SeWorkGuard guard{seWork};
        const std::uint32_t a = j.pts.empty() ? 0u : j.pts[0];
        std::shared_ptr<Sample> out = extractFrames(*j.smp, a, static_cast<std::uint32_t>(j.rangeEnd));
        if (!out) {
            fail("CROP FAILED");
            return;
        }
        {
            std::lock_guard<std::mutex> lk(ctlMu);
            if (sampleAt(j.slot) != j.smp) {
                say("CROP CANCELLED");
                return;
            }
            const PadParams before = padParams[static_cast<size_t>(j.slot)];
            const std::string name = nameAt(j.slot);
            std::string srcPath;
            {
                std::lock_guard<std::mutex> sl(smpMu);
                srcPath = srcs[static_cast<size_t>(j.slot)];
            }
            std::shared_ptr<const Sample> fresh = out;
            if (!engine.sampler().setSample(j.slot, fresh)) {
                failLocked("COLA LLENA");
                return;
            }
            PadParams np = before;
            np.sampleStart = 0;
            np.sampleEnd = 0;
            padParams[static_cast<size_t>(j.slot)] = np;
            engine.sampler().setPadParams(j.slot, np);
            storeSample(j.slot, fresh, name, hueAt(j.slot));
            {
                std::lock_guard<std::mutex> sl(smpMu);
                BakeUndo& u = cropUndo[static_cast<size_t>(j.slot)];
                u.valid = true;
                u.sample = j.smp;
                u.name = name;
                u.src = srcPath;
                u.params = before;
                u.seq = ++seOpSeq;
            }
            say("CROPPED " + slotLabel(j.slot));
        }
        engine.sampler().collectGarbage();
    }

    // ---- Campos de la pagina ----
    void sampleFields(std::vector<Field>& f) {
        seSyncLocked();
        const bool has = se.smp != nullptr;
        const bool trim = se.chop == SeChop::Trim;  // los campos de troceo / apply no se muestran en TRIM
        const int sr = has && se.smp->sampleRate > 0 ? se.smp->sampleRate : 1;
        auto secs = [&](std::int64_t fr) { return has ? fmt("%.3f", static_cast<double>(fr) / sr) : std::string("-"); };
        {
            Field x = mk("pad", "Pad", slotLabel(ctl.selectedSlot));
            x.adjust = [this](int d, Gran g) { selectPadDelta(enumStep(d, g)); };
            x.norm = [this](double v) { ctl.selectedSlot = bank.load() * kPadsPerBank + std::min(15, static_cast<int>(v * 16)); };
            f.push_back(std::move(x));
        }
        // Start / End: en MANUAL / LIVE con cortes editan el slice seleccionado (el ultimo pad golpeado); la etiqueta
        // lleva su numero ("Start 3")
        const std::string selTag = seChoppedLocked() ? " " + std::to_string(se.sel + 1) : std::string();
        {
            Field x = mk("start", "Start", secs(seSelStartLocked()));
            x.label += selTag;
            x.adjust = [this](int d, Gran g) { seSetSelStartLocked(seSelStartLocked() + d * seStep(g)); };
            x.setDefault = [this] {
                if (!seSelInnerStartLocked()) seSetSelStartLocked(0);  // borde interior: sin valor por defecto
            };
            x.norm = [this](double v) {
                const auto [lo, hi] = seSelStartRangeLocked();
                seSetSelStartLocked(lo + static_cast<std::int64_t>(static_cast<double>(std::max<std::int64_t>(0, hi - lo)) * v));
            };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("end", "End", secs(seSelEndLocked()));
            x.label += selTag;
            x.adjust = [this](int d, Gran g) { seSetSelEndLocked(seSelEndLocked() + d * seStep(g)); };
            x.setDefault = [this] {
                if (!seSelInnerEndLocked()) seSetSelEndLocked(seFramesLocked());
            };
            x.norm = [this](double v) {
                const auto [lo, hi] = seSelEndRangeLocked();
                seSetSelEndLocked(lo + static_cast<std::int64_t>(static_cast<double>(std::max<std::int64_t>(0, hi - lo)) * v));
            };
            f.push_back(std::move(x));
        }
        {
            // Lista de valores: TRIM (primero) solo si el pad es un corte; el resto como siempre
            static const char* const n[6] = {"EQUAL", "TRANS", "BPM", "MANUAL", "LIVE", "TRIM"};
            Field x = mk("chop", "Chop", n[static_cast<int>(se.chop)]);
            x.adjust = [this](int d, Gran g) {
                const int base = se.trimOk ? 0 : 1;  // posicion 0 = TRIM, 1.. = EQUAL..LIVE
                const int cur = se.chop == SeChop::Trim ? 0 : static_cast<int>(se.chop) + 1;
                const int i = std::min(std::max(cur + enumStep(d, g), base), 5);
                seSetChopLocked(i == 0 ? SeChop::Trim : static_cast<SeChop>(i - 1), se.count, se.sens, se.bars);
            };
            x.setDefault = [this] { seSetChopLocked(se.trimOk ? SeChop::Trim : SeChop::Equal, se.count, se.sens, se.bars); };
            x.norm = [this](double v) {
                const int base = se.trimOk ? 0 : 1;
                const int i = base + std::min(5 - base, static_cast<int>(v * (6 - base)));
                seSetChopLocked(i == 0 ? SeChop::Trim : static_cast<SeChop>(i - 1), se.count, se.sens, se.bars);
            };
            f.push_back(std::move(x));
        }
        if (trim) {  // LINK: mover un borde arrastra el borde adyacente del pad vecino
            Field x = mk("link", "Link", se.link ? "ON" : "OFF");
            x.adjust = [this](int d, Gran) { se.link = d > 0; };
            x.setDefault = [this] { se.link = true; };
            x.norm = [this](double v) { se.link = v >= 0.5; };
            x.enter = [this] { se.link = !se.link; };
            f.push_back(std::move(x));
        }
        if (se.chop == SeChop::Live || se.chop == SeChop::Manual) {  // solo en LIVE / MANUAL: ajuste de cada golpe al transitorio
            Field x = mk("snap", "Snap", se.snap ? "ON" : "OFF");
            x.adjust = [this](int d, Gran) { se.snap = d > 0; };
            x.setDefault = [this] { se.snap = true; };
            x.norm = [this](double v) { se.snap = v >= 0.5; };
            x.enter = [this] { se.snap = !se.snap; };
            f.push_back(std::move(x));
        }
        if (se.chop == SeChop::Live || se.chop == SeChop::Manual) {  // pad parado: THRU = play desde su region hasta end; SLICE = solo su region
            Field x = mk("pads", "Pads", se.thru ? "THRU" : "SLICE");
            x.adjust = [this](int d, Gran) { se.thru = d > 0; };
            x.setDefault = [this] { se.thru = true; };
            x.norm = [this](double v) { se.thru = v < 0.5; };
            x.enter = [this] { se.thru = !se.thru; };
            f.push_back(std::move(x));
        }
        if (!trim) {
            Field x = mk("count","Count", std::to_string(se.count));
            x.adjust = [this](int d, Gran g) { seSetChopLocked(se.chop, se.count + d * pick(g, 1, 1, 4), se.sens, se.bars); };
            x.setDefault = [this] { seSetChopLocked(se.chop, 8, se.sens, se.bars); };
            x.norm = [this](double v) { seSetChopLocked(se.chop, kSeCountMin + static_cast<int>(v * (kSeCountMax - kSeCountMin)), se.sens, se.bars); };
            f.push_back(std::move(x));
        }
        if (!trim) {
            Field x = mk("sens","Sens", std::to_string(se.sens) + "%");
            x.adjust = [this](int d, Gran g) { seSetChopLocked(se.chop, se.count, se.sens + d * pick(g, 5, 1, 25), se.bars); };
            x.setDefault = [this] { seSetChopLocked(se.chop, se.count, 50, se.bars); };
            x.norm = [this](double v) { seSetChopLocked(se.chop, se.count, static_cast<int>(std::lround(v * 100.0)), se.bars); };
            f.push_back(std::move(x));
        }
        if (!trim) {
            Field x = mk("bars","Bars", std::to_string(se.bars));
            x.adjust = [this](int d, Gran g) { seSetChopLocked(se.chop, se.count, se.sens, se.bars + d * pick(g, 1, 1, 4)); };
            x.setDefault = [this] { seSetChopLocked(se.chop, se.count, se.sens, 1); };
            x.norm = [this](double v) { seSetChopLocked(se.chop, se.count, se.sens, 1 + static_cast<int>(v * 16)); };
            f.push_back(std::move(x));
        }
        if (!trim) {  // MANUAL: el jog mueve el cursor y pulsar el jog corta ahi (SHIFT + pulsar quita el corte mas cercano);
                      // el resto: el jog elige el slice
            Field x = mk("slice", "Slice", has && !se.slices.empty() ? std::to_string(se.sel + 1) + "/" + std::to_string(se.slices.size()) : std::string("-"));
            x.adjust = [this](int d, Gran g) {
                if (seFreeFormLocked()) seSetCursorLocked(se.cursor + d * seStep(g));
                else seSelectLocked(se.sel + d);
            };
            x.setDefault = [this] { seRemoveNearestLocked(); };
            x.enter = [this] { seAddLocked(se.cursor); };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("zoom", "Zoom", std::to_string(seZoomVal()) + "x");
            x.adjust = [this](int d, Gran g) { seSetZoomIdxLocked(se.zoomIdx + enumStep(d, g)); };
            x.setDefault = [this] { seSetZoomIdxLocked(0); };
            x.norm = [this](double v) { seSetZoomIdxLocked(std::min(6, static_cast<int>(v * 7))); };
            f.push_back(std::move(x));
        }
        if (!trim) {
            Field x = mk("dest", "Dest", slotLabel(seDestLocked()));
            x.adjust = [this](int d, Gran g) { se.destSlot = std::min(std::max(seDestLocked() + d * pick(g, 1, 1, 16), 0), kSlots - 1); };
            x.setDefault = [this] { se.destSlot = -1; };
            f.push_back(std::move(x));
        }
        if (!trim) {
            Field x = mk("amode","AMode", se.amodeNew ? "NEW" : "PADS");
            x.adjust = [this](int d, Gran) { se.amodeNew = d > 0; };
            x.setDefault = [this] { se.amodeNew = false; };
            x.norm = [this](double v) { se.amodeNew = v >= 0.5; };
            f.push_back(std::move(x));
        }
        if (!trim) {  // apply: ON = los trozos se cortan entre si (grupo de choke compartido + MONO), OFF = se pisan (POLY del origen)
            Field x = mk("choke", "Choke", se.choke ? "ON" : "OFF");
            x.adjust = [this](int d, Gran) { se.choke = d > 0; };
            x.setDefault = [this] { se.choke = true; };
            x.norm = [this](double v) { se.choke = v >= 0.5; };
            x.enter = [this] { se.choke = !se.choke; };
            f.push_back(std::move(x));
        }
        if (!trim) {
            Field x = mk("apply","Apply", seBusyLocked() ? "WORKING..." : "JOG=APPLY");
            x.enter = [this] { seAskLocked(5); };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("crop", "Crop", seBusyLocked() ? "WORKING..." : "JOG=CROP");
            x.enter = [this] { seAskLocked(6); };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("undo", "Undo", seUndoAvailableLocked() ? "JOG=UNDO" : "-");
            x.enter = [this] {
                if (!seLiveUndoLocked()) seUndoLocked();  // LIVE: primero los marcadores; luego apply / crop
            };
            f.push_back(std::move(x));
        }
        if (trim) stretchFields(f, ctl.selectedSlot);
    }

    void fillSampleEditLocked(SampleEditStatus& o) {
        seSyncLocked();
        o.slot = se.slot;
        if (!se.smp) return;
        o.name = nameAt(se.slot);
        o.frames = seFramesLocked();
        o.rate = se.smp->sampleRate;
        o.channels = se.smp->channels;
        o.start = se.start;
        o.end = se.end;
        o.slices = se.slices;
        o.sel = se.sel;
        o.cursor = se.cursor;
        o.chop = seChopId(se.chop);
        o.count = se.count;
        o.sens = se.sens;
        o.bars = se.bars;
        o.bpm = seBpmLocked();
        o.zoom = seZoomVal();
        o.dest = seDestLocked();
        o.amode = se.amodeNew ? "new" : "pads";
        o.busy = seBusyLocked();
        o.applyUndo = se.applyUndo.valid;
        o.snap = se.snap;
        o.thru = se.thru;
        o.choke = se.choke;
        {
            const PadParams& p = padParams[static_cast<size_t>(se.slot)];
            const StretchInfo in = stretchInfoLocked(se.slot);
            o.stretch = stretchModeId(p.stretchMode);
            o.stretchBars = p.stretchBars;
            o.stretchState = stretchStateId(in.state);
            o.stretchRatio = in.ratio;
        }
        o.playhead = seLivePlayheadLocked();  // PLAY de la pagina SAMPLE: vale en cualquier troceo
        o.livePlaying = o.playhead >= 0;
        o.liveUndo = !se.liveHist.empty();
        o.trim = se.chop == SeChop::Trim;
        o.trimAvail = se.trimOk;
        o.link = se.link;
        if (o.trim)
            for (const SeNb& n : seNeighborsLocked()) o.neighbors.push_back({n.slot, n.a});
        if (se.chop == SeChop::Live) {
            o.slicePad = se.slicePad;
            o.liveCount = seLiveCountLocked();
        }
        std::lock_guard<std::mutex> lk(smpMu);
        o.cropUndo = cropUndo[static_cast<size_t>(se.slot)].valid;
    }

    // Modelo del LCD de la pagina SAMPLE (hilo de UI, sin ctlMu: usa la copia de `ps`).
    void seFillLcd(lcdc::Model& m, const PageSnap& ps) {
        const PageSnap::SeLcd& s = ps.se;
        m.seValid = s.valid;
        if (!s.valid) return;
        if (rt.seSmp != s.smp || rt.seVs != s.vs || rt.seVl != s.vl) {
            rt.seSmp = s.smp;
            rt.seVs = s.vs;
            rt.seVl = s.vl;
            rt.seWave.clear();
            std::vector<float> pk;
            if (peaksRange(*s.smp, s.vs, s.vs + s.vl, lcdc::kSeCols, pk)) {
                float mx = 0.0f;
                for (float x : pk) mx = std::max(mx, x);
                for (float x : pk) rt.seWave.push_back(static_cast<std::uint8_t>(mx > 0.0f ? std::lround(x / mx * 255.0f) : 0));
            }
        }
        m.seWave = rt.seWave;
        const std::int64_t vs = s.vs, vl = s.vl;
        auto col = [&](std::int64_t fr) { return static_cast<int>((fr - vs) * lcdc::kSeCols / vl); };
        auto inView = [&](std::int64_t fr) { return fr >= vs && fr < vs + vl; };
        if (inView(s.start)) m.seStartPx = col(s.start);
        m.seStartLeft = s.start < vs;
        if (s.end > vs && s.end <= vs + vl) m.seEndPx = std::min(col(s.end), lcdc::kSeCols - 1);
        m.seEndRight = s.end > vs + vl;
        if (inView(s.cursor)) m.seCursorPx = col(s.cursor);
        m.seLive = s.live;
        m.seTrim = s.trim;
        for (const auto& n : s.nb)
            if (inView(n.second)) {
                m.seNbPx.push_back(col(n.second));
                m.seNbNo.push_back(n.first / kPadsPerBank == s.slot / kPadsPerBank ? n.first % kPadsPerBank + 1 : 0);
            }
        const bool padsOk = s.live && s.slicePad.size() == s.slices.size();
        for (size_t i = 0; i < s.slices.size(); ++i) {
            if (s.trim) break;  // TRIM: el unico "corte" es el inicio de la region (ya lo marca el corchete)
            if (padsOk && s.slicePad[i] >= 0) ++m.seLiveCount;
            if (!inView(s.slices[i])) continue;
            if (padsOk && s.slicePad[i] < 0) continue;  // LIVE: start sin pad no es un marcador (lo dibujan los corchetes)
            m.seMarkPx.push_back(col(s.slices[i]));
            m.seMarkNo.push_back(padsOk ? s.slicePad[i] + 1 : static_cast<int>(i) + 1);
        }
        if (s.playhead >= 0 && inView(s.playhead)) m.sePlayPx = std::min(col(s.playhead), lcdc::kSeCols - 1);
        if (!s.slices.empty() && s.sel >= 0 && s.sel < static_cast<int>(s.slices.size())) {
            const std::int64_t a = s.slices[static_cast<size_t>(s.sel)];
            const std::int64_t b = s.sel + 1 < static_cast<int>(s.slices.size()) ? static_cast<std::int64_t>(s.slices[static_cast<size_t>(s.sel) + 1]) : s.end;
            if (b > vs && a < vs + vl) {
                m.seSelA = a < vs ? 0 : col(a);
                m.seSelB = b >= vs + vl ? lcdc::kSeCols : std::max(col(b), m.seSelA + 1);
            }
        }
        const int sr = s.smp->sampleRate > 0 ? s.smp->sampleRate : 1;
        m.seCursorTxt = fmt("%.3f", static_cast<double>(s.cursor) / sr);
    }


    // =========================================================================
    // REC IN (samplear)
    // =========================================================================
    std::vector<InputDevice> recDevListLocked() const {
        if (!recDevices.empty()) return recDevices;
        return {InputDevice{0, "DEFAULT", "default"}};
    }
    int recDevIdLocked() const {
        const auto l = recDevListLocked();
        const int i = std::min(std::max(ctl.rp.devIdx, 0), static_cast<int>(l.size()) - 1);
        return l[static_cast<size_t>(i)].id;
    }
    // Slot de destino efectivo: el elegido o, en automatico, el primer pad vacio del banco actual (si no hay, el seleccionado).
    int recDestLocked() {
        if (ctl.rp.dest >= 0) return std::min(ctl.rp.dest, kSlots - 1);
        const int base = bank.load() * kPadsPerBank;
        for (int i = 0; i < kPadsPerBank; ++i)
            if (!sampleAt(base + i)) return base + i;
        return ctl.selectedSlot;
    }
    RecParams recParamsLocked() {
        RecParams p = ctl.rp;
        p.devId = recDevIdLocked();
        return p;
    }
    void recSyncLocked() { rec.setLive(recParamsLocked(), ctl.mode == Mode::RecIn); }

    static const char* recLenName(int i) {
        static const char* const n[kRecLenCount] = {"FREE", "1/2 BAR", "1 BAR", "2 BARS", "4 BARS", "8 BARS", "16 BARS"};
        return n[std::min(std::max(i, 0), kRecLenCount - 1)];
    }
    static const char* recLenId(int i) {
        static const char* const n[kRecLenCount] = {"free", "0.5", "1", "2", "4", "8", "16"};
        return n[std::min(std::max(i, 0), kRecLenCount - 1)];
    }

    // Aplica un cambio a los parametros y los propaga al grabador.
    template <class F>
    void recEdit(F f) {
        f(ctl.rp);
        recSyncLocked();
    }
    Field recToggle(const char* id, const char* label, bool value, bool def, bool RecParams::*member) {
        Field x = mk(id, label, value ? "ON" : "OFF");
        x.adjust = [this, member](int d, Gran) {
            if (d != 0) recEdit([&](RecParams& p) { p.*member = d > 0; });
        };
        x.setDefault = [this, member, def] { recEdit([&](RecParams& p) { p.*member = def; }); };
        x.norm = [this, member](double v) { recEdit([&](RecParams& p) { p.*member = v >= 0.5; }); };
        return x;
    }

    void recFields(std::vector<Field>& f) {
        const RecParams p = ctl.rp;
        const auto devs = recDevListLocked();
        const int di = std::min(std::max(p.devIdx, 0), static_cast<int>(devs.size()) - 1);
        {
            Field x = mk("src", "Src", p.src == RecSrc::Input ? "INPUT" : "RESAMPLE");
            x.adjust = [this](int d, Gran) {
                if (d != 0) recEdit([&](RecParams& q) { q.src = d > 0 ? RecSrc::Resample : RecSrc::Input; });
            };
            x.setDefault = [this] { recEdit([](RecParams& q) { q.src = RecSrc::Input; }); };
            x.norm = [this](double v) { recEdit([&](RecParams& q) { q.src = v >= 0.5 ? RecSrc::Resample : RecSrc::Input; }); };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("dev", "Dev", devs[static_cast<size_t>(di)].name);
            x.adjust = [this](int d, Gran g) {
                const int n = static_cast<int>(recDevListLocked().size());
                recEdit([&](RecParams& q) { q.devIdx = std::min(std::max(q.devIdx + enumStep(d, g), 0), n - 1); });
            };
            x.setDefault = [this] { recEdit([](RecParams& q) { q.devIdx = 0; }); };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("gain", "Gain", fmt("%+.0fdB", p.gainDb));
            x.adjust = [this](int d, Gran g) {
                recEdit([&](RecParams& q) { q.gainDb = std::min(std::max(q.gainDb + d * pick(g, 1, 1, 6), -24), 24); });
            };
            x.setDefault = [this] { recEdit([](RecParams& q) { q.gainDb = 0; }); };
            x.norm = [this](double v) { recEdit([&](RecParams& q) { q.gainDb = static_cast<int>(std::lround(-24.0 + v * 48.0)); }); };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("ch", "Ch", p.stereo ? "ST" : "MONO");
            x.adjust = [this](int d, Gran) {
                if (d != 0) recEdit([&](RecParams& q) { q.stereo = d > 0; });
            };
            x.setDefault = [this] { recEdit([](RecParams& q) { q.stereo = true; }); };
            x.norm = [this](double v) { recEdit([&](RecParams& q) { q.stereo = v >= 0.5; }); };
            f.push_back(std::move(x));
        }
        {
            static const char* const n[3] = {"NOW", "THRESH", "SYNC"};
            Field x = mk("mode", "Mode", n[static_cast<int>(p.mode)]);
            x.adjust = [this](int d, Gran g) {
                recEdit([&](RecParams& q) {
                    q.mode = static_cast<RecMode>(std::min(std::max(static_cast<int>(q.mode) + enumStep(d, g), 0), 2));
                });
            };
            x.setDefault = [this] { recEdit([](RecParams& q) { q.mode = RecMode::Now; }); };
            x.norm = [this](double v) { recEdit([&](RecParams& q) { q.mode = static_cast<RecMode>(std::min(2, static_cast<int>(v * 3))); }); };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("thresh", "Thresh", fmt("%.0fdB", p.threshDb));
            x.adjust = [this](int d, Gran g) {
                recEdit([&](RecParams& q) { q.threshDb = std::min(std::max(q.threshDb + d * pick(g, 1, 1, 6), -60), 0); });
            };
            x.setDefault = [this] { recEdit([](RecParams& q) { q.threshDb = -24; }); };
            x.norm = [this](double v) { recEdit([&](RecParams& q) { q.threshDb = static_cast<int>(std::lround(-60.0 + v * 60.0)); }); };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("len", "Len", recLenName(p.lenIdx));
            x.adjust = [this](int d, Gran g) {
                recEdit([&](RecParams& q) { q.lenIdx = std::min(std::max(q.lenIdx + enumStep(d, g), 0), kRecLenCount - 1); });
            };
            x.setDefault = [this] { recEdit([](RecParams& q) { q.lenIdx = 0; }); };
            x.norm = [this](double v) { recEdit([&](RecParams& q) { q.lenIdx = std::min(kRecLenCount - 1, static_cast<int>(v * kRecLenCount)); }); };
            f.push_back(std::move(x));
        }
        f.push_back(recToggle("cin", "CountIn", p.countIn, false, &RecParams::countIn));
        f.push_back(recToggle("mon", "Monitor", p.monitor, false, &RecParams::monitor));
        {
            Field x = mk("monvol", "MonVol", fmt("%.0fdB", p.monVolDb));
            x.adjust = [this](int d, Gran g) {
                recEdit([&](RecParams& q) { q.monVolDb = std::min(std::max(q.monVolDb + d * pick(g, 1, 1, 6), -60), 0); });
            };
            x.setDefault = [this] { recEdit([](RecParams& q) { q.monVolDb = -12; }); };
            x.norm = [this](double v) { recEdit([&](RecParams& q) { q.monVolDb = static_cast<int>(std::lround(-60.0 + v * 60.0)); }); };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("dest", "Dest", slotLabel(recDestLocked()));
            x.adjust = [this](int d, Gran g) {
                const int cur = recDestLocked();
                recEdit([&](RecParams& q) { q.dest = std::min(std::max(cur + d * pick(g, 1, 1, 16), 0), kSlots - 1); });
            };
            x.setDefault = [this] { recEdit([](RecParams& q) { q.dest = -1; }); };
            f.push_back(std::move(x));
        }
        f.push_back(recToggle("trim", "Trim", p.trim, true, &RecParams::trim));
        f.push_back(recToggle("norm", "Norm", p.norm, true, &RecParams::norm));
        {
            const RecState st = rec.state();
            const char* v = st == RecState::Armed ? "CANCEL" : st == RecState::Recording ? "STOP"
                            : st == RecState::Processing ? "WAIT" : "ARM";
            Field x = mk("rec", "Rec", v);
            x.enter = [this] { recPressLocked(); };
            f.push_back(std::move(x));
        }
        {
            Field x = mk("undo", "Undo", recUndo.valid ? "JOG=UNDO" : "-");
            x.enter = [this] { recUndoLocked(); };
            f.push_back(std::move(x));
        }
    }

    // REC (MK2 en la pagina REC IN, jog sobre `rec`, recArm de la tablet): arma/empieza, cancela lo armado o para y guarda.
    void recPressLocked() {
        switch (rec.state()) {
            case RecState::Idle:
            case RecState::Done:
            case RecState::Error: recStartLocked(); break;
            case RecState::Armed:
                recCancelLocked();
                say("REC CANCELLED");
                break;
            case RecState::Recording:
                rec.stopAndSave();
                say("REC STOP");
                break;
            case RecState::Processing: say("BUSY"); break;
        }
    }
    void recStartLocked() {
        const RecParams p = recParamsLocked();
        const int dest = recDestLocked();
        const EngineStatus st = engine.snapshotStatus();
        const bool running = st.transport != Transport::Stopped;
        bool immediate = false, countIn = false;
        if (p.mode == RecMode::Sync && !running) {  // sin transporte no hay compas: cuenta previa (si cin) o empezar ya
            if (p.countIn) countIn = true;
            else immediate = true;
        }
        if (!rec.arm(p, dest, immediate, currentBpm(clock()))) {
            const RecStatus rs = rec.status();
            say(rs.error.empty() ? std::string("REC BUSY") : rs.error);
            return;
        }
        if (countIn) {  // arranca el transporte con su cuenta previa; al acabar, la toma empieza en el compas 1
            recSeqArmBefore = ctl.armed;
            recStartedTransport = true;
            ctl.armed = true;
            engine.setRecordArmed(true);
            ctl.userStopped = false;
            engine.playFromStart();
        }
        say(p.mode == RecMode::Now ? "REC..." : (p.mode == RecMode::Thresh ? "REC WAIT SIGNAL" : "REC WAIT BAR"));
    }
    void recCancelLocked() {
        rec.cancel();
        recRestoreTransportLocked();
    }
    // Devuelve el transporte a como estaba si lo arranco la cuenta previa de una toma SYNC.
    void recRestoreTransportLocked() {
        if (!recStartedTransport) return;
        recStartedTransport = false;
        ctl.armed = recSeqArmBefore;
        engine.setRecordArmed(ctl.armed);
        engine.stop();
        ctl.userStopped = true;
    }
    bool recDoneJogLocked() {  // pulsar el jog con la toma terminada: a la pagina SAMPLE de ese pad para trocearla
        if (rec.state() != RecState::Done) return false;
        const int slot = rec.lastSlot();
        if (slot >= 0) ctl.selectedSlot = slot;
        rec.clearResult();
        setModeLocked(Mode::SampleEdit);
        return true;
    }
    void recUndoLocked() {
        if (!recUndo.valid) {
            say("NOTHING TO UNDO");
            return;
        }
        const RecUndo u = recUndo;
        recUndo = RecUndo();
        if (sampleAt(u.slot) != u.recorded) {  // el pad cambio despues: no se pisa
            say("NOTHING TO UNDO");
            return;
        }
        Sampler& sm = engine.sampler();
        if (!sm.setSample(u.slot, u.prev)) {
            failLocked("COLA LLENA");
            return;
        }
        padParams[static_cast<size_t>(u.slot)] = u.params;
        sm.setPadParams(u.slot, u.params);
        storeSample(u.slot, u.prev, u.name, u.hue);
        setSrc(u.slot, u.src);
        say("REC UNDONE");
        sm.collectGarbage();
    }

    // Callbacks del grabador (hilo del grabador, sin mu_).
    void recOnStart() {
        std::lock_guard<std::mutex> lk(ctlMu);
        if (recStartedTransport) {  // la toma ya empezo: el transporte sigue sonando pero deja de grabar secuencia
            ctl.armed = recSeqArmBefore;
            engine.setRecordArmed(ctl.armed);
        }
        say("RECORDING");
    }
    void recOnEnd(bool saved) {
        std::lock_guard<std::mutex> lk(ctlMu);
        recRestoreTransportLocked();
        const RecStatus rs = rec.status();
        if (!saved) {
            if (rs.state == RecState::Error && !rs.error.empty()) say(rs.error);
        } else if (!rs.note.empty()) {
            say("REC > " + slotLabel(rec.lastSlot()) + " " + rs.note);
        }
    }
    std::string recNextNameLocked() {
        int mx = 0;
        std::lock_guard<std::mutex> sl(smpMu);
        for (const std::string& n : names)
            if (n.size() >= 5 && n.compare(0, 4, "REC_") == 0) {
                char* end = nullptr;
                const long v = std::strtol(n.c_str() + 4, &end, 10);
                if (end && *end == '\0' && v > mx) mx = static_cast<int>(v);
            }
        char b[16];
        std::snprintf(b, sizeof b, "REC_%03d", mx + 1);
        return b;
    }
    bool recCommit(std::shared_ptr<Sample> smp, int dest, std::string& err) {
        std::lock_guard<std::mutex> lk(ctlMu);
        if (!smp || smp->frames() == 0) {
            err = "NADA GRABADO";
            return false;
        }
        if (dest < 0 || dest >= kSlots) dest = ctl.selectedSlot;
        RecUndo u;
        u.valid = true;
        u.slot = dest;
        u.prev = sampleAt(dest);
        u.name = nameAt(dest);
        {
            std::lock_guard<std::mutex> sl(smpMu);
            u.src = srcs[static_cast<size_t>(dest)];
            u.hue = hues[static_cast<size_t>(dest)];
        }
        u.params = padParams[static_cast<size_t>(dest)];
        smp->name = recNextNameLocked();
        std::shared_ptr<const Sample> cs = smp;
        Sampler& sm = engine.sampler();
        if (!sm.setSample(dest, cs)) {
            err = "COLA LLENA";
            return false;
        }
        PadParams np = padParams[static_cast<size_t>(dest)];
        np.sampleStart = 0;
        np.sampleEnd = 0;
        padParams[static_cast<size_t>(dest)] = np;
        sm.setPadParams(dest, np);
        storeSample(dest, cs, smp->name, hueColor(dest % kPadsPerBank, 16));
        setSrc(dest, std::string());
        u.recorded = cs;
        recUndo = std::move(u);
        ctl.selectedSlot = dest;
        say("REC > " + slotLabel(dest) + " \xC2\xB7 JOG=EDIT");
        sm.collectGarbage();
        return true;
    }

    void fillRecInLocked(RecInStatus& o) {
        const RecParams& p = ctl.rp;
        const RecStatus rs = rec.status();
        o.state = recStateId(rs.state);
        o.src = p.src == RecSrc::Input ? "input" : "resample";
        o.devices = recDevListLocked();
        o.dev = recDevIdLocked();
        o.gain = p.gainDb;
        o.ch = p.stereo ? "st" : "mono";
        o.mode = p.mode == RecMode::Now ? "now" : (p.mode == RecMode::Thresh ? "thresh" : "sync");
        o.thresh = p.threshDb;
        o.len = recLenId(p.lenIdx);
        o.cin = p.countIn;
        o.mon = p.monitor;
        o.monvol = p.monVolDb;
        o.dest = recDestLocked();
        o.trim = p.trim;
        o.norm = p.norm;
        o.peakL = rs.peakL;
        o.peakR = rs.peakR;
        o.seconds = rs.seconds;
        o.maxSeconds = rs.maxSeconds;
        o.permission = rec.permission();
        o.error = rs.error;
        o.note = rs.note;
        o.lastSlot = rec.lastSlot();
        o.undoAvailable = recUndo.valid;
    }

    // Modelo del LCD de REC IN (hilo de UI).
    void recFillLcd(lcdc::Model& m, const PageSnap& ps) {
        const RecStatus rs = rec.status();
        static const char* const lab[6] = {"IDLE", "ARM", "REC", "PROC", "DONE", "ERR"};
        m.riState = lab[static_cast<int>(rs.state)];
        char t[24];
        const double sec = rs.seconds;
        const int mn = static_cast<int>(sec / 60.0);
        std::snprintf(t, sizeof t, "%02d:%04.1f", std::min(mn, 99), sec - 60.0 * mn);
        m.riTime = t;
        auto pct = [](float v) {
            const double db = 20.0 * std::log10(std::max(static_cast<double>(v), 1e-5));
            return static_cast<int>(std::lround(std::min(std::max((db + 60.0) / 60.0, 0.0), 1.0) * 100.0));
        };
        m.riL = pct(rs.peakL);
        m.riR = pct(rs.peakR);
        m.riThr = static_cast<int>(std::lround(std::min(std::max((ps.recThreshDb + 60.0) / 60.0, 0.0), 1.0) * 100.0));
        m.riDev = ps.recDevIdx + 1;
        m.riWave.clear();
        std::vector<float> pk;
        if (rec.peaks(lcdc::kRiCols, pk)) {
            float mx = 0.1f;
            for (float x : pk) mx = std::max(mx, x);
            for (float x : pk) m.riWave.push_back(static_cast<std::uint8_t>(std::lround(std::min(x / mx, 1.0f) * 255.0f)));
        }
        m.titleLeft = "REC IN";
        m.titleRight = (rs.state == RecState::Recording || rs.state == RecState::Done) ? m.riState + " " + m.riTime : m.riState;
        if (rs.state == RecState::Error && m.message.empty()) m.message = rs.error;
    }

    std::vector<Field> buildFields(Mode m) {
        std::vector<Field> f;
        if (m == Mode::Main) mainFields(f);
        else if (m == Mode::Program) programFields(f);
        else if (m == Mode::Machine) machineFields(f);
        else if (m == Mode::Mixer) mixerFields(f);
        else if (m == Mode::Fx) fxFields(f);
        else if (m == Mode::BeatFx) beatFxFields(f);
        else if (m == Mode::SampleEdit) sampleFields(f);
        else if (m == Mode::RecIn) recFields(f);
        else if (m == Mode::SeqEdit) seqFields(f);
        else if (m == Mode::StepSeq) stepFields(f);
        else if (m == Mode::NextSeq) nextSeqFields(f);
        else if (m == Mode::Song) songFields(f);
        else if (m == Mode::Settings) settingsFields(f);
        return f;
    }

    int fieldIndex(Mode m, const char* id) {
        const auto f = buildFields(m);
        for (size_t i = 0; i < f.size(); ++i)
            if (f[i].id == id) return static_cast<int>(i);
        return 0;
    }

    PageView view() {
        PageView v;
        v.mode = ctl.mode;
        v.title = modeTitle(ctl.mode);
        v.modeMenu = ctl.modeHeld;
        const auto f = buildFields(ctl.mode);
        v.focus = f.empty() ? 0 : std::min(std::max(ctl.focus[static_cast<size_t>(ctl.mode)], 0), static_cast<int>(f.size()) - 1);
        for (const Field& x : f) v.fields.push_back({x.id, x.label, x.value, x.editable});
        return v;
    }

    bool focusIndex(int index, std::vector<Field>& f) {
        f = buildFields(ctl.mode);
        if (index < 0 || index >= static_cast<int>(f.size()) || !f[static_cast<size_t>(index)].editable) return false;
        ctl.focus[static_cast<size_t>(ctl.mode)] = index;
        return true;
    }
    // Campos numericos continuos: los unicos que aceleran con el jog (no las enumeraciones).
    static bool accelField(const std::string& id) {
        static const char* const k[] = {"tempo", "swing", "vol",  "rate",   "outlp", "outq", "drive", "tune",  "pan",
                                        "atk",   "dec",   "rel",  "sus",    "start", "end",  "velsens", "cutoff", "reso",
                                        "fenv",  "fdecay", "snda", "sndb", "sndc", "sndd",
                                        "eqfrq", "eqgain", "eqq"};
        for (const char* c : k)
            if (id == c) return true;
        return false;
    }
    void adjustAt(int index, int delta, Gran g, bool fast = false) {
        std::vector<Field> f;
        if (focusIndex(index, f) && f[static_cast<size_t>(index)].adjust) {
            const Field& x = f[static_cast<size_t>(index)];
            if (fast && g == Gran::Normal && accelField(x.id)) delta *= kJogAccelMul;
            x.adjust(delta, g);
        }
    }
    void adjustFocus(int delta, Gran g, bool fast = false) {
        adjustAt(ctl.focus[static_cast<size_t>(ctl.mode)], delta, g, fast);
    }
    // Registra los pasos del jog y dice si van rapido: mas de kJogAccelSteps pasos en kJogAccelWindowNs.
    bool jogFast(int delta, std::int64_t now) {
        const int n = std::min(std::abs(delta), 16);
        for (int k = 0; k < n; ++k) ctl.jogT[static_cast<size_t>(ctl.jogTN++ % 8)] = now;
        if (ctl.jogTN <= kJogAccelSteps) return false;
        // el paso (kJogAccelSteps + 1)-esimo mas reciente: si cae dentro de la ventana, hay > kJogAccelSteps pasos
        const std::int64_t old = ctl.jogT[static_cast<size_t>((ctl.jogTN - 1 - kJogAccelSteps) % 8)];
        return now - old <= kJogAccelWindowNs;
    }
    void defaultAt(int index) {
        std::vector<Field> f;
        if (focusIndex(index, f) && f[static_cast<size_t>(index)].setDefault) f[static_cast<size_t>(index)].setDefault();
    }
    void enterFocus() {
        if (ctl.mode == Mode::RecIn && rec.state() == RecState::Done) {  // el campo `undo` conserva su enter
            const auto rf = buildFields(Mode::RecIn);
            const int fi = ctl.focus[static_cast<size_t>(Mode::RecIn)];
            if (fi < 0 || fi >= static_cast<int>(rf.size()) || rf[static_cast<size_t>(fi)].id != "undo")
                if (recDoneJogLocked()) return;
        }
        std::vector<Field> f;
        const int i = ctl.focus[static_cast<size_t>(ctl.mode)];
        if (focusIndex(i, f) && f[static_cast<size_t>(i)].enter) f[static_cast<size_t>(i)].enter();
    }
    // MIXER con el foco en un campo del EQ (id "eq*"): SHIFT + < > cambia la banda sin salir del campo (los demas campos siguen con < >).
    bool eqFocusLocked() {
        const auto f = buildFields(Mode::Mixer);
        const int i = ctl.focus[static_cast<size_t>(Mode::Mixer)];
        return i >= 0 && i < static_cast<int>(f.size()) && f[static_cast<size_t>(i)].id.compare(0, 2, "eq") == 0;
    }
    void eqBandDeltaLocked(int d) {
        ctl.eqBand = std::min(std::max(eqBandLocked() + d, 0), kEqBands - 1);
        say("EQ BAND " + std::to_string(ctl.eqBand + 1));
        // si el campo con foco es GAIN y la nueva banda no tiene ganancia, el foco pasa a FREQ
        const auto f = buildFields(Mode::Mixer);
        int& fi = ctl.focus[static_cast<size_t>(Mode::Mixer)];
        if (fi >= 0 && fi < static_cast<int>(f.size()) && !f[static_cast<size_t>(fi)].editable)
            for (size_t k = 0; k < f.size(); ++k)
                if (f[k].id == "eqfrq") fi = static_cast<int>(k);
    }
    void moveFocus(int dir) {
        const auto f = buildFields(ctl.mode);
        const int n = static_cast<int>(f.size());
        if (n == 0) return;
        const int i = ctl.focus[static_cast<size_t>(ctl.mode)];
        for (int k = 1; k <= n; ++k) {
            const int j = ((i + dir * k) % n + n) % n;
            if (f[static_cast<size_t>(j)].editable) {
                ctl.focus[static_cast<size_t>(ctl.mode)] = j;
                return;
            }
        }
    }

    // ---- Pads: mute, copia, borrado, afinacion ----
    void toggleMute(int slot) {
        if (slot < 0 || slot >= kSlots) return;
        setMuteLocked(slot, !ctl.muted[static_cast<size_t>(slot)]);
    }
    void copyPad(int slot) {
        if (ctl.copyA < 0) {
            if (!sampleAt(slot)) {
                say("EMPTY PAD");
                return;
            }
            ctl.copyA = slot;
            ctl.selectedSlot = slot;
            say("COPY " + slotLabel(slot) + ">");
            return;
        }
        const int a = ctl.copyA;
        ctl.copyA = -1;
        if (a == slot) {
            say("COPY SAME PAD");
            return;
        }
        const auto smp = sampleAt(a);
        if (!smp || !engine.sampler().setSample(slot, smp)) {
            say("COPY FAILED");
            return;
        }
        storeSample(slot, smp, nameAt(a), hueAt(a));
        padParams[static_cast<size_t>(slot)] = padParams[static_cast<size_t>(a)];
        engine.sampler().setPadParams(slot, padParams[static_cast<size_t>(slot)]);
        ctl.selectedSlot = slot;
        say("COPY " + slotLabel(a) + ">" + slotLabel(slot));
    }
    void setTune(int slot, float semis) {
        PadParams& p = padParams[static_cast<size_t>(slot)];
        if (p.tuneSemis == semis) return;
        p.tuneSemis = semis;
        engine.sampler().setPadParams(slot, p);
        tuneShowUntil = clock() + kSec;
    }
    void tuneJog(int d, Gran g) {
        const int s = ctl.selectedSlot;
        const double cur = padParams[static_cast<size_t>(s)].tuneSemis;
        const double v = std::min(24.0, std::max(-24.0, std::round((cur + d * pick(g, 1.0, 0.1, 12.0)) * 10.0) / 10.0));
        setTune(s, static_cast<float>(v));
        char b[32];
        if (std::fabs(v - std::round(v)) < 0.05) std::snprintf(b, sizeof b, "TUNE %+d st", static_cast<int>(std::lround(v)));
        else std::snprintf(b, sizeof b, "TUNE %+.1f st", v);
        say(b);
    }
    // Posicion mostrada en los LEDs del strip (hilo de UI): led 0..8 y vista (1 posicion, 2 pitch con centro).
    void showStripPos(int led, int view) {
        posLed = std::min(std::max(led, 0), kStripLedCount - 1);
        posView = view;
        posShowUntil = clock() + kSec;
    }
    void stripApply(int pos14) {
        const double x = std::min(std::max(static_cast<double>(pos14) / static_cast<double>(kStripMax), 0.0), 1.0);
        if (ctl.stripLearnTouch) return;  // el toque con SHIFT asigna el destino: no mueve nada
        if (ctl.mode == Mode::BeatFx) {   // BEAT FX: el strip va siempre al ctl del efecto
            bfCtlLocked(static_cast<float>(x), true);
            showStripPos(static_cast<int>(std::lround(x * 8.0)), 1);
            return;
        }
        // AUTO: contextual por pagina (el resto de modos del strip mandan en todas las paginas)
        StripMode sm = ctl.strip;
        if (sm == StripMode::Auto && !ctl.tuneHeld) {
            if (ctl.mode == Mode::Mixer) {  // vol del canal seleccionado, RELATIVO: sin salto al tocar (todo el strip = 36 dB)
                const int sl = ctl.selectedSlot;
                if (!ctl.autoRefValid || ctl.autoRefKey != sl) {
                    ctl.autoRefValid = true;
                    ctl.autoRefKey = sl;
                    ctl.autoRefX = x;
                    ctl.autoRefVal = padParams[static_cast<size_t>(sl)].gainDb;
                }
                mixVolLocked(sl, ctl.autoRefVal + static_cast<float>((x - ctl.autoRefX) * 36.0));
                showStripPos(static_cast<int>(std::lround((padParams[static_cast<size_t>(sl)].gainDb + 60.0f) / 66.0f * 8.0f)), 1);
                return;
            }
            if (ctl.mode == Mode::Fx && fxGeqActiveLocked()) {  // M8: GEQ = ganancia de la banda seleccionada, RELATIVA (todo el strip = 24 dB)
                const int chain = fxChainLocked(), slt = fxSlotLocked();
                const int band = geqBandLocked(ctl.mx.fxc[chain][slt].type);
                const int key = 100000 + (chain * 8 + slt) * 32 + band;
                if (!ctl.autoRefValid || ctl.autoRefKey != key) {
                    ctl.autoRefValid = true;
                    ctl.autoRefKey = key;
                    ctl.autoRefX = x;
                    ctl.autoRefVal = ctl.mx.fxc[chain][slt].p[band];
                }
                float v = ctl.autoRefVal + static_cast<float>(x - ctl.autoRefX);
                v = std::min(std::max(v, 0.0f), 1.0f);
                if (std::fabs(v - 0.5f) < 0.002f) v = 0.5f;  // la banda plana queda exactamente a 0 dB
                setFxParamLocked(chain, slt, band, v);
                showStripPos(static_cast<int>(std::lround(ctl.mx.fxc[chain][slt].p[band] * 8.0f)), 2);
                return;
            }
            if (ctl.mode == Mode::Fx) {  // mix del slot activo, relativo (todo el strip = 0..100 %)
                const int chain = fxChainLocked(), slt = fxSlotLocked();
                if (ctl.mx.fxc[chain][slt].type == FxType::Off) return;
                const int key = chain * 8 + slt;
                if (!ctl.autoRefValid || ctl.autoRefKey != key) {
                    ctl.autoRefValid = true;
                    ctl.autoRefKey = key;
                    ctl.autoRefX = x;
                    ctl.autoRefVal = ctl.mx.fxc[chain][slt].mix;
                }
                setFxParamLocked(chain, slt, kFxMixIdx, ctl.autoRefVal + static_cast<float>(x - ctl.autoRefX));
                showStripPos(static_cast<int>(std::lround(ctl.mx.fxc[chain][slt].mix * 8.0f)), 1);
                return;
            }
            sm = ctl.mode == Mode::SampleEdit ? StripMode::Focus : StripMode::Tune;
        }
        if (ctl.tuneHeld || sm == StripMode::Tune) {
            const float semis = stripToSemis(pos14);
            setTune(ctl.selectedSlot, semis);
            const int st = static_cast<int>(std::lround(semis));
            if (st != ctl.lastTuneMsg) {
                ctl.lastTuneMsg = st;
                char b[32];
                std::snprintf(b, sizeof b, "TUNE %+d st", st);
                say(b);
            }
        } else if (sm == StripMode::Vol) {
            const int db = static_cast<int>(std::lround(-40.0 + x * 46.0));
            if (db != ctl.volDb) setVolDb(db);
            showStripPos(static_cast<int>(std::lround(x * 8.0)), 1);
        } else if (sm == StripMode::Filter) {
            // Corte del pad seleccionado (40 Hz .. 18 kHz, log); si el filtro estaba en OFF pasa a LP.
            const double hz = stripToCutoffHz(x);
            const int sl = ctl.selectedSlot;
            const PadParams& cur = padParams[static_cast<size_t>(sl)];
            if (cur.cutoffHz != static_cast<float>(hz) || cur.filterType == FilterType::Off) {
                editPad(sl, [&](PadParams& q) {
                    q.cutoffHz = static_cast<float>(hz);
                    if (q.filterType == FilterType::Off) q.filterType = FilterType::LP;
                });
            }
            const std::string m = "CUT " + cutText(hz);
            if (m != ctl.lastCutMsg) {
                ctl.lastCutMsg = m;
                say(m);
            }
            showStripPos(static_cast<int>(std::lround(x * 8.0)), 1);
        } else if (sm == StripMode::Pitch) {
            // Relativo al primer contacto: +-2 semitonos (fino con SHIFT: +-0,5). Al soltar vuelve a 0.
            if (!ctl.stripTouch) {
                ctl.stripTouch = true;
                ctl.pitchRefValid = false;
            }
            if (!ctl.pitchRefValid) {
                ctl.pitchRef = x;
                ctl.pitchRefValid = true;
            }
            const double range = shift.load() ? 0.5 : 2.0;
            const double bend = std::min(std::max((x - ctl.pitchRef) * 2.0 * range, -range), range);
            const int sl = ctl.levels16 ? ctl.levelsSlot : ctl.selectedSlot;
            if (ctl.bendSlot >= 0 && ctl.bendSlot != sl) engine.setSlotPitchBend(ctl.bendSlot, 0.0f);
            if (std::fabs(bend - ctl.lastBend) >= 0.005 || ctl.bendSlot != sl) {
                if (ctl.bendSlot != sl || std::lround(bend * 10.0) != std::lround(ctl.lastBend * 10.0)) {
                    char b[32];
                    std::snprintf(b, sizeof b, "BEND %+.1f st", bend);
                    say(b);
                }
                engine.setSlotPitchBend(sl, static_cast<float>(bend));
                ctl.lastBend = bend;
                ctl.bendSlot = sl;
            }
            showStripPos(static_cast<int>(std::lround(4.0 + bend / range * 4.0)), 2);
        } else if (sm == StripMode::Fx) {
            stripFxApplyLocked(x);
        } else if (sm == StripMode::Throw) {
            stripThrowApplyLocked(x);
        } else {
            std::vector<Field> f;
            const int i = ctl.focus[static_cast<size_t>(ctl.mode)];
            if (ctl.mode == Mode::SampleEdit)  // el strip recorre el cursor por todo el sample
                seSetCursorLocked(static_cast<std::int64_t>(x * static_cast<double>(std::max<std::int64_t>(0, seFramesLocked() - 1))));
            else if (focusIndex(i, f) && f[static_cast<size_t>(i)].norm) f[static_cast<size_t>(i)].norm(x);
            showStripPos(static_cast<int>(std::lround(x * 8.0)), 1);
        }
    }
    void seek(int dir, const EngineStatus& st) {
        const int cur = static_cast<int>(st.tick / kTicksPerBar);
        const int tgt = std::min(std::max(cur + dir, 0), std::max(0, st.lengthBars - 1));
        engine.locate(static_cast<std::uint32_t>(tgt) * kTicksPerBar);
        say("BAR " + std::to_string(tgt + 1));
    }

    // Golpe de pad del MK2 (ctlMu). true = pasa al hilo de UI (destello).
    bool padPress(const Event& e, QItem& it) {
        const int p = e.pad;
        const int slotHere = bank.load() * kPadsPerBank + p;
        if (ctl.modeHeld) {  // el mapa de modos: los pads no suenan ni se graban
            ctl.modeUsed = true;
            Mode m;
            if (shift.load() && p == 0) {  // SHIFT + MODE + pad 1: proyecto nuevo (con confirmacion si hay cambios)
                askNewLocked();
                return false;
            }
            if (lcdc::modeFromPad(p, m)) setModeLocked(m);
            return false;
        }
        if (ctl.mode == Mode::BeatFx) {  // BEAT FX: los pads disparan efectos, no samples; con SHIFT, los de la pagina 2
            const int enc = bfShownPageLocked() == 2 ? p + 16 : p;
            ctl.bfDownEnc[static_cast<size_t>(p)] = enc;  // se suelta en la pagina en que se pulso, aunque SHIFT cambie
            bfPadDownLocked(enc);
            return false;
        }
        if (ctl.mode == Mode::Fx && fxGeqActiveLocked()) {  // M8: con un GEQ de destino los pads eligen la banda y no suenan
            const FxType gt = ctl.mx.fxc[fxChainLocked()][fxSlotLocked()].type;
            const int nb = fxGeqBands(gt);
            // GEQ10: pads 1..10 = bandas 1..10. GEQ31: pads 1..16 = bandas 1..16 y SHIFT + pad = bandas 17..31.
            const int band = gt == FxType::Geq10 ? p : p + (shift.load() ? 16 : 0);
            if (band < nb) {
                geqSelectBandLocked(band, true);
                say("BAND " + std::to_string(band + 1) + ": " + geqBandText(ctl.mx.fxc[fxChainLocked()][fxSlotLocked()], band));
            }
            return false;
        }
        if (ctl.mode == Mode::Song) {  // SONG (M7.2 §6): los pads arman la cancion (pad N = secuencia N); no suenan ni se graban
            songPadLocked(p, shift.load());
            return false;
        }
        if (ctl.copyHeld) {
            copyPad(slotHere);
            return false;
        }
        if (ctl.eraseHeld && !isRunning()) {  // parado: borra todos los eventos del pad (con undo)
            engine.eraseSlot(slotHere);
            say("ERASE " + slotLabel(slotHere));
            return false;
        }
        if (ctl.mode == Mode::StepSeq) {  // STEP: los 16 pads son los pasos; no suenan ni se graban
            stepHitLocked(p, e.value, shift.load());
            return false;
        }
        if (ctl.mode == Mode::NextSeq) {  // NEXT SEQ: el pad k pone en cola (o selecciona, si esta parado) la secuencia k
            selectSeqLocked(p);
            return false;
        }
        if (ctl.mode == Mode::PadMute) {
            toggleMute(slotHere);
            return false;
        }
        if (ctl.mode == Mode::SampleEdit) {  // SAMPLE: los pads tocan los slices (preescucha); no suenan ni se graban
            if (seTrimLocked()) {  // TRIM: cada pad toca su propio corte por el Sampler (sin grabar)
                const int vel = fullLevel.load() ? 127 : std::min(std::max(e.value, 1), 127);
                if (seTrimHitLocked(slotHere, vel)) ctl.trimHeld[static_cast<size_t>(p)] = slotHere + 1;
                return false;
            }
            seAuditionPadLocked(p, shift.load());  // SHIFT + pad: audiciona solo su slice (comprobacion rapida)
            return false;
        }
        if (ctl.mode == Mode::Browse &&
            brPadHit(slotHere, fullLevel.load() ? 127 : std::min(std::max(e.value, 1), 127)))
            return false;  // BROWSE: el golpe carga el archivo seleccionado en ese pad
        const bool lv = ctl.levels16;
        const int slot = lv ? ctl.levelsSlot : slotHere;
        int vel = fullLevel.load() ? 127 : std::min(std::max(e.value, 1), 127);
        HitMods mods;
        if (lv) {  // 16 LEVELS: el pad k aplica el tipo activo (VEL / TUNE / FILTER / DECAY)
            const LevelHit h = levelsHit(p, fullLevel.load() ? 127 : (e.value > 0 ? e.value : 100));
            vel = h.vel;
            mods = h.mods;
        }
        padSlot[static_cast<size_t>(p)] = slot;
        noteRecentLocked(slot);
        ctl.lastPressure[static_cast<size_t>(p)] = -1;
        engine.padDown(slot, static_cast<std::uint8_t>(vel), mods, clock());
        if (!lv) ctl.selectedSlot = slot;
        it.slot = slot;
        it.vel = vel;
        noteHit(slot, vel);
        return true;
    }

    // Devuelve true si el evento debe pasar al hilo de UI (ver QItem).
    bool handle(const Event& e, QItem& it) {
        if (ctl.aboutOpen) {  // creditos en el LCD: cualquier boton o pad (al pulsar) vuelve; el resto se ignora (las sueltas pasan)
            const bool press = (e.kind == EventKind::Button || e.kind == EventKind::Pad) && e.pressed;
            if (press) {
                ctl.aboutOpen = false;
                return false;
            }
            if (e.kind == EventKind::Jog || e.kind == EventKind::Strip || e.kind == EventKind::PadPressure ||
                e.kind == EventKind::ChannelPressure)
                return false;
        }
        if (e.kind == EventKind::Button && e.button == Button::JOG_PRESS && e.pressed) {
            ctl.jogHeld = true;  // la accion de "pulsar" se ejecuta al soltar (y solo si no se giro)
            ctl.jogTurned = false;
            ctl.jogShift = shift.load();
        }
        if (ctl.confirm.kind != 0 && confirmIntercept(e)) return false;
        switch (e.kind) {
            case EventKind::Pad:
                if (e.pad < 0 || e.pad > 15) return false;
                if (e.pressed) return padPress(e, it);
                if (int& th = ctl.trimHeld[static_cast<size_t>(e.pad)]; th > 0) {  // golpe de TRIM: se suelta en el Sampler
                    engine.sampler().noteOff(th - 1);
                    th = 0;
                    return false;
                }
                {
                    const int slot = padSlot[static_cast<size_t>(e.pad)].exchange(-1);
                    if (slot < 0) {
                        if (ctl.mode == Mode::BeatFx) {
                            int& enc = ctl.bfDownEnc[static_cast<size_t>(e.pad)];
                            if (enc >= 0) bfPadUpLocked(enc);
                            enc = -1;
                        }
                        return false;
                    }
                    engine.padUp(slot, clock());
                    it.slot = slot;
                }
                return true;
            case EventKind::PadPressure: {
                if (e.pad < 0 || e.pad > 15) return false;
                const int slot = padSlot[static_cast<size_t>(e.pad)].load();
                const int v = std::min(std::max(e.value, 0), 127);
                if (slot >= 0 && ctl.lastPressure[static_cast<size_t>(e.pad)] != v) {
                    ctl.lastPressure[static_cast<size_t>(e.pad)] = v;
                    engine.padPressure(slot, static_cast<std::uint8_t>(v));
                }
                return false;
            }
            case EventKind::ChannelPressure: {
                const int v = std::min(std::max(e.value, 0), 127);
                for (size_t p = 0; p < 16; ++p) {
                    const int slot = padSlot[p].load();
                    if (slot >= 0 && ctl.lastPressure[p] != v) {
                        ctl.lastPressure[p] = v;
                        engine.padPressure(slot, static_cast<std::uint8_t>(v));
                    }
                }
                return false;
            }
            case EventKind::Jog: {
                if (e.delta != 0 && ctl.jogHeld) ctl.jogTurned = true;  // girar con el jog pulsado: no es una pulsacion
                const bool sh = shift.load();
                const Gran g = sh ? Gran::Fine : (ctl.jogHeld ? Gran::Coarse : Gran::Normal);
                const std::int64_t t = clock();
                const bool fast = jogFast(e.delta, t);
                if (ctl.tapHeld) {  // TAP + jog = BPM en cualquier pagina (SHIFT +-0,1; jog pulsado +-10)
                    doSetBpm(currentBpm(t) + static_cast<double>(e.delta) * pick(g, 1.0, 0.1, 10.0), t);
                } else if (ctl.tuneHeld) {
                    tuneJog(e.delta, g);
                } else if (ctl.mode == Mode::Browse && !ctl.modeHeld) {
                    brJogLocked(e.delta, sh || ctl.jogHeld);  // SHIFT o jog pulsado: de 8 en 8
                } else if (ctl.mode == Mode::BeatFx && !ctl.modeHeld && bfLooperOnLocked()) {
                    bfSetLenLocked(ctl.bfLen + (e.delta > 0 ? 1 : (e.delta < 0 ? -1 : 0)));  // LOOPER activo: el jog cambia la longitud
                } else {
                    adjustFocus(e.delta, g, fast);
                }
                return false;
            }
            case EventKind::Strip:
                if (ctl.quantHeld || ctl.repeatHeld) {  // elegir grid, no afinar
                    if (ctl.quantHeld) ctl.quantStripTouched = true;
                    const Grid g = stripToGrid(e.pos14);
                    if (g != ctl.qGrid || g != ctl.rGrid) {
                        ctl.qGrid = ctl.rGrid = g;
                        gridSel = static_cast<int>(g);
                        engine.setQuantize(ctl.quantOn, g);
                        applyRepeat();
                        say(std::string("GRID ") + mk2playui::gridName(g));
                    }
                    return false;
                }
                stripApply(e.pos14);
                return false;
            case EventKind::Button:
                return handleButton(e);
            default:
                return false;
        }
    }

    bool handleButton(const Event& e) {
        const bool sh = shift.load();
        const Button b = e.button;
        btnHeld[static_cast<size_t>(b) & 127].store(e.pressed);  // para los LEDs: pleno mientras se mantiene
        if (b == Button::SHIFT) {
            shift = e.pressed;
            return false;
        }
        if (b == Button::TOUCH_STRIP_TOUCH) {  // nota 78: el dedo toca / suelta el strip
            ctl.stripTouch = e.pressed;
            ctl.pitchRefValid = false;
            ctl.autoRefValid = false;  // AUTO relativo: cada toque toma su propia referencia
            if (e.pressed) {
                // SHIFT + tocar asigna el destino (en THROW, SHIFT mantenido = todo el banco: no se asigna desde ahi)
                if (sh && !ctl.modeHeld && ctl.strip != StripMode::Throw && (ctl.mode == Mode::Mixer || ctl.mode == Mode::Fx)) {
                    stripLearnLocked();  // SHIFT + tocar: asigna el campo con foco; sus posiciones se ignoran
                    ctl.stripLearnTouch = true;
                } else if (ctl.mode != Mode::BeatFx && ctl.strip == StripMode::Fx && !tgValid(ctl.stripTarget)) {
                    say("STRIP: SHIFT+TOUCH = ASIGNAR");
                }
            } else {
                ctl.stripLearnTouch = false;
                releaseBend();  // PITCH: al soltar vuelve a 0
                stripReleaseLocked();
            }
            return false;
        }
        const EngineStatus st = engine.snapshotStatus();
        const bool running = st.transport != Transport::Stopped;
        if (b == Button::MODE) {
            ctl.modeHeld = e.pressed;
            if (e.pressed) ctl.modeUsed = false;  // soltar sin tocar un pad deja la pagina como estaba
            return false;
        }
        if (b == Button::COPY) {
            if (e.pressed && sh) {  // SHIFT + COPY: bifurcar la secuencia (COPY solo + pads sigue copiando pads)
                seqForkLocked();
                return false;
            }
            ctl.copyHeld = e.pressed;
            ctl.copyA = -1;
            return false;
        }
        if (b == Button::TUNE) {
            ctl.tuneHeld = e.pressed;
            return false;
        }
        if (b == Button::ERASE) {
            if (e.pressed && sh) {  // SHIFT + ERASE: borra toda la secuencia (se puede deshacer)
                doClear();
                return false;
            }
            if (ctl.mode == Mode::Song && !ctl.modeHeld) {  // SONG: ERASE (solo) borra el paso del cursor
                if (e.pressed) songDeleteCursorLocked();
                return false;
            }
            ctl.eraseHeld = e.pressed;
            engine.setErase(e.pressed);
            return false;
        }
        if (b == Button::TAP_TEMPO) {
            if (!e.pressed) {
                ctl.tapHeld = false;
            } else if (sh) {
                ctl.click = ctl.click == ClickMode::Off       ? ClickMode::RecOnly
                            : ctl.click == ClickMode::RecOnly ? ClickMode::Always
                                                              : ClickMode::Off;
                engine.setMetronome(ctl.click, true);
                say(ctl.click == ClickMode::Off       ? "CLICK OFF"
                    : ctl.click == ClickMode::RecOnly ? "CLICK REC"
                                                      : "CLICK ON");
            } else {
                ctl.tapHeld = true;
                engine.tapTempo(clock());
            }
            return false;
        }
        if (b == Button::QUANTIZE) {
            if (e.pressed) {
                ctl.quantHeld = true;
                ctl.quantStripTouched = false;
            } else if (ctl.quantHeld) {
                ctl.quantHeld = false;
                if (!ctl.quantStripTouched) {  // un toque alterna; mantener + strip solo elige el grid
                    ctl.quantOn = !ctl.quantOn;
                    engine.setQuantize(ctl.quantOn, ctl.qGrid);
                    say(ctl.quantOn ? std::string("QUANTIZE ") + mk2playui::gridName(ctl.qGrid)
                                    : std::string("QUANTIZE OFF"));
                }
            }
            quantHeld = ctl.quantHeld;
            return false;
        }
        if (b == Button::NOTE_REPEAT) {
            if (e.pressed) {
                if (sh) {
                    ctl.repeatLatch = !ctl.repeatLatch;
                    say(ctl.repeatLatch ? "REPEAT HOLD" : "REPEAT FREE");
                } else {
                    ctl.repeatHeld = true;
                }
                applyRepeat();
            } else if (ctl.repeatHeld) {
                ctl.repeatHeld = false;
                applyRepeat();
            }
            repeatHeld = ctl.repeatHeld;
            return false;
        }
        if (b == Button::JOG_PRESS) {  // pulsar el jog actua AL SOLTAR, y solo si no se giro mientras estaba pulsado
            if (e.pressed || !ctl.jogHeld) return false;
            ctl.jogHeld = false;
            if (ctl.jogTurned) return false;
            if (ctl.mode == Mode::Browse && !ctl.modeHeld) {
                if (ctl.jogShift) brTogglePreviewLocked();
                else brPressLocked();
            } else if (ctl.jogShift) {
                defaultAt(ctl.focus[static_cast<size_t>(ctl.mode)]);
            } else {
                enterFocus();
            }
            return false;
        }
        if (!e.pressed) return false;
        switch (b) {
            case Button::PLAY:
                if (seLiveHereLocked()) seLiveToggleLocked();  // SAMPLE + LIVE: PLAY lanza / para la preescucha, no el transporte
                else doPlay();
                break;
            case Button::PLAY_START:
                ctl.userStopped = false;
                ctl.viewFollow = true;
                engine.playFromStart();
                break;
            case Button::STOP:
                if (ctl.mode == Mode::RecIn && !ctl.modeHeld &&
                    (rec.state() == RecState::Armed || rec.state() == RecState::Recording)) {
                    recCancelLocked();  // STOP en REC IN = cancelar la toma sin guardar
                    say("REC CANCELLED");
                } else if (seLiveHereLocked() && seLivePlayingLocked()) {
                    seLiveStopLocked();  // SAMPLE + LIVE sonando: STOP corta la preescucha (el transporte no se toca)
                    say("LIVE STOP");
                } else {
                    doStop();
                }
                break;
            case Button::RECORD:
                if (ctl.mode == Mode::RecIn && !ctl.modeHeld) recPressLocked();  // REC IN: samplear
                else doRecord();
                break;
            case Button::OVERDUB:
                if (!running) {
                    say("PLAY FIRST");
                } else {  // armar en marcha entra al instante en grabacion (sin cuenta previa)
                    ctl.armed = !(st.transport == Transport::Recording);
                    ctl.overdubMode = ctl.armed;
                    engine.setRecordArmed(ctl.armed);
                    say(ctl.armed ? "OVERDUB" : "OVERDUB OFF");
                }
                break;
            case Button::UNDO:
                if (ctl.mode == Mode::Song && !ctl.modeHeld) {  // SONG: deshace / rehace las ediciones de la cancion
                    if (sh) songRedoLocked();
                    else songUndoLocked();
                } else if (!sh && seLiveHereLocked() && seLiveUndoLocked()) {  // SAMPLE + LIVE: quita el ultimo marcador
                } else if (sh) {
                    doRedo();
                } else {
                    doUndo();
                }
                break;
            case Button::PLUS:
            case Button::MINUS:  // +-1 paso sobre el campo con foco (Loop solo parado: lo comprueba el campo)
                if (ctl.mode == Mode::Song && !ctl.modeHeld) songRepsDeltaLocked(b == Button::PLUS ? 1 : -1);  // SONG: repeticiones del paso del cursor
                else if (ctl.mode == Mode::Browse && !ctl.modeHeld) brSetRootLocked(br.rootIdx + (b == Button::PLUS ? 1 : -1));
                else adjustFocus(b == Button::PLUS ? 1 : -1, sh ? Gran::Fine : Gran::Normal);
                break;
            case Button::NUDGE_LEFT:
                if (ctl.mode == Mode::Browse && !ctl.modeHeld) brUpLocked();
                else if (ctl.mode == Mode::StepSeq && !ctl.modeHeld && !sh) stepPageDeltaLocked(-1);  // STEP: pagina; SHIFT = foco
                else if (ctl.mode == Mode::Fx && !ctl.modeHeld && sh && fxPagesHereLocked() > 1) fxPageDeltaLocked(-1);  // M8: SHIFT + < >
                else if (ctl.mode == Mode::Mixer && !ctl.modeHeld && sh && eqFocusLocked()) eqBandDeltaLocked(-1);  // SHIFT + < > en un campo del EQ: banda
                else moveFocus(-1);
                break;
            case Button::NUDGE_RIGHT:
                if (ctl.mode == Mode::Browse && !ctl.modeHeld) brEnterLocked();
                else if (ctl.mode == Mode::StepSeq && !ctl.modeHeld && !sh) stepPageDeltaLocked(1);
                else if (ctl.mode == Mode::Fx && !ctl.modeHeld && sh && fxPagesHereLocked() > 1) fxPageDeltaLocked(1);
                else if (ctl.mode == Mode::Mixer && !ctl.modeHeld && sh && eqFocusLocked()) eqBandDeltaLocked(1);
                else moveFocus(1);
                break;
            case Button::MAIN:
                if (sh) askSaveLocked();  // SHIFT + MAIN: guardar en cualquier pagina (confirmacion con el jog)
                else setModeLocked(Mode::Main);
                break;
            case Button::BROWSE:
                if (sh && ctl.mode == Mode::Browse && !ctl.modeHeld) {  // SHIFT + BROWSE en BROWSE: carpeta padre
                    if (br.stack.size() > 1) {
                        brUpLocked();
                        say("UP");
                    } else {
                        say("ROOT");
                    }
                } else if (sh) {
                    askSaveLocked();  // SHIFT + BROWSE en otra pagina: guardar (pide confirmacion con el jog)
                } else {
                    setModeLocked(Mode::Browse);
                }
                break;
            case Button::PROGRAM_SELECT:
                if (ctl.mode == Mode::StepSeq && !ctl.modeHeld) {  // STEP: adopta el pad seleccionado como pad en edicion
                    ctl.stepSlot = ctl.selectedSlot;
                    ctl.focus[static_cast<size_t>(Mode::StepSeq)] = fieldIndex(Mode::StepSeq, "stepPad");
                    say("STEP PAD " + slotLabel(ctl.stepSlot));
                } else {
                    setModeLocked(Mode::Program);
                }
                break;
            case Button::PAD_MUTE:
                setModeLocked(ctl.mode == Mode::PadMute ? (ctl.prevMode == Mode::PadMute ? Mode::Main : ctl.prevMode)
                                                        : Mode::PadMute);
                break;
            case Button::TRACK_SELECT: say("M5"); break;
            case Button::SAMPLE_SELECT: say("M3"); break;
            case Button::ZOOM:  // pagina SAMPLE con el foco en Zoom (PLUS / MINUS o el jog lo cambian)
                setModeLocked(Mode::SampleEdit);
                ctl.focus[static_cast<size_t>(Mode::SampleEdit)] = fieldIndex(Mode::SampleEdit, "zoom");
                break;
            case Button::SAMPLE_START:
            case Button::SAMPLE_END:
                setModeLocked(Mode::SampleEdit);
                ctl.focus[static_cast<size_t>(Mode::SampleEdit)] =
                    fieldIndex(Mode::SampleEdit, b == Button::SAMPLE_START ? "start" : "end");
                break;
            case Button::LEVEL_16:
                if (sh) {  // SHIFT + 16 LEVELS recorre el tipo: VEL -> TUNE -> FILTER -> DECAY
                    setLevels16Type(static_cast<Levels16Type>((static_cast<int>(ctl.lv16) + 1) % 4));
                } else {
                    toggleLevels16();
                }
                break;
            case Button::LOCATE:
                engine.locate(0);
                say("LOCATE");
                break;
            case Button::SEEK_BACK: seek(-1, st); break;
            case Button::SEEK_FWD: seek(1, st); break;
            case Button::TOUCH_STRIP_BTN: {
                // AUTO -> TUNE -> VOL -> FILTER -> PITCH -> FX -> THROW -> AUTO (FOCUS ya no esta en el ciclo)
                static const StripMode kOrder[7] = {StripMode::Auto,  StripMode::Tune, StripMode::Vol,  StripMode::Filter,
                                                    StripMode::Pitch, StripMode::Fx,   StripMode::Throw};
                static const char* const kNames[7] = {"AUTO", "TUNE", "VOL", "FILTER", "PITCH", "FX", "THROW"};
                releaseBend();
                stripReleaseLocked();
                ctl.stripLearnTouch = false;
                ctl.autoRefValid = false;
                int ci = -1;
                for (int k = 0; k < 7; ++k)
                    if (kOrder[k] == ctl.strip) ci = k;
                ctl.strip = kOrder[(ci + 1) % 7];  // FOCUS (fuera del ciclo) pasa a AUTO
                ctl.lastCutMsg.clear();
                if (ctl.strip == StripMode::Fx)
                    say(tgValid(ctl.stripTarget) ? "STRIP: FX " + tgText(ctl.stripTarget) : std::string("STRIP: SHIFT+TOUCH = ASIGNAR"));
                else if (ctl.strip == StripMode::Throw)
                    say(std::string("STRIP: THROW ") + static_cast<char>('A' + std::min(std::max(ctl.throwAux, 0), kAux - 1)));
                else
                    say(std::string("STRIP: ") + kNames[(ci + 1) % 7]);
                break;
            }
            case Button::BANK_AE:
            case Button::BANK_BF:
            case Button::BANK_CG:
            case Button::BANK_DH: {
                const int idx = b == Button::BANK_AE ? 0 : b == Button::BANK_BF ? 1 : b == Button::BANK_CG ? 2 : 3;
                if (ctl.mode == Mode::BeatFx) {  // M7.2: en BEAT FX los botones de banco cambian la PAGINA de efectos, no el banco
                    if (idx < 2) {
                        bfSetPageLocked(idx + 1);
                        say(idx == 0 ? "PAGE 1" : "PAGE 2");
                    } else {  // C y D: paginas todavia vacias
                        ctl.bfEmptyBtn = idx;
                        ctl.bfEmptyUntil = clock() + 500 * kMs;
                        say("PAGE EMPTY");
                    }
                    break;
                }
                setBankLocked(idx + (sh ? 4 : 0));
                break;
            }
            case Button::FULL_LEVEL:
                fullLevel = !fullLevel.load();
                break;
            default:
                break;
        }
        return false;
    }

    void onEvent(const Event& e) {
        std::lock_guard<std::mutex> lk(ctlMu);
        lastInputNs.store(clock());
        inputSeq.fetch_add(1);
        introSkip.store(true);                // una entrada salta la animacion de arranque (y se procesa con normalidad)
        if (saverOn.exchange(false)) return;  // reposo: la primera entrada solo despierta (no dispara pad ni accion)
        QItem it;
        it.e = e;
        if (handle(e, it)) enqueue(std::move(it));
    }

    // ---- Controlador ----
    bool attach(MidiTransport& t, bool startUiThread) {
        {
            std::lock_guard<std::mutex> lk(uiMu);
            if (dev || !t.isOpen()) return false;
            {
                std::lock_guard<std::mutex> ql(qMu);
                queue.clear();
            }
            for (auto& a : padSlot) a = -1;
            for (auto& h : btnHeld) h.store(false);
            shift = false;
            quantHeld = false;
            repeatHeld = false;
            int splashPalette = 0;
            {
                std::lock_guard<std::mutex> cl(ctlMu);
                ctl.tapHeld = ctl.quantHeld = ctl.repeatHeld = false;
                ctl.modeHeld = ctl.copyHeld = ctl.tuneHeld = ctl.eraseHeld = false;
                ctl.copyA = -1;
                ctl.lastPressure.fill(-1);
                splashPalette = ctl.palette;
                engine.sampler().setMasterGainDb(static_cast<float>(ctl.volDb));
            }
            rt = UiRt{};
            transport = &t;
            dev = std::make_unique<Device>(t);
            dev->onEvent([this](const Event& e) { onEvent(e); });
            dev->allPadsOff();
            dev->allLedsOff();
            lcdc::drawIntro(fb, splashPalette, 0);
            sendFrame();

            const std::int64_t now = clock();
            rt.lastPadSend = now - 100 * kMs;
            rt.lastClipped = engine.sampler().clippedBlocks();
            rt.lastLoop = now;
            rt.lastGc = now;
            rt.lastDraw = now - 10 * kSec;
            rt.splashEnd = now + kIntroMs * kMs;
            rt.introOn = true;
            rt.introStart = now;
            introSkip = false;
            saverOn = false;
            lastInputNs = now;
            connected = true;
        }
        if (startUiThread) {
            uiRun = true;
            uiThread = std::thread([this] { uiLoop(); });
        }
        return true;
    }

    void detach(bool deviceGone) {
        uiRun = false;
        qCv.notify_all();
        if (uiThread.joinable()) uiThread.join();
        std::lock_guard<std::mutex> lk(uiMu);
        if (!dev) return;
        dev->onEvent(nullptr);
        {  // soltar lo que quedara mantenido para no dejar repeat/erase/notas colgados
            std::lock_guard<std::mutex> cl(ctlMu);
            for (auto& a : padSlot) {
                const int slot = a.exchange(-1);
                if (slot >= 0) engine.padUp(slot, clock());
            }
            trimReleaseLocked();
            engine.setErase(false);
            releaseBend();
            ctl.stripTouch = false;
            ctl.stripLearnTouch = false;
            stripReleaseLocked();
            bfLeaveLocked();
            if (ctl.repeatHeld) {
                ctl.repeatHeld = false;
                applyRepeat();
            }
            ctl.tapHeld = ctl.quantHeld = false;
            ctl.modeHeld = ctl.copyHeld = ctl.tuneHeld = ctl.eraseHeld = false;
            ctl.copyA = -1;
            shift = false;
            quantHeld = false;
            repeatHeld = false;
        }
        // Con el dispositivo ausente o el transporte cerrado/muerto no se intenta la limpieza visual
        // (cada envío fallaría o se reintentaría).
        const bool skipCleanup = deviceGone || !transport || !transport->isOpen();
        if (!skipCleanup) {
            dev->allPadsOff();
            dev->allLedsOff();
            fb.clear({0, 0, 0});
            dev->showFrame(fb);
        }
        dev.reset();  // quita el receptor del transporte
        transport = nullptr;
        connected = false;
    }

    void silence() {
        engine.stop();
        engine.allNotesOff();
    }

    // ---- Hilo de UI ----
    void uiLoop() {
        while (uiRun) {
            std::deque<QItem> batch;
            {
                std::unique_lock<std::mutex> lk(qMu);
                qCv.wait_for(lk, std::chrono::milliseconds(8), [this] { return !queue.empty() || !uiRun; });
                batch.swap(queue);
            }
            uiStep(batch);
        }
    }

    void pump() {
        std::deque<QItem> batch;
        {
            std::lock_guard<std::mutex> lk(qMu);
            batch.swap(queue);
        }
        uiStep(batch);
    }

    void sendFrame() {
        if (!dev) return;
        dev->showFrame(fb);
        const LcdFrameStats st = dev->lastFrameStats();
        if (st.skipped > 0 && !rt.skippedWarned) {
            rt.skippedWarned = true;
            warn(std::to_string(st.skipped) + " trozo(s) del LCD omitidos por superar " +
                 std::to_string(kLcdMaxSysexSafe) + " B de SysEx");
        }
    }

    void setLed(Button b, int v) {
        int& cur = rt.ledShown[static_cast<size_t>(b)];
        if (cur == v) return;
        if (dev) dev->setButtonLed(b, static_cast<std::uint8_t>(v));
        cur = v;
    }

    void showMsg(const std::string& m, std::int64_t now, int ms = kMsgMs) {
        rt.tempMsg = m;
        rt.msgUntil = now + ms * kMs;
    }

    // Datos del LCD de MIXER (16 faders del banco visible) y de FX (ctlMu).
    void fillMixerLcdLocked(PageSnap& ps) {
        const int bk = bank.load();
        lcdc::Model& m = ps.sm;
        auto pct = [](float v) { return static_cast<std::uint8_t>(std::min(std::max(std::lround(v * 100.0f), 0L), 100L)); };
        for (int i = 0; i < 16; ++i) {
            const auto k = static_cast<size_t>(i);
            const auto slot = static_cast<size_t>(bk * kPadsPerBank + i);
            const PadParams& p = padParams[slot];
            m.mxVol[k] = static_cast<std::uint8_t>(std::min(std::max(std::lround((p.gainDb + 60.0f) / 66.0f * 100.0f), 0L), 100L));
            m.mxPan[k] = static_cast<std::int8_t>(std::min(std::max(std::lround(p.pan * 100.0f), -100L), 100L));
            for (int a = 0; a < kAux; ++a) m.mxSnd[k][static_cast<size_t>(a)] = pct(p.send[a]);
            m.mxFlag[k] = static_cast<std::uint8_t>((ctl.muted[slot] ? 1 : 0) | (ctl.solo[slot] ? 2 : 0));
        }
        m.mxSel = ctl.selectedSlot / kPadsPerBank == bk ? ctl.selectedSlot % kPadsPerBank : -1;
        const PadParams& sp = padParams[static_cast<size_t>(ctl.selectedSlot)];
        {  // EQ parametrico: curva (1 px por dB, 156 columnas log 20 Hz..20 kHz), nodos y texto de la banda seleccionada
            constexpr int kCols = lcdc::Model::kEqCols;
            const double lr = std::log(static_cast<double>(kEqMaxHz) / static_cast<double>(kEqMinHz));
            for (int i = 0; i < kCols; ++i) {
                const double hz = static_cast<double>(kEqMinHz) * std::exp(lr * i / (kCols - 1));
                const double db = eqResponseDb(sp.eq, hz, 48000.0);
                m.mxEqCurve[static_cast<size_t>(i)] = static_cast<std::int8_t>(std::lround(std::min(18.0, std::max(-18.0, db))));
            }
            m.mxEqBand = eqBandLocked();
            for (int b = 0; b < kEqBands; ++b) {
                const EqBand& e = sp.eq.band[b];
                const auto k = static_cast<size_t>(b);
                m.mxEqX[k] = static_cast<std::int16_t>(std::lround(std::log(static_cast<double>(e.freq) / static_cast<double>(kEqMinHz)) / lr * (kCols - 1)));
                m.mxEqY[k] = static_cast<std::int16_t>(eqTypeHasGain(e.type) ? std::lround(e.gainDb) : 0L);
                m.mxEqOn[k] = sp.eq.on && e.on ? 1 : 0;
            }
            const EqBand& sb = sp.eq.band[m.mxEqBand];
            // "B2 BELL 400 +3.5 Q1.0" ("B2-" = banda apagada; "BYP " delante y sin Q = EQ del canal en bypass); cabe en 156 px
            std::string info = sp.eq.on ? std::string() : std::string("BYP ");
            info += "B" + std::to_string(m.mxEqBand + 1) + (sb.on ? " " : "-") + eqTypeShort(sb.type) + " " + eqHzText(sb.freq);
            if (eqTypeHasGain(sb.type)) info += " " + eqDbText(sb.gainDb);
            if (sp.eq.on) info += " Q" + fmt("%.1f", static_cast<double>(sb.q));
            m.mxEqInfo = info;
        }
        m.titleLeft = std::string("MIXER ") + static_cast<char>('A' + bk);
        m.titleRight = slotLabel(ctl.selectedSlot) + " " + nameAt(ctl.selectedSlot);
    }
    void fillFxLcdLocked(PageSnap& ps) {
        const int chain = fxChainLocked();
        const int sl = fxSlotLocked();
        const FxParams& fp = ctl.mx.fxc[chain][sl];
        lcdc::Model& m = ps.sm;
        const int cnt = fxParamCount(fp.type);
        const int base = (fxPageLocked(chain, sl) - 1) * kFxPageParams;  // M8: los 4 parametros de la pagina activa
        for (int i = 0; i < kFxPageParams; ++i)
            m.fxBar[static_cast<size_t>(i)] =
                fp.type == FxType::Off || base + i >= cnt
                    ? 0
                    : static_cast<std::uint8_t>(
                          std::min(std::max(std::lround(fp.p[fxParamAt(fp.type, base + i)] * 100.0f), 0L), 100L));
        m.fxGeqN = 0;
        m.fxGr = -1;
        m.fxGrTxt.clear();
        if (isGeqType(fp.type)) {
            const int nb = fxGeqBands(fp.type);
            m.fxGeqN = nb;
            m.fxGeqSel = geqBandLocked(fp.type);
            m.fxGeqBar.fill(50);
            for (int i = 0; i < nb; ++i)
                m.fxGeqBar[static_cast<size_t>(i)] = static_cast<std::uint8_t>(std::min(std::max(std::lround(fp.p[i] * 100.0f), 0L), 100L));
            m.fxGeqOut = static_cast<std::uint8_t>(std::min(std::max(std::lround(fp.p[nb] * 100.0f), 0L), 100L));
        } else if (fp.type == FxType::Limit || fp.type == FxType::Comp) {
            const float gr = std::max(engine.fxGr(chain, sl), 0.0f);
            m.fxGr = static_cast<int>(std::min(std::max(std::lround(gr / 24.0f * 100.0f), 0L), 100L));
            m.fxGrTxt = fmt("-%.1fdB", static_cast<double>(std::min(gr, 99.9f)));
        }
        m.fxChain.clear();
        for (int i = 0; i < chainSlots(chain); ++i) {
            const FxType t = ctl.mx.fxc[chain][i].type;
            m.fxChain.push_back(t == FxType::Off ? std::string("-") : std::string(fxTypeName(t)));
        }
        m.fxAct = sl;
        m.fxUsed = engine.fxUsed();
        m.fxMax = kFxPool;
        m.titleLeft.clear();
        m.titleRight.clear();
    }

    void snapshotPage(PageSnap& ps) {
        std::lock_guard<std::mutex> lk(ctlMu);
        rampTickLocked(clock());
        ps.view = view();
        ps.selectedSlot = ctl.selectedSlot;
        ps.levelsSlot = ctl.levelsSlot;
        ps.palette = ctl.palette;
        ps.strip = ctl.strip;
        ps.levels16 = ctl.levels16;
        ps.lv16 = ctl.lv16;
        ps.scaleLen = scaleLength(ctl.scale);
        ps.tuneHeld = ctl.tuneHeld;
        ps.overdub = ctl.overdubMode;
        ps.copyHeld = ctl.copyHeld;
        ps.about = ctl.aboutOpen;
        ps.recThreshDb = ctl.rp.threshDb;
        ps.recDevIdx = std::min(std::max(ctl.rp.devIdx, 0), static_cast<int>(recDevListLocked().size()) - 1);
        ps.muted = ctl.muted;
        ps.solo = ctl.solo;
        ps.anySolo = anySoloLocked();
        if (ctl.mode == Mode::Mixer) fillMixerLcdLocked(ps);
        if (ctl.mode == Mode::Fx) fillFxLcdLocked(ps);
        if (ctl.strip == StripMode::Fx && tgValid(ctl.stripTarget)) {
            ps.stripFxValid = true;
            ps.stripFxNorm = tgToNorm(ctl.stripTarget);
        } else if (ctl.strip == StripMode::Auto && ctl.mode == Mode::Mixer) {  // AUTO: LEDs = nivel actual del canal
            ps.stripFxValid = true;
            ps.stripFxNorm = std::min(std::max((padParams[static_cast<size_t>(ctl.selectedSlot)].gainDb + 60.0) / 66.0, 0.0), 1.0);
        } else if (ctl.strip == StripMode::Auto && ctl.mode == Mode::Fx && fxGeqActiveLocked()) {
            ps.stripFxValid = true;  // M8: GEQ = ganancia de la banda seleccionada
            ps.stripFxNorm = ctl.mx.fxc[fxChainLocked()][fxSlotLocked()].p[geqBandLocked(ctl.mx.fxc[fxChainLocked()][fxSlotLocked()].type)];
        } else if (ctl.strip == StripMode::Auto && ctl.mode == Mode::Fx &&
                   ctl.mx.fxc[fxChainLocked()][fxSlotLocked()].type != FxType::Off) {
            ps.stripFxValid = true;
            ps.stripFxNorm = ctl.mx.fxc[fxChainLocked()][fxSlotLocked()].mix;
        }
        if (ctl.mode == Mode::BeatFx) {
            const BeatFxId a = engine.beatFxLast();
            ps.bfActive = a == BeatFxId::Off ? -1 : static_cast<int>(a);
            ps.bfActMask = engine.beatFxActiveMask();
            ps.bfPendMask = engine.beatFxPendingMask();
            ps.bfPending = bfPendingIdLocked(ps.bfPendMask);
            ps.bfPage = bfShownPageLocked();
            ps.bfPageActive = ctl.bfPageSel;
            ps.bfEmptyBtn = clock() < ctl.bfEmptyUntil ? ctl.bfEmptyBtn : -1;
            {
                std::string ch;
                for (int id : beatFxChainIds(ps.bfActMask | ps.bfPendMask)) {
                    if (!ch.empty()) ch += ">";
                    ch += lcdc::detail::beatFxChainLabel(id);
                }
                ps.bfChain = ch;
            }
            ps.blink = (clock() / (125 * kMs)) % 2 == 0;
        }
        for (size_t i = 0; i < ps.noteOn.size(); ++i) ps.noteOn[i] = padParams[i].mode == PadParams::NoteOn;
        ps.selParams = padParams[static_cast<size_t>(ctl.selectedSlot)];
        {
            const StretchState st = stretchInfoLocked(ctl.selectedSlot).state;
            ps.selStretchSecs = st == StretchState::Tape || st == StretchState::Ready
                                    ? stretchTargetSeconds(ps.selParams.stretchBars, currentBpm(clock()))
                                    : 0.0;
        }
        if (ctl.confirm.kind != 0) {
            if (clock() > ctl.confirm.until) ctl.confirm = ConfirmState();
            else ps.confirm = ctl.confirm.text;
        }
        if (ctl.mode == Mode::Browse) buildBrowseLcd(ps.bl);
        if (ctl.mode == Mode::SeqEdit || ctl.mode == Mode::StepSeq || ctl.mode == Mode::NextSeq || ctl.mode == Mode::Song)
            fillSeqPageLocked(ps);
        if (ctl.mode == Mode::SampleEdit) {
            seSyncLocked();
            ps.se.valid = se.smp != nullptr;
            ps.se.smp = se.smp;
            ps.se.playhead = seLivePlayheadLocked();  // antes de la vista: la vista sigue al cabezal
            seView(ps.se.vs, ps.se.vl);
            ps.se.start = se.start;
            ps.se.end = se.end;
            ps.se.cursor = se.cursor;
            ps.se.slices = se.slices;
            ps.se.sel = se.sel;
            ps.se.live = se.chop == SeChop::Live;
            ps.se.trim = se.chop == SeChop::Trim;
            ps.se.slot = se.slot;
            ps.se.nb.clear();
            ps.se.cutPads = 0;
            if (ps.se.trim) {
                for (const SeNb& n : seNeighborsLocked()) ps.se.nb.emplace_back(n.slot, n.a);
                const int base = bank.load() * kPadsPerBank;
                for (int p = 0; p < kPadsPerBank; ++p) {
                    const auto smp = sampleAt(base + p);
                    if (smp && slotIsCutLocked(base + p, *smp)) ps.se.cutPads |= static_cast<std::uint16_t>(1u << p);
                }
            }
            ps.se.slicePad = ps.se.live ? se.slicePad : std::vector<int>();
            ps.se.hue = se.slot >= 0 ? hueAt(se.slot) : Rgb{};
        }
    }

    Rgb padColor(const PageSnap& ps, int bk, int p, bool has, Rgb hue, bool lvHas, Rgb lvHue) const {
        if (ps.view.modeMenu) {  // mapa de modos
            Mode m;
            if (!lcdc::modeFromPad(p, m)) return Rgb{};
            return m == ps.view.mode ? mkRgb(127, 127, 127) : mkRgb(0, 28, 70);
        }
        const PadVis& v = rt.vis[static_cast<size_t>(p)];
        if (ps.view.mode == Mode::BeatFx) {  // un color por familia; activo al maximo, pendiente parpadeando, el resto tenue
            static const Rgb fam[12] = {mkRgb(127, 127, 127), mkRgb(127, 20, 0), mkRgb(0, 90, 127), mkRgb(127, 100, 0),
                                       mkRgb(100, 0, 127), mkRgb(0, 127, 40), mkRgb(0, 110, 110), mkRgb(127, 0, 60),
                                       mkRgb(90, 127, 0), mkRgb(20, 60, 127), mkRgb(127, 60, 100),
                                       mkRgb(0, 127, 100)};  // 8 = LOOP, 9 = MOD, 10 = BUILD, 11 = PITCH (pagina 2)
            const bool p2 = ps.bfPage == 2;
            if (p2 && !beatFxPad2Used(p)) return Rgb{};
            const Rgb base = fam[std::min(std::max(p2 ? beatFxFamily2(p) : beatFxFamily(p), 0), 11)];
            const int id = p2 ? (p == 0 ? 0 : 15 + p) : p;  // id de efecto del pad (0 = OFF: nunca "activo")
            if (id > 0 && (ps.bfActMask >> id & 1u)) return base;  // todos los activos al maximo
            if (id > 0 && (ps.bfPendMask >> id & 1u)) return ps.blink ? base : scaled(base, 0.12f);
            return scaled(base, p == 0 ? 0.10f : 0.20f);
        }
        if (ps.view.mode == Mode::Song) {  // SONG: con eventos tenue (un color fijo por numero), el del cursor brillante, el que suena parpadea
            const Rgb sqc = hueColor(p, 16);
            const bool used = ps.sm.sgUsed[static_cast<size_t>(p)];
            if (p == ps.sm.sgPlaySeq) return ps.blink ? sqc : scaled(sqc, 0.15f);
            if (p == ps.sm.sgCurSeq) return sqc;
            return used ? scaled(sqc, 0.22f) : Rgb{};
        }
        if (ps.view.mode == Mode::StepSeq) {  // pasos del pad en edicion (su familia de color; acento mas brillante) y cabezal
            if (p == ps.sm.sqHead) return mkRgb(127, 127, 127);
            const std::uint8_t k = ps.sm.stSteps[static_cast<size_t>(p)];
            return k == 2 ? ps.stepHue : (k == 1 ? scaled(ps.stepHue, 0.4f) : Rgb{});
        }
        if (ps.view.mode == Mode::NextSeq) {  // actual brillante, en cola parpadeando, con eventos tenues, vacias apagadas
            if (p == ps.sm.nsCur) return mkRgb(0, 127, 40);
            if (p == ps.sm.nsNext) return ps.blink ? mkRgb(127, 90, 0) : Rgb{};
            return ps.sm.nsUsed[static_cast<size_t>(p)] ? mkRgb(0, 24, 8) : Rgb{};
        }
        if (ps.view.mode == Mode::SampleEdit && ps.se.live) {
            // LIVE: el pad con marcador en el color del sample (la region que suena ahora, o la seleccionada con la
            // preescucha parada, mas brillante); los pads libres, muy tenues
            const Rgb liveHue = ps.se.hue.r + ps.se.hue.g + ps.se.hue.b > 0 ? ps.se.hue : hueColor(0, 16);
            int idx = -1;
            for (size_t i = 0; i < ps.se.slicePad.size(); ++i)
                if (ps.se.slicePad[i] == p) idx = static_cast<int>(i);
            if (idx < 0) return scaled(liveHue, 0.05f);
            bool bright = false;
            if (ps.se.playhead >= 0) {
                const std::int64_t a = ps.se.slices[static_cast<size_t>(idx)];
                const std::int64_t b = static_cast<size_t>(idx) + 1 < ps.se.slices.size() ? ps.se.slices[static_cast<size_t>(idx) + 1] : ps.se.end;
                bright = ps.se.playhead >= a && ps.se.playhead < b;
            } else {
                bright = idx == ps.se.sel;
            }
            return bright ? liveHue : scaled(liveHue, 0.35f);
        }
        if (ps.view.mode == Mode::SampleEdit && ps.se.trim) {  // TRIM: los pads que son cortes; el seleccionado mas brillante
            if (bk * kPadsPerBank + p == ps.se.slot) return mkRgb(127, 127, 127);
            return (ps.se.cutPads >> p & 1u) ? scaled(hueColor(p, 16), 0.4f) : Rgb{};
        }
        if (ps.view.mode == Mode::SampleEdit) {  // pad k = slice k: encendido si existe, el seleccionado mas brillante
            if (p >= static_cast<int>(ps.se.slices.size())) return Rgb{};
            return p == ps.se.sel ? mkRgb(127, 127, 127) : scaled(hueColor(p, 16), 0.4f);
        }
        if (ps.levels16) {  // degradado del tipo: VEL brillo del pad, TUNE arcoiris, FILTER cian, DECAY ambar
            if (!lvHas) return Rgb{};
            const float t = static_cast<float>(p + 1) / 16.0f;
            const float ramp = 0.12f + 0.88f * t;
            Rgb base = lvHue;
            switch (ps.lv16) {
                case Levels16Type::Vel: break;
                case Levels16Type::Tune: base = hueColor(p, 16); break;
                case Levels16Type::Filter: base = mkRgb(0, 100, 127); break;
                case Levels16Type::Decay: base = mkRgb(127, 70, 0); break;
            }
            // TUNE: los grados que caen sobre la tonica (0, n, 2n...) en blanco; el resto, arcoiris atenuado
            if (ps.lv16 == Levels16Type::Tune && p % ps.scaleLen == 0) return v.flash ? mkRgb(127, 127, 127) : mkRgb(110, 110, 110);
            if (v.flash) return base;
            if (ps.lv16 == Levels16Type::Tune) return scaled(base, 0.45f);
            return scaled(base, ramp);
        }
        if (!has) return Rgb{};
        if (ps.muted[static_cast<size_t>(bk * 16 + p)]) return scaled(hue, 0.04f);
        if (v.flash) return scaled(hue, 0.35f + 0.65f * static_cast<float>(v.vel) / 127.0f);
        if (ps.view.mode == Mode::Mixer && ps.anySolo)  // MIXER: los pads no soleados, atenuados (el mute del usuario manda)
            return scaled(hue, ps.solo[static_cast<size_t>(bk * 16 + p)] ? 0.6f : 0.08f);
        return scaled(hue, ps.view.mode == Mode::PadMute ? 0.6f : 0.25f);
    }

    void uiStep(std::deque<QItem>& batch) {
        controlTick();  // M8: prueba de estres y CPU HIGH (antes de uiMu: ctlMu va antes que uiMu)
        std::lock_guard<std::mutex> lk(uiMu);
        Sampler& sampler = engine.sampler();
        const std::int64_t now = clock();
        const double dt = static_cast<double>(now - rt.lastLoop) * 1e-9;
        rt.lastLoop = now;
        auto& vis = rt.vis;

        // Fin del arranque: por tiempo o porque llego una entrada (la animacion se salta).
        if (rt.introOn && (introSkip.exchange(false) || now >= rt.introStart + kIntroMs * kMs)) {
            rt.introOn = false;
            rt.splashEnd = now;
            rt.haveDrawn = false;
            rt.lastDraw = now - 10 * kSec;
        }

        if (!rt.helpShown && now >= rt.splashEnd) {
            rt.helpShown = true;
            showMsg("MODE+PAD = PAGINA", now, 2000);
        }
        const int curBank = bank.load();
        PageSnap ps;
        snapshotPage(ps);
        for (const QItem& it : batch) {
            const Event& e = it.e;
            if (!it.msg.empty()) {
                showMsg(it.msg, now);
                continue;
            }
            if (e.kind != EventKind::Pad || it.slot < 0 || it.slot >= kSlots) continue;
            const int bk = it.slot / kPadsPerBank;
            const auto p = static_cast<size_t>(e.pad);
            const bool visible = ps.levels16 || bk == curBank;
            if (e.pressed) {
                if (opt.verbose) {
                    char b[64];
                    std::snprintf(b, sizeof(b), "PAD %c%-2d vel %3d%s", 'A' + bk, it.slot % kPadsPerBank + 1, it.vel,
                                  sampleAt(it.slot) ? "" : " (vacio)");
                    log(b);
                }
                rt.lastVel = it.vel;
                if (visible && !ps.muted[static_cast<size_t>(it.slot)]) {
                    vis[p].flash = true;
                    vis[p].held = true;
                    vis[p].vel = it.vel;
                    vis[p].hitAt = now;
                }
            } else if (visible) {
                vis[p].held = false;
                if (ps.noteOn[static_cast<size_t>(it.slot)]) vis[p].flash = false;
            }
        }

        const EngineStatus est = engine.snapshotStatus();
        const bool seqRunning = est.transport == Transport::Playing || est.transport == Transport::Recording;

        // Cambio de banco -> repintar pads y avisar.
        if (curBank != rt.shownBank) {
            if (rt.shownBank >= 0) showMsg(std::string("BANK ") + static_cast<char>('A' + curBank), now);
            rt.shownBank = curBank;
            for (auto& v : vis) v = PadVis{};
            for (int p = 0; p < 16; ++p)
                rt.lastTrig[static_cast<size_t>(p)] = engine.triggerCount(curBank * 16 + p);
        }

        // Disparos de la secuencia/repeat en el banco visible -> destello.
        for (int p = 0; p < 16; ++p) {
            const auto pi = static_cast<size_t>(p);
            const std::uint32_t c = engine.triggerCount(curBank * 16 + p);
            if (c != rt.lastTrig[pi]) {
                rt.lastTrig[pi] = c;
                PadVis& v = vis[pi];
                if (!v.flash) v.vel = 110;
                v.flash = true;
                v.hitAt = now;
            }
        }

        // LEDs de botones.
        {
            static const Button bankBtn[4] = {Button::BANK_AE, Button::BANK_BF, Button::BANK_CG, Button::BANK_DH};
            // Solo el boton del banco actual se enciende: A-D blanco pleno, E-H rojo pleno (ver kBankLedLow / kBankLedHigh).
            // El probador de DIAG manda sobre esa logica: los 4 botones muestran el mismo valor (o value + i en escalera).
            const int probe = ledProbeValue.load();
            const bool stair = ledProbeStair.load();
            const int probeTgt = ledProbeTarget.load();
            const bool saver = saverOn.load();
            // Nivel tenue de los botones con funcion (1) o 0 con "LEDs de reposo" en APAGADO.
            const int dim = ledIdleDim.load() ? 1 : 0;
            // El probador de un boton suelto (DIAG) manda sobre la logica normal de ESE boton.
            auto put = [&](Button b, int v) {
                if (probe >= 0 && probeTgt >= 0 && static_cast<int>(b) == probeTgt) v = probe;
                setLed(b, v);
            };
            auto held = [&](Button b) { return btnHeld[static_cast<size_t>(b) & 127].load(); };
            // Esquema tipo consola MPC: tenue = el boton hace algo ahora; pleno = pulsado o su funcion / modo esta activo.
            auto lit = [&](Button b, bool active) { put(b, saver ? 0 : (active || held(b) ? 2 : dim)); };
            for (int i = 0; i < 4; ++i) {
                int v;
                if (probe >= 0 && probeTgt < 0) v = std::min(127, probe + (stair ? i : 0));
                else if (saver) v = i == curBank % 4 ? dim : 0;  // reposo: solo el banco actual, tenue y en blanco
                else if (ps.view.mode == Mode::BeatFx && !ps.view.modeMenu)  // M7.2: la pagina activa en blanco pleno (3); C/D parpadean un momento
                    v = i == ps.bfPageActive - 1 ? kBankLedLow : (i == ps.bfEmptyBtn && ps.blink ? kBankLedLow : 0);
                else v = i == curBank % 4 ? (curBank < 4 ? kBankLedLow : kBankLedHigh) : 0;
                put(bankBtn[i], v);
            }
            const Mode md = ps.view.mode;
            // Campo con foco de la pagina SAMPLE (ZOOM / SAMPLE START / SAMPLE END se iluminan a pleno cuando es el suyo).
            std::string smpFocus;
            if (md == Mode::SampleEdit && !ps.view.modeMenu && ps.view.focus >= 0 && ps.view.focus < static_cast<int>(ps.view.fields.size()))
                smpFocus = ps.view.fields[static_cast<size_t>(ps.view.focus)].id;
            // TAP TEMPO: destello de ~80 ms en cada tiempo mientras el transporte corre (posicion del secuenciador, 960 PPQ).
            const std::uint32_t flashTicks =
                std::min<std::uint32_t>(480, static_cast<std::uint32_t>(std::lround(est.tempo * 960.0 * 0.080 / 60.0)));
            const bool beatFlash = seqRunning && est.tickInBeat < flashTicks;
            lit(Button::SHIFT, shift.load());
            lit(Button::FULL_LEVEL, fullLevel.load());
            // SAMPLE + LIVE: PLAY pleno mientras suena la preescucha (tenue parado); el transporte no cuenta
            const bool livePlay = md == Mode::SampleEdit && !ps.view.modeMenu;
            lit(Button::PLAY, livePlay ? ps.se.playhead >= 0 : est.transport != Transport::Stopped);
            lit(Button::STOP, false);
            lit(Button::PLAY_START, false);
            int recLed = saver ? 0 : dim;  // reposo (sin armar): tenue
            if (!saver) {
                if (est.transport == Transport::Recording) recLed = 2;
                else if (est.transport == Transport::CountIn) recLed = (now / kMs / 125) % 2 == 0 ? 2 : 0;
                else if (est.recordArmed) recLed = 2;  // armado: pleno (el tenue de reposo ya vale 1)
                const RecState rs = rec.state();  // la toma de audio manda sobre el LED
                if (rs == RecState::Armed) recLed = (now / kMs / 250) % 2 == 0 ? 2 : 0;
                else if (rs == RecState::Recording) recLed = 2;
            }
            put(Button::RECORD, recLed);
            put(Button::OVERDUB, saver ? 0 : (est.transport == Transport::Recording && ps.overdub ? 2 : dim));  // REC no enciende OVERDUB
            lit(Button::ERASE, est.eraseHeld);
            // UNDO: apagado sin nada que deshacer; con algo, tenue (siempre visible aun con reposo APAGADO, como antes) y pleno al pulsar
            put(Button::UNDO, saver || !est.undoAvailable ? 0 : (held(Button::UNDO) ? 2 : 1));
            lit(Button::QUANTIZE, est.quantize);
            lit(Button::NOTE_REPEAT, est.noteRepeat);
            lit(Button::MAIN, md == Mode::Main);
            lit(Button::BROWSE, md == Mode::Browse);
            lit(Button::PROGRAM_SELECT, md == Mode::Program);
            lit(Button::PAD_MUTE, md == Mode::PadMute);
            lit(Button::LEVEL_16, ps.levels16);
            lit(Button::TUNE, ps.tuneHeld);
            lit(Button::COPY, ps.copyHeld);
            lit(Button::MODE, ps.view.modeMenu);
            lit(Button::TAP_TEMPO, beatFlash);
            lit(Button::ZOOM, smpFocus == "zoom");
            lit(Button::SAMPLE_START, smpFocus == "start");
            lit(Button::SAMPLE_END, smpFocus == "end");
            for (Button b : {Button::PLUS, Button::MINUS, Button::NUDGE_LEFT, Button::NUDGE_RIGHT, Button::LOCATE, Button::SEEK_BACK,
                             Button::SEEK_FWD})
                lit(b, false);
            // Sin funcion: apagados (y los que no tienen LED conocido, por si el probador los uso).
            for (Button b : {Button::TRACK_SELECT, Button::SAMPLE_SELECT, Button::AUTOMATION_RW, Button::TC_ON_OFF, Button::TOUCH_STRIP_BTN,
                             Button::TOUCH_STRIP_TOUCH, Button::JOG_PRESS})
                put(b, 0);
        }

        // Destellos: terminan a los ~120 ms (los pads NoteOn mantenidos siguen encendidos).
        for (int p = 0; p < 16; ++p) {
            PadVis& v = vis[static_cast<size_t>(p)];
            const bool sustained = v.held && ps.noteOn[static_cast<size_t>(curBank * 16 + p)];
            if (v.flash && !sustained && now - v.hitAt >= kFlashMs * kMs) v.flash = false;
        }
        if (now - rt.lastPadSend >= 16 * kMs) {
            std::array<Rgb, 16> cols;
            bool lvHas = false;
            Rgb lvHue;
            {
                std::lock_guard<std::mutex> sl(smpMu);
                for (int p = 0; p < 16; ++p) {
                    const size_t si = static_cast<size_t>(curBank * 16 + p);
                    cols[static_cast<size_t>(p)] = padColor(ps, curBank, p, samples[si] != nullptr, hues[si], false, Rgb{});
                }
                if (ps.levels16) {
                    lvHas = samples[static_cast<size_t>(ps.levelsSlot)] != nullptr;
                    lvHue = hues[static_cast<size_t>(ps.levelsSlot)];
                }
            }
            if (ps.levels16)
                for (int p = 0; p < 16; ++p)
                    cols[static_cast<size_t>(p)] = padColor(ps, curBank, p, false, Rgb{}, lvHas, lvHue);
            bool changed = rt.padsForce;
            for (size_t p = 0; p < 16 && !changed; ++p) changed = !sameRgb(cols[p], rt.lastPads[p]);
            if (saverOn.load())  // reposo: pads tenues (no apagados, para ver que el MK2 sigue vivo); al despertar vuelven
                for (auto& c : cols) c = scaled(c, kSaverPadDim);
            if (changed && dev) dev->setPads(cols);
            rt.lastPads = cols;
            rt.padsForce = false;
            rt.lastPadSend = now;
        }

        // LEDs del strip 57..65: afinacion o posicion reciente (en PITCH, con el centro marcado), o avance del loop.
        {
            std::array<std::uint8_t, kStripLedCount> v{};
            if (ps.stripFxValid && now >= tuneShowUntil.load()) {  // modo FX: el valor del destino
                const int led = std::min(kStripLedCount - 1, static_cast<int>(std::lround(ps.stripFxNorm * (kStripLedCount - 1))));
                v[static_cast<size_t>(led)] = 127;
            } else if (now >= tuneShowUntil.load() && now < posShowUntil.load()) {
                const int led = posLed.load();
                if (posView.load() == 2) v[4] = 40;  // centro del pitch
                for (int i = 0; i < kStripLedCount; ++i)
                    if (i == led) v[static_cast<size_t>(i)] = 127;
            } else if (now < tuneShowUntil.load()) {
                const int led = stripToLed(ps.selParams.tuneSemis);
                for (int i = 0; i < kStripLedCount; ++i)
                    v[static_cast<size_t>(i)] = i == led ? 127 : (std::abs(i - led) == 1 ? 15 : 0);
            } else if (seqRunning && est.loopTicks > 0) {
                const int led = std::min(
                    kStripLedCount - 1,
                    static_cast<int>(static_cast<std::uint64_t>(est.tick) * kStripLedCount / est.loopTicks));
                v[static_cast<size_t>(led)] = 127;
                if (led > 0) v[static_cast<size_t>(led - 1)] = 15;
            }
            if (!rt.stripShownValid || v != rt.stripShown) {
                if (dev) dev->setStripLeds(v);
                rt.stripShown = v;
                rt.stripShownValid = true;
            }
        }
        // LEDs 103..110: grid actual si quantize/repeat activos o se mantiene QUANTIZE/NOTE REPEAT.
        {
            const bool held = quantHeld.load() || repeatHeld.load();
            std::array<std::uint8_t, kGridCount> v{};
            if (held || est.quantize || est.noteRepeat) {
                const int g = held ? gridSel.load()
                                   : static_cast<int>(est.noteRepeat ? est.repeatGrid : est.quantizeGrid);
                v[static_cast<size_t>(std::min(std::max(g, 0), kGridCount - 1))] = 127;
            }
            for (size_t i = 0; i < rt.gridShown.size(); ++i)
                if (v[i] != rt.gridShown[i]) {
                    if (dev) dev->setNoteRepeatLed(static_cast<int>(i), v[i]);
                    rt.gridShown[i] = v[i];
                }
        }

        if (now - rt.lastGc >= 500 * kMs) {
            sampler.collectGarbage();
            engine.collectGarbage();
            rt.lastGc = now;
        }

        const bool audioOff = !audioOk.load();

        // Medidores con caida lenta; CLIP durante 1 s.
        const float decay = static_cast<float>(std::exp(-3.0 * dt));
        rt.meterL = std::max(sampler.peakL(), rt.meterL * decay);
        rt.meterR = std::max(sampler.peakR(), rt.meterR * decay);
        const std::uint64_t clipped = sampler.clippedBlocks();
        if (clipped != rt.lastClipped) {
            rt.lastClipped = clipped;
            rt.clipUntil = now + kSec;
        }

        // Modelo del LCD
        lcdc::Model m;
        m.palette = ps.palette;
        m.mode = ps.view.mode;
        m.modeMenu = ps.view.modeMenu;
        m.focus = ps.view.focus;
        m.fields = ps.view.fields;
        m.transport = est.transport;
        m.countInBeat = static_cast<int>(est.countInBeat);
        m.armed = est.recordArmed;
        m.bar = static_cast<int>(est.bar);
        m.beat = static_cast<int>(est.beat);
        m.progressPx = est.loopTicks > 0 ? static_cast<int>(static_cast<std::uint64_t>(est.tick) * 154 / est.loopTicks) : 0;
        m.repeat = est.noteRepeat;
        m.clip = now < rt.clipUntil;
        m.audioOff = audioOff;
        m.slotLabel = slotLabel(ps.selectedSlot);
        m.padName = nameAt(ps.selectedSlot);
        m.vel = rt.lastVel;
        m.levels16 = ps.levels16;
        m.about = ps.about;
        m.message = !ps.confirm.empty() ? ps.confirm
                    : (baking.load() ? std::string("BAKING...") : (now < rt.msgUntil ? rt.tempMsg : std::string()));
        if (m.mode == Mode::Browse) {
            m.bNoLib = ps.bl.noLib;
            m.bLoading = ps.bl.loading;
            m.bFolder = ps.bl.folder;
            m.bLines = ps.bl.lines;
            m.bSel = ps.bl.sel;
            m.bFooter = ps.bl.footer;
        }
        if (m.mode == Mode::SampleEdit && !m.modeMenu) {
            m.titleLeft = "SAMPLE " + m.slotLabel;
            m.titleRight = m.padName;
            seFillLcd(m, ps);
        } else if (m.mode == Mode::RecIn && !m.modeMenu) {
            recFillLcd(m, ps);
        } else if (m.mode == Mode::Program) {
            m.titleLeft = "PAD " + m.slotLabel;
            m.titleRight = m.padName;
        } else if (m.mode == Mode::PadMute) {
            m.titleLeft = "PAD MUTE";
            m.titleRight = std::string("BANK ") + static_cast<char>('A' + curBank);
            for (int p = 0; p < 16; ++p) {
                m.mutes[static_cast<size_t>(p)] = ps.muted[static_cast<size_t>(curBank * 16 + p)];
                m.names[static_cast<size_t>(p)] = nameAt(curBank * 16 + p);
            }
        } else if (m.mode == Mode::SeqEdit || m.mode == Mode::StepSeq || m.mode == Mode::NextSeq || m.mode == Mode::Song) {
            m.titleLeft = ps.sm.titleLeft;
            m.titleRight = ps.sm.titleRight;
            m.sqGrid = ps.sm.sqGrid;
            m.sqNames = ps.sm.sqNames;
            m.sqHead = ps.sm.sqHead;
            m.sqHeadPx = m.mode == Mode::SeqEdit ? ps.sm.sqHeadPx : -1;
            m.stSteps = ps.sm.stSteps;
            m.nsCur = ps.sm.nsCur;
            m.nsNext = ps.sm.nsNext;
            m.nsUsed = ps.sm.nsUsed;
            m.nsPx = ps.sm.nsPx;
            m.nsCurName = ps.sm.nsCurName;
            m.nsNextName = ps.sm.nsNextName;
            m.sgLines = ps.sm.sgLines;
            m.sgSel = ps.sm.sgSel;
            m.sgPlay = ps.sm.sgPlay;
            m.sgUsed = ps.sm.sgUsed;
            m.sgCurSeq = ps.sm.sgCurSeq;
            m.sgPlaySeq = ps.sm.sgPlaySeq;
        } else if (m.mode == Mode::BeatFx) {
            m.titleLeft = "BEAT FX";
            m.titleRight = ps.bfActive >= 0 ? std::string(beatFxName(static_cast<BeatFxId>(ps.bfActive))) : std::string("-");
            m.bfPage = ps.bfPage;
            m.bfActive = ps.bfActive;
            m.bfPending = ps.bfPending;
            m.bfActMask = ps.bfActMask;
            m.bfPendMask = ps.bfPendMask;
            m.bfChain = ps.bfChain;
            m.bfBlink = ps.blink;
        } else if (m.mode == Mode::Mixer || m.mode == Mode::Fx) {
            m.titleLeft = ps.sm.titleLeft;
            m.titleRight = ps.sm.titleRight;
            m.mxVol = ps.sm.mxVol;
            m.mxPan = ps.sm.mxPan;
            m.mxSnd = ps.sm.mxSnd;
            m.mxFlag = ps.sm.mxFlag;
            m.mxSel = ps.sm.mxSel;
            m.mxEqBand = ps.sm.mxEqBand;
            m.mxEqCurve = ps.sm.mxEqCurve;
            m.mxEqX = ps.sm.mxEqX;
            m.mxEqY = ps.sm.mxEqY;
            m.mxEqOn = ps.sm.mxEqOn;
            m.mxEqInfo = ps.sm.mxEqInfo;
            m.fxBar = ps.sm.fxBar;
            m.fxChain = ps.sm.fxChain;
            m.fxAct = ps.sm.fxAct;
            m.fxUsed = ps.sm.fxUsed;
            m.fxMax = ps.sm.fxMax;
        } else {
            m.titleLeft = ps.view.title;
        }
        if (m.mode == Mode::Main && !m.modeMenu) {
            const int slot = ps.selectedSlot;
            const auto smp = sampleAt(slot);
            if (slot != rt.waveSlot || smp != rt.wavePtr) {
                rt.waveSlot = slot;
                rt.wavePtr = smp;
                rt.wave.clear();
                std::vector<float> pk;
                if (peaks(slot, lcdc::kWaveBuckets, pk)) {
                    float mx = 0.0f;
                    for (float x : pk) mx = std::max(mx, x);
                    for (float x : pk)
                        rt.wave.push_back(static_cast<std::uint8_t>(mx > 0.0f ? std::lround(x / mx * 255.0f) : 0));
                }
            }
            m.wave = rt.wave;
            const std::uint32_t c = engine.triggerCount(slot);
            if (rt.selTrigSlot != slot) {
                rt.selTrigSlot = slot;
                rt.selTrig = c;
                rt.selHitAt = 0;
            } else if (c != rt.selTrig) {
                rt.selTrig = c;
                rt.selHitAt = now;
            }
            if (rt.selHitAt > 0 && smp && smp->sampleRate > 0) {
                const double frames = static_cast<double>(smp->frames());
                const double en = ps.selParams.sampleEnd > 0 ? std::min<double>(ps.selParams.sampleEnd, frames) : frames;
                const double len = std::max(1.0, en - static_cast<double>(ps.selParams.sampleStart));
                const double natural = ps.selStretchSecs > 0.0 ? ps.selStretchSecs : len / smp->sampleRate;
                const double dur = natural / std::pow(2.0, ps.selParams.tuneSemis / 12.0);
                const double el = static_cast<double>(now - rt.selHitAt) * 1e-9;
                if (el < dur) m.cursorPx = static_cast<int>(el / dur * 156.0);
            }
        }

        // Arranque: el logo aparece pixel a pixel (se salta con una entrada) y despues pasa a la pagina actual.
        if (rt.introOn && now - rt.lastDraw >= kIntroStepMs * kMs) {
            lcdc::drawIntro(fb, ps.palette, static_cast<int>((now - rt.introStart) * 1000 / (kIntroMs * kMs)));
            sendFrame();
            rt.lastDraw = clock();
        }
        // Reposo: tras 5 min sin entrada (MK2 ni tablet) el logo rebota en el LCD; la entrada lo quita (ver onEvent).
        if (!rt.introOn && !saverOn.load() && connected.load() && now - lastInputNs.load() >= kIdleMs * kMs) {
            saverOn = true;
            rt.saver = lcdc::SaverState{};
            rt.saverLast = 0;
        }
        const bool saver = saverOn.load();
        if (rt.saverWasOn && !saver) {  // despertar: repinta la pagina y los pads ya
            rt.haveDrawn = false;
            rt.lastDraw = now - 10 * kSec;
            rt.padsForce = true;
            rt.lastPadSend = now - 100 * kMs;
        }
        rt.saverWasOn = saver;
        if (saver) {
            if (now - rt.saverLast >= kSaverStepMs * kMs) {
                rt.saver.step();
                lcdc::drawSaver(fb, ps.palette, rt.saver);
                sendFrame();
                rt.saverLast = now;
            }
        } else if (now >= rt.splashEnd) {
            const std::int64_t since = now - rt.lastDraw;
            const bool changed = !rt.haveDrawn || m != rt.drawn;
            if ((changed && since >= 100 * kMs) || since >= kSec) {
                lcdc::draw(fb, m);
                sendFrame();
                rt.drawn = m;
                rt.haveDrawn = true;
                rt.lastDraw = clock();
            }
        }

        {
            std::lock_guard<std::mutex> sl(statusMu);
            cache.meterL = rt.meterL;
            cache.meterR = rt.meterR;
            cache.clip = m.clip;
            cache.message = m.message;
            cache.seqHeadPx = m.sqHeadPx;
        }
    }

    // ---- M8: xruns, prueba de estres y aviso CPU HIGH ----
    std::uint64_t xrunsNow() const {
        std::function<std::uint64_t()> fn;
        {
            std::lock_guard<std::mutex> sl(statusMu);
            fn = xrunFn;
        }
        return fn ? fn() : 0;
    }
    void stressStartLocked(int seconds) {
        if (seconds <= 0) {  // cancela (sin informe nuevo)
            if (stress.running) say("STRESS TEST CANCELLED");
            stress.running = false;
            stressOn = false;
            return;
        }
        const std::int64_t now = clock();
        StressRun s;
        s.running = true;
        s.endAt = now + static_cast<std::int64_t>(std::min(seconds, 60)) * kSec;
        s.nextHit = now;
        s.over0 = engine.overloads();
        s.guard0 = engine.guardEvents();
        s.xr0 = xrunsNow();
        s.peak = engine.cpuPeak();
        s.minCap = engine.voiceCap();
        s.hasReport = stress.hasReport;  // el informe anterior se conserva hasta que acabe esta
        s.rPeak = stress.rPeak;
        s.rOver = stress.rOver;
        s.rGuard = stress.rGuard;
        s.rXr = stress.rXr;
        s.rMinCap = stress.rMinCap;
        stress = s;
        stressOn = true;
        startWorker();  // sin biblioteca tampoco hay hilo de control: lo avanza el trabajador (o pumpUi)
        say("STRESS TEST " + std::to_string(std::min(seconds, 60)) + "s");
    }
    void stressFinishLocked() {
        StressRun& s = stress;
        s.running = false;
        s.hasReport = true;
        s.rPeak = std::max(s.peak, engine.cpuPeak());
        s.rOver = engine.overloads() - s.over0;
        s.rGuard = engine.guardEvents() - s.guard0;
        const std::uint64_t xr = xrunsNow();
        s.rXr = xr >= s.xr0 ? xr - s.xr0 : 0;
        s.rMinCap = std::min(s.minCap, engine.voiceCap());
        stressOn = false;
        const int bk = bank.load();
        for (int i = 0; i < kPadsPerBank; ++i) engine.sampler().noteOn(bk * kPadsPerBank + i, 0);  // suelta los pads en modo NOTE ON
        say("STRESS DONE");
    }
    void stressTickLocked(std::int64_t now) {
        StressRun& s = stress;
        if (!s.running) {
            stressOn = false;
            return;
        }
        s.peak = std::max(s.peak, engine.cpuPeak());
        s.minCap = std::min(s.minCap, engine.voiceCap());
        if (now >= s.endAt) {
            stressFinishLocked();
            return;
        }
        const double bpm = std::max(currentBpm(now), 30.0);
        const std::int64_t step = std::max<std::int64_t>(1, static_cast<std::int64_t>(60.0e9 / bpm / 4.0));  // 1/16
        for (int guard = 0; now >= s.nextHit && guard < 8; ++guard) {
            const int bk = bank.load();
            for (int i = 0; i < kPadsPerBank; ++i)  // directo al Sampler: suena pero no pasa por el Engine, asi que no se graba
                if (engine.sampler().noteOn(bk * kPadsPerBank + i, 100)) ++s.notes;
            s.nextHit += step;
        }
        if (now >= s.nextHit) s.nextHit = now + step;
    }
    // CPU HIGH: pico > 0,9 o el guard de voces activo; como mucho un aviso cada 5 s.
    void cpuHighTick(std::int64_t now) {
        if (!(engine.cpuPeak() > 0.9f || engine.voiceCap() < kMaxVoices)) return;
        std::int64_t until = cpuWarnUntil.load();
        if (now < until) return;
        if (cpuWarnUntil.compare_exchange_strong(until, now + 5 * kSec)) say("CPU HIGH");
    }
    // Tick de control (trabajador y pumpUi / hilo de UI): sin ctlMu en la entrada.
    void controlTick() {
        const std::int64_t now = clock();
        cpuHighTick(now);
        stretchTick();
        if (stressOn.load()) {
            std::lock_guard<std::mutex> lk(ctlMu);
            stressTickLocked(now);
        }
    }

    int cpuPercent() const {
        return std::min(std::max(static_cast<int>(std::lround(load.load() * 100.0f)), 0), 100);
    }

    GrooveboxStatus status() {
        GrooveboxStatus s;
        {
            std::lock_guard<std::mutex> sl(statusMu);
            s.lastPad = cache.lastPad;
            s.message = (!connected.load() && clock() < hostMsgUntil) ? hostMsg : cache.message;
            s.lastBank = cache.lastBank;
            s.lastVelocity = cache.lastVel;
            s.lastPadName = cache.name;
            s.meterL = cache.meterL;
            s.meterR = cache.meterR;
            s.clip = cache.clip;
        }
        s.baking = baking.load();
        s.bakeTruncated = bakeCut.load();
        if (s.baking) s.message = "BAKING...";
        const EngineStatus est = engine.snapshotStatus();
        s.transport = est.transport;
        s.bpm = est.tempo;
        s.bar = static_cast<int>(est.bar);
        s.beat = static_cast<int>(est.beat);
        s.countInBeat = static_cast<int>(est.countInBeat);
        s.lengthBars = est.lengthBars;
        s.loopPos = est.loopTicks > 0
                        ? std::min(std::max(static_cast<double>(est.tick) / static_cast<double>(est.loopTicks), 0.0), 1.0)
                        : 0.0;
        s.swing = est.swing;
        s.erase = est.eraseHeld;
        s.undoAvailable = est.undoAvailable;
        s.undoDepth = est.undoDepth;
        s.redoDepth = est.redoDepth;
        s.redoAvailable = est.redoDepth > 0;
        s.recordArmed = est.recordArmed;
        s.quantize = est.quantize;
        s.quantizeGrid = est.quantizeGrid;
        s.repeat = est.noteRepeat;
        s.repeatGrid = est.repeatGrid;
        s.clickMode = est.clickMode;
        s.bank = bank.load();
        s.fullLevel = fullLevel.load();
        s.shift = shift.load();
        s.voices = engine.sampler().activeVoices();
        s.cpuPercent = cpuPercent();
        s.cpu.load = engine.cpuLoad();
        s.cpu.peak = engine.cpuPeak();
        s.cpu.overloads = engine.overloads();
        s.cpu.xruns = xrunsNow();
        s.cpu.voiceCap = engine.voiceCap();
        s.cpu.guardEvents = engine.guardEvents();
        s.audioOk = audioOk.load();
        s.sampleRate = rate.load();
        s.bufferFrames = bufFrames.load();
        s.latencyMs = latency.load();
        s.controllerConnected = connected.load();
        s.inputSeq = inputSeq.load();
        s.saverActive = saverOn.load();
        {
            const std::int64_t idle = (clock() - lastInputNs.load()) / kMs;
            s.idleMs = connected.load() ? static_cast<int>(std::min<std::int64_t>(std::max<std::int64_t>(idle, 0), 2000000000LL)) : 0;
        }
        {
            std::lock_guard<std::mutex> lk(ctlMu);
            s.volumeDb = ctl.volDb;
            s.selectedSlot = ctl.selectedSlot;
            s.unbakeAvailable = unbakeAvailable(ctl.selectedSlot);
            s.stripMode = ctl.strip;
            s.levels16 = ctl.levels16;
            s.levels16Type = ctl.lv16;
            s.scale = ctl.scale;
            s.root = ctl.root;
            s.oct = ctl.oct;
            if (ctl.levels16 && ctl.lv16 == Levels16Type::Tune)
                for (int k = 0; k < 16; ++k) s.levels16Labels.push_back(noteNameLocked(k));
            s.lcdPalette = ctl.palette;
            s.stripTarget = tgText(ctl.stripTarget);
            s.stripSpring = ctl.stripSpring;
            s.throwAux = ctl.throwAux;
            {
                BeatFxStatus& b = s.beatFx;
                const BeatFxId a = engine.beatFxLast();
                b.active = a == BeatFxId::Off ? -1 : static_cast<int>(a);
                const std::uint32_t pm = engine.beatFxPendingMask();
                b.pending = bfPendingIdLocked(pm);
                b.activeList = beatFxChainIds(engine.beatFxActiveMask());
                b.pendingList = beatFxChainIds(pm);
                b.multi = ctl.bfMulti;
                b.ctl = ctl.bfCtlX;
                b.ctlTouching = ctl.bfCtlTouch;
                b.page = bfShownPageLocked();
                b.len = ctl.bfLen;
                b.held = ctl.bfHeld;
                b.quant = ctl.bfQuant;
                b.latch = ctl.bfLatch;
                b.wet = ctl.bfWet;
                b.ctlLabel = beatFxCtlLabelId(b.active >= 0 ? b.active : (ctl.bfReq >= 0 ? static_cast<int>(bfIdOf(ctl.bfReq)) : 0));
            }
            {
                const MachineParams& m = ctl.mach;
                s.machine.preset = machinePreset(m.preset).id;
                s.machine.name = machinePreset(m.preset).name;
                s.machine.rate = m.rate;
                s.machine.bits = m.bits;
                s.machine.interp = machineInterpId(m.interp);
                s.machine.aa = m.aa;
                s.machine.outlp = m.outLpHz;
                s.machine.drive = m.drive;
                s.machine.res = m.res;
                s.machine.dither = m.dither;
                s.machine.outq = m.outQ;
            }
            fillSampleEditLocked(s.sampleEdit);
            fillRecInLocked(s.recIn);
            {
                int cur, next;
                seqShownLocked(est, cur, next);
                SeqStatus& q = s.seq;
                q.current = cur;
                q.next = next;
                for (size_t i = 0; i < static_cast<size_t>(kSequenceCount); ++i) {
                    q.used[i] = est.seqEventCount[i] > 0;
                    q.lengths[i] = ctl.seqBars[i];
                    q.names[i] = ctl.seqNames[i];
                }
                q.ppq = static_cast<int>(kPpq);
                q.loopTicks = est.loopTicks;
                q.tick = est.tick;
                q.revision = est.seqRevision;
                q.songMode = ctl.songMode;
                q.songLoop = ctl.songLoop;
                for (const SongStep& st : ctl.song) q.song.push_back({st.seq, st.reps});
                q.songPos = est.songPos;
                q.songRep = est.songRep;
                q.songStep = ctl.songCur;
                q.stepPad = stepSlotLocked();
                q.stepBar = ctl.viewPage;
                q.stepGrid = static_cast<int>(ctl.viewGrid);
                q.exporting = exporting.load();
                q.exportProgress = exportProgress.load();
                q.exportPath = ctl.exportPath;
            }
            for (int i = 0; i < 16; ++i) s.padMutes[static_cast<size_t>(i)] = ctl.muted[static_cast<size_t>(bank.load() * 16 + i)];
            for (int i = 0; i < kSlots; ++i) s.slotMutes[static_cast<size_t>(i)] = ctl.muted[static_cast<size_t>(i)];
            fillMixerStatusLocked(s.mixer);
            {
                const StressRun& r = stress;
                s.stress.running = r.running;
                s.stress.left = r.running ? static_cast<float>(std::max<std::int64_t>(0, r.endAt - clock())) * 1e-9f : 0.0f;
                s.stress.hasReport = r.hasReport;
                s.stress.cpuPeak = r.rPeak;
                s.stress.overloads = r.rOver;
                s.stress.xruns = r.rXr;
                s.stress.minVoiceCap = r.rMinCap;
                s.stress.guardEvents = r.rGuard;
                s.stress.notes = r.notes;
            }
            fillBrowseStatusLocked(s.browse);
            s.project.name = curProject;
            s.project.dirty = dirtyLocked();
        }
        return s;
    }

    // Estado del mezclador para la UI (ctlMu): los 16 canales del banco visible, el programa, los AUX, el master y el destino
    // con foco en la pagina FX con TODOS los slots de su cadena.
    void fillMixerStatusLocked(MixerStatus& mx) {
        mx.anySolo = anySoloLocked();
        mx.fxUsed = engine.fxUsed();
        mx.fxMax = kFxPool;
        const int bk = bank.load();
        for (int i = 0; i < 16; ++i) {
            const auto slot = static_cast<size_t>(bk * kPadsPerBank + i);
            const PadParams& p = padParams[slot];
            MixerChStatus& c = mx.ch[static_cast<size_t>(i)];
            c.vol = p.gainDb;
            c.pan = p.pan;
            for (int a = 0; a < kAux; ++a) c.send[a] = p.send[a];
            c.eq = p.eq;
            c.solo = ctl.solo[slot];
            c.ins[0] = ctl.mx.fxc[slot][0].type;
            c.ins[1] = ctl.mx.fxc[slot][1].type;
        }
        mx.pgmBank = bk;
        mx.pgmVol = ctl.mx.pgmVol[bk];
        mx.pgmIns[0] = ctl.mx.fxc[kChainPgm0 + bk][0].type;
        mx.pgmIns[1] = ctl.mx.fxc[kChainPgm0 + bk][1].type;
        for (int a = 0; a < kAux; ++a) {
            mx.aux[static_cast<size_t>(a)].ret = ctl.mx.auxRet[a];
            for (int k = 0; k < 3; ++k) mx.aux[static_cast<size_t>(a)].chain[k] = ctl.mx.fxc[kChainAux0 + a][k].type;
        }
        mx.masterVol = static_cast<float>(ctl.volDb);
        for (int k = 0; k < 4; ++k) mx.masterChain[k] = ctl.mx.fxc[kChainMaster][k].type;
        const int chain = fxChainLocked();
        mx.selChain = chain;
        mx.selSlot = fxSlotLocked();
        mx.selLabel = chainLabel(chain);
        mx.selVol = fxReturnLocked(chain);
        mx.selSlots.clear();
        mx.selPage.clear();
        mx.selGr.clear();
        for (int k = 0; k < chainSlots(chain); ++k) {
            mx.selSlots.push_back(ctl.mx.fxc[chain][k]);
            mx.selPage.push_back(fxPageLocked(chain, k));
            const FxType t = ctl.mx.fxc[chain][k].type;
            mx.selGr.push_back(t == FxType::Limit || t == FxType::Comp ? std::max(engine.fxGr(chain, k), 0.0f) : 0.0f);
        }
        mx.geqBand = std::min(std::max(ctl.geqBand, 0), 30);  // cada slot GEQ lo recorta a sus bandas
    }

    // =========================================================================
    // Biblioteca, browser y proyectos
    // =========================================================================
    // ---- Trabajador: toda la E/S y la decodificacion ocurren aqui ----
    void startWorker() {
        if (closing.load() || workerRun.exchange(true)) return;
        worker = std::thread([this] { workerLoop(); });
    }
    void stopWorker() {
        const bool was = workerRun.exchange(false);
        jobCv.notify_all();
        if (was && worker.joinable()) worker.join();
    }
    void post(Job&& j) {  // cualquier hilo, con o sin ctlMu (jobMu es hoja)
        std::lock_guard<std::mutex> lk(jobMu);
        if (j.kind == JobKind::List || j.kind == JobKind::SeChop) {  // el nuevo sustituye a los pendientes del mismo tipo
            const JobKind k = j.kind;
            jobs.erase(std::remove_if(jobs.begin(), jobs.end(), [k](const Job& x) { return x.kind == k; }), jobs.end());
        }
        jobs.push_back(std::move(j));
        jobCv.notify_all();
    }
    void setBusy(bool b) {
        std::lock_guard<std::mutex> lk(jobMu);
        workerBusy = b;
        jobCv.notify_all();
    }
    bool isBusy() const {
        std::lock_guard<std::mutex> lk(jobMu);
        return !jobs.empty() || workerBusy;
    }
    bool waitIdle(int timeoutMs) {
        std::unique_lock<std::mutex> lk(jobMu);
        return jobCv.wait_for(lk, std::chrono::milliseconds(timeoutMs), [this] { return jobs.empty() && !workerBusy; });
    }

    void workerLoop() {
        std::int64_t lastAuto = clock();
        std::int64_t lastFxGc = clock();
        constexpr std::int64_t kNever = std::numeric_limits<std::int64_t>::min();
        std::int64_t lastAutoSaved = kNever;  // ultimo autoguardado hecho de verdad (no el ultimo intento)
        bool wasRunning = false;
        while (workerRun.load()) {
            Job job;
            bool have = false;
            {
                std::unique_lock<std::mutex> lk(jobMu);
                jobCv.wait_for(lk, std::chrono::milliseconds(20), [this] { return !jobs.empty() || !workerRun.load(); });
                if (!workerRun.load()) break;
                if (!jobs.empty()) {
                    job = std::move(jobs.front());
                    jobs.pop_front();
                    workerBusy = true;
                    have = true;
                }
            }
            if (rampOn.load()) {  // vuelta de SPRING / THROW (el tick de control; sin controlador no hay hilo de UI)
                std::lock_guard<std::mutex> lk(ctlMu);
                rampTickLocked(clock());
            }
            controlTick();  // M8: prueba de estres y CPU HIGH
            if (have) {
                runJob(job);
                setBusy(false);
                continue;
            }
            previewTick();
            const std::int64_t now = clock();
            if (now - lastFxGc >= 250 * kMs) {  // efectos que el audio ya solto (nunca se liberan en el hilo de audio)
                lastFxGc = now;
                engine.collectGarbage();
                engine.sampler().collectGarbage();  // renders de STRETCH sustituidos
            }
            const bool running = isRunning();
            if (wasRunning && !running && (lastAutoSaved == kNever || now - lastAutoSaved >= kAutosaveNs)) {
                // al PARAR: lo que se toco con PLAY puesto no se autoguardo (autosaveTick lo salta mientras suena)
                lastAuto = now;
                if (autosaveTick()) lastAutoSaved = now;
            } else if (now - lastAuto >= kAutosaveNs) {
                lastAuto = now;
                if (autosaveTick()) lastAutoSaved = now;
            }
            wasRunning = running;
        }
    }

    void runJob(const Job& j) {
        switch (j.kind) {
            case JobKind::List: jobList(j); break;
            case JobKind::LoadSlot: jobLoadSlot(j); break;
            case JobKind::Save: doSave(j.id, false, 1500, false); break;
            case JobKind::LoadProject: lastLoadOk = doLoadProject(j.id); break;
            case JobKind::AutoName: refreshAutoName(); break;
            case JobKind::Bake: jobBake(j); break;
            case JobKind::SeChop: jobSeChop(j); break;
            case JobKind::SeApply: jobSeApply(j); break;
            case JobKind::SeCrop: jobSeCrop(j); break;
            case JobKind::Export: jobExport(j); break;
            case JobKind::New: doNewProject(); break;
            case JobKind::Stretch: jobStretch(); break;
            case JobKind::Autosave: {
                bool need;
                {
                    std::lock_guard<std::mutex> lk(ctlMu);
                    need = lib && !projDir.empty() && computeSigLocked() != autoSig;
                }
                if (need) doSave(kAutosaveId, true, 300, true);
                break;
            }
        }
    }

    void failLocked(const std::string& m) {  // ctlMu tomado
        br.error = m;
        say("ERROR: " + upperAscii(m));
    }
    void fail(const std::string& m) {
        std::lock_guard<std::mutex> lk(ctlMu);
        failLocked(m);
    }

    // Lee y decodifica un archivo de la biblioteca (WAV directo; el resto por decodeToWav) y aplica el limite.
    static bool decodeLibFile(MediaLibrary& l, const std::string& id, const std::string& name,
                              std::shared_ptr<const Sample>& out, std::string& err,
                              int maxSeconds = kMaxLoadSeconds) {
        std::vector<std::uint8_t> bytes;
        if (isWavName(name)) {
            if (!l.read(id, bytes, err)) return false;
        } else if (!l.decodeToWav(id, bytes, err)) {
            if (err.empty()) err = "FORMATO NO SOPORTADO";
            return false;
        }
        auto s = loadWavFromMemory(bytes.data(), bytes.size(), stemOf(name), err);
        if (!s) return false;
        bytes.clear();
        bytes.shrink_to_fit();
        if (s->sampleRate > 0 && s->frames() > static_cast<size_t>(s->sampleRate) * maxSeconds) {
            err = maxSeconds > kMaxLoadSeconds ? "MAS DE 10 MIN" : "MAS DE 5 MIN";
            return false;
        }
        out = std::move(s);
        return true;
    }

    void postAutoName() {  // recalcula el siguiente "PROJ_nnn" en el trabajador (cuenta como trabajo)
        Job j;
        j.kind = JobKind::AutoName;
        post(std::move(j));
    }
    void refreshAutoName() {
        std::string dir;
        {
            std::lock_guard<std::mutex> lk(ctlMu);
            dir = projDir;
        }
        const std::string n = dir.empty() ? std::string() : nextAutoProjectName(dir);
        std::lock_guard<std::mutex> lk(ctlMu);
        autoName = n;
    }

    // ---- Listado ----
    void jobList(const Job& j) {
        std::shared_ptr<MediaLibrary> l;
        std::string dir;
        {
            std::lock_guard<std::mutex> lk(ctlMu);
            if (j.gen != br.gen) return;
            l = lib;
            dir = projDir;
        }
        std::vector<BEntry> out;
        std::string err;
        if (j.projects) {
            for (const ProjectListing& p : listProjectDirs(dir)) {
                BEntry b;
                b.e.id = p.id;
                b.e.name = p.name;
                b.project = true;
                out.push_back(std::move(b));
            }
        } else if (l) {
            std::vector<LibEntry> le;
            if (l->list(j.id, le, err)) {
                for (LibEntry& x : le) {
                    BEntry b;
                    b.audio = !x.isDir;
                    b.e = std::move(x);
                    out.push_back(std::move(b));
                }
            }
        }
        std::lock_guard<std::mutex> lk(ctlMu);
        if (j.gen != br.gen) return;
        br.entries = std::move(out);
        br.listed = true;
        rebuildViewLocked(std::string());
        br.sel = br.view.empty() ? 0 : std::min(std::max(j.restoreSel, 0), static_cast<int>(br.view.size()) - 1);
        if (!err.empty()) failLocked(err);
        else br.error.clear();
        selectionChangedLocked();
    }

    // ---- Carga en un pad ----
    // Primer pad vacio: el seleccionado; si no, los del banco actual y luego los de los demas. -1 = no queda ninguno.
    int freePadSlotLocked() const {
        const int sel = ctl.selectedSlot;
        if (sel >= 0 && sel < kSlots && !sampleAt(sel)) return sel;
        const int first = bank.load() * kPadsPerBank;
        for (int k = 0; k < kSlots; ++k) {
            const int i = (first + k) % kSlots;
            if (!sampleAt(i)) return i;
        }
        return -1;
    }

    // Resultados de las ultimas cargas con identificador (ctlMu): "OK" o el motivo del fallo.
    std::array<std::pair<int, std::string>, 16> loadDone;
    int loadIssued = 0;
    void loadDoneLocked(const Job& j, const std::string& result) {
        if (j.ticket > 0) loadDone[static_cast<size_t>(j.ticket) % loadDone.size()] = {j.ticket, result};
    }
    void loadFailed(const Job& j, const std::string& err) {
        std::lock_guard<std::mutex> lk(ctlMu);
        loadDoneLocked(j, upperAscii(err));
        failLocked(err);
    }

    void jobLoadSlot(const Job& j) {
        std::shared_ptr<MediaLibrary> l;
        {
            std::lock_guard<std::mutex> lk(ctlMu);
            l = lib;
        }
        if (!l) {
            loadFailed(j, "SIN BIBLIOTECA");
            return;
        }
        std::shared_ptr<const Sample> smp;
        std::string err;
        if (!decodeLibFile(*l, j.id, j.name, smp, err, j.maxSeconds)) {
            loadFailed(j, err.empty() ? std::string("FORMATO NO SOPORTADO") : err);
            return;
        }
        {
            std::lock_guard<std::mutex> lk(ctlMu);
            const int slot = j.freeSlot ? freePadSlotLocked() : j.slot;
            if (slot < 0) {
                loadDoneLocked(j, "NO EMPTY PAD");
                failLocked("NO EMPTY PAD");
                return;
            }
            if (!engine.sampler().setSample(slot, smp)) {
                loadDoneLocked(j, "COLA LLENA");
                failLocked("COLA LLENA");
                return;
            }
            PadParams& p = padParams[static_cast<size_t>(slot)];  // los PadParams se conservan, salvo start/end
            p.sampleStart = 0;
            p.sampleEnd = 0;
            engine.sampler().setPadParams(slot, p);
            storeSample(slot, smp, stemOf(j.name), hueColor(slot % kPadsPerBank, 16));
            setSrc(slot, j.id);
            if (j.freeSlot && slot / kPadsPerBank != bank.load()) setBankLocked(slot / kPadsPerBank);
            ctl.selectedSlot = slot;
            br.error.clear();
            loadDoneLocked(j, "OK");
            say("LOADED " + slotLabel(slot));
            if (j.play) engine.sampler().noteOn(slot, static_cast<std::uint8_t>(j.vel));  // sin grabar
            if (j.openSample) setModeLocked(Mode::SampleEdit);
        }
        engine.sampler().collectGarbage();
    }

    // ---- Preescucha: a los 150 ms parado en un archivo de audio ----
    void previewTick() {
        std::shared_ptr<MediaLibrary> l;
        std::string id, name;
        std::uint32_t gen;
        {
            std::lock_guard<std::mutex> lk(ctlMu);
            if (!br.reqPending || !lib || clock() < br.reqDue) return;
            br.reqPending = false;
            l = lib;
            id = br.reqId;
            name = br.reqName;
            gen = br.prevGen;
            setBusy(true);  // jobMu es hoja: se puede tomar con ctlMu
        }
        std::shared_ptr<const Sample> smp;
        std::string err;
        const bool ok = decodeLibFile(*l, id, name, smp, err);
        {
            std::lock_guard<std::mutex> lk(ctlMu);
            if (ok && gen == br.prevGen && br.previewOn && ctl.mode == Mode::Browse) {
                br.infoId = id;
                br.infoSecs = smp->sampleRate > 0 ? static_cast<double>(smp->frames()) / smp->sampleRate : 0.0;
                br.infoRate = smp->sampleRate;
                br.infoCh = smp->channels;
                engine.previewPlay(smp);
            }
        }
        engine.collectPreviewGarbage();
        setBusy(false);
    }

    // ---- Estado del browser (ctlMu tomado en todo lo que sigue) ----
    int rootCountLocked() const { return static_cast<int>(br.roots.size()) + (projDir.empty() ? 0 : 1); }
    bool atProjectsLocked() const {
        return !projDir.empty() && br.rootIdx == static_cast<int>(br.roots.size()) && br.stack.size() <= 1;
    }
    const BEntry* selectedEntry() const {
        if (br.sel < 0 || br.sel >= static_cast<int>(br.view.size())) return nullptr;
        return &br.entries[static_cast<size_t>(br.view[static_cast<size_t>(br.sel)])];
    }
    void rebuildViewLocked(const std::string& keepId) {
        const std::string needle = lowerAscii(br.filter);
        br.view.clear();
        int keep = -1;
        for (size_t i = 0; i < br.entries.size(); ++i) {
            if (!needle.empty() && lowerAscii(br.entries[i].e.name).find(needle) == std::string::npos) continue;
            if (!keepId.empty() && br.entries[i].e.id == keepId) keep = static_cast<int>(br.view.size());
            br.view.push_back(static_cast<int>(i));
        }
        const int n = static_cast<int>(br.view.size());
        br.sel = keep >= 0 ? keep : std::min(std::max(br.sel, 0), std::max(0, n - 1));
    }
    void stopPreviewLocked() {
        ++br.prevGen;
        br.reqPending = false;
        engine.previewStop();
    }
    // La seleccion cambio (o llego un listado): corta la preescucha y, si toca, programa la siguiente.
    void selectionChangedLocked() {
        stopPreviewLocked();
        const BEntry* e = selectedEntry();
        if (e && e->audio && br.previewOn && lib && ctl.mode == Mode::Browse) {
            br.reqPending = true;
            br.reqId = e->e.id;
            br.reqName = e->e.name;
            br.reqDue = clock() + static_cast<std::int64_t>(kPreviewDebounceMs) * kMs;
        }
    }
    void requestListLocked(int restoreSel) {
        ++br.gen;
        br.entries.clear();
        br.view.clear();
        br.sel = 0;
        br.listed = false;
        br.error.clear();
        stopPreviewLocked();
        Job j;
        j.kind = JobKind::List;
        j.id = br.stack.empty() ? std::string() : br.stack.back().dirId;
        j.gen = br.gen;
        j.restoreSel = restoreSel;
        j.projects = atProjectsLocked();
        post(std::move(j));
    }
    void brSetRootLocked(int idx) {
        const int n = rootCountLocked();
        if (!lib || n == 0) return;
        idx = ((idx % n) + n) % n;
        br.rootIdx = idx;
        br.filter.clear();
        br.stack.clear();
        BLevel l;
        if (idx < static_cast<int>(br.roots.size())) {
            l.dirId = br.roots[static_cast<size_t>(idx)].id;
            l.name = br.roots[static_cast<size_t>(idx)].name;
        } else {
            l.name = "PROYECTOS";
        }
        br.stack.push_back(l);
        requestListLocked(0);
    }
    void brMoveLocked(int delta) {
        if (br.view.empty()) return;
        const int ns = std::min(std::max(br.sel + delta, 0), static_cast<int>(br.view.size()) - 1);
        if (ns == br.sel) return;
        br.sel = ns;
        selectionChangedLocked();
    }
    bool brEnterLocked() {  // entra en la carpeta seleccionada
        const BEntry* e = selectedEntry();
        if (!e || !e->e.isDir) return false;
        BLevel l;
        l.dirId = e->e.id;
        l.name = e->e.name;
        br.stack.back().sel = br.view[static_cast<size_t>(br.sel)];
        br.filter.clear();
        br.stack.push_back(std::move(l));
        requestListLocked(0);
        return true;
    }
    void brUpLocked() {
        if (br.stack.size() <= 1) return;
        br.stack.pop_back();
        br.filter.clear();
        requestListLocked(br.stack.back().sel);
    }
    void brLoadEntryLocked(const BEntry& e, int slot, bool play, int vel) {
        Job j;
        j.kind = JobKind::LoadSlot;
        j.id = e.e.id;
        j.name = e.e.name;
        j.slot = slot;
        j.play = play;
        j.vel = vel;
        post(std::move(j));
    }
    void brLoadProjectLocked(const std::string& id) {
        Job j;
        j.kind = JobKind::LoadProject;
        j.id = id;
        post(std::move(j));
    }
    // Jog (MK2). SHIFT = +-8.
    void brJogLocked(int delta, bool sh) { brMoveLocked(delta * (sh ? 8 : 1)); }
    // Pulsar el jog (MK2): carpeta = entra; audio = carga en el pad seleccionado; proyecto = pide confirmacion.
    void brPressLocked() {
        if (!lib) {
            say("SIN BIBLIOTECA");
            return;
        }
        const BEntry* e = selectedEntry();
        if (!e) return;
        if (e->e.isDir) {
            brEnterLocked();
        } else if (e->project) {
            ctl.confirm.kind = 2;
            ctl.confirm.id = e->e.id;
            ctl.confirm.text = "LOAD? JOG=OK";
            ctl.confirm.until = clock() + kConfirmNs;
        } else if (e->audio) {
            brLoadEntryLocked(*e, ctl.selectedSlot, false, 0);
        }
    }
    // Golpe de pad en BROWSE: carga el archivo seleccionado en ESE pad y lo hace sonar al terminar.
    bool brPadHit(int slot, int vel) {
        const BEntry* e = selectedEntry();
        if (!lib || !e || !e->audio) return false;
        ctl.selectedSlot = slot;
        brLoadEntryLocked(*e, slot, true, vel);
        return true;
    }
    void brTogglePreviewLocked() {
        br.previewOn = !br.previewOn;
        say(br.previewOn ? "PREVIEW ON" : "PREVIEW OFF");
        selectionChangedLocked();
    }
    void brLeaveLocked() { stopPreviewLocked(); }
    void brEnterPageLocked() {
        if (!lib) return;
        if (br.stack.empty()) brSetRootLocked(br.rootIdx);
        else selectionChangedLocked();
    }

    // ---- Confirmaciones del MK2 ----
    void cancelConfirmLocked() {
        if (ctl.confirm.kind == 0) return;
        ctl.confirm = ConfirmState();
        say("CANCELLED");
    }
    void askSaveLocked() {
        if (!lib || projDir.empty()) {
            say("SIN BIBLIOTECA");
            return;
        }
        const std::string name = !curProject.empty() ? curProject : (autoName.empty() ? std::string("PROJ_001") : autoName);
        ctl.confirm.kind = 1;
        ctl.confirm.id = name;
        ctl.confirm.text = "SAVE " + name + "? JOG=OK";
        ctl.confirm.until = clock() + kConfirmNs;
    }
    void runConfirmLocked() {
        const ConfirmState c = ctl.confirm;
        ctl.confirm = ConfirmState();
        if (c.kind == 3 || c.kind == 4) {
            postBakeLocked(c.slot, c.kind == 4 ? c.arg : -1);
            return;
        }
        if (c.kind == 5) {
            seApplyLocked(-1, se.amodeNew);
            return;
        }
        if (c.kind == 6) {
            seCropLocked();
            return;
        }
        if (c.kind == 7) {
            seqCopyLocked(c.slot, c.arg);
            return;
        }
        if (c.kind == 8) {
            seqClearLocked(c.slot);
            return;
        }
        if (c.kind == 12) {
            seqDoubleLocked();
            return;
        }
        if (c.kind == 9 || c.kind == 10) {
            exportLocked(c.kind == 9 ? "seq" : "song", c.arg);
            return;
        }
        if (c.kind == 11) {
            postNewLocked();
            return;
        }
        Job j;
        j.id = c.id;
        j.kind = c.kind == 1 ? JobKind::Save : JobKind::LoadProject;
        post(std::move(j));
    }

    // ---- BAKE: confirmacion, trabajo del trabajador y UNBAKE ----
    // Primera pulsacion: pide confirmacion ("BAKE A06? JOG=OK"). Con la confirmacion ya pedida para el mismo
    // campo (tablet: segundo ENTER; el jog del MK2 la resuelve en confirmIntercept) lanza el BAKE.
    void askBakeLocked(int slot, int quality) {
        const int kind = quality < 0 ? 3 : 4;
        if (ctl.confirm.kind == kind && ctl.confirm.slot == slot && ctl.confirm.arg == quality && clock() <= ctl.confirm.until) {
            runConfirmLocked();
            return;
        }
        if (baking.load()) {
            say("BAKING...");
            return;
        }
        if (!sampleAt(slot)) {
            say("EMPTY PAD");
            return;
        }
        ctl.confirm = ConfirmState();
        ctl.confirm.kind = kind;
        ctl.confirm.slot = slot;
        ctl.confirm.arg = quality;
        ctl.confirm.text = std::string(quality < 0 ? "BAKE" : bakeQualityName(quality)) + " " + slotLabel(slot) + "? JOG=OK";
        ctl.confirm.until = clock() + kConfirmNs;
        say(ctl.confirm.text);
    }
    void postBakeLocked(int slot, int quality) {
        if (baking.exchange(true)) {
            say("BAKING...");
            return;
        }
        Job j;
        j.kind = JobKind::Bake;
        j.slot = slot;
        j.quality = quality;
        j.bakeMask = ctl.bakeMask;
        j.bakeNorm = ctl.bakeNorm;
        say("BAKING...");
        startWorker();  // el BAKE no depende de que haya biblioteca
        post(std::move(j));
    }
    // Render offline en el trabajador (nunca en el hilo de audio ni en el callback MIDI).
    void jobBake(const Job& j) {
        struct Done {  // baking = false pase lo que pase
            std::atomic<bool>& b;
            ~Done() { b.store(false); }
        } done{baking};
        const int slot = j.slot;
        std::shared_ptr<const Sample> src;
        PadParams pad;
        MachineParams gm;
        std::string name, srcPath;
        {
            std::lock_guard<std::mutex> lk(ctlMu);
            src = sampleAt(slot);
            pad = padParams[static_cast<size_t>(slot)];
            gm = ctl.mach;
            name = nameAt(slot);
            std::lock_guard<std::mutex> sl(smpMu);
            srcPath = srcs[static_cast<size_t>(slot)];
        }
        if (!src) {
            say("EMPTY PAD");
            return;
        }
        const PadParams padBefore = pad;
        BakeOptions o;
        o.tune = (j.bakeMask & kBkTune) != 0;
        o.mach = (j.bakeMask & kBkMach) != 0;
        o.filt = (j.bakeMask & kBkFilt) != 0;
        o.trim = (j.bakeMask & kBkTrim) != 0;
        o.env = (j.bakeMask & kBkEnv) != 0;
        o.normalize = j.bakeNorm;
        if (j.quality >= 0) {  // calidad rapida: SOLO la maquina de la calidad (ademas de TUNE/FILT/TRIM si estan marcados)
            pad.machine = bakeQualityMachine(j.quality, gm);
            o.mach = true;
            o.env = false;
        }
        {
            std::lock_guard<std::mutex> lk(ctlMu);
            o.bpm = currentBpm(clock());
        }
        if (bakeStretches(pad, src->frames(), src->sampleRate, o.bpm)) o.trim = true;  // se hornea la region estirada
        std::string err;
        bool cut = false;
        std::shared_ptr<Sample> out = bakeRender(src, pad, gm, rate.load(), o, err, &cut);
        if (!out) {
            say("BAKE FAILED: " + err);
            return;
        }
        out->name = bakeNextName(name);
        const size_t oldFrames = src->frames(), newFrames = out->frames();
        {
            std::lock_guard<std::mutex> lk(ctlMu);
            if (sampleAt(slot) != src) {  // mientras tanto se cargo otra cosa en el pad
                say("BAKE CANCELLED");
                return;
            }
            PadParams np = padParams[static_cast<size_t>(slot)];
            bakeResetParams(np, o, oldFrames, newFrames);
            std::shared_ptr<const Sample> fresh = out;
            if (!engine.sampler().setSample(slot, fresh)) {
                failLocked("COLA LLENA");
                return;
            }
            padParams[static_cast<size_t>(slot)] = np;
            engine.sampler().setPadParams(slot, np);
            storeSample(slot, fresh, out->name, hueAt(slot));
            {
                std::lock_guard<std::mutex> sl(smpMu);
                BakeUndo& u = bakeUndo[static_cast<size_t>(slot)];
                u.valid = true;
                u.sample = src;
                u.name = name;
                u.src = srcPath;
                u.params = padBefore;
            }
            bakeCut = cut;
            say(cut ? std::string("BAKE: CORTADO A 5 MIN") : "BAKED " + slotLabel(slot));
        }
        engine.sampler().collectGarbage();
    }

    // UNBAKE: restaura el sample y los PadParams de antes del ultimo BAKE (ctlMu tomado).
    void doUnbakeLocked(int slot) {
        BakeUndo u;
        {
            std::lock_guard<std::mutex> lk(smpMu);
            if (slot < 0 || slot >= kSlots || !bakeUndo[static_cast<size_t>(slot)].valid) u.valid = false;
            else u = bakeUndo[static_cast<size_t>(slot)];
        }
        if (!u.valid) {
            say("NOTHING TO UNBAKE");
            return;
        }
        if (baking.load()) {
            say("BAKING...");
            return;
        }
        if (!engine.sampler().setSample(slot, u.sample)) {
            failLocked("COLA LLENA");
            return;
        }
        padParams[static_cast<size_t>(slot)] = u.params;
        engine.sampler().setPadParams(slot, u.params);
        storeSample(slot, u.sample, u.name, hueAt(slot));  // limpia el respaldo (un solo nivel)
        setSrc(slot, u.src);
        say("UNBAKED");
        engine.sampler().collectGarbage();
    }
    // true = el evento se consume (es el "OK" del jog).
    bool confirmIntercept(const Event& e) {
        if (clock() > ctl.confirm.until) {
            ctl.confirm = ConfirmState();
            return false;
        }
        switch (e.kind) {
            case EventKind::Button:
                if (e.button == Button::SHIFT || e.button == Button::TOUCH_STRIP_TOUCH) return false;
                if (e.button == Button::JOG_PRESS) {  // el "OK" es soltar el jog sin haberlo girado
                    if (e.pressed) return false;
                    if (ctl.jogHeld && !ctl.jogTurned) {
                        if (!ctl.jogShift) {
                            ctl.jogHeld = false;
                            runConfirmLocked();
                            return true;
                        }
                        cancelConfirmLocked();  // SHIFT + jog: cancela y sigue como "valor por defecto"
                    }
                    return false;
                }
                if (!e.pressed) return false;
                cancelConfirmLocked();
                return false;
            case EventKind::Jog:
                if (e.delta != 0) cancelConfirmLocked();
                return false;
            case EventKind::Pad:
                if (e.pressed) cancelConfirmLocked();
                return false;
            default: return false;
        }
    }

    // ---- Proyectos ----
    std::uint64_t computeSigLocked() {
        Fnv f;
        const EngineStatus est = engine.snapshotStatus();
        seqSyncBarsLocked(est);
        f.d(ctl.bpm);
        f.d(ctl.swing);
        f.u(ctl.quantOn ? 1 + static_cast<std::uint64_t>(ctl.qGrid) : 0);
        for (size_t i = 0; i < static_cast<size_t>(kSequenceCount); ++i) {
            f.u(static_cast<std::uint64_t>(ctl.seqBars[i]));
            f.s(ctl.seqNames[i]);
            f.u(est.seqEventCount[i]);
        }
        f.u(static_cast<std::uint64_t>(est.curSeq));
        f.u(ctl.songMode ? 1 : 0);
        f.u(ctl.songLoop ? 1 : 0);
        for (const SongStep& st : ctl.song) f.u(static_cast<std::uint64_t>(st.seq) * 100 + st.reps);
        f.u(ctl.song.size());
        f.u(static_cast<std::uint64_t>(clickIdx(ctl.click)));
        f.u(static_cast<std::uint64_t>(ctl.scale + 100 * ctl.root + 10000 * (ctl.oct + 2) + 100000 * static_cast<int>(ctl.lv16)));
        f.u(static_cast<std::uint64_t>(ctl.volDb + 100));
        f.u(static_cast<std::uint64_t>(ctl.mach.preset));
        f.d(ctl.mach.rate);
        f.u(static_cast<std::uint64_t>(ctl.mach.bits));
        f.u(static_cast<std::uint64_t>(ctl.mach.interp));
        f.u(ctl.mach.aa ? 1 : 0);
        f.d(ctl.mach.outLpHz);
        f.d(ctl.mach.drive);
        f.u(static_cast<std::uint64_t>(ctl.mach.res));
        f.u(ctl.mach.dither ? 1 : 0);
        f.d(ctl.mach.outQ);
        for (size_t i = 0; i < ctl.muted.size(); ++i) f.u(ctl.muted[i] ? i + 1 : 0);
        f.u(est.seqRevision);
        std::lock_guard<std::mutex> lk(smpMu);
        for (size_t i = 0; i < samples.size(); ++i) {
            f.u(static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(samples[i].get())));
            f.s(names[i]);
            const PadParams& p = padParams[i];
            f.d(p.gainDb);
            f.d(p.pan);
            f.d(p.tuneSemis);
            f.u(static_cast<std::uint64_t>(p.mode));
            f.u(p.poly ? 1 : 0);
            f.u(static_cast<std::uint64_t>(p.chokeGroup));
            f.d(p.attackMs);
            f.d(p.decayMs);
            f.d(p.sustain);
            f.d(p.releaseMs);
            f.d(p.velSens);
            f.u(p.sampleStart);
            f.u(p.sampleEnd);
            f.u(static_cast<std::uint64_t>(p.stretchMode));
            f.d(p.stretchBars);
            f.u(static_cast<std::uint64_t>(p.filterType));
            f.d(p.cutoffHz);
            f.d(p.reso);
            f.d(p.filterEnvAmt);
            f.d(p.filterEnvDecayMs);
            f.u(static_cast<std::uint64_t>(p.machine + 1));
            for (float v : p.send) f.d(v);
            f.u(p.eq.on ? 1 : 0);
            for (const EqBand& b : p.eq.band) {
                f.u(static_cast<std::uint64_t>(b.type) + (b.on ? 16 : 0));
                f.d(b.freq);
                f.d(b.gainDb);
                f.d(b.q);
            }
        }
        for (int c = 0; c < kChains; ++c)
            for (int s = 0; s < chainSlots(c); ++s) {
                const FxParams& u = ctl.mx.fxc[c][s];
                f.u(static_cast<std::uint64_t>(u.type));
                if (u.type == FxType::Off) continue;
                for (float v : u.p) f.d(v);
                f.d(u.mix);
            }
        for (float v : ctl.mx.auxRet) f.d(v);
        for (float v : ctl.mx.pgmVol) f.d(v);
        f.u(static_cast<std::uint64_t>(ctl.bfQuant) + (ctl.bfLatch ? 8 : 0) + (ctl.bfMulti ? 16 : 0) + (ctl.bfPageSel == 2 ? 32 : 0));
        f.d(ctl.bfWet);
        f.u(ctl.stripSpring ? 1 : 0);
        f.u(static_cast<std::uint64_t>(ctl.throwAux));
        f.u(static_cast<std::uint64_t>(ctl.stripTarget.kind) * 1000003ull + static_cast<std::uint64_t>(ctl.stripTarget.a) * 1009ull +
            static_cast<std::uint64_t>(ctl.stripTarget.b) * 31ull + static_cast<std::uint64_t>(ctl.stripTarget.c));
        return f.h;
    }
    bool dirtyLocked() { return computeSigLocked() != savedSig; }

    void captureLocked(ProjectData& d, std::uint64_t& sig) {
        d.version = kProjectVersion;
        d.name = curProject;
        d.bpm = currentBpm(clock());
        d.swing = static_cast<float>(ctl.swing);
        d.quantOn = ctl.quantOn;
        d.quantGrid = static_cast<int>(ctl.qGrid);
        d.clickMode = clickIdx(ctl.click);
        {
            const EngineStatus est = engine.snapshotStatus();
            d.currentSeq = seqBelievedLocked(est);
            for (size_t i = 0; i < static_cast<size_t>(kSequenceCount); ++i) {
                d.seqs[i].name = ctl.seqNames[i];
                d.seqs[i].bars = ctl.seqBars[i];
            }
            for (const SongStep& st : ctl.song) d.song.emplace_back(st.seq, st.reps);
            d.songMode = ctl.songMode;
            d.songLoop = ctl.songLoop;
        }
        d.scale = ctl.scale;
        d.root = ctl.root;
        d.oct = ctl.oct;
        d.levels16Type = static_cast<int>(ctl.lv16);
        d.volumeDb = ctl.volDb;
        for (int b = 0; b < kBanks; ++b) {
            ProjectProgram& g = d.programs[static_cast<size_t>(b)];
            g.vol = ctl.mx.pgmVol[b];
            g.ins[0] = ctl.mx.fxc[kChainPgm0 + b][0];
            g.ins[1] = ctl.mx.fxc[kChainPgm0 + b][1];
        }
        for (int a = 0; a < kAux; ++a) {
            ProjectAux& x = d.aux[static_cast<size_t>(a)];
            x.ret = ctl.mx.auxRet[a];
            for (int k = 0; k < 3; ++k) x.chain[k] = ctl.mx.fxc[kChainAux0 + a][k];
        }
        for (int k = 0; k < 4; ++k) d.master[k] = ctl.mx.fxc[kChainMaster][k];
        d.machine = ctl.mach;
        d.beatQuant = ctl.bfQuant;
        d.beatLatch = ctl.bfLatch;
        d.beatWet = ctl.bfWet;
        d.beatMulti = ctl.bfMulti;
        d.beatPage = ctl.bfPageSel;
        d.stripSpring = ctl.stripSpring;
        d.throwAux = ctl.throwAux;
        d.stripTarget = {ctl.stripTarget.kind, ctl.stripTarget.a, ctl.stripTarget.b, ctl.stripTarget.c};
        {
            std::lock_guard<std::mutex> lk(smpMu);
            for (int i = 0; i < kSlots; ++i) {
                const auto k = static_cast<size_t>(i);
                if (!samples[k]) continue;
                ProjectSlot ps;
                ps.slot = i;
                ps.name = names[k];
                ps.source = srcs[k];
                ps.params = padParams[k];
                ps.ins[0] = ctl.mx.fxc[i][0];
                ps.ins[1] = ctl.mx.fxc[i][1];
                ps.sample = samples[k];
                d.slots.push_back(std::move(ps));
            }
        }
        for (int i = 0; i < kSlots; ++i)
            if (ctl.muted[static_cast<size_t>(i)]) d.mutes.push_back(i);
        sig = computeSigLocked();
    }

    // Guarda en projectsDir/<id>. autosave = true no cambia el nombre actual ni "dirty".
    bool doSave(const std::string& id, bool autosave, int seqTimeoutMs, bool allowStale) {
        ProjectData d;
        std::uint64_t sig = 0;
        std::string dir;
        {
            std::lock_guard<std::mutex> lk(ctlMu);
            if (!lib || projDir.empty()) {
                if (!autosave) failLocked("SIN BIBLIOTECA");
                return false;
            }
            dir = projDir;
            captureLocked(d, sig);
            d.name = autosave ? curProject : id;
            d.savedAt = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::system_clock::now().time_since_epoch()).count();
        }
        {  // las secuencias con eventos se leen por el protocolo del Engine (espera al hilo de audio)
            const EngineStatus est = engine.snapshotStatus();
            for (size_t i = 0; i < static_cast<size_t>(kSequenceCount); ++i) {
                if (est.seqEventCount[i] == 0) {
                    seqCache[i].clear();
                    seqCacheValid[i] = true;
                    continue;
                }
                std::vector<SeqEvent> ev;
                if (engine.copySequenceRange(static_cast<int>(i), 0, 0xFFFFFFFFu, ev, seqTimeoutMs)) {
                    seqCache[i] = ev;
                    seqCacheValid[i] = true;
                } else if (allowStale && seqCacheValid[i]) {
                    ev = seqCache[i];
                } else {
                    if (!autosave) fail("NO SE PUDO LEER LA SECUENCIA");
                    return false;
                }
                d.seqs[i].events = std::move(ev);
            }
        }
        std::string err;
        if (!saveProjectDir(dir, id, d, err)) {
            if (!autosave) fail(err);
            return false;
        }
        std::lock_guard<std::mutex> lk(ctlMu);
        if (autosave) {
            autoSig = sig;
        } else {
            curProject = id;
            savedSig = autoSig = sig;
            br.error.clear();
            say("SAVED");
        }
        postAutoName();
        return true;
    }

    // true si guardo (hay cambios, el transporte esta parado y la escritura salio bien).
    bool autosaveTick() {
        {
            std::lock_guard<std::mutex> lk(ctlMu);
            if (!lib || projDir.empty() || isRunning() || computeSigLocked() == autoSig) return false;
        }
        return doSave(kAutosaveId, true, 300, false);
    }

    int loadFxDropped = 0;  // efectos descartados por la reserva en la ultima carga (ctlMu)
    void applyProjectLocked(const ProjectData& d, bool fresh = false) {
        loadFxDropped = 0;
        engine.stop();  // el transporte para antes de aplicar (las ordenes siguientes van detras en la cola)
        ctl.userStopped = true;
        doSetBpm(d.bpm, clock(), false);
        setSwingValue(static_cast<double>(d.swing));
        ctl.quantOn = d.quantOn;
        ctl.qGrid = static_cast<Grid>(d.quantGrid);
        engine.setQuantize(ctl.quantOn, ctl.qGrid);
        for (size_t i = 0; i < static_cast<size_t>(kSequenceCount); ++i) {  // el Engine ya tiene el banco (loadBank)
            ctl.seqBars[i] = d.seqs[i].bars;
            ctl.seqNames[i] = d.seqs[i].name.empty() ? [&] {
                char nm[16];
                std::snprintf(nm, sizeof nm, "SEQ%02d", static_cast<int>(i) + 1);
                return std::string(nm);
            }() : d.seqs[i].name;
        }
        ctl.song.clear();
        for (const auto& st : d.song) {
            SongStep ss;
            ss.seq = static_cast<std::uint8_t>(st.first);
            ss.reps = static_cast<std::uint8_t>(st.second);
            ctl.song.push_back(ss);
        }
        ctl.songMode = d.songMode;
        ctl.songLoop = d.songLoop;
        ctl.songCur = 0;
        ctl.songUndoV.clear();
        ctl.songRedoV.clear();
        ctl.seqWant = -1;
        setClickIdx(d.clickMode);
        ctl.scale = d.scale;
        ctl.root = d.root;
        ctl.oct = d.oct;
        ctl.lv16 = static_cast<Levels16Type>(d.levels16Type);
        setVolDb(d.volumeDb);
        {
            MachineParams m = machineClamp(d.machine);
            if (m.preset != kMachineCustom) {  // un preset fijo manda sobre los campos del archivo
                const bool dith = m.dither;
                const int res = m.res;
                m = machinePreset(m.preset).p;
                m.dither = dith;
                m.res = res;
            }
            ctl.mach = m;
            applyMachine();
        }
        se.applyUndo = SeApplyUndo();  // ni el del APPLY de la pagina SAMPLE
        {  // el respaldo del BAKE no sobrevive a cargar otro proyecto
            std::lock_guard<std::mutex> lk(smpMu);
            for (BakeUndo& u : bakeUndo) u = BakeUndo();
        }
        std::array<const ProjectSlot*, kSlots> by{};
        for (const ProjectSlot& s : d.slots) by[static_cast<size_t>(s.slot)] = &s;
        Sampler& sm = engine.sampler();
        for (int i = 0; i < kSlots; ++i) {
            const auto k = static_cast<size_t>(i);
            if (by[k]) {
                sm.setSample(i, by[k]->sample);
                storeSample(i, by[k]->sample, by[k]->name, hueColor(i % kPadsPerBank, 16));
                setSrc(i, by[k]->source);
                padParams[k] = by[k]->params;
                sm.setPadParams(i, padParams[k]);
                if (padParams[k].stretchMode != StretchMode::Off) startWorker();
            } else {
                if (sampleAt(i)) {
                    sm.setSample(i, nullptr);
                    storeSample(i, nullptr, std::string(), Rgb{});
                }
                padParams[k] = PadParams();
                sm.setPadParams(i, padParams[k]);
            }
        }
        std::array<bool, kSlots> mu{};
        for (int m : d.mutes) mu[static_cast<size_t>(m)] = true;
        ctl.muted = mu;
        ctl.solo.fill(false);  // el solo no se guarda: un proyecto nuevo empieza sin solos
        refreshMutesLocked();
        {  // cadenas, retornos y programas del proyecto; lo que pase de la reserva de 24 efectos se descarta (con aviso)
            MixCtl nm;
            for (auto& ch : nm.fxc)
                for (FxParams& f : ch) f = FxParams();
            int used = 0, dropped = 0;
            auto place = [&](int chain, int slot, const FxParams& f) {
                if (f.type == FxType::Off) {
                    nm.fxc[chain][slot] = f;
                } else if (used >= kFxPool) {
                    ++dropped;
                } else {
                    ++used;
                    nm.fxc[chain][slot] = f;
                }
            };
            for (int a = 0; a < kAux; ++a) {
                nm.auxRet[a] = d.aux[static_cast<size_t>(a)].ret;
                for (int k = 0; k < 3; ++k) place(kChainAux0 + a, k, d.aux[static_cast<size_t>(a)].chain[k]);
            }
            for (int k = 0; k < 4; ++k) place(kChainMaster, k, d.master[k]);
            for (int b = 0; b < kBanks; ++b) {
                nm.pgmVol[b] = d.programs[static_cast<size_t>(b)].vol;
                for (int k = 0; k < 2; ++k) place(kChainPgm0 + b, k, d.programs[static_cast<size_t>(b)].ins[k]);
            }
            for (int i = 0; i < kSlots; ++i)
                if (by[static_cast<size_t>(i)])
                    for (int k = 0; k < 2; ++k) place(i, k, by[static_cast<size_t>(i)]->ins[k]);
            ctl.mx = nm;
            for (auto& row : ctl.fxPage)
                for (int& pgn : row) pgn = 0;  // M8: las paginas de parametros y la banda del GEQ empiezan de nuevo
            ctl.geqBand = 0;
            ctl.fxSlot = fxSlotLocked();
            applyMixAllLocked();
            loadFxDropped = dropped;  // doLoadProject lo avisa (su "LOADED" pisaria un say() de aqui)
        }
        {  // M7: BEAT FX parado con los ajustes del proyecto, strip FX y THROW
            ctl.ramp.clear();
            rampOn = false;
            ctl.fxTouching = false;
            ctl.throwSaved.clear();
            bfResetLocked();
            ctl.bfQuant = std::min(std::max(d.beatQuant, 0), 4);
            ctl.bfLatch = d.beatLatch;
            bfSetMultiLocked(d.beatMulti);
            bfSetPageLocked(d.beatPage);
            bfSetWetLocked(d.beatWet);
            ctl.stripSpring = d.stripSpring;
            ctl.throwAux = std::min(std::max(d.throwAux, 0), kAux - 1);
            const StripTgt t{d.stripTarget.kind, d.stripTarget.a, d.stripTarget.b, d.stripTarget.c};
            ctl.stripTarget = tgValid(t) ? t : StripTgt();
        }
        if (fresh) {  // proyecto nuevo: tambien la seleccion y las paginas vuelven a su estado inicial
            ctl.selectedSlot = 0;
            setBankLocked(0);
            ctl.levels16 = false;
            ctl.levelsSlot = 0;
            ctl.fxLoc = 2;
            ctl.fxPgm = 0;
            ctl.fxAux = 0;
            ctl.fxSlot = 0;
            ctl.stepSlot = -1;
            ctl.viewPage = 0;
            ctl.recent.fill(-1);
            recUndo = RecUndo();
            std::lock_guard<std::mutex> sl(smpMu);
            for (BakeUndo& u : cropUndo) u = BakeUndo();
        }
        ctl.confirm = ConfirmState();
    }

    // Pone `d` como el proyecto actual (Engine + Groovebox) y espera a que el audio publique la secuencia. Lo comun a cargar
    // un proyecto y a crear uno nuevo. fresh = proyecto nuevo: ademas deja el undo del Engine vacio y la seleccion inicial.
    // false (con el aviso ya dado) si el Engine no acepta el banco.
    bool installProject(const ProjectData& d, bool fresh) {
        SequenceBank sbank;
        for (size_t i = 0; i < static_cast<size_t>(kSequenceCount); ++i) {
            sbank.events[i] = d.seqs[i].events;
            sbank.bars[i] = d.seqs[i].bars;
        }
        sbank.current = d.currentSeq;
        for (const auto& st : d.song) {
            SongStep ss;
            ss.seq = static_cast<std::uint8_t>(st.first);
            ss.reps = static_cast<std::uint8_t>(st.second);
            sbank.song.push_back(ss);
        }
        sbank.songMode = d.songMode;
        sbank.songLoop = d.songLoop;
        auto push = [&](const SequenceBank& b) {
            bool ok = false;
            const auto limit = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
            while (!(ok = engine.loadBank(b)) && std::chrono::steady_clock::now() < limit)
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            return ok;
        };
        // Cargar sobre la secuencia ya activa deja un nivel de undo; un banco con otra secuencia activa lo vacia. Para el
        // proyecto nuevo (undo vacio) se pasa primero por la secuencia 2 si la activa es la 1.
        if (fresh && sbank.current == 0 && engine.snapshotStatus().curSeq == 0) {
            SequenceBank first = sbank;
            first.current = 1;
            if (!push(first)) {
                fail("NO SE PUDO CARGAR LA SECUENCIA");
                return false;
            }
            const auto limit = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
            while (engine.snapshotStatus().curSeq != 1 && std::chrono::steady_clock::now() < limit)
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        const std::uint32_t revBefore = engine.snapshotStatus().seqRevision;
        if (!push(sbank)) {
            fail("NO SE PUDO CARGAR LA SECUENCIA");
            return false;
        }
        {
            std::lock_guard<std::mutex> lk(ctlMu);  // atomico respecto al MK2 y a la UI
            applyProjectLocked(d, fresh);
        }
        engine.sampler().collectGarbage();
        // Esperar a que el audio publique la secuencia nueva para fijar la referencia de "dirty".
        const auto limit = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
        while (engine.snapshotStatus().seqRevision == revBefore && std::chrono::steady_clock::now() < limit)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        return true;
    }

    // Proyecto nuevo en blanco (trabajador; M7 §6): todo por defecto, nombre libre PROJ_00N, sin cambios pendientes y con
    // autoguardado inmediato (autoSig se desmarca para forzarlo).
    void doNewProject() {
        std::string dir;
        {
            std::lock_guard<std::mutex> lk(ctlMu);
            dir = projDir;
        }
        const std::string name = dir.empty() ? std::string() : nextAutoProjectName(dir);
        const ProjectData d{};
        if (!installProject(d, true)) return;
        {
            std::lock_guard<std::mutex> lk(ctlMu);
            curProject = name;
            const std::uint64_t sig = computeSigLocked();
            savedSig = sig;
            autoSig = ~sig;
            br.error.clear();
            say("NEW PROJECT");
            autoName = name;
        }
        Job a;
        a.kind = JobKind::Autosave;
        post(std::move(a));
        postAutoName();
    }
    void postNewLocked() {
        startWorker();  // el proyecto nuevo no depende de que haya biblioteca
        Job j;
        j.kind = JobKind::New;
        post(std::move(j));
    }
    // SHIFT + MODE + pad 1 (o la tablet): con cambios sin guardar pide confirmacion con el jog; sin cambios lo hace ya.
    void askNewLocked() {
        if (!dirtyLocked()) {
            postNewLocked();
            return;
        }
        ctl.confirm = ConfirmState();
        ctl.confirm.kind = 11;
        ctl.confirm.text = "NEW: DISCARD CHANGES? JOG=OK";
        ctl.confirm.until = clock() + kConfirmNs;
    }

    bool doLoadProject(const std::string& id) {
        std::string dir;
        {
            std::lock_guard<std::mutex> lk(ctlMu);
            if (!lib || projDir.empty()) {
                failLocked("SIN BIBLIOTECA");
                return false;
            }
            dir = projDir;
        }
        ProjectData d;
        std::string err;
        if (!loadProjectDir(dir, id, d, err)) {  // valida TODO antes de tocar nada
            fail(err);
            return false;
        }
        if (!installProject(d, false)) return false;
        const bool isAuto = id == kAutosaveId;
        std::lock_guard<std::mutex> lk(ctlMu);
        curProject = isAuto ? d.name : id;
        const std::uint64_t sig = computeSigLocked();
        autoSig = sig;
        savedSig = isAuto ? ~sig : sig;  // la sesion restaurada sigue "sin guardar"
        br.error.clear();
        say(loadFxDropped > 0 ? "FX FULL " + std::to_string(kFxPool) + "/" + std::to_string(kFxPool) + ": " +
                                    std::to_string(loadFxDropped) + " DROPPED"
                              : (isAuto ? "SESION RESTAURADA" : "LOADED " + id));
        postAutoName();
        return true;
    }

    void flushAutosaveHost() {
        {
            std::lock_guard<std::mutex> lk(ctlMu);
            if (!workerRun.load() || !lib || projDir.empty()) return;
        }
        Job j;
        j.kind = JobKind::Autosave;
        post(std::move(j));
        waitIdle(5000);
    }

    void finalAutosave() {  // tras parar el trabajador
        {
            std::lock_guard<std::mutex> lk(ctlMu);
            if (!lib || projDir.empty() || computeSigLocked() == autoSig) return;
        }
        doSave(kAutosaveId, true, 100, true);
    }

    // ---- Lectura del estado (status y LCD), ctlMu tomado ----
    void fillBrowseStatusLocked(BrowseStatus& b) {
        b.available = lib != nullptr;
        b.preview = br.previewOn;
        b.filter = br.filter;
        b.error = br.error;
        if (!lib) return;
        for (const LibRoot& r : br.roots) b.roots.push_back(r.name);
        if (!projDir.empty()) b.roots.push_back("PROYECTOS");
        b.root = br.rootIdx;
        b.rootName = br.rootIdx >= 0 && br.rootIdx < static_cast<int>(b.roots.size()) ? b.roots[static_cast<size_t>(br.rootIdx)] : std::string();
        for (const BLevel& l : br.stack) b.path.push_back(l.name);
        const int n = static_cast<int>(br.view.size());
        b.total = n;
        b.sel = br.sel;
        b.offset = std::min(std::max(br.sel - kBrowseWindow / 2, 0), std::max(0, n - kBrowseWindow));
        const int end = std::min(n, b.offset + kBrowseWindow);
        for (int i = b.offset; i < end; ++i) {
            const BEntry& e = br.entries[static_cast<size_t>(br.view[static_cast<size_t>(i)])];
            BrowseEntryView v;
            v.name = e.e.name;
            v.isDir = e.e.isDir;
            v.isProject = e.project;
            v.size = e.e.size;
            b.entries.push_back(std::move(v));
        }
        b.busy = isBusy();
    }

    void buildBrowseLcd(BrowseLcd& bl) {
        bl.noLib = !lib;
        if (!lib) return;
        bl.loading = isBusy();
        bl.folder = br.stack.empty() ? std::string() : br.stack.back().name;
        const int n = static_cast<int>(br.view.size());
        const int top = std::min(std::max(br.sel - 2, 0), std::max(0, n - 5));
        for (int i = 0; i < 5 && top + i < n; ++i) {
            const BEntry& e = br.entries[static_cast<size_t>(br.view[static_cast<size_t>(top + i)])];
            bl.lines.push_back((e.e.isDir ? "[D] " : "") + e.e.name);
            if (top + i == br.sel) bl.sel = i;
        }
        if (n == 0 && br.listed) bl.lines.push_back("(VACIO)");
        const BEntry* e = selectedEntry();
        if (!e) return;
        if (e->e.isDir) {
            bl.footer = "DIR";
        } else if (e->project) {
            bl.footer = "PROJ";
        } else {
            char t[40];
            if (br.infoId == e->e.id)
                std::snprintf(t, sizeof t, "%.2fs %dk %s", br.infoSecs, br.infoRate / 1000, br.infoCh >= 2 ? "ST" : "MO");
            else
                std::snprintf(t, sizeof t, "%s", sizeText(e->e.size).c_str());
            bl.footer = std::string(t) + " >" + slotLabel(ctl.selectedSlot);
        }
    }

    void setSrc(int slot, const std::string& src) {
        std::lock_guard<std::mutex> lk(smpMu);
        srcs[static_cast<size_t>(slot)] = src;
    }

    // ---- API publica (ctlMu) ----
    void setMediaLibrary(std::shared_ptr<MediaLibrary> l) {
        std::vector<LibRoot> roots;
        std::string pd;
        if (l) {
            roots = l->roots();
            pd = l->projectsDir();
        }
        {
            std::lock_guard<std::mutex> lk(ctlMu);
            const std::uint32_t g = br.gen, pg = br.prevGen;
            br = BrowseState();
            br.gen = g + 1;
            br.prevGen = pg + 1;
            lib = l;
            projDir = pd;
            br.roots = std::move(roots);
            engine.previewStop();
            if (l) {
                brSetRootLocked(0);
                postAutoName();
            }
        }
        if (l) startWorker();
    }
    std::vector<std::string> browseRoots() {
        std::lock_guard<std::mutex> lk(ctlMu);
        std::vector<std::string> v;
        for (const LibRoot& r : br.roots) v.push_back(r.name);
        if (lib && !projDir.empty()) v.push_back("PROYECTOS");
        return v;
    }

    // ---- Datos del browser y proyectos ----
    std::shared_ptr<MediaLibrary> lib;  // ctlMu
    std::string projDir, curProject, autoName;
    BrowseState br;
    std::uint64_t savedSig = 0, autoSig = 0;
    std::array<std::vector<SeqEvent>, kSequenceCount> seqCache;  // ultimas secuencias leidas (solo trabajador y destructor)
    std::array<bool, kSequenceCount> seqCacheValid{};
    std::atomic<bool> exporting{false};
    std::atomic<float> exportProgress{0.0f};
    std::atomic<bool> lastLoadOk{false};
    std::array<std::string, kSlots> srcs;  // ruta de origen de cada slot (smpMu)
    mutable std::mutex jobMu;
    std::condition_variable jobCv;
    std::deque<Job> jobs;
    bool workerBusy = false;  // jobMu
    std::atomic<bool> workerRun{false};
    std::thread worker;

    // ---- Datos ----
    GrooveboxOptions opt;
    Engine engine;
    SampleRecorder rec{engine};           // REC IN (despues del Engine: usa su tap)
    std::vector<InputDevice> recDevices;  // ctlMu: lista dada por el anfitrion
    RecUndo recUndo;                      // ctlMu
    bool recStartedTransport = false;     // ctlMu: la cuenta previa de una toma SYNC arranco el transporte
    bool recSeqArmBefore = false;

    // Compartido entre hilos MIDI / UI / audio / anfitrión
    std::atomic<int> bank{0};
    std::atomic<bool> shift{false};
    std::atomic<int> ledProbeValue{-1};  // probador de LEDs de banco (DIAG): -1 = apagado
    std::atomic<bool> ledProbeStair{false};
    std::atomic<int> ledProbeTarget{-1};  // -1 = bancos; si no, la nota del unico boton probado
    std::atomic<bool> ledIdleDim{true};   // LEDs de reposo: TENUE (nivel 1 en los botones con funcion) o APAGADO (0)
    std::array<std::atomic<bool>, 128> btnHeld{};  // boton fisicamente pulsado (por nota); lo escribe el hilo MIDI
    std::atomic<bool> fullLevel{false};
    std::atomic<bool> quantHeld{false};   // QUANTIZE mantenido (LEDs del grid)
    std::atomic<bool> repeatHeld{false};  // NOTE REPEAT mantenido
    std::atomic<int> gridSel{static_cast<int>(Grid::Q16)};  // grid elegido con el strip
    std::array<std::atomic<int>, 16> padSlot;  // slot golpeado por cada pad (-1 = suelto)
    std::atomic<float> load{0.0f};             // carga de render suavizada (0..1+)
    std::atomic<int> rate{48000};
    std::atomic<int> bufFrames{0};
    std::atomic<double> latency{0.0};
    std::atomic<double> liveLatMs{-1.0};  // latencia de salida para LIVE CHOP (<0 = sin dato: 1 bloque + 10 ms)
    std::atomic<bool> audioOk{true};
    std::atomic<bool> connected{false};
    // M7.1: reposo. lastInputNs = ultima entrada (MK2 o tablet); inputSeq cuenta solo las del MK2; saverOn lo pone el hilo de UI
    // y lo quita cualquier entrada (la primera solo despierta); introSkip: una entrada salta la animacion de arranque.
    std::atomic<std::int64_t> lastInputNs{0};
    std::atomic<std::uint32_t> inputSeq{0};
    std::atomic<bool> saverOn{false};
    std::atomic<bool> introSkip{false};

    std::mutex ctlMu;  // Ctl + padParams + llamadas de control al Engine desde MIDI/anfitrión
    Ctl ctl;
    std::array<PadParams, kSlots> padParams;  // fuente de verdad de los parametros de cada pad (ctlMu)
    std::array<StretchPad, kSlots> stretch;   // renders de STRETCH (ctlMu)
    bool stretchQueued = false;               // ctlMu: hay un JobKind::Stretch en cola o en curso
    std::array<std::atomic<std::uint32_t>, kSlots> stretchGen{};  // cambia con cada `want` nuevo (cancela renders viejos)
    std::atomic<std::uint32_t> stretchRenders{0};                 // renders completados (pruebas)
    std::atomic<bool> closing{false};                             // destruyendo: no arrancar el trabajador
    std::atomic<std::int64_t> tuneShowUntil{0};  // el strip muestra la afinacion hasta este instante
    std::atomic<std::int64_t> posShowUntil{0};   // ... o la posicion (FILTER/PITCH/VOL/FOCO) hasta este instante
    std::atomic<int> posLed{0};                  // LED 0..8 de esa posicion
    std::atomic<int> posView{1};                 // 1 posicion, 2 pitch (con el centro marcado)

    std::mutex qMu;
    std::condition_variable qCv;
    std::deque<QItem> queue;

    std::mutex uiMu;  // dev, fb, rt
    std::unique_ptr<Device> dev;
    MidiTransport* transport = nullptr;
    Framebuffer fb;
    mutable std::mutex smpMu;  // samples + names + hues (hoja: no se toma otro lock dentro)
    std::array<Rgb, kSlots> hues;
    std::array<std::shared_ptr<const Sample>, kSlots> samples;
    std::array<std::string, kSlots> names;
    std::array<BakeUndo, kSlots> bakeUndo;  // smpMu
    std::array<BakeUndo, kSlots> cropUndo;  // smpMu: respaldo de un nivel del ultimo CROP de cada pad
    SeState se;                                    // ctlMu
    std::atomic<std::uint32_t> seGenA{0};          // espejo de se.gen para cancelar el analisis del trabajador
    std::atomic<int> seWork{0};                    // apply / crop en curso
    int seOpSeq = 0;                               // ctlMu
    std::atomic<bool> baking{false};
    std::atomic<bool> rampOn{false};  // hay una vuelta de SPRING / THROW en curso (la avanza el trabajador o la UI)
    std::atomic<bool> bakeCut{false};  // el ultimo BAKE se corto por el limite de 5 min
    UiRt rt;
    std::thread uiThread;
    std::atomic<bool> uiRun{false};

    // M8: prueba de estres (ctlMu; stressOn avisa al trabajador sin tomar el lock) y aviso "CPU HIGH" (1 cada 5 s)
    struct StressRun {
        bool running = false;
        std::int64_t endAt = 0, nextHit = 0;
        std::uint32_t over0 = 0, guard0 = 0;
        std::uint64_t xr0 = 0;
        float peak = 0.0f;
        int minCap = 32, notes = 0;
        bool hasReport = false;
        float rPeak = 0.0f;
        std::uint32_t rOver = 0, rGuard = 0;
        std::uint64_t rXr = 0;
        int rMinCap = 32;
    } stress;
    std::atomic<bool> stressOn{false};
    std::atomic<std::int64_t> cpuWarnUntil{0};
    std::function<std::uint64_t()> xrunFn;  // statusMu

    mutable std::mutex statusMu;
    UiCache cache;
    std::string hostMsg;  // mensaje temporal sin controlador
    std::int64_t hostMsgUntil = 0;
};

// ---------------------------------------------------------------------------
Groovebox::Groovebox(GrooveboxOptions opt) : p_(std::make_unique<Impl>(std::move(opt))) {}
Groovebox::~Groovebox() = default;

void Groovebox::prepareAudio(int sampleRate, int maxBlockFrames, double outputLatencyMs) {
    p_->prepareAudio(sampleRate, maxBlockFrames, outputLatencyMs);
}
void Groovebox::sampleAuditionSlice(int index) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    if (index == 0 && p_->seTrimLocked()) {  // TRIM: tocar la region = golpear el pad seleccionado
        p_->seTrimTapLocked(p_->ctl.selectedSlot);
        return;
    }
    p_->seAuditionLocked(index, true);
}
void Groovebox::sampleSetThru(bool on) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->se.thru = on;
}
void Groovebox::sampleSetChoke(bool on) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->se.choke = on;
}
void Groovebox::sampleSetLink(bool on) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->se.link = on;
}
void Groovebox::setPreviewLatencyMs(double ms) { p_->liveLatMs = ms; }
void Groovebox::setOutputLatencyMs(double ms) {
    p_->latency = ms;
    p_->engine.setLatencyCompensationMs(ms);
}
void Groovebox::renderAudio(float* outStereo, int frames) { p_->render(outStereo, frames); }
void Groovebox::setAudioOk(bool ok) { p_->audioOk = ok; }

void Groovebox::loadTestKit(int bank) { p_->loadTestKit(bank); }
bool Groovebox::loadKitFolder(const std::string& dir, int bank, std::vector<std::string>& errors, int* loaded) {
    return p_->loadKitFolder(dir, bank, errors, loaded);
}

bool Groovebox::attachController(MidiTransport& t, bool startUiThread) { return p_->attach(t, startUiThread); }
void Groovebox::detachController(bool deviceGone) {
    p_->flushAutosaveHost();
    p_->detach(deviceGone);
}
void Groovebox::pumpUi() { p_->pump(); }
void Groovebox::userActivity() {
    p_->lastInputNs.store(p_->clock());
    p_->saverOn.store(false);
}
void Groovebox::silence() { p_->silence(); }

void Groovebox::play() {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->doPlay();
}
void Groovebox::stop() {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->doStop();
}
void Groovebox::toggleRecord() {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->doRecord();
}
void Groovebox::setBpm(double bpm) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->doSetBpm(bpm, p_->clock());
}

void Groovebox::setMode(Mode m) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->setModeLocked(m);
}
bool Groovebox::setModeById(const std::string& id) {
    Mode m;
    if (!modeFromId(id, m)) return false;
    setMode(m);
    return true;
}
void Groovebox::focusField(int index) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    std::vector<Field> f;
    p_->focusIndex(index, f);
}
void Groovebox::adjustField(int index, int delta, bool fine) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->adjustAt(index, delta, fine ? Gran::Fine : Gran::Normal);
}
void Groovebox::fieldDefault(int index) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->defaultAt(index);
}
void Groovebox::pressEnter() {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->enterFocus();
}
void Groovebox::toggleSlotMute(int slot) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->toggleMute(slot);
}
void Groovebox::beatFxPad(int pad, bool down) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    if (down) p_->bfPadDownLocked(pad);
    else p_->bfPadUpLocked(pad);
}
void Groovebox::beatFxPad2(int pad, bool down) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    if (pad < 0 || pad > 15) return;
    if (down) p_->bfPadDownLocked(pad + 16);
    else p_->bfPadUpLocked(pad + 16);
}
void Groovebox::beatFxSetPage(int page) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->bfSetPageLocked(page);
}
void Groovebox::beatFxSetMulti(bool on) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->bfSetMultiLocked(on);
}
void Groovebox::beatFxSetLen(int index) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->bfSetLenLocked(index);
}
void Groovebox::setLedProbe(int value, bool staircase, int target) {
    p_->ledProbeStair.store(staircase);
    p_->ledProbeTarget.store(target >= 0 && target < 128 ? target : -1);
    p_->ledProbeValue.store(std::min(std::max(value, 0), 127));
}
void Groovebox::setIdleLedsDim(bool dim) { p_->ledIdleDim.store(dim); }
bool Groovebox::idleLedsDim() const { return p_->ledIdleDim.load(); }
void Groovebox::clearLedProbe() { p_->ledProbeValue.store(-1); }
void Groovebox::beatFxSetQuant(int index) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->bfSetQuantLocked(index);
}
void Groovebox::beatFxSetLatch(bool on) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->bfSetLatchLocked(on);
}
void Groovebox::beatFxSetWet(float wet) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->bfSetWetLocked(wet);
}
void Groovebox::beatFxSetCtl(float x, bool touching) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->bfCtlLocked(x, touching);
}
void Groovebox::setStripSpring(bool on) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->ctl.stripSpring = on;
}
void Groovebox::setThrowAux(int aux) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->ctl.throwAux = std::min(std::max(aux, 0), kAux - 1);
}
void Groovebox::newProject() {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->postNewLocked();
}
void Groovebox::askNewProject() {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->askNewLocked();
}
void Groovebox::mixSetVol(int slot, float db) {
    if (slot < 0 || slot >= kSlots) return;
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->mixVolLocked(slot, db);
}
void Groovebox::mixSetPan(int slot, float pan) {
    if (slot < 0 || slot >= kSlots) return;
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->mixPanLocked(slot, pan);
}
void Groovebox::mixSetSend(int slot, int aux, float amount) {
    if (slot < 0 || slot >= kSlots || aux < 0 || aux >= kAux) return;
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->mixSendLocked(slot, aux, amount);
}
void Groovebox::mixSetEq(int slot, int band, int param, float value) {
    if (slot < 0 || slot >= kSlots || band < -1 || band >= kEqBands || param < 0 || param > 5) return;
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->mixEqLocked(slot, band, param, value);
}
void Groovebox::mixSetSolo(int slot, bool on) {
    if (slot < 0 || slot >= kSlots) return;
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->setSoloLocked(slot, on);
}
void Groovebox::pgmSetVol(int bank, float db) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->pgmVolLocked(bank, db);
}
bool Groovebox::fxSetType(int chain, int slot, FxType type) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    return p_->setFxTypeLocked(chain, slot, type);
}
bool Groovebox::fxSetTypeById(int chain, int slot, const std::string& id) {
    FxType t;
    if (!fxTypeFromId(id, t)) return false;
    return fxSetType(chain, slot, t);
}
void Groovebox::fxSetParam(int chain, int slot, int index, float value) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->setFxParamLocked(chain, slot, index, value);
}
void Groovebox::fxSetPage(int chain, int slot, int page) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->setFxPageLocked(chain, slot, page);
}
void Groovebox::geqSelectBand(int band) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->geqSelectBandLocked(band, p_->ctl.mode == Mode::Fx);
}
void Groovebox::stressTest(int seconds) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->stressStartLocked(seconds);
}
void Groovebox::setXrunSource(std::function<std::uint64_t()> fn) {
    std::lock_guard<std::mutex> lk(p_->statusMu);
    p_->xrunFn = std::move(fn);
}
void Groovebox::fxSwap(int chain, int a, int b) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    if (chain < 0 || chain >= kChains) return;
    const bool follows = chain == p_->fxChainLocked();
    const int cur = p_->fxSlotLocked();
    if (!p_->swapFxLocked(chain, a, b)) return;
    if (follows && cur == a) p_->ctl.fxSlot = b;
    else if (follows && cur == b) p_->ctl.fxSlot = a;
}
void Groovebox::fxSetReturn(int aux, float db) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    if (aux == kAux) p_->setVolDb(static_cast<int>(std::lround(db)));
    else p_->auxReturnLocked(aux, db);
}
void Groovebox::fxSelect(int chain, int slot) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->fxSelectLocked(chain, slot);
}
void Groovebox::mixerMeters(int bank, float* out30) const {
    if (!out30) return;
    const int b = std::min(std::max(bank, 0), kBanks - 1);
    for (int i = 0; i < 16; ++i) out30[i] = p_->engine.slotMeter(b * kPadsPerBank + i);
    for (int a = 0; a < kAux; ++a) {
        out30[16 + a * 2] = p_->engine.auxMeter(a, 0);
        out30[17 + a * 2] = p_->engine.auxMeter(a, 1);
    }
    out30[24] = p_->engine.programMeter(b, 0);
    out30[25] = p_->engine.programMeter(b, 1);
    out30[26] = p_->engine.masterMeter(0);
    out30[27] = p_->engine.masterMeter(1);
    out30[28] = std::min(1.0f, std::max(0.0f, p_->engine.cpuLoad()));
    out30[29] = static_cast<float>(p_->engine.fxUsed());
}
void Groovebox::setLcdPalette(int palette) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->ctl.palette = std::min(std::max(palette, 0), 2);
}
void Groovebox::selectSlot(int slot) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->selectSlotLocked(slot);
}
PageView Groovebox::page() const {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    return p_->view();
}
void Groovebox::hostPadDown(int slot, int vel) { p_->hostPadDown(slot, vel); }
void Groovebox::hostPadUp(int slot) { p_->hostPadUp(slot); }
void Groovebox::hostPadDownMod(int slot, int vel, int tune, int cutoff, int length) {
    p_->hostPadDownMod(slot, vel, tune, cutoff, length);
}
void Groovebox::hostToggleLevels16() {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->toggleLevels16();
}
bool Groovebox::hostSetLevels16Type(const std::string& id) {
    Levels16Type t;
    if (!levels16TypeFromId(id, t)) return false;
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->setLevels16Type(t);
    return true;
}
bool Groovebox::hostSetScale(const std::string& id) {
    int s;
    if (!scaleFromId(id, s)) return false;
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->setScaleIdx(s);
    return true;
}
void Groovebox::hostSetRoot(int root) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->setRoot(root);
}
void Groovebox::hostSetOct(int oct) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->setOct(oct);
}
std::string Groovebox::noteName(int k) const {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    return p_->noteNameLocked(k);
}
void Groovebox::hostPlayFromStart() {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->ctl.userStopped = false;
    p_->ctl.viewFollow = true;
    p_->engine.playFromStart();
}
void Groovebox::hostToggleFullLevel() {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->fullLevel = !p_->fullLevel.load();
}
void Groovebox::hostSetNoteRepeat(bool active, Grid g) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->ctl.repeatLatch = active;
    p_->ctl.rGrid = g;
    p_->applyRepeat();  // activo si el latch o el NOTE REPEAT mantenido del MK2 lo piden
}
void Groovebox::hostTapTempo() {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->engine.tapTempo(p_->clock());
}
void Groovebox::hostSetQuantize(bool on, Grid g) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->ctl.quantOn = on;
    p_->ctl.qGrid = g;
    p_->engine.setQuantize(on, g);
}
void Groovebox::hostSetSwing(float percent) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->setSwingValue(static_cast<double>(percent));
}
void Groovebox::hostSetClickMode(int mode) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->ctl.click = mode <= 0 ? ClickMode::Off : mode == 1 ? ClickMode::RecOnly : ClickMode::Always;
    p_->engine.setMetronome(p_->ctl.click, true);
    p_->say(p_->ctl.click == ClickMode::Off       ? "CLICK OFF"
            : p_->ctl.click == ClickMode::RecOnly ? "CLICK REC"
                                                  : "CLICK ON");
}
void Groovebox::hostUndo() {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->doUndo();
}
void Groovebox::hostRedo() {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->doRedo();
}
void Groovebox::hostSetErase(bool held) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->engine.setErase(held);
}
void Groovebox::hostClearSequence() {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->doClear();
}
void Groovebox::hostSetLengthBars(int bars) {
    if (bars != 1 && bars != 2 && bars != 4 && bars != 8 && bars != 16 && bars != 32) return;
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->setLoopBars(bars);
}

// ---- Varias secuencias, edicion de eventos, song y exportacion ----
void Groovebox::seqSelect(int index) {
    if (index < 0 || index >= kSequenceCount) return;
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->selectSeqLocked(index);
}
void Groovebox::seqCopy(int src, int dst) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->seqCopyLocked(src, dst);
}
void Groovebox::seqFork() {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->seqForkLocked();
}
void Groovebox::seqDouble() {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->seqDoubleLocked();
}
void Groovebox::seqClear(int index) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->seqClearLocked(index);
}
void Groovebox::seqSetLength(int bars) { hostSetLengthBars(bars); }
void Groovebox::seqSetName(int index, const std::string& name) {
    if (index < 0 || index >= kSequenceCount) return;
    std::string n = name.size() > 24 ? name.substr(0, 24) : name;
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->ctl.seqNames[static_cast<size_t>(index)] = n.empty() ? std::string("SEQ") + Impl::seqNum(index) : n;
}
bool Groovebox::seqEvents(int fromTick, int toTick, std::vector<SeqEvent>& out) {
    out.clear();
    if (toTick <= fromTick || toTick <= 0) return true;
    return p_->engine.copySequenceRange(-1, static_cast<std::uint32_t>(std::max(fromTick, 0)), static_cast<std::uint32_t>(toTick), out, 250);
}
void Groovebox::eventAdd(int slot, int tick, int vel, int durTicks) {
    if (slot < 0 || slot >= kSlots || tick < 0) return;
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->engine.eventAdd(slot, static_cast<std::uint32_t>(tick), static_cast<std::uint8_t>(std::min(std::max(vel, 1), 127)),
                        static_cast<std::uint32_t>(std::max(durTicks, 0)));
}
void Groovebox::eventRemove(int slot, int tick) {
    if (slot < 0 || slot >= kSlots || tick < 0) return;
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->engine.eventRemove(slot, static_cast<std::uint32_t>(tick));
}
void Groovebox::eventSetVel(int slot, int tick, int vel) {
    if (slot < 0 || slot >= kSlots || tick < 0) return;
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->engine.eventSetVel(slot, static_cast<std::uint32_t>(tick), static_cast<std::uint8_t>(std::min(std::max(vel, 1), 127)));
}
void Groovebox::eventMove(int slot, int tick, int newTick) {
    if (slot < 0 || slot >= kSlots || tick < 0 || newTick < 0) return;
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->engine.eventMove(slot, static_cast<std::uint32_t>(tick), static_cast<std::uint32_t>(newTick));
}
void Groovebox::songSetMode(bool on) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->songModeLocked(on);
}
void Groovebox::songSetLoop(bool on) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->songLoopLocked(on);
}
void Groovebox::songInsert(int pos, int seq, int reps) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->songInsertLocked(pos, seq, reps);
}
void Groovebox::songSetCursor(int pos) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->songSetCursorLocked(pos);
}
void Groovebox::songMove(int from, int to) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->songMoveLocked(from, to);
}
void Groovebox::songUndo() {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->songUndoLocked();
}
void Groovebox::songRedo() {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->songRedoLocked();
}
void Groovebox::songRemove(int pos) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->songRemoveLocked(pos);
}
void Groovebox::songSet(int pos, int seq, int reps) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->songSetLocked(pos, seq, reps);
}
void Groovebox::exportWav(const std::string& what, int loops) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->exportLocked(what, loops);
}

std::string Groovebox::slotName(int slot) const {
    if (slot < 0 || slot >= kSlots) return {};
    std::lock_guard<std::mutex> lk(p_->smpMu);
    return p_->names[static_cast<size_t>(slot)];
}

SlotSampleInfo Groovebox::slotInfo(int slot) const {
    SlotSampleInfo r;
    const auto s = p_->sampleAt(slot);
    if (!s || s->frames() == 0) return r;
    r.valid = true;
    r.frames = static_cast<std::int64_t>(s->frames());
    r.sampleRate = s->sampleRate;
    r.channels = s->channels;
    r.seconds = s->sampleRate > 0 ? static_cast<double>(r.frames) / s->sampleRate : 0.0;
    return r;
}

bool Groovebox::slotPeaks(int slot, int buckets, std::vector<float>& out) const {
    return p_->peaks(slot, buckets, out);
}

std::uint32_t Groovebox::triggerCount(int slot) const { return p_->engine.triggerCount(slot); }

void Groovebox::setBank(int bank) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->setBankLocked(bank);
}

void Groovebox::setMediaLibrary(std::shared_ptr<MediaLibrary> lib) { p_->setMediaLibrary(std::move(lib)); }
std::vector<std::string> Groovebox::browseRoots() const { return p_->browseRoots(); }
bool Groovebox::browseSetRoot(int index) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    if (!p_->lib || index < 0 || index >= p_->rootCountLocked()) return false;
    p_->brSetRootLocked(index);
    return true;
}
bool Groovebox::browseOpen(int index) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    Impl& i = *p_;
    if (!i.lib || index < 0 || index >= static_cast<int>(i.br.view.size())) return false;
    i.br.sel = index;
    const BEntry* e = i.selectedEntry();
    if (e->e.isDir) return i.brEnterLocked();
    if (e->project) {
        i.brLoadProjectLocked(e->e.id);
        return true;
    }
    i.brLoadEntryLocked(*e, i.ctl.selectedSlot, false, 0);
    return true;
}
void Groovebox::browseUp() {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->brUpLocked();
}
bool Groovebox::browseSelect(int index) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    if (!p_->lib || index < 0 || index >= static_cast<int>(p_->br.view.size())) return false;
    p_->br.sel = index;
    p_->selectionChangedLocked();
    return true;
}
bool Groovebox::browseLoadToSlot(int index, int slot) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    Impl& i = *p_;
    if (!i.lib || slot < 0 || slot >= kSlots || index < 0 || index >= static_cast<int>(i.br.view.size())) return false;
    const BEntry& e = i.br.entries[static_cast<size_t>(i.br.view[static_cast<size_t>(index)])];
    if (!e.audio) return false;
    i.brLoadEntryLocked(e, slot, false, 0);
    return true;
}
bool Groovebox::loadFileToSlot(const std::string& id, const std::string& name, int slot, bool openSample) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    Impl& i = *p_;
    if (!i.lib || id.empty() || slot < 0 || slot >= kSlots) return false;
    Job j;
    j.kind = JobKind::LoadSlot;
    j.id = id;
    j.name = name;
    j.slot = slot;
    j.openSample = openSample;
    j.maxSeconds = kMaxLoadByIdSeconds;
    i.post(std::move(j));
    return true;
}
int Groovebox::freePadSlot() const {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    return p_->freePadSlotLocked();
}
int Groovebox::loadFileTracked(const std::string& id, const std::string& name, int slot) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    Impl& i = *p_;
    if (!i.lib || id.empty() || slot >= kSlots) return -1;
    Job j;
    j.freeSlot = slot < 0;
    if (j.freeSlot) {
        slot = i.freePadSlotLocked();
        if (slot < 0) {
            i.say("NO EMPTY PAD");
            return -2;
        }
    }
    j.kind = JobKind::LoadSlot;
    j.id = id;
    j.name = name;
    j.slot = slot;
    j.openSample = true;
    j.maxSeconds = kMaxLoadByIdSeconds;
    j.ticket = ++i.loadIssued;
    i.post(std::move(j));
    return i.loadIssued;
}
std::string Groovebox::loadResult(int ticket) const {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    if (ticket <= 0) return {};
    const auto& e = p_->loadDone[static_cast<size_t>(ticket) % p_->loadDone.size()];
    return e.first == ticket ? e.second : std::string();
}
void Groovebox::browseSetFilter(const std::string& text) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    Impl& i = *p_;
    if (!i.lib) return;
    const BEntry* e = i.selectedEntry();
    const std::string keep = e ? e->e.id : std::string();
    i.br.filter = text.size() > 200 ? text.substr(0, 200) : text;
    i.rebuildViewLocked(keep);
    i.selectionChangedLocked();
}
void Groovebox::browsePreviewEnabled(bool on) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->br.previewOn = on;
    p_->selectionChangedLocked();
}
std::string Groovebox::saveProject(const std::string& name) {
    Impl& i = *p_;
    std::string n = sanitizeProjectName(name);
    {
        std::lock_guard<std::mutex> lk(i.ctlMu);
        if (!i.lib || i.projDir.empty()) return std::string();
        if (n.empty()) n = !i.curProject.empty() ? i.curProject : (i.autoName.empty() ? std::string("PROJ_001") : i.autoName);
    }
    Job j;
    j.kind = JobKind::Save;
    j.id = n;
    i.post(std::move(j));
    return n;
}
bool Groovebox::loadProject(const std::string& id) {
    Impl& i = *p_;
    {
        std::lock_guard<std::mutex> lk(i.ctlMu);
        if (!i.lib || i.projDir.empty()) return false;
    }
    Job j;
    j.kind = JobKind::LoadProject;
    j.id = id;
    i.post(std::move(j));
    return true;
}
std::vector<ProjectInfo> Groovebox::listProjects() const {
    std::string dir;
    {
        std::lock_guard<std::mutex> lk(p_->ctlMu);
        dir = p_->projDir;
    }
    std::vector<ProjectInfo> out;
    for (const ProjectListing& l : listProjectDirs(dir)) out.push_back({l.id, l.name, l.autosave});
    return out;
}
std::string Groovebox::currentProjectName() const {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    return p_->curProject;
}
std::string Groovebox::browseFooter() const {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    BrowseLcd bl;
    p_->buildBrowseLcd(bl);
    return bl.footer;
}
int Groovebox::lcdSeqHeadPx() const {
    std::lock_guard<std::mutex> sl(p_->statusMu);
    return p_->cache.seqHeadPx;
}
bool Groovebox::isFirstRun() const { return listProjects().empty(); }
bool Groovebox::isBusy() const { return p_->isBusy(); }
bool Groovebox::waitIdle(int timeoutMs) { return p_->waitIdle(timeoutMs); }
void Groovebox::flushAutosave() { p_->flushAutosaveHost(); }
bool Groovebox::restoreAutosave() {
    Impl& i = *p_;
    std::string dir;
    {
        std::lock_guard<std::mutex> lk(i.ctlMu);
        if (!i.lib || i.projDir.empty()) return false;
        dir = i.projDir;
    }
    if (!projectExists(dir, kAutosaveId)) return false;
    // Se carga lo MAS RECIENTE: si el autosave viene de un proyecto con nombre y ese proyecto se guardo despues
    // (o a la vez), el autosave esta viejo (no guarda mientras suena) y gana el proyecto guardado.
    std::string loadId = kAutosaveId;
    {
        std::string autoName, projName;
        long long autoAt = 0, projAt = 0;
        if (projectStamp(dir, kAutosaveId, autoName, autoAt) && !autoName.empty() && autoName != kAutosaveId &&
            autoName.find_first_of("/\\") == std::string::npos && projectStamp(dir, autoName, projName, projAt) &&
            projAt >= autoAt)
            loadId = autoName;
    }
    i.lastLoadOk = false;
    Job j;
    j.kind = JobKind::LoadProject;
    j.id = loadId;
    i.post(std::move(j));
    i.waitIdle(30000);
    return i.lastLoadOk.load();
}

// ---- STRETCH ----
bool Groovebox::padSetStretch(int slot, const std::string& mode) {
    if (slot < 0 || slot >= kSlots) return false;
    for (int m = 0; m < 4; ++m)
        if (mode == stretchModeId(static_cast<StretchMode>(m))) {
            std::lock_guard<std::mutex> lk(p_->ctlMu);
            p_->setStretchModeLocked(slot, static_cast<StretchMode>(m));
            return true;
        }
    return false;
}
bool Groovebox::padSetStretchBars(int slot, float bars) {
    if (slot < 0 || slot >= kSlots) return false;
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->editPad(slot, [&](PadParams& q) { q.stretchBars = stretchSnapBars(bars); });
    return true;
}
std::uint32_t Groovebox::stretchRenderCount() const { return p_->stretchRenders.load(); }

// ---- Edicion de samples ----
std::shared_ptr<const Sample> Groovebox::slotSample(int slot) const { return p_->sampleAt(slot); }
bool Groovebox::slotPeaksRange(int slot, std::int64_t fromFrame, std::int64_t toFrame, int buckets, std::vector<float>& out) const {
    out.clear();
    const auto s = p_->sampleAt(slot);
    if (!s) return false;
    return peaksRange(*s, fromFrame, toFrame, buckets, out);
}
bool Groovebox::loadSampleToSlot(int slot, std::shared_ptr<const Sample> sample, const std::string& name) {
    if (slot < 0 || slot >= kSlots || !sample || sample->frames() == 0) return false;
    bool ok;
    {
        std::lock_guard<std::mutex> lk(p_->ctlMu);
        ok = p_->engine.sampler().setSample(slot, sample);
        if (ok) {
            PadParams& pp = p_->padParams[static_cast<size_t>(slot)];
            pp.sampleStart = 0;
            pp.sampleEnd = 0;
            p_->engine.sampler().setPadParams(slot, pp);
            p_->storeSample(slot, sample, name, hueColor(slot % kPadsPerBank, 16));
            p_->ctl.selectedSlot = slot;
        }
    }
    p_->engine.sampler().collectGarbage();
    return ok;
}
void Groovebox::sampleSetStart(std::int64_t frame) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->seSetStartLocked(frame);
}
void Groovebox::sampleSetEnd(std::int64_t frame) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->seSetEndLocked(frame);
}
void Groovebox::sliceAdd(std::int64_t frame) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->seAddLocked(frame);
}
void Groovebox::sliceRemove(int index) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->seRemoveLocked(index);
}
void Groovebox::sliceMove(int index, std::int64_t frame) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->seMoveLocked(index, frame);
}
void Groovebox::sliceClear() {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->seClearLocked();
}
bool Groovebox::sampleChop(const std::string& mode, int count, float sens, int bars) {
    SeChop c;
    if (mode == "equal") c = SeChop::Equal;
    else if (mode == "trans") c = SeChop::Trans;
    else if (mode == "bpm") c = SeChop::Bpm;
    else if (mode == "manual") c = SeChop::Manual;
    else if (mode == "live") c = SeChop::Live;
    else if (mode == "trim") c = SeChop::Trim;
    else return false;
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->seSetChopLocked(c, count, static_cast<int>(std::lround(sens)), bars);
    return true;
}
void Groovebox::sampleSelectSlice(int index) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->seSelectLocked(index);
}
void Groovebox::sampleSetCursor(std::int64_t frame) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->seSetCursorLocked(frame);
}
bool Groovebox::sampleApply(int destSlot, const std::string& mode) {
    if (mode != "pads" && mode != "new") return false;
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->seApplyLocked(destSlot, mode == "new");
    return true;
}
void Groovebox::sampleCrop() {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->seCropLocked();
}
void Groovebox::sampleAudition(int index) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    if (index >= 0 && index < kPadsPerBank && p_->seTrimLocked()) {  // TRIM: el indice es un pad del banco
        p_->seTrimTapLocked(p_->bank.load() * kPadsPerBank + index);
        return;
    }
    p_->seAuditionLocked(index);
}
void Groovebox::sampleLiveToggle() {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->seLiveToggleLocked();
}
void Groovebox::sampleLiveHit(int pad) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->seSyncLocked();
    if (pad < 0) {  // CHOP de la tablet: MANUAL = corte en el cabezal, LIVE = siguiente pad libre
        if (!p_->seLiveHitLocked(-1)) p_->say("PLAY FIRST");
        return;
    }
    if (p_->seTrimLocked()) {
        p_->seTrimTapLocked(p_->bank.load() * kPadsPerBank + std::min(pad, kPadsPerBank - 1));
        return;
    }
    p_->seAuditionLocked(std::min(pad, kPadsPerBank - 1));
}
bool Groovebox::sampleLiveUndo() {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    return p_->seLiveUndoLocked();
}
void Groovebox::sampleSetSnap(bool on) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->se.snap = on;
}


void Groovebox::setAudioInput(std::shared_ptr<audio::AudioInput> input) { p_->rec.setAudioInput(std::move(input)); }
void Groovebox::setInputDevices(std::vector<InputDevice> devices) {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    const int oldId = p_->recDevIdLocked();
    p_->recDevices = std::move(devices);
    const auto l = p_->recDevListLocked();
    int idx = 0;
    for (size_t i = 0; i < l.size(); ++i)
        if (l[i].id == oldId) idx = static_cast<int>(i);
    p_->ctl.rp.devIdx = idx;
    p_->recSyncLocked();
}
void Groovebox::setRecPermission(bool granted) {
    p_->rec.setPermission(granted);
    if (granted && p_->rec.state() == RecState::Error) p_->rec.clearResult();
}
void Groovebox::recArm() {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    p_->recPressLocked();
}
void Groovebox::recStop() {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    const RecState s = p_->rec.state();
    if (s == RecState::Recording) {
        p_->rec.stopAndSave();
        p_->say("REC STOP");
    } else if (s == RecState::Armed) {
        p_->recCancelLocked();
        p_->say("REC CANCELLED");
    }
}
void Groovebox::recCancel() {
    std::lock_guard<std::mutex> lk(p_->ctlMu);
    const RecState s = p_->rec.state();
    if (s == RecState::Armed || s == RecState::Recording) {
        p_->recCancelLocked();
        p_->say("REC CANCELLED");
    }
}
void Groovebox::recFail(const std::string& message) { p_->rec.fail(message); }
bool Groovebox::recInputActive() const { return p_->rec.inputTakeActive(); }
bool Groovebox::recPeaks(int buckets, std::vector<float>& out) const { return p_->rec.peaks(buckets, out); }
bool Groovebox::recWaitIdle(int timeoutMs) { return p_->rec.waitIdle(timeoutMs); }

GrooveboxStatus Groovebox::status() const { return p_->status(); }
Engine& Groovebox::engine() { return p_->engine; }

}  // namespace mk2::app
