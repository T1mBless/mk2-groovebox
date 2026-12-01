// BEAT FX (M7): efectos ritmicos de actuacion sobre la suma de programas y AUX (contrato: docs/m7-beatfx.md).
//
//   - Historial circular estereo de 8 s con la ENTRADA del BEAT FX; se escribe siempre (una copia de memoria) y se reserva en
//     prepare(). Sin efecto activo, process() solo escribe el historial.
//   - 15 efectos (BeatFxId): repetidores, reverse, tape stop, half, scratch, gates, chop, filtro DJ, echo-out y lo-fi.
//   - Entrar, salir o cambiar de efecto = crossfade de 5 ms (el echo-out sale en 50 ms). Hasta kVoices efectos conviven
//     mientras se desvanecen.
//   - Lecturas a velocidad variable: Hermite de 4 puntos sobre el historial, nunca mas alla de lo escrito; si la lectura
//     queda a mas de ~8 s se resincroniza con un crossfade de 10 ms.
//   - Las rejillas (gate, chop, half...) siguen FxContext::tick (posicion del transporte o reloj interno con el transporte
//     parado) y el tempo en vivo; el estado avanza por muestra, asi que la salida no depende del troceo.
//   - Hilo de audio: sin reservas, locks ni excepciones. start/stop/setWet/setCtl se llaman desde el hilo de audio (el Engine
//     los ejecuta en su muestra por la cola de comandos).
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "mk2/engine/fx.hpp"
#include "mk2/engine/svf.hpp"

namespace mk2 {

enum class BeatFxId : uint8_t {
    Off, Rep4, Rep8, Rep16, Rep32, Rep16T, Rev, TapeStop, Half, Scratch, Gate8, Gate16, Chop, DjFilter, EchoOut, Crush
};
constexpr int kBeatFxCount = 16;

const char* beatFxId(BeatFxId fx);    // "rep8"
const char* beatFxName(BeatFxId fx);  // "RPT 1/8" (<= 7 caracteres)
BeatFxId beatFxForPad(int pad);       // 0..15 -> tabla del contrato (fuera de rango: Off)

class BeatFx {
public:
    static constexpr int kVoices = 4;
    static constexpr double kHistorySeconds = 8.0;

    BeatFx();
    // Con el audio detenido: reserva el historial (8 s) y el delay del echo; deja todo en reposo.
    void prepare(int sampleRate);
    // Vuelve a reposo (sin efectos, historial a cero, wet 1). No reserva.
    void reset();

    // Hilo de audio. start sustituye al efecto activo con un crossfade; Off equivale a stop().
    void start(BeatFxId fx);
    void stop();
    void setWet(float wet);                  // 0..1
    void setCtl(float x, bool touching);     // 0..1
    BeatFxId active() const { return want_; }  // ultimo efecto pedido (Off si nada)
    bool idle() const;                         // sin voces: process solo escribe el historial

    // En el sitio: lee `io` (estereo intercalado), lo copia al historial y lo sustituye por la salida.
    void process(float* io, int frames, const FxContext& ctx);

    size_t historyFrames() const { return n_; }

private:
    struct Voice {
        bool used = false, fresh = false, leaving = false;
        BeatFxId id = BeatFxId::Off;
        float env = 0.0f, envStep = 0.0f;
        int64_t n = 0;       // muestras desde el inicio del efecto
        double s0 = 0.0;     // indice absoluto de la primera muestra del efecto
        // Cabezal de lectura (dos cabezales durante un crossfade de resincronizacion)
        double posA = 0.0, posB = 0.0;
        float xf = 0.0f, xfStep = 0.0f;
        bool xfing = false;
        // Estado de cada efecto
        int64_t len = 0, k = 0;  // rep: longitud y posicion en el bucle; scratch: periodo
        double rate = 1.0;       // tape stop: velocidad
        double sp = 0.0;         // scratch: posicion suavizada
        int64_t barIdx = 0;      // half: compas del ultimo resync
        int64_t slotIdx = 0, sliceN = 0, eS = 0;  // chop
        double slicePos = 0.0, chopBase = 0.0;
        uint32_t rng = 0;
        float gate = 1.0f;
        float cs = 0.0f;         // ctl suavizado (con el valor por defecto del efecto si no se ha tocado)
        bool ctlUsed = false;
        int cnt = 0;
        SvfState sv[2];
        SvfCoef co;
        FilterType ft = FilterType::LP;
        float held[2] = {0.0f, 0.0f};  // lo-fi
        double ph = 1.0, phStep = 1.0;
        float lev = 32.0f;
        float dryG = 1.0f, dryStep = 0.0f, lp[2] = {0.0f, 0.0f};  // echo
    };

    void readH(double p, float& l, float& r) const;
    void readHeads(const Voice& v, float& l, float& r) const;
    void stepHeads(Voice& v, double rate) const;
    void jumpHeads(Voice& v, double to, int xfadeSamples) const;
    void initVoice(Voice& v, double tps);
    void voiceSample(Voice& v, float xl, float xr, double tick, double tps, float& yl, float& yr);
    void writeOnly(const float* io, int frames);
    void makeLeaving(Voice& v);
    float ctlDefault(BeatFxId id) const;

    int rate_ = 0;
    size_t n_ = 0;               // frames del historial
    std::vector<float> hist_;    // n_ * 2
    int64_t wc_ = 0;             // muestras escritas (indice absoluto de la siguiente); empieza en n_ (historial a cero)
    size_t w_ = 0;               // posicion de escritura en el circular
    std::vector<float> echo_;    // delay del echo-out (ne_ frames estereo)
    size_t ne_ = 0, ew_ = 0;
    double edly_ = 0.0;          // retardo actual (muestras), suavizado

    Voice v_[kVoices];
    BeatFxId want_ = BeatFxId::Off;
    float wetTgt_ = 1.0f, wetCur_ = 1.0f;
    float ctlX_ = 0.5f;
    bool ctlTouch_ = false;

    // Constantes dependientes de la frecuencia de muestreo
    float envIn_ = 0.0f, envOut_ = 0.0f, envOutEcho_ = 0.0f, gateStep_ = 0.0f, kCtl_ = 0.0f, kRate_ = 0.0f, kScr_ = 0.0f;
    int xf10_ = 0;
    double lagLimit_ = 0.0;
};

}  // namespace mk2
