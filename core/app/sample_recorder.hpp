// Grabador de samples (REC IN, M4): captura de una entrada de audio (AudioInput) o del master del Engine
// (RESAMPLE) a un buffer, y lo convierte en un Sample (recorte, normalizado, fades).
//
// Hilos
//   - Captura (tiempo real, del AudioInput): onCapture() mide los picos, escribe en el anillo de entrada y en el del
//     monitor. Solo atomics y colas SPSC preasignadas: sin reservas ni locks.
//   - Audio de salida: mixMonitor() (monitor de entrada) y Engine::process() (tap del master) -> colas SPSC.
//   - Grabador (hilo propio, se crea al primer uso): abre/cierra la entrada, vacia los anillos, ejecuta la maquina de
//     estados (umbral, compas, duracion), reserva el buffer AL ARMAR y procesa la toma. Nunca ocurre en tiempo real.
//   - Cualquier otro hilo: arm/stopAndSave/cancel/status/peaks (mutex mu_ corto). Orden de locks del Groovebox:
//     ctlMu -> mu_. El grabador NUNCA toma ctlMu con mu_ cogido: los callbacks (Callbacks) se llaman sin mu_.
//
// La grabacion se guarda a la frecuencia de la fuente (la del dispositivo de entrada o la del Engine).
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "mk2/audio_input.hpp"
#include "mk2/engine/audio_ring.hpp"
#include "mk2/engine/engine.hpp"
#include "mk2/engine/sample.hpp"

namespace mk2::app {

enum class RecSrc { Input, Resample };
enum class RecMode { Now, Thresh, Sync };
enum class RecState { Idle, Armed, Recording, Processing, Done, Error };

constexpr int kRecMaxSeconds = 300;  // limite de una toma (5 min)
constexpr int kRecLenCount = 7;      // FREE, 1/2, 1, 2, 4, 8, 16 compases
constexpr int kRecPreRollMs = 10;    // THRESH: audio guardado antes de superar el umbral
constexpr int kRecFadeMs = 2;        // fade en los bordes
constexpr float kRecNormDb = -1.0f;

// Compases de la duracion `idx` (0 = FREE).
double recLenBars(int idx);
const char* recStateId(RecState s);

struct RecParams {
    RecSrc src = RecSrc::Input;
    int devIdx = 0;  // posicion en la lista de dispositivos
    int devId = 0;   // id real (0 = por defecto): va a InputConfig::deviceId
    int gainDb = 0;  // -24..24
    bool stereo = true;
    RecMode mode = RecMode::Now;
    int threshDb = -24;  // -60..0
    int lenIdx = 0;
    bool countIn = false;
    bool monitor = false;
    int monVolDb = -12;  // -60..0
    int dest = -1;       // slot absoluto; -1 = automatico
    bool trim = true, norm = true;
};

struct RecStatus {
    RecState state = RecState::Idle;
    std::string error;
    std::string note;         // aviso de una toma terminada ("LIMITE 5 MIN", "ENTRADA PERDIDA")
    float peakL = 0.0f, peakR = 0.0f;
    double seconds = 0.0;     // duracion grabada
    double maxSeconds = 300;  // duracion reservada (la de `len` o 5 min)
    bool inputOpen = false;
    std::uint64_t dropped = 0;  // frames perdidos por desbordamiento de los anillos
};

// Procesa una toma: recorta el silencio inicial y final por debajo de trimLin (si trim), normaliza el pico a
// `normLin` (si norm), aplica fades de kRecFadeMs en los bordes. `blocks` se consume (se libera a medida que se copia).
std::shared_ptr<Sample> recProcessTake(std::vector<std::vector<float>>& blocks, std::size_t blockFrames,
                                       std::size_t frames, int channels, int rate, bool trim, float trimLin,
                                       bool norm, float normLin);

class SampleRecorder {
public:
    struct Callbacks {
        std::function<void()> onStart;  // la grabacion empezo
        // La toma esta lista: el Groovebox la asigna al slot `dest`. true = hecho; si no, `err` dice por que.
        std::function<bool(std::shared_ptr<Sample>, int dest, std::string& err)> onFinish;
        std::function<void(bool saved)> onEnd;  // fin de la toma (guardada, cancelada o con error)
    };

    explicit SampleRecorder(Engine& eng);
    ~SampleRecorder();
    SampleRecorder(const SampleRecorder&) = delete;
    SampleRecorder& operator=(const SampleRecorder&) = delete;

    void shutdown();  // para el hilo y cierra la entrada; idempotente

    void setAudioInput(std::shared_ptr<audio::AudioInput> in);
    void setPermission(bool granted);
    bool permission() const;
    void setCallbacks(Callbacks cb);

    // Parametros "vivos" (ganancia, monitor, umbral, dispositivo, canales) y si la pagina REC IN esta abierta (con INPUT
    // la entrada se abre mientras la pagina esta abierta o hay una toma, para los medidores).
    void setLive(const RecParams& p, bool pageOpen);

    // Arma una toma con estos parametros (congelados). `immediate`: SYNC sin transporte en marcha ni cuenta previa =
    // empezar ya. false = error inmediato (state() == Error y error()). Solo desde Idle/Done/Error.
    bool arm(const RecParams& p, int destSlot, bool immediate, double bpm);
    void stopAndSave();  // Recording -> Processing -> Done; Armed -> cancela
    void cancel();       // Armed/Recording -> Idle sin guardar (Processing no se cancela)
    void clearResult();  // Done/Error -> Idle
    void fail(const std::string& message);  // Armed/Recording -> Error (p. ej. sin servicio en primer plano)
    bool inputTakeActive() const;           // hay una toma INPUT armada o grabando

    RecState state() const { return static_cast<RecState>(state_.load(std::memory_order_acquire)); }
    RecStatus status() const;
    // Onda 0..1 de lo grabado hasta ahora (o de la toma terminada), repartida en `buckets`. false si no hay toma.
    bool peaks(int buckets, std::vector<float>& out) const;
    int lastSlot() const { return lastSlot_.load(); }
    // Pruebas: espera a que el grabador haya vaciado los anillos y atendido los comandos pendientes.
    bool waitIdle(int timeoutMs);

    // --- Tiempo real ---
    void onCapture(const float* in, int frames, int channels);
    // Suma la entrada (por monVol) a `out` (estereo intercalado). Hilo de audio de salida.
    void mixMonitor(float* out, int frames, int outRate);

private:
    struct Take;
    struct Hist;
    void ensureThread();
    void loop();
    void step(std::unique_lock<std::mutex>& lk);
    void manageInput(std::unique_lock<std::mutex>& lk);
    void handleCmd(std::unique_lock<std::mutex>& lk);
    void drain(std::unique_lock<std::mutex>& lk);
    void onChunk(const float* st, std::size_t n, std::uint64_t pos);
    void beginRecordingAt(std::uint64_t startAbs, std::uint64_t endAbs);
    void appendTake(const float* st, std::size_t n);
    void finishTake(bool limit);
    void abortLocked(bool notify);
    void setErrorLocked(const std::string& m);
    void process(std::unique_lock<std::mutex>& lk);
    bool wantInputLocked() const;
    void setState(RecState s) { state_.store(static_cast<int>(s), std::memory_order_release); }

    Engine& eng_;

    // ---- compartido con el hilo de captura / audio (atomics y colas) ----
    StereoRing ring_;   // captura -> grabador
    StereoRing mon_;    // captura -> monitor (hilo de audio)
    std::atomic<float> gain_{1.0f};
    std::atomic<float> monGain_{0.25f};
    std::atomic<bool> monOn_{false};
    std::atomic<float> peakL_{0.0f}, peakR_{0.0f};
    std::atomic<float> decayK_{0.0f};  // por frame
    std::atomic<int> inRate_{0};
    std::atomic<bool> syncWait_{false};
    std::atomic<std::uint32_t> armBar_{0};
    std::atomic<std::uint64_t> syncPos_{0};
    std::atomic<std::uint32_t> syncSeq_{0};
    std::atomic<int> state_{0};
    std::atomic<int> lastSlot_{-1};

    // ---- estado del monitor (solo hilo de audio) ----
    // El remuestreador lineal conserva entre bloques los frames ya leidos y aun no consumidos (monCarry_, como mucho 4;
    // en la practica <= 2) y la posicion fraccionaria `monPos_` (en frames, relativa al primero de ellos, siempre >= 0).
    bool monPrimed_ = false;
    double monPos_ = 0.0;
    float monCarry_[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    std::size_t monCarryN_ = 0;
    std::vector<float> monScratch_;

    // ---- protegido por mu_ ----
    mutable std::mutex mu_;
    std::condition_variable cv_, idleCv_;
    std::thread thread_;
    bool run_ = false;
    bool stepping_ = false;
    std::shared_ptr<audio::AudioInput> input_;
    bool permission_ = true;
    Callbacks cb_;
    RecParams live_, cfg_;
    bool pageOpen_ = false;
    int dest_ = -1;
    bool immediate_ = false;
    double bpm_ = 0.0;  // BPM al armar (para `len`)
    enum class Cmd { None, Arm, Stop, Cancel, Clear } cmd_ = Cmd::None;
    std::string error_;
    bool inputOpen_ = false;
    int openDevId_ = 0;
    std::string openFailSig_;  // firma (dev) del ultimo fallo de apertura: no se reintenta hasta que cambie
    int srcRate_ = 48000;
    std::uint64_t pos_ = 0;       // posicion absoluta del siguiente frame a leer de la fuente activa
    std::uint32_t seqSeen_ = 0;
    bool syncKnown_ = false;
    std::uint64_t syncStart_ = 0;
    std::unique_ptr<Take> take_;
    std::unique_ptr<Hist> hist_;
    std::vector<float> scratch_;
    std::vector<float> donePeaks_;  // picos de la toma terminada
    double doneSeconds_ = 0.0;
    bool evStart_ = false, evEnd_ = false, evSaved_ = false;
    bool needProcess_ = false;
    bool limitHit_ = false;
    std::string note_;
};

}  // namespace mk2::app
