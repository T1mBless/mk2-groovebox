// BEAT FX (M7): efectos ritmicos de actuacion sobre la suma de programas y AUX (contrato: docs/m7-beatfx.md).
//
//   - Historial circular estereo de 8 s con la ENTRADA del BEAT FX; se escribe siempre (una copia de memoria) y se reserva en
//     prepare(). Sin efecto activo, process() solo escribe el historial.
//   - 16 efectos (BeatFxId): repetidores, reverse, tape stop, half, scratch, gates, chop, filtro DJ, echo-out, lo-fi (pagina 1;
//     id == pad), el DJFX LOOPER (pagina 2, id 16; ver docs/m7-beatfx.md, seccion LOOPER) y 14 efectos de actuacion mas
//     (pagina 2, pads 3..16, ids 17..30: pitch stutter, talkbox, flanger, phaser, autopan, riser, down lift, backspin, gate
//     de 16 pasos, octava, ring mod, freeze, roll).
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
    Looper,  // pagina 2, pad 2
    // Pagina 2, pads 3..16 (id = 15 + pad, pad 1..16): efectos de "pulsar y sonar", cada uno con su movimiento automatico al tempo
    PStutUp, PStutDn, Talkbox, Flanger, Phaser, AutoPan, Riser, DownLift, BackSpin, StGate, OctUp, RingMod, Freeze, BeatRoll
};
constexpr int kBeatFxCount = 31;  // incluye Off
constexpr int kLooperLenCount = 5;  // 1/16, 1/8, 1/4, 1/2, 1 BAR

// M7.2: categoria de cada efecto. TIEMPO (leen el historial o cambian la velocidad de lectura): 1 ranura. PROC (procesan la
// senal que les llega): 3 ranuras. La cadena es TIEMPO -> PROC en orden fijo (beatFxOrder).
enum class BeatFxCategory : uint8_t { Time, Proc };
constexpr int kBeatFxProcSlots = 3;
BeatFxCategory beatFxCategory(BeatFxId fx);
// Orden en la cadena: 0 = TIEMPO; PROC: 1 filtros (djflt, talk), 2 modulacion (flang, phase, ring, oct), 3 gate y pan (gate8,
// gate16, sgate, apan), 4 color (crush), 5 echo (siempre el ultimo). Off: 0.
int beatFxOrder(BeatFxId fx);
// Ids de una mascara de efectos en el orden de la cadena (TIEMPO y luego PROC por orden; a igual orden, por id). Solo para el
// hilo de control (reserva).
std::vector<int> beatFxChainIds(uint32_t mask);

const char* beatFxId(BeatFxId fx);    // "rep8"
const char* beatFxName(BeatFxId fx);  // "RPT 1/8" (<= 7 caracteres)
BeatFxId beatFxForPad(int pad);       // pagina 1: 0..15 -> tabla del contrato (fuera de rango: Off)
BeatFxId beatFxForPad2(int pad);      // pagina 2: pad 0 = Off, pad 1 = Looper, pads 2..15 = ids 17..30 (id = 15 + pad); fuera de rango: Off
bool beatFxPad2Used(int pad);         // pagina 2: el pad hace algo (0..15)
const char* beatFxLenName(int index);  // longitud del LOOPER: "1/16", "1/8", "1/4", "1/2", "BAR"
int beatFxLenTicks(int index);         // en ticks (960 PPQ): 240, 480, 960, 1920, 3840
// Velocidad del LOOPER (-2..+2) para la posicion del strip x (0..1): lineal a trozos, continua y monotona.
//   x <= 0.24: -2 + 2*x/0.24 (x=0 -> -2, 0.24 -> 0);  0.24..0.26: 0 (zona muerta, parado);
//   0.26..0.5: (x-0.26)/0.24 (-> 1x en el centro);  0.5..1: 1 + 2*(x-0.5) (-> +2).
double looperSpeed(float x);

class BeatFx {
public:
    static constexpr int kVoices = 8;  // 1 TIEMPO + 3 PROC activos, mas los que se desvanecen
    static constexpr double kHistorySeconds = 8.0;

    BeatFx();
    // Con el audio detenido: reserva el historial (8 s) y el delay del echo; deja todo en reposo.
    void prepare(int sampleRate);
    // Vuelve a reposo (sin efectos, historial a cero, wet 1). No reserva.
    void reset();

    // Hilo de audio. Con multi (por defecto): un TIEMPO sustituye al TIEMPO activo; un PROC entra en una ranura libre o, si
    // hay 3, sustituye al PROC mas antiguo (crossfade de 5 ms). Sin multi, cada start sustituye a todo. Off equivale a stopAll().
    void start(BeatFxId fx);
    void stop(BeatFxId fx);   // saca ese efecto concreto
    void stopAll();           // saca todos
    void setMulti(bool on) { multi_ = on; }
    bool multi() const { return multi_; }
    uint32_t activeMask() const;  // bit id por cada efecto activo (no los que se desvanecen)
    void setWet(float wet);                  // 0..1
    void setCtl(float x, bool touching);     // 0..1
    // LOOPER: longitud del bucle (0..4). Con el LOOPER sonando recaptura en vivo (crossfade de 5 ms entre el bucle viejo y el
    // nuevo, que toma los ultimos L del historial hasta este instante, conserva la velocidad y el strip); si no, vale para el
    // siguiente arranque.
    void setLen(int index);
    int len() const { return lenIdx_; }
    // Frames de la costura del bucle (crossfade ~3 ms) a la frecuencia preparada.
    int looperSeamFrames() const { return xL_; }
    BeatFxId active() const { return want_; }  // ultimo efecto pedido que sigue activo (Off si nada)
    BeatFxId last() const { return want_; }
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
        uint32_t seq = 0;        // orden de arranque (el mayor = ultimo pulsado)
        float cx = 0.5f;         // strip que ve este efecto (solo el ultimo pulsado lo sigue)
        bool ct = false;
        bool inherit = false;    // arranque por cambio de longitud: conserva lv, cs y ctlUsed del bucle anterior
        // Pagina 2 (pads 3..16)
        double pr = 0.0;         // progreso (0..1 en riser/down/roll) o ticks transcurridos (backspin)
        int64_t j = 0;           // pstut: repeticion; roll: etapa
        float pan = 0.0f, gL = 1.0f, gR = 1.0f;   // autopan
        float ff[3] = {0.0f, 0.0f, 0.0f};         // talkbox: formantes suavizados
        SvfState fs[6];                           // talkbox: 3 bandas x 2 canales
        SvfCoef fc[3];
        float eIn = 0.0f, eOut = 0.0f, gN = 1.0f; // talkbox: seguidores de nivel y ganancia de normalizacion
        float apz[2][8] = {{0}, {0}};             // phaser: estados de los 8 all-pass
        float apc = 0.0f, fbv[2] = {0.0f, 0.0f};  // phaser: coeficiente y realimentacion
        double gph[2] = {0.0, 0.5}, gl[2] = {0.0, 0.0};  // oct: fase y retardo de los 2 granos
        int32_t grb[4] = {0, 0, 0, 0}, grc[4] = {0, 0, 0, 0}, grl[4] = {1, 1, 1, 1};  // freeze: base, cuenta y longitud de los 4 granos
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
    void recomputeLast();
    void readRing(const float* b, int mask, double p, float& l, float& r) const;
    float ctlDefault(BeatFxId id) const;
    float sinTab(double phase) const;  // sin(2*pi*phase), tabla de 1024 con interpolacion lineal

    int rate_ = 0;
    size_t n_ = 0;               // frames del historial
    std::vector<float> hist_;    // n_ * 2
    int64_t wc_ = 0;             // muestras escritas (indice absoluto de la siguiente); empieza en n_ (historial a cero)
    size_t w_ = 0;               // posicion de escritura en el circular
    std::vector<float> lb_[2];   // dos bancos de bucle del LOOPER (cada uno n_ frames estereo; uno por voz viva)
    std::vector<float> echo_;    // delay del echo-out (ne_ frames estereo)
    size_t ne_ = 0, ew_ = 0;
    double edly_ = 0.0;          // retardo actual (muestras), suavizado
    static constexpr int kDlN = 2048;  // flanger: frames del delay por voz (potencia de 2)
    std::vector<float> dl_;      // flanger: kVoices * kDlN frames estereo
    std::vector<float> snap_;    // freeze: kVoices * snapN_ frames estereo (instantanea de 0,4 s)
    int snapN_ = 0;
    std::vector<float> sinT_;    // 1025 puntos de sin

    Voice v_[kVoices];
    BeatFxId want_ = BeatFxId::Off;
    bool multi_ = true;
    uint32_t seqCtr_ = 0, lastSeq_ = 0;
    static constexpr int kOctN = 8192;  // OCT UP: anillo de entrada por voz (frames, potencia de 2)
    std::vector<float> ob_;      // OCT UP: kVoices * kOctN frames estereo
    float wetTgt_ = 1.0f, wetCur_ = 1.0f;
    float ctlX_ = 0.5f;
    bool ctlTouch_ = false;
    int lenIdx_ = 2;             // longitud del LOOPER (1/4)

    // Constantes dependientes de la frecuencia de muestreo
    float envIn_ = 0.0f, envOut_ = 0.0f, envOutEcho_ = 0.0f, gateStep_ = 0.0f, kCtl_ = 0.0f, kRate_ = 0.0f, kScr_ = 0.0f, kLv_ = 0.0f;
    float kFm_ = 0.0f, kE_ = 0.0f, kG_ = 0.0f;  // talkbox: glide de formantes, seguidor de nivel, ganancia
    int xf10_ = 0;
    int xL_ = 1;                 // costura del bucle (3 ms)
    double lagLimit_ = 0.0;
};

}  // namespace mk2
