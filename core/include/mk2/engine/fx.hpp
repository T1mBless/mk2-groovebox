// Efectos del mezclador (M6 / M6.1 / M8): DELAY, REVERB, FILTER, VINYL, COMP, EQ, CHORUS, DRIVE, GEQ10, GEQ31 y LIMIT.
//
// Contrato: docs/m6-mixer-fx.md (§2), docs/m6.1-mixer-pro.md (§1 y §2) y docs/m8-mezcla-pro.md (§1 y §2). Solo cabecera +
// fx.cpp; sin dependencias de plataforma.
//
// Capas
//   - FxEffect: un efecto concreto (una clase por tipo, todo su estado y sus búferes dentro). Se crea y se prepara en el
//     hilo de CONTROL con fxCreate() (ahí se reserva toda su memoria, solo la que su tipo necesita). render() procesa un
//     bloque entero (sin llamadas virtuales por muestra) y devuelve la señal 100 % húmeda en un búfer propio del efecto.
//   - FxUnit: un slot de insert (lado audio). Tiene el efecto actual, mezcla dry/wet (`mix`) y el fundido de ~8 ms al
//     cambiar de efecto (el viejo sale y el nuevo entra a la vez). El efecto viejo no se destruye en el hilo de audio: queda
//     en `retired` y el Engine lo manda a la cola de basura que vacía collectGarbage().
//   - FxChain: de 2 a 4 slots en serie. swap() reordena dos slots sin clics (dip de 4 ms + 4 ms de la parte húmeda).
//   - Eq3: EQ fijo de 3 bandas (shelf grave, pico y shelf agudo) sin reservas; lo usa el efecto EQ.
//   - ParamEq: EQ parametrico de 4 bandas (LOW CUT, LOW SHELF, BELL, HIGH SHELF, HIGH CUT, NOTCH) de los canales de los pads.
//
// process()/render() no reservan, no bloquean, no hacen E/S ni lanzan excepciones. El resultado NO depende del troceo del
// bloque: todo el estado avanza por muestra y los recálculos de coeficientes usan un contador de muestras propio.
#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "mk2/engine/svf.hpp"

namespace mk2 {

// Ids: off delay reverb filter vinyl comp eq chorus drive geq10 geq31 limit. Los seis primeros conservan el orden de M6.
enum class FxType : uint8_t { Off, Delay, Reverb, Filter, Vinyl, Comp, Eq, Chorus, Drive, Geq10, Geq31, Limit };
constexpr int kFxTypeCount = 12;
constexpr int kFxTypesM6 = 9;      // los tipos de M6 / M6.1 (hasta DRIVE); los de M8 van detras
constexpr int kFxParams = 32;      // parametros normalizados por efecto (M8); cada tipo usa fxParamCount(t)
constexpr int kFxPageParams = 4;   // parametros por pagina generica

struct FxParams {
    FxType type = FxType::Off;
    float p[kFxParams];  // normalizados 0..1 (todos a 0,5 por defecto; fxDefaults pone los de cada tipo)
    float mix = 1.0f;    // 0..1
    FxParams() {
        for (float& v : p) v = 0.5f;
    }
};

FxParams fxDefaults(FxType t);          // valores de arranque de cada tipo (mix = 1; CHORUS 0,5)
const char* fxTypeId(FxType t);         // "delay"...
bool fxTypeFromId(const std::string& id, FxType& out);
const char* fxTypeName(FxType t);       // "DELAY"... (LCD y tablet)
const char* fxParamName(FxType t, int i);  // "TIME", "FDBK"... (maximo 5 caracteres; "" si no existe)
std::string fxParamText(FxType t, int i, float v, double bpm);  // "1/8D", "45%", "2.4s", "LP"...
int fxParamSteps(FxType t, int i);      // 0 = continuo; N = parametro escalonado de N valores
// Parametros que usa el tipo (0 para OFF; 4 en los de M6.1 salvo COMP = 6; GEQ10 = 11, GEQ31 = 32, LIMIT = 3) y paginas
// genericas de 4 parametros = ceil(count / 4). fxParamName/Text/Steps cubren de 0 a count - 1 (fuera: "" y 0).
int fxParamCount(FxType t);
int fxPageCount(FxType t);
// Orden de presentacion (LCD, tablet, pads, jog): `displaySlot` (0..count-1; pagina = slot / 4) -> indice almacenado del
// parametro, y la inversa. Es la identidad salvo en COMP (pagina 1 = THR RATIO ATK REL, pagina 2 = GAIN KNEE). El orden
// de p[] guardado en los proyectos no cambia. Fuera de rango devuelve el mismo indice.
int fxParamAt(FxType t, int displaySlot);
int fxParamSlot(FxType t, int storedIndex);

// GEQ: numero de bandas (10 o 31; 0 en el resto), frecuencia central de la banda `b` en Hz (0 si no existe) y respuesta
// compuesta en dB (funcion pura: suma la de cada banda no plana mas OUT) en las `n` frecuencias `freqs`, a la frecuencia de
// muestreo `sampleRate` (las bandas por encima de 0,45 fs no se procesan). `params` son los p[] normalizados del efecto
// (al menos fxParamCount). En un tipo que no es GEQ, deja 0 dB.
int fxGeqBands(FxType t);
float fxGeqBandHz(FxType t, int band);
void fxGeqResponse(FxType t, const float* params, const float* freqs, float* outDb, int n, int sampleRate = 48000);

// --- Cadenas (direcciones) ---
constexpr int kChainPad0 = 0;      // 0..127: un canal por pad, 2 slots
constexpr int kChainPgm0 = 128;    // 128..135: programa (banco), 2 slots
constexpr int kChainAux0 = 136;    // 136..139: AUX A..D, 3 slots
constexpr int kChainMaster = 140;  // MASTER, 4 slots
constexpr int kChains = 141;
constexpr int kFxMaxSlots = 4;
constexpr int kFxPool = 24;        // slots ocupados (tipo != OFF) como maximo en todo el sistema
inline int chainSlots(int chain) {
    if (chain < 0 || chain >= kChains) return 0;
    if (chain < kChainAux0) return 2;
    if (chain < kChainMaster) return 3;
    return 4;
}

// Contexto temporal de un bloque: tempo y posicion del cabezal para el LFO del FILTER.
struct FxContext {
    double bpm = 120.0;
    double tick = 0.0;            // ticks (960 por negra) en la primera muestra del bloque
    double ticksPerSample = 0.0;  // avance de `tick` por muestra
};

// Frames maximos por llamada a FxEffect::render (FxUnit::process trocea lo que reciba).
constexpr int kFxMaxFrames = 1024;

class FxEffect {
public:
    FxEffect();
    virtual ~FxEffect();
    FxEffect(const FxEffect&) = delete;
    FxEffect& operator=(const FxEffect&) = delete;
    virtual FxType type() const = 0;
    // Objetivos normalizados 0..1 (el efecto los suaviza por muestra); `p` tiene kFxParams valores.
    virtual void setParams(const float p[kFxParams]) = 0;
    // Borra el estado interno (colas, filtros); conserva los parametros.
    virtual void reset() = 0;
    // true si genera senal sin entrada (VINYL): un AUX con uno nunca se duerme por silencio.
    virtual bool generator() const { return false; }
    // Reduccion de ganancia actual en dB (>= 0) de un LIMIT o un COMP; 0 en el resto. Solo hilo de audio.
    virtual float grDb() const { return 0.0f; }
    // Latencia que anade el efecto a la senal humeda, en muestras (LIMIT: 1,5 ms). No se compensa.
    virtual int latencySamples() const { return 0; }
    // Procesa `frames` (<= kFxMaxFrames) frames estereo intercalados y devuelve la salida 100 % humeda (sin mix), acotada
    // suavemente a +-1,5 (el EQ no). El puntero es de un búfer interno, valido hasta la siguiente llamada.
    virtual const float* render(const float* in, int frames, const FxContext& ctx) = 0;
};

// Crea un efecto preparado con esos parametros (HILO DE CONTROL: reserva memoria). nullptr si p.type == Off.
std::unique_ptr<FxEffect> fxCreate(const FxParams& p, int sampleRate);
// Efectos vivos ahora mismo (diagnostico y pruebas de memoria).
int fxEffectsAlive();

// Un slot de insert. Todos los slots son inserts: salida = entrada * (1 - mix) + efecto * mix. Sin efecto, paso directo.
class FxUnit {
public:
    FxUnit();
    // Con el audio detenido: frecuencia de muestreo (suavizados y fundidos). No reserva.
    void prepare(int sampleRate);
    // --- Hilo de audio (o con el audio parado) ---
    // Instala un efecto nuevo (o nullptr = OFF). Con `immediate` sin fundido; si no, el viejo sale y el nuevo entra en ~8 ms.
    void install(std::unique_ptr<FxEffect> eff, const FxParams& p, bool immediate = false);
    // Cambia solo los parametros del efecto actual (mismo tipo) y el mix. No reserva.
    void update(const FxParams& p);
    // Efecto viejo ya apagado, para la cola de basura (nullptr si no hay). Lo recoge el Engine tras cada llamada.
    std::unique_ptr<FxEffect> takeRetired() { return std::move(retired_); }
    bool hasRetired() const { return retired_ != nullptr; }
    void restoreRetired(std::unique_ptr<FxEffect>&& e) { retired_ = std::move(e); }  // si la cola de basura no lo admitio
    // --- Comodidad (control / pruebas): crea el efecto aqui si el tipo cambia. Reserva memoria. ---
    void setParams(const FxParams& p, bool immediate = false);
    // Borra el estado del efecto actual.
    void reset();
    // Termina de golpe los fundidos pendientes (para un slot que no se procesaba: no hay nada que suavizar).
    void settle();
    // Con el audio parado: quita todo (destruye los efectos aqui) y deja el slot en OFF con mix 1.
    void clear();
    // Tipo que suena ahora (durante un cambio sigue siendo el nuevo).
    FxType type() const { return cur_ ? cur_->type() : FxType::Off; }
    // true si hay algo que procesar (un efecto o uno saliendo).
    bool active() const { return cur_ || old_; }
    bool generator() const { return cur_ && cur_->generator(); }
    float grDb() const { return cur_ ? cur_->grDb() : 0.0f; }
    int latencySamples() const { return cur_ ? cur_->latencySamples() : 0; }
    // Procesa `frames` frames estereo intercalados. `in` y `out` pueden ser el mismo puntero.
    // gain0/gainStep: ganancia extra del mix (para swap de la cadena): g(i) = gain0 + gainStep * i.
    void process(const float* in, float* out, int frames, const FxContext& ctx, float gain0 = 1.0f, float gainStep = 0.0f);
    // Intercambia todo el contenido con otro slot (solo la cadena, entre muestras).
    void exchange(FxUnit& o);

private:
    std::unique_ptr<FxEffect> cur_, old_, retired_;
    float mixTgt_ = 1.0f, mixCur_ = 1.0f;
    float fn_ = 1.0f;      // peso del efecto actual (fundido de entrada)
    float fo_ = 0.0f;      // peso del efecto viejo (fundido de salida)
    float fadeStep_ = 1.0f / 384.0f;
    float pCoef_ = 0.001f;
    int rate_ = 48000;
};

// Cadena de 2 a 4 slots en serie.
class FxChain {
public:
    FxChain() = default;
    void prepare(int sampleRate, int slots);
    int slots() const { return slots_; }
    FxUnit& unit(int i) { return units_[i]; }
    const FxUnit& unit(int i) const { return units_[i]; }
    bool active() const {
        for (int i = 0; i < slots_; ++i)
            if (units_[i].active()) return true;
        return swapPending_;
    }
    bool generator() const {
        for (int i = 0; i < slots_; ++i)
            if (units_[i].generator()) return true;
        return false;
    }
    // Termina de golpe fundidos y swaps pendientes (cadena que no se procesaba).
    void settle();
    // Pide intercambiar los slots a y b (hilo de audio): ambos atenuan su parte humeda 4 ms, se intercambian y vuelven en 4 ms.
    void requestSwap(int a, int b);
    // `in` y `out` pueden ser el mismo puntero.
    void process(const float* in, float* out, int frames, const FxContext& ctx);

private:
    void processRaw(const float* in, float* out, int frames, const FxContext& ctx, float g0, float gStep);
    FxUnit units_[kFxMaxSlots];
    int slots_ = 2;
    int rate_ = 48000;
    bool swapPending_ = false;
    int swapA_ = 0, swapB_ = 1;
    int swapPhase_ = 0;     // 1 = bajando, 2 = subiendo
    int swapLeft_ = 0;      // muestras que faltan de la fase
    int swapLen_ = 192;     // 4 ms
};

// EQ de 3 bandas: LOW shelf de 100 Hz (+-15 dB), MID pico (200 Hz..8 kHz, Q 0,9, +-15 dB), HIGH shelf de 8 kHz (+-15 dB).
// Suaviza las ganancias y la frecuencia por muestra (contador propio de 16 muestras, independiente del troceo). Con las
// tres bandas en 0 dB (y asentadas) process() no hace nada. Sin reservas.
class Eq3 {
public:
    static constexpr float kMaxDb = 15.0f;
    static constexpr float kLowHz = 100.0f;
    static constexpr float kHighHz = 8000.0f;
    static constexpr float kMidQ = 0.9f;
    void prepare(int sampleRate);
    void reset();  // borra los estados de los filtros (no los objetivos)
    // Objetivos (se limitan al rango). Con `snap` los valores actuales saltan al objetivo.
    void setTargets(float lowDb, float midDb, float midHz, float highDb, bool snap = false);
    // true si alguna banda no esta plana (objetivo o valor actual != 0 dB).
    bool active() const { return on_[0] | on_[1] | on_[2]; }
    void process(float* buf, int frames);  // estereo intercalado, in situ

private:
    void recalc(int band);
    void refreshOn();
    static constexpr int kCtl = 16;
    int rate_ = 48000;
    float tgtDb_[3] = {0, 0, 0}, curDb_[3] = {0, 0, 0};
    float tgtHz_ = 1000.0f, curHz_ = 1000.0f;
    bool on_[3] = {false, false, false};
    float c_[3][5] = {};   // b0 b1 b2 a1 a2 (normalizados)
    float z_[3][2][2] = {};  // [banda][canal][z1, z2]
    float coef_ = 0.01f;
    int ctl_ = 0;
};

// --- EQ parametrico del canal de pad (4 bandas, biquads RBJ) ---------------------------------------------------------------
// Sustituye al EQ fijo de 3 bandas del pad (M6.1); el efecto EQ de los inserts sigue usando Eq3.
// Tipos: LOW CUT / HIGH CUT = pasa-altos / pasa-bajos de 12 dB/oct (un biquad; `q` = resonancia; no hay `slope` de 24 dB:
// no cabia limpio), LOW SHELF / HIGH SHELF (q = Q de RBJ; 0,707 = pendiente S = 1), BELL, NOTCH. LOW CUT, HIGH CUT y NOTCH
// no usan `gainDb`.
enum class EqType : uint8_t { LowCut, LowShelf, Bell, HighShelf, HighCut, Notch };
constexpr int kEqTypes = 6;
constexpr int kEqBands = 4;
constexpr float kEqMinHz = 20.0f, kEqMaxHz = 20000.0f;
constexpr float kEqMaxDb = 18.0f;
constexpr float kEqMinQ = 0.3f, kEqMaxQ = 10.0f;

struct EqBand {
    bool on = true;
    EqType type = EqType::Bell;
    float freq = 1000.0f;   // Hz, 20..20000
    float gainDb = 0.0f;    // +-18 (no aplica a CUT / NOTCH)
    float q = 1.0f;         // 0,3..10
};
// Las cuatro bandas de un canal y su interruptor general (on = false: bypass). Por defecto: B1 LOW SHELF 100 Hz, B2 BELL 400 Hz
// Q 1, B3 BELL 2,5 kHz Q 1, B4 HIGH SHELF 8 kHz; todas a 0 dB y ON (EQ plano).
struct PadEq {
    bool on = true;
    EqBand band[kEqBands];
    PadEq() { setDefaults(); }
    void setDefaults();
    void setDefaultBand(int i);
};

const char* eqTypeId(EqType t);                       // "lowcut" "lowshelf" "bell" "highshelf" "highcut" "notch"
bool eqTypeFromId(const std::string& id, EqType& out);
const char* eqTypeName(EqType t);                     // "LOW CUT"... (tablet)
const char* eqTypeShort(EqType t);                    // "LCUT" "LSH" "BELL" "HSH" "HCUT" "NTCH" (LCD)
inline bool eqTypeHasGain(EqType t) { return t == EqType::LowShelf || t == EqType::Bell || t == EqType::HighShelf; }
// Recorta a rangos validos (NaN -> valor por defecto de la banda).
void eqSanitize(PadEq& e);
// true si el EQ no cambia la senal: en bypass o con todas las bandas apagadas, o BELL / SHELF a 0 dB (|g| <= 0,005) sin CUT ni NOTCH.
bool eqBandNeeded(const EqBand& b);                   // la banda (ya encendida) modifica la senal
bool eqIsFlat(const PadEq& e);
// Coeficientes normalizados (b0 b1 b2 a1 a2; a0 = 1) de la banda a `sampleRate`, en doble precision (funcion pura).
void eqBandCoefs(const EqBand& b, double sampleRate, double out[5]);
// Respuesta compuesta en dB (suma de las bandas necesarias; 0 si esta en bypass) a la frecuencia `hz`.
double eqResponseDb(const PadEq& e, double hz, double sampleRate = 48000.0);

// Procesador del EQ de un canal. Cada banda tiene un biquad estereo (TDF2) cuyos coeficientes se recalculan cada 16 muestras SOLO si
// algo se mueve (ganancia, frecuencia y Q se suavizan ~10 ms). Una banda que entra o sale (ON, bypass, ganancia 0 <-> no 0, cambio
// de TIPO) lo hace con un fundido de ~6 ms entre la senal seca y la filtrada, con el estado del filtro a cero al entrar: sin
// chasquidos. Con el EQ plano (o todas las bandas fuera) process() no hace nada. Sin reservas.
class ParamEq {
public:
    void prepare(int sampleRate);
    void reset();  // borra los estados de los filtros (no los objetivos)
    // Objetivos (se recortan al rango). Con `snap` las bandas necesarias entran ya completas (sin fundido).
    void setTargets(const PadEq& e, bool snap = false);
    // true si alguna banda se procesa ahora o se necesita (el canal del pad debe seguir existiendo).
    bool active() const {
        for (const Band& b : b_)
            if (b.act || b.wanted) return true;
        return false;
    }
    void process(float* buf, int frames);  // estereo intercalado, in situ

private:
    struct Band {
        EqBand tgt;
        EqType curType = EqType::Bell;
        float curFreq = 1000.0f, curGain = 0.0f, curQ = 1.0f;
        bool wanted = false;  // la banda debe sonar (on del canal y de la banda, y no es plana)
        bool act = false;     // coeficientes y estado validos
        float m = 0.0f, mTgt = 0.0f;  // mezcla seco/filtrado y su objetivo
        float c[5] = {1, 0, 0, 0, 0};
        float z[2][2] = {};
    };
    void tick();
    void activate(Band& b);
    void recalc(Band& b);
    void runBand(Band& b, float* p, int n);
    static constexpr int kCtl = 16;
    int rate_ = 48000;
    float coef_ = 0.01f;   // suavizado de ganancia / frecuencia / Q (~10 ms por control)
    float mStep_ = 0.01f;  // paso de la mezcla por muestra (~6 ms)
    int ctl_ = 0;
    Band b_[kEqBands];
};

}  // namespace mk2
