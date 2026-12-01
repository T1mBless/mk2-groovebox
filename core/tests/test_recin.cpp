// Pruebas de REC IN (grabacion de samples) con una AudioInput FALSA que inyecta senales conocidas.
// NUNCA se abre un microfono real: la entrada es siempre FakeInput.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "mk2/app/groovebox.hpp"
#include "mk2/app/lcd_c.hpp"
#include "mk2/audio_input.hpp"
#include "mk2/engine/sample.hpp"
#include "mk2/framebuffer.hpp"
#include "mk2/protocol.hpp"
#include "mk2/transport.hpp"

using namespace mk2;

// Contador de reservas del hilo de pruebas (el que hace de hilo de audio / de captura).
static std::atomic<bool> g_countAllocs{false};
static std::atomic<long> g_allocCount{0};
static thread_local bool t_countHere = false;
void* operator new(std::size_t n) {
    if (t_countHere && g_countAllocs.load(std::memory_order_relaxed)) g_allocCount.fetch_add(1);
    void* p = std::malloc(n ? n : 1);
    if (!p) throw std::bad_alloc();
    return p;
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void* operator new[](std::size_t n) { return operator new(n); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using mk2::app::Groovebox;
using mk2::app::GrooveboxOptions;
using mk2::app::InputDevice;
using mk2::app::Mode;

namespace {

struct TestCase {
    const char* name;
    void (*fn)();
};
std::vector<TestCase>& registry() {
    static std::vector<TestCase> r;
    return r;
}
struct Registrar {
    Registrar(const char* n, void (*f)()) { registry().push_back({n, f}); }
};
int g_failures = 0;

template <typename T>
std::string repr(const T& v) {
    return std::to_string(static_cast<long long>(v));
}
std::string repr(const std::string& v) { return "\"" + v + "\""; }

}  // namespace

#define TEST(name)                            \
    static void name();                       \
    static Registrar reg_##name(#name, name); \
    static void name()

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            ++g_failures;                                                                \
            std::fprintf(stderr, "%s:%d: CHECK fallo: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                                \
    } while (0)

#define CHECK_EQ(a, b)                                                                      \
    do {                                                                                    \
        const auto& va_ = (a);                                                              \
        const auto& vb_ = (b);                                                              \
        if (!(va_ == vb_)) {                                                                \
            ++g_failures;                                                                   \
            std::fprintf(stderr, "%s:%d: CHECK_EQ fallo: %s == %s\n  izq: %s\n  der: %s\n", \
                         __FILE__, __LINE__, #a, #b, repr(va_).c_str(), repr(vb_).c_str()); \
        }                                                                                   \
    } while (0)

namespace {

constexpr int kRate = 48000;
constexpr int kBlock = 256;

// Entrada falsa: el test hace de hilo de captura llamando a push().
class FakeInput : public audio::AudioInput {
public:
    explicit FakeInput(int rate = kRate) : rate_(rate) {}
    bool start(const audio::InputConfig& cfg, audio::CaptureFn fn) override {
        std::lock_guard<std::mutex> lk(mu_);
        fn_ = std::move(fn);
        running_ = true;
        ++starts;
        lastDev = cfg.deviceId;
        lastChannels = cfg.channels;
        return true;
    }
    void stop() override {
        std::lock_guard<std::mutex> lk(mu_);
        if (running_) ++stops;
        running_ = false;
        fn_ = nullptr;
    }
    bool running() const override {
        std::lock_guard<std::mutex> lk(mu_);
        return running_;
    }
    int sampleRate() const override { return rate_; }
    int channels() const override { return 2; }
    std::string deviceName() const override { return "FAKE"; }
    std::string lastError() const override { return {}; }
    std::uint64_t overruns() const override { return 0; }

    // Entrega frames estereo intercalados al callback (sin reservas: se llama dentro del lock).
    void push(const float* st, int frames) {
        std::lock_guard<std::mutex> lk(mu_);
        if (fn_) fn_(st, frames, 2);
    }
    void push(const std::vector<float>& st) { push(st.data(), static_cast<int>(st.size() / 2)); }

    int starts = 0, stops = 0, lastDev = -1, lastChannels = 0;

private:
    mutable std::mutex mu_;
    audio::CaptureFn fn_;
    bool running_ = false;
    int rate_;
};

class FakeTransport : public MidiTransport {
public:
    bool open(std::string_view) override { return open_ = true; }
    void close() override { open_ = false; }
    bool isOpen() const override { return open_; }
    bool sendShort(std::uint8_t s, std::uint8_t d1, std::uint8_t d2) override {
        shorts.push_back({s, d1, d2});
        return true;
    }
    bool sendSysex(const std::vector<std::uint8_t>& m) override {
        sysex.push_back(m);
        return true;
    }
    void setReceiver(Receiver r) override { rx = std::move(r); }
    std::string lastError() const override { return {}; }
    void inject(std::initializer_list<std::uint8_t> bytes) {
        const std::vector<std::uint8_t> v(bytes);
        if (rx) rx(v.data(), v.size());
    }
    bool open_ = true;
    Receiver rx;
    std::vector<std::array<std::uint8_t, 3>> shorts;
    std::vector<std::vector<std::uint8_t>> sysex;
};

struct Rig {
    explicit Rig(int inRate = kRate) : in(std::make_shared<FakeInput>(inRate)), gb(makeOpts()) {
        gb.prepareAudio(kRate, kBlock, 10.0);
        gb.setAudioInput(in);
    }
    GrooveboxOptions makeOpts() {
        GrooveboxOptions o;
        o.clock = [this] { return clk(); };
        return o;
    }
    std::int64_t clk() const { return 10000000000LL + samples.load() * 1000000000LL / kRate; }
    void advanceMs(int ms) { samples += static_cast<std::int64_t>(ms) * kRate / 1000; }
    // Un bloque de audio de salida; opcionalmente copia el canal izquierdo/derecho a `cap`.
    void render(std::vector<float>* cap = nullptr) {
        gb.renderAudio(buf.data(), kBlock);
        samples += kBlock;
        if (cap) cap->insert(cap->end(), buf.begin(), buf.end());
    }
    // Un bloque de entrada con la senal contador: valor (g + 1) / 4e6 en los dos canales (g = frame global).
    void pushCounter() {
        std::vector<float> st(static_cast<size_t>(kBlock) * 2);
        for (int i = 0; i < kBlock; ++i) st[2 * i] = st[2 * i + 1] = static_cast<float>((gIn + i + 1) / 4.0e6);
        gIn += kBlock;
        in->push(st);
    }
    // `blocks` bloques en sincronia: render y despues entrada (el compas del motor cae en el primer frame del bloque).
    void lockstep(int blocks, std::vector<float>* cap = nullptr, bool counter = true) {
        for (int i = 0; i < blocks; ++i) {
            render(cap);
            if (counter) pushCounter();
            if (++sinceIdle >= 64) {
                gb.recWaitIdle();
                sinceIdle = 0;
            }
        }
        gb.recWaitIdle();
    }
    void down(Button b) { t.inject({0x90, static_cast<std::uint8_t>(b), 127}); }
    void up(Button b) { t.inject({0x80, static_cast<std::uint8_t>(b), 0}); }
    void press(Button b) {
        down(b);
        up(b);
    }
    int lastLed(int cc) const {
        for (auto it = t.shorts.rbegin(); it != t.shorts.rend(); ++it)
            if ((*it)[0] == 0xB0 && (*it)[1] == cc) return (*it)[2];
        return -1;
    }

    std::shared_ptr<FakeInput> in;
    std::atomic<std::int64_t> samples{0};
    std::vector<float> buf = std::vector<float>(kBlock * 2);
    Groovebox gb;
    FakeTransport t;
    std::int64_t gIn = 0;
    int sinceIdle = 0;
};

int fieldIdx(Groovebox& gb, const char* id) {
    const auto pg = gb.page();
    for (size_t i = 0; i < pg.fields.size(); ++i)
        if (pg.fields[i].id == id) return static_cast<int>(i);
    return -1;
}
std::string fieldValue(Groovebox& gb, const char* id) {
    for (const auto& f : gb.page().fields)
        if (f.id == id) return f.value;
    return "<no existe>";
}
void adj(Groovebox& gb, const char* id, int delta) { gb.adjustField(fieldIdx(gb, id), delta, false); }

bool waitState(Groovebox& gb, const char* st, int ms = 10000) {
    for (int i = 0; i < ms / 2; ++i) {
        if (gb.status().recIn.state == st) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
}

// Pagina REC IN abierta, sin recorte ni normalizado (para comparar muestras exactas).
void openRaw(Rig& r) {
    r.gb.setMode(Mode::RecIn);
    adj(r.gb, "trim", -1);
    adj(r.gb, "norm", -1);
    for (int i = 0; i < 1000 && !r.in->running(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    r.gb.recWaitIdle();
}

std::vector<float> constant(int frames, float v) {
    std::vector<float> st(static_cast<size_t>(frames) * 2, v);
    return st;
}
void pushChunks(Rig& r, const std::vector<float>& st, int chunk = 480) {
    const int total = static_cast<int>(st.size() / 2);
    for (int p = 0; p < total; p += chunk) r.in->push(st.data() + 2 * p, std::min(chunk, total - p));
    r.gb.recWaitIdle();
}
// Frame de partida codificado por la senal contador (en la muestra k).
std::int64_t counterStart(const Sample& s, size_t k) {
    return std::llround(static_cast<double>(s.data[k * static_cast<size_t>(s.channels)]) * 4.0e6) - 1 - static_cast<std::int64_t>(k);
}
void fillSlots(Rig& r, int n) {
    auto s = std::make_shared<Sample>();
    s->sampleRate = kRate;
    s->channels = 1;
    s->data.assign(1000, 0.1f);
    for (int i = 0; i < n; ++i) r.gb.loadSampleToSlot(i, s, "x" + std::to_string(i));
}

}  // namespace

// ---------------------------------------------------------------------------
TEST(fields_ids_defaults_status_and_large_deltas_do_not_wrap) {
    Rig r;
    r.gb.setMode(Mode::RecIn);
    const auto pg = r.gb.page();
    const char* ids[] = {"src", "dev", "gain", "ch", "mode", "thresh", "len", "cin", "mon", "monvol", "dest", "trim", "norm", "rec", "undo"};
    CHECK_EQ(pg.fields.size(), static_cast<size_t>(15));
    for (size_t i = 0; i < pg.fields.size() && i < 15; ++i) {
        CHECK_EQ(pg.fields[i].id, std::string(ids[i]));
        CHECK(pg.fields[i].editable);
    }
    CHECK_EQ(pg.title, std::string("REC IN"));
    auto s = r.gb.status().recIn;
    CHECK_EQ(s.state, std::string("idle"));
    CHECK_EQ(s.src, std::string("input"));
    CHECK_EQ(s.ch, std::string("st"));
    CHECK_EQ(s.mode, std::string("now"));
    CHECK_EQ(s.len, std::string("free"));
    CHECK_EQ(s.gain, 0);
    CHECK_EQ(s.thresh, -24);
    CHECK_EQ(s.monvol, -12);
    CHECK(!s.cin && !s.mon && s.trim && s.norm && s.permission);
    CHECK_EQ(s.maxSeconds, 300.0);
    CHECK_EQ(s.lastSlot, -1);
    CHECK_EQ(s.devices.size(), static_cast<size_t>(1));  // sin lista del anfitrion: solo "por defecto"
    CHECK_EQ(s.dev, 0);
    CHECK_EQ(s.dest, 0);  // primer pad vacio del banco actual
    // deltas grandes: se quedan en el extremo (no dan la vuelta)
    adj(r.gb, "len", 3);
    CHECK_EQ(fieldValue(r.gb, "len"), std::string("2 BARS"));
    adj(r.gb, "len", 50);
    CHECK_EQ(fieldValue(r.gb, "len"), std::string("16 BARS"));
    CHECK_EQ(r.gb.status().recIn.len, std::string("16"));
    adj(r.gb, "len", -50);
    CHECK_EQ(fieldValue(r.gb, "len"), std::string("FREE"));
    adj(r.gb, "gain", 99);
    CHECK_EQ(r.gb.status().recIn.gain, 24);
    adj(r.gb, "gain", -99);
    CHECK_EQ(r.gb.status().recIn.gain, -24);
    adj(r.gb, "thresh", 99);
    CHECK_EQ(r.gb.status().recIn.thresh, 0);
    adj(r.gb, "thresh", -99);
    CHECK_EQ(r.gb.status().recIn.thresh, -60);
    adj(r.gb, "mode", 7);
    CHECK_EQ(r.gb.status().recIn.mode, std::string("sync"));
    adj(r.gb, "mode", -7);
    CHECK_EQ(r.gb.status().recIn.mode, std::string("now"));
    adj(r.gb, "src", 5);
    CHECK_EQ(r.gb.status().recIn.src, std::string("resample"));
    adj(r.gb, "src", -5);
    adj(r.gb, "ch", -3);
    CHECK_EQ(r.gb.status().recIn.ch, std::string("mono"));
    adj(r.gb, "cin", 4);
    adj(r.gb, "mon", 4);
    adj(r.gb, "trim", -4);
    adj(r.gb, "norm", -4);
    s = r.gb.status().recIn;
    CHECK(s.cin && s.mon && !s.trim && !s.norm);
    adj(r.gb, "monvol", 99);
    CHECK_EQ(r.gb.status().recIn.monvol, 0);
    // dest automatico: el primer pad vacio del banco; con el banco lleno, el seleccionado
    fillSlots(r, 3);
    CHECK_EQ(r.gb.status().recIn.dest, 3);
    adj(r.gb, "dest", 20);
    CHECK_EQ(r.gb.status().recIn.dest, 23);
    r.gb.fieldDefault(fieldIdx(r.gb, "dest"));
    CHECK_EQ(r.gb.status().recIn.dest, 3);
    CHECK_EQ(fieldValue(r.gb, "dest"), std::string("A04"));
}

TEST(device_list_maps_dev_to_the_real_device_id_and_reopens_the_input) {
    Rig r;
    r.gb.setInputDevices({{0, "Microfono", "builtin"}, {7, "USB IN", "usb_device"}});
    r.gb.setMode(Mode::RecIn);
    r.gb.recWaitIdle();
    for (int i = 0; i < 500 && r.in->starts < 1; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    CHECK_EQ(r.in->starts, 1);
    CHECK_EQ(r.in->lastDev, 0);
    CHECK_EQ(r.in->lastChannels, 2);
    auto s = r.gb.status().recIn;
    CHECK_EQ(s.devices.size(), static_cast<size_t>(2));
    CHECK_EQ(s.devices[1].id, 7);
    CHECK_EQ(s.devices[1].type, std::string("usb_device"));
    adj(r.gb, "dev", 1);
    CHECK_EQ(r.gb.status().recIn.dev, 7);  // `dev` = ID del dispositivo
    CHECK_EQ(fieldValue(r.gb, "dev"), std::string("USB IN"));
    for (int i = 0; i < 500 && r.in->starts < 2; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    CHECK_EQ(r.in->starts, 2);
    CHECK_EQ(r.in->lastDev, 7);
    adj(r.gb, "dev", 9);  // no pasa del ultimo
    CHECK_EQ(r.gb.status().recIn.dev, 7);
    // la lista cambia: se conserva el dispositivo elegido por su id
    r.gb.setInputDevices({{3, "Otro", "wired_headset"}, {7, "USB IN", "usb_device"}});
    CHECK_EQ(r.gb.status().recIn.dev, 7);
    r.gb.setInputDevices({{3, "Otro", "wired_headset"}});  // desaparece: vuelve al primero
    CHECK_EQ(r.gb.status().recIn.dev, 3);
    // al salir de la pagina la entrada se cierra
    r.gb.setMode(Mode::Main);
    r.gb.recWaitIdle();
    for (int i = 0; i < 500 && r.in->running(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    CHECK(!r.in->running());
}

TEST(now_records_n_seconds_and_assigns_to_dest_with_name_and_message) {
    Rig r;
    fillSlots(r, 3);
    openRaw(r);
    r.gb.recArm();
    CHECK(waitState(r.gb, "recording"));
    pushChunks(r, constant(kRate, 0.5f));  // 1 s
    CHECK_EQ(r.gb.status().recIn.seconds, 1.0);
    r.gb.recArm();  // REC de nuevo = parar y guardar
    CHECK(waitState(r.gb, "done"));
    const auto s = r.gb.slotSample(3);
    CHECK(s != nullptr);
    if (s) {
        CHECK_EQ(s->frames(), static_cast<size_t>(kRate));
        CHECK_EQ(s->channels, 2);
        CHECK_EQ(s->sampleRate, kRate);
        CHECK_EQ(s->data[0], 0.0f);                       // fade de entrada
        CHECK(std::fabs(s->data[2 * 24000] - 0.5f) < 1e-6f);
        CHECK_EQ(s->data[2 * (kRate - 1)], 0.0f);         // fade de salida
        CHECK(std::fabs(s->data[2 * 96] - 0.5f) < 1e-6f);  // el fade dura 2 ms (96 frames)
    }
    CHECK_EQ(r.gb.slotName(3), std::string("REC_001"));
    CHECK_EQ(r.gb.status().message, std::string("REC > A04 \xC2\xB7 JOG=EDIT"));
    const auto st = r.gb.status();
    CHECK_EQ(st.recIn.lastSlot, 3);
    CHECK_EQ(st.selectedSlot, 3);
    CHECK_EQ(st.recIn.state, std::string("done"));
    CHECK(st.recIn.undoAvailable);
    // segunda toma: otro nombre y el siguiente pad vacio
    r.gb.recArm();
    CHECK(waitState(r.gb, "recording"));
    pushChunks(r, constant(2400, 0.25f));
    r.gb.recArm();
    CHECK(waitState(r.gb, "done"));
    CHECK_EQ(r.gb.slotName(4), std::string("REC_002"));
    CHECK_EQ(r.gb.slotInfo(4).frames, 2400);
    // mono: mezcla los canales
    adj(r.gb, "ch", -1);
    r.gb.recArm();
    CHECK(waitState(r.gb, "recording"));
    std::vector<float> lr(static_cast<size_t>(2400) * 2);
    for (size_t i = 0; i < lr.size(); i += 2) {
        lr[i] = 0.5f;
        lr[i + 1] = 0.1f;
    }
    pushChunks(r, lr);
    r.gb.recArm();
    CHECK(waitState(r.gb, "done"));
    const auto m = r.gb.slotSample(5);
    CHECK(m && m->channels == 1 && m->data.size() == 2400 && std::fabs(m->data[1200] - 0.3f) < 1e-6f);
}

TEST(thresh_waits_for_the_signal_and_keeps_10ms_of_preroll) {
    Rig r;
    openRaw(r);
    adj(r.gb, "mode", 1);  // THRESH, -24 dB = 0.0631
    r.gb.recArm();
    r.gb.recWaitIdle();
    CHECK_EQ(r.gb.status().recIn.state, std::string("armed"));
    pushChunks(r, constant(kRate / 2, 0.001f));  // medio segundo de silencio
    CHECK_EQ(r.gb.status().recIn.state, std::string("armed"));
    CHECK_EQ(r.gb.status().recIn.seconds, 0.0);
    pushChunks(r, constant(9600, 0.5f));  // llega la senal (0,2 s)
    CHECK_EQ(r.gb.status().recIn.state, std::string("recording"));
    r.gb.recArm();
    CHECK(waitState(r.gb, "done"));
    const auto s = r.gb.slotSample(0);
    CHECK(s != nullptr);
    if (s) {
        CHECK_EQ(s->frames(), static_cast<size_t>(480 + 9600));  // 10 ms previos + la senal
        CHECK(std::fabs(s->data[2 * 300] - 0.001f) < 1e-6f);       // el preroll es silencio
        CHECK(std::fabs(s->data[2 * 481] - 0.5f) < 1e-6f);         // y a continuacion la senal
    }
    // un nivel justo bajo el umbral no dispara
    r.gb.recArm();
    r.gb.recWaitIdle();
    pushChunks(r, constant(kRate / 4, 0.05f));
    CHECK_EQ(r.gb.status().recIn.state, std::string("armed"));
    r.gb.recCancel();
    CHECK_EQ(r.gb.status().recIn.state, std::string("idle"));
}

TEST(sync_input_starts_on_the_bar_and_lasts_len_bars_exactly) {
    Rig r;
    openRaw(r);
    r.gb.setBpm(120.0);  // 1 compas = 96000 frames = 375 bloques
    adj(r.gb, "mode", 2);
    adj(r.gb, "len", 2);  // 1 compas
    r.gb.play();
    r.lockstep(20);  // suena desde el bloque 0; la entrada va en sincronia
    r.gb.recArm();
    r.gb.recWaitIdle();
    CHECK_EQ(r.gb.status().recIn.state, std::string("armed"));
    r.lockstep(375 - 20 + 375 + 50);
    CHECK(waitState(r.gb, "done"));
    const auto s = r.gb.slotSample(0);
    CHECK(s != nullptr);
    if (s) {
        CHECK_EQ(s->frames(), static_cast<size_t>(96000));
        CHECK_EQ(counterStart(*s, 1000), 96000);  // empieza en el inicio del 2o compas
    }
    // len 2 compases: 192000 frames
    adj(r.gb, "len", 1);
    r.gb.recArm();
    r.gb.recWaitIdle();
    r.lockstep(375 * 3 + 40);
    CHECK(waitState(r.gb, "done"));
    const auto s2 = r.gb.slotSample(1);
    CHECK(s2 != nullptr);
    if (s2) {
        CHECK_EQ(s2->frames(), static_cast<size_t>(192000));
        CHECK_EQ(counterStart(*s2, 1000) % 96000, 0);  // empieza en un limite de compas
    }
    // 1/2 compas: 48000 frames (a 120 BPM)
    adj(r.gb, "len", -1);
    adj(r.gb, "len", -1);
    CHECK_EQ(fieldValue(r.gb, "len"), std::string("1/2 BAR"));
    r.gb.recArm();
    r.gb.recWaitIdle();
    r.lockstep(375 + 200);
    CHECK(waitState(r.gb, "done"));
    CHECK_EQ(r.gb.slotInfo(2).frames, 48000);
}

TEST(sync_resample_is_sample_accurate_and_equals_the_engine_output) {
    Rig r;
    r.gb.loadTestKit(0);
    r.gb.setMode(Mode::RecIn);
    adj(r.gb, "src", 1);
    adj(r.gb, "mode", 2);
    adj(r.gb, "len", 2);
    adj(r.gb, "trim", -1);
    adj(r.gb, "norm", -1);
    adj(r.gb, "dest", 20);  // al pad 21 (el banco A tiene el kit de prueba)
    r.gb.setBpm(120.0);
    r.gb.play();
    std::vector<float> out;
    for (int i = 0; i < 10; ++i) r.render(&out);
    r.gb.recArm();
    r.gb.recWaitIdle();
    CHECK_EQ(r.gb.status().recIn.state, std::string("armed"));
    for (int b = 10; b < 375 + 375 + 60; ++b) {
        if (b == 400 || b == 450 || b == 600) r.gb.hostPadDown(b == 600 ? 2 : 0, 100);
        r.render(&out);
        if (b % 32 == 0) r.gb.recWaitIdle();
    }
    r.gb.recWaitIdle();
    CHECK(waitState(r.gb, "done"));
    const auto s = r.gb.slotSample(20);
    CHECK(s != nullptr);
    if (s) {
        CHECK_EQ(s->frames(), static_cast<size_t>(96000));
        bool same = true;
        float pk = 0.0f;
        for (size_t f = 100; f < 96000 - 100; ++f) {
            const size_t o = 2 * (96000 + f);
            if (s->data[2 * f] != out[o] || s->data[2 * f + 1] != out[o + 1]) same = false;
            pk = std::max(pk, std::fabs(s->data[2 * f]));
        }
        CHECK(same);       // el Engine y la grabacion son identicos desde el frame exacto del compas
        CHECK(pk > 0.01f);  // y hay sonido (no es una comparacion de silencios)
    }
}

TEST(sync_with_count_in_records_after_the_click_bar_and_restores_the_transport) {
    Rig r;
    openRaw(r);
    r.gb.setBpm(120.0);
    adj(r.gb, "mode", 2);
    adj(r.gb, "len", 2);
    adj(r.gb, "cin", 1);
    CHECK(r.gb.status().transport == Transport::Stopped);
    r.gb.recArm();
    r.gb.recWaitIdle();
    r.lockstep(375 + 375 + 40);
    CHECK(waitState(r.gb, "done"));
    const auto s = r.gb.slotSample(0);
    CHECK(s != nullptr);
    if (s) {
        CHECK_EQ(s->frames(), static_cast<size_t>(96000));
        CHECK_EQ(counterStart(*s, 1000), 96000);  // tras el compas de cuenta previa
    }
    r.gb.recWaitIdle();
    r.render();
    r.render();
    CHECK(r.gb.status().transport == Transport::Stopped);  // el transporte lo arranco la cuenta previa y se para
    CHECK(!r.gb.status().recordArmed);
    // sin cuenta previa y con el transporte parado, SYNC empieza al instante
    adj(r.gb, "cin", -1);
    adj(r.gb, "len", -1);  // 1/2 compas
    r.gb.recArm();
    r.gb.recWaitIdle();
    CHECK_EQ(r.gb.status().recIn.state, std::string("recording"));
    r.lockstep(200, nullptr, true);
    CHECK(waitState(r.gb, "done"));
    CHECK_EQ(r.gb.slotInfo(1).frames, 48000);
}

TEST(trim_and_norm_cut_the_silence_and_normalize_to_minus_1_dbfs) {
    Rig r;
    r.gb.setMode(Mode::RecIn);  // trim y norm por defecto: ON
    r.gb.recWaitIdle();
    r.gb.recArm();
    r.gb.recWaitIdle();
    pushChunks(r, constant(12000, 0.001f));
    pushChunks(r, constant(24000, 0.25f));
    pushChunks(r, constant(12000, 0.001f));
    r.gb.recArm();
    CHECK(waitState(r.gb, "done"));
    const auto s = r.gb.slotSample(0);
    CHECK(s != nullptr);
    if (s) {
        CHECK_EQ(s->frames(), static_cast<size_t>(24000));
        const float want = std::pow(10.0f, -1.0f / 20.0f);
        CHECK(std::fabs(s->data[2 * 12000] - want) < 1e-4f);
        CHECK_EQ(s->data[0], 0.0f);  // fade
    }
    // solo norm (sin recorte)
    adj(r.gb, "trim", -1);
    r.gb.recArm();
    r.gb.recWaitIdle();
    pushChunks(r, constant(4800, 0.001f));
    pushChunks(r, constant(4800, 0.1f));
    r.gb.recArm();
    CHECK(waitState(r.gb, "done"));
    const auto t = r.gb.slotSample(1);
    CHECK(t && t->frames() == 9600);
    // solo trim (sin normalizar): conserva el nivel
    adj(r.gb, "trim", 1);
    adj(r.gb, "norm", -1);
    r.gb.recArm();
    r.gb.recWaitIdle();
    pushChunks(r, constant(4800, 0.001f));
    pushChunks(r, constant(4800, 0.1f));
    r.gb.recArm();
    CHECK(waitState(r.gb, "done"));
    const auto u = r.gb.slotSample(2);
    CHECK(u && u->frames() == 4800 && std::fabs(u->data[2 * 2400] - 0.1f) < 1e-6f);
}

TEST(resample_records_what_the_engine_outputs) {
    Rig r;
    r.gb.loadTestKit(0);
    r.gb.setMode(Mode::RecIn);
    adj(r.gb, "src", 1);
    adj(r.gb, "trim", -1);
    adj(r.gb, "norm", -1);
    adj(r.gb, "dest", 20);
    r.gb.recArm();
    r.gb.recWaitIdle();
    CHECK_EQ(r.gb.status().recIn.state, std::string("recording"));
    CHECK_EQ(r.gb.status().recIn.peakL, 0.0f);
    std::vector<float> out;
    r.gb.hostPadDown(0, 110);
    for (int b = 0; b < 100; ++b) {
        if (b == 30) r.gb.hostPadDown(1, 90);
        r.render(&out);
        if (b % 32 == 31) r.gb.recWaitIdle();
    }
    r.gb.recWaitIdle();
    std::vector<float> pk;
    CHECK(r.gb.recPeaks(50, pk));
    CHECK_EQ(pk.size(), static_cast<size_t>(50));
    CHECK(*std::max_element(pk.begin(), pk.end()) > 0.01f);
    r.gb.recArm();
    CHECK(waitState(r.gb, "done"));
    const auto s = r.gb.slotSample(20);
    CHECK(s != nullptr);
    if (s) {
        CHECK_EQ(s->frames(), static_cast<size_t>(100 * kBlock));
        CHECK_EQ(s->sampleRate, kRate);
        bool same = true;
        for (size_t i = 200; i < s->data.size() - 200; ++i)
            if (s->data[i] != out[i]) same = false;
        CHECK(same);
    }
    CHECK(!r.gb.engine().masterTapOn());
}

TEST(cancel_assigns_nothing_and_stop_on_the_mk2_cancels) {
    Rig r;
    CHECK(r.gb.attachController(r.t, false));
    r.gb.setMode(Mode::RecIn);
    r.gb.recWaitIdle();
    r.press(Button::RECORD);  // en REC IN, REC arma la toma
    r.gb.recWaitIdle();
    CHECK_EQ(r.gb.status().recIn.state, std::string("recording"));
    pushChunks(r, constant(4800, 0.5f));
    r.press(Button::STOP);  // STOP = cancelar sin guardar
    CHECK_EQ(r.gb.status().recIn.state, std::string("idle"));
    r.gb.recWaitIdle();
    CHECK(r.gb.slotSample(0) == nullptr);
    CHECK(!r.gb.status().recIn.undoAvailable);
    CHECK_EQ(r.gb.status().recIn.lastSlot, -1);
    // recCancel desde la tablet
    r.gb.recArm();
    r.gb.recWaitIdle();
    pushChunks(r, constant(4800, 0.5f));
    r.gb.recCancel();
    r.gb.recWaitIdle();
    CHECK(r.gb.slotSample(0) == nullptr);
    CHECK_EQ(r.gb.status().recIn.state, std::string("idle"));
    // el REC del secuenciador sigue igual en las demas paginas
    r.gb.setMode(Mode::Main);
    r.press(Button::RECORD);
    r.render();
    CHECK(r.gb.status().recordArmed);
    CHECK_EQ(r.gb.status().recIn.state, std::string("idle"));
    r.press(Button::RECORD);
    r.render();
    CHECK(!r.gb.status().recordArmed);
}

TEST(undo_restores_the_previous_pad_content_and_the_jog_on_done_opens_sample) {
    Rig r;
    CHECK(r.gb.attachController(r.t, false));
    auto old = std::make_shared<Sample>();
    old->sampleRate = kRate;
    old->channels = 1;
    old->data.assign(2000, 0.2f);
    CHECK(r.gb.loadSampleToSlot(3, old, "viejo"));
    openRaw(r);
    adj(r.gb, "dest", 3);  // auto = A01; se mueve al pad 4
    CHECK_EQ(r.gb.status().recIn.dest, 3);
    // un pad vacio (A01) que se restaurara a vacio
    r.gb.recArm();
    r.gb.recWaitIdle();
    pushChunks(r, constant(4800, 0.4f));
    r.gb.recArm();
    CHECK(waitState(r.gb, "done"));
    CHECK(r.gb.slotSample(3) != old);
    CHECK_EQ(r.gb.slotName(3), std::string("REC_001"));
    r.gb.focusField(fieldIdx(r.gb, "undo"));
    r.gb.pressEnter();  // sin confirmacion
    CHECK(r.gb.slotSample(3) == old);
    CHECK_EQ(r.gb.slotName(3), std::string("viejo"));
    CHECK(!r.gb.status().recIn.undoAvailable);
    // sobre un pad vacio, deshacer lo deja vacio
    r.gb.fieldDefault(fieldIdx(r.gb, "dest"));
    r.gb.recArm();
    r.gb.recWaitIdle();
    pushChunks(r, constant(4800, 0.4f));
    r.gb.recArm();
    CHECK(waitState(r.gb, "done"));
    CHECK(r.gb.slotSample(0) != nullptr);
    r.gb.focusField(fieldIdx(r.gb, "undo"));
    r.gb.pressEnter();
    CHECK(r.gb.slotSample(0) == nullptr);
    // pulsar el jog con la toma terminada abre SAMPLE de ese pad
    r.gb.recArm();
    r.gb.recWaitIdle();
    pushChunks(r, constant(4800, 0.4f));
    r.gb.recArm();
    CHECK(waitState(r.gb, "done"));
    r.gb.focusField(fieldIdx(r.gb, "gain"));
    r.press(Button::JOG_PRESS);
    CHECK(r.gb.page().mode == Mode::SampleEdit);
    CHECK_EQ(r.gb.status().selectedSlot, 0);
    CHECK_EQ(r.gb.status().sampleEdit.slot, 0);
    // el jog sobre `rec` (sin toma terminada) = REC
    r.gb.setMode(Mode::RecIn);
    r.gb.focusField(fieldIdx(r.gb, "rec"));
    r.press(Button::JOG_PRESS);
    r.gb.recWaitIdle();
    CHECK_EQ(r.gb.status().recIn.state, std::string("recording"));
    r.gb.recCancel();
}

TEST(without_permission_input_fails_and_resample_still_works) {
    Rig r;
    r.gb.loadTestKit(0);
    r.gb.setRecPermission(false);
    r.gb.setMode(Mode::RecIn);
    CHECK(!r.gb.status().recIn.permission);
    r.gb.recArm();
    auto s = r.gb.status().recIn;
    CHECK_EQ(s.state, std::string("error"));
    CHECK_EQ(s.error, std::string("SIN PERMISO DE MICROFONO"));
    CHECK_EQ(r.gb.status().message, std::string("SIN PERMISO DE MICROFONO"));
    CHECK_EQ(r.in->starts, 0);  // ni siquiera se abre la entrada
    adj(r.gb, "src", 1);
    adj(r.gb, "dest", 20);
    r.gb.recArm();
    r.gb.recWaitIdle();
    r.gb.hostPadDown(0, 100);
    for (int b = 0; b < 20; ++b) r.render();
    r.gb.recWaitIdle();
    r.gb.recArm();
    CHECK(waitState(r.gb, "done"));
    CHECK(r.gb.slotSample(20) != nullptr);
    // al conceder el permiso, INPUT funciona
    r.gb.setRecPermission(true);
    adj(r.gb, "src", -1);
    r.gb.fieldDefault(fieldIdx(r.gb, "dest"));
    r.gb.recArm();
    r.gb.recWaitIdle();
    CHECK_EQ(r.gb.status().recIn.state, std::string("recording"));
    r.gb.recCancel();
}

TEST(realtime_paths_do_not_allocate_capture_callback_and_process_with_tap_and_monitor) {
    Rig r;
    r.gb.loadTestKit(0);
    r.gb.setMode(Mode::RecIn);
    adj(r.gb, "mon", 1);
    adj(r.gb, "src", 1);  // el tap del master esta activo con RESAMPLE
    adj(r.gb, "trim", -1);
    r.gb.recArm();
    r.gb.recWaitIdle();
    adj(r.gb, "src", -1);  // tampoco reserva con INPUT
    r.gb.recCancel();
    r.gb.recArm();
    r.gb.recWaitIdle();
    r.gb.hostPadDown(0, 100);
    std::vector<float> st(static_cast<size_t>(kBlock) * 2, 0.3f);
    for (int i = 0; i < 4; ++i) {  // calentar (primeras reservas del hilo de pruebas)
        r.in->push(st);
        r.render();
    }
    r.gb.recWaitIdle();
    g_allocCount = 0;
    g_countAllocs = true;
    t_countHere = true;
    for (int i = 0; i < 60; ++i) {
        r.in->push(st);  // callback de captura
        r.render();      // process() + mixMonitor
        if (i % 8 == 7) {
            t_countHere = false;
            r.gb.recWaitIdle();
            t_countHere = true;
        }
    }
    t_countHere = false;
    g_countAllocs = false;
    CHECK_EQ(g_allocCount.load(), 0L);
    r.gb.recCancel();
    // mismo ejercicio con el tap del master (RESAMPLE) activo
    adj(r.gb, "src", 1);
    r.gb.recArm();
    r.gb.recWaitIdle();
    for (int i = 0; i < 4; ++i) r.render();
    r.gb.recWaitIdle();
    g_allocCount = 0;
    g_countAllocs = true;
    t_countHere = true;
    for (int i = 0; i < 60; ++i) {
        r.render();
        if (i % 8 == 7) {
            t_countHere = false;
            r.gb.recWaitIdle();
            t_countHere = true;
        }
    }
    t_countHere = false;
    g_countAllocs = false;
    CHECK_EQ(g_allocCount.load(), 0L);
    r.gb.recCancel();
}

TEST(a_take_is_limited_to_5_minutes) {
    Rig r(8000);  // 8 kHz: 300 s = 2,4 M frames
    openRaw(r);
    r.gb.recArm();
    r.gb.recWaitIdle();
    const std::vector<float> sec = constant(8000, 0.2f);
    for (int s = 0; s < 305 && r.gb.status().recIn.state != std::string("done"); ++s) {
        r.in->push(sec);
        if (s % 8 == 7) r.gb.recWaitIdle();
    }
    CHECK(waitState(r.gb, "done"));
    CHECK_EQ(r.gb.slotInfo(0).frames, 300 * 8000);
    CHECK_EQ(r.gb.slotSample(0)->sampleRate, 8000);  // se guarda a la frecuencia de la fuente
    CHECK_EQ(r.gb.status().recIn.note, std::string("LIMITE 5 MIN"));
    CHECK_EQ(r.gb.status().recIn.maxSeconds, 300.0);
}

TEST(meters_peaks_and_monitor_mix_the_input_into_the_output) {
    Rig r;
    r.gb.setMode(Mode::RecIn);
    adj(r.gb, "gain", 6);
    adj(r.gb, "mon", 1);
    adj(r.gb, "monvol", -6 + 12);  // -12 -> -6 dB
    for (int i = 0; i < 500 && r.in->starts < 1; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    r.gb.recWaitIdle();
    std::vector<float> st(static_cast<size_t>(kBlock) * 8 * 2, 0.0f);
    for (size_t i = 0; i < st.size(); i += 2) {
        st[i] = 0.2f;
        st[i + 1] = 0.1f;
    }
    r.in->push(st);
    r.in->push(st);
    const auto s = r.gb.status().recIn;
    const float g = std::pow(10.0f, 6.0f / 20.0f);
    CHECK(std::fabs(s.peakL - 0.2f * g) < 1e-4f);  // medidores con la ganancia
    CHECK(std::fabs(s.peakR - 0.1f * g) < 1e-4f);
    r.render();
    r.render();
    // salida = entrada * ganancia * monvol (-6 dB)
    const float want = 0.2f * g * std::pow(10.0f, -6.0f / 20.0f);
    CHECK(std::fabs(r.buf[2 * 100] - want) < 1e-3f);
    CHECK(std::fabs(r.buf[2 * 100 + 1] - want * 0.5f) < 1e-3f);
    // con el monitor apagado no suena
    adj(r.gb, "mon", -1);
    r.in->push(st);
    r.render();
    r.render();
    CHECK_EQ(r.buf[2 * 100], 0.0f);
}

// Regresion: el remuestreador del monitor derivaba -2 frames por bloque y acababa leyendo ANTES de su scratch
// (segfault intermitente segun donde cayera la memoria). La salida debe ser una rampa continua (misma pendiente),
// sin saltos hacia atras, a 1:1 y con conversion de frecuencia (entrada 24 kHz -> salida 48 kHz).
static void checkMonitorRamp(int inRate) {
    Rig r(inRate);
    r.gb.setMode(Mode::RecIn);
    adj(r.gb, "mon", 1);
    adj(r.gb, "monvol", 100);  // al maximo (0 dB)
    for (int i = 0; i < 500 && r.in->starts < 1; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    r.gb.recWaitIdle();
    const double slope = 1.0 / 4.0e6 * inRate / kRate;  // por frame de salida
    std::int64_t g = 0;
    auto push = [&] {
        const int n = kBlock * inRate / kRate;
        std::vector<float> st(static_cast<size_t>(n) * 2);
        for (int i = 0; i < n; ++i) st[2 * i] = st[2 * i + 1] = static_cast<float>((g + i + 1) / 4.0e6);
        g += n;
        r.in->push(st);
    };
    for (int i = 0; i < 6; ++i) push();  // cebado
    std::vector<float> cap;
    for (int b = 0; b < 400; ++b) {
        r.render(&cap);
        push();
    }
    // tras el cebado hay que oir la rampa entera, sin huecos, y la pendiente constante
    size_t first = 0;
    while (first < cap.size() && cap[2 * first] == 0.0f) ++first;
    CHECK(first < 4 * static_cast<size_t>(kBlock));
    int bad = 0;
    size_t n = 0;
    for (size_t k = first + 1; 2 * k < cap.size(); ++k, ++n)
        if (std::fabs(static_cast<double>(cap[2 * k] - cap[2 * (k - 1)]) - slope) > slope * 0.02) ++bad;
    CHECK(n > 300u * kBlock);
    CHECK_EQ(bad, 0);
}
TEST(monitor_resampler_output_is_a_continuous_ramp_without_drift) {
    checkMonitorRamp(kRate);
    checkMonitorRamp(kRate / 2);
}

TEST(led_blinks_while_armed_and_is_steady_while_recording_and_lcd_stays_in_budget) {
    Rig r;
    CHECK(r.gb.attachController(r.t, false));
    r.gb.setMode(Mode::RecIn);
    adj(r.gb, "mode", 1);  // THRESH: queda armado
    r.gb.recWaitIdle();
    const int cc = static_cast<int>(Button::RECORD);
    r.gb.pumpUi();
    CHECK(r.lastLed(cc) == 0 || r.lastLed(cc) == -1);
    r.press(Button::RECORD);
    r.gb.recWaitIdle();
    CHECK_EQ(r.gb.status().recIn.state, std::string("armed"));
    std::vector<int> seen;
    for (int i = 0; i < 6; ++i) {
        r.advanceMs(250);
        r.gb.pumpUi();
        seen.push_back(r.lastLed(cc));
    }
    CHECK(std::count(seen.begin(), seen.end(), 2) >= 2);
    CHECK(std::count(seen.begin(), seen.end(), 0) >= 2);
    pushChunks(r, constant(9600, 0.5f));  // supera el umbral: grabando
    CHECK_EQ(r.gb.status().recIn.state, std::string("recording"));
    for (int i = 0; i < 4; ++i) {
        r.advanceMs(250);
        r.gb.pumpUi();
        CHECK_EQ(r.lastLed(cc), 2);
    }
    CHECK(!r.t.sysex.empty());
    r.press(Button::RECORD);  // para y guarda
    CHECK(waitState(r.gb, "done"));
    r.advanceMs(250);
    r.gb.pumpUi();
    CHECK_EQ(r.lastLed(cc), 0);
    // presupuesto de PNG del LCD de REC IN (peor caso: onda aleatoria densa, medidores llenos)
    const auto pg = r.gb.page();
    unsigned seed = 777u;
    auto rnd = [&seed] {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<int>(seed >> 24);
    };
    for (int pal = 0; pal < 3; ++pal)
        for (int dense = 0; dense < 2; ++dense) {
            app::lcdc::Model m;
            m.palette = pal;
            m.mode = Mode::RecIn;
            m.titleLeft = "REC IN";
            m.titleRight = "REC 00:03.4";
            m.fields = pg.fields;
            m.focus = 2;
            m.riState = "REC";
            m.riTime = "00:03.4";
            m.riL = 80;
            m.riR = 55;
            m.riThr = 60;
            m.riDev = 1;
            for (int i = 0; i < app::lcdc::kRiCols; ++i)
                m.riWave.push_back(static_cast<std::uint8_t>(dense ? 20 + rnd() % 236 : 60 + (i % 40) * 4));
            m.message = "REC > A04 \xC2\xB7 JOG=EDIT";
            Framebuffer fb;
            app::lcdc::draw(fb, m);
            const auto msgs = fb.toLcdMessages();
            CHECK_EQ(msgs.size(), static_cast<size_t>(6));
            std::size_t png = 0;
            for (const auto& s : msgs) {
                CHECK(s.size() <= kLcdMaxSysexSafe);
                const Bytes payload = unpack7(s.data() + 7, s.size() - 8);
                if (payload.size() >= 7) png += static_cast<std::size_t>(payload[5]) | (static_cast<std::size_t>(payload[6]) << 8);
            }
            std::printf("  LCD REC IN %s paleta %d: %zu B de PNG\n", dense ? "denso" : "real", pal, png);
            CHECK(png < (dense ? 3400u : 2900u));
        }
}

// ---------------------------------------------------------------------------
int main() {
    for (const auto& t : registry()) {
        const int before = g_failures;
        std::printf("[ RUN  ] %s\n", t.name);
        t.fn();
        std::printf("[ %s ] %s\n", g_failures == before ? " OK " : "FAIL", t.name);
    }
    std::printf("%zu pruebas, %d fallos\n", registry().size(), g_failures);
    return g_failures == 0 ? 0 : 1;
}
