// BEAT FX (M7): efectos ritmicos de actuacion sobre la suma de programas y AUX (contrato: docs/m7-beatfx.md).
//
//   - Historial circular estereo de 8 s con la ENTRADA del BEAT FX; se escribe siempre (una copia de memoria) y se reserva en
//     prepare(). Sin efecto activo, process() solo escribe el historial.
//   - 16 efectos (BeatFxId): repetidores, reverse, tape stop, half, scratch, gates, chop, filtro DJ, echo-out, lo-fi (pagina 1;
//     id == pad) y el DJFX LOOPER (pagina 2, id 16; ver docs/m7-beatfx.md, seccion LOOPER).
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
    Off, Rep4, Rep8, Rep16, Rep32, Rep16T, Rev, TapeStop, Half, Scratch, Gate8, Gate16, Chop, DjFilter, EchoOut, Crush,
    Looper  // pagina 2, pad 2
};
constexpr int kBeatFxCount = 17;  // incluye Off
constexpr int kLooperLenCount = 5;  // 1/16, 1/8, 1/4, 1/2, 1 BAR

const char* beatFxId(BeatFxId fx);    // "rep8"
const char* beatFxName(BeatFxId fx);  // "RPT 1/8" (<= 7 caracteres)
BeatFxId beatFxForPad(int pad);       // pagina 1: 0..15 -> tabla del contrato (fuera de rango: Off)
BeatFxId beatFxForPad2(int pad);      // pagina 2: pad 0 = Off, pad 1 = Looper, el resto vacios (Off)
bool beatFxPad2Used(int pad);         // pagina 2: el pad hace algo (0 y 1)
const char* beatFxLenName(int index);  // longitud del LOOPER: "1/16", "1/8", "1/4", "1/2", "BAR"
int beatFxLenTicks(int index);         // en ticks (960 PPQ): 240, 480, 960, 1920, 3840
// Velocidad del LOOPER (-2..+2) para la posicion del strip x (0..1): lineal a trozos, continua y monotona.
//   x <= 0.24: -2 + 2*x/0.24 (x=0 -> -2, 0.24 -> 0);  0.24..0.26: 0 (zona muerta, parado);
//   0.26..0.5: (x-0.26)/0.24 (-> 1x en el centro);  0.5..1: 1 + 2*(x-0.5) (-> +2).
double looperSpeed(float x);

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
    // LOOPER: longitud del bucle (0..4). Con el LOOPER sonando recaptura en vivo (crossfade de 5 ms entre el bucle viejo y el
    // nuevo, que toma los ultimos L del historial hasta este instante, conserva la velocidad y el strip); si no, vale para el
    // siguiente arranque.
    void setLen(int index);
    int len() const { return lenIdx_; }
    // Frames de la costura del bucle (crossfade ~3 ms) a la frecuencia preparada.
    int looperSeamFrames() const { return xL_; }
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
        // looper: len = L (muestras del bucle), lph = fase 0..L, lv = velocidad suavizada, lbuf = banco del bucle (0/1)
        double lph = 0.0, lv = 1.0;
        int lbuf = 0;
        bool inherit = false;    // arranque por cambio de longitud: conserva lv, cs y ctlUsed del bucle anterior
    };

    void readH(double p, float& l, float& r) const;
    void readHeads(const Voice& v, float& l, float& r) const;
    void stepHeads(Voice& v, double rate) const;
    void jumpHeads(Voice& v, double to, int xfadeSamples) const;
    Voice* startVoice(BeatFxId fx);
    void readLoop(const float* b, double p, int64_t L, float& l, float& r) const;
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
    std::vector<float> lb_[2];   // dos bancos de bucle del LOOPER (cada uno n_ frames estereo; uno por voz viva)
    std::vector<float> echo_;    // delay del echo-out (ne_ frames estereo)
    size_t ne_ = 0, ew_ = 0;
    double edly_ = 0.0;          // retardo actual (muestras), suavizado

    Voice v_[kVoices];
    BeatFxId want_ = BeatFxId::Off;
    float wetTgt_ = 1.0f, wetCur_ = 1.0f;
    float ctlX_ = 0.5f;
    bool ctlTouch_ = false;
    int lenIdx_ = 2;             // longitud del LOOPER (1/4)

    // Constantes dependientes de la frecuencia de muestreo
    float envIn_ = 0.0f, envOut_ = 0.0f, envOutEcho_ = 0.0f, gateStep_ = 0.0f, kCtl_ = 0.0f, kRate_ = 0.0f, kScr_ = 0.0f, kLv_ = 0.0f;
    int xf10_ = 0;
    int xL_ = 1;                 // costura del bucle (3 ms)
    double lagLimit_ = 0.0;
};

}  // namespace mk2
