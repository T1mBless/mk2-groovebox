// Efectos del mezclador (M6): DELAY, REVERB, FILTER, VINYL y COMP.
//
// Contrato: docs/m6-mixer-fx.md (secciones 2 y 3). Solo cabecera + fx.cpp; sin dependencias de plataforma.
//
// FxUnit procesa audio estéreo intercalado. Todos los búferes se reservan en prepare(); process() no reserva,
// no bloquea, no hace E/S ni lanza excepciones. El resultado NO depende de cómo se trocee el bloque: todos los
// suavizados son por muestra y los recálculos de coeficientes usan un contador de muestras propio de la unidad.
//
// Modos:
//   - envío (insert = false): salida = efecto * mix (100 % húmedo escalado por mix). Con tipo OFF la salida es
//     silencio y no cuesta nada.
//   - insert (insert = true): salida = entrada * (1 - mix) + efecto * mix. Con tipo OFF es un paso directo.
// Cambio de tipo: fade out de ~8 ms del efecto actual, reinicio del estado del nuevo y fade in de ~8 ms.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "mk2/engine/svf.hpp"

namespace mk2 {

enum class FxType : uint8_t { Off, Delay, Reverb, Filter, Vinyl, Comp };  // ids: off delay reverb filter vinyl comp
constexpr int kFxUnits = 3;  // 0 = A, 1 = B, 2 = MASTER
constexpr int kFxParams = 4;

struct FxParams {
    FxType type = FxType::Off;
    float p[kFxParams] = {0.5f, 0.5f, 0.5f, 0.5f};  // normalizados 0..1
    float mix = 1.0f;                                // 0..1
};

FxParams fxDefaults(FxType t);          // valores de arranque de cada tipo (mix = 1)
const char* fxTypeId(FxType t);         // "delay"...
bool fxTypeFromId(const std::string& id, FxType& out);
const char* fxTypeName(FxType t);       // "DELAY"... (LCD y tablet)
const char* fxParamName(FxType t, int i);  // "TIME", "FDBK"... (maximo 5 caracteres; "" si no existe)
std::string fxParamText(FxType t, int i, float v, double bpm);  // "1/8D", "45%", "2.4s", "LP"...
int fxParamSteps(FxType t, int i);      // 0 = continuo; N = parametro escalonado de N valores

// Contexto temporal de un bloque: tempo y posicion del cabezal para el LFO del FILTER.
struct FxContext {
    double bpm = 120.0;
    double tick = 0.0;            // ticks (960 por negra) en la primera muestra del bloque
    double ticksPerSample = 0.0;  // avance de `tick` por muestra
};

class FxUnit {
public:
    FxUnit();
    // Con el audio detenido: reserva todos los búferes y deja la unidad en OFF y silenciosa.
    void prepare(int sampleRate, int maxBlockFrames);
    void setInsert(bool insert) { insert_ = insert; }
    bool insert() const { return insert_; }
    // Hilo de audio (o con el audio parado). `immediate` salta el fade del cambio de tipo.
    void setParams(const FxParams& p, bool immediate = false);
    // Borra el estado interno del efecto actual (colas, filtros); conserva los parametros.
    void reset();
    // Tipo que suena ahora (durante un cambio sigue siendo el antiguo hasta acabar el fade out).
    FxType type() const { return type_; }
    // true si hay algo que procesar (tipo != OFF o un cambio en curso).
    bool active() const { return prepared_ && (type_ != FxType::Off || switching_); }
    // Procesa `frames` frames estéreo intercalados. `in` y `out` pueden ser el mismo puntero.
    void process(const float* in, float* out, int frames, const FxContext& ctx);

private:
    static constexpr int kCtlPeriod = 16;  // muestras entre recalculos de coeficientes
    static constexpr int kRevLines = 8;

    void setupType(FxType t);
    void updateCtl(const FxContext& ctx, double tick);
    inline void tickDelay(float l, float r, float& wl, float& wr);
    inline void tickReverb(float l, float r, float& wl, float& wr);
    inline void tickFilter(float l, float r, float& wl, float& wr);
    inline void tickVinyl(float l, float r, float& wl, float& wr);
    inline void tickComp(float l, float r, float& wl, float& wr);

    bool prepared_ = false;
    bool insert_ = false;
    int rate_ = 48000;
    float rateF_ = 48000.0f;
    uint32_t rng_ = 0x2545F491u;

    // Parametros
    FxType type_ = FxType::Off;
    FxType pendingType_ = FxType::Off;
    bool switching_ = false;       // fade out en curso hacia pendingType_
    FxParams pend_;                // parametros del tipo pendiente
    float tgt_[kFxParams] = {};    // objetivo normalizado del tipo actual
    float cur_[kFxParams] = {};    // valor suavizado
    float mixTgt_ = 1.0f, mixCur_ = 1.0f;
    float fade_ = 0.0f;            // 0..1 (ganancia de fade del efecto)
    float fadeStep_ = 0.0f;
    float pCoef_ = 0.0f;           // suavizado de parametros (~10 ms)
    int ctlLeft_ = 0;

    // --- DELAY ---
    std::vector<float> dBuf_[2];
    int dSize_ = 0, dW_ = 0;
    float dTime_ = 1.0f;           // retardo suavizado en muestras
    float dTimeTgt_ = 1.0f;
    bool dTimeInit_ = false;
    float dGlide_ = 0.0f;
    float dFb_ = 0.0f, dLpA_ = 1.0f, dPing_ = 0.0f;
    float dLp_[2] = {0, 0};

    // --- REVERB ---
    std::vector<float> rBuf_;      // todas las lineas seguidas
    int rOff_[kRevLines] = {}, rSize_[kRevLines] = {}, rW_[kRevLines] = {};
    float rLen_[kRevLines] = {};   // retardo nominal (muestras)
    float rPh_[kRevLines] = {}, rInc_[kRevLines] = {};
    float rDepth_ = 0.0f;
    float rG_[kRevLines] = {}, rLp_[kRevLines] = {};
    float rDamp_ = 0.0f, rWidth_ = 0.0f;
    std::vector<float> pdBuf_;
    int pdSize_ = 0, pdW_ = 0;
    float pdTime_ = 0.0f, pdTgt_ = 0.0f;
    std::vector<float> apBuf_[2];
    int apSize_[2] = {}, apW_[2] = {};
    float rDc_[2] = {0, 0};

    // --- FILTER ---
    SvfCoef fC_;
    SvfState fS_[2];
    FilterType fType_ = FilterType::LP;
    float fLfoPer_ = 0.0f;         // periodo en ticks (0 = sin LFO)

    // --- VINYL ---
    std::vector<float> vBuf_[2];
    int vSize_ = 0, vW_ = 0;
    float vWowPh_ = 0.0f, vFlutPh_ = 0.0f, vWowInc_ = 0.0f, vFlutInc_ = 0.0f;
    float vWowD_ = 0.0f, vFlutD_ = 0.0f;
    uint32_t vThr_ = 0;            // umbral de 32 bits de un evento de crackle por muestra
    float vAmp_ = 0.0f;
    float vCr_[2] = {0, 0};
    float vHissLp_[2] = {0, 0}, vRumLp_[2] = {0, 0};
    float vRumA_ = 0.0f, vHissA_ = 0.0f;
    SvfCoef vHpC_, vLpC_;
    SvfState vHp_[2], vLp_[2];
    float vAge_ = 0.0f, vSatK_ = 1.0f, vCompThr_ = 0.0f, vCompSlope_ = 0.0f, vEnv_ = 0.0f;

    // --- COMP ---
    float cThrDb_ = 0.0f, cSlope_ = 0.0f, cMakeup_ = 1.0f;
    float cAtk_ = 0.0f, cRel_ = 0.0f, cEnv_ = 0.0f;
};

}  // namespace mk2
