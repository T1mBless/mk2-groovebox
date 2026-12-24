// Sampler de pads estilo MPC: 8 bancos x 16 pads = 128 slots, 32 voces.
//
// Modelo de hilos
//   - Hilos de control (MIDI, UI...): prepare, setSample, setPadParams, noteOn, noteOff,
//     allNotesOff, setMasterGainDb, collectGarbage. Todos toman un mutex (lado productor de la
//     cola de comandos; varios productores se serializan) y NUNCA se llaman desde render.
//   - Hilo de audio: solo render(). Sin locks, sin reservas, sin E/S, sin excepciones.
//     Al inicio de cada bloque vacía la cola de comandos (SPSC lock-free).
//
// Propiedad de los samples (punto delicado)
//   - Solo los slots del hilo de audio (slots_[i].sample) poseen un shared_ptr. Las voces usan
//     punteros crudos (const Sample*), que son válidos mientras el slot siga con ese sample.
//   - setSample() mete el shared_ptr nuevo en el comando (mover un shared_ptr no reserva ni
//     libera). El hilo de audio lo intercambia en el slot y, para el sample viejo:
//       * si alguna voz de ese slot aún lo está leyendo, la detiene con un fade de 3 ms y deja
//         el shared_ptr viejo en la lista fija `retired_` hasta que ninguna voz lo use;
//       * si nadie lo usa, lo envía directamente a la cola de basura.
//     La cola de basura (audio -> control) la vacía collectGarbage() en el hilo que lo llama,
//     así que el destructor del Sample (liberar memoria) nunca corre en el hilo de audio.
//   - STRETCH: cada slot puede tener ademas un render estirado (setStretch), guardado como shared_ptr<const Sample>
//     "alias" del StretchRender (que a su vez mantiene vivo el sample de origen). Sigue las mismas reglas de propiedad;
//     al sustituirlo las voces que lo leen terminan solas (esperan en retired_).
//   - Cada setSample y cada setStretch generan exactamente UN elemento de basura (nulo si no habia nada).
//     Ambos cuentan los pendientes y no admite más de la capacidad de la cola de basura, así
//     que la cola de basura nunca puede llenarse.
#pragma once

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>

#include "mk2/engine/fx.hpp"
#include "mk2/engine/machine.hpp"
#include "mk2/engine/sample.hpp"
#include "mk2/engine/spsc_queue.hpp"
#include "mk2/engine/stretch.hpp"
#include "mk2/engine/svf.hpp"

namespace mk2 {

constexpr int kBanks = 8;
constexpr int kPadsPerBank = 16;
constexpr int kSlots = kBanks * kPadsPerBank;  // 128
constexpr int kMaxVoices = 32;
constexpr int kAux = 4;           // buses de envio AUX A..D
constexpr int kChannels = 32;     // reserva de bufers de canal (pads con EQ o inserts mientras suenan o tienen cola)
constexpr int kMixFrames = 1024;  // frames maximos por pasada de renderBuses (el Engine trocea a esto)

struct PadParams {
    enum PlayMode { OneShot, NoteOn };  // NoteOn: suena mientras se mantiene (noteOff = release)

    float gainDb = 0.0f;
    float pan = 0.0f;         // -1..1, ley de potencia constante
    float tuneSemis = 0.0f;   // -24..+24
    PlayMode mode = OneShot;
    bool poly = true;         // false: un golpe nuevo corta (con fade) la voz anterior del pad
    int chokeGroup = 0;       // 0 = ninguno
    float attackMs = 0.0f;
    float decayMs = 0.0f;
    float sustain = 1.0f;     // 0..1
    float releaseMs = 30.0f;
    float velSens = 1.0f;     // gain = lerp(1, (vel/127)^1.6, velSens)
    uint32_t sampleStart = 0; // en frames; 0 = desde el inicio
    uint32_t sampleEnd = 0;   // en frames; 0 = hasta el final

    // STRETCH (ver stretch.hpp): la region dura `stretchBars` compases al tempo del proyecto. BEATS / SMOOTH usan el
    // render instalado con setStretch si es de este sample y esta region (si no, suena el original). El tune, el tune por
    // golpe y el bend van encima y cambian tambien la duracion.
    StretchMode stretchMode = StretchMode::Off;
    float stretchBars = 1.0f;

    // Filtro por voz (SVF TPT de 12 dB). Con filterType Off no cuesta nada. Las voces que ya suenan
    // leen cutoffHz/reso/filterEnv* de estos parametros (suavizados), no solo las nuevas.
    FilterType filterType = FilterType::Off;
    float cutoffHz = 20000.0f;       // 20..20000
    float reso = 0.0f;               // 0..1 -> Q 0,5..12
    float filterEnvAmt = 0.0f;       // -4..+4 octavas (en el pico de la envolvente)
    float filterEnvDecayMs = 200.0f; // envolvente AD del filtro: ataque 1 ms, decay configurable

    // Maquina de muestreo (ver machine.hpp): -1 = GLOBAL (la del Sampler); 0..7 = preset (7 = CUSTOM, que usa
    // los parametros CUSTOM globales). Las voces que ya suenan leen este valor vivo (con crossfade de ~4 ms).
    int machine = kMachineGlobal;

    // Envios a los AUX A..D (0..1 lineal; 0 = nada). Post-fader, post-pan y post-insert. Las voces que ya suenan leen el
    // valor vivo (suavizado ~5 ms).
    float send[kAux] = {0.0f, 0.0f, 0.0f, 0.0f};

    // EQ parametrico de 4 bandas del canal (ver PadEq en fx.hpp; sustituye al EQ fijo de 3 bandas de M6.1). Plano (todas las bandas
    // a 0 dB sin CUT / NOTCH, o bypass) = el pad no usa bufer de canal (camino rapido).
    PadEq eq;
};

// Entradas y salidas de Sampler::renderBuses (todo lo escribe/lee el hilo de audio).
struct MixIO {
    float* master = nullptr;        // suma final: se SOBRESCRIBE (frames estereo intercalados)
    float* aux[kAux] = {};          // buses de envio AUX A..D: se SOBRESCRIBEN; nullptr = ese envio se descarta
    float* pgm[kBanks] = {};        // buses de programa: se SOBRESCRIBEN; nullptr = el banco suma directo en master
    FxChain* chains = nullptr;      // cadenas de inserts de los pads (indice = slot); nullptr = sin inserts
    FxContext ctx;                  // tempo y cabezal del primer frame (LFO del FILTER, delay sincronizado)
    int auxMask = 0;                // salida: bit k = algun envio a AUX k con senal en este trozo
    int pgmMask = 0;                // salida: bit b = algo se sumo en el bus del programa b
};

// Modificadores por golpe (se graban con el evento de la secuencia).
//   tune:   semitonos -48..+48 (kMaxHitTune) sobre el tune del pad (0 = sin cambio). Con el tune del pad
//           (+-24) y el bend (+-24) el paso de lectura llega a 2^8; Hermite lee con indices acotados.
//   cutoff: 0 = el del pad; 1..255 = corte absoluto en escala log de 40 Hz a 18 kHz. Si el pad tiene
//           el filtro en Off, el golpe se filtra como LP.
//   length: 0 = completo; 1..255 = fraccion (length/255) de la duracion del sample, tras la cual hay
//           un release de 10 ms
constexpr int kMaxHitTune = 48;  // limite del tune por golpe (HitMods y SeqEvent), en semitonos

struct HitMods {
    int8_t tune = 0;
    uint8_t cutoff = 0;
    uint8_t length = 0;
};

// Byte de corte (1..255) <-> Hz (40 Hz .. 18 kHz, logaritmico).
inline float cutoffFromByte(uint8_t b) {
    if (b == 0) return 0.0f;
    return 40.0f * std::pow(450.0f, static_cast<float>(b - 1) / 254.0f);
}
inline uint8_t cutoffToByte(float hz) {
    if (!(hz > 40.0f)) return 1;
    const float x = std::log(hz / 40.0f) / std::log(450.0f);
    const long b = 1 + std::lround(static_cast<double>(x) * 254.0);
    return static_cast<uint8_t>(b < 1 ? 1 : (b > 255 ? 255 : b));
}

class Sampler {
public:
    Sampler();
    ~Sampler();
    Sampler(const Sampler&) = delete;
    Sampler& operator=(const Sampler&) = delete;

    // --- Control (cualquier hilo salvo el de audio) ---
    // Llamar con el audio detenido: reinicia voces y colas.
    void prepare(int sampleRate, int maxBlockFrames);
    // Devuelve false si el slot es inválido o la cola está llena (se descarta el comando).
    bool setSample(int slot, std::shared_ptr<const Sample> sample);
    bool setPadParams(int slot, const PadParams& params);
    // Instala (o quita, con nullptr) el render estirado del slot. false = slot invalido o cola llena.
    bool setStretch(int slot, std::shared_ptr<const StretchRender> render);
    // Tempo para STRETCH TAPE de los golpes nuevos (el Engine lo mantiene al dia). Cualquier hilo.
    void setTempoBpm(double bpm) { tempoBpm_.store(bpm, std::memory_order_relaxed); }
    bool noteOn(int slot, uint8_t velocity, const HitMods& mods = HitMods());  // velocity 0 = noteOff
    bool noteOff(int slot);
    bool allNotesOff();
    void setMasterGainDb(float db);
    // Maquina GLOBAL: `m.preset` elige el preset (CUSTOM usa los campos de `m`; un preset fijo ignora los campos).
    // Los pads con machine = CUSTOM usan siempre los campos de `m`. `res` no lo usa el Sampler.
    bool setMachine(const MachineParams& m);
    // Pitch bend en vivo del slot, en semitonos (-24..+24, 0 = sin bend). Afecta a las voces que ya
    // suenan en ese slot y a las nuevas mientras siga activo; suavizado de ~5 ms.
    bool setSlotPitchBend(int slot, float semitones);
    // Libera, en el hilo que llama, los samples que el hilo de audio ya soltó.
    void collectGarbage();

    // --- Tiempo real ---
    // Escribe `frames` frames estéreo intercalados (sobrescribe el buffer). Equivale a
    // beginBlock() + renderPart(): un callback completo.
    void render(float* outInterleavedStereo, int frames);

    // --- API de audio sin cola (SOLO hilo de audio, entre llamadas a render/renderPart) ---
    // Permite al Engine dividir un callback en sub-bloques y disparar notas en la muestra
    // exacta: beginBlock(); [noteOnNow...; renderPart(out+2*off, n);]*
    //
    // Decisión sobre las estadísticas: peakL/peakR y clippedBlocks se acumulan por CALLBACK
    // (de beginBlock al siguiente beginBlock), no por llamada a renderPart. Así el pico es el
    // máximo de todos los trozos y un callback con saturación cuenta UN bloque aunque se haya
    // dividido. La cola de comandos (noteOn/setSample/...) solo se vacía en beginBlock, es
    // decir, una vez por callback y antes de cualquier noteOnNow del mismo callback. Llamar a
    // render() varias veces por callback también es seguro, pero cada llamada cuenta como un
    // callback para las estadísticas (el pico es el del último trozo).
    // La ganancia master avanza por muestra con pendiente fija (~5 ms por unidad), por lo
    // que la salida no depende de cómo se trocee el bloque.
    void beginBlock();
    void renderPart(float* outInterleavedStereo, int frames);  // = renderBuses(out, nullptr, nullptr) + finishMix(out)

    // Cadena partida (la usa el Engine). renderBuses renderiza las voces con el canal de cada pad y las deja en los buses de
    // `io` (que SOBRESCRIBE): master, AUX A..D y programas (ver MixIO). Rellena io.auxMask / io.pgmMask. Despues el Engine
    // procesa programas, AUX y master, suma el metronomo en `master` y llama a finishMix(master), que aplica la ganancia
    // master (rampa fija por muestra) y el soft-clip in situ y acumula peakL/peakR/clippedBlocks (salida final).
    //
    // Canal del pad (M6.1): un pad con EQ no plano o con inserts usa un bufer de canal de la reserva de kChannels mientras
    // suena o tiene cola (sus inserts por encima de -90 dB; cola maxima: 1 s por debajo). En el canal: EQ -> inserts ->
    // vol/pan -> envios. Un pad plano y sin inserts usa el camino rapido (vol/pan y envios por voz, sin bufer): la salida
    // es la misma. Si la reserva se agota el pad cae al camino rapido y cuenta un chanOverflow. vol/pan se aplican a nivel
    // de slot (pendiente fija de 5 ms por unidad, independiente del troceo).
    // Nada de esto depende del troceo del bloque. `frames` puede ser > kMixFrames (se trocea por dentro).
    void renderBuses(MixIO& io, int frames);
    void finishMix(float* inOutStereo, int frames, float* peakOutL = nullptr, float* peakOutR = nullptr);
    // Una vez por callback (render() lo hace solo): publica los medidores por slot, con caida de 20 dB/s.
    void publishMeters(int frames);
    // Un slot silenciado no envia a los AUX (sus voces ya sonando siguen en el programa; ver Engine::setSlotMute).
    void setSlotSendMuteNow(int slot, bool muted);
    // Pico post-fader (lineal) del slot, legible desde cualquier hilo.
    float slotMeter(int slot) const {
        if (slot < 0 || slot >= kSlots) return 0.0f;
        return slotMeter_[static_cast<size_t>(slot)].load(std::memory_order_relaxed);
    }
    void noteOnNow(int slot, uint8_t velocity, const HitMods& mods = HitMods());  // velocity 0 = noteOffNow
    void noteOffNow(int slot);                   // suelta las voces NoteOn del slot
    void allNotesOffNow();
    // Modo de reproducción del slot (lo último aplicado en el hilo de audio).
    PadParams::PlayMode padMode(int slot) const;

    // --- Pruebas ---
    // Fuerza el camino de canal en todos los pads (aunque no haya nada que procesar). Solo para pruebas.
    void setForceChannelPath(bool on) { forceChan_.store(on, std::memory_order_relaxed); }
    // Canales de pad en uso y veces que un pad que lo necesitaba no encontro canal libre.
    int activeChannels() const { return activeChans_.load(std::memory_order_relaxed); }
    uint32_t chanOverflow() const { return chanOverflow_.load(std::memory_order_relaxed); }

    // --- Proteccion de CPU (M8, §3) ---
    // Limite de voces VIVAS (1..kMaxVoices; `prepare` lo devuelve a kMaxVoices). Si baja por debajo de las vivas, las mas
    // viejas que sobran salen con el fundido de 3 ms (no se cortan en seco). Solo HILO DE AUDIO (lo llama el Engine); los
    // efectos no se tocan.
    void setVoiceCap(int cap);
    int voiceCap() const { return voiceCap_.load(std::memory_order_relaxed); }

    // --- Estadísticas (atómicas, legibles desde cualquier hilo) ---
    int activeVoices() const { return activeVoices_.load(std::memory_order_relaxed); }
    float peakL() const { return peakL_.load(std::memory_order_relaxed); }
    float peakR() const { return peakR_.load(std::memory_order_relaxed); }
    // Bloques cuyo pico antes del soft-clip superó 1.0.
    uint64_t clippedBlocks() const { return clippedBlocks_.load(std::memory_order_relaxed); }

private:
    enum class CmdType : uint8_t { NoteOn, NoteOff, AllOff, SetSample, SetParams, SetBend, SetMachine, SetStretch };
    struct Command {
        CmdType type = CmdType::NoteOn;
        uint8_t vel = 0;
        int slot = 0;
        float f = 0.0f;
        HitMods mods;
        PadParams params;
        MachineParams mach;
        std::shared_ptr<const Sample> sample;  // SetSample: el sample; SetStretch: el render
        const Sample* stSrc = nullptr;         // SetStretch: clave que hace valido el render
        uint32_t stStart = 0, stEnd = 0;
        double stLen = 0.0;
    };
    enum class Stage : uint8_t { Attack, Decay, Sustain, Release };
    struct Voice {
        bool active = false;
        bool fading = false;  // fade rápido (robo, choke, mono, cambio de sample)
        Stage stage = Stage::Sustain;
        PadParams::PlayMode mode = PadParams::OneShot;
        int slot = 0;
        int chokeGroup = 0;
        const Sample* sample = nullptr;  // puntero crudo; ver "Propiedad de los samples"
        double pos = 0.0, endPos = 0.0, step = 1.0;
        double stepBase = 1.0;      // paso sin pitch bend
        float bend = 0.0f;          // pitch bend actual (semitonos, suavizado)
        float cutMod = 0.0f;        // corte absoluto del golpe en Hz (0 = el del pad)
        int64_t lenLeft = 0;        // muestras hasta el release por "length" (0 = sin limite)
        int lenRelSamples = 1;      // release de 10 ms de "length"
        int ctlLeft = 0;            // muestras hasta recalcular bend/filtro (cada kCtlPeriod)
        FilterType fType = FilterType::Off;
        bool fInit = false;
        bool fEnvAtk = true;
        float fEnv = 0.0f;          // envolvente AD del filtro 0..1
        float fLog2 = 0.0f;         // log2 del corte suavizado
        float fLastLog2 = -1.0f, fLastReso = -1.0f;
        SvfCoef fc;
        SvfState fl, fr;
        float vg = 1.0f;             // ganancia por velocity (vol/pan son del slot)
        float s[kAux] = {};          // envios A..D suavizados (camino rapido)
        bool sInit = false;
        // --- Maquina (todo preasignado en la voz; ver renderMachine) ---
        bool mActive = false;        // estado inicializado (la voz pasa por la cadena)
        bool mSeen = false;          // ya paso por updateMachineCtl (la maquina de una voz nueva entra sin crossfade)
        float mWet = 0.0f, mWetTarget = 0.0f;  // crossfade seco/maquina (rampa por muestra)
        double mAcc = 1.0;           // acumulador de fase de R (ticks por muestra del motor)
        double mRatio = 1.0, mInvRatio = 1.0;  // R/motor y motor/R
        MachineInterp mInterp = MachineInterp::Herm;
        int mBits = 0;
        bool mDither = false, mAA = false;
        float mAaRate = -1.0f;
        float hl = 0.0f, hr = 0.0f;  // valor mantenido (tras cuantizar)
        float pyl = 0.0f, pyr = 0.0f;  // salida del AA en la muestra anterior (interpolacion del tick)
        SvfCoef aaC1, aaC2;
        SvfState aaL1, aaL2, aaR1, aaR2;
        bool oRun = false;           // filtro de salida en marcha
        float oLog2 = 0.0f, oLastLog2 = -1.0f, oLastQ = 0.0f;
        SvfCoef oC;
        SvfState oL, oR;
        bool dRun = false;
        float dCur = 0.0f, dComp = 1.0f, dK = 0.0f;  // drive suavizado 0..1, compensacion y ganancia previa
        uint32_t rng = 1u;
        float level = 0.0f, atkInc = 0.0f, decDec = 0.0f, relDec = 0.0f, sustain = 1.0f;
        int relSamples = 1;
        int fadeLeft = 0, fadeTotal = 1;
        uint64_t age = 0;
    };
    struct Slot {
        std::shared_ptr<const Sample> sample;
        PadParams params;
        std::shared_ptr<const Sample> stretch;  // render estirado (alias de StretchRender)
        const Sample* stSrc = nullptr;
        uint32_t stStart = 0, stEnd = 0;
        double stLen = 0.0;
    };

    static constexpr size_t kCmdCap = 1024;
    static constexpr size_t kGarbageCap = 1024;
    static constexpr int kPool = kMaxVoices * 2;  // 32 vivas + hasta 32 en fade de salida
    static constexpr int kMaxRetired = 64;
    static constexpr int kCtlPeriod = 16;  // muestras entre recalculos de bend y coeficientes del filtro

    bool pushCommand(Command&& c);
    bool pushOwning(Command&& c);  // comando con sample: cuenta la basura que generara
    void applySetStretch(Command& c);
    void retireSample(std::shared_ptr<const Sample>&& old, bool used);
    void applyCommand(Command& c);
    void applySetSample(int slot, std::shared_ptr<const Sample>&& np);
    void startVoice(int slot, uint8_t vel, const HitMods& mods);
    void updateVoiceCtl(Voice& v);
    void releaseSlot(int slot);
    void fadeKill(Voice& v);
    void releaseVoice(Voice& v);
    void sweepRetired();
    struct ChunkGain;
    void renderSlice(MixIO& io, int frames);
    void renderVoice(Voice& v, float* dst, float* const* aux, bool chan, const ChunkGain& cg, MixIO& io, int frames);
    void processChannel(int ci, MixIO& io, int frames, const ChunkGain& cg);
    void freeChannel(int ci);
    void updateMachineCtl(Voice& v);
    const MachineParams& resolveMachine(int padMachine, bool& active) const;
    void renderMachine(Voice& v, const float* d, int64_t n, int ch, bool stereo, float& l, float& r);
    int liveVoices() const;

    // Lado control
    std::mutex ctlMutex_;
    size_t garbageOutstanding_ = 0;  // protegido por ctlMutex_
    SpscQueue<Command, kCmdCap> cmdQueue_;                         // control -> audio
    SpscQueue<std::shared_ptr<const Sample>, kGarbageCap> garbage_;  // audio -> control

    // Solo hilo de audio
    Slot slots_[kSlots];
    Voice voices_[kPool];
    float slotBend_[kSlots] = {};
    bool sendMute_[kSlots] = {};
    float slotPk_[kSlots] = {};        // pico acumulado en el callback actual
    float slotMeterVal_[kSlots] = {};  // valor con caida
    // Canal del pad (M6.1)
    struct Chan {
        int slot = -1;           // -1 = libre
        ParamEq eq;
        int idle = 0;            // muestras seguidas sin voces y con la salida de los inserts < -90 dB
        float sCur[kAux] = {};   // envios suavizados
    };
    struct SlotMix {             // vol/pan del slot (lado audio)
        float tVol = 1.0f, tPan = 0.0f, cVol = 1.0f, cPan = 0.0f;
    };
    struct ChunkGain {           // ganancias de un slot en el trozo actual
        bool ramp = false;
        float cVol = 1.0f, cPan = 0.0f, tVol = 1.0f, tPan = 0.0f;
        float mL = 1, mR = 1, sL = 1, sR = 1, kL = 1, kR = 1;  // valores fijos (sin rampa)
    };
    static void gainsFor(float vol, float pan, float& mL, float& mR, float& sL, float& sR, float& kL, float& kR);
    void gainAt(const ChunkGain& g, int i, float& mL, float& mR, float& sL, float& sR, float& kL, float& kR) const;
    std::unique_ptr<float[]> chanBuf_;  // kChannels * 2 * kMixFrames
    Chan chan_[kChannels];
    int chanOf_[kSlots];
    bool ovf_[kSlots] = {};
    SlotMix slotMix_[kSlots];
    ChunkGain cg_[kSlots];
    uint8_t slotAct_[kSlots] = {};
    float volStep_ = 1.0f / 240.0f, panStep_ = 2.0f / 240.0f, sendStep_ = 1.0f / 240.0f;
    std::atomic<bool> forceChan_{false};
    std::atomic<int> activeChans_{0};
    std::atomic<uint32_t> chanOverflow_{0};
    MachineParams gMach_;           // maquina global tal como llego (campos CUSTOM)
    float machWetStep_ = 1.0f / 192.0f;  // pendiente del crossfade de la maquina (~4 ms)
    float ctlCoefCut_ = 0.15f;   // suavizado del corte por recalculo (~2 ms)
    float ctlCoefBend_ = 0.06f;  // suavizado del bend por recalculo (~5 ms)
    std::shared_ptr<const Sample> retired_[kMaxRetired];
    uint64_t voiceCounter_ = 0;
    uint64_t voiceMarker_ = 0;         // voiceCounter_ al acabar el trozo anterior (voces con age mayor son nuevas)
    float masterCur_ = 1.0f;
    float masterStep_ = 1.0f / 240.0f;  // pendiente máxima por muestra (5 ms por unidad)
    float blkPkL_ = 0.0f, blkPkR_ = 0.0f;  // acumuladores del callback actual
    bool blkClipped_ = false;

    int sampleRate_ = 48000;
    int fadeSamples_ = 144;  // 3 ms
    std::atomic<float> masterTarget_{1.0f};
    std::atomic<double> tempoBpm_{120.0};

    std::array<std::atomic<float>, kSlots> slotMeter_{};
    std::atomic<int> activeVoices_{0};
    std::atomic<int> voiceCap_{kMaxVoices};
    std::atomic<float> peakL_{0.0f}, peakR_{0.0f};
    std::atomic<uint64_t> clippedBlocks_{0};
};

}  // namespace mk2
