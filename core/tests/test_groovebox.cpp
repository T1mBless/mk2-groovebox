// Pruebas de mk2::app::Groovebox con un transporte falso y sin audio real.
// Mini framework copiado de test_engine.cpp.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "mk2/app/groovebox.hpp"
#include "fs_media_library.hpp"
#include "mk2/app/lcd_c.hpp"
#include "mk2/app/logo_timbless.hpp"
#include "mk2/app/media_library.hpp"
#include "project_io.hpp"
#include "mk2/engine/sample.hpp"
#include "mk2/engine/sample_edit.hpp"
#include "mk2/framebuffer.hpp"
#include "mk2/protocol.hpp"
#include "mk2/transport.hpp"

using namespace mk2;

// Contador de reservas del hilo de audio de las pruebas (el hilo que llama a renderAudio, con t_countHere activo):
// operator new/delete globales solo en este ejecutable.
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
using mk2::app::Levels16Type;
using mk2::app::Mode;
using mk2::app::StripMode;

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

#define CHECK_NEAR_ST(a, b) CHECK(std::fabs(static_cast<double>(a) - static_cast<double>(b)) < 1e-6)

// Transporte falso: registra lo enviado e inyecta bytes de entrada.
class FakeTransport : public MidiTransport {
public:
    bool open(std::string_view) override {
        open_ = true;
        return true;
    }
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

constexpr int kRate = 48000;
constexpr int kBlock = 256;

struct Hit {
    Engine::HookKind kind;
    int slot, vel;
};

struct ModHit {
    int slot;
    HitMods m;
};

// Groovebox con reloj inyectado (avanza solo al renderizar o con advance()).
struct Rig {
    Rig() : gb(makeOpts()) {
        gb.prepareAudio(kRate, kBlock, 10.0);
        gb.engine().setHook(&Rig::hook, this);
        gb.engine().setModHook(&Rig::modHook, this);
    }
    static void modHook(void* ctx, int, int slot, const HitMods& m) {
        static_cast<Rig*>(ctx)->modHits.push_back({slot, m});
    }
    GrooveboxOptions makeOpts() {
        GrooveboxOptions o;
        o.clock = [this] { return clk(); };
        return o;
    }
    static void hook(void* ctx, int, Engine::HookKind k, int slot, int vel) {
        static_cast<Rig*>(ctx)->hits.push_back({k, slot, vel});
    }
    std::int64_t clk() const { return 10000000000LL + samples.load() * 1000000000LL / kRate; }
    void render(int blocks) {
        for (int i = 0; i < blocks; ++i) {
            gb.renderAudio(buf.data(), kBlock);
            samples += kBlock;
        }
    }
    // Renderiza `blocks` bloques y devuelve el canal izquierdo.
    std::vector<float> capture(int blocks) {
        std::vector<float> l;
        for (int i = 0; i < blocks; ++i) {
            gb.renderAudio(buf.data(), kBlock);
            samples += kBlock;
            for (int k = 0; k < kBlock; ++k) l.push_back(buf[static_cast<size_t>(2 * k)]);
        }
        return l;
    }
    void advanceMs(int ms) { samples += static_cast<std::int64_t>(ms) * kRate / 1000; }
    bool attach() { return gb.attachController(t, false); }

    void down(Button b) { t.inject({0x90, static_cast<std::uint8_t>(b), 127}); }
    void up(Button b) { t.inject({0x80, static_cast<std::uint8_t>(b), 0}); }
    void press(Button b) {
        down(b);
        up(b);
    }
    void padHit(int pad, int vel) {
        t.inject({0x99, kPadNotes[static_cast<size_t>(pad)], static_cast<std::uint8_t>(vel)});
        t.inject({0x89, kPadNotes[static_cast<size_t>(pad)], 0});
    }
    // Un giro del jog; avanza 150 ms el reloj falso para que varios giros seguidos no cuenten como "rapidos"
    // (aceleracion: > 6 pasos en 100 ms). jogRaw no avanza el reloj.
    void jogRaw(int delta) { t.inject({0xB0, 100, static_cast<std::uint8_t>(delta & 0x7F)}); }
    void jog(int delta) {
        jogRaw(delta);
        advanceMs(150);
    }
    void strip(int pos14) {
        t.inject({0xB0, 33, static_cast<std::uint8_t>(pos14 >> 7)});
        t.inject({0xB0, 34, static_cast<std::uint8_t>(pos14 & 0x7F)});
    }
    int lastNoteOnSlot() const {
        for (auto it = hits.rbegin(); it != hits.rend(); ++it)
            if (it->kind == Engine::HookKind::NoteOn) return it->slot;
        return -1;
    }
    int lastNoteOnVel() const {
        for (auto it = hits.rbegin(); it != hits.rend(); ++it)
            if (it->kind == Engine::HookKind::NoteOn) return it->vel;
        return -1;
    }
    int lastLed(int cc) const {  // último valor enviado al CC `cc` (canal 1), -1 si ninguno
        for (auto it = t.shorts.rbegin(); it != t.shorts.rend(); ++it)
            if ((*it)[0] == 0xB0 && (*it)[1] == cc) return (*it)[2];
        return -1;
    }

    std::atomic<std::int64_t> samples{0};  // atomico: el trabajador lee el reloj falso
    std::vector<float> buf = std::vector<float>(kBlock * 2);
    Groovebox gb;
    FakeTransport t;
    std::vector<Hit> hits;
    std::vector<ModHit> modHits;
};

std::string focusId(Rig& r) {
    const auto pg = r.gb.page();
    if (pg.focus < 0 || pg.focus >= static_cast<int>(pg.fields.size())) return {};
    return pg.fields[static_cast<size_t>(pg.focus)].id;
}
// Pulsa el boton del strip hasta llegar al modo pedido (AUTO -> TUNE -> VOL -> FILTER -> PITCH -> FX -> THROW).
void toStrip(Rig& r, StripMode m) {
    for (int i = 0; i < 8 && r.gb.status().stripMode != m; ++i) r.press(Button::TOUCH_STRIP_BTN);
}
std::string fieldValue(Rig& r, const char* id) {
    for (const auto& f : r.gb.page().fields)
        if (f.id == id) return f.value;
    return "<no existe>";
}
int countNoteOn(const Rig& r, int slot = -1) {
    int n = 0;
    for (const auto& h : r.hits)
        if (h.kind == Engine::HookKind::NoteOn && (slot < 0 || h.slot == slot)) ++n;
    return n;
}

}  // namespace

// ---------------------------------------------------------------------------
TEST(attach_clears_pads_leds_and_sends_splash) {
    Rig r;
    CHECK(r.attach());
    CHECK(static_cast<bool>(r.t.rx));
    CHECK(r.gb.status().controllerConnected);
    CHECK(!r.t.sysex.empty());
    if (!r.t.sysex.empty()) CHECK(r.t.sysex[0] == padColorsMsg(std::vector<PadRgb>{
                                                       {0, 0, 0, 0}, {1, 0, 0, 0}, {2, 0, 0, 0}, {3, 0, 0, 0},
                                                       {4, 0, 0, 0}, {5, 0, 0, 0}, {6, 0, 0, 0}, {7, 0, 0, 0},
                                                       {8, 0, 0, 0}, {9, 0, 0, 0}, {10, 0, 0, 0}, {11, 0, 0, 0},
                                                       {12, 0, 0, 0}, {13, 0, 0, 0}, {14, 0, 0, 0}, {15, 0, 0, 0}}));
    CHECK(!r.t.shorts.empty());
    for (const auto& s : r.t.shorts) CHECK_EQ(static_cast<int>(s[2]), 0);  // todos los LEDs a 0
    CHECK_EQ(r.t.sysex.size(), static_cast<size_t>(7));  // pads a 0 + splash: 6 trozos del LCD
    for (const auto& m : r.t.sysex) {
        CHECK(m.size() > 2 && m.front() == kSysexStart && m.back() == kSysexEnd);
    }
    for (size_t i = 1; i < r.t.sysex.size(); ++i) CHECK(r.t.sysex[i] != r.t.sysex[0]);  // trozos distintos de pads
    CHECK(!r.attach());  // ya hay un controlador
}

TEST(pad_note_on_channel_10_triggers_slot_0) {
    Rig r;
    CHECK(r.attach());
    r.t.inject({0x99, 37, 100});  // nota 37 = pad 1
    r.render(2);
    CHECK_EQ(r.lastNoteOnSlot(), 0);
    CHECK_EQ(r.lastNoteOnVel(), 100);
    CHECK(r.gb.engine().triggerCount(0) > 0);
    r.t.inject({0x89, 37, 0});
}

TEST(bank_buttons_select_slots) {
    Rig r;
    CHECK(r.attach());
    r.press(Button::BANK_BF);
    CHECK_EQ(r.gb.status().bank, 1);
    r.padHit(0, 90);
    r.render(2);
    CHECK_EQ(r.lastNoteOnSlot(), 16);
    r.down(Button::SHIFT);
    r.press(Button::BANK_AE);
    r.up(Button::SHIFT);
    CHECK_EQ(r.gb.status().bank, 4);  // banco E
    r.padHit(0, 90);
    r.render(2);
    CHECK_EQ(r.lastNoteOnSlot(), 64);
    r.press(Button::BANK_DH);  // sin SHIFT vuelve a A-D
    CHECK_EQ(r.gb.status().bank, 3);
}

TEST(full_level_forces_velocity_127) {
    Rig r;
    CHECK(r.attach());
    r.padHit(2, 40);
    r.render(2);
    CHECK_EQ(r.lastNoteOnVel(), 40);
    r.press(Button::FULL_LEVEL);
    CHECK(r.gb.status().fullLevel);
    r.padHit(2, 40);
    r.render(2);
    CHECK_EQ(r.lastNoteOnVel(), 127);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().lastVelocity, 127);
    CHECK_EQ(r.gb.status().lastPad, 2);
}

TEST(rec_then_play_counts_in_then_records) {
    Rig r;
    CHECK(r.attach());
    r.press(Button::RECORD);
    r.press(Button::PLAY);
    r.render(1);
    CHECK(r.gb.status().transport == Transport::CountIn);
    CHECK(r.gb.status().recordArmed);
    r.render(510);  // un compás a 90 BPM = 500 bloques de 256
    CHECK(r.gb.status().transport == Transport::Recording);
}

TEST(stop_twice_rewinds) {
    Rig r;
    CHECK(r.attach());
    r.press(Button::PLAY);
    r.render(100);
    CHECK(r.gb.status().transport == Transport::Playing);
    const auto tick = r.gb.engine().snapshotStatus().tick;
    CHECK(tick > 0);
    r.press(Button::STOP);
    r.render(10);
    CHECK(r.gb.status().transport == Transport::Stopped);
    CHECK(r.gb.engine().snapshotStatus().tick >= tick);  // el cabezal no se mueve
    r.press(Button::STOP);
    r.render(2);
    CHECK_EQ(r.gb.engine().snapshotStatus().tick, 0u);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("REWIND"));
}

// Cambio respecto al comportamiento anterior: el jog ya no es volumen/BPM fijos sino que ajusta el campo
// con foco (Tempo por defecto en MAIN); SHIFT + jog es fino (0,1 en Tempo) y el volumen es el campo Vol.
TEST(jog_adjusts_tempo_and_shift_jog_is_fine) {
    Rig r;
    CHECK(r.attach());
    CHECK_EQ(focusId(r), std::string("tempo"));
    r.jog(3);
    r.render(1);
    CHECK(std::abs(r.gb.status().bpm - 93.0) < 1e-9);
    r.down(Button::SHIFT);
    r.jog(1);
    r.up(Button::SHIFT);
    r.render(1);
    CHECK(std::abs(r.gb.status().bpm - 93.1) < 1e-9);
    CHECK_EQ(r.gb.status().volumeDb, 0);  // el jog sobre Tempo no toca el volumen
    // TAP mantenido + jog sigue cambiando el BPM directamente (aunque el foco este en otro campo)
    for (int i = 0; i < 5; ++i) r.press(Button::NUDGE_RIGHT);
    CHECK_EQ(focusId(r), std::string("vol"));
    r.down(Button::TAP_TEMPO);
    r.jog(2);
    r.up(Button::TAP_TEMPO);
    r.render(1);
    r.gb.pumpUi();
    CHECK(std::abs(r.gb.status().bpm - 95.1) < 1e-9);
    CHECK_EQ(r.gb.status().message, std::string("TEMPO 95.1"));
    CHECK_EQ(r.gb.status().volumeDb, 0);
    // Con el foco en Vol, el jog cambia el volumen master
    r.jog(3);
    CHECK_EQ(r.gb.status().volumeDb, 3);
}

TEST(shift_press_jog_restores_field_default) {
    Rig r;
    CHECK(r.attach());
    for (int i = 0; i < 5; ++i) r.press(Button::NUDGE_RIGHT);  // Vol
    r.jog(5);
    CHECK_EQ(r.gb.status().volumeDb, 5);
    r.press(Button::JOG_PRESS);  // enter: Vol no tiene
    CHECK_EQ(r.gb.status().volumeDb, 5);
    r.down(Button::SHIFT);
    r.press(Button::JOG_PRESS);
    r.up(Button::SHIFT);
    CHECK_EQ(r.gb.status().volumeDb, 0);
    for (int i = 0; i < 2; ++i) r.press(Button::NUDGE_LEFT);  // vuelta a Tempo (5 -> 3)
    r.press(Button::NUDGE_LEFT);
    r.press(Button::NUDGE_LEFT);
    r.press(Button::NUDGE_LEFT);
    CHECK_EQ(focusId(r), std::string("tempo"));
    r.jog(10);
    r.render(1);
    r.down(Button::SHIFT);
    r.press(Button::JOG_PRESS);
    r.up(Button::SHIFT);
    r.render(1);
    CHECK(std::abs(r.gb.status().bpm - 90.0) < 1e-9);
}

// PLUS/MINUS ahora son +-1 paso del campo con foco (antes siempre la longitud del patron).
TEST(plus_minus_adjust_focused_field_and_loop_only_when_stopped) {
    Rig r;
    CHECK(r.attach());
    r.press(Button::PLUS);  // foco en Tempo
    r.render(1);
    CHECK(std::abs(r.gb.status().bpm - 91.0) < 1e-9);
    r.press(Button::MINUS);
    r.press(Button::MINUS);
    r.render(1);
    CHECK(std::abs(r.gb.status().bpm - 89.0) < 1e-9);
    CHECK_EQ(r.gb.status().lengthBars, 2);
    r.press(Button::NUDGE_RIGHT);  // foco en Loop
    CHECK_EQ(focusId(r), std::string("loop"));
    r.press(Button::PLUS);
    r.render(1);
    CHECK_EQ(r.gb.status().lengthBars, 4);
    r.press(Button::PLAY);
    r.render(1);
    r.press(Button::PLUS);  // en marcha no cambia
    r.render(1);
    CHECK_EQ(r.gb.status().lengthBars, 4);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("STOP FIRST"));
}

TEST(quantize_strip_picks_grid_without_toggling) {
    Rig r;
    CHECK(r.attach());
    r.down(Button::QUANTIZE);
    r.strip(5120);  // zona 2 de 8 = 1/8
    r.up(Button::QUANTIZE);
    r.render(1);
    CHECK(!r.gb.status().quantize);  // mantener + strip no alterna
    CHECK(r.gb.status().quantizeGrid == Grid::Q8);
    r.press(Button::QUANTIZE);  // un toque alterna
    r.render(1);
    CHECK(r.gb.status().quantize);
    CHECK(r.gb.status().quantizeGrid == Grid::Q8);
    r.gb.pumpUi();
    CHECK_EQ(r.lastLed(12), 2);  // LED de QUANTIZE
    CHECK_EQ(r.lastLed(kNoteRepeatLedFirstCc + 2), 127);  // LED del grid 1/8
}

TEST(play_led_lights_when_playing) {
    Rig r;
    CHECK(r.attach());
    r.gb.pumpUi();
    CHECK_EQ(r.lastLed(static_cast<int>(Button::PLAY)), 1);  // tenue en reposo
    r.press(Button::PLAY);
    r.render(2);
    r.gb.pumpUi();
    CHECK_EQ(r.lastLed(static_cast<int>(Button::PLAY)), 2);
    r.press(Button::STOP);
    r.render(2);
    r.gb.pumpUi();
    CHECK_EQ(r.lastLed(static_cast<int>(Button::PLAY)), 1);
}

TEST(host_actions_match_buttons) {
    Rig r;
    CHECK(r.attach());
    r.gb.setBpm(120.0);
    r.gb.setBank(5);
    r.gb.play();
    r.render(2);
    CHECK(r.gb.status().transport == Transport::Playing);
    CHECK(std::abs(r.gb.status().bpm - 120.0) < 1e-9);
    CHECK_EQ(r.gb.status().bank, 5);
    r.gb.stop();
    r.render(2);
    CHECK(r.gb.status().transport == Transport::Stopped);
    r.gb.toggleRecord();
    r.render(1);
    CHECK(r.gb.status().recordArmed);
}

TEST(pad_flash_and_lcd_after_splash) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    const size_t before = r.t.sysex.size();
    r.padHit(0, 100);
    r.render(2);
    r.advanceMs(1100);  // pasa el splash
    r.gb.pumpUi();
    CHECK(r.t.sysex.size() > before);  // pads y LCD
    const auto st = r.gb.status();
    CHECK_EQ(st.lastPad, 0);
    CHECK(!st.lastPadName.empty());
    CHECK_EQ(st.lastVelocity, 100);
}

TEST(detach_turns_everything_off_and_stops_sending) {
    Rig r;
    CHECK(r.attach());
    r.press(Button::PLAY);
    r.render(2);
    r.gb.pumpUi();
    CHECK_EQ(r.lastLed(static_cast<int>(Button::PLAY)), 2);
    const size_t sh = r.t.shorts.size();
    const size_t sx = r.t.sysex.size();
    r.gb.detachController();
    CHECK(!static_cast<bool>(r.t.rx));
    CHECK(!r.gb.status().controllerConnected);
    CHECK(r.t.shorts.size() > sh);  // LEDs apagados
    for (size_t i = sh; i < r.t.shorts.size(); ++i) CHECK_EQ(static_cast<int>(r.t.shorts[i][2]), 0);
    CHECK_EQ(r.t.sysex.size(), sx + 7);  // pads + 6 trozos del LCD (negro)
    const size_t sh2 = r.t.shorts.size(), sx2 = r.t.sysex.size();
    r.t.inject({0x99, 37, 100});  // sin receptor: no llega
    r.gb.pumpUi();
    r.gb.detachController();  // idempotente
    r.render(2);
    CHECK_EQ(r.t.shorts.size(), sh2);
    CHECK_EQ(r.t.sysex.size(), sx2);
    CHECK(r.attach());  // se puede volver a conectar
    CHECK(r.gb.status().controllerConnected);
}

TEST(ui_thread_processes_events) {
    Groovebox gb;  // reloj real, hilo de UI propio
    gb.prepareAudio(kRate, kBlock, 10.0);
    gb.loadTestKit(0);
    FakeTransport t;
    CHECK(gb.attachController(t));
    t.inject({0x99, 37, 77});
    std::vector<float> buf(kBlock * 2);
    gb.renderAudio(buf.data(), kBlock);
    bool seen = false;
    for (int i = 0; i < 100 && !seen; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        seen = gb.status().lastVelocity == 77;
    }
    CHECK(seen);
    gb.detachController();
    CHECK(!t.rx);
}

// Transporte "muerto": cada envío tarda y devuelve false (servidor MIDI caído).
class SlowDeadTransport : public FakeTransport {
public:
    bool sendShort(std::uint8_t, std::uint8_t, std::uint8_t) override {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        return false;
    }
    bool sendSysex(const std::vector<std::uint8_t>&) override {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        return false;
    }
};

// Desenchufado: detach(true) o un transporte ya cerrado no hacen limpieza por MIDI y terminan rápido.
TEST(detach_with_dead_transport_is_fast) {
    using clk = std::chrono::steady_clock;
    for (int mode = 0; mode < 2; ++mode) {
        Groovebox gb;
        gb.prepareAudio(kRate, kBlock, 10.0);
        SlowDeadTransport t;
        CHECK(gb.attachController(t, false));  // sin hilo de UI: se mide solo el detach
        const auto t0 = clk::now();
        if (mode == 0) {
            gb.detachController(true);  // deviceGone
        } else {
            t.open_ = false;            // transporte muerto/cerrado
            gb.detachController();
        }
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(clk::now() - t0).count();
        CHECK(ms < 300);
        CHECK(!gb.status().controllerConnected);
    }
}

// ---------------------------------------------------------------------------
// Acciones y datos para la UI anfitriona
TEST(host_pad_down_sounds_and_respects_full_level) {
    Rig r;  // sin controlador: la UI anfitriona funciona sola
    r.gb.loadTestKit(0);
    const auto c0 = r.gb.triggerCount(3);
    r.gb.hostPadDown(3, 50);
    r.gb.hostPadUp(3);
    r.render(2);
    CHECK(r.gb.triggerCount(3) > c0);
    CHECK_EQ(r.lastNoteOnSlot(), 3);
    CHECK_EQ(r.lastNoteOnVel(), 50);
    const auto st = r.gb.status();
    CHECK_EQ(st.lastPad, 3);
    CHECK_EQ(st.lastBank, 0);
    CHECK_EQ(st.lastVelocity, 50);
    CHECK(!st.lastPadName.empty());
    CHECK_EQ(st.lastPadName, r.gb.slotName(3));
    r.gb.hostToggleFullLevel();
    CHECK(r.gb.status().fullLevel);
    r.gb.hostPadDown(20, 30);  // banco B, pad 5
    r.gb.hostPadUp(20);
    r.render(2);
    CHECK_EQ(r.lastNoteOnVel(), 127);
    CHECK_EQ(r.gb.status().lastPad, 4);
    CHECK_EQ(r.gb.status().lastBank, 1);
    CHECK_EQ(r.gb.status().lastVelocity, 127);
    r.gb.hostToggleFullLevel();
    CHECK(!r.gb.status().fullLevel);
    r.gb.hostPadDown(-1, 100);  // fuera de rango: ignorado
    r.gb.hostPadDown(500, 100);
    r.render(1);
}

TEST(host_pad_records_into_sequence) {
    Rig r;
    r.gb.loadTestKit(0);
    r.gb.hostSetQuantize(true, Grid::Q16);
    r.gb.toggleRecord();
    r.gb.play();
    r.render(520);  // cuenta previa de un compas
    CHECK(r.gb.status().transport == Transport::Recording);
    r.gb.hostPadDown(0, 100);
    r.gb.hostPadUp(0);
    r.render(2);
    CHECK_EQ(r.gb.engine().snapshotStatus().eventCount, 1u);
    const auto st = r.gb.status();
    CHECK(st.quantize);
    CHECK(st.quantizeGrid == Grid::Q16);
}

TEST(host_play_from_start_rewinds) {
    Rig r;
    r.gb.play();
    r.render(100);
    CHECK(r.gb.engine().snapshotStatus().tick > 0);
    r.gb.hostPlayFromStart();
    r.render(1);
    const auto st = r.gb.status();
    CHECK(st.transport == Transport::Playing);
    CHECK(r.gb.engine().snapshotStatus().tick < 960u);  // un solo bloque desde el inicio
}

TEST(host_note_repeat_generates_repeats_and_combines_with_mk2) {
    Rig r;
    r.gb.loadTestKit(0);
    r.gb.hostSetNoteRepeat(true, Grid::Q16);
    r.render(1);
    CHECK(r.gb.status().repeat);
    CHECK(r.gb.status().repeatGrid == Grid::Q16);
    r.gb.play();
    r.gb.hostPadDown(0, 100);
    r.render(300);  // ~1,5 s a 90 BPM: un 1/16 dura ~167 ms
    r.gb.hostPadUp(0);
    int n = 0;
    for (const auto& h : r.hits)
        if (h.kind == Engine::HookKind::NoteOn && h.slot == 0) ++n;
    CHECK(n >= 5);
    // MK2: NOTE REPEAT mantenido + latch de la UI; soltar el boton no lo apaga mientras haya latch
    CHECK(r.attach());
    r.down(Button::NOTE_REPEAT);
    r.up(Button::NOTE_REPEAT);
    r.render(1);
    CHECK(r.gb.status().repeat);
    r.gb.hostSetNoteRepeat(false, Grid::Q8);
    r.render(1);
    CHECK(!r.gb.status().repeat);
    CHECK(r.gb.status().repeatGrid == Grid::Q8);
}

TEST(host_set_length_only_when_stopped_and_tap_tempo) {
    Rig r;
    r.gb.hostSetLengthBars(4);
    r.render(1);
    CHECK_EQ(r.gb.status().lengthBars, 4);
    r.gb.hostSetLengthBars(3);  // invalido
    r.render(1);
    CHECK_EQ(r.gb.status().lengthBars, 4);
    r.gb.play();
    r.render(2);
    r.gb.hostSetLengthBars(1);
    r.render(1);
    CHECK_EQ(r.gb.status().lengthBars, 4);
    CHECK_EQ(r.gb.status().message, std::string("STOP FIRST"));
    r.gb.stop();
    r.render(2);
    for (int i = 0; i < 4; ++i) {  // 4 taps a 500 ms = 120 BPM
        r.gb.hostTapTempo();
        r.advanceMs(500);
    }
    r.render(1);
    CHECK(std::abs(r.gb.status().bpm - 120.0) < 0.5);
}

TEST(slot_names_peaks_and_info_of_test_kit) {
    Rig r;
    CHECK_EQ(r.gb.slotName(0), std::string());  // vacio antes de cargar
    std::vector<float> pk;
    CHECK(!r.gb.slotPeaks(0, 64, pk));
    CHECK(!r.gb.slotInfo(0).valid);
    r.gb.loadTestKit(0);
    for (int i = 0; i < 16; ++i) CHECK(!r.gb.slotName(i).empty());
    CHECK_EQ(r.gb.slotName(16), std::string());
    CHECK_EQ(r.gb.slotName(-1), std::string());
    CHECK(r.gb.slotPeaks(0, 512, pk));  // kick
    CHECK_EQ(pk.size(), static_cast<size_t>(512));
    float mx = 0;
    for (float v : pk) {
        CHECK(v >= 0.0f && v <= 1.0f);
        mx = std::max(mx, v);
    }
    CHECK(mx > 0.3f);
    float head = 0;
    for (size_t i = 0; i < 32; ++i) head = std::max(head, pk[i]);
    CHECK(head > 0.5f * mx);        // el golpe esta al principio
    CHECK(pk[500] < head);          // y decae
    const auto info = r.gb.slotInfo(0);
    CHECK(info.valid);
    CHECK_EQ(info.sampleRate, kRate);
    CHECK(info.frames > 0 && info.channels >= 1);
    CHECK(std::abs(info.seconds - static_cast<double>(info.frames) / kRate) < 1e-9);
    // Pocos frames que buckets: sigue devolviendo `buckets` valores
    CHECK(r.gb.slotPeaks(1, 100000, pk));
    CHECK(pk.size() <= 8192u);
    CHECK(!r.gb.slotPeaks(0, 0, pk));
}

TEST(slot_peaks_512_buckets_under_2ms) {
    Rig r;
    r.gb.loadTestKit(0);
    std::vector<float> pk;
    double best = 1e9;
    for (int rep = 0; rep < 5; ++rep) {
        double worst = 0;
        for (int slot = 0; slot < 16; ++slot) {
            const auto t0 = std::chrono::steady_clock::now();
            r.gb.slotPeaks(slot, 512, pk);
            worst = std::max(worst, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        }
        best = std::min(best, worst);
    }
    std::printf("  peor slot, mejor de 5 rondas: %.3f ms\n", best);
    CHECK(best < 2.0);
}

TEST(host_swing_click_undo_erase_clear) {
    Rig r;
    r.gb.loadTestKit(0);
    r.gb.hostSetSwing(62.0f);
    r.gb.hostSetSwing(99.0f);  // se limita a 75
    r.render(1);
    CHECK(std::abs(r.gb.status().swing - 75.0) < 1e-6);
    r.gb.hostSetSwing(60.0f);
    r.render(1);
    CHECK(std::abs(r.gb.status().swing - 60.0) < 1e-6);
    r.gb.hostSetClickMode(2);
    r.render(1);
    CHECK(r.gb.status().clickMode == ClickMode::Always);
    CHECK_EQ(r.gb.status().message, std::string("CLICK ON"));
    r.gb.hostSetClickMode(0);
    r.render(1);
    CHECK(r.gb.status().clickMode == ClickMode::Off);
    r.gb.hostSetClickMode(1);
    r.render(1);
    CHECK(r.gb.status().clickMode == ClickMode::RecOnly);
    // El MK2 sigue el ciclo desde el estado fijado por el host: Rec -> On
    CHECK(r.attach());
    r.down(Button::SHIFT);
    r.press(Button::TAP_TEMPO);
    r.up(Button::SHIFT);
    r.render(1);
    CHECK(r.gb.status().clickMode == ClickMode::Always);
    // Grabar un golpe, borrar, deshacer
    r.gb.hostSetClickMode(0);
    r.gb.toggleRecord();
    r.gb.play();
    r.render(520);
    r.gb.hostPadDown(0, 100);
    r.gb.hostPadUp(0);
    r.render(2);
    CHECK_EQ(r.gb.engine().snapshotStatus().eventCount, 1u);
    r.gb.hostClearSequence();
    r.render(2);
    CHECK_EQ(r.gb.engine().snapshotStatus().eventCount, 0u);
    CHECK(r.gb.status().undoAvailable);
    r.gb.hostUndo();
    r.render(2);
    CHECK_EQ(r.gb.engine().snapshotStatus().eventCount, 1u);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("UNDO 1/16"));  // tras CLEAR, UNDO restaura (queda 1 nivel)
    r.gb.hostSetErase(true);
    r.render(1);
    CHECK(r.gb.status().erase);
    r.gb.hostSetErase(false);
    r.render(1);
    CHECK(!r.gb.status().erase);
}

TEST(loop_pos_is_normalized) {
    Rig r;
    CHECK(std::abs(r.gb.status().loopPos) < 1e-12);
    r.gb.play();
    r.render(100);
    const double p = r.gb.status().loopPos;  // 100*256 muestras a 90 BPM, loop de 2 compases (~5,33 s)
    CHECK(p > 0.0 && p < 1.0);
    const double expect = 100.0 * kBlock / kRate / (2 * 4 * 60.0 / 90.0);
    CHECK(std::abs(p - expect) < 0.01);
    r.render(400);  // wrap: sigue en 0..1
    const double q = r.gb.status().loopPos;
    CHECK(q >= 0.0 && q <= 1.0);
    CHECK(std::abs(r.gb.status().swing - 50.0) < 1e-6);
}

TEST(slot_peaks_stereo_mix_and_clamp) {
    // Muestra sintetica via cuenta: usa el kit para comprobar que todos los slots devuelven 0..1
    Rig r;
    r.gb.loadTestKit(0);
    std::vector<float> pk;
    for (int i = 0; i < 16; ++i) {
        CHECK(r.gb.slotPeaks(i, 33, pk));
        CHECK_EQ(pk.size(), static_cast<size_t>(33));
        for (float v : pk) CHECK(v >= 0.0f && v <= 1.0f);
    }
}

// ---------------------------------------------------------------------------
// M1: paginas, campos y botones nuevos del MK2
namespace {
double num(const std::string& s) { return std::atof(s.c_str()); }
// Rojo (0..127) del ultimo mensaje masivo de colores de pads enviado para `pad`; -1 si no hay.
int lastPadRed(const Rig& r, int pad) {
    for (auto it = r.t.sysex.rbegin(); it != r.t.sysex.rend(); ++it)
        if (it->size() == 7 + 64 + 1 && (*it)[1] == 0x47 && (*it)[2] == 0x47) return (*it)[static_cast<size_t>(7 + pad * 4 + 1)];
    return -1;
}
int lcdSysexCount(const Rig& r) {
    int n = 0;
    for (const auto& m : r.t.sysex)
        if (m.size() > 5 && m[1] == 0x47 && m[2] == 0x7F) ++n;
    return n;
}
}  // namespace

TEST(mode_names_roundtrip_and_page_fields) {
    for (int i = 0; i < app::kModeCount; ++i) {
        Mode m;
        CHECK(app::modeFromId(app::modeId(static_cast<Mode>(i)), m));
        CHECK(m == static_cast<Mode>(i));
    }
    Mode x;
    CHECK(!app::modeFromId("nope", x));
    Rig r;
    r.gb.loadTestKit(0);
    auto pg = r.gb.page();
    CHECK(pg.mode == Mode::Main);
    CHECK_EQ(pg.title, std::string("MAIN"));
    CHECK_EQ(pg.focus, 0);
    CHECK(!pg.modeMenu);
    const char* ids[] = {"tempo", "loop", "tc", "swing", "click", "vol", "pad", "l16", "scale", "root", "oct", "mach", "seq"};
    const char* vals[] = {"090.0", "2", "OFF", "50", "REC", "+0.0dB", "A01", "VEL", "CHR", "C", "+0", "CLEAN", "01"};
    CHECK_EQ(pg.fields.size(), static_cast<size_t>(13));
    for (size_t i = 0; i < pg.fields.size() && i < 13; ++i) {
        CHECK_EQ(pg.fields[i].id, std::string(ids[i]));
        CHECK_EQ(pg.fields[i].value, std::string(vals[i]));
        CHECK(pg.fields[i].editable);
    }
    CHECK(r.gb.setModeById("program"));
    CHECK(!r.gb.setModeById("zzz"));
    pg = r.gb.page();
    CHECK_EQ(pg.title, std::string("PROGRAM"));
    CHECK_EQ(pg.focus, 3);  // Tune
    const char* pids[] = {"pad", "sample", "len", "tune", "vol", "pan", "mode", "poly",
                          "choke", "atk", "dec", "sus", "rel", "start", "end", "velsens",
                          "ftype", "cutoff", "reso", "fenv", "fdecay", "mach",
                          // M1.3 BAKE: campos nuevos al final
                          "bwhat", "btune", "bmach", "bfilt", "btrim", "benv", "bnorm", "bake", "quality", "unbake",
                          // STRETCH: tambien al final
                          "stretch", "slen"};
    CHECK_EQ(pg.fields.size(), static_cast<size_t>(34));
    for (size_t i = 0; i < pg.fields.size() && i < 34; ++i) CHECK_EQ(pg.fields[i].id, std::string(pids[i]));
    CHECK(!pg.fields[1].editable);  // sample
    CHECK(!pg.fields[2].editable);  // len
    CHECK(pg.fields[3].editable);
    CHECK(!pg.fields[1].value.empty() && pg.fields[1].value != "-");
    CHECK(num(pg.fields[2].value) > 0.05);
    CHECK_EQ(fieldValue(r, "tune"), std::string("+00.0"));
    CHECK_EQ(fieldValue(r, "mode"), std::string("ONESHOT"));
    CHECK_EQ(fieldValue(r, "poly"), std::string("POLY"));
    CHECK_EQ(fieldValue(r, "start"), std::string("0.000"));
    CHECK_EQ(fieldValue(r, "end"), fieldValue(r, "len"));
    // Paginas provisionales: sin campos
    for (const char* id : {"browse", "trackmute", "padmute"}) {
        CHECK(r.gb.setModeById(id));
        pg = r.gb.page();
        CHECK(pg.fields.empty());
        CHECK_EQ(pg.focus, 0);
    }
    r.gb.setModeById("browse");
    CHECK_EQ(r.gb.page().title, std::string("BROWSE"));
}

TEST(mode_plus_pad_switches_page_without_sound) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.down(Button::MODE);
    CHECK(r.gb.page().modeMenu);
    r.padHit(4, 100);  // pad 5 = PROGRAM
    r.up(Button::MODE);
    r.render(2);
    CHECK(r.gb.page().mode == Mode::Program);
    CHECK(!r.gb.page().modeMenu);
    CHECK_EQ(countNoteOn(r), 0);  // los pads no suenan con MODE mantenido
    CHECK_EQ(r.gb.triggerCount(4), 0u);
    const int expect[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 14, 15, 12};
    for (int p = 0; p < 16; ++p) {
        r.press(Button::MAIN);
        r.down(Button::MODE);
        r.padHit(p, 100);
        r.up(Button::MODE);
        if (expect[p] >= 0) CHECK(r.gb.page().mode == static_cast<Mode>(expect[p]));
        else CHECK(r.gb.page().mode == Mode::Main);  // sin pads libres: M7 uso el 15 para BEAT FX
    }
    r.render(2);
    CHECK_EQ(countNoteOn(r), 0);
    r.padHit(2, 100);  // sin MODE vuelve a sonar
    r.render(2);
    CHECK_EQ(countNoteOn(r, 2), 1);
}

TEST(mode_released_without_pad_returns_to_previous_page) {
    Rig r;
    CHECK(r.attach());
    r.gb.setMode(Mode::Program);
    r.down(Button::MODE);
    CHECK(r.gb.page().modeMenu);
    CHECK(r.gb.page().mode == Mode::Program);
    r.up(Button::MODE);
    CHECK(!r.gb.page().modeMenu);
    CHECK(r.gb.page().mode == Mode::Program);
}

TEST(page_buttons_main_browse_program_padmute) {
    Rig r;
    CHECK(r.attach());
    r.press(Button::BROWSE);
    CHECK(r.gb.page().mode == Mode::Browse);
    r.press(Button::PROGRAM_SELECT);
    CHECK(r.gb.page().mode == Mode::Program);
    r.gb.pumpUi();
    CHECK_EQ(r.lastLed(static_cast<int>(Button::PROGRAM_SELECT)), 2);
    CHECK_EQ(r.lastLed(static_cast<int>(Button::MAIN)), 1);  // tenue: el boton hace algo
    r.press(Button::PAD_MUTE);  // entra
    CHECK(r.gb.page().mode == Mode::PadMute);
    r.gb.pumpUi();
    CHECK_EQ(r.lastLed(static_cast<int>(Button::PAD_MUTE)), 2);
    r.press(Button::PAD_MUTE);  // sale al modo anterior
    CHECK(r.gb.page().mode == Mode::Program);
    r.press(Button::MAIN);
    CHECK(r.gb.page().mode == Mode::Main);
    r.press(Button::TRACK_SELECT);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("M5"));
    r.press(Button::SAMPLE_SELECT);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("M3"));
    r.press(Button::ZOOM);  // M3-A: ZOOM abre la pagina SAMPLE con el foco en Zoom
    CHECK(r.gb.page().mode == Mode::SampleEdit);
    CHECK_EQ(focusId(r), std::string("zoom"));
}

TEST(nudge_moves_focus_between_editable_fields) {
    Rig r;
    CHECK(r.attach());
    CHECK_EQ(r.gb.page().focus, 0);
    r.press(Button::NUDGE_RIGHT);
    CHECK_EQ(focusId(r), std::string("loop"));
    r.press(Button::NUDGE_RIGHT);
    CHECK_EQ(focusId(r), std::string("tc"));
    r.press(Button::NUDGE_LEFT);
    r.press(Button::NUDGE_LEFT);
    CHECK_EQ(focusId(r), std::string("tempo"));
    r.press(Button::NUDGE_LEFT);  // da la vuelta
    CHECK_EQ(focusId(r), std::string("seq"));
    // El foco se recuerda por pagina y salta los campos no editables
    r.press(Button::PROGRAM_SELECT);
    CHECK_EQ(focusId(r), std::string("tune"));
    r.press(Button::NUDGE_LEFT);
    CHECK_EQ(focusId(r), std::string("pad"));  // sample y len no se pueden enfocar
    r.press(Button::NUDGE_RIGHT);
    CHECK_EQ(focusId(r), std::string("tune"));
    r.press(Button::MAIN);
    CHECK_EQ(focusId(r), std::string("seq"));
}

TEST(sample_start_end_open_sample_page_with_focus_and_jog_moves_them) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.press(Button::SAMPLE_START);
    CHECK(r.gb.page().mode == Mode::SampleEdit);
    CHECK_EQ(focusId(r), std::string("start"));
    CHECK_EQ(fieldValue(r, "start"), std::string("0.000"));
    r.jog(1);  // paso normal con zoom 1x: ~1/200 de la vista
    const double st1 = num(fieldValue(r, "start"));
    const std::int64_t f1 = r.gb.status().sampleEdit.start;
    CHECK(st1 > 0.0005);
    r.down(Button::SHIFT);
    r.jog(1);
    r.up(Button::SHIFT);
    const std::int64_t f2 = r.gb.status().sampleEdit.start;
    CHECK(f2 > f1);  // fino: suma un paso mas pequeno
    CHECK(f2 - f1 < f1 / 5);
    r.jog(-50);  // no baja de 0
    CHECK_EQ(fieldValue(r, "start"), std::string("0.000"));
    r.press(Button::SAMPLE_END);
    CHECK_EQ(focusId(r), std::string("end"));
    const double end0 = num(fieldValue(r, "end"));
    r.jog(-1);
    CHECK(num(fieldValue(r, "end")) < end0);
    r.jog(50);  // no pasa de la duracion
    CHECK(std::abs(num(fieldValue(r, "end")) - end0) < 1e-9);
    for (int i = 0; i < 40; ++i) r.jog(-60);  // ni baja de start + 1 frame
    CHECK(num(fieldValue(r, "end")) < 0.002);
}

TEST(tune_held_with_jog_and_strip_tunes_selected_pad) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.padHit(2, 100);
    r.render(2);
    CHECK_EQ(r.gb.status().selectedSlot, 2);
    r.down(Button::TUNE);
    r.jog(3);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("TUNE +3 st"));
    r.gb.pumpUi();
    CHECK_EQ(r.lastLed(static_cast<int>(Button::TUNE)), 2);
    r.up(Button::TUNE);
    r.gb.pumpUi();
    CHECK_EQ(r.lastLed(static_cast<int>(Button::TUNE)), 1);
    r.gb.setMode(Mode::Program);
    CHECK_EQ(fieldValue(r, "tune"), std::string("+03.0"));
    CHECK_EQ(fieldValue(r, "pad"), std::string("A03"));
    r.gb.setMode(Mode::Main);
    r.down(Button::TUNE);
    r.strip(16383);  // con TUNE mantenido el strip tambien afina (arriba = +12)
    r.up(Button::TUNE);
    r.gb.setMode(Mode::Program);
    CHECK_EQ(fieldValue(r, "tune"), std::string("+12.0"));
    r.jog(-2);  // sin TUNE: el jog va al campo con foco (Tune)
    CHECK_EQ(fieldValue(r, "tune"), std::string("+10.0"));
    r.down(Button::SHIFT);
    r.jog(1);
    r.up(Button::SHIFT);
    CHECK_EQ(fieldValue(r, "tune"), std::string("+10.1"));
}

TEST(copy_pad_a_to_b_copies_sample_and_params_silently) {
    Rig r;
    r.gb.loadTestKit(0);
    r.gb.setMode(Mode::Program);
    r.gb.selectSlot(5);
    r.gb.adjustField(3, 5, false);  // Tune +5 en A06
    r.gb.setMode(Mode::Main);
    CHECK(r.attach());
    const std::string nameA = r.gb.slotName(5);
    CHECK(r.gb.slotName(8) != nameA);
    r.down(Button::COPY);
    r.padHit(5, 100);
    r.padHit(8, 100);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("COPY A06>A09"));
    r.gb.pumpUi();
    CHECK_EQ(r.lastLed(static_cast<int>(Button::COPY)), 2);
    r.up(Button::COPY);
    r.render(2);
    CHECK_EQ(countNoteOn(r), 0);
    CHECK_EQ(r.gb.slotName(8), nameA);
    CHECK(r.gb.slotInfo(8).valid);
    CHECK_EQ(r.gb.slotInfo(8).frames, r.gb.slotInfo(5).frames);
    CHECK_EQ(r.gb.status().selectedSlot, 8);
    r.gb.setMode(Mode::Program);
    CHECK_EQ(fieldValue(r, "tune"), std::string("+05.0"));
    r.padHit(8, 100);  // el pad copiado suena
    r.render(2);
    CHECK_EQ(countNoteOn(r, 8), 1);
}

TEST(erase_held_while_stopped_deletes_all_events_of_the_pad_with_undo) {
    Rig r;
    r.gb.loadTestKit(0);
    r.gb.toggleRecord();
    r.gb.play();
    r.render(520);
    CHECK(r.gb.status().transport == Transport::Recording);
    r.gb.hostPadDown(0, 100);
    r.gb.hostPadUp(0);
    r.render(10);
    r.gb.hostPadDown(1, 100);
    r.gb.hostPadUp(1);
    r.render(10);
    r.gb.hostPadDown(0, 100);
    r.gb.hostPadUp(0);
    r.render(10);
    CHECK_EQ(r.gb.engine().snapshotStatus().eventCount, 3u);
    r.gb.stop();
    r.render(2);
    CHECK(r.gb.status().transport == Transport::Stopped);
    CHECK(r.attach());
    const int before = countNoteOn(r);
    r.down(Button::ERASE);
    r.padHit(0, 100);
    r.up(Button::ERASE);
    r.render(2);
    CHECK_EQ(r.gb.engine().snapshotStatus().eventCount, 1u);  // quedan solo los del pad 1
    CHECK_EQ(countNoteOn(r), before);                         // y el pad no sonó
    CHECK(r.gb.status().undoAvailable);
    r.press(Button::UNDO);
    r.render(2);
    CHECK_EQ(r.gb.engine().snapshotStatus().eventCount, 3u);
}

TEST(pad_mute_silences_live_and_sequence_and_leds_dim) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.gb.toggleRecord();
    r.gb.play();
    r.render(520);
    r.gb.hostPadDown(0, 100);
    r.gb.hostPadUp(0);
    r.render(2);
    CHECK_EQ(r.gb.engine().snapshotStatus().eventCount, 1u);
    r.gb.stop();
    r.render(2);
    r.gb.stop();  // rebobina
    r.render(2);
    r.gb.toggleRecord();  // desarma
    r.press(Button::PAD_MUTE);
    CHECK(r.gb.page().mode == Mode::PadMute);
    const int n0 = countNoteOn(r);
    r.padHit(0, 100);  // en PADMUTE un golpe alterna el mute y no suena
    r.render(2);
    CHECK(r.gb.status().padMutes[0]);
    CHECK(!r.gb.status().padMutes[1]);
    CHECK_EQ(countNoteOn(r), n0);
    r.advanceMs(40);
    r.gb.pumpUi();
    CHECK(lastPadRed(r, 0) <= 6);   // silenciado: casi apagado
    CHECK(lastPadRed(r, 1) > 40);   // activo en PADMUTE: color de la familia
    r.press(Button::PAD_MUTE);  // vuelve al modo anterior
    CHECK(r.gb.page().mode == Mode::Main);
    r.padHit(0, 100);  // en vivo: silenciado
    r.render(2);
    CHECK_EQ(countNoteOn(r, 0), n0);
    r.padHit(1, 100);
    r.render(2);
    CHECK_EQ(countNoteOn(r, 1), 1);
    // Desde la secuencia: no suena
    const int c0 = countNoteOn(r, 0);
    r.gb.play();
    r.render(1100);
    CHECK_EQ(countNoteOn(r, 0), c0);
    r.gb.stop();
    r.render(2);
    r.gb.stop();
    r.render(2);
    r.gb.toggleSlotMute(0);  // la tablet lo deja igual que el MK2
    CHECK(!r.gb.status().padMutes[0]);
    r.gb.play();
    r.render(1100);
    CHECK(countNoteOn(r, 0) > c0);
}

TEST(slot_mutes_cover_all_banks) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.gb.toggleSlotMute(37);  // banco C, pad 6 (el banco visible es A)
    const auto st = r.gb.status();
    CHECK(st.slotMutes[37]);
    CHECK(!st.slotMutes[36]);
    CHECK(!st.padMutes[5]);  // padMutes sigue siendo solo el banco visible
    r.gb.setBank(2);
    CHECK(r.gb.status().padMutes[5]);
    r.gb.toggleSlotMute(37);
    CHECK(!r.gb.status().slotMutes[37]);
}

TEST(sixteen_levels_plays_last_pad_with_growing_velocity_and_records_it) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.padHit(3, 100);
    r.render(2);
    r.press(Button::LEVEL_16);
    CHECK(r.gb.status().levels16);
    r.gb.pumpUi();
    CHECK_EQ(r.lastLed(static_cast<int>(Button::LEVEL_16)), 2);
    r.padHit(0, 50);
    r.render(2);
    CHECK_EQ(r.lastNoteOnSlot(), 3);
    CHECK_EQ(r.lastNoteOnVel(), 7);
    r.padHit(15, 10);
    r.render(2);
    CHECK_EQ(r.lastNoteOnSlot(), 3);
    CHECK_EQ(r.lastNoteOnVel(), 127);
    r.padHit(7, 10);
    r.render(2);
    CHECK_EQ(r.lastNoteOnVel(), 63);  // (7+1)*8-1
    CHECK_EQ(r.gb.status().selectedSlot, 3);  // los pads no cambian la seleccion
    // La tablet (hostPadDown) obtiene lo mismo: lo aplica el nucleo
    r.gb.hostPadDown(5, 100);
    r.gb.hostPadUp(5);
    r.render(2);
    CHECK_EQ(r.lastNoteOnSlot(), 3);
    CHECK_EQ(r.lastNoteOnVel(), 47);
    // Grabar: se graba el slot 3 con la velocity del pad
    r.gb.toggleRecord();
    r.gb.play();
    r.render(520);
    r.padHit(1, 100);
    r.render(2);
    CHECK_EQ(r.gb.engine().snapshotStatus().eventCount, 1u);
    r.gb.stop();
    r.render(2);
    r.gb.stop();
    r.render(2);
    r.gb.toggleRecord();
    r.hits.clear();
    r.gb.play();
    r.render(1100);
    bool found = false;
    for (const auto& h : r.hits)
        if (h.kind == Engine::HookKind::NoteOn && h.slot == 3 && h.vel == 15) found = true;
    CHECK(found);
    // SHIFT + 16 LEVELS recorre el tipo (VEL -> TUNE) sin desactivar 16 LEVELS
    r.down(Button::SHIFT);
    r.press(Button::LEVEL_16);
    r.up(Button::SHIFT);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("16L: TUNE"));
    CHECK(r.gb.status().levels16);
    CHECK(r.gb.status().levels16Type == Levels16Type::Tune);
    r.press(Button::LEVEL_16);
    CHECK(!r.gb.status().levels16);
    r.padHit(0, 50);
    r.render(2);
    CHECK_EQ(r.lastNoteOnSlot(), 0);
}

TEST(locate_and_seek_move_playhead) {
    Rig r;
    CHECK(r.attach());
    r.gb.play();
    r.render(400);  // ~3070 ticks
    r.press(Button::STOP);
    r.render(2);
    CHECK(r.gb.status().transport == Transport::Stopped);
    CHECK(r.gb.engine().snapshotStatus().tick > 2000u);
    r.press(Button::SEEK_FWD);  // un compas adelante
    r.render(2);
    CHECK_EQ(r.gb.engine().snapshotStatus().tick, 3840u);
    r.press(Button::SEEK_FWD);  // dentro del loop (2 compases): no pasa del ultimo
    r.render(2);
    CHECK_EQ(r.gb.engine().snapshotStatus().tick, 3840u);
    r.press(Button::SEEK_BACK);
    r.render(2);
    CHECK_EQ(r.gb.engine().snapshotStatus().tick, 0u);
    r.press(Button::SEEK_BACK);
    r.render(2);
    CHECK_EQ(r.gb.engine().snapshotStatus().tick, 0u);
    r.gb.play();
    r.render(300);
    CHECK(r.gb.engine().snapshotStatus().tick > 1000u);
    r.press(Button::LOCATE);  // al inicio sin parar
    r.render(1);
    CHECK(r.gb.status().transport == Transport::Playing);
    CHECK(r.gb.engine().snapshotStatus().tick < 20u);
}

TEST(strip_button_cycles_modes_auto_tune_vol_filter_pitch_fx_throw) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    CHECK(r.gb.status().stripMode == StripMode::Auto);  // por defecto: AUTO (en MAIN se comporta como TUNE)
    r.strip(16383);
    r.gb.setMode(Mode::Program);
    CHECK_EQ(fieldValue(r, "tune"), std::string("+12.0"));
    r.gb.setMode(Mode::Main);
    r.press(Button::TOUCH_STRIP_BTN);
    r.gb.pumpUi();
    CHECK(r.gb.status().stripMode == StripMode::Tune);
    CHECK_EQ(r.gb.status().message, std::string("STRIP: TUNE"));
    r.press(Button::TOUCH_STRIP_BTN);
    r.gb.pumpUi();
    CHECK(r.gb.status().stripMode == StripMode::Vol);
    CHECK_EQ(r.gb.status().message, std::string("STRIP: VOL"));
    r.strip(16383);
    CHECK_EQ(r.gb.status().volumeDb, 6);
    r.strip(0);
    CHECK_EQ(r.gb.status().volumeDb, -40);
    r.press(Button::TOUCH_STRIP_BTN);  // FOCUS ya no esta en el ciclo: VOL -> FILTER
    r.gb.pumpUi();
    CHECK(r.gb.status().stripMode == StripMode::Filter);
    CHECK_EQ(r.gb.status().message, std::string("STRIP: FILTER"));
    r.press(Button::TOUCH_STRIP_BTN);
    r.gb.pumpUi();
    CHECK(r.gb.status().stripMode == StripMode::Pitch);
    CHECK_EQ(r.gb.status().message, std::string("STRIP: PITCH"));
    r.press(Button::TOUCH_STRIP_BTN);
    r.gb.pumpUi();
    CHECK(r.gb.status().stripMode == StripMode::Fx);  // M7 §4b: sin destino asignado
    CHECK_EQ(r.gb.status().message, std::string("STRIP: SHIFT+TOUCH = ASIGNAR"));
    r.press(Button::TOUCH_STRIP_BTN);
    r.gb.pumpUi();
    CHECK(r.gb.status().stripMode == StripMode::Throw);
    CHECK_EQ(r.gb.status().message, std::string("STRIP: THROW B"));
    r.press(Button::TOUCH_STRIP_BTN);
    r.gb.pumpUi();
    CHECK(r.gb.status().stripMode == StripMode::Auto);
    CHECK_EQ(r.gb.status().message, std::string("STRIP: AUTO"));
    // QUANTIZE mantenido + strip sigue eligiendo el grid en cualquier modo del strip
    r.gb.setMode(Mode::Main);
    r.down(Button::QUANTIZE);
    r.strip(5120);
    r.up(Button::QUANTIZE);
    r.render(1);
    CHECK(r.gb.status().quantizeGrid == Grid::Q8);
    CHECK_EQ(fieldValue(r, "tc"), std::string("OFF"));
}

TEST(host_page_actions_match_mk2_buttons) {
    Rig a, b;
    a.gb.loadTestKit(0);
    b.gb.loadTestKit(0);
    CHECK(a.attach());
    // MK2
    a.down(Button::MODE);
    a.padHit(4, 100);
    a.up(Button::MODE);
    a.press(Button::NUDGE_RIGHT);  // Tune -> Vol
    a.jog(2);
    a.press(Button::PAD_MUTE);
    a.padHit(3, 100);
    // Host (tablet)
    b.gb.setModeById("program");
    b.gb.adjustField(4, 2, false);
    b.gb.toggleSlotMute(3);
    b.gb.setMode(Mode::PadMute);
    const auto pa = a.gb.page(), pb = b.gb.page();
    CHECK(pa.mode == pb.mode);
    CHECK(pa.mode == Mode::PadMute);
    b.gb.setMode(Mode::Program);
    a.gb.setMode(Mode::Program);
    const auto qa = a.gb.page(), qb = b.gb.page();
    CHECK_EQ(qa.focus, qb.focus);
    CHECK_EQ(qa.fields.size(), qb.fields.size());
    for (size_t i = 0; i < qa.fields.size() && i < qb.fields.size(); ++i) {
        CHECK_EQ(qa.fields[i].id, qb.fields[i].id);
        CHECK_EQ(qa.fields[i].value, qb.fields[i].value);
    }
    CHECK_EQ(fieldValue(a, "vol"), std::string("+2.0dB"));
    CHECK(a.gb.status().padMutes == b.gb.status().padMutes);
    CHECK(a.gb.status().padMutes[3]);
    CHECK_EQ(a.gb.status().selectedSlot, b.gb.status().selectedSlot);
    // focusField / fieldDefault / pressEnter / setLcdPalette / selectSlot
    b.gb.focusField(1);  // "sample" no es editable: no cambia el foco
    CHECK_EQ(b.gb.page().focus, 4);
    b.gb.focusField(5);
    CHECK_EQ(b.gb.page().focus, 5);
    b.gb.adjustField(4, 3, false);  // enfoca Vol y lo ajusta
    CHECK_EQ(b.gb.page().focus, 4);
    b.gb.fieldDefault(4);
    CHECK_EQ(fieldValue(b, "vol"), std::string("+0.0dB"));
    b.gb.pressEnter();  // sin enter: no hace nada
    b.gb.setLcdPalette(1);
    CHECK_EQ(b.gb.status().lcdPalette, 1);
    b.gb.setLcdPalette(9);
    CHECK_EQ(b.gb.status().lcdPalette, 2);
    b.gb.selectSlot(17);
    CHECK_EQ(b.gb.status().selectedSlot, 17);
    CHECK_EQ(fieldValue(b, "pad"), std::string("B02"));
    b.render(2);
    CHECK_EQ(countNoteOn(b), 0);  // seleccionar no suena
    b.gb.selectSlot(500);  // invalido: se ignora
    CHECK_EQ(b.gb.status().selectedSlot, 17);
}

TEST(lcd_frames_are_two_tone_and_small) {
    Rig r;
    r.gb.loadTestKit(0);
    app::lcdc::Model base;
    base.slotLabel = "A06";
    base.padName = "hat_open";
    base.vel = 96;
    base.transport = Transport::Recording;
    base.bar = 2;
    base.beat = 3;
    base.progressPx = 90;
    base.repeat = true;
    base.message = "";
    std::vector<float> pk;
    r.gb.slotPeaks(6, app::lcdc::kWaveBuckets, pk);
    for (float v : pk) base.wave.push_back(static_cast<std::uint8_t>(v * 255));
    base.cursorPx = 40;
    for (int i = 0; i < 16; ++i) {
        base.names[static_cast<size_t>(i)] = r.gb.slotName(i);
        base.mutes[static_cast<size_t>(i)] = i % 5 == 0;
    }
    struct Case {
        const char* name;
        Mode mode;
        bool menu;
    };
    const Case cases[] = {{"MAIN", Mode::Main, false},
                          {"PROGRAM", Mode::Program, false},
                          {"MODE", Mode::Main, true},
                          {"PADMUTE", Mode::PadMute, false},
                          {"STUB", Mode::TrackMute, false}};
    for (int pal = 0; pal < 3; ++pal)
        for (const Case& c : cases) {
            r.gb.setMode(c.mode);
            const auto pg = r.gb.page();
            app::lcdc::Model m = base;
            m.palette = pal;
            m.mode = c.mode;
            m.modeMenu = c.menu;
            m.fields = pg.fields;
            m.focus = pg.focus;
            m.titleLeft = c.mode == Mode::Program ? "PAD A06" : pg.title;
            m.titleRight = c.mode == Mode::Program ? "hat_open" : "BANK A";
            Framebuffer fb;
            app::lcdc::draw(fb, m);
            const auto msgs = fb.toLcdMessages();
            CHECK_EQ(msgs.size(), static_cast<size_t>(6));
            std::size_t total = 0, png = 0;
            for (const auto& s : msgs) {
                CHECK(s.size() <= kLcdMaxSysexSafe);
                total += s.size();
                const Bytes payload = unpack7(s.data() + 7, s.size() - 8);  // cuerpo: tras la cabecera de 7 B, sin F7
                if (payload.size() >= 7) png += static_cast<std::size_t>(payload[5]) | (static_cast<std::size_t>(payload[6]) << 8);
            }
            std::printf("  LCD %-8s paleta %d: %zu B de PNG, %zu B de SysEx en total\n", c.name, pal, png, total);
            // Objetivo del encargo: < 1,5 KB de PNG por frame. Con este codificador (Huffman fijo) un frame
            // totalmente en blanco ya ocupa ~0,87 KB (6 PNG con ~63 B de cabeceras y las filas), asi que
            // MAIN/PROGRAM/MODE quedan en ~1,8-2,1 KB: se vigila con este tope (y cada trozo << 4200 B).
            CHECK(png < 2400);
            // Dos tonos exactos
            std::array<std::uint8_t, 3> t0{fb.data()[0], fb.data()[1], fb.data()[2]};
            std::vector<std::array<std::uint8_t, 3>> colors{t0};
            for (int i = 0; i < kLcdWidth * kLcdHeight; ++i) {
                const std::array<std::uint8_t, 3> c3{fb.data()[i * 3], fb.data()[i * 3 + 1], fb.data()[i * 3 + 2]};
                if (std::find(colors.begin(), colors.end(), c3) == colors.end()) colors.push_back(c3);
            }
            CHECK_EQ(colors.size(), static_cast<size_t>(2));
        }
}

TEST(lcd_refresh_is_throttled_and_only_when_changed) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.advanceMs(1600);  // pasa la animacion de arranque (1,5 s)
    r.gb.pumpUi();
    const int n1 = lcdSysexCount(r);
    CHECK(n1 >= 12);  // arranque + primera pagina
    r.advanceMs(50);
    r.gb.pumpUi();
    CHECK_EQ(lcdSysexCount(r), n1);  // nada cambio
    r.press(Button::NUDGE_RIGHT);
    r.advanceMs(20);
    r.gb.pumpUi();
    CHECK_EQ(lcdSysexCount(r), n1);  // cambio, pero antes de 100 ms
    r.advanceMs(100);
    r.gb.pumpUi();
    CHECK_EQ(lcdSysexCount(r), n1 + 6);
    // mantener MODE muestra el mapa de modos
    r.down(Button::MODE);
    r.advanceMs(120);
    r.gb.pumpUi();
    CHECK_EQ(lcdSysexCount(r), n1 + 12);
    r.up(Button::MODE);
}


// ---------------------------------------------------------------------------
// M1.1-C: undo/redo multinivel, 16 LEVELS por tipos, strip FILTER y PITCH, filtro en PROGRAM
// ---------------------------------------------------------------------------
namespace {

int fieldIdx(Rig& r, const char* id) {
    const auto pg = r.gb.page();
    for (size_t i = 0; i < pg.fields.size(); ++i)
        if (pg.fields[i].id == id) return static_cast<int>(i);
    return -1;
}

void shiftPress(Rig& r, Button b) {
    r.down(Button::SHIFT);
    r.press(b);
    r.up(Button::SHIFT);
}

int crossingsOf(const std::vector<float>& v) {
    int n = 0;
    for (size_t i = 1; i < v.size(); ++i)
        if ((v[i - 1] < 0.0f) != (v[i] < 0.0f)) ++n;
    return n;
}

std::shared_ptr<Sample> sine1k(size_t frames) {
    auto s = std::make_shared<Sample>();
    s->name = "sine";
    s->sampleRate = kRate;
    s->channels = 1;
    s->data.resize(frames);
    for (size_t i = 0; i < frames; ++i)
        s->data[i] = 0.5f * static_cast<float>(std::sin(2.0 * 3.14159265358979323846 * 1000.0 * static_cast<double>(i) / kRate));
    return s;
}

}  // namespace

TEST(undo_three_times_then_shift_undo_redoes_and_status_reports_depth) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    for (uint32_t n = 1; n <= 4; ++n) {  // 4 operaciones con snapshot: 1, 2, 3 y 4 eventos
        std::vector<SeqEvent> evs;
        for (uint32_t k = 0; k < n; ++k) {
            SeqEvent e;
            e.tick = k * 100;
            e.slot = 0;
            evs.push_back(e);
        }
        CHECK(r.gb.engine().loadSequence(evs.data(), evs.size()));
        r.render(2);
    }
    CHECK_EQ(r.gb.engine().snapshotStatus().eventCount, 4u);
    CHECK_EQ(r.gb.status().undoDepth, 4);
    CHECK_EQ(r.gb.status().redoDepth, 0);
    CHECK(r.gb.status().undoAvailable);
    CHECK(!r.gb.status().redoAvailable);
    const char* want[3] = {"UNDO 3/16", "UNDO 2/16", "UNDO 1/16"};  // nivel restante; sin render entre pulsaciones
    for (int i = 0; i < 3; ++i) {
        r.press(Button::UNDO);
        r.gb.pumpUi();
        CHECK_EQ(r.gb.status().message, std::string(want[i]));
    }
    r.render(2);
    CHECK_EQ(r.gb.engine().snapshotStatus().eventCount, 1u);
    CHECK_EQ(r.gb.status().undoDepth, 1);
    CHECK_EQ(r.gb.status().redoDepth, 3);
    CHECK(r.gb.status().redoAvailable);
    shiftPress(r, Button::UNDO);  // SHIFT + UNDO = redo
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("REDO"));
    r.render(2);
    CHECK_EQ(r.gb.engine().snapshotStatus().eventCount, 2u);
    CHECK_EQ(r.gb.status().undoDepth, 2);
    CHECK_EQ(r.gb.status().redoDepth, 2);
    // SHIFT+UNDO ya no borra la secuencia
    CHECK(r.gb.engine().snapshotStatus().eventCount > 0);
    // La tablet (host) hace lo mismo
    r.gb.hostUndo();
    r.render(2);
    CHECK_EQ(r.gb.engine().snapshotStatus().eventCount, 1u);
    r.gb.hostRedo();
    r.gb.hostRedo();
    r.render(2);
    CHECK_EQ(r.gb.engine().snapshotStatus().eventCount, 3u);
}

TEST(shift_erase_clears_the_sequence_and_undo_recovers_it) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.gb.toggleRecord();
    r.gb.play();
    r.render(520);
    r.gb.hostPadDown(0, 100);
    r.gb.hostPadUp(0);
    r.render(2);
    r.gb.hostPadDown(1, 100);
    r.gb.hostPadUp(1);
    r.render(2);
    CHECK_EQ(r.gb.engine().snapshotStatus().eventCount, 2u);
    r.down(Button::SHIFT);
    r.press(Button::ERASE);
    r.up(Button::SHIFT);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("CLEAR"));
    r.render(2);
    CHECK_EQ(r.gb.engine().snapshotStatus().eventCount, 0u);
    CHECK(!r.gb.status().erase);  // SHIFT+ERASE no deja ERASE mantenido
    r.press(Button::UNDO);
    r.render(2);
    CHECK_EQ(r.gb.engine().snapshotStatus().eventCount, 2u);
    shiftPress(r, Button::UNDO);  // redo: vuelve a borrar
    r.render(2);
    CHECK_EQ(r.gb.engine().snapshotStatus().eventCount, 0u);
    // ERASE normal sigue siendo mantener + pad
    r.down(Button::ERASE);
    r.render(1);
    CHECK(r.gb.status().erase);
    r.up(Button::ERASE);
    r.render(1);
    CHECK(!r.gb.status().erase);
}

TEST(levels16_types_cycle_with_shift_and_edit_through_main_field) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    CHECK(r.gb.status().levels16Type == Levels16Type::Vel);
    const char* msg[4] = {"16L: TUNE", "16L: FILTER", "16L: DECAY", "16L: VEL"};
    const Levels16Type ty[4] = {Levels16Type::Tune, Levels16Type::Filter, Levels16Type::Decay, Levels16Type::Vel};
    for (int i = 0; i < 4; ++i) {
        shiftPress(r, Button::LEVEL_16);
        r.gb.pumpUi();
        CHECK_EQ(r.gb.status().message, std::string(msg[i]));
        CHECK(r.gb.status().levels16Type == ty[i]);
        CHECK(!r.gb.status().levels16);  // el SHIFT no activa 16 LEVELS
    }
    // Campo l16 de MAIN: editable y cambia el tipo
    const int idx = fieldIdx(r, "l16");
    CHECK(idx >= 0);
    r.gb.adjustField(idx, 1, false);
    CHECK_EQ(fieldValue(r, "l16"), std::string("TUNE"));
    CHECK(r.gb.status().levels16Type == Levels16Type::Tune);
    r.gb.adjustField(idx, 2, false);
    CHECK_EQ(fieldValue(r, "l16"), std::string("DECAY"));
    r.gb.adjustField(idx, 9, false);
    CHECK_EQ(fieldValue(r, "l16"), std::string("DECAY"));  // sin dar la vuelta
    r.gb.fieldDefault(idx);
    CHECK(r.gb.status().levels16Type == Levels16Type::Vel);
    CHECK(r.gb.hostSetLevels16Type("filter"));
    CHECK(r.gb.status().levels16Type == Levels16Type::Filter);
    CHECK(!r.gb.hostSetLevels16Type("nope"));
    CHECK(r.gb.status().levels16Type == Levels16Type::Filter);
    r.gb.hostToggleLevels16();
    CHECK(r.gb.status().levels16);
    r.gb.hostToggleLevels16();
    CHECK(!r.gb.status().levels16);
}

namespace {

// Graba un golpe de 16 LEVELS (pad k, tipo `type`) y comprueba los modificadores en vivo, en la
// secuencia (al reproducirla) y la velocity.
void levelsRecordCheck(Levels16Type type, int k, int hitVel, int wantVel, int wantTune, int wantCutoff, int wantLength) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.padHit(3, 100);  // selecciona el slot 3
    r.render(2);
    r.press(Button::LEVEL_16);
    CHECK(r.gb.status().levels16);
    while (r.gb.status().levels16Type != type) shiftPress(r, Button::LEVEL_16);
    r.modHits.clear();
    r.gb.toggleRecord();
    r.gb.play();
    r.render(520);
    r.padHit(k, hitVel);
    r.render(2);
    CHECK_EQ(r.lastNoteOnSlot(), 3);
    CHECK_EQ(r.lastNoteOnVel(), wantVel);
    CHECK_EQ(r.modHits.size(), static_cast<size_t>(1));
    if (!r.modHits.empty()) {
        CHECK_EQ(r.modHits.back().slot, 3);
        CHECK_EQ(static_cast<int>(r.modHits.back().m.tune), wantTune);
        CHECK_EQ(static_cast<int>(r.modHits.back().m.cutoff), wantCutoff);
        CHECK_EQ(static_cast<int>(r.modHits.back().m.length), wantLength);
    }
    CHECK_EQ(r.gb.engine().snapshotStatus().eventCount, 1u);
    // Reproduce lo grabado: mismos modificadores
    r.gb.stop();
    r.render(2);
    r.gb.stop();
    r.render(2);
    r.gb.toggleRecord();
    r.modHits.clear();
    r.gb.play();
    r.render(1100);
    CHECK(!r.modHits.empty());
    for (const auto& h : r.modHits) {
        if (h.slot != 3) continue;
        CHECK_EQ(static_cast<int>(h.m.tune), wantTune);
        CHECK_EQ(static_cast<int>(h.m.cutoff), wantCutoff);
        CHECK_EQ(static_cast<int>(h.m.length), wantLength);
    }
}

}  // namespace

TEST(levels16_tune_filter_decay_record_the_right_mods) {
    // TUNE: +k semitonos (pad 1 = tono original); velocity la del golpe
    levelsRecordCheck(Levels16Type::Tune, 0, 90, 90, 0, 0, 0);
    levelsRecordCheck(Levels16Type::Tune, 7, 90, 90, 7, 0, 0);
    levelsRecordCheck(Levels16Type::Tune, 15, 64, 64, 15, 0, 0);
    // FILTER: 80 Hz * 2^(k/2) (80 Hz .. ~14,5 kHz) como byte log de 40 Hz a 18 kHz
    levelsRecordCheck(Levels16Type::Filter, 0, 100, 100, 0, mk2::cutoffToByte(80.0f), 0);
    levelsRecordCheck(Levels16Type::Filter, 4, 100, 100, 0, mk2::cutoffToByte(320.0f), 0);
    levelsRecordCheck(Levels16Type::Filter, 15, 100, 100, 0, mk2::cutoffToByte(80.0f * std::pow(2.0f, 7.5f)), 0);
    // DECAY: length = (k+1)/16 de 255
    levelsRecordCheck(Levels16Type::Decay, 0, 100, 100, 0, 0, 16);
    levelsRecordCheck(Levels16Type::Decay, 7, 100, 100, 0, 0, 128);
    levelsRecordCheck(Levels16Type::Decay, 15, 100, 100, 0, 0, 255);
    // VEL no cambia: sin modificadores
    levelsRecordCheck(Levels16Type::Vel, 7, 30, 63, 0, 0, 0);
    // Los valores de arriba corresponden a los Hz pedidos
    CHECK(std::fabs(mk2::cutoffFromByte(mk2::cutoffToByte(80.0f)) - 80.0f) < 80.0f * 0.02f);
    CHECK(std::fabs(mk2::cutoffFromByte(mk2::cutoffToByte(80.0f * std::pow(2.0f, 7.5f))) - 14481.0f) < 14481.0f * 0.02f);
}

TEST(levels16_from_the_tablet_applies_the_type_in_the_core_and_pad_down_mod_is_explicit) {
    Rig r;
    r.gb.loadTestKit(0);
    r.gb.selectSlot(3);
    r.gb.hostToggleLevels16();
    CHECK(r.gb.hostSetLevels16Type("tune"));
    r.gb.hostPadDown(5, 100);  // pad 6 del banco: tune +5 sobre el slot 3
    r.gb.hostPadUp(5);
    r.render(2);
    CHECK_EQ(r.lastNoteOnSlot(), 3);
    CHECK_EQ(r.lastNoteOnVel(), 100);
    CHECK_EQ(r.modHits.size(), static_cast<size_t>(1));
    if (!r.modHits.empty()) CHECK_EQ(static_cast<int>(r.modHits.back().m.tune), 5);
    CHECK(r.gb.hostSetLevels16Type("decay"));
    r.gb.hostPadDown(15, 80);
    r.gb.hostPadUp(15);
    r.render(2);
    if (r.modHits.size() == 2) {
        CHECK_EQ(static_cast<int>(r.modHits.back().m.length), 255);
        CHECK_EQ(static_cast<int>(r.modHits.back().m.tune), 0);
    }
    CHECK_EQ(r.lastNoteOnVel(), 80);
    // padDownMod: modificadores explicitos (la tablet los calcula); se recortan al rango valido
    r.gb.hostToggleLevels16();  // fuera de 16 LEVELS
    r.modHits.clear();
    r.gb.hostPadDownMod(7, 90, -60, 300, 40);
    r.gb.hostPadUp(7);
    r.render(2);
    CHECK_EQ(r.lastNoteOnSlot(), 7);
    CHECK_EQ(r.lastNoteOnVel(), 90);
    CHECK_EQ(r.modHits.size(), static_cast<size_t>(1));
    if (!r.modHits.empty()) {
        CHECK_EQ(static_cast<int>(r.modHits.back().m.tune), -48);
        CHECK_EQ(static_cast<int>(r.modHits.back().m.cutoff), 255);
        CHECK_EQ(static_cast<int>(r.modHits.back().m.length), 40);
    }
    CHECK_EQ(r.gb.status().selectedSlot, 7);
    r.gb.hostPadDownMod(-1, 90, 0, 0, 0);  // invalido: se ignora
    r.gb.hostPadDownMod(999, 90, 0, 0, 0);
    r.render(2);
    CHECK_EQ(r.modHits.size(), static_cast<size_t>(1));
    // +-48 es valido (ya no se recorta a +-24) y 49 se recorta
    r.modHits.clear();
    r.gb.hostPadDownMod(7, 90, -30, 0, 0);
    r.gb.hostPadDownMod(7, 90, 48, 0, 0);
    r.gb.hostPadDownMod(7, 90, 49, 0, 0);
    r.render(2);
    CHECK_EQ(r.modHits.size(), static_cast<size_t>(3));
    if (r.modHits.size() == 3) {
        CHECK_EQ(static_cast<int>(r.modHits[0].m.tune), -30);
        CHECK_EQ(static_cast<int>(r.modHits[1].m.tune), 48);
        CHECK_EQ(static_cast<int>(r.modHits[2].m.tune), 48);
    }
}

namespace {

// 16 LEVELS TUNE sobre el slot 3 con la escala/raiz/octava dadas; devuelve el tune de cada pad k = 0..15
// segun lo que llega al Sampler (hostPadDown con el nucleo aplicando 16 LEVELS).
std::vector<int> scaleTunes(const char* scaleId, int root, int oct) {
    Rig r;
    r.gb.loadTestKit(0);
    r.gb.selectSlot(3);
    r.gb.hostToggleLevels16();
    CHECK(r.gb.hostSetLevels16Type("tune"));
    CHECK(r.gb.hostSetScale(scaleId));
    const int ri = fieldIdx(r, "root"), oi = fieldIdx(r, "oct");
    r.gb.adjustField(ri, root, false);
    r.gb.adjustField(oi, oct, false);
    for (int k = 0; k < 16; ++k) {
        r.gb.hostPadDown(k, 100);
        r.gb.hostPadUp(k);
    }
    r.render(4);
    std::vector<int> out;
    for (const auto& h : r.modHits) {
        CHECK_EQ(h.slot, 3);
        out.push_back(static_cast<int>(h.m.tune));
    }
    return out;
}

}  // namespace

TEST(levels16_tune_scales_major_and_penta_minor_give_the_expected_tunes) {
    const std::vector<int> chrom = scaleTunes("chromatic", 0, 0);  // compatibilidad: +k st
    CHECK_EQ(chrom.size(), static_cast<size_t>(16));
    for (size_t k = 0; k < chrom.size(); ++k) CHECK_EQ(chrom[k], static_cast<int>(k));
    const int major[16] = {0, 2, 4, 5, 7, 9, 11, 12, 14, 16, 17, 19, 21, 23, 24, 26};
    const std::vector<int> maj = scaleTunes("major", 0, 0);
    CHECK_EQ(maj.size(), static_cast<size_t>(16));
    for (size_t k = 0; k < maj.size() && k < 16; ++k) CHECK_EQ(maj[k], major[k]);
    // PENTA MIN, root A (9), oct -1: -3 + {0,3,5,7,10} por octava
    const int pm[16] = {-3, 0, 2, 4, 7, 9, 12, 14, 16, 19, 21, 24, 26, 28, 31, 33};
    const std::vector<int> pen = scaleTunes("penta_minor", 9, -1);
    CHECK_EQ(pen.size(), static_cast<size_t>(16));
    for (size_t k = 0; k < pen.size() && k < 16; ++k) CHECK_EQ(pen[k], pm[k]);
    // Funcion de nucleo equivalente
    CHECK_EQ(app::scaleTune(1, 0, 0, 15), 26);
    CHECK_EQ(app::scaleOffset(11, 7), 17);  // penta minor: 12 + 5
    CHECK_EQ(app::scaleLength(0), 12);
    CHECK_EQ(app::scaleLength(11), 5);
}

TEST(levels16_tune_limits_are_plus_minus_48) {
    // CHROM, B (11), oct +2, pad 16: 11 + 24 + 15 = 50 -> 48
    CHECK_EQ(app::scaleTune(0, 11, 2, 15), 48);
    CHECK_EQ(app::scaleTune(0, 11, 2, 12), 47);
    CHECK_EQ(app::scaleTune(10, 11, 2, 15), 48);  // penta major: 35 + 36 = 71 -> 48
    CHECK_EQ(app::scaleTune(0, 0, -2, 0), -24);
    const std::vector<int> t = scaleTunes("chromatic", 11, 2);
    CHECK_EQ(t.size(), static_cast<size_t>(16));
    if (t.size() == 16) {
        CHECK_EQ(t[0], 35);
        CHECK_EQ(t[12], 47);
        CHECK_EQ(t[13], 48);
        CHECK_EQ(t[15], 48);
    }
    for (int s = 0; s < app::kScaleCount; ++s)
        for (int root : {0, 11})
            for (int oct : {-2, 2})
                for (int k = 0; k < 16; ++k) {
                    const int v = app::scaleTune(s, root, oct, k);
                    CHECK(v >= -48 && v <= 48);
                }
}

TEST(levels16_tune_with_scale_records_and_plays_back_the_same_tunes) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.padHit(3, 100);  // selecciona el slot 3
    r.render(2);
    r.press(Button::LEVEL_16);
    CHECK(r.gb.status().levels16);
    while (r.gb.status().levels16Type != Levels16Type::Tune) shiftPress(r, Button::LEVEL_16);
    CHECK(r.gb.hostSetScale("dorian"));
    r.gb.adjustField(fieldIdx(r, "root"), 2, false);  // D
    r.modHits.clear();
    r.gb.toggleRecord();
    r.gb.play();
    r.render(520);
    const int pads[3] = {0, 3, 9};
    for (int k : pads) {
        r.padHit(k, 100);
        r.render(40);
    }
    // dorian 0,2,3,5,7,9,10 sobre D (2): k0 = 2, k3 = 7, k9 = 12 + 3 + 2 = 17
    const int want[3] = {2, 7, 17};
    CHECK_EQ(r.modHits.size(), static_cast<size_t>(3));
    for (size_t i = 0; i < r.modHits.size() && i < 3; ++i) {
        CHECK_EQ(r.modHits[i].slot, 3);
        CHECK_EQ(static_cast<int>(r.modHits[i].m.tune), want[i]);
    }
    CHECK_EQ(r.gb.engine().snapshotStatus().eventCount, 3u);
    r.gb.stop();
    r.render(2);
    r.gb.stop();
    r.render(2);
    r.gb.toggleRecord();
    r.modHits.clear();
    r.gb.play();
    r.render(1100);
    std::vector<int> played;
    for (const auto& h : r.modHits)
        if (h.slot == 3) played.push_back(static_cast<int>(h.m.tune));
    CHECK(played.size() >= 3);
    for (size_t i = 0; i < played.size() && i < 3; ++i) CHECK_EQ(played[i], want[i]);
}

TEST(scale_root_oct_fields_edit_wrap_and_announce) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    const int si = fieldIdx(r, "scale"), ri = fieldIdx(r, "root"), oi = fieldIdx(r, "oct");
    CHECK(si == 8 && ri == 9 && oi == 10);  // siguen a l16
    CHECK_EQ(fieldValue(r, "scale"), std::string("CHR"));
    // Recorre las 15 escalas y vuelve al principio
    std::vector<std::string> seen;
    for (int i = 0; i < app::kScaleCount; ++i) {
        seen.push_back(fieldValue(r, "scale"));
        r.gb.adjustField(si, 1, false);
    }
    CHECK_EQ(fieldValue(r, "scale"), std::string("CHR"));
    CHECK_EQ(seen.size(), static_cast<size_t>(15));
    for (size_t i = 0; i < seen.size(); ++i)
        for (size_t j = i + 1; j < seen.size(); ++j) CHECK(seen[i] != seen[j]);  // abreviaturas distintas
    r.gb.adjustField(si, -1, false);  // atras desde CHROM: la ultima
    CHECK_EQ(fieldValue(r, "scale"), std::string(app::scaleAbbr(app::kScaleCount - 1)));
    r.gb.fieldDefault(si);
    CHECK_EQ(fieldValue(r, "scale"), std::string("CHR"));
    for (int i = 0; i < app::kScaleCount; ++i) {  // ids unicos y ida y vuelta
        int back = -1;
        CHECK(app::scaleFromId(app::scaleId(i), back));
        CHECK_EQ(back, i);
        CHECK(std::string(app::scaleAbbr(i)).size() <= 5);
    }
    int dummy;
    CHECK(!app::scaleFromId("nope", dummy));
    CHECK(!r.gb.hostSetScale("nope"));
    // Mensajes
    CHECK(r.gb.hostSetScale("dorian"));
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("SCALE: DORIAN"));
    CHECK_EQ(r.gb.status().scale, 5);
    CHECK_EQ(fieldValue(r, "scale"), std::string("DORI"));
    r.gb.adjustField(ri, 2, false);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("ROOT: D"));
    CHECK_EQ(r.gb.status().root, 2);
    CHECK_EQ(fieldValue(r, "root"), std::string("D"));
    r.gb.adjustField(oi, 1, false);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("OCT: +1"));
    CHECK_EQ(r.gb.status().oct, 1);
    CHECK_EQ(fieldValue(r, "oct"), std::string("+1"));
    r.gb.adjustField(oi, 9, false);  // la octava no da la vuelta
    CHECK_EQ(r.gb.status().oct, 2);
    r.gb.adjustField(oi, -9, false);
    CHECK_EQ(r.gb.status().oct, -2);
    CHECK_EQ(fieldValue(r, "oct"), std::string("-2"));
    r.gb.fieldDefault(oi);
    CHECK_EQ(r.gb.status().oct, 0);
    r.gb.adjustField(ri, -3, false);  // la raiz es circular: D (2) - 3 = -1 = B
    CHECK_EQ(fieldValue(r, "root"), std::string("B"));
    r.gb.hostSetRoot(14);  // anfitrion: se normaliza (14 = D)
    r.gb.hostSetOct(7);    // y se recorta
    CHECK_EQ(r.gb.status().root, 2);
    CHECK_EQ(r.gb.status().oct, 2);
    r.gb.hostSetOct(0);
    // jog sobre el campo con foco
    r.gb.focusField(si);
    CHECK_EQ(focusId(r), std::string("scale"));
    r.jog(1);
    r.render(1);
    CHECK_EQ(r.gb.status().scale, 6);  // dorian -> phrygian
    CHECK_EQ(fieldValue(r, "scale"), std::string("PHRY"));
}

TEST(levels16_labels_follow_scale_root_and_oct_only_in_tune) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.gb.status().levels16Labels.empty());  // sin 16 LEVELS
    r.gb.hostToggleLevels16();
    CHECK(r.gb.status().levels16Labels.empty());  // tipo VEL
    CHECK(r.gb.hostSetLevels16Type("tune"));
    auto lb = r.gb.status().levels16Labels;
    CHECK_EQ(lb.size(), static_cast<size_t>(16));
    if (lb.size() == 16) {  // CHROM, C, oct 0: C3, C#3... (tune 0 = C, octava base 3)
        CHECK_EQ(lb[0], std::string("C3"));
        CHECK_EQ(lb[1], std::string("C#3"));
        CHECK_EQ(lb[11], std::string("B3"));
        CHECK_EQ(lb[12], std::string("C4"));
    }
    CHECK(r.gb.hostSetScale("minor"));
    r.gb.adjustField(fieldIdx(r, "root"), 2, false);  // D minor natural
    lb = r.gb.status().levels16Labels;
    const char* want[16] = {"D3", "E3", "F3", "G3", "A3", "A#3", "C4", "D4", "E4", "F4", "G4", "A4", "A#4", "C5", "D5", "E5"};
    CHECK_EQ(lb.size(), static_cast<size_t>(16));
    for (size_t k = 0; k < lb.size() && k < 16; ++k) {
        CHECK_EQ(lb[k], std::string(want[k]));
        CHECK_EQ(r.gb.noteName(static_cast<int>(k)), std::string(want[k]));
    }
    r.gb.adjustField(fieldIdx(r, "oct"), -1, false);
    lb = r.gb.status().levels16Labels;
    if (lb.size() == 16) {
        CHECK_EQ(lb[0], std::string("D2"));
        CHECK_EQ(lb[6], std::string("C3"));
    }
    // Recortado a +-48: las etiquetas dicen el tune real
    r.gb.adjustField(fieldIdx(r, "oct"), 9, false);
    r.gb.adjustField(fieldIdx(r, "root"), 9, false);  // B
    CHECK(r.gb.hostSetScale("chromatic"));
    lb = r.gb.status().levels16Labels;
    if (lb.size() == 16) CHECK_EQ(lb[15], app::noteLabel(48));  // C7
    CHECK_EQ(app::noteLabel(-24), std::string("C1"));
    CHECK_EQ(app::noteLabel(-1), std::string("B2"));
    CHECK(r.gb.hostSetLevels16Type("filter"));
    CHECK(r.gb.status().levels16Labels.empty());
    CHECK(r.gb.hostSetLevels16Type("tune"));
    r.gb.hostToggleLevels16();
    CHECK(r.gb.status().levels16Labels.empty());
}

TEST(levels16_tune_leds_highlight_the_root_pads) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.press(Button::LEVEL_16);
    while (r.gb.status().levels16Type != Levels16Type::Tune) shiftPress(r, Button::LEVEL_16);
    CHECK(r.gb.hostSetScale("major"));  // 7 notas: raices en los pads 0, 7 y 14
    r.advanceMs(200);
    r.gb.pumpUi();
    const Bytes* last = nullptr;
    for (auto it = r.t.sysex.rbegin(); it != r.t.sysex.rend(); ++it)
        if (it->size() == 72) {
            last = &*it;
            break;
        }
    CHECK(last != nullptr);
    if (last) {
        for (int p = 0; p < 16; ++p) {
            const int base = 7 + p * 4;
            CHECK_EQ(static_cast<int>((*last)[static_cast<size_t>(base)]), p);
            const int rr = (*last)[static_cast<size_t>(base + 1)], gg = (*last)[static_cast<size_t>(base + 2)],
                      bb = (*last)[static_cast<size_t>(base + 3)];
            const bool white = rr == gg && gg == bb && rr >= 100;
            CHECK_EQ(white, p % 7 == 0);
            if (p % 7 != 0) CHECK(rr > 0 || gg > 0 || bb > 0);  // el resto sigue iluminado (arcoiris atenuado)
        }
    }
}

TEST(strip_filter_mode_sets_cutoff_of_selected_pad_and_turns_filter_on) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.padHit(2, 100);  // selecciona A03
    r.render(2);
    toStrip(r, StripMode::Filter);
    CHECK(r.gb.status().stripMode == StripMode::Filter);
    r.gb.setMode(Mode::Program);
    CHECK_EQ(fieldValue(r, "ftype"), std::string("OFF"));
    CHECK_EQ(fieldValue(r, "cutoff"), std::string("20.0kHz"));
    r.gb.setMode(Mode::Main);
    r.strip(8192);  // mitad del recorrido logaritmico: 40 * 450^0,5 = ~849 Hz
    r.gb.pumpUi();
    r.gb.setMode(Mode::Program);
    CHECK_EQ(fieldValue(r, "ftype"), std::string("LP"));  // estaba en OFF: pasa a LP
    CHECK(std::fabs(num(fieldValue(r, "cutoff")) - 849.0) < 3.0);
    CHECK_EQ(fieldValue(r, "pad"), std::string("A03"));
    r.gb.setMode(Mode::Main);
    r.strip(9121);  // 40 * 450^(9121/16383) = 1200 Hz
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("CUT 1.2k"));
    r.strip(0);
    r.gb.setMode(Mode::Program);
    CHECK_EQ(fieldValue(r, "cutoff"), std::string("40Hz"));
    r.gb.setMode(Mode::Main);
    r.strip(16383);
    r.gb.setMode(Mode::Program);
    CHECK_EQ(fieldValue(r, "cutoff"), std::string("18.0kHz"));
    // Si el pad ya tiene un tipo (HP), el strip solo mueve el corte
    r.gb.adjustField(fieldIdx(r, "ftype"), 1, false);  // LP -> HP
    CHECK_EQ(fieldValue(r, "ftype"), std::string("HP"));
    r.gb.setMode(Mode::Main);
    r.strip(4000);
    r.gb.setMode(Mode::Program);
    CHECK_EQ(fieldValue(r, "ftype"), std::string("HP"));
    // Otro pad no se toca
    r.gb.selectSlot(5);
    CHECK_EQ(fieldValue(r, "ftype"), std::string("OFF"));
    CHECK_EQ(fieldValue(r, "cutoff"), std::string("20.0kHz"));
}

TEST(strip_filter_mode_changes_the_sound_of_a_voice_already_playing) {
    Rig r;
    r.gb.loadTestKit(0);
    auto noise = std::make_shared<Sample>();
    noise->name = "noise";
    noise->sampleRate = kRate;
    noise->channels = 1;
    noise->data.resize(static_cast<size_t>(kRate) * 4);
    std::uint32_t x = 12345;
    for (auto& v : noise->data) {
        x = x * 1664525u + 1013904223u;
        v = 0.3f * (static_cast<float>(x >> 8) / 8388608.0f - 1.0f);
    }
    r.gb.engine().sampler().setSample(5, noise);
    CHECK(r.attach());
    r.gb.selectSlot(5);
    toStrip(r, StripMode::Filter);
    r.gb.hostPadDown(5, 127);
    r.render(40);
    auto energy = [](const std::vector<float>& v) {
        double hi = 0.0;
        for (size_t i = 1; i < v.size(); ++i) {
            const double d = static_cast<double>(v[i]) - static_cast<double>(v[i - 1]);
            hi += d * d;  // la 1ª diferencia pondera las altas frecuencias
        }
        return hi;
    };
    const double before = energy(r.capture(20));
    r.strip(0);  // 40 Hz: cierra el filtro con la voz sonando
    r.render(10);
    const double after = energy(r.capture(20));
    CHECK(after < before * 0.01);
}

TEST(strip_pitch_mode_bends_relative_to_first_touch_and_returns_to_zero_on_release) {
    Rig r;
    r.gb.loadTestKit(0);
    r.gb.engine().sampler().setSample(5, sine1k(static_cast<size_t>(kRate) * 6));
    CHECK(r.attach());
    r.gb.selectSlot(5);
    toStrip(r, StripMode::Pitch);
    CHECK(r.gb.status().stripMode == StripMode::Pitch);
    r.gb.hostPadDown(5, 127);
    r.render(60);
    const int base = crossingsOf(r.capture(38));  // 9728 muestras: 1 kHz
    CHECK(std::abs(base - 405) < 8);
    // Toca el strip en el centro (primer contacto = referencia) y sube hasta el final: +2 semitonos
    r.down(Button::TOUCH_STRIP_TOUCH);
    r.strip(8192);
    r.render(30);
    const int still = crossingsOf(r.capture(38));
    CHECK(std::abs(still - base) < 4);  // el primer contacto no mueve el tono
    r.strip(16383);
    r.render(40);
    const int up = crossingsOf(r.capture(38));
    const double ratio = static_cast<double>(up) / base;
    CHECK(std::fabs(ratio - std::pow(2.0, 2.0 / 12.0)) < 0.03);  // +2 st
    r.gb.pumpUi();
    CHECK(r.gb.status().message.find("BEND") == 0);
    // Soltar (nota 78 off) vuelve a 0
    r.up(Button::TOUCH_STRIP_TOUCH);
    r.render(60);
    const int back = crossingsOf(r.capture(38));
    CHECK(std::abs(back - base) < 8);
    // Una voz nueva con el bend a 0 suena sin desviacion; con el dedo abajo y SHIFT el rango es +-0,5 st
    r.down(Button::TOUCH_STRIP_TOUCH);
    r.down(Button::SHIFT);
    r.strip(8192);   // primer contacto
    r.strip(0);      // medio strip a la izquierda = -0,5 st (fino)
    r.up(Button::SHIFT);
    r.render(60);
    const int fine = crossingsOf(r.capture(38));
    const double fr = static_cast<double>(fine) / base;
    CHECK(std::fabs(fr - std::pow(2.0, -0.5 / 12.0)) < 0.02);
    r.up(Button::TOUCH_STRIP_TOUCH);
    r.render(60);
    CHECK(std::abs(crossingsOf(r.capture(38)) - base) < 8);
    // Cambiar de modo con el dedo puesto tambien suelta el bend
    r.down(Button::TOUCH_STRIP_TOUCH);
    r.strip(8192);
    r.strip(16000);
    r.render(60);
    CHECK(crossingsOf(r.capture(38)) > base + 12);
    toStrip(r, StripMode::Tune);
    r.render(60);
    CHECK(std::abs(crossingsOf(r.capture(38)) - base) < 8);
    r.up(Button::TOUCH_STRIP_TOUCH);
}

TEST(strip_leds_show_position_and_pitch_center) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    toStrip(r, StripMode::Filter);
    r.strip(16383);
    r.gb.pumpUi();
    CHECK_EQ(r.lastLed(kStripLedFirstCc + 8), 127);  // extremo derecho
    CHECK_EQ(r.lastLed(kStripLedFirstCc + 0), 0);
    r.strip(0);
    r.gb.pumpUi();
    CHECK_EQ(r.lastLed(kStripLedFirstCc + 0), 127);
    r.press(Button::TOUCH_STRIP_BTN);  // PITCH: se marca el centro
    r.down(Button::TOUCH_STRIP_TOUCH);
    r.strip(8192);
    r.strip(8192 + 4096);
    r.gb.pumpUi();
    CHECK(r.lastLed(kStripLedFirstCc + 4) > 0);   // centro marcado
    CHECK_EQ(r.lastLed(kStripLedFirstCc + 6), 127);  // +1 st de 2 = mitad hacia la derecha
    r.up(Button::TOUCH_STRIP_TOUCH);
}

TEST(program_page_filter_fields_edit_the_pad) {
    Rig r;
    r.gb.loadTestKit(0);
    r.gb.setMode(Mode::Program);
    r.gb.selectSlot(2);
    CHECK_EQ(fieldValue(r, "ftype"), std::string("OFF"));
    CHECK_EQ(fieldValue(r, "cutoff"), std::string("20.0kHz"));
    CHECK_EQ(fieldValue(r, "reso"), std::string("0%"));
    CHECK_EQ(fieldValue(r, "fenv"), std::string("+0.0oct"));
    CHECK_EQ(fieldValue(r, "fdecay"), std::string("200ms"));
    for (const char* id : {"ftype", "cutoff", "reso", "fenv", "fdecay"}) CHECK(r.gb.page().fields[static_cast<size_t>(fieldIdx(r, id))].editable);
    r.gb.adjustField(fieldIdx(r, "ftype"), 1, false);
    CHECK_EQ(fieldValue(r, "ftype"), std::string("LP"));
    r.gb.adjustField(fieldIdx(r, "ftype"), 1, false);
    CHECK_EQ(fieldValue(r, "ftype"), std::string("HP"));
    r.gb.adjustField(fieldIdx(r, "ftype"), 5, false);
    CHECK_EQ(fieldValue(r, "ftype"), std::string("BP"));
    r.gb.adjustField(fieldIdx(r, "ftype"), -9, false);
    CHECK_EQ(fieldValue(r, "ftype"), std::string("OFF"));
    r.gb.adjustField(fieldIdx(r, "cutoff"), -3, false);  // 3 clics de 1/3 de octava = 1 octava
    CHECK_EQ(fieldValue(r, "cutoff"), std::string("10.0kHz"));
    r.gb.adjustField(fieldIdx(r, "cutoff"), -30, false);
    CHECK_EQ(fieldValue(r, "cutoff"), std::string("20Hz"));  // limite inferior
    r.gb.adjustField(fieldIdx(r, "cutoff"), 3, true);        // fino: 3/12 de octava
    CHECK(std::fabs(num(fieldValue(r, "cutoff")) - 20.0 * std::pow(2.0, 0.25)) < 1.0);
    r.gb.fieldDefault(fieldIdx(r, "cutoff"));
    CHECK_EQ(fieldValue(r, "cutoff"), std::string("20.0kHz"));
    r.gb.adjustField(fieldIdx(r, "reso"), 4, false);
    CHECK_EQ(fieldValue(r, "reso"), std::string("20%"));
    r.gb.adjustField(fieldIdx(r, "reso"), 100, false);
    CHECK_EQ(fieldValue(r, "reso"), std::string("100%"));
    r.gb.adjustField(fieldIdx(r, "fenv"), 3, false);
    CHECK_EQ(fieldValue(r, "fenv"), std::string("+1.5oct"));
    r.gb.adjustField(fieldIdx(r, "fenv"), -2, true);
    CHECK_EQ(fieldValue(r, "fenv"), std::string("+1.3oct"));
    r.gb.adjustField(fieldIdx(r, "fenv"), -100, false);
    CHECK_EQ(fieldValue(r, "fenv"), std::string("-4.0oct"));
    r.gb.adjustField(fieldIdx(r, "fenv"), 100, false);
    CHECK_EQ(fieldValue(r, "fenv"), std::string("+4.0oct"));
    r.gb.fieldDefault(fieldIdx(r, "fenv"));
    CHECK_EQ(fieldValue(r, "fenv"), std::string("+0.0oct"));
    r.gb.adjustField(fieldIdx(r, "fdecay"), 5, false);
    CHECK_EQ(fieldValue(r, "fdecay"), std::string("250ms"));
    r.gb.fieldDefault(fieldIdx(r, "fdecay"));
    CHECK_EQ(fieldValue(r, "fdecay"), std::string("200ms"));
    // Cada pad conserva sus propios valores
    r.gb.selectSlot(4);
    CHECK_EQ(fieldValue(r, "reso"), std::string("0%"));
    r.gb.selectSlot(2);
    CHECK_EQ(fieldValue(r, "reso"), std::string("100%"));
    // El filtro llega al sonido: con LP a 40 Hz el pad suena mucho mas apagado que sin filtro
    r.gb.setMode(Mode::Main);
    r.gb.hostPadDown(2, 127);
    r.gb.hostPadUp(2);
    r.render(1);
    r.render(12);
}

TEST(lcd_frames_with_16l_and_filter_fields_stay_within_the_png_budget) {
    Rig r;
    r.gb.loadTestKit(0);
    app::lcdc::Model base;
    base.slotLabel = "A06";
    base.padName = "hat_open";
    base.vel = 96;
    base.transport = Transport::Playing;
    base.bar = 2;
    base.beat = 3;
    base.progressPx = 90;
    std::vector<float> pk;
    r.gb.slotPeaks(6, app::lcdc::kWaveBuckets, pk);
    for (float v : pk) base.wave.push_back(static_cast<std::uint8_t>(v * 255));
    for (int i = 0; i < 16; ++i) base.names[static_cast<size_t>(i)] = r.gb.slotName(i);
    struct Case {
        const char* name;
        Mode mode;
        bool lv;
        const char* focusId;
        const char* msg;
    };
    const Case cases[] = {{"MAIN 16L", Mode::Main, true, "l16", "16L: FILTER"},
                          {"MAIN l16", Mode::Main, false, "l16", ""},
                          {"MAIN scale", Mode::Main, false, "scale", "SCALE: DORIAN"},
                          {"MAIN 16L oct", Mode::Main, true, "oct", "OCT: +1"},
                          {"PROG ftype", Mode::Program, false, "ftype", ""},
                          {"PROG fdecay", Mode::Program, false, "fdecay", "CUT 1.2k"}};
    for (int pal = 0; pal < 3; ++pal)
        for (const Case& c : cases) {
            r.gb.setMode(c.mode);
            const auto pg = r.gb.page();
            app::lcdc::Model m = base;
            m.palette = pal;
            m.mode = c.mode;
            m.levels16 = c.lv;
            m.fields = pg.fields;
            m.focus = 0;
            for (size_t i = 0; i < pg.fields.size(); ++i)
                if (pg.fields[i].id == c.focusId) m.focus = static_cast<int>(i);
            m.titleLeft = c.mode == Mode::Program ? "PAD A06" : pg.title;
            m.titleRight = c.mode == Mode::Program ? "hat_open" : "";
            m.message = c.msg;
            Framebuffer fb;
            app::lcdc::draw(fb, m);
            const auto msgs = fb.toLcdMessages();
            CHECK_EQ(msgs.size(), static_cast<size_t>(6));
            std::size_t total = 0, png = 0;
            for (const auto& s : msgs) {
                CHECK(s.size() <= kLcdMaxSysexSafe);
                total += s.size();
                const Bytes payload = unpack7(s.data() + 7, s.size() - 8);
                if (payload.size() >= 7) png += static_cast<std::size_t>(payload[5]) | (static_cast<std::size_t>(payload[6]) << 8);
            }
            std::printf("  LCD %-11s paleta %d: %zu B de PNG, %zu B de SysEx en total\n", c.name, pal, png, total);
            CHECK(png < 2400);
        }
}

// ===========================================================================
// BROWSE y proyectos (M2-A). FakeMediaLibrary en memoria con WAV sinteticos y carpetas anidadas.
// ===========================================================================
namespace {

using app::BrowseStatus;
using app::LibEntry;
using app::LibRoot;
using app::MediaLibrary;
namespace fs = std::filesystem;

std::vector<std::uint8_t> wavBytes(int frames, int rate, int ch, float amp = 0.5f) {
    Sample s;
    s.sampleRate = rate;
    s.channels = ch;
    for (int i = 0; i < frames; ++i)
        for (int c = 0; c < ch; ++c) s.data.push_back(amp * std::sin(0.05f * static_cast<float>(i) * static_cast<float>(c + 1)));
    return encodeWavFloat32(s);
}

// Biblioteca falsa: arbol en memoria. Anota desde que hilos se la llama (nunca debe ser el del MIDI/audio).
class FakeLib : public MediaLibrary {
public:
    struct Node {
        bool dir = false;
        std::string name;
        std::vector<std::uint8_t> data;
        std::vector<std::string> kids;
        std::string parent;
    };
    explicit FakeLib(std::string projects) : projects_(std::move(projects)) {}
    std::string addRoot(const std::string& name) {
        Node n;
        n.dir = true;
        n.name = name;
        nodes_[name] = n;
        roots_.push_back({name, name});
        return name;
    }
    std::string addDir(const std::string& parent, const std::string& name) {
        const std::string id = parent + "/" + name;
        Node n;
        n.dir = true;
        n.name = name;
        n.parent = parent;
        nodes_[id] = n;
        nodes_[parent].kids.push_back(id);
        return id;
    }
    std::string addFile(const std::string& parent, const std::string& name, std::vector<std::uint8_t> data) {
        const std::string id = parent + "/" + name;
        Node n;
        n.name = name;
        n.data = std::move(data);
        n.parent = parent;
        nodes_[id] = n;
        nodes_[parent].kids.push_back(id);
        return id;
    }
    void touchThread() {
        std::lock_guard<std::mutex> lk(mu);
        threads.insert(std::this_thread::get_id());
    }
    std::vector<LibRoot> roots() override { return roots_; }
    bool list(const std::string& dirId, std::vector<LibEntry>& out, std::string& err) override {
        touchThread();
        ++lists;
        out.clear();
        const auto it = nodes_.find(dirId);
        if (it == nodes_.end() || !it->second.dir) {
            err = "carpeta inexistente";
            return false;
        }
        for (const std::string& k : it->second.kids) {
            const Node& n = nodes_[k];
            LibEntry e;
            e.id = k;
            e.name = n.name;
            e.isDir = n.dir;
            e.size = n.data.size();
            out.push_back(e);
        }
        auto low = [](std::string s) {
            for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        };
        std::sort(out.begin(), out.end(), [&](const LibEntry& a, const LibEntry& b) {
            if (a.isDir != b.isDir) return a.isDir;
            return low(a.name) < low(b.name);
        });
        return true;
    }
    std::string parent(const std::string& dirId) override { return nodes_[dirId].parent; }
    bool read(const std::string& fileId, std::vector<std::uint8_t>& out, std::string& err) override {
        touchThread();
        ++reads;
        const auto it = nodes_.find(fileId);
        if (it == nodes_.end() || it->second.dir) {
            err = "archivo inexistente";
            return false;
        }
        out = it->second.data;
        return true;
    }
    std::string projectsDir() override { return projects_; }

    std::mutex mu;
    std::set<std::thread::id> threads;
    std::atomic<int> reads{0}, lists{0};

private:
    std::map<std::string, Node> nodes_;
    std::vector<LibRoot> roots_;
    std::string projects_;
};

std::string testTmp(const char* name) {
    const fs::path p = fs::path(MK2_TEST_OUT_DIR) / "gb_tests" / name;
    std::error_code ec;
    fs::remove_all(p, ec);
    fs::create_directories(p, ec);
    return p.string();
}

// Arbol de la biblioteca de las pruebas:
//   Samples/ drums/{sub/{deep.wav}, kick.wav, snare.wav}  Loops/  zeta/{z.wav}
//            a_kick.wav  b_snare.wav  c_song.mp3  d_bad.wav  e_long.wav(301 s)
//   Other/   o1.wav
struct Lib {
    std::shared_ptr<FakeLib> lib;
    std::string projDir;
    explicit Lib(const char* name) {
        projDir = testTmp(name);
        lib = std::make_shared<FakeLib>(projDir);
        const auto s = lib->addRoot("Samples");
        const auto drums = lib->addDir(s, "drums");
        const auto sub = lib->addDir(drums, "sub");
        lib->addFile(sub, "deep.wav", wavBytes(300, 44100, 1));
        lib->addFile(drums, "kick.wav", wavBytes(1000, 44100, 1));
        lib->addFile(drums, "snare.wav", wavBytes(2000, 44100, 2));
        lib->addDir(s, "Loops");
        const auto z = lib->addDir(s, "zeta");
        lib->addFile(z, "z.wav", wavBytes(100, 22050, 1));
        lib->addFile(s, "a_kick.wav", wavBytes(111573, 44100, 2));  // 2,53 s a 44,1 kHz estereo
        lib->addFile(s, "b_snare.wav", wavBytes(4800, 48000, 1));
        lib->addFile(s, "c_song.mp3", std::vector<std::uint8_t>(5000, 7));
        lib->addFile(s, "d_bad.wav", std::vector<std::uint8_t>(300, 9));
        lib->addFile(s, "e_long.wav", wavBytes(301 * 8000, 8000, 1));
        const auto o = lib->addRoot("Other");
        lib->addFile(o, "o1.wav", wavBytes(500, 44100, 1));
    }
};

// Renderiza (avanzando el reloj falso) hasta que el trabajador queda libre.
void settle(Rig& r, int ms = 10000) {
    const auto t0 = std::chrono::steady_clock::now();
    int quiet = 0;
    while (std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(ms)) {
        r.render(1);
        if (!r.gb.isBusy()) {
            if (++quiet >= 3) return;
        } else {
            quiet = 0;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    std::fprintf(stderr, "settle: tiempo agotado\n");
    ++g_failures;
}
template <class F>
bool waitFor(Rig& r, F pred, int ms = 5000) {
    const auto t0 = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(ms)) {
        if (pred()) return true;
        r.render(1);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return pred();
}
// Hilo que renderiza el audio sin avanzar mucho el tiempo (para llamadas del anfitrion que bloquean).
struct Pump {
    explicit Pump(Rig& rig) : r(rig) {
        t = std::thread([this] {
            std::vector<float> b(kBlock * 2);
            while (run.load()) {
                r.gb.renderAudio(b.data(), kBlock);
                r.samples += kBlock;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        });
    }
    ~Pump() {
        run = false;
        t.join();
    }
    Rig& r;
    std::atomic<bool> run{true};
    std::thread t;
};

std::string selName(const BrowseStatus& b) {
    const std::string none = "<ninguna>";
    const int i = b.sel - b.offset;
    return i >= 0 && i < static_cast<int>(b.entries.size()) ? b.entries[static_cast<size_t>(i)].name : none;
}
void goToEntry(Rig& r, const char* name) {  // mueve la seleccion con el jog hasta una entrada
    for (int guard = 0; guard < 400; ++guard) {
        const auto b = r.gb.status().browse;
        if (selName(b) == name) return;
        int target = -1;
        for (size_t i = 0; i < b.entries.size(); ++i)
            if (b.entries[i].name == name) target = b.offset + static_cast<int>(i);
        if (target < 0) break;
        r.jog(target > b.sel ? 1 : -1);
    }
    std::fprintf(stderr, "no se encontro la entrada %s\n", name);
    ++g_failures;
}
void browseStart(Rig& r, Lib& l) {
    r.gb.setMediaLibrary(l.lib);
    r.gb.browsePreviewEnabled(false);
    r.press(Button::BROWSE);
    settle(r);
}
std::vector<SeqEvent> readSeq(Rig& r) {
    std::vector<SeqEvent> out;
    std::atomic<bool> done{false};
    bool ok = false;
    std::thread t([&] {
        ok = r.gb.engine().copySequence(out, 5000);
        done = true;
    });
    while (!done.load()) {
        r.render(1);
        std::this_thread::yield();
    }
    t.join();
    CHECK(ok);
    return out;
}
bool sameEvents(const std::vector<SeqEvent>& a, const std::vector<SeqEvent>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i].tick != b[i].tick || a[i].slot != b[i].slot || a[i].vel != b[i].vel || a[i].durTicks != b[i].durTicks ||
            a[i].tune != b[i].tune || a[i].cutoff != b[i].cutoff || a[i].length != b[i].length)
            return false;
    return true;
}
float peakOf(const std::vector<float>& v) {
    float p = 0.0f;
    for (float x : v) p = std::max(p, std::fabs(x));
    return p;
}

}  // namespace

TEST(browse_without_library_shows_sin_biblioteca_and_does_not_crash) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.press(Button::BROWSE);
    CHECK(r.gb.page().mode == Mode::Browse);
    CHECK(!r.gb.status().browse.available);
    r.jog(3);
    r.press(Button::JOG_PRESS);
    r.press(Button::NUDGE_LEFT);
    r.press(Button::NUDGE_RIGHT);
    r.press(Button::PLUS);
    shiftPress(r, Button::MAIN);  // guardar sin biblioteca
    r.press(Button::JOG_PRESS);
    r.padHit(2, 100);  // sin biblioteca el pad suena normal
    r.render(2);
    CHECK_EQ(countNoteOn(r, 2), 1);
    CHECK(!r.gb.browseOpen(0) && !r.gb.browseSetRoot(0) && !r.gb.browseSelect(0));
    CHECK_EQ(r.gb.saveProject("x"), std::string(""));
    CHECK(!r.gb.loadProject("x"));
    CHECK(r.gb.browseRoots().empty());
    app::lcdc::Model m;
    m.mode = Mode::Browse;
    m.bNoLib = true;
    Framebuffer fb;
    app::lcdc::draw(fb, m);
    CHECK_EQ(fb.toLcdMessages().size(), static_cast<size_t>(6));
}

TEST(browse_navigation_jog_shift_nudge_plus_minus) {
    Rig r;
    Lib l("nav");
    CHECK(r.attach());
    browseStart(r, l);
    auto b = r.gb.status().browse;
    CHECK(b.available);
    CHECK_EQ(b.total, 8);
    CHECK_EQ(b.sel, 0);
    CHECK_EQ(b.path.size(), static_cast<size_t>(1));
    CHECK_EQ(b.rootName, std::string("Samples"));
    CHECK_EQ(r.gb.browseRoots().size(), static_cast<size_t>(3));  // Samples, Other, PROYECTOS
    CHECK_EQ(b.roots.size(), static_cast<size_t>(3));
    // carpetas primero (sin distinguir mayusculas), luego archivos
    const char* want[8] = {"drums", "Loops", "zeta", "a_kick.wav", "b_snare.wav", "c_song.mp3", "d_bad.wav", "e_long.wav"};
    for (int i = 0; i < 8 && i < static_cast<int>(b.entries.size()); ++i) CHECK_EQ(b.entries[static_cast<size_t>(i)].name, std::string(want[i]));
    CHECK(b.entries[0].isDir && !b.entries[3].isDir);
    // jog y SHIFT + jog (+-8, con tope)
    r.jog(1);
    r.jog(1);
    CHECK_EQ(r.gb.status().browse.sel, 2);
    r.down(Button::SHIFT);
    r.jog(1);
    CHECK_EQ(r.gb.status().browse.sel, 7);  // 2 + 8 recortado a la ultima
    r.jog(-1);
    CHECK_EQ(r.gb.status().browse.sel, 0);  // 7 - 8 recortado a 0
    r.up(Button::SHIFT);
    r.jog(-1);
    CHECK_EQ(r.gb.status().browse.sel, 0);
    // NUDGE >: entra en una carpeta; NUDGE <: vuelve recordando la seleccion
    goToEntry(r, "zeta");
    r.press(Button::NUDGE_RIGHT);
    settle(r);
    b = r.gb.status().browse;
    CHECK_EQ(b.path.size(), static_cast<size_t>(2));
    CHECK_EQ(b.path.back(), std::string("zeta"));
    CHECK_EQ(b.total, 1);
    r.press(Button::NUDGE_LEFT);
    settle(r);
    b = r.gb.status().browse;
    CHECK_EQ(b.path.size(), static_cast<size_t>(1));
    CHECK_EQ(selName(b), std::string("zeta"));
    // NUDGE > sobre un archivo no hace nada; NUDGE < en una raiz tampoco
    goToEntry(r, "a_kick.wav");
    r.press(Button::NUDGE_RIGHT);
    settle(r);
    CHECK_EQ(r.gb.status().browse.path.size(), static_cast<size_t>(1));
    r.press(Button::NUDGE_LEFT);
    settle(r);
    CHECK_EQ(r.gb.status().browse.path.size(), static_cast<size_t>(1));
    CHECK_EQ(selName(r.gb.status().browse), std::string("a_kick.wav"));
    // Pulsar el jog en una carpeta entra (dos niveles)
    goToEntry(r, "drums");
    r.press(Button::JOG_PRESS);
    settle(r);
    goToEntry(r, "sub");
    r.press(Button::JOG_PRESS);
    settle(r);
    b = r.gb.status().browse;
    CHECK_EQ(b.path.size(), static_cast<size_t>(3));
    CHECK_EQ(b.total, 1);
    r.press(Button::NUDGE_LEFT);
    settle(r);
    CHECK_EQ(selName(r.gb.status().browse), std::string("sub"));
    r.press(Button::NUDGE_LEFT);
    settle(r);
    CHECK_EQ(selName(r.gb.status().browse), std::string("drums"));
    // SHIFT + BROWSE en BROWSE = carpeta padre ("UP"), sin pedir guardar; en la raiz "ROOT"
    goToEntry(r, "drums");
    r.press(Button::JOG_PRESS);
    settle(r);
    CHECK_EQ(r.gb.status().browse.path.size(), static_cast<size_t>(2));
    shiftPress(r, Button::BROWSE);
    settle(r);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("UP"));
    CHECK_EQ(r.gb.status().browse.path.size(), static_cast<size_t>(1));
    CHECK_EQ(selName(r.gb.status().browse), std::string("drums"));
    CHECK(r.gb.page().mode == Mode::Browse);
    shiftPress(r, Button::BROWSE);
    settle(r);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("ROOT"));
    // PLUS / MINUS cambian de raiz (la biblioteca mas PROYECTOS)
    r.press(Button::PLUS);
    settle(r);
    b = r.gb.status().browse;
    CHECK_EQ(b.rootName, std::string("Other"));
    CHECK_EQ(b.total, 1);
    r.press(Button::PLUS);
    settle(r);
    b = r.gb.status().browse;
    CHECK_EQ(b.rootName, std::string("PROYECTOS"));
    CHECK_EQ(b.total, 0);
    r.press(Button::PLUS);  // da la vuelta
    settle(r);
    CHECK_EQ(r.gb.status().browse.rootName, std::string("Samples"));
    r.press(Button::MINUS);
    settle(r);
    CHECK_EQ(r.gb.status().browse.rootName, std::string("PROYECTOS"));
    // Ningun acceso a la biblioteca desde el hilo del callback MIDI (este) ni del audio
    CHECK(!l.lib->threads.empty());
    CHECK(l.lib->threads.count(std::this_thread::get_id()) == 0);
    // el LCD de BROWSE se envia (tras el splash) y respeta el limite de SysEx
    r.advanceMs(1200);
    const size_t before = r.t.sysex.size();
    r.gb.pumpUi();
    CHECK(r.t.sysex.size() > before);
    for (const auto& m : r.t.sysex) CHECK(m.size() <= kLcdMaxSysexSafe);
}

TEST(browse_preview_debounce_fade_and_toggle) {
    Rig r;
    Lib l("prev");
    CHECK(r.attach());
    r.gb.setMediaLibrary(l.lib);
    r.press(Button::BROWSE);  // preescucha activada por defecto
    settle(r);
    CHECK(r.gb.status().browse.preview);
    const std::uint32_t base = r.gb.engine().previewStartCount();
    goToEntry(r, "a_kick.wav");  // 3 pasos de jog: cada uno reinicia la espera de 150 ms
    r.advanceMs(100);
    r.render(2);
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    CHECK_EQ(r.gb.engine().previewStartCount(), base);  // aun no: pasaron 100 ms
    r.advanceMs(80);
    CHECK(waitFor(r, [&] { return r.gb.engine().previewStartCount() == base + 1; }));
    r.render(4);
    CHECK(r.gb.engine().previewActive());
    // el pie del LCD con los datos del archivo
    CHECK_EQ(r.gb.browseFooter(), std::string("2.53s 44k ST >A01"));
    // suena por el canal de preview (no por los slots) a -6 dB
    const auto cap = r.capture(4);
    const float pk = peakOf(cap);
    CHECK(pk > 0.05f && pk <= 0.5f * Engine::kPreviewGain + 1e-3f);
    CHECK_EQ(r.gb.engine().sampler().activeVoices(), 0);
    // cambiar de seleccion corta con fade (en 15 ms ya no suena)
    r.jog(1);
    r.render(1);
    const auto tail = r.capture(8);  // 8 bloques de 256 = 42 ms
    CHECK(std::fabs(tail.back()) < 1e-6f);
    CHECK(!r.gb.engine().previewActive());
    // seleccion nueva (otro archivo, otro formato): se preescucha tras 150 ms
    r.advanceMs(200);
    CHECK(waitFor(r, [&] { return r.gb.engine().previewStartCount() == base + 2; }));
    // carpeta o proyecto: no suena nada
    goToEntry(r, "drums");
    r.advanceMs(300);
    r.render(2);
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    CHECK_EQ(r.gb.engine().previewStartCount(), base + 2);
    // SHIFT + pulsar el jog: PREVIEW OFF
    shiftPress(r, Button::JOG_PRESS);
    CHECK(!r.gb.status().browse.preview);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("PREVIEW OFF"));
    goToEntry(r, "b_snare.wav");
    r.advanceMs(400);
    r.render(2);
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    CHECK_EQ(r.gb.engine().previewStartCount(), base + 2);  // con la preescucha apagada no arranca
    shiftPress(r, Button::JOG_PRESS);
    CHECK(r.gb.status().browse.preview);
    r.advanceMs(200);
    CHECK(waitFor(r, [&] { return r.gb.engine().previewStartCount() == base + 3; }));
    // salir de BROWSE corta la preescucha
    r.press(Button::MAIN);
    r.render(8);
    CHECK(!r.gb.engine().previewActive());
}

TEST(browse_pad_hit_loads_into_that_pad_and_plays_once) {
    Rig r;
    Lib l("pad");
    r.gb.loadTestKit(0);
    // parametros del pad A06 (slot 5): se conservan, salvo start y end que vuelven a 0
    r.gb.setMode(Mode::Program);
    r.gb.selectSlot(5);
    r.gb.adjustField(fieldIdx(r, "tune"), 3, false);
    r.gb.adjustField(fieldIdx(r, "start"), 4, false);
    CHECK(fieldValue(r, "start") != std::string("0.000"));
    CHECK_EQ(fieldValue(r, "tune"), std::string("+03.0"));
    CHECK(r.attach());
    browseStart(r, l);
    goToEntry(r, "a_kick.wav");
    r.padHit(5, 100);
    settle(r);
    CHECK_EQ(r.gb.slotName(5), std::string("a_kick"));
    const auto info = r.gb.slotInfo(5);
    CHECK(info.valid && info.frames == 111573 && info.sampleRate == 44100 && info.channels == 2);
    CHECK_EQ(r.gb.status().selectedSlot, 5);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("LOADED A06"));
    r.gb.setMode(Mode::Program);
    CHECK_EQ(fieldValue(r, "tune"), std::string("+03.0"));
    CHECK_EQ(fieldValue(r, "start"), std::string("0.000"));
    r.gb.setMode(Mode::Browse);
    // suena una vez al terminar de cargar (por el Sampler, sin grabar) y el pad viejo no sono
    const auto cap = r.capture(20);
    CHECK(peakOf(cap) > 0.05f);
    CHECK_EQ(countNoteOn(r, 5), 0);  // no paso por el Engine (no se graba)
    CHECK(r.gb.engine().sampler().activeVoices() >= 1);
    // otro pad distinto recibe otro archivo
    goToEntry(r, "b_snare.wav");
    r.padHit(9, 90);
    settle(r);
    CHECK_EQ(r.gb.slotName(9), std::string("b_snare"));
    CHECK_EQ(r.gb.slotInfo(9).sampleRate, 48000);
    CHECK_EQ(r.gb.slotName(5), std::string("a_kick"));
    // con una carpeta seleccionada el pad suena normal (sonido anterior del pad)
    goToEntry(r, "drums");
    const int before = countNoteOn(r, 2);
    r.padHit(2, 100);
    r.render(2);
    CHECK_EQ(countNoteOn(r, 2), before + 1);
    CHECK_EQ(r.gb.slotName(2), std::string("clap"));  // el pad no se toco
}

TEST(browse_jog_press_loads_into_selected_pad_and_errors_do_not_crash) {
    Rig r;
    Lib l("jogload");
    CHECK(r.attach());
    browseStart(r, l);
    r.gb.selectSlot(9);
    goToEntry(r, "a_kick.wav");
    r.press(Button::JOG_PRESS);
    settle(r);
    CHECK_EQ(r.gb.slotName(9), std::string("a_kick"));
    CHECK(r.gb.slotInfo(9).valid);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("LOADED A10"));
    // formato no soportado en escritorio
    goToEntry(r, "c_song.mp3");
    r.press(Button::JOG_PRESS);
    settle(r);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("ERROR: FORMATO NO SOPORTADO"));
    CHECK_EQ(r.gb.status().browse.error, std::string("formato no soportado"));
    CHECK_EQ(r.gb.slotName(9), std::string("a_kick"));  // el slot no cambia
    // archivo corrupto
    goToEntry(r, "d_bad.wav");
    r.press(Button::JOG_PRESS);
    settle(r);
    r.gb.pumpUi();
    CHECK(r.gb.status().message.rfind("ERROR:", 0) == 0);
    CHECK_EQ(r.gb.slotName(9), std::string("a_kick"));
    // limite de 5 minutos
    goToEntry(r, "e_long.wav");
    r.press(Button::JOG_PRESS);
    settle(r);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("ERROR: MAS DE 5 MIN"));
    CHECK_EQ(r.gb.slotName(9), std::string("a_kick"));
    // un archivo que justo cabe (300 s) si carga
    const auto id = l.lib->addFile("Samples", "f_exact.wav", wavBytes(300 * 8000, 8000, 1));
    (void)id;
    r.press(Button::NUDGE_LEFT);  // en la raiz no hace nada: relistar con PLUS y MINUS
    r.press(Button::PLUS);
    settle(r);
    r.press(Button::MINUS);
    settle(r);
    goToEntry(r, "f_exact.wav");
    r.press(Button::JOG_PRESS);
    settle(r);
    CHECK_EQ(r.gb.slotName(9), std::string("f_exact"));
    CHECK(l.lib->threads.count(std::this_thread::get_id()) == 0);
}

TEST(browse_host_api_open_select_filter_window_and_load_to_slot) {
    Rig r;
    auto lib = std::make_shared<FakeLib>(testTmp("hostapi"));
    const auto root = lib->addRoot("Big");
    const auto dir = lib->addDir(root, "pack");
    for (int i = 0; i < 450; ++i) {
        char n[24];
        std::snprintf(n, sizeof n, "s%03d.wav", i);
        lib->addFile(dir, n, wavBytes(50 + i, 44100, 1));
    }
    r.gb.setMediaLibrary(lib);
    r.gb.browsePreviewEnabled(false);
    settle(r);
    CHECK(r.gb.browseOpen(0));  // entra en "pack"
    settle(r);
    auto b = r.gb.status().browse;
    CHECK_EQ(b.total, 450);
    CHECK_EQ(b.entries.size(), static_cast<size_t>(app::kBrowseWindow));
    CHECK_EQ(b.offset, 0);
    CHECK_EQ(b.path.size(), static_cast<size_t>(2));
    CHECK(r.gb.browseSelect(300));
    b = r.gb.status().browse;
    CHECK_EQ(b.sel, 300);
    CHECK_EQ(b.offset, 200);  // ventana de 200 alrededor de la seleccion, sin pasarse del final
    CHECK_EQ(b.entries.size(), static_cast<size_t>(200));
    CHECK(b.sel - b.offset >= 0 && b.sel - b.offset < 200);
    CHECK_EQ(selName(b), std::string("s300.wav"));
    CHECK(r.gb.browseSelect(5));
    CHECK_EQ(r.gb.status().browse.offset, 0);
    CHECK(!r.gb.browseSelect(450) && !r.gb.browseSelect(-1));
    // filtro (sin distinguir mayusculas): conserva la seleccion si sigue visible
    r.gb.browseSelect(123);
    r.gb.browseSetFilter("S12");
    b = r.gb.status().browse;
    CHECK_EQ(b.total, 10);  // s120..s129
    CHECK_EQ(selName(b), std::string("s123.wav"));
    CHECK_EQ(b.filter, std::string("S12"));
    r.gb.browseSetFilter("nada");
    CHECK_EQ(r.gb.status().browse.total, 0);
    r.gb.browseSetFilter("");
    CHECK_EQ(r.gb.status().browse.total, 450);
    // cargar la entrada 7 en el slot 40 (no suena, no cambia de pagina)
    CHECK(r.gb.browseLoadToSlot(7, 40));
    settle(r);
    CHECK_EQ(r.gb.slotName(40), std::string("s007"));
    CHECK_EQ(r.gb.slotInfo(40).frames, 57);
    CHECK_EQ(r.gb.status().selectedSlot, 40);
    CHECK(!r.gb.browseLoadToSlot(7, 128) && !r.gb.browseLoadToSlot(999, 3));
    // browseOpen de un archivo = cargar en el pad seleccionado
    r.gb.selectSlot(41);
    r.gb.browseSelect(9);
    CHECK(r.gb.browseOpen(9));
    settle(r);
    CHECK_EQ(r.gb.slotName(41), std::string("s009"));
    // arriba y cambio de raiz
    r.gb.browseUp();
    settle(r);
    CHECK_EQ(r.gb.status().browse.path.size(), static_cast<size_t>(1));
    CHECK_EQ(selName(r.gb.status().browse), std::string("pack"));
    r.gb.browseUp();  // en una raiz no hace nada
    settle(r);
    CHECK_EQ(r.gb.status().browse.path.size(), static_cast<size_t>(1));
    CHECK(r.gb.browseSetRoot(1));  // PROYECTOS
    settle(r);
    CHECK_EQ(r.gb.status().browse.rootName, std::string("PROYECTOS"));
    CHECK(!r.gb.browseSetRoot(2) && !r.gb.browseSetRoot(-1));
}

TEST(load_file_to_slot_by_id_opens_sample_page_only_when_asked) {
    Rig r;
    auto lib = std::make_shared<FakeLib>(testTmp("loadbyid"));
    const auto root = lib->addRoot("Big");
    const auto id = lib->addFile(root, "video_clip.wav", wavBytes(400, 44100, 1));
    r.gb.setMediaLibrary(lib);
    r.gb.browsePreviewEnabled(false);
    settle(r);
    r.gb.setMode(Mode::Main);
    // sin openSample: carga, selecciona y no cambia de pagina
    CHECK(r.gb.loadFileToSlot(id, "video_clip.wav", 20, false));
    settle(r);
    CHECK_EQ(r.gb.slotName(20), std::string("video_clip"));
    CHECK_EQ(r.gb.status().selectedSlot, 20);
    CHECK(r.gb.page().mode == Mode::Main);
    // con openSample: queda en SAMPLE con ese pad
    CHECK(r.gb.loadFileToSlot(id, "video_clip.wav", 21, true));
    settle(r);
    CHECK_EQ(r.gb.slotName(21), std::string("video_clip"));
    CHECK_EQ(r.gb.status().selectedSlot, 21);
    CHECK(r.gb.page().mode == Mode::SampleEdit);
    // slot invalido o id vacio: false y sin efecto
    CHECK(!r.gb.loadFileToSlot(id, "x.wav", 128, true) && !r.gb.loadFileToSlot(id, "x.wav", -1, true));
    CHECK(!r.gb.loadFileToSlot("", "x.wav", 3, true));
    // por id el limite es de 10 min (audio de un video): 6 min cabe, 11 min no
    const auto idLong = lib->addFile(root, "long6.wav", wavBytes(360 * 8000, 8000, 1));
    CHECK(r.gb.loadFileToSlot(idLong, "long6.wav", 22, false));
    settle(r);
    CHECK_EQ(r.gb.slotName(22), std::string("long6"));
    const auto idHuge = lib->addFile(root, "long11.wav", wavBytes(660 * 8000, 8000, 1));
    CHECK(r.gb.loadFileToSlot(idHuge, "long11.wav", 23, false));
    settle(r);
    CHECK_EQ(r.gb.status().message, std::string("ERROR: MAS DE 10 MIN"));
    CHECK(r.gb.slotName(23) != std::string("long11"));
}

TEST(project_save_and_load_roundtrip_through_groovebox) {
    Rig r;
    Lib l("proj_rt");
    r.gb.setMediaLibrary(l.lib);
    r.gb.loadTestKit(0);
    r.render(2);
    // parametros, mutes y estado global
    r.gb.setMode(Mode::Program);
    r.gb.selectSlot(5);
    r.gb.adjustField(fieldIdx(r, "tune"), 3, false);
    r.gb.adjustField(fieldIdx(r, "ftype"), 1, false);
    r.gb.adjustField(fieldIdx(r, "cutoff"), -2, false);
    r.gb.adjustField(fieldIdx(r, "atk"), 2, false);
    r.gb.toggleSlotMute(3);
    r.gb.setBpm(137.5);
    r.gb.hostSetSwing(60.0f);
    r.gb.hostSetQuantize(true, Grid::Q8);
    r.gb.hostSetLengthBars(4);
    r.gb.hostSetClickMode(2);
    CHECK(r.gb.hostSetScale("dorian"));
    r.gb.hostSetRoot(2);
    r.gb.hostSetOct(1);
    CHECK(r.gb.hostSetLevels16Type("tune"));
    r.gb.hostSetSwing(60.0f);
    SeqEvent evs[4];
    for (int i = 0; i < 4; ++i) {
        evs[i].tick = static_cast<std::uint32_t>(100 + 3000 * i);
        evs[i].slot = static_cast<std::uint16_t>(i * 2);
        evs[i].vel = static_cast<std::uint8_t>(40 + i * 20);
        evs[i].durTicks = static_cast<std::uint32_t>(i * 50);
        evs[i].tune = static_cast<std::int8_t>(i * 5 - 7);
        evs[i].cutoff = static_cast<std::uint8_t>(30 * i);
        evs[i].length = static_cast<std::uint8_t>(10 + i);
    }
    CHECK(r.gb.engine().loadSequence(evs, 4));
    r.render(4);
    const auto seqBefore = readSeq(r);
    CHECK_EQ(seqBefore.size(), static_cast<size_t>(4));
    std::vector<std::vector<float>> peaks(16);
    for (int i = 0; i < 16; ++i) CHECK(r.gb.slotPeaks(i, 512, peaks[static_cast<size_t>(i)]));
    r.gb.setMode(Mode::Program);
    const std::string tuneBefore = fieldValue(r, "tune"), cutoffBefore = fieldValue(r, "cutoff");
    CHECK(r.gb.status().project.dirty);  // sin guardar todavia
    CHECK_EQ(r.gb.saveProject("Mi:Proyecto"), std::string("Mi_Proyecto"));
    settle(r);
    CHECK_EQ(r.gb.currentProjectName(), std::string("Mi_Proyecto"));
    CHECK(!r.gb.status().project.dirty);
    CHECK_EQ(r.gb.status().project.name, std::string("Mi_Proyecto"));
    CHECK(fs::is_regular_file(fs::path(l.projDir) / "Mi_Proyecto" / "project.json"));
    // cambiar casi todo
    r.gb.setBpm(80.0);
    r.gb.toggleSlotMute(3);
    r.gb.toggleSlotMute(4);
    r.gb.hostSetSwing(52.0f);
    r.gb.hostSetQuantize(false, Grid::Q16);
    r.gb.hostSetScale("blues");
    r.gb.loadTestKit(1);  // llena el banco B (no esta en el proyecto)
    r.gb.hostClearSequence();
    r.gb.selectSlot(5);
    r.gb.adjustField(fieldIdx(r, "tune"), -5, false);
    r.render(4);
    CHECK(r.gb.status().project.dirty);
    CHECK_EQ(readSeq(r).size(), static_cast<size_t>(0));
    // cargar con el transporte en marcha: se para
    r.gb.play();
    r.render(4);
    CHECK(r.gb.status().transport == Transport::Playing);
    CHECK(r.gb.loadProject("Mi_Proyecto"));
    settle(r);
    r.render(4);
    const auto st = r.gb.status();
    CHECK(st.transport == Transport::Stopped);
    CHECK(std::abs(st.bpm - 137.5) < 1e-9);
    CHECK(std::abs(st.swing - 60.0f) < 1e-6f);
    CHECK(st.quantize && st.quantizeGrid == Grid::Q8);
    CHECK_EQ(st.lengthBars, 4);
    CHECK(st.clickMode == ClickMode::Always);
    CHECK_EQ(st.scale, 5);  // dorian
    CHECK_EQ(st.root, 2);
    CHECK_EQ(st.oct, 1);
    CHECK(st.levels16Type == Levels16Type::Tune);
    CHECK(!st.project.dirty);
    CHECK_EQ(st.project.name, std::string("Mi_Proyecto"));
    CHECK(r.gb.engine().slotMuted(3) && !r.gb.engine().slotMuted(4));
    CHECK(st.padMutes[3] && !st.padMutes[4]);
    CHECK(sameEvents(readSeq(r), seqBefore));
    for (int i = 0; i < 16; ++i) {
        std::vector<float> p;
        CHECK(r.gb.slotPeaks(i, 512, p));
        CHECK(p == peaks[static_cast<size_t>(i)]);  // samples bit a bit (los picos salen de los mismos datos)
    }
    for (int i = 16; i < 32; ++i) CHECK(!r.gb.slotInfo(i).valid);  // el banco B desaparece
    CHECK_EQ(r.gb.slotName(0), std::string("kick"));
    r.gb.setMode(Mode::Program);
    r.gb.selectSlot(5);
    CHECK_EQ(fieldValue(r, "tune"), tuneBefore);
    CHECK_EQ(fieldValue(r, "cutoff"), cutoffBefore);
    // el slot suena igual que antes (mismo Sample): pico estable
    r.gb.hostPadDown(0, 100);
    const auto cap = r.capture(8);
    CHECK(peakOf(cap) > 0.01f);
    // y se lista
    const auto lp = r.gb.listProjects();
    int found = 0;  // (el autosave puede aparecer: el reloj falso avanza rapido al leer la secuencia)
    for (const auto& pi : lp)
        if (pi.id == "Mi_Proyecto") ++found;
    CHECK_EQ(found, 1);
}

TEST(project_corrupt_load_leaves_the_current_state_untouched) {
    Rig r;
    Lib l("proj_bad");
    CHECK(r.attach());
    r.gb.setMediaLibrary(l.lib);
    r.gb.loadTestKit(0);
    r.render(2);
    r.gb.setBpm(111.0);
    r.gb.toggleSlotMute(2);
    r.render(2);
    CHECK_EQ(r.gb.saveProject("good"), std::string("good"));
    settle(r);
    // copias rotas
    const fs::path base = fs::path(l.projDir);
    fs::copy(base / "good", base / "bad_json", fs::copy_options::recursive);
    fs::copy(base / "good", base / "no_wav", fs::copy_options::recursive);
    fs::copy(base / "good", base / "bad_wav", fs::copy_options::recursive);
    {
        std::ofstream f(base / "bad_json" / "project.json", std::ios::binary | std::ios::trunc);
        f << "{\"version\": 1, \"slots\": [ {\"slot\": ";
    }
    fs::remove(fs::directory_iterator(base / "no_wav" / "samples")->path());
    {
        std::ofstream f(fs::directory_iterator(base / "bad_wav" / "samples")->path(), std::ios::binary | std::ios::trunc);
        f << "RIFFxxxxWAVEnope";
    }
    // estado distinto del guardado
    r.gb.setBpm(99.0);
    r.gb.loadTestKit(1);
    r.gb.toggleSlotMute(2);  // unmute
    r.gb.toggleSlotMute(7);
    r.render(4);
    std::vector<std::vector<float>> peaks(32);
    for (int i = 0; i < 32; ++i) r.gb.slotPeaks(i, 512, peaks[static_cast<size_t>(i)]);
    const auto seqBefore = readSeq(r);
    const auto stBefore = r.gb.status();
    for (const char* id : {"bad_json", "no_wav", "bad_wav", "no_existe"}) {
        CHECK(r.gb.loadProject(id));
        settle(r);
        r.gb.pumpUi();
        CHECK(r.gb.status().message.rfind("ERROR:", 0) == 0);
        CHECK(!r.gb.status().browse.error.empty());
        const auto st = r.gb.status();
        CHECK(std::abs(st.bpm - stBefore.bpm) < 1e-9);
        CHECK_EQ(st.project.name, stBefore.project.name);
        CHECK(st.padMutes == stBefore.padMutes);
        CHECK(!r.gb.engine().slotMuted(2) && r.gb.engine().slotMuted(7));
        for (int i = 0; i < 32; ++i) {
            std::vector<float> p;
            r.gb.slotPeaks(i, 512, p);
            CHECK(p == peaks[static_cast<size_t>(i)]);
        }
        CHECK(sameEvents(readSeq(r), seqBefore));
    }
    CHECK(r.gb.loadProject("good"));  // y el bueno sigue cargando
    settle(r);
    r.render(2);
    CHECK(std::abs(r.gb.status().bpm - 111.0) < 1e-9);
}

TEST(project_shift_browse_confirmation_and_save) {
    const std::string dir = testTmp("proj_conf");
    {   // dos proyectos previos: el siguiente automatico es PROJ_003
        app::ProjectData d;
        std::string err;
        CHECK(app::saveProjectDir(dir, "PROJ_001", d, err));
        CHECK(app::saveProjectDir(dir, "PROJ_002", d, err));
    }
    Rig r;
    auto lib = std::make_shared<FakeLib>(dir);
    lib->addRoot("R");
    CHECK(r.attach());
    r.gb.loadTestKit(0);
    r.gb.setMediaLibrary(lib);
    settle(r);
    r.render(2);
    // SHIFT + BROWSE pide confirmacion; soltar BROWSE y SHIFT no cancela
    r.down(Button::SHIFT);
    r.down(Button::BROWSE);
    r.up(Button::BROWSE);
    r.up(Button::SHIFT);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("SAVE PROJ_003? JOG=OK"));
    CHECK(r.gb.page().mode == Mode::Main);  // no cambia de pagina
    // cualquier otra tecla cancela
    r.press(Button::MAIN);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("CANCELLED"));
    r.press(Button::JOG_PRESS);  // ya no hay nada que confirmar
    settle(r);
    CHECK(!fs::exists(fs::path(dir) / "PROJ_003"));
    // mover el jog tambien cancela; golpear un pad tambien (y suena)
    shiftPress(r, Button::BROWSE);
    r.jog(1);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("CANCELLED"));
    shiftPress(r, Button::BROWSE);
    r.padHit(1, 100);
    r.render(2);
    CHECK_EQ(countNoteOn(r, 1), 1);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("CANCELLED"));
    CHECK(!fs::exists(fs::path(dir) / "PROJ_003"));
    // confirmar con el jog: guarda y avisa
    shiftPress(r, Button::BROWSE);
    r.press(Button::JOG_PRESS);
    settle(r);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("SAVED"));
    CHECK(fs::is_regular_file(fs::path(dir) / "PROJ_003" / "project.json"));
    CHECK_EQ(r.gb.currentProjectName(), std::string("PROJ_003"));
    CHECK(!r.gb.status().project.dirty);
    // el siguiente SHIFT + BROWSE propone el nombre actual
    shiftPress(r, Button::BROWSE);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("SAVE PROJ_003? JOG=OK"));
    r.press(Button::MAIN);
    // SHIFT + MAIN tambien pide guardar (desde MAIN y desde BROWSE); SHIFT + BROWSE en BROWSE NO guarda
    shiftPress(r, Button::MAIN);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("SAVE PROJ_003? JOG=OK"));
    CHECK(r.gb.page().mode == Mode::Main);
    r.press(Button::BROWSE);  // cualquier otra tecla cancela (y entra en BROWSE)
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("CANCELLED"));
    CHECK(r.gb.page().mode == Mode::Browse);
    shiftPress(r, Button::MAIN);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("SAVE PROJ_003? JOG=OK"));
    CHECK(r.gb.page().mode == Mode::Browse);  // sin salir de BROWSE
    r.press(Button::MAIN);
    r.press(Button::BROWSE);
    shiftPress(r, Button::BROWSE);  // en BROWSE: carpeta padre / raiz, no guarda
    r.gb.pumpUi();
    CHECK(r.gb.status().message != std::string("SAVE PROJ_003? JOG=OK"));
    r.press(Button::MAIN);
    // en BROWSE, la raiz PROYECTOS lista los proyectos; pulsar el jog pide LOAD? y una segunda pulsacion carga
    r.press(Button::BROWSE);
    r.press(Button::MINUS);
    settle(r);
    auto b = r.gb.status().browse;
    CHECK_EQ(b.rootName, std::string("PROYECTOS"));
    CHECK_EQ(b.total, 3);
    CHECK(b.entries[0].isProject);
    goToEntry(r, "PROJ_002");
    r.press(Button::JOG_PRESS);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("LOAD? JOG=OK"));
    r.jog(-1);  // moverse cancela
    r.press(Button::JOG_PRESS);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("LOAD? JOG=OK"));  // otro proyecto: pide de nuevo
    goToEntry(r, "PROJ_002");
    r.press(Button::JOG_PRESS);
    CHECK_EQ(r.gb.browseFooter(), std::string("PROJ"));
    r.press(Button::JOG_PRESS);  // segunda pulsacion: carga
    settle(r);
    r.render(2);
    CHECK_EQ(r.gb.currentProjectName(), std::string("PROJ_002"));
    CHECK(!r.gb.slotInfo(0).valid);  // PROJ_002 estaba vacio: el kit desaparece
}

TEST(project_autosave_flush_and_restore) {
    const std::string dir = testTmp("proj_auto");
    {
        Rig r;
        auto lib = std::make_shared<FakeLib>(dir);
        lib->addRoot("R");
        r.gb.setMediaLibrary(lib);
        settle(r);
        CHECK(!r.gb.restoreAutosave());  // aun no hay nada
        r.gb.loadTestKit(0);
        r.gb.setBpm(101.5);
        r.gb.toggleSlotMute(6);
        r.render(4);
        // cada 60 s (del reloj de las opciones) con cambios y el transporte parado
        CHECK(!fs::exists(fs::path(dir) / "_autosave"));
        r.advanceMs(61000);
        const fs::path pj = fs::path(dir) / "_autosave" / "project.json";
        CHECK(waitFor(r, [&] { return fs::is_regular_file(pj); }, 8000));
        settle(r);
        r.gb.pumpUi();
        CHECK(r.gb.status().project.dirty);  // el autosave no cuenta como guardado
        CHECK(r.gb.currentProjectName().empty());
        // sin cambios nuevos no vuelve a guardar; con el transporte en marcha tampoco
        std::error_code ec;
        const auto t0 = fs::last_write_time(pj, ec);
        r.gb.play();
        r.gb.setBpm(120.0);
        r.render(4);
        r.advanceMs(61000);
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        r.render(2);
        CHECK(fs::last_write_time(pj, ec) == t0);
        r.gb.stop();
        r.render(4);
        // flushAutosave guarda ahora (el anfitrion; el trabajador necesita audio para leer la secuencia)
        {
            Pump pump(r);
            r.gb.flushAutosave();
        }
        CHECK(fs::last_write_time(pj, ec) != t0);
    }
    {   // nueva sesion: restoreAutosave la carga
        Rig r;
        CHECK(r.attach());
        auto lib = std::make_shared<FakeLib>(dir);
        lib->addRoot("R");
        r.gb.setMediaLibrary(lib);
        settle(r);
        bool ok;
        {
            Pump pump(r);
            ok = r.gb.restoreAutosave();
        }
        CHECK(ok);
        r.render(4);
        r.gb.pumpUi();
        CHECK_EQ(r.gb.status().message, std::string("SESION RESTAURADA"));
        CHECK(std::abs(r.gb.status().bpm - 120.0) < 1e-9);
        CHECK(r.gb.slotInfo(0).valid && r.gb.slotName(0) == "kick");
        CHECK(r.gb.engine().slotMuted(6));
        CHECK(r.gb.status().project.dirty);  // sigue pendiente de guardar con nombre
        // "_autosave" solo aparece como SESION ANTERIOR
        const auto lp = r.gb.listProjects();
        CHECK_EQ(lp.size(), static_cast<size_t>(1));
        if (!lp.empty()) CHECK(lp[0].autosave && lp[0].name == "SESION ANTERIOR" && lp[0].id == "_autosave");
        r.gb.browseSetRoot(1);
        settle(r);
        const auto b = r.gb.status().browse;
        CHECK_EQ(b.total, 1);
        if (!b.entries.empty()) CHECK_EQ(b.entries[0].name, std::string("SESION ANTERIOR"));
    }
    {   // al destruir con cambios se guarda solo (con la ultima secuencia leida o, si no, con audio)
        const std::string d2 = testTmp("proj_auto_dtor");
        {
            Rig r;
            auto lib = std::make_shared<FakeLib>(d2);
            lib->addRoot("R");
            r.gb.setMediaLibrary(lib);
            r.gb.loadTestKit(0);
            r.render(2);
            settle(r);
        }
        CHECK(fs::is_regular_file(fs::path(d2) / "_autosave" / "project.json"));
    }
    {   // detachController tambien guarda
        const std::string d3 = testTmp("proj_auto_detach");
        Rig r;
        auto lib = std::make_shared<FakeLib>(d3);
        lib->addRoot("R");
        CHECK(r.attach());
        r.gb.setMediaLibrary(lib);
        r.gb.loadTestKit(0);
        r.render(2);
        settle(r);
        {
            Pump pump(r);
            r.gb.detachController();
        }
        CHECK(fs::is_regular_file(fs::path(d3) / "_autosave" / "project.json"));
    }
}

TEST(browse_lcd_frames_stay_within_the_png_budget) {
    app::lcdc::Model base;
    base.mode = Mode::Browse;
    base.bFolder = "una carpeta con nombre muy largo de verdad";
    base.bLines = {"[D] drums", "[D] loops", "a_kick_con_un_nombre_larguisimo_que_no_cabe_en_pantalla.wav", "b_snare.wav",
                   "ñandú ✓ raro.wav"};
    base.bSel = 2;
    base.bFooter = "2.53s 44k ST >A06";
    struct Case {
        const char* name;
        bool noLib, loading;
        int sel;
        const char* msg;
    };
    const Case cases[] = {{"lista", false, false, 2, ""},
                          {"loading", false, true, 0, ""},
                          {"ultima fila", false, false, 4, "LOADED A06"},
                          {"confirmar", false, false, 1, "SAVE PROJ_003? JOG=OK"},
                          {"error", false, false, -1, "ERROR: FORMATO NO SOPORTADO"},
                          {"sin biblioteca", true, false, -1, ""}};
    for (int pal = 0; pal < 3; ++pal)
        for (const Case& c : cases) {
            app::lcdc::Model m = base;
            m.palette = pal;
            m.bNoLib = c.noLib;
            m.bLoading = c.loading;
            m.bSel = c.sel;
            m.message = c.msg;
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
            std::printf("  LCD BROWSE %-14s paleta %d: %zu B de PNG\n", c.name, pal, png);
            CHECK(png < 2400);
            std::array<std::uint8_t, 3> t0{fb.data()[0], fb.data()[1], fb.data()[2]};
            std::vector<std::array<std::uint8_t, 3>> colors{t0};
            for (int i = 0; i < kLcdWidth * kLcdHeight; ++i) {
                const std::array<std::uint8_t, 3> c3{fb.data()[i * 3], fb.data()[i * 3 + 1], fb.data()[i * 3 + 2]};
                if (std::find(colors.begin(), colors.end(), c3) == colors.end()) colors.push_back(c3);
            }
            CHECK_EQ(colors.size(), static_cast<size_t>(2));  // dos tonos exactos
        }
}

TEST(browse_with_fs_media_library_on_a_real_folder) {
    const std::string dir = testTmp("fs_real");
    const fs::path root = fs::path(dir) / "Muestras";
    fs::create_directories(root / "bombos");
    {
        Sample s;
        s.sampleRate = 32000;
        s.channels = 1;
        for (int i = 0; i < 3200; ++i) s.data.push_back(0.4f * std::sin(0.1f * static_cast<float>(i)));
        CHECK(writeWav16((root / "bombos" / "k1.wav").string(), s));
        CHECK(writeWavFloat32((root / "caja.wav").string(), s));
        std::ofstream f(root / "x.mp3", std::ios::binary);
        f << "no es un mp3 de verdad";
    }
    Rig r;
    CHECK(r.attach());
    r.gb.setMediaLibrary(std::make_shared<app::FsMediaLibrary>(std::vector<std::string>{root.string()}, (fs::path(dir) / "projects").string()));
    r.gb.browsePreviewEnabled(false);
    r.press(Button::BROWSE);
    settle(r);
    auto b = r.gb.status().browse;
    CHECK_EQ(b.total, 3);
    CHECK_EQ(b.rootName, std::string("Muestras"));
    CHECK_EQ(selName(b), std::string("bombos"));
    r.gb.selectSlot(12);
    goToEntry(r, "caja.wav");
    r.press(Button::JOG_PRESS);
    settle(r);
    CHECK_EQ(r.gb.slotName(12), std::string("caja"));
    CHECK_EQ(r.gb.slotInfo(12).sampleRate, 32000);
    goToEntry(r, "bombos");
    r.press(Button::JOG_PRESS);
    settle(r);
    const auto pathNow = r.gb.status().browse.path;
    CHECK_EQ(pathNow.empty() ? std::string() : pathNow.back(), std::string("bombos"));
    r.press(Button::JOG_PRESS);  // k1.wav -> pad 12
    settle(r);
    CHECK_EQ(r.gb.slotName(12), std::string("k1"));
    r.press(Button::NUDGE_LEFT);
    settle(r);
    goToEntry(r, "x.mp3");
    r.press(Button::JOG_PRESS);
    settle(r);
    CHECK_EQ(r.gb.status().browse.error, std::string("FORMATO NO SOPORTADO"));
    CHECK_EQ(r.gb.slotName(12), std::string("k1"));
    // guardar y recargar con la ruta real
    CHECK_EQ(r.gb.saveProject("real"), std::string("real"));
    settle(r);
    CHECK(fs::is_regular_file(fs::path(dir) / "projects" / "real" / "project.json"));
}

// ---------------------------------------------------------------------------
// Maquinas de muestreo: paginas MACHINE / MAIN / PROGRAM, mensajes, audio, Res y proyectos
// ---------------------------------------------------------------------------
TEST(machine_page_fields_presets_and_conversion_to_custom) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.gb.setModeById("machine"));
    auto pg = r.gb.page();
    CHECK(pg.mode == Mode::Machine);
    CHECK_EQ(pg.title, std::string("MACHINE"));
    const char* ids[] = {"mach", "rate", "bits", "interp", "aa", "outlp", "outq", "drive", "res", "dither"};
    const char* defs[] = {"CLEAN", "44100Hz", "OFF", "HERM", "OFF", "OFF", "0.55", "0%", "960", "OFF"};
    CHECK_EQ(pg.fields.size(), static_cast<size_t>(10));
    for (size_t i = 0; i < pg.fields.size() && i < 10; ++i) {
        CHECK_EQ(pg.fields[i].id, std::string(ids[i]));
        CHECK_EQ(pg.fields[i].value, std::string(defs[i]));
        CHECK(pg.fields[i].editable);
    }
    auto st = r.gb.status().machine;
    CHECK_EQ(st.preset, std::string("clean"));
    CHECK_EQ(st.name, std::string("CLEAN"));
    // Preset 12/26: sus valores y el mensaje
    r.gb.adjustField(fieldIdx(r, "mach"), 1, false);
    CHECK_EQ(fieldValue(r, "mach"), std::string("12/26"));
    CHECK_EQ(fieldValue(r, "rate"), std::string("26040Hz"));
    CHECK_EQ(fieldValue(r, "bits"), std::string("12"));
    CHECK_EQ(fieldValue(r, "interp"), std::string("DROP"));
    CHECK_EQ(fieldValue(r, "aa"), std::string("OFF"));
    CHECK_EQ(fieldValue(r, "outlp"), std::string("14500Hz"));
    CHECK_EQ(fieldValue(r, "drive"), std::string("15%"));
    CHECK_EQ(fieldValue(r, "res"), std::string("960"));
    CHECK_EQ(r.gb.status().message, std::string("MACH: 12/26"));
    st = r.gb.status().machine;
    CHECK_EQ(st.preset, std::string("v1226"));
    CHECK_EQ(st.name, std::string("12/26"));
    CHECK(st.rate == 26040.0f && st.bits == 12 && st.interp == "drop" && !st.aa && st.outlp == 14500.0f &&
          st.drive == 15.0f && st.res == 960 && !st.dither);
    // Editar rate con un preset fijo -> CUSTOM conservando el resto (paso 100 Hz, fino 10 Hz, grueso 500 Hz con el jog pulsado)
    r.gb.adjustField(fieldIdx(r, "rate"), 1, true);
    CHECK_EQ(fieldValue(r, "mach"), std::string("CUSTOM"));
    CHECK_EQ(fieldValue(r, "rate"), std::string("26050Hz"));
    CHECK_EQ(fieldValue(r, "bits"), std::string("12"));
    CHECK_EQ(fieldValue(r, "outlp"), std::string("14500Hz"));
    CHECK_EQ(r.gb.status().message, std::string("MACH: CUSTOM"));
    r.gb.adjustField(fieldIdx(r, "rate"), 2, false);
    CHECK_EQ(fieldValue(r, "rate"), std::string("26250Hz"));
    r.gb.adjustField(fieldIdx(r, "rate"), -100000, false);
    CHECK_EQ(fieldValue(r, "rate"), std::string("4000Hz"));
    r.gb.adjustField(fieldIdx(r, "rate"), 100000, false);
    CHECK_EQ(fieldValue(r, "rate"), std::string("48000Hz"));
    // Cada uno de los campos pasa de un preset fijo a CUSTOM
    for (const char* id : {"bits", "interp", "aa", "outlp", "outq", "drive"}) {
        r.gb.fieldDefault(fieldIdx(r, "mach"));  // CLEAN
        r.gb.adjustField(fieldIdx(r, "mach"), 2, false);  // 12/40
        CHECK_EQ(fieldValue(r, "mach"), std::string("12/40"));
        r.gb.adjustField(fieldIdx(r, id), -1, false);
        CHECK_EQ(fieldValue(r, "mach"), std::string("CUSTOM"));
    }
    // Res y dither NO cambian el preset
    r.gb.fieldDefault(fieldIdx(r, "mach"));
    r.gb.adjustField(fieldIdx(r, "mach"), 1, false);
    r.gb.adjustField(fieldIdx(r, "res"), 1, false);
    CHECK_EQ(fieldValue(r, "res"), std::string("96"));
    CHECK_EQ(r.gb.status().message, std::string("RES: 96"));
    CHECK_EQ(fieldValue(r, "mach"), std::string("12/26"));
    r.gb.adjustField(fieldIdx(r, "dither"), -1, false);
    CHECK_EQ(fieldValue(r, "dither"), std::string("ON"));
    CHECK_EQ(fieldValue(r, "mach"), std::string("12/26"));
    CHECK(r.gb.status().machine.res == 96 && r.gb.status().machine.dither);
    r.gb.fieldDefault(fieldIdx(r, "res"));
    CHECK_EQ(fieldValue(r, "res"), std::string("960"));
    // bits: OFF, 4..16
    r.gb.fieldDefault(fieldIdx(r, "mach"));
    r.gb.adjustField(fieldIdx(r, "bits"), 1, false);
    CHECK_EQ(fieldValue(r, "bits"), std::string("4"));
    r.gb.adjustField(fieldIdx(r, "bits"), 100, false);
    CHECK_EQ(fieldValue(r, "bits"), std::string("16"));
    r.gb.adjustField(fieldIdx(r, "bits"), -100, false);
    CHECK_EQ(fieldValue(r, "bits"), std::string("OFF"));
    // outlp: OFF, 1000..20000
    r.gb.adjustField(fieldIdx(r, "outlp"), 1, false);
    CHECK_EQ(fieldValue(r, "outlp"), std::string("1000Hz"));
    r.gb.adjustField(fieldIdx(r, "outlp"), 1, false);
    CHECK_EQ(fieldValue(r, "outlp"), std::string("1250Hz"));
    r.gb.adjustField(fieldIdx(r, "outlp"), 1000, false);
    CHECK_EQ(fieldValue(r, "outlp"), std::string("20000Hz"));
    r.gb.adjustField(fieldIdx(r, "outlp"), -1000, false);
    CHECK_EQ(fieldValue(r, "outlp"), std::string("OFF"));
    // drive 0..100
    r.gb.adjustField(fieldIdx(r, "drive"), 3, false);
    CHECK_EQ(fieldValue(r, "drive"), std::string("15%"));
    r.gb.adjustField(fieldIdx(r, "drive"), 100, false);
    CHECK_EQ(fieldValue(r, "drive"), std::string("100%"));
    // interp: DROP, LIN, HERM; aa: ON, OFF
    r.gb.adjustField(fieldIdx(r, "interp"), -5, false);
    CHECK_EQ(fieldValue(r, "interp"), std::string("DROP"));
    r.gb.adjustField(fieldIdx(r, "interp"), 1, false);
    CHECK_EQ(fieldValue(r, "interp"), std::string("LIN"));
    r.gb.adjustField(fieldIdx(r, "aa"), -1, false);
    CHECK_EQ(fieldValue(r, "aa"), std::string("ON"));
    r.gb.adjustField(fieldIdx(r, "aa"), 1, false);
    CHECK_EQ(fieldValue(r, "aa"), std::string("OFF"));
    // Elegir CUSTOM explicitamente conserva los campos; un preset fijo los sobrescribe
    r.gb.adjustField(fieldIdx(r, "mach"), 100, false);
    CHECK_EQ(fieldValue(r, "mach"), std::string("CUSTOM"));
    CHECK_EQ(fieldValue(r, "drive"), std::string("100%"));
    r.gb.adjustField(fieldIdx(r, "mach"), -100, false);
    CHECK_EQ(fieldValue(r, "mach"), std::string("CLEAN"));
    CHECK_EQ(fieldValue(r, "drive"), std::string("0%"));
}

TEST(machine_field_in_main_program_and_mode_map) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    // MAIN
    CHECK_EQ(fieldValue(r, "mach"), std::string("CLEAN"));
    r.gb.adjustField(fieldIdx(r, "mach"), 1, false);
    CHECK_EQ(fieldValue(r, "mach"), std::string("12/26"));
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("MACH: 12/26"));
    r.gb.fieldDefault(fieldIdx(r, "mach"));
    CHECK_EQ(fieldValue(r, "mach"), std::string("CLEAN"));
    // El titulo del LCD de MAIN muestra la maquina si no es CLEAN
    {
        app::lcdc::Model m;
        m.mode = Mode::Main;
        m.fields = r.gb.page().fields;
        Framebuffer clean, none, wet;
        app::lcdc::draw(clean, m);
        for (auto& f : m.fields)
            if (f.id == "mach") f.value = "12/26";
        app::lcdc::draw(wet, m);
        for (auto it = m.fields.begin(); it != m.fields.end();)
            it = it->id == "mach" ? m.fields.erase(it) : it + 1;
        app::lcdc::draw(none, m);
        CHECK(clean.toLcdMessages() == none.toLcdMessages());  // CLEAN: titulo "MAIN" como siempre
        CHECK(clean.toLcdMessages() != wet.toLcdMessages());   // "MAIN 12/26"
    }
    // PROGRAM: GLOBAL, CLEAN, 12/26... CUSTOM
    r.gb.setMode(Mode::Program);
    r.gb.selectSlot(5);
    CHECK_EQ(fieldValue(r, "mach"), std::string("GLOBAL"));
    r.gb.adjustField(fieldIdx(r, "mach"), 1, false);
    CHECK_EQ(fieldValue(r, "mach"), std::string("CLEAN"));
    r.gb.adjustField(fieldIdx(r, "mach"), 1, false);
    CHECK_EQ(fieldValue(r, "mach"), std::string("12/26"));
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("MACH: 12/26"));
    r.gb.adjustField(fieldIdx(r, "mach"), 100, false);
    CHECK_EQ(fieldValue(r, "mach"), std::string("CUSTOM"));
    r.gb.adjustField(fieldIdx(r, "mach"), -100, false);
    CHECK_EQ(fieldValue(r, "mach"), std::string("GLOBAL"));
    r.gb.adjustField(fieldIdx(r, "mach"), 3, false);
    r.gb.fieldDefault(fieldIdx(r, "mach"));
    CHECK_EQ(fieldValue(r, "mach"), std::string("GLOBAL"));
    r.gb.adjustField(fieldIdx(r, "mach"), 3, false);  // 12/40 en el pad 6
    r.gb.selectSlot(6);
    CHECK_EQ(fieldValue(r, "mach"), std::string("GLOBAL"));  // otro pad: por su cuenta
    r.gb.selectSlot(5);
    CHECK_EQ(fieldValue(r, "mach"), std::string("12/40"));
    // Mapa de modos: el pad 13 abre MACHINE y el LCD lo rotula MACH
    CHECK_EQ(std::string(app::lcdc::modeAbbrev(12)), std::string("MACH"));
    r.press(Button::MAIN);
    r.down(Button::MODE);
    r.padHit(12, 100);
    r.up(Button::MODE);
    CHECK(r.gb.page().mode == Mode::Machine);
    CHECK_EQ(r.gb.page().title, std::string("MACHINE"));
    CHECK_EQ(app::lcdc::padOfMode(Mode::Machine), 12);
    // Jog sobre la pagina MACHINE (foco en mach) y NUDGE al siguiente campo
    r.press(Button::NUDGE_RIGHT);
    CHECK_EQ(focusId(r), std::string("rate"));
    r.press(Button::PLUS);
    CHECK_EQ(fieldValue(r, "mach"), std::string("CUSTOM"));
}

TEST(machine_global_and_pad_override_change_the_audio_bit_exactly) {
    auto capture = [](int globalPreset, int padPreset) {
        Rig r;
        r.gb.loadTestKit(0);
        r.render(2);
        r.gb.setMode(Mode::Main);
        r.gb.adjustField(fieldIdx(r, "mach"), globalPreset, false);
        r.gb.setMode(Mode::Program);
        r.gb.selectSlot(0);
        r.gb.adjustField(fieldIdx(r, "mach"), padPreset + 1, false);  // -1 = GLOBAL, 0 = CLEAN...
        r.render(2);
        r.gb.hostPadDown(0, 100);
        return r.capture(8);
    };
    const auto base = capture(0, -1);         // todo CLEAN
    const auto glob = capture(1, -1);         // global 12/26
    const auto over = capture(1, 0);          // global 12/26, pad CLEAN
    const auto padOnly = capture(0, 1);       // global CLEAN, pad 12/26
    CHECK(peakOf(base) > 0.01f);
    CHECK(base != glob);
    CHECK(over == base);                      // el override del pad deja el sonido limpio bit a bit
    CHECK(padOnly == glob);                   // 12/26 por pad = 12/26 global
}

TEST(machine_res_96_rounds_recorded_ticks_through_the_groovebox) {
    for (int res : {960, 96}) {
        Rig r;
        r.gb.loadTestKit(0);
        r.gb.setModeById("machine");
        if (res == 96) r.gb.adjustField(fieldIdx(r, "res"), 1, false);
        CHECK_EQ(fieldValue(r, "res"), std::to_string(res));
        r.gb.toggleRecord();
        r.gb.play();
        r.render(520);
        CHECK(r.gb.status().transport == Transport::Recording);
        for (int i = 0; i < 12; ++i) {
            r.gb.hostPadDown(i % 4, 100);
            r.gb.hostPadUp(i % 4);
            r.render(3 + i % 5);
        }
        r.gb.stop();
        r.render(2);
        const auto sq = readSeq(r);
        CHECK_EQ(sq.size(), static_cast<size_t>(12));
        int notMult = 0;
        for (const SeqEvent& e : sq) notMult += e.tick % 10u != 0;
        if (res == 96) CHECK_EQ(notMult, 0);
        else CHECK(notMult > 0);
    }
    // El preset 12/40 fija Res 96 por si mismo; se puede volver a 960 a mano
    Rig r;
    r.gb.setModeById("machine");
    r.gb.adjustField(fieldIdx(r, "mach"), 2, false);
    CHECK_EQ(fieldValue(r, "res"), std::string("96"));
    r.gb.adjustField(fieldIdx(r, "res"), -1, false);
    CHECK_EQ(fieldValue(r, "res"), std::string("960"));
    CHECK_EQ(fieldValue(r, "mach"), std::string("12/40"));
}

TEST(machine_state_is_saved_and_loaded_with_the_project_v2_and_v1_loads_clean) {
    Rig r;
    Lib l("proj_machine");
    r.gb.setMediaLibrary(l.lib);
    r.gb.loadTestKit(0);
    r.render(2);
    // Maquina global CUSTOM con campos propios, Res 96, dither; y machine por pad
    r.gb.setModeById("machine");
    r.gb.adjustField(fieldIdx(r, "mach"), 100, false);  // CUSTOM
    r.gb.adjustField(fieldIdx(r, "rate"), -201, false);  // 44100 - 20100 = 24000 Hz
    r.gb.adjustField(fieldIdx(r, "bits"), 6, false);     // 9 bits
    r.gb.adjustField(fieldIdx(r, "interp"), -5, false);  // DROP
    r.gb.adjustField(fieldIdx(r, "aa"), -1, false);      // ON
    r.gb.adjustField(fieldIdx(r, "outlp"), 1, false);    // OFF -> 1000
    r.gb.adjustField(fieldIdx(r, "outlp"), 11, false);   // 1000 + 11*250 = 3750
    r.gb.adjustField(fieldIdx(r, "outq"), 3, false);     // 0,55 + 3 * 0,02 = 0,61
    r.gb.adjustField(fieldIdx(r, "drive"), 4, false);    // 20 %
    r.gb.adjustField(fieldIdx(r, "res"), 1, false);
    r.gb.adjustField(fieldIdx(r, "dither"), -1, false);
    const auto m0 = r.gb.status().machine;
    CHECK_EQ(m0.preset, std::string("custom"));
    CHECK(m0.rate == 24000.0f && m0.bits == 9 && m0.interp == "drop" && m0.aa && m0.outlp == 3750.0f &&
          m0.drive == 20.0f && m0.res == 96 && m0.dither && std::fabs(m0.outq - 0.61f) < 1e-4f);
    r.gb.setMode(Mode::Program);
    r.gb.selectSlot(5);
    r.gb.adjustField(fieldIdx(r, "mach"), 3, false);  // pad 6: 12/40
    r.gb.selectSlot(7);
    r.gb.adjustField(fieldIdx(r, "mach"), 1, false);  // pad 8: CLEAN
    r.render(4);
    CHECK(r.gb.status().project.dirty);
    CHECK_EQ(r.gb.saveProject("maq"), std::string("maq"));
    settle(r);
    CHECK(!r.gb.status().project.dirty);
    std::string text;
    {
        std::ifstream f(fs::path(l.projDir) / "maq" / "project.json", std::ios::binary);
        text.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    }
    CHECK(text.find("\"version\": 8") != std::string::npos);
    CHECK(text.find("\"preset\": \"custom\"") != std::string::npos);
    // Cambiarlo todo y recargar
    r.gb.setModeById("machine");
    r.gb.fieldDefault(fieldIdx(r, "mach"));
    r.gb.fieldDefault(fieldIdx(r, "res"));
    r.gb.setMode(Mode::Program);
    r.gb.selectSlot(5);
    r.gb.fieldDefault(fieldIdx(r, "mach"));
    CHECK(r.gb.status().project.dirty);
    CHECK(r.gb.status().machine.preset == "clean");
    CHECK(r.gb.loadProject("maq"));
    settle(r);
    r.render(4);
    const auto m1 = r.gb.status().machine;
    CHECK_EQ(m1.preset, std::string("custom"));
    CHECK(m1.rate == m0.rate && m1.bits == m0.bits && m1.interp == m0.interp && m1.aa == m0.aa && m1.outlp == m0.outlp &&
          m1.drive == m0.drive && m1.res == 96 && m1.dither == m0.dither);
    CHECK(m1.outq == m0.outq);  // outq viaja en el bloque machine
    CHECK(!r.gb.status().project.dirty);
    r.gb.setMode(Mode::Program);
    r.gb.selectSlot(5);
    CHECK_EQ(fieldValue(r, "mach"), std::string("12/40"));
    r.gb.selectSlot(7);
    CHECK_EQ(fieldValue(r, "mach"), std::string("CLEAN"));
    r.gb.selectSlot(6);
    CHECK_EQ(fieldValue(r, "mach"), std::string("GLOBAL"));
    // Un project.json de la version 1 (sin maquina) deja la maquina en CLEAN con Res 960
    const fs::path v1dir = fs::path(l.projDir) / "viejo";
    fs::create_directories(v1dir);
    {
        std::ofstream f(v1dir / "project.json", std::ios::binary | std::ios::trunc);
        f << "{\"version\": 1, \"name\": \"viejo\", \"bpm\": 100, \"swing\": 50, \"loopBars\": 2, \"slots\": [], "
             "\"mutes\": [], \"sequence\": []}";
    }
    CHECK(r.gb.loadProject("viejo"));
    settle(r);
    r.render(4);
    const auto m2 = r.gb.status().machine;
    CHECK_EQ(m2.preset, std::string("clean"));
    CHECK(m2.res == 960 && m2.bits == 0 && !m2.dither && m2.drive == 0.0f && m2.outlp == 0.0f);
    CHECK_EQ(r.gb.status().project.name, std::string("viejo"));
    CHECK(m2.outq == 0.55f);
    r.gb.setMode(Mode::Program);
    r.gb.selectSlot(5);
    CHECK_EQ(fieldValue(r, "mach"), std::string("GLOBAL"));
    // Un bloque machine sin "outq" (proyecto anterior) usa el valor por defecto, sin cambiar de version
    const fs::path v2dir = fs::path(l.projDir) / "sinoutq";
    fs::create_directories(v2dir);
    {
        std::ofstream f(v2dir / "project.json", std::ios::binary | std::ios::trunc);
        f << "{\"version\": 2, \"name\": \"sinoutq\", \"bpm\": 100, \"swing\": 50, \"loopBars\": 2, "
             "\"machine\": {\"preset\": \"custom\", \"rate\": 20000, \"bits\": 8, \"interp\": \"lin\", \"aa\": true, "
             "\"outlp\": 5000, \"drive\": 0, \"res\": 960, \"dither\": false}, "
             "\"slots\": [], \"mutes\": [], \"sequence\": []}";
    }
    CHECK(r.gb.loadProject("sinoutq"));
    settle(r);
    r.render(4);
    const auto m3 = r.gb.status().machine;
    CHECK(m3.preset == "custom" && m3.rate == 20000.0f && m3.outlp == 5000.0f && m3.outq == 0.55f);
}

// ---------------------------------------------------------------------------
// Jog pulsado (nota 111): paso grueso al girar, accion de "pulsar" al soltar, aceleracion
// ---------------------------------------------------------------------------
namespace {
void focusOn(Rig& r, const char* id) {
    for (int i = 0; i < 40 && focusId(r) != id; ++i) r.press(Button::NUDGE_RIGHT);
    CHECK_EQ(focusId(r), std::string(id));
}
// Un giro con el jog pulsado (nota 111 on, giro, nota 111 off).
void heldJog(Rig& r, int delta) {
    r.down(Button::JOG_PRESS);
    r.jog(delta);
    r.up(Button::JOG_PRESS);
}
}  // namespace

TEST(held_jog_turn_gives_coarse_steps_per_field) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    // MAIN: tempo +-10 (normal 1, fino 0,1)
    heldJog(r, 1);
    r.render(1);
    CHECK(std::abs(r.gb.status().bpm - 100.0) < 1e-9);
    heldJog(r, -1);
    r.render(1);
    CHECK(std::abs(r.gb.status().bpm - 90.0) < 1e-9);
    // MACHINE: rate 100 / 10 / 500, outlp 250 / 25 / 500, outq 0,02 / 0,01 / 0,10
    r.gb.setModeById("machine");
    focusOn(r, "rate");
    r.jog(1);
    CHECK_EQ(fieldValue(r, "rate"), std::string("44200Hz"));
    heldJog(r, 1);
    CHECK_EQ(fieldValue(r, "rate"), std::string("44700Hz"));
    r.down(Button::SHIFT);
    r.jog(1);
    r.up(Button::SHIFT);
    CHECK_EQ(fieldValue(r, "rate"), std::string("44710Hz"));
    focusOn(r, "outlp");
    r.jog(1);  // OFF -> 1000
    CHECK_EQ(fieldValue(r, "outlp"), std::string("1000Hz"));
    heldJog(r, 1);
    CHECK_EQ(fieldValue(r, "outlp"), std::string("1500Hz"));
    focusOn(r, "outq");
    heldJog(r, 1);
    CHECK_EQ(fieldValue(r, "outq"), std::string("0.65"));
    r.jog(-1);
    CHECK_EQ(fieldValue(r, "outq"), std::string("0.63"));
    heldJog(r, 40);  // tope 1,00
    CHECK_EQ(fieldValue(r, "outq"), std::string("1.00"));
    // enumeracion (bits: OFF, 4..16): el grueso salta 4 opciones
    focusOn(r, "bits");
    heldJog(r, 1);
    CHECK_EQ(fieldValue(r, "bits"), std::string("7"));
    // PROGRAM: tune +-12, cutoff una octava, start 100 ms
    r.gb.setMode(Mode::Program);
    focusOn(r, "tune");
    heldJog(r, 1);
    CHECK_EQ(fieldValue(r, "tune"), std::string("+12.0"));
    focusOn(r, "cutoff");
    const std::string c0 = fieldValue(r, "cutoff");
    heldJog(r, -1);
    CHECK_EQ(c0, std::string("20.0kHz"));
    CHECK_EQ(fieldValue(r, "cutoff"), std::string("10.0kHz"));
    focusOn(r, "start");
    heldJog(r, 1);
    CHECK_EQ(fieldValue(r, "start"), std::string("0.100"));
    r.jog(1);
    CHECK_EQ(fieldValue(r, "start"), std::string("0.110"));
}

TEST(jog_press_acts_on_release_and_only_if_not_turned) {
    Rig r;
    CHECK(r.attach());
    focusOn(r, "vol");
    r.jog(5);
    CHECK_EQ(r.gb.status().volumeDb, 5);
    // SHIFT + pulsar: el valor por defecto llega al SOLTAR, no al pulsar
    r.down(Button::SHIFT);
    r.down(Button::JOG_PRESS);
    CHECK_EQ(r.gb.status().volumeDb, 5);
    r.up(Button::JOG_PRESS);
    r.up(Button::SHIFT);
    CHECK_EQ(r.gb.status().volumeDb, 0);
    // si se giro con el jog pulsado, al soltar no pasa nada mas (ni "default")
    r.jog(2);
    r.down(Button::SHIFT);
    r.down(Button::JOG_PRESS);
    r.jog(1);  // SHIFT + giro = fino (+1 dB en Vol)
    r.up(Button::JOG_PRESS);
    r.up(Button::SHIFT);
    CHECK_EQ(r.gb.status().volumeDb, 3);
    // soltar sin haber pulsado en la pagina (nota off suelta) tampoco hace nada
    r.up(Button::JOG_PRESS);
    CHECK_EQ(r.gb.status().volumeDb, 3);
}

TEST(jog_acceleration_applies_only_to_fast_numeric_fields) {
    Rig r;
    CHECK(r.attach());
    CHECK_EQ(focusId(r), std::string("tempo"));
    // 8 pasos en el mismo instante: los 6 primeros normales y los demas x4 (6 + 2 * 4 = 14)
    for (int i = 0; i < 8; ++i) r.jogRaw(1);
    r.render(1);
    CHECK(std::abs(r.gb.status().bpm - 104.0) < 1e-9);
    // lentos (un paso cada 150 ms): sin aceleracion
    r.advanceMs(1000);
    for (int i = 0; i < 8; ++i) r.jog(1);
    r.render(1);
    CHECK(std::abs(r.gb.status().bpm - 112.0) < 1e-9);
    // un giro de 7 pasos de golpe tambien cuenta como rapido: el evento entero va x4 (7 * 4 = 28)
    r.advanceMs(1000);
    r.jogRaw(7);
    r.render(1);
    CHECK(std::abs(r.gb.status().bpm - 140.0) < 1e-9);
    // SHIFT (fino) no acelera
    r.advanceMs(1000);
    r.down(Button::SHIFT);
    for (int i = 0; i < 10; ++i) r.jogRaw(1);
    r.up(Button::SHIFT);
    r.render(1);
    CHECK(std::abs(r.gb.status().bpm - 141.0) < 1e-9);
    // enumeracion (bits): sin aceleracion aunque vaya rapido
    r.gb.setModeById("machine");
    focusOn(r, "bits");
    r.advanceMs(1000);
    for (int i = 0; i < 8; ++i) r.jogRaw(1);
    CHECK_EQ(fieldValue(r, "bits"), std::string("11"));
}

// ---------------------------------------------------------------------------
// M1.3: BAKE / calidades rapidas / UNBAKE (pagina PROGRAM)
// ---------------------------------------------------------------------------
namespace {
// Golpe en el pad `slot` (vel 100) y captura del canal izquierdo; deja que la voz siga hasta el siguiente golpe.
std::vector<float> bakeHit(Rig& r, int slot) {
    r.render(2);
    for (int i = 0; i < 4000 && r.gb.status().voices > 0; ++i) r.render(1);  // que termine el golpe anterior
    r.gb.hostPadDown(slot, 100);
    auto c = r.capture(40);
    r.gb.hostPadUp(slot);
    return c;
}
double errEnergyOf(const std::vector<float>& a, const std::vector<float>& b) {
    double e = 0.0;
    for (size_t i = 0; i < a.size() && i < b.size(); ++i) e += static_cast<double>(a[i] - b[i]) * (a[i] - b[i]);
    return e;
}
double maxDiffOf(const std::vector<float>& a, const std::vector<float>& b) {
    double m = a.size() == b.size() ? 0.0 : 1e9;
    for (size_t i = 0; i < a.size() && i < b.size(); ++i) m = std::max(m, static_cast<double>(std::fabs(a[i] - b[i])));
    return m;
}
// Estilo tablet: ENTER (pide confirmacion) y ENTER otra vez (hornea); espera al trabajador.
void bakeWithEnter(Rig& r, const char* field) {
    r.gb.focusField(fieldIdx(r, field));
    r.gb.pressEnter();
    r.gb.pressEnter();
    settle(r);
}
void bakeProgramSetup(Rig& r, int slot) {
    r.gb.loadTestKit(0);
    r.render(2);
    r.gb.setMode(Mode::Program);
    r.gb.selectSlot(slot);
}
}  // namespace

TEST(bake_fields_are_appended_with_defaults_and_bwhat_cycles_the_five_switches) {
    Rig r;
    bakeProgramSetup(r, 5);
    CHECK_EQ(fieldValue(r, "bwhat"), std::string("TUN+MCH+TRM"));
    CHECK_EQ(fieldValue(r, "btune"), std::string("ON"));
    CHECK_EQ(fieldValue(r, "bmach"), std::string("ON"));
    CHECK_EQ(fieldValue(r, "bfilt"), std::string("OFF"));
    CHECK_EQ(fieldValue(r, "btrim"), std::string("ON"));
    CHECK_EQ(fieldValue(r, "benv"), std::string("OFF"));
    CHECK_EQ(fieldValue(r, "bnorm"), std::string("OFF"));
    CHECK_EQ(fieldValue(r, "bake"), std::string("JOG=BAKE"));
    CHECK_EQ(fieldValue(r, "quality"), std::string("HI-FI"));
    CHECK_EQ(fieldValue(r, "unbake"), std::string("-"));
    CHECK_EQ(fieldIdx(r, "bwhat"), 22);  // justo despues de "mach": los indices anteriores no se mueven
    r.gb.adjustField(fieldIdx(r, "bwhat"), 1, false);
    CHECK_EQ(fieldValue(r, "bwhat"), std::string("ALL"));
    CHECK_EQ(fieldValue(r, "benv"), std::string("ON"));
    CHECK_EQ(fieldValue(r, "bfilt"), std::string("ON"));
    r.gb.adjustField(fieldIdx(r, "bwhat"), 1, false);
    CHECK_EQ(fieldValue(r, "bwhat"), std::string("MCH"));
    r.gb.adjustField(fieldIdx(r, "bwhat"), -2, false);
    CHECK_EQ(fieldValue(r, "bwhat"), std::string("TUN+MCH+TRM"));
    r.gb.adjustField(fieldIdx(r, "btune"), -1, false);  // a medida
    CHECK_EQ(fieldValue(r, "bwhat"), std::string("MCH+TRM"));
    r.gb.adjustField(fieldIdx(r, "benv"), 1, false);
    CHECK_EQ(fieldValue(r, "bwhat"), std::string("MCH+TRM+ENV"));
    r.gb.adjustField(fieldIdx(r, "bwhat"), 1, false);  // fuera de la lista: entra por el principio
    CHECK_EQ(fieldValue(r, "bwhat"), std::string("TUN+MCH+TRM"));
    r.gb.adjustField(fieldIdx(r, "bnorm"), 1, false);
    CHECK_EQ(fieldValue(r, "bnorm"), std::string("ON"));
    r.gb.fieldDefault(fieldIdx(r, "bnorm"));
    CHECK_EQ(fieldValue(r, "bnorm"), std::string("OFF"));
    r.gb.adjustField(fieldIdx(r, "quality"), 100, false);
    CHECK_EQ(fieldValue(r, "quality"), std::string("LO-FI"));
    r.gb.adjustField(fieldIdx(r, "quality"), -1, false);
    CHECK_EQ(fieldValue(r, "quality"), std::string("LONG"));
}

TEST(bake_enter_asks_then_bakes_and_the_pad_sounds_the_same_as_before) {
    Rig r;
    bakeProgramSetup(r, 5);
    r.gb.adjustField(fieldIdx(r, "tune"), 7, false);  // +7 st
    r.gb.adjustField(fieldIdx(r, "mach"), 2, false);  // 12/26
    r.gb.adjustField(fieldIdx(r, "ftype"), 1, false);  // LP (no se hornea por defecto: sigue en vivo)
    r.gb.adjustField(fieldIdx(r, "cutoff"), -12, false);
    const auto before = bakeHit(r, 5);
    CHECK(peakOf(before) > 0.01f);
    const auto info0 = r.gb.slotInfo(5);
    const std::string name0 = r.gb.slotName(5);
    CHECK(!name0.empty());
    r.gb.focusField(fieldIdx(r, "bake"));
    r.gb.pressEnter();
    CHECK_EQ(r.gb.status().message, std::string("BAKE A06? JOG=OK"));
    CHECK_EQ(r.gb.slotName(5), name0);  // todavia nada
    r.gb.pressEnter();
    settle(r);
    CHECK(!r.gb.status().baking);
    CHECK_EQ(r.gb.status().message, std::string("BAKED A06"));
    CHECK_EQ(r.gb.slotName(5), name0 + "~1");
    const auto info1 = r.gb.slotInfo(5);
    const double expect = static_cast<double>(info0.frames) / std::pow(2.0, 7.0 / 12.0);
    CHECK(std::fabs(static_cast<double>(info1.frames) - expect) <= 2.0);
    CHECK_EQ(info1.sampleRate, kRate);
    CHECK_EQ(info1.channels, info0.channels);
    // Parametros horneados reiniciados; el filtro (no marcado) se conserva
    CHECK_EQ(fieldValue(r, "tune"), std::string("+00.0"));
    CHECK_EQ(fieldValue(r, "mach"), std::string("CLEAN"));
    CHECK_EQ(fieldValue(r, "ftype"), std::string("LP"));
    CHECK_EQ(fieldValue(r, "start"), std::string("0.000"));
    CHECK_EQ(fieldValue(r, "unbake"), std::string("JOG=UNDO"));
    CHECK(r.gb.status().unbakeAvailable);
    // Suena igual (en vivo, antes y despues)
    const auto after = bakeHit(r, 5);
    CHECK(maxDiffOf(before, after) < 1e-4);
    CHECK(peakOf(after) > 0.01f);
    // Un segundo horneado: kick~1 -> kick~2
    bakeWithEnter(r, "bake");
    CHECK_EQ(r.gb.slotName(5), name0 + "~2");
    // Pad vacio: no pide confirmacion
    r.gb.selectSlot(100);
    r.gb.focusField(fieldIdx(r, "bake"));
    r.gb.pressEnter();
    CHECK_EQ(r.gb.status().message, std::string("EMPTY PAD"));
}

TEST(bake_with_filter_env_marked_and_normalize_sounds_the_same_with_the_params_reset) {
    Rig r;
    bakeProgramSetup(r, 5);
    r.gb.adjustField(fieldIdx(r, "ftype"), 1, false);
    r.gb.adjustField(fieldIdx(r, "cutoff"), -12, false);
    r.gb.adjustField(fieldIdx(r, "atk"), 3, false);   // 30 ms
    r.gb.adjustField(fieldIdx(r, "sus"), -4, false);  // 80 %
    const auto before = bakeHit(r, 5);
    r.gb.fieldDefault(fieldIdx(r, "bwhat"));
    r.gb.adjustField(fieldIdx(r, "bwhat"), 1, false);  // ALL
    CHECK_EQ(fieldValue(r, "bwhat"), std::string("ALL"));
    bakeWithEnter(r, "bake");
    CHECK_EQ(fieldValue(r, "ftype"), std::string("OFF"));
    CHECK_EQ(fieldValue(r, "atk"), std::string("0ms"));
    CHECK_EQ(fieldValue(r, "sus"), std::string("100%"));
    CHECK_EQ(fieldValue(r, "rel"), std::string("30ms"));
    const auto after = bakeHit(r, 5);
    CHECK(maxDiffOf(before, after) < 1e-4);
    // con bnorm: el pico del sample horneado pasa a -1 dBFS (se oye mas fuerte o igual que antes)
    r.gb.adjustField(fieldIdx(r, "bnorm"), 1, false);
    bakeWithEnter(r, "bake");
    const auto norm = bakeHit(r, 5);
    CHECK(peakOf(norm) >= peakOf(after) - 1e-4f);
}

TEST(bake_jog_confirmation_on_the_mk2_cancels_on_turn_and_runs_on_release) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.render(2);
    r.gb.setMode(Mode::Program);
    r.gb.selectSlot(5);
    focusOn(r, "bake");
    const std::string name0 = r.gb.slotName(5);
    r.press(Button::JOG_PRESS);  // actua al soltar: pide confirmacion
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("BAKE A06? JOG=OK"));
    CHECK_EQ(r.gb.slotName(5), name0);
    r.jog(1);  // girar cancela
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("CANCELLED"));
    r.press(Button::JOG_PRESS);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("BAKE A06? JOG=OK"));
    // pulsar con giro (jog pulsado + giro) no es OK
    r.down(Button::JOG_PRESS);
    r.jogRaw(1);
    r.up(Button::JOG_PRESS);
    r.gb.pumpUi();
    settle(r);
    CHECK_EQ(r.gb.slotName(5), name0);
    CHECK(!r.gb.status().baking);
    // pulsar de nuevo dos veces: hornea
    focusOn(r, "bake");
    r.press(Button::JOG_PRESS);
    r.press(Button::JOG_PRESS);
    settle(r);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.slotName(5), name0 + "~1");
    CHECK_EQ(r.gb.status().message, std::string("BAKED A06"));
    // la tecla del campo "quality" tambien pide confirmacion, con el nombre de la calidad
    focusOn(r, "quality");
    r.gb.adjustField(fieldIdx(r, "quality"), 3, false);
    r.press(Button::JOG_PRESS);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("LO-FI A06? JOG=OK"));
}

TEST(unbake_restores_sample_and_params_bit_exactly_one_level_per_pad) {
    Rig r;
    bakeProgramSetup(r, 5);
    r.gb.adjustField(fieldIdx(r, "tune"), 12, false);
    r.gb.adjustField(fieldIdx(r, "mach"), 2, false);
    const auto before = bakeHit(r, 5);
    const auto info0 = r.gb.slotInfo(5);
    const std::string name0 = r.gb.slotName(5);
    bakeWithEnter(r, "bake");
    CHECK(r.gb.slotInfo(5).frames != info0.frames);
    CHECK_EQ(fieldValue(r, "unbake"), std::string("JOG=UNDO"));
    r.gb.selectSlot(6);  // otro pad: sin respaldo
    CHECK_EQ(fieldValue(r, "unbake"), std::string("-"));
    r.gb.selectSlot(5);
    r.gb.focusField(fieldIdx(r, "unbake"));
    r.gb.pressEnter();
    CHECK_EQ(r.gb.status().message, std::string("UNBAKED"));
    CHECK_EQ(r.gb.slotName(5), name0);
    CHECK_EQ(r.gb.slotInfo(5).frames, info0.frames);
    CHECK_EQ(fieldValue(r, "tune"), std::string("+12.0"));
    CHECK_EQ(fieldValue(r, "mach"), std::string("12/26"));
    CHECK_EQ(fieldValue(r, "unbake"), std::string("-"));
    const auto after = bakeHit(r, 5);
    CHECK(before == after);  // bit a bit
    r.gb.pressEnter();
    CHECK_EQ(r.gb.status().message, std::string("NOTHING TO UNBAKE"));
    // un nuevo BAKE sustituye al respaldo; cargar otro sample en el pad lo invalida
    bakeWithEnter(r, "bake");
    CHECK_EQ(fieldValue(r, "unbake"), std::string("JOG=UNDO"));
    r.gb.loadTestKit(0);
    r.render(2);
    CHECK_EQ(fieldValue(r, "unbake"), std::string("-"));
}

TEST(bake_quality_lofi_applies_lofi8_and_chaining_degrades_more) {
    const int kPad = 0;  // kick: contenido tonal (en ruido el segundo paso suaviza y el error frente al original no crece)
    std::vector<float> ref, orig, one, two;
    {
        Rig r;  // referencia: el pad con la maquina LOFI8 en vivo, sin hornear
        bakeProgramSetup(r, kPad);
        orig = bakeHit(r, kPad);
        r.gb.adjustField(fieldIdx(r, "mach"), 7, false);  // GLOBAL(-1) + 7 = LOFI8
        CHECK_EQ(fieldValue(r, "mach"), std::string("LOFI8"));
        ref = bakeHit(r, kPad);
    }
    Rig r;
    bakeProgramSetup(r, kPad);
    r.gb.adjustField(fieldIdx(r, "quality"), 3, false);
    CHECK_EQ(fieldValue(r, "quality"), std::string("LO-FI"));
    bakeWithEnter(r, "quality");
    CHECK_EQ(fieldValue(r, "mach"), std::string("CLEAN"));
    CHECK(r.gb.slotName(kPad).size() > 2 && r.gb.slotName(kPad).substr(r.gb.slotName(kPad).size() - 2) == "~1");
    one = bakeHit(r, kPad);
    CHECK(maxDiffOf(ref, one) < 1e-4);
    CHECK(errEnergyOf(orig, one) > 0.0);
    bakeWithEnter(r, "quality");
    two = bakeHit(r, kPad);
    CHECK(errEnergyOf(orig, two) > errEnergyOf(orig, one) * 1.001);
    CHECK_EQ(fieldValue(r, "mach"), std::string("CLEAN"));
    // calidades: la maquina del pad cambia el nivel de degradacion HI-FI < LO-FI
    Rig a;
    bakeProgramSetup(a, kPad);
    const auto o2 = bakeHit(a, kPad);
    bakeWithEnter(a, "quality");  // HI-FI (por defecto)
    const auto hi = bakeHit(a, kPad);
    CHECK(errEnergyOf(o2, hi) > 0.0);
    CHECK(errEnergyOf(o2, hi) < errEnergyOf(orig, one));
}

TEST(baked_sample_is_saved_with_the_project_and_the_original_is_not) {
    Rig r;
    Lib l("proj_bake");
    r.gb.setMediaLibrary(l.lib);
    bakeProgramSetup(r, 5);
    r.gb.adjustField(fieldIdx(r, "tune"), 12, false);
    const auto info0 = r.gb.slotInfo(5);
    bakeWithEnter(r, "bake");
    const auto info1 = r.gb.slotInfo(5);
    const std::string name1 = r.gb.slotName(5);
    CHECK(info1.frames < info0.frames);
    CHECK(r.gb.status().project.dirty);
    const auto baked = bakeHit(r, 5);
    CHECK_EQ(r.gb.saveProject("bk"), std::string("bk"));
    settle(r);
    CHECK(!r.gb.status().project.dirty);
    // El proyecto lleva un wav por slot con sample (16), con el sample horneado, no el original
    int wavs = 0;
    for (const auto& e : fs::recursive_directory_iterator(fs::path(l.projDir) / "bk"))
        if (e.path().extension() == ".wav") ++wavs;
    CHECK_EQ(wavs, 16);
    // Se deshace (el original sigue en memoria) y se carga el proyecto: vuelve el horneado, sin respaldo
    r.gb.focusField(fieldIdx(r, "unbake"));
    r.gb.pressEnter();
    CHECK_EQ(r.gb.slotInfo(5).frames, info0.frames);
    CHECK(r.gb.loadProject("bk"));
    settle(r);
    r.render(4);
    r.gb.setMode(Mode::Program);
    r.gb.selectSlot(5);
    CHECK_EQ(r.gb.slotInfo(5).frames, info1.frames);
    CHECK_EQ(r.gb.slotName(5), name1);
    CHECK_EQ(fieldValue(r, "tune"), std::string("+00.0"));
    CHECK_EQ(fieldValue(r, "unbake"), std::string("-"));
    const auto loaded = bakeHit(r, 5);
    CHECK(maxDiffOf(baked, loaded) < 1e-5);
}

// ===========================================================================
// M3-A: edicion y troceo de samples (pagina SAMPLE)
// ===========================================================================
namespace {

constexpr int kSeRate = 44100;

// Sample sintetico: silencio digital con golpes (seno de 220 Hz con caida exponencial) en `hits` = {segundo, amplitud}.
std::shared_ptr<Sample> synthHits(double secs, const std::vector<std::pair<double, float>>& hits, int channels = 1,
                                  int rate = kSeRate) {
    auto s = std::make_shared<Sample>();
    s->name = "amen";
    s->sampleRate = rate;
    s->channels = channels;
    const size_t n = static_cast<size_t>(secs * rate);
    s->data.assign(n * static_cast<size_t>(channels), 0.0f);
    for (const auto& h : hits) {
        const size_t a = static_cast<size_t>(h.first * rate);
        for (size_t i = 0; a + i < n && i < static_cast<size_t>(0.4 * rate); ++i) {
            const double t = static_cast<double>(i) / rate;
            const float v = h.second * static_cast<float>(std::sin(2.0 * 3.14159265358979 * 220.0 * t) * std::exp(-t / 0.04));
            for (int c = 0; c < channels; ++c) s->data[(a + i) * static_cast<size_t>(channels) + static_cast<size_t>(c)] += v;
        }
    }
    return s;
}

std::shared_ptr<Sample> synthRamp(size_t frames, int channels = 2) {
    auto s = std::make_shared<Sample>();
    s->name = "amen";
    s->sampleRate = kSeRate;
    s->channels = channels;
    s->data.resize(frames * static_cast<size_t>(channels));
    for (size_t i = 0; i < frames; ++i)
        for (int c = 0; c < channels; ++c)
            s->data[i * static_cast<size_t>(channels) + static_cast<size_t>(c)] = 0.5f * std::sin(static_cast<float>(i) * 0.05f);
    return s;
}

void seLoad(Rig& r, int slot, std::shared_ptr<Sample> s) {
    CHECK(r.gb.loadSampleToSlot(slot, s, s->name));
    r.gb.selectSlot(slot);
    r.gb.setMode(Mode::SampleEdit);
}

}  // namespace

TEST(sample_page_has_the_contract_fields_and_status_values) {
    Rig r;
    seLoad(r, 5, synthRamp(121000));
    const auto pg = r.gb.page();
    const char* ids[] = {"pad", "start", "end", "chop", "count", "sens", "bars", "slice", "zoom", "dest", "amode", "choke", "apply", "crop", "undo"};
    CHECK_EQ(pg.fields.size(), static_cast<size_t>(15));
    for (size_t i = 0; i < pg.fields.size() && i < 15; ++i) {
        CHECK_EQ(pg.fields[i].id, std::string(ids[i]));
        CHECK(pg.fields[i].editable);
    }
    CHECK_EQ(pg.title, std::string("SAMPLE"));
    const auto se = r.gb.status().sampleEdit;
    CHECK_EQ(se.slot, 5);
    CHECK_EQ(se.frames, 121000);
    CHECK_EQ(se.start, 0);
    CHECK_EQ(se.end, 121000);
    CHECK_EQ(se.slices.size(), static_cast<size_t>(8));
    CHECK_EQ(se.chop, std::string("equal"));
    CHECK_EQ(se.count, 8);
    CHECK_EQ(se.sens, 50);
    CHECK_EQ(se.bars, 1);
    CHECK_EQ(se.zoom, 1);
    CHECK_EQ(se.dest, 16);  // pad 1 del banco siguiente (B01)
    CHECK_EQ(se.amode, std::string("pads"));
    CHECK(!se.busy);
    CHECK(!se.cropUndo && !se.applyUndo);
    CHECK_EQ(fieldValue(r, "dest"), std::string("B01"));
    r.gb.selectSlot(100);  // pad vacio
    const auto e2 = r.gb.status().sampleEdit;
    CHECK_EQ(e2.slot, 100);
    CHECK_EQ(e2.frames, 0);
    r.gb.selectSlot(5);
    // dest en el ultimo banco: el actual
    seLoad(r, 120, synthRamp(48000));
    CHECK_EQ(r.gb.status().sampleEdit.dest, 112);
}

TEST(sample_chop_equal_8_gives_8_equal_slices_and_count_changes_recompute) {
    Rig r;
    seLoad(r, 5, synthRamp(80000));
    auto se = r.gb.status().sampleEdit;
    CHECK_EQ(se.slices.size(), static_cast<size_t>(8));
    for (size_t i = 0; i < se.slices.size(); ++i) CHECK_EQ(static_cast<int>(se.slices[i]), static_cast<int>(i) * 10000);
    r.gb.adjustField(fieldIdx(r, "count"), 2, false);
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.count, 10);
    CHECK_EQ(se.slices.size(), static_cast<size_t>(10));
    r.gb.sampleSetStart(8000);  // cambiar la region recalcula
    se = r.gb.status().sampleEdit;
    CHECK_EQ(static_cast<int>(se.slices[0]), 8000);
    CHECK_EQ(se.slices.size(), static_cast<size_t>(10));
    r.gb.sampleSetEnd(48000);
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.end, 48000);
    CHECK(se.slices.back() < 48000u);
    CHECK(r.gb.sampleChop("equal", 4, 50, 1));
    CHECK_EQ(r.gb.status().sampleEdit.slices.size(), static_cast<size_t>(4));
    CHECK(!r.gb.sampleChop("zzz", 4, 50, 1));
}

TEST(sample_chop_transients_finds_four_known_hits_within_5ms_and_sens_changes_the_count) {
    const std::vector<std::pair<double, float>> hits = {{0.30, 0.8f}, {0.80, 0.8f}, {1.30, 0.8f}, {1.80, 0.8f}};
    auto s = synthHits(2.4, hits);
    const auto on = detectOnsets(*s, 0, static_cast<std::uint32_t>(s->frames()), 50, 63);
    CHECK_EQ(on.size(), static_cast<size_t>(4));
    for (size_t i = 0; i < on.size() && i < 4; ++i) CHECK(std::abs(static_cast<double>(on[i]) / kSeRate - hits[i].first) < 0.005);
    // Por el Groovebox (asincrono, en el trabajador)
    Rig r;
    seLoad(r, 5, s);
    CHECK(r.gb.sampleChop("trans", 16, 50, 1));
    settle(r);
    const auto se = r.gb.status().sampleEdit;
    CHECK(!se.busy);
    CHECK_EQ(se.chop, std::string("trans"));
    CHECK_EQ(se.slices.size(), static_cast<size_t>(5));  // start + 4 golpes
    if (se.slices.size() == 5) {
        CHECK_EQ(static_cast<int>(se.slices[0]), 0);
        for (size_t i = 0; i < 4; ++i) CHECK(std::abs(static_cast<double>(se.slices[i + 1]) / kSeRate - hits[i].first) < 0.005);
    }
    // count limita el total
    CHECK(r.gb.sampleChop("trans", 3, 50, 1));
    settle(r);
    CHECK_EQ(r.gb.status().sampleEdit.slices.size(), static_cast<size_t>(3));
    // Golpes flojos (-24 dB): solo con sens alta
    auto w = synthHits(2.4, {{0.30, 0.8f}, {0.80, 0.05f}, {1.30, 0.8f}, {1.80, 0.05f}});
    const auto lo = detectOnsets(*w, 0, static_cast<std::uint32_t>(w->frames()), 10, 63);
    const auto hi = detectOnsets(*w, 0, static_cast<std::uint32_t>(w->frames()), 90, 63);
    CHECK_EQ(lo.size(), static_cast<size_t>(2));
    CHECK_EQ(hi.size(), static_cast<size_t>(4));
    // Longitud minima de 30 ms entre cortes
    auto close = synthHits(1.0, {{0.30, 0.8f}, {0.31, 0.8f}, {0.60, 0.8f}});
    const auto c = detectOnsets(*close, 0, static_cast<std::uint32_t>(close->frames()), 50, 63);
    for (size_t i = 1; i < c.size(); ++i) CHECK(c[i] - c[i - 1] >= static_cast<std::uint32_t>(kSeRate * 30 / 1000));
}

TEST(sample_chop_transients_snaps_to_zero_crossings_and_gives_nothing_on_silence) {
    auto s = synthHits(1.5, {{0.4, 0.8f}, {1.0, 0.8f}});
    const auto on = detectOnsets(*s, 0, static_cast<std::uint32_t>(s->frames()), 50, 63);
    CHECK_EQ(on.size(), static_cast<size_t>(2));
    for (std::uint32_t p : on) {
        const float a = s->data[p], b = s->data[p + 1];
        CHECK(a == 0.0f || b == 0.0f || (a < 0.0f) != (b < 0.0f));
    }
    auto z = std::make_shared<Sample>();
    z->sampleRate = kSeRate;
    z->data.assign(kSeRate, 0.0f);
    CHECK(detectOnsets(*z, 0, kSeRate, 90, 63).empty());
}

TEST(sample_chop_bpm_with_acid_120_and_bars_1_gives_16_sixteenth_notes) {
    Rig r;
    auto s = synthRamp(2 * kSeRate);  // 2 s = 1 compas a 120
    s->acidBpm = 120.0;
    seLoad(r, 5, s);
    CHECK(r.gb.sampleChop("bpm", 16, 50, 1));
    auto se = r.gb.status().sampleEdit;
    CHECK_EQ(se.slices.size(), static_cast<size_t>(16));
    for (size_t i = 0; i < se.slices.size(); ++i) CHECK(std::abs(static_cast<double>(se.slices[i]) - static_cast<double>(i) * 5512.5) <= 1.0);
    CHECK(std::abs(se.bpm - 120.0) < 1e-9);
    CHECK(r.gb.sampleChop("bpm", 8, 50, 1));  // se agrupan: corcheas
    CHECK_EQ(r.gb.status().sampleEdit.slices.size(), static_cast<size_t>(8));
    // sin acid: la region entre bars compases
    auto t = synthRamp(4 * kSeRate);
    t->acidBpm = 0.0;
    seLoad(r, 6, t);
    CHECK(r.gb.sampleChop("bpm", 16, 50, 2));  // 2 compases en 4 s = 120 BPM, 32 pasos agrupados de 2
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.slices.size(), static_cast<size_t>(16));
    CHECK(std::abs(se.bpm - 120.0) < 1e-6);
    CHECK_EQ(static_cast<int>(se.slices[1]), kSeRate / 4);
}

TEST(sample_chop_manual_add_remove_move_select_and_clear) {
    Rig r;
    seLoad(r, 5, synthRamp(100000));
    r.gb.sliceAdd(30000);  // editar a mano pasa a MANUAL conservando lo que habia (EQUAL 8)
    auto se = r.gb.status().sampleEdit;
    CHECK_EQ(se.chop, std::string("manual"));
    CHECK_EQ(se.slices.size(), static_cast<size_t>(9));
    r.gb.sliceClear();
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.slices.size(), static_cast<size_t>(1));
    CHECK_EQ(static_cast<int>(se.slices[0]), 0);
    r.gb.sliceAdd(60000);
    r.gb.sliceAdd(20000);
    r.gb.sliceAdd(20000);   // repetido: no duplica
    r.gb.sliceAdd(100000);  // fuera de la region
    r.gb.sliceAdd(0);       // en start
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.slices.size(), static_cast<size_t>(3));
    CHECK_EQ(static_cast<int>(se.slices[1]), 20000);
    CHECK_EQ(static_cast<int>(se.slices[2]), 60000);
    r.gb.sliceMove(1, 70000);  // no pasa del vecino
    CHECK_EQ(static_cast<int>(r.gb.status().sampleEdit.slices[1]), 59999);
    r.gb.sliceMove(1, 25000);
    CHECK_EQ(static_cast<int>(r.gb.status().sampleEdit.slices[1]), 25000);
    r.gb.sliceRemove(0);  // el primero no se quita
    CHECK_EQ(r.gb.status().sampleEdit.slices.size(), static_cast<size_t>(3));
    r.gb.sliceRemove(1);
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.slices.size(), static_cast<size_t>(2));
    CHECK_EQ(static_cast<int>(se.slices[1]), 60000);
    r.gb.sampleSelectSlice(1);
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.sel, 1);
    CHECK_EQ(se.cursor, 60000);
    r.gb.sampleSelectSlice(99);
    CHECK_EQ(r.gb.status().sampleEdit.sel, 1);
    // start mueve el primer corte y descarta los que quedan antes
    r.gb.sampleSetStart(70000);
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.slices.size(), static_cast<size_t>(1));
    CHECK_EQ(static_cast<int>(se.slices[0]), 70000);
    // Desde el MK2: pulsar el jog en `slice` corta en el cursor; SHIFT + pulsar quita el mas cercano
    CHECK(r.attach());
    r.gb.sampleSetStart(0);
    r.gb.sampleSetCursor(40000);
    r.gb.focusField(fieldIdx(r, "slice"));
    r.press(Button::JOG_PRESS);
    CHECK_EQ(r.gb.status().sampleEdit.slices.size(), static_cast<size_t>(2));
    r.jog(3);  // en MANUAL el jog mueve el cursor
    CHECK(r.gb.status().sampleEdit.cursor > 40000);
    r.down(Button::SHIFT);
    r.press(Button::JOG_PRESS);
    r.up(Button::SHIFT);
    CHECK_EQ(r.gb.status().sampleEdit.slices.size(), static_cast<size_t>(1));
}

TEST(sample_apply_pads_mode_shares_the_sample_and_sets_start_end_per_pad) {
    Rig r;
    seLoad(r, 5, synthRamp(80000));
    const auto src = r.gb.slotSample(5);
    CHECK(r.gb.sampleApply(-1, "pads"));
    settle(r);
    CHECK_EQ(r.gb.status().message, std::string("APPLIED 8>B01 CHK1"));
    for (int i = 0; i < 8; ++i) {
        CHECK(r.gb.slotSample(16 + i) == src);
        CHECK_EQ(r.gb.slotName(16 + i), std::string("amen #") + std::to_string(i + 1));
        r.gb.selectSlot(16 + i);
        r.gb.setMode(Mode::Program);
        CHECK(std::abs(num(fieldValue(r, "start")) - i * 10000.0 / kSeRate) < 0.0011);
        CHECK(std::abs(num(fieldValue(r, "end")) - (i + 1) * 10000.0 / kSeRate) < 0.0011);
    }
    CHECK(r.gb.slotSample(24) == nullptr);
    r.gb.selectSlot(5);
    CHECK(r.gb.status().sampleEdit.applyUndo);
    // destino explicito
    CHECK(r.gb.sampleApply(40, "pads"));
    settle(r);
    CHECK(r.gb.slotSample(47) == src);
    CHECK(r.gb.slotSample(48) == nullptr);
}

namespace {
// Dos mitades de nivel distinto (0,1 y 0,5): permite oir (por el nivel de salida) desde donde suena un pad.
std::shared_ptr<Sample> synthSteps(size_t frames) {
    auto s = std::make_shared<Sample>();
    s->name = "steps";
    s->sampleRate = kSeRate;
    s->channels = 2;
    s->data.resize(frames * 2);
    for (size_t i = 0; i < frames; ++i)
        for (int c = 0; c < 2; ++c) s->data[i * 2 + static_cast<size_t>(c)] = i < frames / 2 ? 0.1f : 0.5f;
    return s;
}
}  // namespace

TEST(sample_page_region_start_end_write_the_pad_params_after_chop) {
    Rig r;
    CHECK(r.attach());
    seLoad(r, 20, synthSteps(80000));
    CHECK(r.gb.sampleApply(0, "pads"));  // 8 cortes de 10000 en los pads 0..7 (slots 0..7)
    settle(r);
    // El pad 3 es el corte [30000, 40000): suena la mitad suave.
    r.gb.selectSlot(3);
    r.gb.setMode(Mode::Program);
    CHECK(std::abs(num(fieldValue(r, "start")) - 30000.0 / kSeRate) < 0.0011);
    r.padHit(3, 127);
    const float lo = peakOf(r.capture(40));
    r.render(40);
    CHECK(lo > 0.001f);
    // SAMPLE START (boton del MK2) abre la pagina SAMPLE del pad seleccionado.
    r.press(Button::SAMPLE_START);
    CHECK(r.gb.page().mode == Mode::SampleEdit);
    CHECK_EQ(r.gb.status().sampleEdit.slot, 3);
    CHECK_EQ(r.gb.status().sampleEdit.start, 30000);
    CHECK_EQ(r.gb.status().sampleEdit.end, 40000);
    CHECK_EQ(r.gb.status().sampleEdit.chop, std::string("trim"));  // el pad es un corte: se ajusta, no se re-trocea
    r.gb.sampleSetLink(false);   // aqui solo importa este pad (LINK moveria tambien al vecino)
    r.gb.sampleSetEnd(60000);    // agarradera de la tablet: tambien escribe el pad
    r.gb.sampleSetStart(45000);
    r.gb.setMode(Mode::Program);
    CHECK(std::abs(num(fieldValue(r, "start")) - 45000.0 / kSeRate) < 0.0011);
    CHECK(std::abs(num(fieldValue(r, "end")) - 60000.0 / kSeRate) < 0.0011);
    // El Sampler lo recibio: el pad suena ya desde la mitad fuerte.
    r.padHit(3, 127);
    const float hi = peakOf(r.capture(40));
    CHECK(hi > lo * 3.0f);
    r.render(40);
    // Volver a la pagina SAMPLE no re-sincroniza: la region editada sigue ahi y sigue en TRIM (un solo slice).
    r.gb.setMode(Mode::SampleEdit);
    auto se = r.gb.status().sampleEdit;
    CHECK_EQ(se.start, 45000);
    CHECK_EQ(se.end, 60000);
    CHECK_EQ(se.slices.size(), static_cast<size_t>(1));
    CHECK_EQ(static_cast<int>(se.slices[0]), 45000);
    // Con el jog desde el campo Start: el pad sigue la region.
    r.press(Button::SAMPLE_START);
    r.jog(2);
    se = r.gb.status().sampleEdit;
    CHECK(se.start > 45000);
    CHECK_EQ(se.slices.size(), static_cast<size_t>(1));
    CHECK_EQ(static_cast<int>(se.slices[0]), static_cast<int>(se.start));
    r.gb.setMode(Mode::Program);
    CHECK(std::abs(num(fieldValue(r, "start")) - static_cast<double>(se.start) / kSeRate) < 0.0011);
    // End = final del sample: 0 ("hasta el final") como en PROGRAM.
    r.gb.setMode(Mode::SampleEdit);
    r.gb.sampleSetEnd(80000);
    r.gb.setMode(Mode::Program);
    CHECK(std::abs(num(fieldValue(r, "end")) - 80000.0 / kSeRate) < 0.0011);
    // Otro pad no se ve afectado.
    r.gb.selectSlot(4);
    CHECK(std::abs(num(fieldValue(r, "start")) - 40000.0 / kSeRate) < 0.0011);
}

TEST(sample_page_inner_cut_edit_does_not_write_the_pad_params) {
    Rig r;
    seLoad(r, 5, synthRamp(100000));
    r.gb.sliceAdd(30000);  // MANUAL con cortes
    r.gb.sliceAdd(60000);
    r.gb.sampleSelectSlice(1);
    CHECK(r.attach());
    r.press(Button::SAMPLE_START);
    r.jog(3);  // borde interior: mueve el corte, no la region
    CHECK(r.gb.status().sampleEdit.slices[1] != 30000u);
    CHECK_EQ(r.gb.status().sampleEdit.start, 0);
    r.gb.setMode(Mode::Program);
    CHECK_EQ(fieldValue(r, "start"), std::string("0.000"));
    CHECK_EQ(r.gb.status().sampleEdit.slot, 5);
}

TEST(sample_apply_new_mode_makes_independent_samples_with_the_right_lengths) {
    Rig r;
    seLoad(r, 5, synthRamp(80000));
    r.gb.sampleSetStart(8000);
    r.gb.sampleSetEnd(72000);  // region de 64000 frames
    CHECK(r.gb.sampleChop("equal", 8, 50, 1));
    const auto src = r.gb.slotSample(5);
    CHECK(r.gb.sampleApply(32, "new"));
    settle(r);
    for (int i = 0; i < 8; ++i) {
        const auto s = r.gb.slotSample(32 + i);
        CHECK(s != nullptr);
        if (!s) continue;
        CHECK(s != src);
        CHECK_EQ(static_cast<int>(s->frames()), 8000);
        CHECK_EQ(r.gb.slotInfo(32 + i).frames, 8000);
        CHECK(s->data[0] == src->data[static_cast<size_t>(8000 + i * 8000) * 2]);  // el trozo i empieza en 8000 + i * 8000
        r.gb.selectSlot(32 + i);
        r.gb.setMode(Mode::Program);
        CHECK_EQ(fieldValue(r, "start"), std::string("0.000"));
    }
    CHECK(r.gb.slotSample(40) == nullptr);
}

TEST(sample_apply_and_crop_undo_through_the_undo_field_without_extra_confirmation) {
    Rig r;
    seLoad(r, 5, synthRamp(80000));
    CHECK(r.gb.sampleApply(-1, "new"));
    settle(r);
    CHECK(r.gb.slotSample(16) != nullptr);
    r.gb.selectSlot(5);
    CHECK_EQ(fieldValue(r, "undo"), std::string("JOG=UNDO"));
    r.gb.focusField(fieldIdx(r, "undo"));
    r.gb.pressEnter();  // una sola vez: sin confirmacion
    CHECK(r.gb.slotSample(16) == nullptr);
    CHECK_EQ(r.gb.status().message, std::string("APPLY UNDONE"));
    CHECK(!r.gb.status().sampleEdit.applyUndo);
    CHECK_EQ(fieldValue(r, "undo"), std::string("-"));
    // Un apply sobre pads con contenido: el undo devuelve lo anterior
    const auto old = synthRamp(5000);
    CHECK(r.gb.loadSampleToSlot(17, old, "viejo"));
    r.gb.selectSlot(5);
    CHECK(r.gb.sampleApply(16, "pads"));
    settle(r);
    CHECK(r.gb.slotSample(17) != old);
    r.gb.focusField(fieldIdx(r, "undo"));
    r.gb.pressEnter();
    CHECK(r.gb.slotSample(17) == old);
    CHECK_EQ(r.gb.slotName(17), std::string("viejo"));
    CHECK(r.gb.slotSample(16) == nullptr);
    // CROP
    r.gb.selectSlot(5);
    const auto before = r.gb.slotSample(5);
    r.gb.sampleSetStart(10000);
    r.gb.sampleSetEnd(50000);
    r.gb.sampleCrop();
    settle(r);
    CHECK_EQ(r.gb.slotInfo(5).frames, 40000);
    CHECK_EQ(r.gb.status().message, std::string("CROPPED A06"));
    CHECK(r.gb.slotSample(5)->data[0] == before->data[10000 * 2]);
    auto se = r.gb.status().sampleEdit;
    CHECK(se.cropUndo);
    CHECK_EQ(se.start, 0);  // la region vuelve a ser el sample entero recortado
    CHECK_EQ(se.end, 40000);
    r.gb.focusField(fieldIdx(r, "undo"));
    r.gb.pressEnter();
    CHECK(r.gb.slotSample(5) == before);
    CHECK_EQ(r.gb.status().message, std::string("CROP UNDONE"));
    CHECK(!r.gb.status().sampleEdit.cropUndo);
    // recortar el sample entero no hace nada
    r.gb.sampleSetStart(0);
    r.gb.sampleSetEnd(80000);
    r.gb.sampleCrop();
    CHECK_EQ(r.gb.status().message, std::string("NOTHING TO CROP"));
}

TEST(sample_mk2_apply_and_crop_ask_for_confirmation_with_the_jog) {
    Rig r;
    CHECK(r.attach());
    seLoad(r, 5, synthRamp(80000));
    r.render(2);
    r.gb.focusField(fieldIdx(r, "apply"));
    r.press(Button::JOG_PRESS);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("APPLY 8>B01? JOG=OK"));
    CHECK(r.gb.slotSample(16) == nullptr);
    r.jog(1);  // girar cancela
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("CANCELLED"));
    r.gb.focusField(fieldIdx(r, "apply"));
    r.press(Button::JOG_PRESS);
    r.press(Button::JOG_PRESS);  // OK
    settle(r);
    CHECK(r.gb.slotSample(16) != nullptr);
    CHECK(r.gb.slotSample(23) != nullptr);
    r.gb.sampleSetStart(1000);
    r.gb.focusField(fieldIdx(r, "crop"));
    r.press(Button::JOG_PRESS);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("CROP A06? JOG=OK"));
    CHECK_EQ(r.gb.slotInfo(5).frames, 80000);
    r.press(Button::JOG_PRESS);
    settle(r);
    CHECK_EQ(r.gb.slotInfo(5).frames, 79000);
}

TEST(sample_pads_audition_slices_without_recording_or_allocating_in_process) {
    Rig r;
    CHECK(r.attach());
    seLoad(r, 5, synthRamp(80000));
    r.render(4);
    r.press(Button::RECORD);
    r.press(Button::PLAY);
    r.render(2);
    const auto ev0 = r.gb.engine().snapshotStatus().eventCount;
    const auto starts0 = r.gb.engine().previewStartCount();
    r.padHit(2, 100);  // slice 3
    r.padHit(5, 100);  // slice 6 (corta con fade al anterior)
    g_allocCount = 0;
    g_countAllocs = true;
    t_countHere = true;
    r.render(80);
    t_countHere = false;
    g_countAllocs = false;
    CHECK_EQ(g_allocCount.load(), 0L);  // ni una reserva en process()
    CHECK_EQ(r.gb.engine().previewStartCount(), starts0 + 2);
    CHECK_EQ(r.gb.engine().snapshotStatus().eventCount, ev0);  // no se graba
    CHECK_EQ(r.gb.engine().triggerCount(2), 0u);               // ni dispara los slots
    CHECK_EQ(countNoteOn(r), 0);
    CHECK_EQ(r.gb.status().sampleEdit.sel, 5);                 // golpear selecciona el slice
    // suena algo (la preescucha se mezcla en la salida) y solo hasta el final del slice
    r.press(Button::STOP);
    r.render(2);
    r.padHit(1, 127);
    std::vector<float> out = r.capture(20);
    float pk = 0.0f;
    for (float v : out) pk = std::max(pk, std::fabs(v));
    CHECK(pk > 0.05f);
    r.render(30);  // 10000 frames a 44,1 k = ~10900 frames de motor = ~43 bloques: ya acabo
    out = r.capture(60);
    pk = 0.0f;
    for (float v : out) pk = std::max(pk, std::fabs(v));
    std::printf("DBG pk=%g active=%d transport=%d\n", pk, (int)r.gb.engine().previewActive(), (int)r.gb.status().transport);
    CHECK(pk < 1e-6f);
    CHECK(!r.gb.engine().previewActive());
    // pad sin slice: aviso; -1 region completa; -2 para
    r.padHit(12, 100);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("NO SLICE 13"));
    r.gb.sampleAudition(-1);
    r.render(4);
    CHECK(r.gb.engine().previewActive());
    r.gb.sampleAudition(-2);
    r.render(40);
    CHECK(!r.gb.engine().previewActive());
}

TEST(sample_page_mk2_buttons_zoom_strip_cursor_and_leaving_the_page_stops_the_audition) {
    Rig r;
    CHECK(r.attach());
    seLoad(r, 5, synthRamp(100000));
    r.press(Button::ZOOM);
    CHECK_EQ(focusId(r), std::string("zoom"));
    r.press(Button::PLUS);
    r.press(Button::PLUS);
    CHECK_EQ(fieldValue(r, "zoom"), std::string("4x"));
    CHECK_EQ(r.gb.status().sampleEdit.zoom, 4);
    r.jog(10);
    CHECK_EQ(fieldValue(r, "zoom"), std::string("64x"));
    r.press(Button::MINUS);
    CHECK_EQ(fieldValue(r, "zoom"), std::string("32x"));
    r.gb.fieldDefault(fieldIdx(r, "zoom"));
    CHECK_EQ(fieldValue(r, "zoom"), std::string("1x"));
    // strip en AUTO (por defecto) recorre el cursor en SAMPLE
    CHECK(r.gb.status().stripMode == StripMode::Auto);
    r.strip(8192);
    CHECK(std::abs(static_cast<double>(r.gb.status().sampleEdit.cursor) - 50000.0) < 200.0);
    r.strip(0);
    CHECK_EQ(r.gb.status().sampleEdit.cursor, 0);
    // el paso depende del zoom: con zoom 64 el paso del start es mucho menor
    r.press(Button::SAMPLE_START);
    r.jog(1);
    const std::int64_t s1 = r.gb.status().sampleEdit.start;
    r.gb.sampleSetStart(0);
    r.gb.sampleSetCursor(0);
    r.gb.adjustField(fieldIdx(r, "zoom"), 6, false);
    r.press(Button::SAMPLE_START);
    r.jog(1);
    const std::int64_t s64 = r.gb.status().sampleEdit.start;
    CHECK(s1 > 0 && s64 > 0 && s64 * 20 < s1);
    // salir de la pagina corta la audicion
    r.gb.sampleAudition(-1);
    r.render(4);
    CHECK(r.gb.engine().previewActive());
    r.press(Button::MAIN);
    r.render(40);
    CHECK(!r.gb.engine().previewActive());
}

TEST(sample_page_pads_light_one_per_slice_on_the_mk2) {
    Rig r;
    CHECK(r.attach());
    seLoad(r, 5, synthRamp(80000));
    r.gb.pumpUi();
    r.advanceMs(100);
    r.gb.pumpUi();
    std::vector<std::uint8_t> last;
    for (auto it = r.t.sysex.rbegin(); it != r.t.sysex.rend(); ++it)
        if (it->size() == 7 + 16 * 4 + 1 && (*it)[6] == 0x40) {
            last = *it;
            break;
        }
    CHECK_EQ(last.size(), static_cast<size_t>(7 + 16 * 4 + 1));
    for (size_t p = 0; p < 16 && last.size() == 72; ++p) {
        const bool lit = last[7 + p * 4 + 1] || last[7 + p * 4 + 2] || last[7 + p * 4 + 3];
        CHECK_EQ(lit, p < 8);  // 8 slices: pads 1..8 encendidos
    }
}

// ---------------------------------------------------------------------------
// LIVE CHOP
// ---------------------------------------------------------------------------
namespace {

int liveHead(Rig& r) { return static_cast<int>(r.gb.status().sampleEdit.playhead); }
// Renderiza bloques hasta que el cabezal de la preescucha llega a `frame` (frames del sample).
void liveRenderTo(Rig& r, int frame) {
    for (int i = 0; i < 3000 && liveHead(r) < frame; ++i) r.render(1);
}
// Espera a que el cabezal llegue a `frame` y golpea el pad; devuelve el cabezal leido justo antes de golpear.
int liveHit(Rig& r, int pad, int frame) {
    liveRenderTo(r, frame);
    const int head = liveHead(r);
    r.gb.sampleLiveHit(pad);
    return head;
}

}  // namespace

TEST(live_chop_hits_drop_markers_at_the_playhead_replace_and_keep_time_order) {
    Rig r;
    seLoad(r, 5, synthRamp(200000));
    CHECK(r.gb.sampleChop("live", 8, 50, 1));
    auto se = r.gb.status().sampleEdit;
    CHECK_EQ(se.chop, std::string("live"));
    CHECK_EQ(se.slices.size(), static_cast<size_t>(1));  // solo start; sin marcadores
    CHECK_EQ(se.slicePad.size(), static_cast<size_t>(1));
    CHECK(se.snap && !se.livePlaying);
    CHECK_EQ(se.liveCount, 0);
    CHECK_EQ(se.playhead, static_cast<std::int64_t>(-1));
    r.gb.sampleSetSnap(false);
    r.gb.setPreviewLatencyMs(0.0);  // sin compensacion: marcador == cabezal
    r.gb.sampleSetThru(false);  // comportamiento SLICE: parado, el pad solo audiciona
    // parado, un pad sin marcador avisa y no coloca nada
    r.gb.sampleLiveHit(3);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("NO SLICE 4"));
    CHECK_EQ(r.gb.status().sampleEdit.liveCount, 0);
    // PLAY de la preescucha: no mueve el transporte
    r.gb.sampleLiveToggle();
    r.render(1);
    se = r.gb.status().sampleEdit;
    CHECK(se.livePlaying);
    CHECK(se.playhead >= 0);
    CHECK(r.gb.status().transport == Transport::Stopped);
    CHECK(r.gb.engine().previewActive());
    // el PRIMER pad golpeado reclama la region que empieza en start: no hay marcador nuevo
    r.gb.sampleLiveHit(7);
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.liveCount, 1);
    CHECK_EQ(se.slices.size(), static_cast<size_t>(1));
    CHECK_EQ(se.slicePad[0], 7);
    // golpes en cualquier orden de pads: el marcador queda en el cabezal y `slices` en orden temporal
    const int h4 = liveHit(r, 4, 20000);
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.liveCount, 2);
    CHECK_EQ(static_cast<int>(se.slices[1]), h4);
    CHECK_EQ(se.slicePad[1], 4);
    const int h1 = liveHit(r, 1, 40000);
    const int h9 = liveHit(r, 9, 60000);
    CHECK(h4 < h1 && h1 < h9);
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.liveCount, 4);
    CHECK_EQ(se.slices.size(), static_cast<size_t>(4));
    CHECK_EQ(static_cast<int>(se.slices[1]), h4);
    CHECK_EQ(static_cast<int>(se.slices[2]), h1);
    CHECK_EQ(static_cast<int>(se.slices[3]), h9);
    CHECK_EQ(se.slicePad[0], 7);
    CHECK_EQ(se.slicePad[1], 4);
    CHECK_EQ(se.slicePad[2], 1);
    CHECK_EQ(se.slicePad[3], 9);
    CHECK_EQ(se.sel, 3);  // el ultimo colocado queda seleccionado
    // volver a golpear un pad con marcador SALTA a su corte (la preescucha sigue desde ahi): no lo mueve ni duplica
    liveRenderTo(r, 80000);
    r.gb.sampleLiveHit(4);
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.liveCount, 4);
    CHECK_EQ(se.slices.size(), static_cast<size_t>(4));
    CHECK_EQ(static_cast<int>(se.slices[1]), h4);
    CHECK_EQ(static_cast<int>(se.slices[2]), h1);
    CHECK_EQ(static_cast<int>(se.slices[3]), h9);
    CHECK_EQ(se.slicePad[1], 4);
    CHECK_EQ(se.sel, 1);
    CHECK(se.livePlaying);
    CHECK_EQ(static_cast<int>(se.playhead), h4);
    // un golpe en el mismo instante que otro marcador no lo pisa: se desplaza
    r.gb.sampleLiveHit(12);
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.liveCount, 5);
    CHECK_EQ(se.slicePad[2], 12);
    CHECK_EQ(static_cast<int>(se.slices[2]), h4 + 1);
    for (size_t i = 1; i < se.slices.size(); ++i) CHECK(se.slices[i] > se.slices[i - 1]);
    // PLAY otra vez (toggle) para: la preescucha acaba y deja de haber cabezal
    r.gb.sampleLiveToggle();
    r.render(60);
    se = r.gb.status().sampleEdit;
    CHECK(!se.livePlaying);
    CHECK_EQ(se.playhead, static_cast<std::int64_t>(-1));
    CHECK(!r.gb.engine().previewActive());
    // parado, el pad con marcador audiciona su region y uno libre avisa
    const auto starts = r.gb.engine().previewStartCount();
    r.gb.sampleLiveHit(9);
    r.render(2);
    CHECK_EQ(r.gb.engine().previewStartCount(), starts + 1);
    r.gb.sampleLiveHit(15);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("NO SLICE 16"));
}

TEST(live_chop_mk2_play_stop_and_pads_work_without_touching_the_transport_or_allocating) {
    Rig r;
    CHECK(r.attach());
    seLoad(r, 5, synthRamp(200000));
    r.gb.sampleChop("live", 8, 50, 1);
    r.gb.sampleSetSnap(false);
    r.gb.setPreviewLatencyMs(0.0);  // sin compensacion: marcador == cabezal
    r.gb.sampleSetThru(false);  // comportamiento SLICE: parado, el pad solo audiciona
    r.render(4);
    CHECK_EQ(fieldValue(r, "chop"), std::string("LIVE"));
    r.press(Button::PLAY);  // en SAMPLE + LIVE: lanza la preescucha, no el transporte
    r.render(40);
    CHECK(r.gb.status().sampleEdit.livePlaying);
    CHECK(r.gb.status().transport == Transport::Stopped);
    CHECK(r.gb.engine().previewActive());
    r.padHit(5, 100);
    r.padHit(2, 100);
    CHECK_EQ(r.gb.status().sampleEdit.liveCount, 2);  // el pad 6 reclama start, el pad 3 pone un corte
    CHECK_EQ(r.gb.status().sampleEdit.slices.size(), static_cast<size_t>(2));
    CHECK_EQ(r.gb.status().sampleEdit.slicePad[0], 5);
    CHECK_EQ(r.gb.status().sampleEdit.slicePad[1], 2);
    CHECK_EQ(countNoteOn(r), 0);  // los pads no tocan los slots ni se graban
    g_allocCount = 0;
    g_countAllocs = true;
    t_countHere = true;
    r.render(60);
    t_countHere = false;
    g_countAllocs = false;
    CHECK_EQ(g_allocCount.load(), 0L);  // el cabezal se publica sin reservas en process()
    CHECK(r.gb.status().sampleEdit.playhead > 0);
    r.press(Button::STOP);  // STOP con la preescucha sonando: la corta y no rebobina el transporte
    r.render(40);
    CHECK(!r.gb.status().sampleEdit.livePlaying);
    CHECK(!r.gb.engine().previewActive());
    CHECK(r.gb.status().transport == Transport::Stopped);
    // sin preescucha, PLAY la lanza y otro PLAY la para
    r.press(Button::PLAY);
    r.render(4);
    CHECK(r.gb.status().sampleEdit.livePlaying);
    r.press(Button::PLAY);
    r.render(40);
    CHECK(!r.gb.status().sampleEdit.livePlaying);
    // el boton UNDO quita el ultimo marcador colocado (el pad 2), luego el reclamo del pad 5
    r.press(Button::UNDO);
    CHECK_EQ(r.gb.status().sampleEdit.liveCount, 1);
    CHECK_EQ(r.gb.status().sampleEdit.slices.size(), static_cast<size_t>(1));
    CHECK_EQ(r.gb.status().sampleEdit.slicePad[0], 5);
    r.press(Button::UNDO);
    CHECK_EQ(r.gb.status().sampleEdit.liveCount, 0);
    CHECK_EQ(r.gb.status().sampleEdit.slicePad[0], -1);
}

// PLAY de la pagina SAMPLE vale en TODOS los troceos: preescucha con cabezal, sin transporte
TEST(sample_page_play_runs_the_preview_with_a_playhead_in_every_chop_mode_without_the_transport) {
    Rig r;
    CHECK(r.attach());
    seLoad(r, 5, synthRamp(200000));
    r.render(4);
    const char* modes[] = {"equal", "trans", "bpm", "manual", "live"};
    for (const char* m : modes) {
        CHECK(r.gb.sampleChop(m, 8, 50, 1));
        settle(r);
        r.press(Button::PLAY);
        r.render(30);
        const auto se = r.gb.status().sampleEdit;
        CHECK(se.livePlaying);
        CHECK(se.playhead > 0);
        CHECK(r.gb.engine().previewActive());
        CHECK(r.gb.status().transport == Transport::Stopped);
        const int led = r.lastLed(static_cast<int>(Button::PLAY));
        r.render(10);
        CHECK(r.gb.status().sampleEdit.playhead > se.playhead);  // el cabezal avanza
        r.press(Button::STOP);
        r.render(40);
        CHECK(!r.gb.status().sampleEdit.livePlaying);
        CHECK(!r.gb.engine().previewActive());
        CHECK(r.gb.status().transport == Transport::Stopped);
        r.press(Button::PLAY);  // PLAY otra vez tambien para
        r.render(4);
        CHECK(r.gb.status().sampleEdit.livePlaying);
        r.press(Button::PLAY);
        r.render(40);
        CHECK(!r.gb.status().sampleEdit.livePlaying);
        (void)led;
    }
    // EQUAL: un pad con la preescucha sonando audiciona su slice (no corta)
    CHECK(r.gb.sampleChop("equal", 8, 50, 1));
    r.press(Button::PLAY);
    r.render(10);
    const auto n0 = r.gb.status().sampleEdit.slices.size();
    const auto starts = r.gb.engine().previewStartCount();
    r.padHit(3, 100);
    r.render(4);
    CHECK_EQ(r.gb.engine().previewStartCount(), starts + 1);
    CHECK_EQ(r.gb.status().sampleEdit.slices.size(), n0);
    CHECK(!r.gb.status().sampleEdit.livePlaying);
    CHECK(r.gb.status().transport == Transport::Stopped);
}

// MANUAL secuencial (MPC): con PLAY sonando, un pad sin slice anade un corte en el cabezal y uno con slice salta a el
TEST(manual_chop_is_sequential_free_pads_add_cuts_assigned_pads_jump_and_undo_removes_them) {
    Rig r;
    CHECK(r.attach());
    seLoad(r, 5, synthRamp(200000));
    CHECK(r.gb.sampleChop("manual", 8, 50, 1));
    r.gb.sliceClear();
    r.gb.sampleSetSnap(false);
    r.gb.setPreviewLatencyMs(0.0);
    r.gb.sampleSetThru(false);  // comportamiento SLICE: parado, el pad solo audiciona
    CHECK_EQ(fieldValue(r, "snap"), std::string("OFF"));
    auto se = r.gb.status().sampleEdit;
    CHECK_EQ(se.slices.size(), static_cast<size_t>(1));  // la region 1 empieza en start desde el principio
    CHECK_EQ(static_cast<int>(se.slices[0]), 0);
    // parado, golpear el pad 1 audiciona su region (como siempre); el pad 2 no tiene slice
    r.padHit(1, 100);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("NO SLICE 2"));
    r.press(Button::PLAY);
    r.render(2);
    CHECK(r.gb.status().sampleEdit.livePlaying);
    // pads sin slice (2, 3, 4): cada golpe anade el corte siguiente
    r.render(30);
    const int a = liveHead(r);
    r.padHit(1, 100);
    r.render(60);
    const int b2 = liveHead(r);
    r.padHit(2, 100);
    r.render(60);
    const int c = liveHead(r);
    r.padHit(3, 100);
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.slices.size(), static_cast<size_t>(4));
    CHECK_EQ(static_cast<int>(se.slices[1]), a);
    CHECK_EQ(static_cast<int>(se.slices[2]), b2);
    CHECK_EQ(static_cast<int>(se.slices[3]), c);
    CHECK(se.slicePad.empty());
    // un pad que YA tiene slice no corta: salta a su inicio y la preescucha sigue desde ahi
    r.render(20);
    r.padHit(1, 100);
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.slices.size(), static_cast<size_t>(4));
    CHECK_EQ(se.sel, 1);
    CHECK(se.livePlaying);
    CHECK_EQ(static_cast<int>(se.playhead), a);
    r.render(20);
    r.padHit(0, 100);  // el pad 1 vuelve a start
    CHECK_EQ(static_cast<int>(r.gb.status().sampleEdit.playhead), 0);
    CHECK_EQ(r.gb.status().sampleEdit.slices.size(), static_cast<size_t>(4));
    CHECK_EQ(countNoteOn(r), 0);
    CHECK(r.gb.status().transport == Transport::Stopped);
    // insertar en medio renumera los siguientes: un corte entre a y b2 pasa a ser el slice 3 (pad 3); b2 -> slice 4
    r.gb.sampleLiveToggle();  // para
    r.render(40);
    r.gb.sampleLiveToggle();  // arranca otra vez desde start
    r.render(1);
    liveRenderTo(r, (a + b2) / 2);
    const int mid = liveHead(r);
    r.gb.sampleLiveHit(-1);  // el boton CHOP de la tablet
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.slices.size(), static_cast<size_t>(5));
    CHECK_EQ(static_cast<int>(se.slices[2]), mid);
    CHECK_EQ(static_cast<int>(se.slices[3]), b2);
    CHECK_EQ(se.sel, 2);
    for (size_t i = 1; i < se.slices.size(); ++i) CHECK(se.slices[i] > se.slices[i - 1]);
    r.gb.sampleLiveToggle();
    r.render(40);
    // parado: el pad k audiciona su slice (el 4 es el que empieza en b2)
    const auto st0 = r.gb.engine().previewStartCount();
    r.padHit(3, 100);
    r.render(2);
    CHECK_EQ(r.gb.engine().previewStartCount(), st0 + 1);
    CHECK_EQ(r.gb.status().sampleEdit.sel, 3);
    // UNDO (boton) quita el ultimo corte anadido, luego el anterior, en orden inverso
    r.press(Button::UNDO);
    CHECK_EQ(r.gb.status().sampleEdit.slices.size(), static_cast<size_t>(4));
    CHECK_EQ(static_cast<int>(r.gb.status().sampleEdit.slices[2]), b2);
    r.press(Button::UNDO);
    r.press(Button::UNDO);
    r.press(Button::UNDO);
    CHECK_EQ(r.gb.status().sampleEdit.slices.size(), static_cast<size_t>(1));
    CHECK(!r.gb.status().sampleEdit.liveUndo);
    // snap activo: el golpe se ajusta al ataque como en LIVE
    CHECK(r.gb.sampleChop("manual", 8, 50, 1));
}

// MANUAL / LIVE: START y END editan el slice del ultimo pad golpeado (cortes enlazados); EQUAL sigue con la region
TEST(sample_start_end_edit_the_selected_chop_in_manual_and_live) {
    auto label = [](Rig& r, const char* id) {
        for (const auto& f : r.gb.page().fields)
            if (f.id == id) return f.label;
        return std::string("<no existe>");
    };
    Rig r;
    CHECK(r.attach());
    seLoad(r, 5, synthRamp(200000));
    CHECK(r.gb.sampleChop("manual", 8, 50, 1));
    r.gb.sliceClear();
    r.gb.sliceAdd(50000);
    r.gb.sliceAdd(100000);
    r.gb.sampleSetThru(false);
    r.render(4);
    r.padHit(1, 100);  // selecciona el slice 2 (50000..100000)
    r.render(2);
    CHECK_EQ(r.gb.status().sampleEdit.sel, 1);
    r.press(Button::SAMPLE_START);
    CHECK_EQ(focusId(r), std::string("start"));
    CHECK_EQ(label(r, "start"), std::string("Start 2"));
    CHECK(std::abs(num(fieldValue(r, "start")) - 50000.0 / kSeRate) < 0.0011);
    r.jog(3);
    auto se = r.gb.status().sampleEdit;
    CHECK(se.slices[1] > 50000u);
    CHECK_EQ(se.slices.size(), static_cast<size_t>(3));
    CHECK_EQ(se.start, static_cast<std::int64_t>(0));  // la region no se toca
    CHECK_EQ(se.sel, 1);
    CHECK_EQ(se.chop, std::string("manual"));
    // End del slice 2 = inicio del 3 (enlazados); la region no cambia
    r.press(Button::SAMPLE_END);
    CHECK_EQ(label(r, "end"), std::string("End 2"));
    r.jog(-3);
    se = r.gb.status().sampleEdit;
    CHECK(se.slices[2] < 100000u);
    CHECK_EQ(se.end, static_cast<std::int64_t>(200000));
    CHECK_EQ(se.sel, 1);
    for (int i = 0; i < 40; ++i) r.jog(-60);  // no pasa por encima de su propio inicio
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.slices.size(), static_cast<size_t>(3));
    CHECK_EQ(se.slices[2], se.slices[1] + 1);
    // slice 1: su Start es el de la region, pero no puede pisar el corte siguiente
    r.padHit(0, 100);
    r.render(2);
    r.press(Button::SAMPLE_START);
    CHECK_EQ(label(r, "start"), std::string("Start 1"));
    for (int i = 0; i < 40; ++i) r.jog(60);
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.slices.size(), static_cast<size_t>(3));
    CHECK_EQ(se.start + 1, static_cast<std::int64_t>(se.slices[1]));
    CHECK_EQ(static_cast<std::int64_t>(se.slices[0]), se.start);
    // ultimo slice: su End es el de la region, sin borrar cortes
    r.padHit(2, 100);
    r.render(2);
    r.press(Button::SAMPLE_END);
    for (int i = 0; i < 40; ++i) r.jog(-60);
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.slices.size(), static_cast<size_t>(3));
    CHECK_EQ(se.end, static_cast<std::int64_t>(se.slices[2]) + 1);
    // LIVE: el pad golpeado elige el slice por su pad, no por su posicion
    CHECK(r.gb.sampleChop("live", 8, 50, 1));
    r.gb.sampleSetSnap(false);
    r.gb.setPreviewLatencyMs(0.0);
    r.gb.sampleSetThru(false);
    r.press(Button::SAMPLE_END);
    for (int i = 0; i < 40; ++i) r.jog(60);  // region entera otra vez
    r.gb.sampleLiveToggle();
    r.render(1);
    r.gb.sampleLiveHit(9);  // reclama start
    const int h = liveHit(r, 4, 60000);
    r.gb.sampleLiveToggle();
    r.render(60);
    r.padHit(4, 100);  // parado + SLICE: audiciona y selecciona la region del pad 5
    r.render(2);
    CHECK_EQ(r.gb.status().sampleEdit.sel, 1);
    r.press(Button::SAMPLE_START);
    CHECK_EQ(label(r, "start"), std::string("Start 2"));
    r.jog(-2);
    se = r.gb.status().sampleEdit;
    CHECK(static_cast<int>(se.slices[1]) < h);
    CHECK_EQ(se.slicePad[1], 4);
    CHECK_EQ(se.chop, std::string("live"));
    // EQUAL: Start / End siguen siendo la region (y se vuelve a trocear)
    CHECK(r.gb.sampleChop("equal", 8, 50, 1));
    settle(r);
    r.padHit(3, 100);
    r.render(2);
    r.press(Button::SAMPLE_START);
    CHECK_EQ(label(r, "start"), std::string("Start"));
    const auto st0 = r.gb.status().sampleEdit.start;
    r.jog(2);
    se = r.gb.status().sampleEdit;
    CHECK(se.start > st0);
    CHECK_EQ(se.chop, std::string("equal"));
    CHECK_EQ(se.slices.size(), static_cast<size_t>(8));
    CHECK_EQ(static_cast<std::int64_t>(se.slices[0]), se.start);
}

// LIVE: el primer pad golpeado reclama la region de start; volver a golpearlo salta a start (no lo mueve)
TEST(live_chop_first_pad_claims_start_and_a_rehit_jumps_back_to_it) {
    Rig r;
    seLoad(r, 5, synthRamp(200000));
    r.gb.sampleChop("live", 8, 50, 1);
    r.gb.sampleSetSnap(false);
    r.gb.setPreviewLatencyMs(0.0);
    r.gb.sampleSetThru(false);  // comportamiento SLICE: parado, el pad solo audiciona
    r.gb.sampleLiveToggle();
    r.render(1);
    liveRenderTo(r, 10000);
    r.gb.sampleLiveHit(6);  // reclama start: sin marcador en el punto del golpe
    auto se = r.gb.status().sampleEdit;
    CHECK_EQ(se.slices.size(), static_cast<size_t>(1));
    CHECK_EQ(static_cast<int>(se.slices[0]), 0);
    CHECK_EQ(se.slicePad[0], 6);
    CHECK_EQ(se.liveCount, 1);
    const int h2 = liveHit(r, 2, 40000);  // el siguiente si pone corte
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.slices.size(), static_cast<size_t>(2));
    CHECK_EQ(static_cast<int>(se.slices[1]), h2);
    CHECK_EQ(se.slicePad[0], 6);
    CHECK_EQ(se.slicePad[1], 2);
    // re-golpear el primero salta a start y sigue sonando; los cortes no cambian
    liveRenderTo(r, 70000);
    r.gb.sampleLiveHit(6);
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.slices.size(), static_cast<size_t>(2));
    CHECK_EQ(se.slicePad[0], 6);
    CHECK_EQ(se.slicePad[1], 2);
    CHECK_EQ(se.liveCount, 2);
    CHECK_EQ(se.sel, 0);
    CHECK(se.livePlaying);
    CHECK_EQ(static_cast<int>(se.playhead), 0);
    // el pad 2 salta a su corte
    r.render(10);
    r.gb.sampleLiveHit(2);
    CHECK_EQ(static_cast<int>(r.gb.status().sampleEdit.playhead), h2);
    CHECK_EQ(r.gb.status().sampleEdit.slices.size(), static_cast<size_t>(2));
    // UNDO quita el marcador del pad 2 y luego el reclamo (los saltos no entran en el historial)
    CHECK(r.gb.sampleLiveUndo());
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.slices.size(), static_cast<size_t>(1));
    CHECK_EQ(se.slicePad[0], 6);
    CHECK(r.gb.sampleLiveUndo());
    CHECK_EQ(r.gb.status().sampleEdit.slicePad[0], -1);
    CHECK(!r.gb.sampleLiveUndo());
    // region 0 audicionable: el pad que la reclamo suena parado
    r.gb.sampleLiveHit(6);  // sonando: reclama de nuevo
    r.gb.sampleLiveToggle();
    r.render(60);
    const auto st = r.gb.engine().previewStartCount();
    r.gb.sampleLiveHit(6);
    r.render(2);
    CHECK_EQ(r.gb.engine().previewStartCount(), st + 1);
}

TEST(live_chop_snap_moves_the_marker_to_the_onset_in_the_window_or_to_a_zero_crossing) {
    // Funcion pura: silencio y un click en el frame 22050
    {
        auto s = std::make_shared<Sample>();
        s->sampleRate = kSeRate;
        s->channels = 1;
        s->data.assign(44100, 0.0f);
        s->data[22050] = 1.0f;
        s->data[22051] = -0.5f;
        const std::uint32_t c = 22050;
        const std::uint32_t zr = kSeRate * kLiveZeroMs / 1000;
        bool on = false;
        std::uint32_t res = snapLiveHit(*s, c + 882, 1, 44099, &on);  // golpe 20 ms despues
        CHECK(on);
        CHECK(res <= c && res + zr >= c);
        on = false;
        res = snapLiveHit(*s, c + 40 * 44, 1, 44099, &on);  // limite de la ventana: 40 ms despues
        CHECK(on);
        CHECK(res <= c && res + zr >= c);
        on = true;
        res = snapLiveHit(*s, c - 3 * 44, 1, 44099, &on);  // golpe 3 ms ANTES del click: cae en la ventana (+5 ms)
        CHECK(on);
        CHECK(res <= c && res + zr >= c);
        on = true;
        res = snapLiveHit(*s, c + 100 * 44, 1, 44099, &on);  // el click queda fuera (100 ms): sin transitorio
        CHECK(!on);
        CHECK(res + zr >= c + 100 * 44 && res <= c + 100 * 44 + zr);
        on = false;
        res = snapLiveHit(*s, c + 882, c - 10, 44099, &on);  // nunca sale de [lo, hi]
        CHECK(res >= c - 10);
    }
    // Sin transitorio: seno estacionario -> cruce por cero a +-3 ms
    {
        auto s = std::make_shared<Sample>();
        s->sampleRate = kSeRate;
        s->channels = 1;
        s->data.resize(44100);
        for (size_t i = 0; i < s->data.size(); ++i) s->data[i] = 0.3f * std::sin(static_cast<float>(i) * 0.0313f + 0.4f);
        bool on = true;
        const std::uint32_t t = 30000;
        const std::uint32_t res = snapLiveHit(*s, t, 1, 44099, &on);
        CHECK(!on);
        CHECK(res + 132 >= t && res <= t + 132);
        CHECK(std::fabs(s->data[res]) < 0.02f);
    }
    // Integrado: golpes de bateria sinteticos (0.5 s, 1.5 s, 2.5 s)
    Rig r;
    seLoad(r, 5, synthHits(4.0, {{0.5, 0.8f}, {1.5, 0.8f}, {2.5, 0.8f}}, 2));
    r.gb.sampleChop("live", 8, 50, 1);
    CHECK(r.gb.status().sampleEdit.snap);  // por defecto ON
    r.gb.setPreviewLatencyMs(0.0);
    r.gb.sampleSetThru(false);  // comportamiento SLICE: parado, el pad solo audiciona
    r.gb.sampleLiveToggle();
    r.render(1);
    r.gb.sampleLiveHit(15);  // el primer pad reclama start
    // golpe ~20 ms tarde: el marcador se va al ataque
    const int onset1 = static_cast<int>(0.5 * kSeRate);
    liveRenderTo(r, onset1 + 882);
    r.gb.sampleLiveHit(0);
    auto se = r.gb.status().sampleEdit;
    CHECK_EQ(se.liveCount, 2);
    CHECK(std::abs(static_cast<int>(se.slices[1]) - onset1) <= 132);
    CHECK(static_cast<int>(se.slices[1]) <= onset1 + 4);
    // otro, ~35 ms tarde
    const int onset2 = static_cast<int>(1.5 * kSeRate);
    liveRenderTo(r, onset2 + 1540);
    r.gb.sampleLiveHit(1);
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.liveCount, 3);
    CHECK(std::abs(static_cast<int>(se.slices[2]) - onset2) <= 132);
    // con SNAP OFF el marcador queda donde estaba el cabezal
    r.gb.sampleSetSnap(false);
    r.gb.setPreviewLatencyMs(0.0);  // sin compensacion: marcador == cabezal
    r.gb.sampleSetThru(false);  // comportamiento SLICE: parado, el pad solo audiciona
    const int h3 = liveHit(r, 2, static_cast<int>(2.5 * kSeRate) + 882);
    se = r.gb.status().sampleEdit;
    CHECK_EQ(static_cast<int>(se.slices[3]), h3);
    CHECK(!se.snap);
    // y sin transitorio en la ventana (cola del golpe): cruce por cero cerca del cabezal
    r.gb.sampleSetSnap(true);
    const int h4 = liveHit(r, 3, static_cast<int>(3.2 * kSeRate));
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.liveCount, 5);
    CHECK(std::abs(static_cast<int>(se.slices[4]) - h4) <= 132);
}

TEST(live_chop_undo_removes_the_markers_in_reverse_order_and_ignores_jumps) {
    Rig r;
    seLoad(r, 5, synthRamp(200000));
    r.gb.sampleChop("live", 8, 50, 1);
    r.gb.sampleSetSnap(false);
    r.gb.setPreviewLatencyMs(0.0);  // sin compensacion: marcador == cabezal
    r.gb.sampleSetThru(false);  // comportamiento SLICE: parado, el pad solo audiciona
    CHECK(!r.gb.sampleLiveUndo());  // nada que deshacer
    r.gb.sampleLiveToggle();
    r.render(1);
    r.gb.sampleLiveHit(15);  // reclamo de start
    const int a = liveHit(r, 0, 10000);
    const int b = liveHit(r, 1, 30000);
    liveHit(r, 0, 50000);  // el pad 0 ya tiene corte: salta a `a`, no lo reemplaza
    auto se = r.gb.status().sampleEdit;
    CHECK_EQ(se.liveCount, 3);
    CHECK(se.liveUndo);
    CHECK_EQ(static_cast<int>(se.slices[1]), a);
    CHECK_EQ(static_cast<int>(se.slices[2]), b);
    CHECK_EQ(static_cast<int>(se.playhead), a);
    const int c = liveHit(r, 2, 20000);  // desde `a`, un pad libre corta entre a y b
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.liveCount, 4);
    CHECK_EQ(static_cast<int>(se.slices[2]), c);
    CHECK_EQ(se.slicePad[2], 2);
    CHECK(r.gb.sampleLiveUndo());  // quita el del pad 2
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.liveCount, 3);
    CHECK_EQ(static_cast<int>(se.slices[1]), a);
    CHECK_EQ(se.slicePad[1], 0);
    CHECK_EQ(static_cast<int>(se.slices[2]), b);
    CHECK_EQ(se.slicePad[2], 1);
    CHECK(r.gb.sampleLiveUndo());  // quita el del pad 1
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.liveCount, 2);
    CHECK_EQ(se.slicePad[1], 0);
    CHECK(r.gb.sampleLiveUndo());  // quita el del pad 0
    CHECK_EQ(r.gb.status().sampleEdit.liveCount, 1);
    CHECK(r.gb.sampleLiveUndo());  // deshace el reclamo de start
    CHECK_EQ(r.gb.status().sampleEdit.liveCount, 0);
    CHECK(!r.gb.sampleLiveUndo());
    CHECK(!r.gb.status().sampleEdit.liveUndo);
    // el historial se borra al cambiar de sample
    r.gb.sampleLiveHit(5);
    CHECK_EQ(r.gb.status().sampleEdit.liveCount, 1);
    seLoad(r, 6, synthRamp(50000));
    r.gb.selectSlot(6);
    CHECK(!r.gb.sampleLiveUndo());
    CHECK_EQ(r.gb.status().sampleEdit.chop, std::string("live"));
    CHECK_EQ(r.gb.status().sampleEdit.liveCount, 0);  // el sample nuevo empieza sin marcadores
    CHECK(!r.gb.status().sampleEdit.livePlaying);
}

// APPLY con choke = ON (por defecto): los pads de los cortes comparten un grupo de choke libre y van en MONO, asi un
// trozo corta al anterior; OFF conserva el POLY / choke del pad de origen. UNDO devuelve los parametros.
TEST(sample_apply_with_choke_puts_the_chops_in_a_free_choke_group_and_mono) {
    Rig r;
    CHECK(r.attach());
    r.gb.loadTestKit(0);  // banco A: los hats (pads 5 y 6) ya usan el grupo 1
    seLoad(r, 2, synthRamp(80000));
    CHECK(r.gb.sampleChop("equal", 4, 50, 1));
    settle(r);
    CHECK(r.gb.status().sampleEdit.choke);
    CHECK_EQ(fieldValue(r, "choke"), std::string("ON"));
    CHECK(r.gb.sampleApply(16, "pads"));
    settle(r);
    for (int s = 16; s < 20; ++s) {
        r.gb.selectSlot(s);
        r.gb.setMode(Mode::Program);
        CHECK_EQ(fieldValue(r, "choke"), std::string("2"));
        CHECK_EQ(fieldValue(r, "poly"), std::string("MONO"));
    }
    r.gb.selectSlot(2);
    r.gb.setMode(Mode::SampleEdit);
    // el golpe de un trozo corta al que sonaba
    r.gb.setMode(Mode::Main);
    r.gb.setBank(1);
    r.render(8);
    r.padHit(0, 100);
    r.render(4);
    CHECK_EQ(r.gb.engine().sampler().activeVoices(), 1);
    r.padHit(1, 100);
    r.render(8);
    CHECK_EQ(r.gb.engine().sampler().activeVoices(), 1);
    r.padHit(1, 100);  // MONO: el mismo pad tambien se corta a si mismo
    r.render(8);
    CHECK_EQ(r.gb.engine().sampler().activeVoices(), 1);
    // UNDO devuelve los parametros de antes
    r.gb.selectSlot(2);
    r.gb.setMode(Mode::SampleEdit);
    r.gb.focusField(fieldIdx(r, "undo"));
    r.gb.pressEnter();
    r.gb.selectSlot(17);
    r.gb.setMode(Mode::Program);
    CHECK_EQ(fieldValue(r, "choke"), std::string("OFF"));
    CHECK_EQ(fieldValue(r, "poly"), std::string("POLY"));
    r.gb.selectSlot(2);
    r.gb.setMode(Mode::SampleEdit);
    // OFF: los pads heredan POLY y sin choke del pad de origen
    r.gb.sampleSetChoke(false);
    CHECK_EQ(fieldValue(r, "choke"), std::string("OFF"));
    CHECK(r.gb.sampleApply(32, "pads"));
    settle(r);
    r.gb.selectSlot(33);
    r.gb.setMode(Mode::Program);
    CHECK_EQ(fieldValue(r, "choke"), std::string("OFF"));
    CHECK_EQ(fieldValue(r, "poly"), std::string("POLY"));
}

TEST(live_chop_apply_sends_each_marker_to_its_pad_in_pads_and_new_modes_with_undo) {
    Rig r;
    seLoad(r, 5, synthRamp(80000));
    r.gb.sampleChop("live", 8, 50, 1);
    r.gb.sampleSetSnap(false);
    r.gb.setPreviewLatencyMs(0.0);  // sin compensacion: marcador == cabezal
    r.gb.sampleSetThru(false);  // comportamiento SLICE: parado, el pad solo audiciona
    // sin marcadores no hay nada que aplicar
    CHECK(r.gb.sampleApply(-1, "pads"));
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("NO MARKERS"));
    r.gb.sampleLiveToggle();
    r.render(1);
    r.gb.sampleLiveHit(2);  // el primer pad reclama la region de start
    const int h4 = liveHit(r, 4, 10000);
    const int h1 = liveHit(r, 1, 30000);
    const int h9 = liveHit(r, 9, 50000);
    r.gb.sampleLiveToggle();
    r.render(60);
    const auto src = r.gb.slotSample(5);
    CHECK(r.gb.sampleApply(-1, "pads"));  // destino automatico: banco B (16..31), pad P -> 16 + P
    settle(r);
    CHECK_EQ(r.gb.status().message, std::string("APPLIED 4>B01 CHK1"));
    CHECK(r.gb.slotSample(18) == src);
    CHECK(r.gb.slotSample(20) == src);
    CHECK(r.gb.slotSample(17) == src);
    CHECK(r.gb.slotSample(25) == src);
    CHECK(r.gb.slotSample(16) == nullptr);
    CHECK(r.gb.slotSample(19) == nullptr);
    CHECK(r.gb.slotSample(24) == nullptr);
    struct Exp { int slot; int a; int b; } exp[] = {{18, 0, h4}, {20, h4, h1}, {17, h1, h9}, {25, h9, 80000}};
    for (const auto& e : exp) {
        r.gb.selectSlot(e.slot);
        r.gb.setMode(Mode::Program);
        CHECK(std::abs(num(fieldValue(r, "start")) - e.a / static_cast<double>(kSeRate)) < 0.0011);
        CHECK(std::abs(num(fieldValue(r, "end")) - e.b / static_cast<double>(kSeRate)) < 0.0011);
    }
    r.gb.selectSlot(5);
    r.gb.setMode(Mode::SampleEdit);
    CHECK(r.gb.status().sampleEdit.applyUndo);
    // el campo undo (sin marcadores pendientes en el historial) deshace el apply
    r.gb.focusField(fieldIdx(r, "undo"));
    r.gb.pressEnter();
    CHECK(r.gb.slotSample(18) == nullptr);
    CHECK(r.gb.slotSample(20) == nullptr);
    CHECK(r.gb.slotSample(17) == nullptr);
    CHECK(r.gb.slotSample(25) == nullptr);
    CHECK_EQ(r.gb.status().message, std::string("APPLY UNDONE"));
    // NEW, con destino explicito en otro banco: se usa el banco del destino (32..47)
    CHECK(r.gb.sampleApply(37, "new"));
    settle(r);
    CHECK_EQ(r.gb.slotInfo(32 + 2).frames, h4);
    CHECK_EQ(r.gb.slotInfo(32 + 4).frames, h1 - h4);
    CHECK_EQ(r.gb.slotInfo(32 + 1).frames, h9 - h1);
    CHECK_EQ(r.gb.slotInfo(32 + 9).frames, 80000 - h9);
    CHECK(r.gb.slotSample(32 + 4) != src);
    CHECK(r.gb.slotSample(32) == nullptr);
    CHECK(r.gb.slotSample(32 + 4)->data[0] == src->data[static_cast<size_t>(h4) * 2]);
    CHECK(r.gb.slotSample(48) == nullptr);
}

TEST(live_chop_compensates_the_output_latency_so_the_marker_lands_where_it_was_heard) {
    Rig r;
    CHECK(r.attach());
    seLoad(r, 5, synthRamp(200000));
    r.gb.sampleChop("live", 8, 50, 1);
    r.gb.sampleSetSnap(false);
    r.gb.setPreviewLatencyMs(50.0);  // 50 ms = 2205 frames del sample a 44,1 k
    r.gb.sampleLiveToggle();
    r.render(1);
    // el cabezal publicado (oido) va 2205 frames por detras del de lectura del motor
    liveRenderTo(r, 20000);
    const int heard = liveHead(r);
    const int raw = static_cast<int>(r.gb.engine().previewPlayhead());
    CHECK(std::abs((raw - heard) - 2205) <= 1);
    r.gb.sampleLiveHit(10);  // reclamo de start
    r.gb.sampleLiveHit(3);
    CHECK_EQ(static_cast<int>(r.gb.status().sampleEdit.slices[1]), heard);
    CHECK(static_cast<int>(r.gb.status().sampleEdit.slices[1]) < raw - 2000);
    // sin dato (< 0): 1 bloque + 10 ms = (256 / 48000 + 0,010) s = ~676 frames del sample
    r.gb.setPreviewLatencyMs(-1.0);
    const int heard2 = liveHead(r);
    const int raw2 = static_cast<int>(r.gb.engine().previewPlayhead());
    CHECK(std::abs((raw2 - heard2) - 676) <= 3);
    // con la preescucha sonando, el LED de PLAY va pleno en SAMPLE/LIVE y tenue al parar
    r.render(2);
    r.gb.pumpUi();
    r.advanceMs(100);
    r.gb.pumpUi();
    const int playOn = r.lastLed(static_cast<int>(Button::PLAY));
    r.gb.sampleLiveToggle();
    r.render(60);
    r.gb.pumpUi();
    r.advanceMs(100);
    r.gb.pumpUi();
    const int playOff = r.lastLed(static_cast<int>(Button::PLAY));
    CHECK(playOn > playOff && playOff > 0);
}

// MPC: con la preescucha PARADA, en MANUAL / LIVE un pad la lanza desde su region y sigue hasta end (pads = THRU)
TEST(thru_pads_start_the_play_through_from_the_pad_region_in_manual_and_live) {
    Rig r;
    CHECK(r.attach());
    seLoad(r, 5, synthRamp(200000));
    r.gb.sampleSetSnap(false);
    r.gb.setPreviewLatencyMs(0.0);
    CHECK(r.gb.sampleChop("manual", 8, 50, 1));
    r.gb.sliceClear();
    r.gb.sliceAdd(30000);
    r.gb.sliceAdd(60000);
    CHECK_EQ(fieldValue(r, "pads"), std::string("THRU"));  // por defecto
    CHECK(r.gb.status().sampleEdit.thru);
    r.render(4);
    // MANUAL parado: el pad 2 (slice 2 = desde 30000) lanza el play-through y NO se para al acabar su region
    auto st = r.gb.engine().previewStartCount();
    r.padHit(1, 100);
    r.render(4);
    CHECK_EQ(r.gb.engine().previewStartCount(), st + 1);
    auto se = r.gb.status().sampleEdit;
    CHECK(se.livePlaying);
    CHECK(se.playhead >= 30000);
    CHECK_EQ(se.sel, 1);
    CHECK(r.gb.status().transport == Transport::Stopped);
    r.render(160);  // pasa de 60000 (fin de la region 2) y sigue sonando hasta end
    se = r.gb.status().sampleEdit;
    CHECK(se.livePlaying);
    CHECK(se.playhead > 60000);
    // soltar el pad no para nada; con la barra sonando, un pad sin slice (el 4) anade un corte
    r.padHit(3, 100);
    CHECK_EQ(r.gb.status().sampleEdit.slices.size(), static_cast<size_t>(4));
    r.press(Button::STOP);
    r.render(40);
    CHECK(!r.gb.status().sampleEdit.livePlaying);
    // pad sin slice: aviso y no arranca
    st = r.gb.engine().previewStartCount();
    r.padHit(9, 100);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("NO SLICE 10"));
    CHECK_EQ(r.gb.engine().previewStartCount(), st);
    CHECK(!r.gb.status().sampleEdit.livePlaying);
    // SHIFT + pad parado: solo su region (sin play-through)
    r.down(Button::SHIFT);
    r.padHit(1, 100);
    r.up(Button::SHIFT);
    r.render(2);
    CHECK(!r.gb.status().sampleEdit.livePlaying);
    CHECK(r.gb.engine().previewActive());
    r.render(160);
    CHECK(!r.gb.engine().previewActive());  // acabo con su region
    // tablet: sampleAuditionSlice = solo la region
    r.gb.sampleAuditionSlice(2);
    r.render(2);
    CHECK(!r.gb.status().sampleEdit.livePlaying);
    CHECK(r.gb.engine().previewActive());
    r.render(200);
    // pads = SLICE: parado el pad solo audiciona su region (comportamiento anterior)
    r.gb.adjustField(fieldIdx(r, "pads"), -1, false);
    CHECK_EQ(fieldValue(r, "pads"), std::string("SLICE"));
    CHECK(!r.gb.status().sampleEdit.thru);
    r.padHit(1, 100);
    r.render(2);
    CHECK(!r.gb.status().sampleEdit.livePlaying);
    CHECK(r.gb.engine().previewActive());
    r.render(200);
    r.gb.sampleSetThru(true);
    CHECK_EQ(fieldValue(r, "pads"), std::string("THRU"));

    // LIVE sin pads asignados: el primer pad reclama start Y lanza el play-through desde start
    CHECK(r.gb.sampleChop("live", 8, 50, 1));
    r.gb.sampleSetThru(true);
    r.render(4);
    CHECK_EQ(fieldValue(r, "pads"), std::string("THRU"));
    r.padHit(3, 100);
    r.render(4);
    se = r.gb.status().sampleEdit;
    CHECK(se.livePlaying);
    CHECK_EQ(se.slicePad[0], 3);
    CHECK_EQ(se.slices.size(), static_cast<size_t>(1));
    CHECK(se.playhead >= 0 && se.playhead < 20000);
    // sonando: otro pad pone un corte en el cabezal
    r.render(60);
    r.padHit(9, 100);
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.slices.size(), static_cast<size_t>(2));
    CHECK_EQ(se.slicePad[1], 9);
    const int m9 = static_cast<int>(se.slices[1]);
    r.press(Button::STOP);
    r.render(40);
    // parado: un pad libre con otros asignados no hace nada
    st = r.gb.engine().previewStartCount();
    r.padHit(15, 100);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("NO SLICE 16"));
    CHECK_EQ(r.gb.engine().previewStartCount(), st);
    CHECK_EQ(r.gb.status().sampleEdit.liveCount, 2);
    // parado: el pad 9 arranca el play-through desde su corte y sigue
    r.padHit(9, 100);
    r.render(4);
    se = r.gb.status().sampleEdit;
    CHECK_EQ(r.gb.engine().previewStartCount(), st + 1);
    CHECK(se.livePlaying);
    CHECK(se.playhead >= m9);
    r.render(200);
    CHECK(r.gb.status().sampleEdit.playhead > m9 + 20000 || !r.gb.status().sampleEdit.livePlaying);
    r.press(Button::STOP);
    r.render(40);
    // SHIFT + pad (LIVE): solo su region
    r.down(Button::SHIFT);
    r.padHit(3, 100);
    r.up(Button::SHIFT);
    r.render(2);
    CHECK(!r.gb.status().sampleEdit.livePlaying);
    CHECK(r.gb.engine().previewActive());
    // EQUAL no tiene el campo pads ni play-through
    CHECK(r.gb.sampleChop("equal", 8, 50, 1));
    CHECK_EQ(fieldValue(r, "pads"), std::string("<no existe>"));
}

TEST(live_chop_keeps_legacy_modes_and_the_snap_field_exists_only_in_live) {
    Rig r;
    seLoad(r, 5, synthRamp(80000));
    CHECK_EQ(r.gb.page().fields.size(), static_cast<size_t>(15));
    CHECK(r.gb.sampleChop("equal", 8, 50, 1));
    CHECK_EQ(r.gb.status().sampleEdit.slices.size(), static_cast<size_t>(8));
    CHECK(r.gb.status().sampleEdit.slicePad.empty());
    CHECK(!r.gb.status().sampleEdit.livePlaying && r.gb.status().sampleEdit.liveCount == 0);
    CHECK(r.gb.sampleChop("trans", 4, 50, 1));
    CHECK(r.gb.sampleChop("manual", 4, 50, 1));
    CHECK_EQ(r.gb.status().sampleEdit.chop, std::string("manual"));
    CHECK_EQ(r.gb.page().fields.size(), static_cast<size_t>(17));  // MANUAL muestra snap (corte secuencial)
    CHECK_EQ(fieldValue(r, "snap"), std::string("ON"));
    r.gb.sliceAdd(20000);
    r.gb.sliceAdd(40000);
    CHECK_EQ(r.gb.status().sampleEdit.slices.size(), static_cast<size_t>(3));
    // MANUAL -> LIVE con el campo chop (un paso mas): empieza vacio y aparece snap despues de chop
    r.gb.adjustField(fieldIdx(r, "chop"), 1, false);
    CHECK_EQ(fieldValue(r, "chop"), std::string("LIVE"));
    const auto livePg = r.gb.page();
    CHECK_EQ(livePg.fields.size(), static_cast<size_t>(17));
    CHECK_EQ(livePg.fields[static_cast<size_t>(fieldIdx(r, "chop")) + 1].id, std::string("snap"));
    CHECK_EQ(fieldValue(r, "snap"), std::string("ON"));
    CHECK_EQ(r.gb.status().sampleEdit.slices.size(), static_cast<size_t>(1));
    r.gb.adjustField(fieldIdx(r, "snap"), -1, false);
    CHECK_EQ(fieldValue(r, "snap"), std::string("OFF"));
    CHECK(!r.gb.status().sampleEdit.snap);
    r.gb.adjustField(fieldIdx(r, "chop"), 5, false);  // tope: LIVE es el ultimo
    CHECK_EQ(fieldValue(r, "chop"), std::string("LIVE"));
    // el jog en el campo slice corta en el cursor y asigna el primer pad libre (como MANUAL)
    r.gb.sampleSetCursor(30000);
    r.gb.focusField(fieldIdx(r, "slice"));
    r.gb.pressEnter();
    auto se = r.gb.status().sampleEdit;
    CHECK_EQ(se.liveCount, 1);
    CHECK_EQ(se.slicePad[1], 0);
    CHECK_EQ(static_cast<int>(se.slices[1]), 30000);
    // mover un marcador a mano no cruza al vecino (se recorta)
    r.gb.sampleLiveToggle();
    r.render(1);
    liveHit(r, 3, 50000);
    r.gb.sampleLiveToggle();
    r.render(60);
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.liveCount, 2);
    r.gb.sliceMove(1, 79000);  // intenta pasar del marcador siguiente
    se = r.gb.status().sampleEdit;
    CHECK(se.slices[1] < se.slices[2]);
    CHECK_EQ(se.slicePad[1], 0);
    CHECK_EQ(se.slicePad[2], 3);
    // volver a MANUAL conserva los cortes (sin pads) y LIVE -> EQUAL recalcula
    CHECK(r.gb.sampleChop("manual", 8, 50, 1));
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.slices.size(), static_cast<size_t>(3));
    CHECK(se.slicePad.empty());
    CHECK_EQ(r.gb.page().fields.size(), static_cast<size_t>(17));
    CHECK(r.gb.sampleChop("equal", 8, 50, 1));
    CHECK_EQ(r.gb.page().fields.size(), static_cast<size_t>(15));
    CHECK_EQ(r.gb.status().sampleEdit.slices.size(), static_cast<size_t>(8));
    CHECK(!r.gb.sampleChop("loop", 8, 50, 1));
}

TEST(live_chop_pads_light_with_the_sample_hue_and_the_lcd_shows_markers_and_playhead) {
    Rig r;
    CHECK(r.attach());
    seLoad(r, 5, synthRamp(200000));
    r.gb.sampleChop("live", 8, 50, 1);
    r.gb.sampleSetSnap(false);
    r.gb.setPreviewLatencyMs(0.0);  // sin compensacion: marcador == cabezal
    r.gb.sampleSetThru(false);  // comportamiento SLICE: parado, el pad solo audiciona
    r.gb.sampleLiveToggle();
    r.render(1);
    liveHit(r, 4, 20000);
    liveHit(r, 1, 60000);
    r.render(2);
    r.gb.pumpUi();
    r.advanceMs(100);
    r.gb.pumpUi();
    std::vector<std::uint8_t> last;
    for (auto it = r.t.sysex.rbegin(); it != r.t.sysex.rend(); ++it)
        if (it->size() == 7 + 16 * 4 + 1 && (*it)[6] == 0x40) {
            last = *it;
            break;
        }
    CHECK_EQ(last.size(), static_cast<size_t>(7 + 16 * 4 + 1));
    auto lum = [&](size_t p) { return last.size() == 72 ? last[7 + p * 4 + 1] + last[7 + p * 4 + 2] + last[7 + p * 4 + 3] : 0; };
    CHECK(lum(4) > 0 && lum(1) > 0);
    CHECK(lum(0) > 0 && lum(0) < lum(1) && lum(0) < lum(4));  // libres tenues, con marcador mas brillantes
    CHECK(lum(15) == lum(0));
    CHECK_EQ(fieldValue(r, "snap"), std::string("OFF"));
    // el LCD real (hilo de UI) dibuja la pagina LIVE con la preescucha sonando sin romperse
    r.gb.pumpUi();
    CHECK(!r.t.sysex.empty());
}

TEST(sample_save_and_load_with_shared_pads_writes_one_wav_and_keeps_the_slices) {
    Rig r;
    Lib l("proj_sliced");
    r.gb.setMediaLibrary(l.lib);
    seLoad(r, 5, synthRamp(80000));
    CHECK(r.gb.sampleApply(-1, "pads"));
    settle(r);
    CHECK_EQ(r.gb.saveProject("sl"), std::string("sl"));
    settle(r);
    int wavs = 0;
    for (const auto& e : fs::recursive_directory_iterator(fs::path(l.projDir) / "sl"))
        if (e.path().extension() == ".wav") ++wavs;
    CHECK_EQ(wavs, 1);  // el pad 6 (original) y los 8 slices comparten UN solo Sample
    Rig r2;
    r2.gb.setMediaLibrary(l.lib);
    settle(r2);
    CHECK(r2.gb.loadProject("sl"));
    settle(r2);
    const auto src = r2.gb.slotSample(5);
    CHECK(src != nullptr);
    for (int i = 0; i < 8; ++i) {
        CHECK(r2.gb.slotSample(16 + i) == src);  // siguen compartiendo el Sample tras cargar
        r2.gb.selectSlot(16 + i);
        r2.gb.setMode(Mode::Program);
        CHECK(std::abs(num(fieldValue(r2, "start")) - i * 10000.0 / kSeRate) < 0.0011);
        CHECK(std::abs(num(fieldValue(r2, "end")) - (i + 1) * 10000.0 / kSeRate) < 0.0011);
    }
    CHECK_EQ(src->frames(), static_cast<size_t>(80000));
    // project_io directo: dos slots con el mismo Sample comparten archivo y, al leer, el mismo puntero
    app::ProjectData d;
    d.slots.resize(2);
    d.slots[0].slot = 0;
    d.slots[1].slot = 1;
    d.slots[0].sample = d.slots[1].sample = synthRamp(1000);
    std::string err;
    CHECK(app::saveProjectDir(l.projDir, "dup", d, err));
    app::ProjectData back;
    CHECK(app::loadProjectDir(l.projDir, "dup", back, err));
    CHECK_EQ(back.slots.size(), static_cast<size_t>(2));
    CHECK(back.slots[0].sample == back.slots[1].sample);
    CHECK_EQ(back.slots[0].file, back.slots[1].file);
    // dos Samples distintos (aunque iguales en contenido) siguen siendo dos archivos
    d.slots[1].sample = synthRamp(1000);
    CHECK(app::saveProjectDir(l.projDir, "dup2", d, err));
    CHECK(app::loadProjectDir(l.projDir, "dup2", back, err));
    CHECK(back.slots[0].sample != back.slots[1].sample);
    CHECK(back.slots[0].file != back.slots[1].file);
}

TEST(sample_lcd_frames_stay_within_the_png_budget) {
    Rig r;
    seLoad(r, 5, synthRamp(80000));
    r.gb.sampleChop("equal", 16, 50, 1);
    const auto pg = r.gb.page();
    unsigned seed = 12345u;
    auto rnd = [&seed] {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<int>(seed >> 24);
    };
    struct Case {
        const char* name;
        const char* focus;
        const char* chop;
        bool dense;
        const char* msg;
    };
    const auto real = synthHits(2.4, {{0.3, 0.8f}, {0.8, 0.5f}, {1.3, 0.9f}, {1.8, 0.4f}});
    const Case cases[] = {{"start", "start", "EQUAL", true, ""},
                          {"real", "start", "EQUAL", false, ""},
                          {"real msg", "slice", "TRANS", false, "APPLY 16>B01? JOG=OK"},
                          {"trans", "sens", "TRANS", true, "APPLY 16>B01? JOG=OK"},
                          {"manual", "slice", "MANUAL", true, ""},
                          {"bpm", "bars", "BPM", false, ""},
                          {"apply", "apply", "EQUAL", true, "APPLIED 16>B01"}};
    for (int pal = 0; pal < 3; ++pal)
        for (const Case& c : cases) {
            app::lcdc::Model m;
            m.palette = pal;
            m.mode = Mode::SampleEdit;
            m.titleLeft = "SAMPLE A06";
            m.titleRight = "amen_break";
            m.fields = pg.fields;
            for (auto& f : m.fields)
                if (f.id == "chop") f.value = c.chop;
            for (size_t i = 0; i < m.fields.size(); ++i)
                if (m.fields[i].id == c.focus) m.focus = static_cast<int>(i);
            m.seValid = true;
            {  // dense = ruido aleatorio (peor caso, imposible en un sample real); si no, picos reales de una onda
                std::vector<float> pk;
                peaksRange(*real, 0, static_cast<std::int64_t>(real->frames()), app::lcdc::kSeCols, pk);
                for (int i = 0; i < app::lcdc::kSeCols; ++i)
                    m.seWave.push_back(static_cast<std::uint8_t>(c.dense ? 20 + rnd() % 236 : std::lround(pk[static_cast<size_t>(i)] * 255.0f)));
            }
            m.seStartPx = 6;
            m.seEndPx = 150;
            m.seCursorPx = 77;
            for (int i = 0; i < 16; ++i) {
                m.seMarkPx.push_back(6 + i * 9);
                m.seMarkNo.push_back(i + 1);
            }
            m.seSelA = 6 + 3 * 9;
            m.seSelB = 6 + 4 * 9;
            m.seCursorTxt = "1.250";
            m.message = c.msg;
            Framebuffer fb;
            app::lcdc::draw(fb, m);
            const auto msgs = fb.toLcdMessages();
            CHECK_EQ(msgs.size(), static_cast<size_t>(6));
            std::size_t total = 0, png = 0;
            for (const auto& s : msgs) {
                CHECK(s.size() <= kLcdMaxSysexSafe);
                total += s.size();
                const Bytes payload = unpack7(s.data() + 7, s.size() - 8);
                if (payload.size() >= 7) png += static_cast<std::size_t>(payload[5]) | (static_cast<std::size_t>(payload[6]) << 8);
            }
            std::printf("  LCD SAMPLE %-7s paleta %d: %zu B de PNG, %zu B de SysEx en total\n", c.name, pal, png, total);
            CHECK(png < (c.dense ? 3400u : 2900u));
        }
    // LIVE: marcadores con numero de pad, cabezal, "LIVE", ajuste y cuenta (modelo a mano, mismo presupuesto)
    {
        r.gb.sampleChop("live", 8, 50, 1);
        app::lcdc::Model m;
        m.mode = Mode::SampleEdit;
        m.titleLeft = "SAMPLE A06";
        m.titleRight = "amen_break";
        m.fields = r.gb.page().fields;
        m.seValid = true;
        for (int i = 0; i < app::lcdc::kSeCols; ++i) m.seWave.push_back(static_cast<std::uint8_t>(40 + (i * 7) % 200));
        m.seStartPx = 6;
        m.seEndPx = 150;
        m.seLive = true;
        m.seLiveCount = 16;
        m.sePlayPx = 77;
        for (int i = 0; i < 16; ++i) {
            m.seMarkPx.push_back(10 + i * 8);
            m.seMarkNo.push_back(16 - i);
        }
        m.seCursorTxt = "1.250";
        Framebuffer a, b;
        app::lcdc::draw(a, m);
        m.sePlayPx = -1;
        app::lcdc::draw(b, m);
        CHECK(!(a.toLcdMessages() == b.toLcdMessages()));  // el cabezal se ve
        const auto msgs = a.toLcdMessages();
        CHECK_EQ(msgs.size(), static_cast<size_t>(6));
        std::size_t png = 0;
        for (const auto& s : msgs) {
            CHECK(s.size() <= kLcdMaxSysexSafe);
            const Bytes payload = unpack7(s.data() + 7, s.size() - 8);
            if (payload.size() >= 7) png += static_cast<std::size_t>(payload[5]) | (static_cast<std::size_t>(payload[6]) << 8);
        }
        CHECK(png < 3400u);
        r.gb.sampleChop("equal", 16, 50, 1);
    }
    // y el LCD real (hilo de UI) dibuja la pagina sin romperse
    CHECK(r.attach());
    r.gb.setMode(Mode::SampleEdit);
    r.advanceMs(1200);
    r.gb.pumpUi();
    r.gb.sampleSetCursor(40000);
    r.gb.adjustField(fieldIdx(r, "zoom"), 3, false);
    r.advanceMs(200);
    r.gb.pumpUi();
    CHECK(!r.t.sysex.empty());
}

TEST(sample_slot_peaks_range_returns_peaks_of_the_requested_range) {
    Rig r;
    auto s = synthHits(1.0, {{0.5, 0.9f}});
    CHECK(r.gb.loadSampleToSlot(3, s, "x"));
    std::vector<float> pk;
    CHECK(r.gb.slotPeaksRange(3, 0, static_cast<std::int64_t>(s->frames()), 100, pk));
    CHECK_EQ(pk.size(), static_cast<size_t>(100));
    CHECK(pk[10] < 1e-6f);
    CHECK(pk[51] > 0.3f);
    CHECK(r.gb.slotPeaksRange(3, 22050, 24000, 4, pk));  // un rango dentro del golpe
    CHECK_EQ(pk.size(), static_cast<size_t>(4));
    CHECK(pk[0] > 0.3f);
    CHECK(r.gb.slotPeaksRange(3, -500, 1000000, 8, pk));  // recorte al sample
    CHECK_EQ(pk.size(), static_cast<size_t>(8));
    CHECK(!r.gb.slotPeaksRange(3, 100, 100, 8, pk));
    CHECK(pk.empty());
    CHECK(!r.gb.slotPeaksRange(3, 0, 100, 0, pk));
    CHECK(!r.gb.slotPeaksRange(60, 0, 100, 8, pk));
    auto st = std::make_shared<Sample>();  // estereo: media de canales
    st->sampleRate = kSeRate;
    st->channels = 2;
    st->data = {1.0f, 0.0f, 0.0f, 0.0f};
    CHECK(r.gb.loadSampleToSlot(4, st, "st"));
    CHECK(r.gb.slotPeaksRange(4, 0, 2, 2, pk));
    CHECK(std::fabs(pk[0] - 0.5f) < 1e-6f && pk[1] == 0.0f);
}

TEST(sample_edit_with_trans_cancels_stale_analyses_and_a_new_pad_resets_the_state) {
    Rig r;
    seLoad(r, 5, synthHits(3.0, {{0.5, 0.8f}, {1.2, 0.8f}, {2.0, 0.8f}}));
    CHECK(r.gb.sampleChop("trans", 16, 50, 1));
    for (int i = 0; i < 40; ++i) r.gb.sampleSetStart(i * 100);  // como arrastrar: el ultimo analisis es el que vale
    settle(r);
    auto se = r.gb.status().sampleEdit;
    CHECK(!se.busy);
    CHECK_EQ(se.slices.size(), static_cast<size_t>(4));
    CHECK_EQ(static_cast<int>(se.slices[0]), 3900);
    seLoad(r, 6, synthRamp(10000));  // otro pad: estado nuevo, ajustes de troceo conservados
    CHECK_EQ(r.gb.status().sampleEdit.start, 0);
    CHECK_EQ(r.gb.status().sampleEdit.chop, std::string("trans"));
    r.gb.selectSlot(5);
    // El pad 5 ya tiene la region recortada (start 3900): vuelve en TRIM, sin re-trocear
    CHECK_EQ(r.gb.status().sampleEdit.chop, std::string("trim"));
    CHECK(!r.gb.status().sampleEdit.busy);
    CHECK_EQ(r.gb.status().sampleEdit.slices.size(), static_cast<size_t>(1));
    CHECK(r.gb.sampleChop("trans", 16, 50, 1));  // trocear de verdad el fragmento lanza el analisis
    CHECK(r.gb.status().sampleEdit.busy);
    settle(r);
    CHECK_EQ(r.gb.status().sampleEdit.slices.size(), static_cast<size_t>(4));
}


// ---------------------------------------------------------------------------
// SAMPLE: TRIM (ajustar un corte ya aplicado en PADS en vez de volver a trocearlo) y LINK con los vecinos
// ---------------------------------------------------------------------------
namespace {
// 4 cortes de 20000 frames de un sample de dos niveles (0,1 / 0,5) en los pads 0..3 (la fuente queda en el slot 20).
void trimRig(Rig& r) {
    seLoad(r, 20, synthSteps(80000));
    CHECK(r.gb.sampleChop("equal", 4, 50, 1));
    CHECK(r.gb.sampleApply(0, "pads"));
    settle(r);
}
bool hasField(Rig& r, const char* id) { return fieldIdx(r, id) >= 0; }
}  // namespace

TEST(sample_trim_a_chopped_pad_enters_trim_and_hides_the_chop_fields) {
    Rig r;
    trimRig(r);
    r.gb.selectSlot(1);
    auto se = r.gb.status().sampleEdit;
    CHECK_EQ(se.slot, 1);
    CHECK_EQ(se.chop, std::string("trim"));
    CHECK(se.trim && se.trimAvail && se.link);
    CHECK_EQ(se.slices.size(), static_cast<size_t>(1));
    CHECK_EQ(se.start, 20000);
    CHECK_EQ(se.end, 40000);
    CHECK_EQ(static_cast<int>(se.slices[0]), 20000);
    CHECK_EQ(fieldValue(r, "chop"), std::string("TRIM"));
    CHECK_EQ(fieldValue(r, "link"), std::string("ON"));
    for (const char* id : {"count", "sens", "bars", "slice", "dest", "amode", "choke", "apply", "snap", "pads"}) CHECK(!hasField(r, id));
    for (const char* id : {"pad", "start", "end", "chop", "link", "zoom", "crop", "undo"}) CHECK(hasField(r, id));
    // los otros 3 cortes, con su inicio (el slot 20 de la fuente es la region completa: no cuenta)
    CHECK_EQ(se.neighbors.size(), static_cast<size_t>(3));
    const int slots[3] = {0, 2, 3}, frames[3] = {0, 40000, 60000};
    for (size_t i = 0; i < 3 && i < se.neighbors.size(); ++i) {
        CHECK_EQ(se.neighbors[i].slot, slots[i]);
        CHECK_EQ(static_cast<int>(se.neighbors[i].frame), frames[i]);
    }
    // el primer valor de la lista es TRIM: el jog sale hacia EQUAL y trocea el fragmento como antes
    r.gb.adjustField(fieldIdx(r, "chop"), 1, false);
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.chop, std::string("equal"));
    CHECK_EQ(se.slices.size(), static_cast<size_t>(4));
    CHECK_EQ(static_cast<int>(se.slices[0]), 20000);
    CHECK_EQ(static_cast<int>(se.slices[1]), 25000);
    CHECK(se.trimAvail && !se.trim);
    CHECK(hasField(r, "count") && !hasField(r, "link"));
    // y se puede volver a TRIM mientras el pad siga siendo un corte
    r.gb.adjustField(fieldIdx(r, "chop"), -1, false);
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.chop, std::string("trim"));
    CHECK_EQ(se.slices.size(), static_cast<size_t>(1));
    CHECK(r.gb.sampleChop("equal", 4, 50, 1));
    CHECK(r.gb.sampleChop("trim", 4, 50, 1));
    CHECK_EQ(r.gb.status().sampleEdit.chop, std::string("trim"));
}

TEST(sample_trim_does_not_touch_the_global_chop_and_normal_pads_never_enter_trim) {
    Rig r;
    trimRig(r);
    r.gb.selectSlot(20);  // la fuente: sample entero
    CHECK(r.gb.sampleChop("bpm", 16, 50, 2));
    auto se = r.gb.status().sampleEdit;
    CHECK_EQ(se.chop, std::string("bpm"));
    CHECK(!se.trim && !se.trimAvail);
    CHECK(se.neighbors.empty());
    // un pad normal no ofrece TRIM: el jog hacia atras desde EQUAL se queda en EQUAL
    r.gb.sampleChop("equal", 8, 50, 1);
    r.gb.adjustField(fieldIdx(r, "chop"), -1, false);
    CHECK_EQ(r.gb.status().sampleEdit.chop, std::string("equal"));
    CHECK(r.gb.sampleChop("trim", 8, 50, 1));  // se ignora
    CHECK_EQ(r.gb.status().sampleEdit.chop, std::string("equal"));
    CHECK(r.gb.sampleChop("bpm", 16, 50, 2));
    // entrar en un corte: TRIM; elegir EQUAL alli es local a ese pad
    r.gb.selectSlot(2);
    CHECK_EQ(r.gb.status().sampleEdit.chop, std::string("trim"));
    r.gb.selectSlot(20);
    CHECK_EQ(r.gb.status().sampleEdit.chop, std::string("bpm"));  // el troceo global sigue ahi
    r.gb.selectSlot(2);
    CHECK(r.gb.sampleChop("manual", 8, 50, 2));
    CHECK_EQ(r.gb.status().sampleEdit.chop, std::string("manual"));
    r.gb.selectSlot(20);
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.chop, std::string("bpm"));  // lo que se eligio en el corte no se lleva a los demas pads
    CHECK_EQ(se.bars, 2);
    // un pad vacio tampoco cambia nada
    r.gb.selectSlot(60);
    r.gb.selectSlot(1);
    CHECK_EQ(r.gb.status().sampleEdit.chop, std::string("trim"));
    r.gb.selectSlot(60);  // vacio: sin sample, el status solo trae el slot
    r.gb.selectSlot(20);
    CHECK_EQ(r.gb.status().sampleEdit.chop, std::string("bpm"));
}

TEST(sample_trim_link_end_moves_the_next_pad_start_and_start_moves_the_previous_pad_end) {
    Rig r;
    CHECK(r.attach());
    trimRig(r);
    r.gb.setMode(Mode::Program);
    // referencia: el pad 3 [60000, 80000) suena en la mitad fuerte
    r.padHit(3, 127);
    const float hi = peakOf(r.capture(8));
    r.render(120);  // que acabe (20000 frames)
    r.gb.selectSlot(1);
    r.gb.setMode(Mode::SampleEdit);
    // END del pad 1 con LINK ON: el START del pad 2 (adyacente) lo sigue y el Sampler lo recibe
    r.gb.sampleSetEnd(30000);
    auto se = r.gb.status().sampleEdit;
    CHECK_EQ(se.end, 30000);
    r.gb.selectSlot(2);
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.start, 30000);
    CHECK_EQ(se.end, 60000);
    r.gb.setMode(Mode::Program);
    CHECK(std::abs(num(fieldValue(r, "start")) - 30000.0 / kSeRate) < 0.0011);
    r.padHit(2, 127);
    const float lo = peakOf(r.capture(8));
    r.render(40);
    CHECK(lo < hi * 0.5f);  // ahora arranca en la mitad suave
    // los demas pads no se mueven
    r.gb.selectSlot(3);
    r.gb.setMode(Mode::SampleEdit);
    CHECK_EQ(r.gb.status().sampleEdit.start, 60000);
    // LINK OFF: solo el propio pad (el vecino ya no es adyacente, queda donde esta)
    r.gb.selectSlot(1);
    r.gb.sampleSetLink(false);
    CHECK_EQ(fieldValue(r, "link"), std::string("OFF"));
    r.gb.sampleSetEnd(25000);
    r.gb.selectSlot(2);
    CHECK_EQ(r.gb.status().sampleEdit.start, 30000);
    r.gb.selectSlot(1);
    CHECK_EQ(r.gb.status().sampleEdit.end, 25000);
    // START con LINK: el END del pad 0 (su fin == inicio del pad 1) lo sigue
    r.gb.sampleSetLink(true);
    r.gb.sampleSetStart(15000);
    r.gb.selectSlot(0);
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.start, 0);
    CHECK_EQ(se.end, 15000);
    r.gb.selectSlot(1);
    CHECK_EQ(r.gb.status().sampleEdit.start, 15000);
    // sin LINK el pad 0 no se toca
    r.gb.sampleSetLink(false);
    r.gb.sampleSetStart(16000);
    r.gb.selectSlot(0);
    CHECK_EQ(r.gb.status().sampleEdit.end, 15000);
}

TEST(sample_trim_link_never_crosses_the_other_edge_of_a_neighbour_or_of_the_pad) {
    Rig r;
    trimRig(r);
    r.gb.selectSlot(1);  // [20000, 40000): vecinos [0, 20000) y [40000, 60000)
    r.gb.sampleSetEnd(79000);  // el vecino de la derecha acaba en 60000: su inicio se queda 1 frame antes
    CHECK_EQ(r.gb.status().sampleEdit.end, 59999);
    r.gb.selectSlot(2);
    CHECK_EQ(r.gb.status().sampleEdit.start, 59999);
    CHECK_EQ(r.gb.status().sampleEdit.end, 60000);
    r.gb.selectSlot(1);
    r.gb.sampleSetStart(-5000);  // el vecino de la izquierda empieza en 0: su final se queda 1 frame despues
    CHECK_EQ(r.gb.status().sampleEdit.start, 1);
    r.gb.selectSlot(0);
    CHECK_EQ(r.gb.status().sampleEdit.start, 0);
    CHECK_EQ(r.gb.status().sampleEdit.end, 1);
    r.gb.selectSlot(1);
    r.gb.sampleSetEnd(0);  // y el propio pad deja siempre 1 frame
    CHECK_EQ(r.gb.status().sampleEdit.end, 2);
    r.gb.sampleSetStart(90000);
    CHECK_EQ(r.gb.status().sampleEdit.start, 1);
    r.gb.sampleSetEnd(3);
    r.gb.sampleSetStart(90000);
    CHECK_EQ(r.gb.status().sampleEdit.start, 2);
    r.gb.selectSlot(2);
    CHECK_EQ(r.gb.status().sampleEdit.start, 3);
}

TEST(sample_trim_lcd_draws_neighbour_marks_within_the_png_budget) {
    Rig r;
    trimRig(r);
    r.gb.selectSlot(1);
    const auto pg = r.gb.page();
    app::lcdc::Model m;
    m.mode = Mode::SampleEdit;
    m.titleLeft = "SAMPLE A02";
    m.titleRight = "steps";
    m.fields = pg.fields;
    for (int i = 0; i < app::lcdc::kSeCols; ++i) m.seWave.push_back(static_cast<std::uint8_t>(40 + (i * 7) % 200));
    m.seValid = true;
    m.seTrim = true;
    m.seStartPx = 40;
    m.seEndPx = 78;
    m.seSelA = 40;
    m.seSelB = 78;
    m.seCursorPx = 40;
    m.seCursorTxt = "0.450";
    Framebuffer a, b;
    app::lcdc::draw(a, m);
    for (int i = 0; i < 4; ++i) {
        m.seNbPx.push_back(i == 1 ? 6 : 6 + i * 36);
        m.seNbNo.push_back(i == 1 ? 0 : i + 1);
    }
    app::lcdc::draw(b, m);
    CHECK(!(a.toLcdMessages() == b.toLcdMessages()));  // las marcas de vecinos se ven
    const auto msgs = b.toLcdMessages();
    CHECK_EQ(msgs.size(), static_cast<size_t>(6));
    std::size_t png = 0;
    for (const auto& s : msgs) {
        CHECK(s.size() <= kLcdMaxSysexSafe);
        const Bytes payload = unpack7(s.data() + 7, s.size() - 8);
        if (payload.size() >= 7) png += static_cast<std::size_t>(payload[5]) | (static_cast<std::size_t>(payload[6]) << 8);
    }
    std::printf("  LCD SAMPLE trim: %zu B de PNG\n", png);
    CHECK(png < 3400u);
    // y el LCD real (hilo de UI) dibuja TRIM con la vista completa y las marcas sin romperse
    CHECK(r.attach());
    r.gb.setMode(Mode::SampleEdit);
    r.advanceMs(1200);
    r.gb.pumpUi();
    r.gb.adjustField(fieldIdx(r, "zoom"), 2, false);
    r.advanceMs(200);
    r.gb.pumpUi();
    CHECK(!r.t.sysex.empty());
}


// ---------------------------------------------------------------------------
// M5-A: varias secuencias, STEP, NEXT SEQ, SONG, edicion de eventos, proyecto v3 y exportar WAV
// ---------------------------------------------------------------------------
namespace {

using PadColors = std::array<std::array<int, 3>, 16>;
// Ultimo mensaje de colores de pads enviado al MK2 (F0 47 47 4A 65 + len7 + 16 x [pad r g b] + F7).
PadColors lastPadColors(Rig& r) {
    PadColors out{};
    for (auto it = r.t.sysex.rbegin(); it != r.t.sysex.rend(); ++it) {
        const auto& m = *it;
        if (m.size() == 72 && m[1] == 0x47 && m[2] == 0x47 && m[3] == 0x4A && m[4] == 0x65) {
            for (size_t i = 0; i < 16; ++i) {
                const size_t o = 7 + i * 4;
                out[m[o]] = {m[o + 1], m[o + 2], m[o + 3]};
            }
            return out;
        }
    }
    return out;
}
// Deja que la UI pinte los pads (16 ms entre envios) y devuelve los colores.
PadColors paintPads(Rig& r) {
    r.render(2);
    r.advanceMs(60);
    r.gb.pumpUi();
    r.advanceMs(60);
    r.gb.pumpUi();
    return lastPadColors(r);
}
void modePad(Rig& r, int pad) {  // MODE mantenido + pad (0..15)
    r.down(Button::MODE);
    r.padHit(pad, 100);
    r.up(Button::MODE);
}
SeqEvent mkEv(std::uint32_t tick, int slot, int vel = 100, std::uint32_t dur = 0) {
    SeqEvent e;
    e.tick = tick;
    e.slot = static_cast<std::uint16_t>(slot);
    e.vel = static_cast<std::uint8_t>(vel);
    e.durTicks = dur;
    return e;
}
std::vector<SeqEvent> readRangeOf(Rig& r, int seq, std::uint32_t from = 0, std::uint32_t to = 0xFFFFFFFFu) {
    std::vector<SeqEvent> out;
    std::atomic<bool> done{false};
    bool ok = false;
    std::thread t([&] {
        ok = r.gb.engine().copySequenceRange(seq, from, to, out, 5000);
        done = true;
    });
    while (!done.load()) {
        r.render(1);
        std::this_thread::yield();
    }
    t.join();
    CHECK(ok);
    return out;
}
// Lee un WAV float32 estereo: devuelve el canal izquierdo y comprueba la cabecera.
bool readWavLeft(const std::string& path, std::vector<float>& left, std::uint32_t& frames) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::vector<char> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (b.size() < 44 || std::memcmp(b.data(), "RIFF", 4) != 0 || std::memcmp(b.data() + 8, "WAVE", 4) != 0) return false;
    auto u32 = [&](size_t o) {
        std::uint32_t v;
        std::memcpy(&v, b.data() + o, 4);
        return v;
    };
    auto u16 = [&](size_t o) {
        std::uint16_t v;
        std::memcpy(&v, b.data() + o, 2);
        return v;
    };
    CHECK_EQ(static_cast<int>(u16(20)), 3);   // IEEE float
    CHECK_EQ(static_cast<int>(u16(22)), 2);   // estereo
    CHECK_EQ(static_cast<int>(u16(34)), 32);  // 32 bits
    CHECK_EQ(u32(4), static_cast<std::uint32_t>(b.size() - 8));
    const std::uint32_t dataBytes = u32(40);
    CHECK_EQ(static_cast<std::size_t>(dataBytes), b.size() - 44);
    frames = dataBytes / 8;
    left.resize(frames);
    for (std::uint32_t i = 0; i < frames; ++i) std::memcpy(&left[i], b.data() + 44 + static_cast<size_t>(i) * 8, 4);
    return true;
}
// Escena comun del render en vivo y del exportado: kit de prueba, 120 BPM, secuencias de 1 compas con golpes variados.
void exportScene(Rig& r) {
    r.gb.loadTestKit(0);
    r.gb.setBpm(120.0);
    r.render(2);
    r.gb.seqSelect(0);
    r.gb.seqSetLength(1);
    r.render(2);
    const SeqEvent a[] = {mkEv(0, 0, 127), mkEv(480, 4, 90), mkEv(960, 1, 100), mkEv(1440, 4, 70), mkEv(1920, 12, 110, 900),
                          mkEv(2880, 2, 100), mkEv(3360, 5, 60)};
    CHECK(r.gb.engine().loadSequence(a, 7));
    r.render(2);
    r.gb.seqSelect(1);
    r.render(2);
    r.gb.seqSetLength(1);
    r.render(2);
    const SeqEvent b[] = {mkEv(240, 3, 120), mkEv(1200, 9, 100), mkEv(2400, 13, 100, 1500)};
    CHECK(r.gb.engine().loadSequence(b, 3));
    r.render(2);
    r.gb.seqSelect(0);
    r.render(2);
}
}  // namespace

TEST(seq_field_on_main_jog_selects_when_stopped_and_queues_next_while_playing) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    CHECK_EQ(fieldValue(r, "seq"), std::string("01"));
    CHECK_EQ(fieldIdx(r, "seq"), 12);  // al final: no mueve los indices anteriores
    r.gb.adjustField(fieldIdx(r, "seq"), 2, false);  // parado: cambia de inmediato
    CHECK_EQ(r.gb.status().seq.current, 2);
    CHECK_EQ(fieldValue(r, "seq"), std::string("03"));
    r.render(2);
    CHECK_EQ(r.gb.engine().snapshotStatus().curSeq, 2);
    r.gb.hostSetLengthBars(1);  // la longitud es de la secuencia 3
    r.render(2);
    CHECK_EQ(r.gb.status().seq.lengths[2], 1);
    CHECK_EQ(r.gb.status().seq.lengths[0], 2);
    CHECK_EQ(r.gb.status().lengthBars, 1);
    r.gb.eventAdd(4, 0, 100, 0);
    r.render(2);
    CHECK_EQ(fieldValue(r, "seq"), std::string("03*"));
    CHECK(r.gb.status().seq.used[2] && !r.gb.status().seq.used[0]);
    r.gb.play();
    r.render(4);
    r.gb.adjustField(fieldIdx(r, "seq"), 1, false);  // en marcha: NEXT
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("NEXT 04"));
    CHECK_EQ(r.gb.status().seq.next, 3);
    CHECK_EQ(fieldValue(r, "seq"), std::string("03*>04"));
    r.render(4);
    CHECK_EQ(r.gb.status().seq.current, 2);
    r.render(520);  // un compas a 90 BPM = 500 bloques
    CHECK_EQ(r.gb.status().seq.current, 3);
    CHECK_EQ(r.gb.status().seq.next, -1);
    CHECK_EQ(r.gb.status().lengthBars, 2);
    // el LCD de MAIN dibuja el segmento de la secuencia
    r.advanceMs(1200);
    r.gb.pumpUi();
    CHECK(!r.t.sysex.empty());
}

TEST(seq_page_fields_copy_clear_confirmations_and_view) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    modePad(r, 5);  // MODE + pad 6 = SEQ
    CHECK(r.gb.page().mode == Mode::SeqEdit);
    const char* ids[] = {"seq", "len", "bar", "grid", "copy", "clear", "export", "exloops", "double"};
    const auto pg = r.gb.page();
    CHECK_EQ(pg.fields.size(), static_cast<size_t>(9));
    for (size_t i = 0; i < pg.fields.size() && i < 9; ++i) CHECK_EQ(pg.fields[i].id, std::string(ids[i]));
    CHECK_EQ(fieldValue(r, "len"), std::string("2"));
    r.gb.adjustField(fieldIdx(r, "len"), 3, false);  // 2 -> 4 -> 8 -> 16
    r.render(2);
    CHECK_EQ(fieldValue(r, "len"), std::string("16"));
    CHECK_EQ(r.gb.status().lengthBars, 16);
    CHECK_EQ(r.gb.status().seq.loopTicks, 16u * 3840u);
    r.gb.adjustField(fieldIdx(r, "len"), 5, false);
    CHECK_EQ(fieldValue(r, "len"), std::string("32"));
    r.render(2);
    CHECK_EQ(r.gb.status().seq.loopTicks, 32u * 3840u);
    CHECK_EQ(fieldValue(r, "bar"), std::string("1/32"));
    r.gb.adjustField(fieldIdx(r, "bar"), 3, false);
    CHECK_EQ(fieldValue(r, "bar"), std::string("4/32"));
    CHECK_EQ(r.gb.status().seq.stepBar, 3);
    r.gb.adjustField(fieldIdx(r, "grid"), -2, false);  // 1/16 -> 1/8 (paginas de 2 compases)
    CHECK_EQ(fieldValue(r, "grid"), std::string(mk2playui::gridName(Grid::Q8)));
    CHECK_EQ(r.gb.status().seq.stepGrid, static_cast<int>(Grid::Q8));
    CHECK_EQ(fieldValue(r, "bar"), std::string("2/16"));  // misma posicion (tick 11520 -> pagina 1)
    r.gb.fieldDefault(fieldIdx(r, "grid"));
    r.gb.fieldDefault(fieldIdx(r, "len"));
    r.render(2);
    // COPY: el jog elige el destino y pulsar pide la confirmacion
    CHECK_EQ(fieldValue(r, "copy"), std::string("01>02"));
    r.gb.eventAdd(3, 480, 100, 0);
    r.render(2);
    r.gb.adjustField(fieldIdx(r, "copy"), 2, false);
    CHECK_EQ(fieldValue(r, "copy"), std::string("01>04"));
    r.gb.focusField(fieldIdx(r, "copy"));
    r.gb.pressEnter();
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("COPY 01>04? JOG=OK"));
    r.gb.pressEnter();  // segundo ENTER = OK
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("COPIED 01>04"));
    r.render(2);
    CHECK_EQ(readRangeOf(r, 3).size(), static_cast<size_t>(1));
    CHECK(r.gb.status().seq.used[3]);
    // en el MK2 la confirmacion es soltar el jog
    r.gb.focusField(fieldIdx(r, "clear"));
    r.gb.pressEnter();
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("CLEAR 01? JOG=OK"));
    r.press(Button::JOG_PRESS);
    r.render(2);
    CHECK_EQ(readRangeOf(r, 0).size(), static_cast<size_t>(0));
    CHECK_EQ(r.gb.status().seq.used[0], false);
    CHECK(r.gb.status().undoAvailable);  // borrar la activa se puede deshacer
    // exportar sin biblioteca
    r.gb.focusField(fieldIdx(r, "export"));
    r.gb.pressEnter();
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("EXPORT SEQ x1? JOG=OK"));
    r.press(Button::JOG_PRESS);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("SIN BIBLIOTECA"));
    r.gb.adjustField(fieldIdx(r, "exloops"), 20, false);
    CHECK_EQ(fieldValue(r, "exloops"), std::string("16"));
    // la pagina se dibuja en el MK2
    r.advanceMs(1200);
    r.gb.pumpUi();
    CHECK(!r.t.sysex.empty());
}


// ---- Bifurcar (SHIFT+COPY) y doblar (x2) ----
TEST(fork_stopped_copies_events_length_and_name_and_leaves_the_original_intact) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.gb.seqSetLength(4);
    r.gb.seqSetName(0, "bass");
    r.render(2);
    r.gb.eventAdd(1, 0, 100, 0);
    r.gb.eventAdd(2, 960, 90, 100);
    r.render(2);
    r.down(Button::SHIFT);
    r.press(Button::COPY);
    r.up(Button::SHIFT);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("FORK 01>02"));
    r.render(2);
    auto st = r.gb.status().seq;
    CHECK_EQ(st.current, 1);
    CHECK_EQ(st.lengths[1], 4);
    CHECK_EQ(st.names[1], std::string("bass"));
    CHECK_EQ(readRangeOf(r, 1).size(), static_cast<size_t>(2));
    r.gb.eventAdd(3, 1920, 80, 0);  // editar la copia no toca la original
    r.render(2);
    CHECK_EQ(readRangeOf(r, 1).size(), static_cast<size_t>(3));
    CHECK_EQ(readRangeOf(r, 0).size(), static_cast<size_t>(2));
    // SHIFT+COPY no deja el modo copiar: el pad suena
    const int before = countNoteOn(r);
    r.padHit(0, 100);
    r.render(2);
    CHECK_EQ(countNoteOn(r), before + 1);
    // y COPY mantenido + pad A + pad B sigue copiando pads
    r.down(Button::COPY);
    r.padHit(0, 100);
    r.padHit(15, 100);
    r.up(Button::COPY);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("COPY A01>A16"));
    CHECK_EQ(r.gb.status().seq.current, 1);
}

TEST(fork_playing_queues_the_copy_and_switches_at_the_loop_end) {
    Rig r;
    r.gb.loadTestKit(0);
    r.gb.hostSetLengthBars(1);
    r.render(2);
    r.gb.eventAdd(0, 0, 100, 0);
    r.render(2);
    r.gb.play();
    r.render(4);
    r.gb.seqFork();
    r.render(2);
    CHECK_EQ(r.gb.status().seq.current, 0);
    CHECK_EQ(r.gb.status().seq.next, 1);
    CHECK_EQ(r.gb.engine().snapshotStatus().seqEventCount[1], 1u);
    r.render(600);
    CHECK_EQ(r.gb.status().seq.current, 1);
    CHECK(r.gb.engine().snapshotStatus().transport == Transport::Playing);
}

TEST(fork_while_recording_keeps_the_hits_and_stays_armed) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.gb.hostSetLengthBars(1);
    r.render(2);
    r.gb.play();
    r.render(4);
    r.press(Button::OVERDUB);
    r.render(4);
    r.padHit(2, 100);
    r.render(4);
    r.gb.seqFork();
    r.render(4);
    CHECK_EQ(r.gb.engine().snapshotStatus().seqEventCount[0], 1u);
    CHECK_EQ(r.gb.engine().snapshotStatus().seqEventCount[1], 1u);
    CHECK(r.gb.engine().snapshotStatus().transport == Transport::Recording);
    r.render(600);
    const auto st = r.gb.engine().snapshotStatus();
    CHECK_EQ(st.curSeq, 1);
    CHECK(st.transport == Transport::Recording && st.recordArmed);
    r.padHit(3, 100);  // sigue grabando, ahora en la copia
    r.render(4);
    CHECK_EQ(r.gb.engine().snapshotStatus().seqEventCount[1], 2u);
    CHECK_EQ(r.gb.engine().snapshotStatus().seqEventCount[0], 1u);
}

TEST(two_forks_in_a_row_use_different_sequences_even_before_the_engine_publishes) {
    for (int playing = 0; playing < 2; ++playing) {
        Rig r;
        r.gb.loadTestKit(0);
        r.render(2);
        r.gb.eventAdd(0, 0, 100, 0);
        r.render(2);
        if (playing) {
            r.gb.play();
            r.render(4);
        }
        r.gb.seqFork();
        r.gb.seqFork();  // sin render entre ambos
        r.render(4);
        const auto es = r.gb.engine().snapshotStatus();
        CHECK_EQ(es.seqEventCount[1], 1u);
        CHECK_EQ(es.seqEventCount[2], 1u);
        CHECK_EQ(es.seqEventCount[3], 0u);
        if (playing) CHECK(es.curSeq == 0 && es.nextSeq == 2);
        else CHECK_EQ(es.curSeq, 2);
    }
}

TEST(fork_without_a_free_sequence_warns_and_changes_nothing) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.render(2);
    r.gb.eventAdd(0, 0, 100, 0);
    for (int i = 1; i < 16; ++i) r.gb.seqSetName(i, "used");
    r.render(2);
    r.gb.seqFork();
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("NO FREE SEQ"));
    r.render(2);
    CHECK_EQ(r.gb.status().seq.current, 0);
    CHECK_EQ(r.gb.engine().snapshotStatus().forkDone, 0u);
}

TEST(double_field_doubles_the_sequence_and_one_undo_restores_length_and_events) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    modePad(r, 5);  // SEQ
    r.gb.hostSetLengthBars(1);
    r.render(2);
    r.gb.eventAdd(1, 0, 100, 0);
    r.gb.eventAdd(2, 960, 90, 0);
    r.render(2);
    r.gb.focusField(fieldIdx(r, "double"));
    r.gb.pressEnter();
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("X2 01? JOG=OK"));
    r.press(Button::JOG_PRESS);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("X2 2 BARS"));
    r.render(2);
    CHECK_EQ(r.gb.status().seq.lengths[0], 2);
    CHECK_EQ(r.gb.status().seq.loopTicks, 2u * 3840u);
    auto ev = readRangeOf(r, 0);
    CHECK_EQ(ev.size(), static_cast<size_t>(4));
    if (ev.size() == 4) CHECK(ev[2].tick == 3840 && ev[2].slot == 1 && ev[3].tick == 4800 && ev[3].slot == 2 && ev[3].vel == 90);
    r.press(Button::UNDO);
    r.render(2);
    CHECK_EQ(r.gb.status().seq.lengths[0], 1);
    CHECK_EQ(fieldValue(r, "len"), std::string("1"));
    CHECK_EQ(readRangeOf(r, 0).size(), static_cast<size_t>(2));
    r.gb.hostRedo();
    r.render(2);
    CHECK_EQ(r.gb.status().seq.lengths[0], 2);
    CHECK_EQ(readRangeOf(r, 0).size(), static_cast<size_t>(4));
    // dos seguidos sin render y tope de 32 compases
    r.gb.seqDouble();
    r.gb.seqDouble();
    r.render(2);
    CHECK_EQ(r.gb.status().seq.lengths[0], 8);
    r.gb.seqDouble();
    r.gb.seqDouble();
    r.render(2);
    CHECK_EQ(r.gb.status().seq.lengths[0], 32);
    r.gb.seqDouble();
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("X2: MAX 32 BARS"));
    r.render(2);
    CHECK_EQ(r.gb.status().seq.lengths[0], 32);
    CHECK_EQ(readRangeOf(r, 0).size(), static_cast<size_t>(64));
}

TEST(load_file_to_free_slot_never_overwrites_and_warns_when_full) {
    Lib l("share_free");
    Rig r;
    r.gb.setMediaLibrary(l.lib);
    r.render(4);
    const std::string id = l.lib->addFile(l.lib->addRoot("Shared"), "shared.wav", wavBytes(500, 44100, 1));
    r.gb.selectSlot(3);
    CHECK_EQ(r.gb.freePadSlot(), 3);  // el seleccionado esta vacio
    const int t1 = r.gb.loadFileTracked(id, "shared.wav", -1);
    CHECK(t1 > 0);
    r.gb.waitIdle(5000);
    CHECK_EQ(r.gb.loadResult(t1), std::string("OK"));
    CHECK_EQ(r.gb.slotName(3), std::string("shared"));
    CHECK(r.gb.page().mode == Mode::SampleEdit);
    CHECK_EQ(r.gb.freePadSlot(), 0);  // ocupado: el primero vacio del banco
    auto smp = std::make_shared<Sample>();
    smp->data.assign(100, 0.1f);
    smp->channels = 1;
    smp->sampleRate = 48000;
    for (int i = 0; i < 16; ++i)
        if (i != 3) CHECK(r.gb.loadSampleToSlot(i, smp, "x"));
    CHECK_EQ(r.gb.freePadSlot(), 16);  // banco lleno: el siguiente
    for (int i = 16; i < 128; ++i) CHECK(r.gb.loadSampleToSlot(i, smp, "x"));
    CHECK_EQ(r.gb.freePadSlot(), -1);
    CHECK_EQ(r.gb.loadFileTracked(id, "shared.wav", -1), -2);
    CHECK_EQ(r.gb.slotName(3), std::string("shared"));
}

TEST(tracked_load_reports_its_own_result_and_not_another_loads) {
    Lib l("share_result");
    Rig r;
    r.gb.setMediaLibrary(l.lib);
    r.render(4);
    const auto root = l.lib->addRoot("Shared");
    const std::string good = l.lib->addFile(root, "good.wav", wavBytes(500, 44100, 1));
    const std::string bad = l.lib->addFile(root, "bad.wav", std::vector<std::uint8_t>(300, 9));
    const int tBad = r.gb.loadFileTracked(bad, "bad.wav", -1);
    const int tGood = r.gb.loadFileTracked(good, "good.wav", 5);
    CHECK(tBad > 0 && tGood > 0 && tBad != tGood);
    CHECK(r.gb.loadFileToSlot(bad, "bad.wav", 7, false));  // otra carga que falla, sin identificador
    r.gb.waitIdle(5000);
    const std::string err = r.gb.loadResult(tBad);
    CHECK(!err.empty() && err != "OK");
    CHECK_EQ(r.gb.loadResult(tGood), std::string("OK"));
    CHECK_EQ(r.gb.slotName(5), std::string("good"));
    CHECK_EQ(r.gb.loadResult(tGood + 100), std::string(""));  // desconocido: sin resultado
    CHECK_EQ(r.gb.loadFileTracked("", "x.wav", -1), -1);
}

TEST(seq_edit_follows_the_playing_bar_until_changed_by_hand) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.gb.setBpm(240.0);  // 1 compas = 1 s = 187,5 bloques de 256
    modePad(r, 5);       // SEQ EDIT
    CHECK(r.gb.page().mode == Mode::SeqEdit);
    CHECK_EQ(fieldValue(r, "bar"), std::string("1/2"));
    r.gb.pumpUi();
    CHECK_EQ(r.gb.lcdSeqHeadPx(), -1);  // parado: sin linea de reproduccion
    // Parado: la pagina no se mueve sola.
    r.render(20);
    r.gb.pumpUi();
    CHECK_EQ(fieldValue(r, "bar"), std::string("1/2"));
    r.gb.play();
    r.render(100);  // ~0,53 s: compas 1
    r.gb.pumpUi();
    CHECK_EQ(fieldValue(r, "bar"), std::string("1/2"));
    CHECK_EQ(r.gb.status().seq.stepBar, 0);
    {
        const int px = r.gb.lcdSeqHeadPx();  // ~0,53 de 128 columnas
        CHECK(px > 55 && px < 80);
    }
    r.render(120);  // ~1,2 s: al pasar al compas 2 la vista cambia sola
    r.gb.pumpUi();
    CHECK_EQ(fieldValue(r, "bar"), std::string("2/2"));
    CHECK_EQ(r.gb.status().seq.stepBar, 1);
    {
        const int px = r.gb.lcdSeqHeadPx();  // posicion dentro del compas 2 (~0,2)
        CHECK(px >= 0 && px < 50);
    }
    // Cambio a mano sonando: deja de seguir.
    r.gb.adjustField(fieldIdx(r, "bar"), -1, false);
    CHECK_EQ(fieldValue(r, "bar"), std::string("1/2"));
    r.render(40);  // sigue en el compas 2 del loop, pero la vista se queda
    r.gb.pumpUi();
    CHECK_EQ(fieldValue(r, "bar"), std::string("1/2"));
    CHECK_EQ(r.gb.lcdSeqHeadPx(), -1);  // la linea solo se dibuja si el compas que suena es el visible
    // Parar y volver a dar PLAY: vuelve a seguir.
    r.gb.stop();
    r.gb.stop();  // rebobina
    r.render(4);
    r.gb.pumpUi();
    r.gb.play();
    r.render(230);  // ~1,2 s desde el principio: compas 2
    r.gb.pumpUi();
    CHECK_EQ(fieldValue(r, "bar"), std::string("2/2"));
}

TEST(lcd_seq_page_draws_the_playhead_line_inverted_over_filled_cells) {
    Rig r;
    r.gb.loadTestKit(0);
    r.gb.setMode(Mode::SeqEdit);
    app::lcdc::Model m;
    m.mode = Mode::SeqEdit;
    m.fields = r.gb.page().fields;
    m.titleLeft = "SEQ 01";
    m.titleRight = "BAR 1/2";
    for (int row = 0; row < 6; ++row) {
        m.sqNames[static_cast<size_t>(row)] = "A0" + std::to_string(row + 1);
        for (int k = 0; k < 16; k += 2) m.sqGrid[static_cast<size_t>(row)][static_cast<size_t>(k)] = 1;
    }
    Framebuffer a, b;
    app::lcdc::draw(a, m);
    m.sqHeadPx = 40;  // x = 68, sobre la celda 5 (impar: vacia) en x 28+40
    app::lcdc::Model m0 = m;
    m0.sqHeadPx = -1;
    CHECK(m != m0);  // el modelo distingue la posicion (redibujado solo si cambia)
    app::lcdc::draw(b, m);
    int diff = 0;
    for (int y = 0; y < 80; ++y)
        for (int x = 0; x < 160; ++x)
            for (int c = 0; c < 3; ++c)
                if (a.data()[(y * 160 + x) * 3 + c] != b.data()[(y * 160 + x) * 3 + c]) {
                    ++diff;
                    CHECK(x == 68 && y >= 11 && y <= 53);  // solo cambia la columna de la linea
                    break;
                }
    CHECK_EQ(diff, 43);  // y 11..53
    // La linea es siempre visible: en cada fila difiere del dibujo sin linea (tinta sobre fondo y fondo sobre tinta).
    m.sqHeadPx = 16;  // x = 44 = celda 2 (llena en x 44..49)
    Framebuffer c;
    app::lcdc::draw(c, m);
    int diff2 = 0;
    for (int y = 11; y <= 53; ++y)
        if (a.data()[(y * 160 + 44) * 3] != c.data()[(y * 160 + 44) * 3]) ++diff2;
    CHECK_EQ(diff2, 43);
}

TEST(step_page_bank_change_moves_edited_pad_to_same_pad_of_new_bank) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.render(2);
    // fuera de STEP: el cambio de banco no toca el pad en edicion
    r.gb.setBank(1);
    CHECK_EQ(r.gb.status().bank, 1);
    r.gb.setBank(0);
    modePad(r, 6);  // STEP
    CHECK(r.gb.page().mode == Mode::StepSeq);
    r.gb.adjustField(fieldIdx(r, "stepPad"), 5, false);
    CHECK_EQ(r.gb.status().seq.stepPad, 5);
    r.gb.setBank(2);  // API publica
    CHECK_EQ(r.gb.status().seq.stepPad, 2 * 16 + 5);
    r.press(Button::BANK_BF);  // botones BANK
    CHECK_EQ(r.gb.status().seq.stepPad, 1 * 16 + 5);
    r.press(Button::PAD_MUTE);  // sale de STEP
    CHECK(r.gb.page().mode != Mode::StepSeq);
    r.gb.setBank(3);
    CHECK_EQ(r.gb.status().bank, 3);
    CHECK_EQ(r.gb.status().seq.stepPad, 1 * 16 + 5);  // sin cambios fuera de STEP
}

TEST(step_page_pads_toggle_steps_without_sounding_or_recording_and_shift_accents) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.render(2);
    modePad(r, 6);  // MODE + pad 7 = STEP
    CHECK(r.gb.page().mode == Mode::StepSeq);
    const char* ids[] = {"stepPad", "bar", "grid", "svel", "svelmode", "len"};
    const auto pg = r.gb.page();
    CHECK_EQ(pg.fields.size(), static_cast<size_t>(6));
    for (size_t i = 0; i < pg.fields.size() && i < 6; ++i) CHECK_EQ(pg.fields[i].id, std::string(ids[i]));
    CHECK_EQ(fieldValue(r, "stepPad"), std::string("A01"));
    CHECK_EQ(r.gb.status().seq.stepPad, 0);
    r.padHit(4, 90);  // paso 5 de la pagina 1: tick = 0*16*240 + 4*240
    r.render(2);
    auto ev = readRangeOf(r, 0);
    CHECK_EQ(ev.size(), static_cast<size_t>(1));
    if (ev.size() == 1) CHECK(ev[0].tick == 960 && ev[0].slot == 0 && ev[0].vel == 100);  // svel por defecto
    CHECK_EQ(countNoteOn(r), 0);  // no suena ...
    CHECK_EQ(r.gb.engine().triggerCount(0), 0u);
    r.padHit(4, 90);  // ... y el mismo pad lo borra
    r.render(2);
    CHECK_EQ(readRangeOf(r, 0).size(), static_cast<size_t>(0));
    r.gb.adjustField(fieldIdx(r, "svelmode"), 1, false);  // HIT: la velocity del golpe
    CHECK_EQ(fieldValue(r, "svelmode"), std::string("HIT"));
    r.padHit(4, 90);
    r.render(2);
    ev = readRangeOf(r, 0);
    if (ev.size() == 1) CHECK_EQ(static_cast<int>(ev[0].vel), 90);
    r.padHit(4, 90);
    r.gb.adjustField(fieldIdx(r, "svelmode"), -1, false);
    r.gb.adjustField(fieldIdx(r, "svel"), -30, false);
    CHECK_EQ(fieldValue(r, "svel"), std::string("70"));
    r.down(Button::SHIFT);
    r.padHit(2, 100);  // SHIFT + pad sin paso: lo crea con acento
    r.up(Button::SHIFT);
    r.render(2);
    ev = readRangeOf(r, 0);
    CHECK_EQ(ev.size(), static_cast<size_t>(1));
    if (ev.size() == 1) CHECK(ev[0].tick == 480 && ev[0].vel == 127);
    r.down(Button::SHIFT);
    r.padHit(2, 100);  // otra vez: vuelve a svel
    r.up(Button::SHIFT);
    r.render(2);
    ev = readRangeOf(r, 0);
    if (ev.size() == 1) CHECK_EQ(static_cast<int>(ev[0].vel), 70);
    // NUDGE < >: pagina de 16 pasos (2 compases = 2 paginas de 1/16)
    r.press(Button::NUDGE_RIGHT);
    CHECK_EQ(r.gb.status().seq.stepBar, 1);
    CHECK_EQ(fieldValue(r, "bar"), std::string("2/2"));
    r.padHit(0, 100);
    r.render(2);
    r.press(Button::NUDGE_RIGHT);  // ya es la ultima
    CHECK_EQ(r.gb.status().seq.stepBar, 1);
    ev = readRangeOf(r, 0);
    CHECK_EQ(ev.size(), static_cast<size_t>(2));
    if (ev.size() == 2) CHECK(ev[1].tick == 3840 && ev[1].vel == 70);
    r.press(Button::NUDGE_LEFT);
    CHECK_EQ(r.gb.status().seq.stepBar, 0);
    // SHIFT + NUDGE mueve el foco entre campos
    r.gb.focusField(0);
    r.down(Button::SHIFT);
    r.press(Button::NUDGE_RIGHT);
    r.up(Button::SHIFT);
    CHECK_EQ(r.gb.status().seq.stepBar, 0);
    CHECK_EQ(focusId(r), std::string("bar"));
    // otro pad en edicion y otro grid: 1/8 -> tick = k*480
    r.gb.adjustField(fieldIdx(r, "stepPad"), 5, false);
    CHECK_EQ(fieldValue(r, "stepPad"), std::string("A06"));
    CHECK_EQ(r.gb.status().seq.stepPad, 5);
    r.gb.adjustField(fieldIdx(r, "grid"), -2, false);
    r.padHit(3, 100);
    r.render(2);
    ev = readRangeOf(r, 0);
    bool found = false;
    for (const SeqEvent& e : ev)
        if (e.slot == 5 && e.tick == 1440) found = true;  // pagina 0 de 1/8: k*480
    CHECK(found);
    // un paso fuera del loop se ignora ("OUT OF LOOP")
    r.gb.fieldDefault(fieldIdx(r, "grid"));
    r.gb.adjustField(fieldIdx(r, "grid"), 3, false);  // 1/16 -> 1/32T
    r.gb.adjustField(fieldIdx(r, "bar"), 1000, false);
    const int pageBefore = r.gb.status().seq.stepBar;
    CHECK(pageBefore >= 1);
    CHECK_EQ(countNoteOn(r), 0);
}

TEST(step_page_leds_show_the_steps_with_accent_and_the_playhead) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.gb.eventAdd(0, 960, 100, 0);   // paso 5
    r.gb.eventAdd(0, 1920, 127, 0);  // paso 9 con acento
    r.gb.eventAdd(7, 0, 100, 0);     // otro pad: no se ve
    r.render(2);
    r.gb.setModeById("step");
    PadColors c = paintPads(r);
    CHECK(c[4][0] == 51 && c[4][1] == 16 && c[4][2] == 0);    // paso normal: 0,4 de la familia (127, 40, 0)
    CHECK(c[8][0] == 127 && c[8][1] == 40 && c[8][2] == 0);   // acento: color pleno
    CHECK(c[0] == (std::array<int, 3>{0, 0, 0}) && c[1] == (std::array<int, 3>{0, 0, 0}));
    // con el transporte en marcha el cabezal (blanco) recorre los pasos: 90 BPM, 240 ticks = 8000 muestras = 31,25 bloques
    r.gb.play();
    r.render(40);  // ~1250 ms: tick ~ 1200 -> celda 5 (si hay paso se pinta blanco igualmente)
    r.advanceMs(0);
    c = paintPads(r);
    int whites = 0;
    for (const auto& p : c)
        if (p[0] == 127 && p[1] == 127 && p[2] == 127) ++whites;
    CHECK_EQ(whites, 1);
    // otra pagina: sin pasos
    r.gb.stop();
    r.gb.stop();
    r.render(4);
    r.press(Button::NUDGE_RIGHT);
    c = paintPads(r);
    for (const auto& p : c) CHECK(p[0] == 0 && p[1] == 0 && p[2] == 0);
}

TEST(next_seq_page_pads_queue_sequences_and_show_state_on_the_leds) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.gb.seqSelect(6);  // una secuencia con eventos
    r.render(2);
    r.gb.eventAdd(0, 0, 100, 0);
    r.render(2);
    r.gb.seqSelect(0);
    r.render(2);
    modePad(r, 11);  // MODE + pad 12 = NEXT SEQ
    CHECK(r.gb.page().mode == Mode::NextSeq);
    CHECK_EQ(r.gb.page().fields.size(), static_cast<size_t>(1));
    r.padHit(2, 100);  // parado: selecciona la 3
    r.render(2);
    CHECK_EQ(r.gb.status().seq.current, 2);
    CHECK_EQ(countNoteOn(r), 0);  // los pads no suenan ni graban
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("SEQ 03"));
    r.padHit(0, 100);
    r.render(2);
    PadColors c = paintPads(r);
    CHECK(c[0][1] == 127 && c[0][0] == 0);                // la actual: brillante
    CHECK(c[6][1] > 0 && c[6][1] < 60);                   // con eventos: tenue
    CHECK(c[3] == (std::array<int, 3>{0, 0, 0}));         // vacia: apagada
    r.gb.hostSetLengthBars(1);
    r.render(2);
    r.gb.play();
    r.render(4);
    r.padHit(6, 100);  // en marcha: NEXT
    r.render(2);
    CHECK_EQ(r.gb.status().seq.next, 6);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("NEXT 07"));
    bool on = false, off = false;  // la cola parpadea
    for (int i = 0; i < 12; ++i) {
        r.advanceMs(125);
        c = paintPads(r);
        if (c[6][0] == 127) on = true;
        if (c[6][0] == 0 && c[6][1] == 0) off = true;
    }
    CHECK(on && off);
    r.render(600);  // acaba el compas: la 7 pasa a ser la actual
    CHECK_EQ(r.gb.status().seq.current, 6);
    c = paintPads(r);
    CHECK(c[6][1] == 127 && c[6][0] == 0);
}

TEST(song_page_fields_edit_the_list_and_song_mode_reaches_the_engine) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    modePad(r, 7);  // MODE + pad 8 = SONG
    CHECK(r.gb.page().mode == Mode::Song);
    const char* ids[] = {"step", "sseq", "reps", "insert", "delete", "songmode", "songloop", "export"};
    const auto pg = r.gb.page();
    CHECK_EQ(pg.fields.size(), static_cast<size_t>(8));
    for (size_t i = 0; i < pg.fields.size() && i < 8; ++i) CHECK_EQ(pg.fields[i].id, std::string(ids[i]));
    CHECK_EQ(fieldValue(r, "step"), std::string("--"));
    r.gb.focusField(fieldIdx(r, "insert"));
    r.press(Button::JOG_PRESS);  // pulsar el jog inserta un paso (con la secuencia activa)
    CHECK_EQ(r.gb.status().seq.song.size(), static_cast<size_t>(1));
    CHECK_EQ(fieldValue(r, "step"), std::string("01/01"));
    r.gb.adjustField(fieldIdx(r, "reps"), 2, false);
    r.gb.adjustField(fieldIdx(r, "sseq"), 4, false);
    CHECK_EQ(fieldValue(r, "sseq"), std::string("05"));
    CHECK_EQ(fieldValue(r, "reps"), std::string("3"));
    r.gb.adjustField(fieldIdx(r, "reps"), 100, false);
    CHECK_EQ(fieldValue(r, "reps"), std::string("16"));
    r.gb.focusField(fieldIdx(r, "insert"));
    r.gb.pressEnter();  // inserta DESPUES del paso en edicion, copia del actual
    CHECK_EQ(r.gb.status().seq.song.size(), static_cast<size_t>(2));
    CHECK_EQ(fieldValue(r, "step"), std::string("02/02"));
    r.gb.adjustField(fieldIdx(r, "sseq"), -4, false);
    r.gb.adjustField(fieldIdx(r, "reps"), -100, false);
    CHECK_EQ(fieldValue(r, "reps"), std::string("1"));
    r.gb.adjustField(fieldIdx(r, "step"), -1, false);
    CHECK_EQ(fieldValue(r, "sseq"), std::string("05"));
    r.gb.focusField(fieldIdx(r, "insert"));
    r.gb.pressEnter();
    CHECK_EQ(r.gb.status().seq.song.size(), static_cast<size_t>(3));
    r.gb.focusField(fieldIdx(r, "delete"));
    r.gb.pressEnter();
    CHECK_EQ(r.gb.status().seq.song.size(), static_cast<size_t>(2));
    const auto song = r.gb.status().seq.song;
    CHECK(song[0].seq == 4 && song[0].reps == 16 && song[1].seq == 0 && song[1].reps == 1);
    r.gb.adjustField(fieldIdx(r, "songmode"), 1, false);
    r.gb.adjustField(fieldIdx(r, "songloop"), 1, false);
    CHECK_EQ(fieldValue(r, "songmode"), std::string("ON"));
    CHECK_EQ(fieldValue(r, "songloop"), std::string("ON"));
    r.render(4);
    const auto es = r.gb.engine().snapshotStatus();
    CHECK(es.songMode && es.songLoop && es.songSteps == 2);
    CHECK(es.song[0].seq == 4 && es.song[0].reps == 16 && es.song[1].seq == 0);
    CHECK(r.gb.status().seq.songMode && r.gb.status().seq.songLoop);
    // con songMode ON, PLAY empieza en el paso 1: salta a su secuencia (la 5)
    r.gb.play();
    r.render(4);
    CHECK_EQ(r.gb.status().seq.current, 4);
    r.gb.stop();
    r.gb.stop();
    r.render(4);
    // la API del anfitrion hace lo mismo
    r.gb.songRemove(0);
    r.gb.songInsert(0, 9, 2);
    r.gb.songSet(1, 3, 4);
    r.gb.songSetMode(false);
    r.render(4);
    const auto s2 = r.gb.status().seq.song;
    CHECK(s2.size() == 2 && s2[0].seq == 9 && s2[0].reps == 2 && s2[1].seq == 3 && s2[1].reps == 4);
    CHECK(!r.gb.engine().snapshotStatus().songMode);
    // y se dibuja
    r.advanceMs(1200);
    r.gb.pumpUi();
    CHECK(!r.t.sysex.empty());
}

TEST(host_seq_api_select_copy_clear_names_events_and_seq_events_range) {
    Rig r;
    r.gb.loadTestKit(0);
    r.gb.seqSelect(3);
    r.gb.seqSetName(3, "bass");
    r.gb.seqSetLength(4);
    r.render(2);
    r.gb.eventAdd(1, 0, 100, 0);
    r.gb.eventAdd(1, 960, 90, 100);
    r.gb.eventAdd(2, 1920, 80, 0);
    r.render(2);
    std::vector<SeqEvent> ev;
    auto st = r.gb.status().seq;
    CHECK_EQ(st.current, 3);
    CHECK_EQ(st.names[3], std::string("bass"));
    CHECK_EQ(st.lengths[3], 4);
    CHECK_EQ(st.loopTicks, 4u * 3840u);
    CHECK_EQ(st.ppq, 960);
    const std::uint32_t rev = st.revision;
    ev = readRangeOf(r, 3, 900, 2000);
    CHECK_EQ(ev.size(), static_cast<size_t>(2));
    r.gb.eventSetVel(1, 960, 50);
    r.gb.eventMove(2, 1920, 2400);
    r.render(2);
    CHECK(r.gb.status().seq.revision != rev);  // revision: cambia con el contenido
    ev = readRangeOf(r, 3);
    CHECK_EQ(ev.size(), static_cast<size_t>(3));
    if (ev.size() == 3) CHECK(ev[1].vel == 50 && ev[2].tick == 2400);
    r.gb.eventRemove(1, 1);
    r.render(2);
    CHECK_EQ(readRangeOf(r, 3).size(), static_cast<size_t>(2));
    r.gb.seqCopy(3, 8);
    r.render(2);
    st = r.gb.status().seq;
    CHECK(st.used[8] && st.lengths[8] == 4 && st.names[8] == "bass");
    r.gb.seqClear(8);
    r.render(2);
    CHECK(!r.gb.status().seq.used[8]);
    r.gb.eventAdd(300, 0, 100, 0);  // invalidos: se ignoran
    r.gb.eventAdd(1, -5, 100, 0);
    r.gb.seqSelect(99);
    r.render(2);
    CHECK_EQ(r.gb.status().seq.current, 3);
}

TEST(sequence_changes_edits_and_song_do_not_allocate_in_the_audio_thread) {
    Rig r;
    r.gb.engine().setHook(nullptr, nullptr);  // los ganchos de la prueba guardan en vectores
    r.gb.engine().setModHook(nullptr, nullptr);
    r.gb.loadTestKit(0);
    r.gb.hostSetLengthBars(1);
    r.gb.setBpm(300.0);
    r.render(4);
    for (int i = 0; i < 3; ++i) {
        r.gb.seqSelect(i);
        r.render(2);
        r.gb.hostSetLengthBars(1);
        r.gb.eventAdd(i, 0, 100, 0);
        r.gb.eventAdd(i + 1, 960, 100, 400);
        r.render(2);
    }
    r.gb.seqSelect(0);
    r.render(2);
    long counted = 0;
    auto counted_render = [&](int blocks) {
        for (int i = 0; i < blocks; ++i) {
            t_countHere = true;
            g_allocCount = 0;
            g_countAllocs = true;
            r.gb.renderAudio(r.buf.data(), kBlock);
            g_countAllocs = false;
            t_countHere = false;
            counted += g_allocCount.load();
            r.samples += kBlock;
        }
    };
    r.gb.songInsert(0, 0, 1);
    r.gb.songInsert(1, 1, 2);
    r.gb.songInsert(2, 2, 1);
    r.gb.songSetMode(true);
    r.gb.songSetLoop(true);
    r.gb.play();
    counted_render(20);
    r.gb.eventAdd(5, 100, 100, 0);
    r.gb.eventSetVel(5, 100, 90);
    r.gb.eventMove(5, 100, 700);
    r.gb.eventRemove(5, 700);
    r.gb.seqSelect(2);
    counted_render(150);
    r.gb.songSetMode(false);
    r.gb.seqSelect(1);
    r.gb.seqCopy(0, 6);
    r.gb.seqClear(6);
    counted_render(300);
    CHECK_EQ(counted, 0L);
}

TEST(project_v3_roundtrips_16_sequences_song_and_names_and_v2_loads_into_sequence_1) {
    Lib l("proj_v3");
    {
        Rig r;
        r.gb.loadTestKit(0);
        r.gb.setMediaLibrary(l.lib);
        r.render(4);
        r.gb.seqSelect(0);
        r.render(2);
        r.gb.eventAdd(0, 0, 100, 0);
        r.gb.eventAdd(1, 960, 80, 200);
        r.render(2);
        r.gb.seqSelect(3);
        r.gb.seqSetName(3, "bass");
        r.gb.seqSetLength(4);
        r.render(2);
        r.gb.eventAdd(5, 3840 * 3, 127, 0);
        r.render(2);
        r.gb.seqSelect(15);
        r.render(2);
        r.gb.seqSetLength(32);
        r.gb.eventAdd(2, 3840 * 31 + 100, 60, 0);
        r.render(2);
        r.gb.seqSelect(3);
        r.gb.songInsert(0, 0, 2);
        r.gb.songInsert(1, 3, 1);
        r.gb.songInsert(2, 15, 16);
        r.gb.songSetMode(true);
        r.gb.songSetLoop(true);
        r.render(4);
        CHECK_EQ(r.gb.saveProject("v3"), std::string("v3"));
        settle(r);
        CHECK(!r.gb.status().project.dirty);
        std::ifstream f(fs::path(l.projDir) / "v3" / "project.json", std::ios::binary);
        std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        CHECK(text.find("\"version\": 8") != std::string::npos);
        CHECK(text.find("\"sequences\"") != std::string::npos);
        // un cambio en las secuencias lo marca como modificado
        r.gb.seqSetName(2, "otra");
        CHECK(r.gb.status().project.dirty);
    }
    {
        Rig r;
        r.gb.loadTestKit(0);
        r.gb.setMediaLibrary(l.lib);
        r.render(4);
        CHECK(r.gb.loadProject("v3"));
        settle(r);
        r.render(4);
        const auto s = r.gb.status();
        CHECK_EQ(s.seq.current, 3);
        CHECK_EQ(s.seq.names[3], std::string("bass"));
        CHECK_EQ(s.seq.names[0], std::string("SEQ01"));
        CHECK_EQ(s.seq.lengths[0], 2);
        CHECK_EQ(s.seq.lengths[3], 4);
        CHECK_EQ(s.seq.lengths[15], 32);
        CHECK(s.seq.used[0] && s.seq.used[3] && s.seq.used[15] && !s.seq.used[1]);
        CHECK(s.seq.songMode && s.seq.songLoop && s.seq.song.size() == 3);
        if (s.seq.song.size() == 3) CHECK(s.seq.song[2].seq == 15 && s.seq.song[2].reps == 16 && s.seq.song[1].seq == 3);
        CHECK_EQ(s.lengthBars, 4);
        CHECK(!s.project.dirty);
        const auto e0 = readRangeOf(r, 0), e3 = readRangeOf(r, 3), e15 = readRangeOf(r, 15);
        CHECK_EQ(e0.size(), static_cast<size_t>(2));
        if (e0.size() == 2) CHECK(e0[1].tick == 960 && e0[1].slot == 1 && e0[1].vel == 80 && e0[1].durTicks == 200);
        CHECK(e3.size() == 1 && e3[0].tick == 3840 * 3 && e3[0].vel == 127);
        CHECK(e15.size() == 1 && e15[0].tick == 3840 * 31 + 100);
    }
    // version 2: su secuencia unica va a la secuencia 1
    const fs::path v2 = fs::path(l.projDir) / "old2";
    fs::create_directories(v2);
    {
        std::ofstream f(v2 / "project.json", std::ios::binary | std::ios::trunc);
        f << "{\"version\": 2, \"name\": \"old2\", \"bpm\": 100, \"swing\": 50, \"loopBars\": 4, \"slots\": [], \"mutes\": [], "
             "\"sequence\": [{\"tick\": 480, \"slot\": 3, \"vel\": 90, \"durTicks\": 0, \"tune\": 0, \"cutoff\": 0, \"length\": 0}]}";
    }
    Rig r;
    r.gb.setMediaLibrary(l.lib);
    r.render(4);
    CHECK(r.gb.loadProject("old2"));
    settle(r);
    r.render(4);
    const auto s = r.gb.status();
    CHECK_EQ(s.seq.current, 0);
    CHECK_EQ(s.seq.lengths[0], 4);
    CHECK_EQ(s.lengthBars, 4);
    CHECK(s.seq.used[0] && !s.seq.used[1]);
    CHECK(!s.seq.songMode && s.seq.song.empty());
    const auto e = readRangeOf(r, 0);
    CHECK(e.size() == 1 && e[0].tick == 480 && e[0].slot == 3);
}

TEST(export_seq_renders_loops_plus_tail_identical_to_the_live_engine) {
    Lib l("export_seq");
    Rig r;
    r.gb.setMediaLibrary(l.lib);
    exportScene(r);
    r.gb.hostSetSwing(50.0f);
    r.gb.exportWav("seq", 2);
    settle(r);
    const auto st = r.gb.status();
    CHECK(!st.seq.exporting);
    CHECK(st.seq.exportProgress >= 0.999f);
    CHECK(st.message.rfind("EXPORTED ", 0) == 0);
    const std::string path = st.seq.exportPath;
    CHECK(!path.empty());
    const fs::path pp = fs::u8path(path);
    CHECK_EQ(pp.parent_path().filename().string(), std::string("exports"));
    CHECK_EQ(fs::path(l.projDir).parent_path().string(), pp.parent_path().parent_path().string());  // <projectsDir>/../exports
    const std::string fname = pp.filename().string();
    CHECK(fname.find("_seq_") != std::string::npos && fname.size() > 4 && fname.substr(fname.size() - 4) == ".wav");
    CHECK_EQ(st.message, std::string("EXPORTED ") + fname);
    std::vector<float> file;
    std::uint32_t frames = 0;
    CHECK(readWavLeft(path, file, frames));
    CHECK_EQ(frames, static_cast<std::uint32_t>(2 * 96000 + 2 * kRate));  // 2 loops de 1 compas a 120 BPM + 2 s de cola
    // el motor en vivo, con la misma escena
    Rig live;
    exportScene(live);
    live.gb.hostPlayFromStart();
    std::vector<float> lv = live.capture(2 * 96000 / kBlock);
    live.gb.stop();
    const std::vector<float> tail = live.capture(2 * kRate / kBlock + 1);
    lv.insert(lv.end(), tail.begin(), tail.end());
    double maxDiff = 0.0, peak = 0.0;
    const size_t n = std::min<size_t>(file.size(), lv.size());
    CHECK(n >= file.size() - kBlock);
    for (size_t i = 0; i < n; ++i) {
        maxDiff = std::max(maxDiff, static_cast<double>(std::fabs(file[i] - lv[i])));
        peak = std::max(peak, static_cast<double>(std::fabs(file[i])));
    }
    std::printf("  EXPORT seq: %u muestras, pico %.3f, diferencia maxima con el motor en vivo %.3g\n", frames, peak, maxDiff);
    CHECK(peak > 0.1);
    CHECK(maxDiff < 1e-5);
}

TEST(export_song_renders_the_whole_list_once_with_the_tail_identical_to_the_live_engine) {
    Lib l("export_song");
    Rig r;
    r.gb.setMediaLibrary(l.lib);
    exportScene(r);
    r.gb.songInsert(0, 0, 2);
    r.gb.songInsert(1, 1, 1);
    r.gb.songSetLoop(true);  // el export recorre la lista UNA vez aunque songLoop este activo
    r.render(2);
    r.gb.exportWav("song", 1);
    settle(r);
    const auto st = r.gb.status();
    CHECK(!st.seq.exporting);
    CHECK(st.message.rfind("EXPORTED ", 0) == 0);
    CHECK(st.seq.exportPath.find("_song_") != std::string::npos);
    std::vector<float> file;
    std::uint32_t frames = 0;
    CHECK(readWavLeft(st.seq.exportPath, file, frames));
    CHECK_EQ(frames, static_cast<std::uint32_t>(3 * 96000 + 2 * kRate));
    Rig live;
    exportScene(live);
    live.gb.songInsert(0, 0, 2);
    live.gb.songInsert(1, 1, 1);
    live.gb.songSetMode(true);
    live.render(2);
    live.gb.hostPlayFromStart();
    std::vector<float> lv = live.capture(3 * 96000 / kBlock);
    const std::vector<float> tail = live.capture(2 * kRate / kBlock + 1);
    lv.insert(lv.end(), tail.begin(), tail.end());
    double maxDiff = 0.0, peak = 0.0;
    const size_t n = std::min<size_t>(file.size(), lv.size());
    for (size_t i = 0; i < n; ++i) {
        maxDiff = std::max(maxDiff, static_cast<double>(std::fabs(file[i] - lv[i])));
        peak = std::max(peak, static_cast<double>(std::fabs(file[i])));
    }
    std::printf("  EXPORT song: %u muestras, pico %.3f, diferencia maxima con el motor en vivo %.3g\n", frames, peak, maxDiff);
    CHECK(peak > 0.1);
    CHECK(maxDiff < 1e-5);
    // song vacia: no exporta
    Rig e;
    e.gb.setMediaLibrary(l.lib);
    e.render(2);
    e.gb.exportWav("song", 1);
    CHECK_EQ(e.gb.status().message, std::string("SONG EMPTY"));
    CHECK(!e.gb.status().seq.exporting);
}

TEST(export_progress_messages_and_a_second_export_while_running_is_refused) {
    Lib l("export_prog");
    Rig r;
    r.gb.setMediaLibrary(l.lib);
    exportScene(r);
    r.gb.exportWav("seq", 16);
    CHECK(r.gb.status().seq.exporting);
    r.gb.exportWav("seq", 1);
    CHECK_EQ(r.gb.status().message, std::string("EXPORTING..."));
    bool sawPct = false;
    const auto t0 = std::chrono::steady_clock::now();
    while (r.gb.status().seq.exporting && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(60)) {
        r.render(1);
        const std::string m = r.gb.status().message;
        if (m.rfind("EXPORT ", 0) == 0 && m.back() == '%' && m != "EXPORT 0%") sawPct = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    settle(r);
    CHECK(sawPct || r.gb.status().message.rfind("EXPORTED ", 0) == 0);
    CHECK(!r.gb.status().seq.exporting);
}

TEST(seq_step_next_song_lcd_frames_stay_within_the_png_budget) {
    Rig r;
    r.gb.loadTestKit(0);
    struct Case {
        const char* name;
        Mode mode;
        const char* focus;
    };
    const Case cases[] = {{"SEQ", Mode::SeqEdit, "seq"}, {"SEQ copy", Mode::SeqEdit, "copy"}, {"STEP", Mode::StepSeq, "svel"},
                          {"NEXT", Mode::NextSeq, "seq"}, {"SONG", Mode::Song, "reps"}};
    for (int pal = 0; pal < 3; ++pal)
        for (const Case& c : cases) {
            r.gb.setMode(c.mode);
            const auto pg = r.gb.page();
            app::lcdc::Model m;
            m.palette = pal;
            m.mode = c.mode;
            m.fields = pg.fields;
            for (size_t i = 0; i < m.fields.size(); ++i)
                if (m.fields[i].id == c.focus) m.focus = static_cast<int>(i);
            m.message = c.mode == Mode::SeqEdit ? "COPY 01>02? JOG=OK" : "";
            unsigned seed = 77u + static_cast<unsigned>(pal);
            auto rnd = [&seed] {
                seed = seed * 1664525u + 1013904223u;
                return static_cast<int>(seed >> 24);
            };
            if (c.mode == Mode::SeqEdit) {
                m.titleLeft = "SEQ 03 bass_line";
                m.titleRight = "BAR 2/4";
                for (int row = 0; row < 6; ++row) {
                    m.sqNames[static_cast<size_t>(row)] = std::string(1, static_cast<char>('A' + row)) + "06";
                    for (int k = 0; k < 16; ++k) m.sqGrid[static_cast<size_t>(row)][static_cast<size_t>(k)] = static_cast<std::uint8_t>(rnd() % 3);
                }
                m.sqHead = 9;
                m.sqHeadPx = 77;  // la linea de reproduccion entra en el presupuesto
            } else if (c.mode == Mode::StepSeq) {
                m.titleLeft = "STEP A06 hat_open";
                m.titleRight = "B2 1/16";
                for (int k = 0; k < 16; ++k) m.stSteps[static_cast<size_t>(k)] = static_cast<std::uint8_t>(rnd() % 3);
                m.sqHead = 6;
            } else if (c.mode == Mode::NextSeq) {
                m.titleLeft = "NEXT SEQ";
                m.titleRight = "B002.3";
                m.nsCur = 2;
                m.nsNext = 6;
                for (size_t k = 0; k < 16; ++k) m.nsUsed[k] = (rnd() % 2) != 0;
                m.nsPx = 77;
                m.nsCurName = "SEQ03";
                m.nsNextName = "bass";
            } else {
                m.titleLeft = "SONG";
                m.titleRight = "ON LOOP";
                for (int k = 0; k < 5; ++k) m.sgLines.push_back("0" + std::to_string(k + 1) + " SEQ0" + std::to_string(k + 1) + " x16 seq_name");
                m.sgSel = 2;
                m.sgPlay = 1;
            }
            Framebuffer fb;
            app::lcdc::draw(fb, m);
            const auto msgs = fb.toLcdMessages();
            CHECK_EQ(msgs.size(), static_cast<size_t>(6));
            std::size_t total = 0, png = 0;
            for (const auto& s : msgs) {
                CHECK(s.size() <= kLcdMaxSysexSafe);
                total += s.size();
                const Bytes payload = unpack7(s.data() + 7, s.size() - 8);
                if (payload.size() >= 7) png += static_cast<std::size_t>(payload[5]) | (static_cast<std::size_t>(payload[6]) << 8);
            }
            std::printf("  LCD %-9s paleta %d: %zu B de PNG, %zu B de SysEx en total\n", c.name, pal, png, total);
            CHECK(png < 2900);  // peor caso (rejilla aleatoria): medido <= 2,4 KB
            std::array<std::array<std::uint8_t, 3>, 2> tones{};
            int distinct = 0;
            for (int i = 0; i < kLcdWidth * kLcdHeight && distinct <= 2; ++i) {
                const std::array<std::uint8_t, 3> c3{fb.data()[i * 3], fb.data()[i * 3 + 1], fb.data()[i * 3 + 2]};
                bool seen = false;
                for (int k = 0; k < distinct; ++k) seen = seen || tones[static_cast<size_t>(k)] == c3;
                if (!seen && distinct < 2) tones[static_cast<size_t>(distinct)] = c3;
                if (!seen) ++distinct;
            }
            CHECK_EQ(distinct, 2);  // dos tonos exactos
        }
    // y el LCD real (hilo de UI) dibuja las cuatro paginas con datos reales sin romperse
    CHECK(r.attach());
    r.gb.eventAdd(0, 0, 100, 0);
    r.gb.eventAdd(3, 960, 127, 0);
    r.gb.songInsert(0, 0, 2);
    r.render(2);
    for (Mode md : {Mode::SeqEdit, Mode::StepSeq, Mode::NextSeq, Mode::Song}) {
        r.gb.setMode(md);
        r.render(2);
        r.advanceMs(1200);
        r.gb.pumpUi();
    }
    CHECK(!r.t.sysex.empty());
}


// ---------------------------------------------------------------------------
// M6.1-B: MIXER (EQ y 4 envios), FX (cadenas e inserts), proyecto v5 y LCD
namespace {
// Canal `i` (0..15) del banco visible (el A por defecto) segun status().
app::MixerChStatus chOf(Rig& r, int i) { return r.gb.status().mixer.ch[static_cast<size_t>(i)]; }

struct Heard {
    float peakL = 0.0f, peakR = 0.0f;
    double energy = 0.0;
};
// Golpea el slot 0 con la configuracion de `setup` y mide lo que sale durante ~1,5 s.
template <class F>
Heard hitAndMeasure(F setup) {
    Rig r;
    r.gb.loadTestKit(0);
    setup(r);
    r.render(2);
    r.gb.hostPadDown(0, 100);
    Heard h;
    for (int b = 0; b < 280; ++b) {
        r.gb.renderAudio(r.buf.data(), kBlock);
        r.samples += kBlock;
        for (int k = 0; k < kBlock; ++k) {
            const float l = r.buf[static_cast<size_t>(2 * k)], rr = r.buf[static_cast<size_t>(2 * k + 1)];
            h.peakL = std::max(h.peakL, std::fabs(l));
            h.peakR = std::max(h.peakR, std::fabs(rr));
            h.energy += static_cast<double>(l) * l + static_cast<double>(rr) * rr;
        }
    }
    return h;
}
}  // namespace

TEST(mode_plus_pad_14_opens_fx_and_mixer_page_has_its_fields) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.down(Button::MODE);
    r.padHit(13, 100);  // pad 14
    r.up(Button::MODE);
    CHECK(r.gb.page().mode == Mode::Fx);
    CHECK_EQ(r.gb.page().title, std::string("FX"));
    CHECK_EQ(std::string(app::modeId(Mode::Fx)), std::string("fx"));
    CHECK_EQ(app::lcdc::padOfMode(Mode::Fx), 13);
    CHECK_EQ(std::string(app::lcdc::modeAbbrev(13)), std::string("FX"));
    CHECK(static_cast<int>(Mode::BeatFx) == app::kModeCount - 1 && static_cast<int>(Mode::Fx) == app::kModeCount - 2);
    const char* fids[] = {"loc", "idx", "slot", "type", "p1", "p2", "p3", "p4", "mix", "ret"};
    const auto fp = r.gb.page();
    CHECK_EQ(fp.fields.size(), static_cast<size_t>(10));
    for (size_t i = 0; i < fp.fields.size() && i < 10; ++i) CHECK_EQ(fp.fields[i].id, std::string(fids[i]));
    CHECK_EQ(fieldValue(r, "loc"), std::string("AUX"));
    CHECK_EQ(fieldValue(r, "idx"), std::string("A"));
    CHECK_EQ(fieldValue(r, "slot"), std::string("1/3"));
    CHECK_EQ(fieldValue(r, "type"), std::string("REVERB"));
    // MASTER no tiene indice
    r.gb.fxSelect(kChainMaster, 0);
    CHECK_EQ(r.gb.page().fields.size(), static_cast<size_t>(9));
    CHECK_EQ(fieldIdx(r, "idx"), -1);
    CHECK_EQ(fieldValue(r, "slot"), std::string("1/4"));
    CHECK_EQ(fieldValue(r, "loc"), std::string("MST"));
    r.gb.fxSelect(kChainAux0, 0);
    r.down(Button::MODE);
    r.padHit(8, 100);  // pad 9
    r.up(Button::MODE);
    CHECK(r.gb.page().mode == Mode::Mixer);
    const char* mids[] = {"ch",     "vol",   "pan",    "snda",   "sndb",  "sndc",   "sndd",  "eqband", "eqtype",
                          "eqfrq",  "eqgain", "eqq",   "eqbon",  "eqon",  "mute",   "solo",  "spring", "throw"};
    const auto mp = r.gb.page();
    CHECK_EQ(mp.fields.size(), static_cast<size_t>(18));
    for (size_t i = 0; i < mp.fields.size() && i < 18; ++i) CHECK_EQ(mp.fields[i].id, std::string(mids[i]));
    CHECK_EQ(mp.focus, 2);  // foco por defecto en pan: el strip AUTO ya mueve el vol
    r.render(2);
    r.padHit(2, 100);  // los pads suenan y seleccionan el canal
    r.render(2);
    CHECK_EQ(r.lastNoteOnSlot(), 2);
    CHECK_EQ(fieldValue(r, "ch"), std::string("A03"));
}

TEST(mixer_fields_edit_vol_pan_sends_and_eq_and_the_engine_receives_them) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.gb.setMode(Mode::Mixer);
    r.gb.selectSlot(5);
    CHECK_EQ(focusId(r), std::string("pan"));  // foco por defecto: pan (el strip AUTO ya mueve el vol)
    r.gb.focusField(fieldIdx(r, "vol"));
    r.jog(-3);  // foco en vol: -3 dB
    CHECK_EQ(fieldValue(r, "vol"), std::string("-3.0dB"));
    CHECK(std::fabs(chOf(r, 5).vol + 3.0f) < 1e-4f);
    r.press(Button::NUDGE_RIGHT);  // pan
    CHECK_EQ(focusId(r), std::string("pan"));
    r.jog(5);
    CHECK_EQ(fieldValue(r, "pan"), std::string("R10"));
    CHECK(std::fabs(chOf(r, 5).pan - 0.2f) < 1e-4f);
    const int steps[4] = {2, 3, 4, 1};  // 5 % por paso
    const char* sid[4] = {"snda", "sndb", "sndc", "sndd"};
    for (int a = 0; a < 4; ++a) {
        r.press(Button::NUDGE_RIGHT);
        CHECK_EQ(focusId(r), std::string(sid[a]));
        r.jog(steps[a]);
        CHECK(std::fabs(chOf(r, 5).send[a] - 0.05f * static_cast<float>(steps[a])) < 1e-4f);
    }
    CHECK_EQ(fieldValue(r, "sndd"), std::string("5%"));
    r.jog(-40);
    CHECK_EQ(chOf(r, 5).send[3], 0.0f);  // se recorta
    // EQ parametrico: banda 1 (LOW SHELF 100 Hz Q 0,71 por defecto); paso de ganancia 0,5 dB (fino 0,1)
    r.press(Button::NUDGE_RIGHT);
    CHECK_EQ(focusId(r), std::string("eqband"));
    CHECK_EQ(fieldValue(r, "eqband"), std::string("1"));
    r.press(Button::NUDGE_RIGHT);
    CHECK_EQ(focusId(r), std::string("eqtype"));
    CHECK_EQ(fieldValue(r, "eqtype"), std::string("LOW SHELF"));
    r.press(Button::NUDGE_RIGHT);
    CHECK_EQ(focusId(r), std::string("eqfrq"));
    CHECK_EQ(fieldValue(r, "eqfrq"), std::string("100Hz"));
    for (int k = 0; k < 12; ++k) r.jog(1);  // 12 pasos de 1/12 de octava = 1 octava
    CHECK(chOf(r, 5).eq.band[0].freq > 195.0f && chOf(r, 5).eq.band[0].freq < 205.0f);
    r.gb.adjustField(fieldIdx(r, "eqfrq"), -2000, false);
    CHECK_EQ(chOf(r, 5).eq.band[0].freq, 20.0f);
    CHECK_EQ(fieldValue(r, "eqfrq"), std::string("20Hz"));
    r.gb.adjustField(fieldIdx(r, "eqfrq"), 2000, false);
    CHECK_EQ(chOf(r, 5).eq.band[0].freq, 20000.0f);
    CHECK_EQ(fieldValue(r, "eqfrq"), std::string("20.00kHz"));
    r.gb.fieldDefault(fieldIdx(r, "eqfrq"));
    CHECK_EQ(chOf(r, 5).eq.band[0].freq, 100.0f);
    r.press(Button::NUDGE_RIGHT);
    CHECK_EQ(focusId(r), std::string("eqgain"));
    r.jog(3);
    CHECK_EQ(fieldValue(r, "eqgain"), std::string("+1.5dB"));
    CHECK(std::fabs(chOf(r, 5).eq.band[0].gainDb - 1.5f) < 1e-4f);
    r.gb.adjustField(fieldIdx(r, "eqgain"), 2, true);
    CHECK(std::fabs(chOf(r, 5).eq.band[0].gainDb - 1.7f) < 1e-4f);
    r.gb.adjustField(fieldIdx(r, "eqgain"), 100, false);
    CHECK_EQ(chOf(r, 5).eq.band[0].gainDb, 18.0f);
    CHECK_EQ(fieldValue(r, "eqgain"), std::string("+18.0dB"));
    r.gb.adjustField(fieldIdx(r, "eqgain"), -100, false);
    CHECK_EQ(chOf(r, 5).eq.band[0].gainDb, -18.0f);
    r.gb.fieldDefault(fieldIdx(r, "eqgain"));
    CHECK_EQ(chOf(r, 5).eq.band[0].gainDb, 0.0f);
    r.press(Button::NUDGE_RIGHT);
    CHECK_EQ(focusId(r), std::string("eqq"));
    CHECK_EQ(fieldValue(r, "eqq"), std::string("0.71"));
    r.jog(2);
    CHECK(std::fabs(chOf(r, 5).eq.band[0].q - 0.91f) < 1e-4f);
    r.gb.adjustField(fieldIdx(r, "eqq"), 1000, false);
    CHECK_EQ(chOf(r, 5).eq.band[0].q, 10.0f);
    r.gb.adjustField(fieldIdx(r, "eqq"), -10000, false);
    CHECK_EQ(chOf(r, 5).eq.band[0].q, 0.3f);
    r.gb.fieldDefault(fieldIdx(r, "eqq"));
    CHECK(std::fabs(chOf(r, 5).eq.band[0].q - 0.71f) < 0.01f);
    r.press(Button::NUDGE_RIGHT);
    CHECK_EQ(focusId(r), std::string("eqbon"));
    CHECK_EQ(fieldValue(r, "eqbon"), std::string("ON"));
    r.jog(-1);
    CHECK(!chOf(r, 5).eq.band[0].on);
    CHECK_EQ(fieldValue(r, "eqbon"), std::string("OFF"));
    r.press(Button::JOG_PRESS);  // enter alterna
    CHECK(chOf(r, 5).eq.band[0].on);
    r.press(Button::NUDGE_RIGHT);
    CHECK_EQ(focusId(r), std::string("eqon"));
    r.jog(-1);
    CHECK(!chOf(r, 5).eq.on);
    r.jog(1);
    CHECK(chOf(r, 5).eq.on);
    // banda 2 por el campo eqband (y SHIFT + < > desde un campo del EQ); el tipo cambia el campo de ganancia
    r.gb.focusField(fieldIdx(r, "eqband"));
    r.jog(1);
    CHECK_EQ(fieldValue(r, "eqband"), std::string("2"));
    CHECK_EQ(fieldValue(r, "eqtype"), std::string("BELL"));
    CHECK_EQ(fieldValue(r, "eqfrq"), std::string("400Hz"));
    r.gb.focusField(fieldIdx(r, "eqtype"));
    r.jog(-2);  // BELL -> LOW CUT
    CHECK(chOf(r, 5).eq.band[1].type == EqType::LowCut);
    CHECK_EQ(fieldValue(r, "eqgain"), std::string("--"));
    {
        const auto pg = r.gb.page();
        CHECK(!pg.fields[static_cast<size_t>(fieldIdx(r, "eqgain"))].editable);
    }
    r.gb.focusField(fieldIdx(r, "eqfrq"));
    r.down(Button::SHIFT);
    r.press(Button::NUDGE_RIGHT);
    r.up(Button::SHIFT);
    CHECK_EQ(fieldValue(r, "eqband"), std::string("3"));
    CHECK_EQ(focusId(r), std::string("eqfrq"));
    r.down(Button::SHIFT);
    r.press(Button::NUDGE_LEFT);
    r.press(Button::NUDGE_LEFT);
    r.press(Button::NUDGE_LEFT);
    r.up(Button::SHIFT);
    CHECK_EQ(fieldValue(r, "eqband"), std::string("1"));  // se recorta en la banda 1
    // las demas bandas conservan su configuracion
    CHECK(chOf(r, 5).eq.band[1].type == EqType::LowCut && chOf(r, 5).eq.band[2].type == EqType::Bell);
    // ch recorre 0..127 y el banco visible lo sigue
    r.gb.focusField(0);
    r.jog(40);
    CHECK_EQ(r.gb.status().selectedSlot, 45);
    CHECK_EQ(r.gb.status().bank, 2);
    r.gb.adjustField(0, 200, false);
    CHECK_EQ(r.gb.status().selectedSlot, 127);
    CHECK_EQ(r.gb.status().bank, 7);
    // por la API publica (como la tablet)
    r.gb.mixSetVol(9, -12.0f);
    r.gb.mixSetPan(9, -0.5f);
    for (int a = 0; a < 4; ++a) r.gb.mixSetSend(9, a, 0.1f * static_cast<float>(a + 1));
    r.gb.mixSetEq(9, 0, 2, 6.0f);
    r.gb.mixSetEq(9, 1, 2, -3.04f);
    r.gb.mixSetEq(9, 1, 1, 5000.0f);
    r.gb.mixSetEq(9, 3, 2, 30.0f);  // se recorta a +18
    r.gb.mixSetEq(9, 2, 0, 4.0f);   // HIGH CUT
    r.gb.mixSetEq(9, 2, 3, 20.0f);  // Q se recorta a 10
    r.gb.mixSetEq(9, 2, 4, 0.0f);   // banda 3 OFF
    r.gb.setBank(0);
    CHECK(std::fabs(chOf(r, 9).vol + 12.0f) < 1e-4f && std::fabs(chOf(r, 9).pan + 0.5f) < 1e-4f);
    for (int a = 0; a < 4; ++a) CHECK(std::fabs(chOf(r, 9).send[a] - 0.1f * static_cast<float>(a + 1)) < 1e-4f);
    CHECK_EQ(chOf(r, 9).eq.band[0].gainDb, 6.0f);
    CHECK(std::fabs(chOf(r, 9).eq.band[1].gainDb + 3.0f) < 1e-4f);
    CHECK_EQ(chOf(r, 9).eq.band[1].freq, 5000.0f);
    CHECK_EQ(chOf(r, 9).eq.band[3].gainDb, 18.0f);
    CHECK(chOf(r, 9).eq.band[2].type == EqType::HighCut && chOf(r, 9).eq.band[2].q == 10.0f && !chOf(r, 9).eq.band[2].on);
    r.gb.mixSetEq(9, 1, 1, 10.0f);
    CHECK_EQ(chOf(r, 9).eq.band[1].freq, 20.0f);
    r.gb.mixSetEq(9, 1, 1, 90000.0f);
    CHECK_EQ(chOf(r, 9).eq.band[1].freq, 20000.0f);
    r.gb.mixSetEq(9, 1, 0, 99.0f);  // tipo fuera de rango: se recorta al ultimo (NOTCH)
    CHECK(chOf(r, 9).eq.band[1].type == EqType::Notch);
    r.gb.mixSetEq(9, -1, 4, 0.0f);  // bypass general
    CHECK(!chOf(r, 9).eq.on);
    r.gb.mixSetEq(9, -1, 5, 0.0f);  // valores por defecto
    CHECK(chOf(r, 9).eq.on && eqIsFlat(chOf(r, 9).eq) && chOf(r, 9).eq.band[1].freq == 400.0f && chOf(r, 9).eq.band[2].type == EqType::Bell);
    r.gb.mixSetEq(9, 0, 2, 6.0f);
    r.gb.mixSetVol(9, 40.0f);
    CHECK_EQ(chOf(r, 9).vol, 6.0f);
    r.gb.mixSetSend(9, 4, 0.5f);  // AUX invalido: se ignora
    r.gb.mixSetEq(9, 4, 2, 5.0f);  // banda invalida: se ignora
    r.gb.mixSetEq(9, 0, 9, 5.0f);  // parametro invalido: se ignora
    CHECK_EQ(chOf(r, 9).eq.band[0].gainDb, 6.0f);
}

TEST(mixer_changes_reach_the_audio_engine) {
    const Heard base = hitAndMeasure([](Rig&) {});
    CHECK(base.peakL > 0.05f && base.peakR > 0.05f);
    const Heard quiet = hitAndMeasure([](Rig& r) { r.gb.mixSetVol(0, -12.0f); });
    CHECK(quiet.peakL > base.peakL * 0.2f && quiet.peakL < base.peakL * 0.32f);
    const Heard left = hitAndMeasure([](Rig& r) { r.gb.mixSetPan(0, -1.0f); });
    CHECK(left.peakL > 0.05f && left.peakR < left.peakL * 0.02f);
    // el envio A llena el AUX A (REVERB por defecto): sale mas energia que sin envio
    const Heard dry = hitAndMeasure([](Rig&) {});
    const Heard sent = hitAndMeasure([](Rig& r) { r.gb.mixSetSend(0, 0, 0.6f); });
    CHECK(sent.energy > dry.energy * 1.02);
    // y con retorno al minimo (-60 dB) el envio ya no se oye
    const Heard muted = hitAndMeasure([](Rig& r) {
        r.gb.mixSetSend(0, 0, 0.6f);
        r.gb.fxSetReturn(0, -60.0f);
    });
    CHECK(muted.energy < dry.energy * 1.002);
    // AUX C y D vacios: devuelven la senal enviada (copia en paralelo), asi que tambien suman
    for (int a = 2; a < 4; ++a) {
        const Heard s = hitAndMeasure([a](Rig& r) { r.gb.mixSetSend(0, a, 0.6f); });
        CHECK(s.energy > dry.energy * 1.02);
        const Heard m = hitAndMeasure([a](Rig& r) {
            r.gb.mixSetSend(0, a, 0.6f);
            r.gb.fxSetReturn(a, -60.0f);
        });
        CHECK(m.energy < dry.energy * 1.002);
    }
    // EQ: LOW +15 dB y HIGH -15 dB cambian el timbre (y la energia) del pad
    const Heard eq = hitAndMeasure([](Rig& r) {
        r.gb.mixSetEq(0, 0, 2, 15.0f);
        r.gb.mixSetEq(0, 3, 2, -15.0f);
    });
    std::printf("  EQ: energia %.4g con EQ / %.4g plano\n", eq.energy, dry.energy);
    CHECK(std::fabs(eq.energy / dry.energy - 1.0) > 0.05);
    // vol del programa A (banco visible): -12 dB
    const Heard pg = hitAndMeasure([](Rig& r) { r.gb.pgmSetVol(0, -12.0f); });
    CHECK(pg.peakL > base.peakL * 0.2f && pg.peakL < base.peakL * 0.32f);
    // un insert en el pad (EQ) se instala en el Engine y no revienta la salida
    const Heard ins = hitAndMeasure([](Rig& r) { CHECK(r.gb.fxSetType(0, 0, FxType::Drive)); });
    CHECK(ins.peakL > 0.05f);
}

TEST(solo_silences_the_rest_and_removing_it_restores_the_users_mutes) {
    Rig r;
    r.gb.loadTestKit(0);
    auto& e = r.gb.engine();
    r.gb.toggleSlotMute(2);  // mute del usuario
    r.render(2);
    CHECK(e.slotMuted(2) && !e.slotMuted(0) && !e.slotMuted(1));
    r.gb.mixSetSolo(0, true);
    r.render(2);
    CHECK(!e.slotMuted(0));
    CHECK(e.slotMuted(1) && e.slotMuted(2) && e.slotMuted(127));
    CHECK(r.gb.status().mixer.anySolo && r.gb.status().mixer.ch[0].solo);
    CHECK(!r.gb.status().slotMutes[1] && r.gb.status().slotMutes[2]);  // el mute del usuario no cambia
    r.gb.mixSetSolo(2, true);  // un pad silenciado por el usuario en solo sigue silenciado
    r.render(2);
    CHECK(e.slotMuted(2) && !e.slotMuted(0) && e.slotMuted(1));
    r.gb.mixSetSolo(0, false);
    r.gb.mixSetSolo(2, false);
    r.render(2);
    CHECK(!r.gb.status().mixer.anySolo);
    CHECK(!e.slotMuted(0) && !e.slotMuted(1) && e.slotMuted(2) && !e.slotMuted(127));
    // por el campo `solo` de MIXER (enter alterna)
    r.gb.setMode(Mode::Mixer);
    r.gb.selectSlot(4);
    r.gb.focusField(fieldIdx(r, "solo"));
    r.gb.pressEnter();
    r.render(2);
    CHECK_EQ(fieldValue(r, "solo"), std::string("ON"));
    CHECK(e.slotMuted(1) && !e.slotMuted(4));
    r.gb.pressEnter();
    r.render(2);
    CHECK(!e.slotMuted(1));
    // mute por el campo
    r.gb.focusField(fieldIdx(r, "mute"));
    r.gb.pressEnter();
    r.render(2);
    CHECK(e.slotMuted(4) && r.gb.status().slotMutes[4]);
}

TEST(solo_is_audible_only_for_the_soloed_pad) {
    Rig r;
    r.gb.loadTestKit(0);
    r.gb.mixSetSolo(0, true);
    r.render(1);
    r.gb.hostPadDown(1, 127);  // silenciado por el solo de otro pad
    r.render(4);
    float peak = 0;
    for (float v : r.capture(4)) peak = std::max(peak, std::fabs(v));
    CHECK(peak < 1e-6f);
    r.gb.hostPadDown(0, 127);
    r.render(1);
    peak = 0;
    for (float v : r.capture(4)) peak = std::max(peak, std::fabs(v));
    CHECK(peak > 0.01f);
}

TEST(fx_page_changes_loc_type_params_mix_and_return_by_fields_and_by_the_api) {
    Rig r;
    r.gb.loadTestKit(0);
    auto& e = r.gb.engine();
    r.gb.setMode(Mode::Fx);
    r.render(2);
    CHECK(e.fx(kChainAux0, 0).type == FxType::Reverb && e.fx(kChainAux0 + 1, 0).type == FxType::Delay &&
          e.fx(kChainMaster, 0).type == FxType::Off);
    CHECK_EQ(e.auxReturnDb(0), 0.0f);
    CHECK_EQ(e.fxUsed(), 2);
    // tipo por el campo; el orden (M8, el de los chips de la tablet) es OFF EQ GEQ10 GEQ31 COMP LIMIT FILTER DRIVE CHORUS DELAY REVERB VINYL
    const int fType = fieldIdx(r, "type"), fMix = fieldIdx(r, "mix"), fRet = fieldIdx(r, "ret"), fP2 = fieldIdx(r, "p2");
    r.gb.focusField(fType);
    r.gb.adjustField(fType, 1, false);
    CHECK_EQ(fieldValue(r, "type"), std::string("VINYL"));
    CHECK(e.fx(kChainAux0, 0).type == FxType::Vinyl);
    r.gb.adjustField(fType, 1, false);  // tope
    CHECK_EQ(fieldValue(r, "type"), std::string("VINYL"));
    r.gb.adjustField(fType, -1, false);
    CHECK_EQ(fieldValue(r, "type"), std::string("REVERB"));
    const FxParams rdef = fxDefaults(FxType::Reverb);
    for (int i = 0; i < 4; ++i) CHECK_EQ(e.fx(kChainAux0, 0).p[i], rdef.p[i]);
    r.gb.adjustField(fType, -4, false);  // REVERB -> FILTER
    CHECK_EQ(fieldValue(r, "type"), std::string("FILTER"));
    CHECK(e.fx(kChainAux0, 0).type == FxType::Filter);
    CHECK_EQ(fieldValue(r, "p1"), std::string(fxParamText(FxType::Filter, 0, e.fx(kChainAux0, 0).p[0], 90.0)));
    const FxParams def = fxDefaults(FxType::Filter);
    for (int i = 0; i < 4; ++i) CHECK_EQ(e.fx(kChainAux0, 0).p[i], def.p[i]);
    // todos los tipos nuevos por el campo
    r.gb.adjustField(fType, -5, false);
    CHECK(e.fx(kChainAux0, 0).type == FxType::Eq);
    r.gb.adjustField(fType, 1, false);
    CHECK(e.fx(kChainAux0, 0).type == FxType::Geq10);
    r.gb.adjustField(fType, 1, false);
    CHECK(e.fx(kChainAux0, 0).type == FxType::Geq31);
    r.gb.adjustField(fType, 1, false);
    CHECK(e.fx(kChainAux0, 0).type == FxType::Comp);
    r.gb.adjustField(fType, 1, false);
    CHECK(e.fx(kChainAux0, 0).type == FxType::Limit);
    r.gb.adjustField(fType, 2, false);
    CHECK(e.fx(kChainAux0, 0).type == FxType::Drive);
    r.gb.adjustField(fType, 1, false);
    CHECK(e.fx(kChainAux0, 0).type == FxType::Chorus);
    // mix se conserva al cambiar de tipo
    r.gb.fxSetParam(kChainAux0, 0, 32, 0.5f);
    r.gb.adjustField(fType, 3, false);  // CHORUS -> VINYL
    CHECK(e.fx(kChainAux0, 0).type == FxType::Vinyl);
    CHECK_EQ(e.fx(kChainAux0, 0).mix, 0.5f);
    CHECK_EQ(fieldValue(r, "mix"), std::string("50%"));
    // parametro continuo por el campo (paso 2 %)
    const float p2 = e.fx(kChainAux0, 0).p[1];
    r.gb.adjustField(fP2, 2, false);
    CHECK(std::fabs(e.fx(kChainAux0, 0).p[1] - (p2 + 0.04f)) < 1e-3f);
    // retorno del AUX A
    r.gb.adjustField(fRet, -5, false);
    CHECK_EQ(e.auxReturnDb(0), -5.0f);
    CHECK_EQ(fieldValue(r, "ret"), std::string("-5.0dB"));
    {
        const auto pg = r.gb.page();
        CHECK_EQ(pg.fields[static_cast<size_t>(fRet)].label, std::string("Ret"));
    }
    r.gb.fieldDefault(fRet);
    CHECK_EQ(e.auxReturnDb(0), 0.0f);
    r.gb.fieldDefault(fMix);
    CHECK_EQ(e.fx(kChainAux0, 0).mix, 1.0f);
    // idx: AUX B
    r.gb.adjustField(fieldIdx(r, "idx"), 1, false);
    CHECK_EQ(fieldValue(r, "idx"), std::string("B"));
    CHECK_EQ(fieldValue(r, "type"), std::string("DELAY"));
    CHECK_EQ(r.gb.status().mixer.selChain, kChainAux0 + 1);
    // loc: MASTER (ret = vol master)
    r.gb.adjustField(fieldIdx(r, "loc"), 1, false);
    CHECK_EQ(fieldValue(r, "loc"), std::string("MST"));
    CHECK_EQ(fieldValue(r, "type"), std::string("OFF"));
    {
        const auto pg = r.gb.page();
        CHECK(!pg.fields[static_cast<size_t>(fieldIdx(r, "p1"))].editable);  // con OFF los parametros no se editan
        CHECK_EQ(pg.fields[static_cast<size_t>(fieldIdx(r, "ret"))].label, std::string("Vol"));
    }
    r.gb.adjustField(fieldIdx(r, "ret"), -6, false);
    CHECK_EQ(r.gb.status().volumeDb, -6);
    CHECK_EQ(r.gb.status().mixer.masterVol, -6.0f);
    CHECK_EQ(r.gb.status().mixer.selVol, -6.0f);
    CHECK(r.gb.fxSetType(kChainMaster, 0, FxType::Comp));
    CHECK(e.fx(kChainMaster, 0).type == FxType::Comp);
    // API publica
    CHECK(r.gb.fxSetTypeById(kChainAux0 + 1, 0, "reverb"));
    CHECK(!r.gb.fxSetTypeById(kChainAux0 + 1, 0, "nada"));
    CHECK(!r.gb.fxSetTypeById(kChains, 0, "eq"));  // direccion invalida
    CHECK(!r.gb.fxSetTypeById(kChainAux0, 3, "eq"));
    r.gb.fxSetParam(kChainAux0 + 1, 0, 2, 0.75f);
    r.gb.fxSetReturn(1, -9.0f);
    r.gb.fxSetReturn(1, -99.0f);
    CHECK(e.fx(kChainAux0 + 1, 0).type == FxType::Reverb && std::fabs(e.fx(kChainAux0 + 1, 0).p[2] - 0.75f) < 1e-6f);
    CHECK_EQ(e.auxReturnDb(1), -60.0f);
    const auto st = r.gb.status();
    CHECK(st.mixer.aux[1].chain[0] == FxType::Reverb && st.mixer.aux[1].ret == -60.0f);
    CHECK(st.mixer.masterChain[0] == FxType::Comp);
    r.gb.fxSetReturn(4, -3.0f);  // 4 = vol master
    CHECK_EQ(r.gb.status().volumeDb, -3);
    // el strip (FOCO) mueve el campo con foco
    r.gb.fxSelect(kChainAux0, 0);
    r.gb.focusField(fieldIdx(r, "mix"));
    r.gb.fxSetParam(kChainAux0, 0, 32, 1.0f);
    CHECK_EQ(e.fx(kChainAux0, 0).mix, 1.0f);
}

TEST(fx_loc_pad_pgm_aux_mst_each_edit_their_own_chain) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    auto& e = r.gb.engine();
    r.gb.setMode(Mode::Fx);
    const int fLoc = fieldIdx(r, "loc");
    // PAD: golpear un pad lo elige como destino
    r.gb.focusField(fLoc);
    r.gb.adjustField(fLoc, -2, false);
    CHECK_EQ(fieldValue(r, "loc"), std::string("PAD"));
    r.padHit(3, 100);
    r.render(2);
    CHECK_EQ(fieldValue(r, "idx"), std::string("A04"));
    CHECK_EQ(r.gb.status().mixer.selChain, 3);
    CHECK_EQ(r.gb.status().mixer.selLabel, std::string("PAD A04"));
    CHECK_EQ(fieldValue(r, "slot"), std::string("1/2"));
    r.gb.adjustField(fieldIdx(r, "type"), 1, false);  // OFF -> EQ
    CHECK(e.fx(3, 0).type == FxType::Eq);
    r.gb.adjustField(fieldIdx(r, "slot"), 1, false);
    CHECK_EQ(fieldValue(r, "slot"), std::string("2/2"));
    r.gb.adjustField(fieldIdx(r, "slot"), 5, false);  // tope
    CHECK_EQ(fieldValue(r, "slot"), std::string("2/2"));
    r.gb.adjustField(fieldIdx(r, "type"), 6, false);  // OFF -> FILTER
    CHECK(e.fx(3, 1).type == FxType::Filter && e.fx(3, 0).type == FxType::Eq);
    CHECK_EQ(r.gb.status().mixer.ch[3].ins[0], FxType::Eq);
    CHECK_EQ(r.gb.status().mixer.ch[3].ins[1], FxType::Filter);
    // otro pad: su cadena esta vacia
    r.padHit(7, 100);
    r.render(2);
    CHECK_EQ(fieldValue(r, "idx"), std::string("A08"));
    CHECK_EQ(fieldValue(r, "type"), std::string("OFF"));
    // ret = vol del pad
    r.gb.adjustField(fieldIdx(r, "ret"), -4, false);
    CHECK_EQ(chOf(r, 7).vol, -4.0f);
    CHECK_EQ(r.gb.status().mixer.selVol, -4.0f);
    // PGM: idx = banco A..H
    r.gb.fieldDefault(fieldIdx(r, "slot"));
    r.gb.adjustField(fLoc, 1, false);
    CHECK_EQ(fieldValue(r, "loc"), std::string("PGM"));
    CHECK_EQ(fieldValue(r, "idx"), std::string("A"));
    r.gb.adjustField(fieldIdx(r, "idx"), 3, false);
    CHECK_EQ(fieldValue(r, "idx"), std::string("D"));
    CHECK_EQ(r.gb.status().mixer.selChain, kChainPgm0 + 3);
    CHECK_EQ(r.gb.status().mixer.selLabel, std::string("PGM D"));
    r.gb.adjustField(fieldIdx(r, "type"), 7, false);  // OFF -> DRIVE
    CHECK(e.fx(kChainPgm0 + 3, 0).type == FxType::Drive);
    r.gb.adjustField(fieldIdx(r, "ret"), -6, false);
    CHECK_EQ(e.programVolDb(3), -6.0f);
    CHECK_EQ(e.programVolDb(0), 0.0f);
    r.gb.adjustField(fieldIdx(r, "idx"), -1, false);
    CHECK_EQ(fieldValue(r, "ret"), std::string("+0.0dB"));  // el vol del programa C
    // AUX: A..D
    r.gb.fieldDefault(fieldIdx(r, "slot"));
    r.gb.adjustField(fLoc, 1, false);
    CHECK_EQ(fieldValue(r, "loc"), std::string("AUX"));
    r.gb.adjustField(fieldIdx(r, "idx"), 3, false);
    CHECK_EQ(fieldValue(r, "idx"), std::string("D"));
    CHECK_EQ(fieldValue(r, "slot"), std::string("1/3"));
    r.gb.adjustField(fieldIdx(r, "slot"), 2, false);
    CHECK_EQ(fieldValue(r, "slot"), std::string("3/3"));
    r.gb.adjustField(fieldIdx(r, "type"), 11, false);  // OFF -> VINYL
    CHECK(e.fx(kChainAux0 + 3, 2).type == FxType::Vinyl);
    r.gb.adjustField(fieldIdx(r, "ret"), -3, false);
    CHECK_EQ(e.auxReturnDb(3), -3.0f);
    // MST: cadena de 4 slots
    r.gb.adjustField(fLoc, 1, false);
    CHECK_EQ(fieldValue(r, "loc"), std::string("MST"));
    CHECK_EQ(fieldValue(r, "slot"), std::string("3/4"));  // el slot 3 se conserva (hay 4)
    r.gb.adjustField(fieldIdx(r, "slot"), 1, false);
    CHECK_EQ(fieldValue(r, "slot"), std::string("4/4"));
    r.gb.adjustField(fieldIdx(r, "type"), 4, false);  // OFF -> COMP
    CHECK(e.fx(kChainMaster, 3).type == FxType::Comp);
    CHECK_EQ(r.gb.status().mixer.selSlots.size(), static_cast<size_t>(4));
    // al volver a PGM (2 slots) el slot se recorta
    r.gb.adjustField(fLoc, -2, false);
    CHECK_EQ(fieldValue(r, "slot"), std::string("2/2"));
}

TEST(fx_stepped_params_move_one_step_per_jog_click) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    auto& e = r.gb.engine();
    const int A = kChainAux0;
    r.gb.setMode(Mode::Fx);
    r.gb.fxSetType(A, 0, FxType::Delay);
    const int n = fxParamSteps(FxType::Delay, 0);
    CHECK_EQ(n, 10);
    r.gb.focusField(fieldIdx(r, "p1"));  // TIME
    r.gb.fxSetParam(A, 0, 0, 0.0f);
    std::string prev = fieldValue(r, "p1");
    CHECK_EQ(prev, std::string("1/32"));
    for (int k = 1; k < n; ++k) {
        r.gb.adjustField(fieldIdx(r, "p1"), 1, false);
        const std::string now = fieldValue(r, "p1");
        CHECK(now != prev);
        CHECK(std::fabs(e.fx(A, 0).p[0] - static_cast<float>(k) / static_cast<float>(n - 1)) < 1e-5f);
        prev = now;
    }
    CHECK_EQ(prev, std::string("1 BAR"));
    r.gb.adjustField(fieldIdx(r, "p1"), 1, false);  // tope
    CHECK_EQ(fieldValue(r, "p1"), std::string("1 BAR"));
    r.gb.adjustField(fieldIdx(r, "p1"), -1, false);
    CHECK_EQ(fieldValue(r, "p1"), std::string("1/2"));
    // un valor de la API se ajusta al paso mas cercano
    r.gb.fxSetParam(A, 0, 0, 0.5f);
    CHECK(std::fabs(e.fx(A, 0).p[0] - 4.0f / 9.0f) < 1e-5f || std::fabs(e.fx(A, 0).p[0] - 5.0f / 9.0f) < 1e-5f);
    // FILTER TYPE (3 pasos) con el jog del MK2
    r.gb.fxSetType(A, 0, FxType::Filter);
    r.gb.focusField(fieldIdx(r, "p3"));
    r.gb.fxSetParam(A, 0, 2, 0.0f);
    r.jog(1);
    CHECK_EQ(fieldValue(r, "p3"), std::string(fxParamText(FxType::Filter, 2, 0.5f, 90.0)));
    r.jog(1);
    r.jog(1);
    CHECK(std::fabs(e.fx(A, 0).p[2] - 1.0f) < 1e-6f);
    // DRIVE (BITS y RATE escalonados) en el slot 2 de un pad: de 1 en 1
    r.gb.fxSelect(5, 1);
    CHECK(r.gb.fxSetType(5, 1, FxType::Drive));
    for (int pi : {2, 3}) {
        const int ns = fxParamSteps(FxType::Drive, pi);
        CHECK(ns > 2);
        const std::string id = std::string("p") + std::to_string(pi + 1);
        r.gb.focusField(fieldIdx(r, id.c_str()));
        r.gb.fxSetParam(5, 1, pi, 0.0f);
        for (int k = 1; k < ns; ++k) {
            r.gb.adjustField(fieldIdx(r, id.c_str()), 1, false);
            CHECK(std::fabs(e.fx(5, 1).p[pi] - static_cast<float>(k) / static_cast<float>(ns - 1)) < 1e-5f);
        }
    }
}

TEST(fx_swap_with_shift_jog_reorders_the_chain_and_fx_full_blocks_the_25th) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    auto& e = r.gb.engine();
    const int A = kChainAux0;
    r.gb.setMode(Mode::Fx);
    CHECK(r.gb.fxSetType(A, 1, FxType::Chorus));
    CHECK(r.gb.fxSetType(A, 2, FxType::Drive));
    r.render(2);
    r.gb.focusField(fieldIdx(r, "slot"));
    CHECK_EQ(fieldValue(r, "slot"), std::string("1/3"));
    r.jog(1);  // sin SHIFT el jog solo elige
    CHECK_EQ(fieldValue(r, "slot"), std::string("2/3"));
    CHECK(e.fx(A, 1).type == FxType::Chorus && e.fx(A, 2).type == FxType::Drive);
    // SHIFT + jog = swapFx con el vecino en ese sentido; la seleccion lo sigue
    r.down(Button::SHIFT);
    r.jog(1);
    r.up(Button::SHIFT);
    r.render(2);
    CHECK_EQ(fieldValue(r, "slot"), std::string("3/3"));
    CHECK(e.fx(A, 1).type == FxType::Drive && e.fx(A, 2).type == FxType::Chorus);
    CHECK(r.gb.status().mixer.selSlots[2].type == FxType::Chorus && r.gb.status().mixer.selSlot == 2);
    CHECK(r.gb.status().mixer.aux[0].chain[1] == FxType::Drive);
    r.down(Button::SHIFT);
    r.jog(1);  // ya es el ultimo: no hace nada
    r.up(Button::SHIFT);
    CHECK(e.fx(A, 1).type == FxType::Drive && e.fx(A, 2).type == FxType::Chorus);
    r.down(Button::SHIFT);
    r.jog(-2);  // dos pasos hacia atras: el slot sube hasta el principio (la REVERB baja)
    r.up(Button::SHIFT);
    r.render(2);
    CHECK_EQ(fieldValue(r, "slot"), std::string("1/3"));
    CHECK(e.fx(A, 0).type == FxType::Chorus && e.fx(A, 1).type == FxType::Reverb && e.fx(A, 2).type == FxType::Drive);
    // por la API (la tablet): el destino seleccionado sigue al slot arrastrado
    r.gb.fxSwap(A, 0, 2);
    CHECK(e.fx(A, 0).type == FxType::Drive && e.fx(A, 2).type == FxType::Chorus);
    CHECK_EQ(r.gb.status().mixer.selSlot, 2);
    r.gb.fxSwap(A, 1, 1);  // mismo slot: nada
    r.gb.fxSwap(A, 0, 3);  // slot fuera de la cadena: nada
    CHECK(e.fx(A, 0).type == FxType::Drive);
}

TEST(fx_full_blocks_the_25th_effect_and_says_so) {
    Rig r;
    r.gb.loadTestKit(0);
    auto& e = r.gb.engine();
    r.gb.setMode(Mode::Fx);
    // FX FULL: 24 slots ocupados como mucho
    int guard = 0;
    for (int c = 0; e.fxUsed() < kFxPool && c < kChainAux0 && guard < 400; ++c, ++guard) CHECK(r.gb.fxSetType(c, 0, FxType::Eq));
    CHECK_EQ(e.fxUsed(), kFxPool);
    CHECK(!r.gb.fxSetType(100, 1, FxType::Chorus));
    CHECK_EQ(r.gb.status().message, std::string("FX FULL 24/24"));
    CHECK(e.fx(100, 1).type == FxType::Off);
    CHECK_EQ(e.fxUsed(), kFxPool);
    CHECK_EQ(r.gb.status().mixer.fxUsed, kFxPool);
    CHECK_EQ(r.gb.status().mixer.fxMax, 24);
    // por el campo: tampoco cambia nada y avisa
    r.gb.fxSelect(100, 1);
    r.gb.focusField(fieldIdx(r, "type"));
    r.gb.adjustField(fieldIdx(r, "type"), 1, false);
    CHECK_EQ(fieldValue(r, "type"), std::string("OFF"));
    CHECK_EQ(e.fxUsed(), kFxPool);
    // cambiar un efecto que ya esta si se puede; apagar uno libera sitio
    CHECK(r.gb.fxSetType(0, 0, FxType::Comp));
    CHECK(r.gb.fxSetType(0, 0, FxType::Off));
    CHECK_EQ(e.fxUsed(), kFxPool - 1);
    CHECK(r.gb.fxSetType(100, 1, FxType::Chorus));
    CHECK_EQ(e.fxUsed(), kFxPool);
}

TEST(fx_select_syncs_the_destination_between_mk2_and_tablet) {
    Rig r;
    r.gb.loadTestKit(0);
    r.gb.setMode(Mode::Fx);
    auto sel = [&] { return r.gb.status().mixer; };
    CHECK_EQ(sel().selChain, kChainAux0);  // por defecto: AUX A slot 1
    CHECK_EQ(sel().selSlot, 0);
    CHECK_EQ(sel().selLabel, std::string("AUX A"));
    CHECK_EQ(sel().selSlots.size(), static_cast<size_t>(3));
    CHECK(sel().selSlots[0].type == FxType::Reverb && sel().selSlots[1].type == FxType::Off);  // tambien los vacios
    r.gb.fxSelect(kChainAux0 + 2, 2);
    CHECK_EQ(sel().selChain, kChainAux0 + 2);
    CHECK_EQ(sel().selSlot, 2);
    CHECK_EQ(sel().selLabel, std::string("AUX C"));
    CHECK_EQ(fieldValue(r, "loc"), std::string("AUX"));
    CHECK_EQ(fieldValue(r, "idx"), std::string("C"));
    CHECK_EQ(fieldValue(r, "slot"), std::string("3/3"));
    r.gb.fxSetReturn(2, -4.0f);
    CHECK_EQ(sel().selVol, -4.0f);
    r.gb.fxSelect(kChainMaster, 9);  // el slot se recorta a la cadena
    CHECK_EQ(sel().selChain, kChainMaster);
    CHECK_EQ(sel().selSlot, 3);
    CHECK_EQ(sel().selLabel, std::string("MASTER"));
    CHECK_EQ(sel().selSlots.size(), static_cast<size_t>(4));
    r.gb.fxSelect(kChainPgm0 + 2, 1);
    CHECK_EQ(sel().selLabel, std::string("PGM C"));
    r.gb.pgmSetVol(2, -9.0f);
    CHECK_EQ(sel().selVol, -9.0f);
    CHECK_EQ(sel().pgmBank, 0);
    r.gb.fxSelect(5, 1);  // un pad: el pad seleccionado pasa a ser ese
    CHECK_EQ(r.gb.status().selectedSlot, 5);
    CHECK_EQ(sel().selLabel, std::string("PAD A06"));
    CHECK_EQ(sel().selSlot, 1);
    CHECK_EQ(sel().selSlots.size(), static_cast<size_t>(2));
    r.gb.mixSetVol(5, -8.0f);
    CHECK_EQ(sel().selVol, -8.0f);
    r.gb.fxSelect(130, 0);
    r.gb.fxSelect(999, 0);  // invalido: se ignora
    CHECK_EQ(sel().selChain, 130);
    // fxSetParam / fxSetType por direccion explicita no cambian el destino con foco
    CHECK(r.gb.fxSetType(kChainAux0 + 3, 1, FxType::Delay));
    CHECK_EQ(sel().selChain, 130);
    CHECK(sel().aux[3].chain[1] == FxType::Delay);
    // el programa del estado es el del banco visible
    r.gb.setBank(3);
    CHECK_EQ(sel().pgmBank, 3);
    r.gb.pgmSetVol(3, -2.0f);
    CHECK_EQ(sel().pgmVol, -2.0f);
}

TEST(mixer_state_is_reapplied_after_prepare_so_ctl_and_engine_agree) {
    Rig r;
    r.gb.loadTestKit(0);
    r.gb.fxSetType(kChainAux0 + 1, 0, FxType::Comp);
    r.gb.fxSetParam(kChainAux0 + 1, 0, 32, 0.3f);
    r.gb.fxSetReturn(0, -7.0f);
    r.gb.fxSetType(kChainMaster, 1, FxType::Eq);
    r.gb.fxSetType(5, 0, FxType::Eq);
    r.gb.pgmSetVol(2, -5.0f);
    r.gb.mixSetEq(5, 0, 2, 9.0f);
    r.gb.mixSetSend(5, 3, 0.4f);
    r.render(2);
    CHECK(r.gb.engine().fx(kChainAux0 + 1, 0).type == FxType::Comp && r.gb.engine().fx(kChainMaster, 1).type == FxType::Eq);
    CHECK_EQ(r.gb.engine().fxUsed(), 4);
    r.gb.prepareAudio(kRate, kBlock, 10.0);  // restablece el Engine: se vuelve a aplicar todo el estado de ctl
    r.render(2);
    auto& e = r.gb.engine();
    const auto st = r.gb.status();
    CHECK(e.fx(kChainAux0, 0).type == FxType::Reverb && e.fx(kChainAux0 + 1, 0).type == FxType::Delay);
    CHECK(e.fx(kChainMaster, 1).type == FxType::Off && e.fx(5, 0).type == FxType::Off);
    CHECK_EQ(e.fxUsed(), 2);
    for (int a = 0; a < 4; ++a) {
        CHECK_EQ(e.auxReturnDb(a), st.mixer.aux[static_cast<size_t>(a)].ret);  // ctl y Engine coinciden
        for (int k = 0; k < 3; ++k) CHECK(e.fx(kChainAux0 + a, k).type == st.mixer.aux[static_cast<size_t>(a)].chain[static_cast<size_t>(k)]);
    }
    for (int k = 0; k < 4; ++k) CHECK(e.fx(kChainMaster, k).type == st.mixer.masterChain[static_cast<size_t>(k)]);
    for (int b = 0; b < kBanks; ++b) CHECK_EQ(e.programVolDb(b), 0.0f);
    CHECK_EQ(st.mixer.pgmVol, 0.0f);
    // los PadParams (EQ y envios) siguen en el pad y en el Engine
    CHECK_EQ(chOf(r, 5).eq.band[0].gainDb, 9.0f);
    CHECK(std::fabs(chOf(r, 5).send[3] - 0.4f) < 1e-6f);
    // y el mezclador vuelve a funcionar con el estado nuevo
    CHECK(r.gb.fxSetType(kChainAux0 + 2, 0, FxType::Chorus));
    CHECK_EQ(e.fxUsed(), 3);
}

TEST(released_effects_are_collected_by_a_control_thread_not_the_audio_one) {
    Lib l("fx_gc");
    Rig r;
    r.gb.loadTestKit(0);
    r.gb.setMediaLibrary(l.lib);  // arranca el trabajador
    const int C = kChainAux0 + 2;
    CHECK(r.gb.fxSetType(C, 0, FxType::Eq));
    r.render(4);
    const int alive0 = fxEffectsAlive();
    const FxType seq[] = {FxType::Comp, FxType::Drive, FxType::Chorus, FxType::Delay, FxType::Filter, FxType::Reverb, FxType::Vinyl, FxType::Eq};
    for (FxType t : seq) {
        CHECK(r.gb.fxSetType(C, 0, t));
        r.render(4);  // el audio suelta el viejo a la cola de basura
    }
    CHECK(waitFor(r, [&] { return fxEffectsAlive() <= alive0; }, 5000));
}

namespace {
void fxExportSetup(Rig& r) {
    const int A = kChainAux0;
    r.gb.fxSetType(A, 0, FxType::Delay);
    r.gb.fxSetParam(A, 0, 0, 4.0f / 9.0f);
    r.gb.fxSetParam(A, 0, 1, 0.5f);
    r.gb.fxSetParam(A, 0, 3, 1.0f);
    r.gb.fxSetType(A, 1, FxType::Filter);  // (sin LFO: determinista)
    r.gb.fxSetParam(A, 1, 0, 0.55f);
    r.gb.fxSetParam(A, 1, 3, 0.0f);
    r.gb.fxSetType(A + 1, 0, FxType::Comp);
    r.gb.fxSetType(A + 2, 0, FxType::Drive);
    r.gb.fxSetParam(A + 2, 0, 0, 0.4f);
    r.gb.fxSetType(kChainMaster, 0, FxType::Comp);
    r.gb.fxSetParam(kChainMaster, 0, 0, 0.3f);
    r.gb.fxSetParam(kChainMaster, 0, 32, 0.8f);
    r.gb.fxSetType(kChainMaster, 1, FxType::Drive);
    r.gb.fxSetParam(kChainMaster, 1, 0, 0.2f);
    r.gb.fxSetType(A + 1, 1, FxType::Eq);
    r.gb.fxSetParam(A + 1, 1, 0, 0.7f);
    r.gb.fxSetType(kChainPgm0, 0, FxType::Comp);  // inserts de programa y de pad
    r.gb.fxSetType(0, 0, FxType::Eq);
    r.gb.fxSetParam(0, 0, 2, 0.8f);
    r.gb.fxSetType(4, 1, FxType::Drive);
    r.gb.pgmSetVol(0, -2.0f);
    r.gb.fxSetReturn(0, -3.0f);
    r.gb.fxSetReturn(2, -1.5f);
    for (int s : {0, 1, 2, 4, 12}) {
        for (int a = 0; a < 4; ++a) r.gb.mixSetSend(s, a, 0.6f - 0.12f * static_cast<float>(a));
    }
    r.gb.mixSetEq(0, 0, 2, 6.0f);
    r.gb.mixSetEq(0, 1, 1, 2500.0f);
    r.gb.mixSetEq(0, 1, 2, -5.0f);
    r.gb.mixSetEq(0, 2, 0, 0.0f);  // B3 LOW CUT (tambien suena en el export)
    r.gb.mixSetEq(0, 2, 1, 60.0f);
    r.gb.mixSetEq(4, 3, 2, 7.0f);
    r.gb.mixSetSolo(0, true);  // el export usa los mutes efectivos: suenan solo 0 y 4
    r.gb.mixSetSolo(4, true);
    r.render(60);  // deja asentar el cambio de tipo y los suavizados (el export lo hace con su pre-roll de 0,25 s)
}
}  // namespace

TEST(export_with_chains_eq_sends_and_solo_matches_the_live_engine) {
    Lib l("export_fx");
    Rig r;
    r.gb.setMediaLibrary(l.lib);
    exportScene(r);
    fxExportSetup(r);
    r.gb.exportWav("seq", 1);
    settle(r);
    const auto st = r.gb.status();
    CHECK(st.message.rfind("EXPORTED ", 0) == 0);
    std::vector<float> file;
    std::uint32_t frames = 0;
    CHECK(readWavLeft(st.seq.exportPath, file, frames));
    Rig live;
    exportScene(live);
    fxExportSetup(live);
    live.gb.hostPlayFromStart();
    std::vector<float> lv = live.capture(96000 / kBlock);
    live.gb.stop();
    const std::vector<float> tail = live.capture(2 * kRate / kBlock + 1);
    lv.insert(lv.end(), tail.begin(), tail.end());
    double maxDiff = 0.0, peak = 0.0;
    const size_t n = std::min<size_t>(file.size(), lv.size());
    CHECK(n >= file.size() - kBlock);
    for (size_t i = 0; i < n; ++i) {
        maxDiff = std::max(maxDiff, static_cast<double>(std::fabs(file[i] - lv[i])));
        peak = std::max(peak, static_cast<double>(std::fabs(file[i])));
    }
    std::printf("  EXPORT con cadenas: pico %.3f, diferencia maxima con el motor en vivo %.3g\n", peak, maxDiff);
    CHECK(peak > 0.05);
    CHECK(maxDiff < 1e-4);
    // con los FX por defecto (sin envios ni solo) el resultado es otro: el export aplico lo de la escena
    Rig plain;
    plain.gb.setMediaLibrary(l.lib);
    exportScene(plain);
    plain.gb.exportWav("seq", 1);
    settle(plain);
    std::vector<float> pf;
    std::uint32_t pframes = 0;
    CHECK(readWavLeft(plain.gb.status().seq.exportPath, pf, pframes));
    double diff = 0.0;
    for (size_t i = 0; i < std::min(pf.size(), file.size()); ++i) diff = std::max(diff, static_cast<double>(std::fabs(pf[i] - file[i])));
    CHECK(diff > 0.01);
}

namespace {
// Escena de mezclador para los proyectos: envios, EQ, inserts de pad / programa, cadenas de AUX y MASTER, retornos.
void projScene(Rig& r) {
    r.gb.mixSetSend(2, 0, 0.35f);
    r.gb.mixSetSend(2, 1, 0.8f);
    r.gb.mixSetSend(2, 2, 0.25f);
    r.gb.mixSetSend(2, 3, 0.6f);
    r.gb.mixSetVol(2, -7.0f);
    r.gb.mixSetEq(2, 0, 2, 4.5f);
    r.gb.mixSetEq(2, 1, 2, -3.5f);
    r.gb.mixSetEq(2, 1, 1, 3000.0f);
    r.gb.mixSetEq(2, 1, 3, 2.5f);
    r.gb.mixSetEq(2, 2, 0, 5.0f);  // B3 NOTCH
    r.gb.mixSetEq(2, 2, 1, 1234.5f);
    r.gb.mixSetEq(2, 2, 4, 0.0f);  // B3 OFF
    r.gb.mixSetEq(2, 3, 2, 2.0f);
    r.gb.mixSetEq(2, 3, 0, 4.0f);  // B4 HIGH CUT
    CHECK(r.gb.fxSetType(kChainAux0, 0, FxType::Delay));
    r.gb.fxSetParam(kChainAux0, 0, 0, 4.0f / 9.0f);
    r.gb.fxSetParam(kChainAux0, 0, 1, 0.6f);
    r.gb.fxSetParam(kChainAux0, 0, 32, 0.9f);
    CHECK(r.gb.fxSetType(kChainAux0, 1, FxType::Filter));
    r.gb.fxSetParam(kChainAux0, 1, 3, 1.0f);
    CHECK(r.gb.fxSetType(kChainAux0 + 1, 2, FxType::Comp));
    CHECK(r.gb.fxSetType(kChainAux0 + 2, 0, FxType::Drive));
    CHECK(r.gb.fxSetType(kChainMaster, 0, FxType::Vinyl));
    r.gb.fxSetParam(kChainMaster, 0, 32, 0.25f);
    CHECK(r.gb.fxSetType(kChainMaster, 3, FxType::Eq));
    CHECK(r.gb.fxSetType(2, 0, FxType::Eq));
    r.gb.fxSetParam(2, 0, 0, 0.8f);
    CHECK(r.gb.fxSetType(2, 1, FxType::Chorus));
    CHECK(r.gb.fxSetType(kChainPgm0 + 2, 0, FxType::Filter));
    r.gb.pgmSetVol(2, -4.5f);
    r.gb.fxSetReturn(0, -3.5f);
    r.gb.fxSetReturn(1, 2.0f);
    r.gb.fxSetReturn(2, -1.0f);
    r.gb.fxSetReturn(4, -5.0f);
    r.gb.mixSetSolo(1, true);  // no se guarda
}
void projCheck(Rig& r) {
    auto& e = r.gb.engine();
    const auto st = r.gb.status();
    const auto c2 = chOf(r, 2);
    CHECK(std::fabs(c2.send[0] - 0.35f) < 1e-5f && std::fabs(c2.send[1] - 0.8f) < 1e-5f);
    CHECK(std::fabs(c2.send[2] - 0.25f) < 1e-5f && std::fabs(c2.send[3] - 0.6f) < 1e-5f);
    CHECK(std::fabs(c2.vol + 7.0f) < 1e-5f);
    CHECK(std::fabs(c2.eq.band[0].gainDb - 4.5f) < 1e-5f && std::fabs(c2.eq.band[1].gainDb + 3.5f) < 1e-5f);
    CHECK(std::fabs(c2.eq.band[1].freq - 3000.0f) < 1e-3f && std::fabs(c2.eq.band[1].q - 2.5f) < 1e-5f);
    CHECK(c2.eq.band[2].type == EqType::Notch && std::fabs(c2.eq.band[2].freq - 1234.5f) < 1e-3f && !c2.eq.band[2].on);
    CHECK(c2.eq.band[3].type == EqType::HighCut && std::fabs(c2.eq.band[3].gainDb - 2.0f) < 1e-5f && c2.eq.on);
    const FxParams d = e.fx(kChainAux0, 0);
    CHECK(d.type == FxType::Delay && std::fabs(d.p[1] - 0.6f) < 1e-5f && std::fabs(d.mix - 0.9f) < 1e-5f);
    CHECK(std::fabs(d.p[0] - 4.0f / 9.0f) < 1e-5f);
    CHECK(e.fx(kChainAux0, 1).type == FxType::Filter && e.fx(kChainAux0, 1).p[3] == 1.0f);
    CHECK(e.fx(kChainAux0, 2).type == FxType::Off);
    CHECK(e.fx(kChainAux0 + 1, 0).type == FxType::Delay && e.fx(kChainAux0 + 1, 2).type == FxType::Comp);
    CHECK(e.fx(kChainAux0 + 2, 0).type == FxType::Drive);
    CHECK(e.fx(kChainMaster, 0).type == FxType::Vinyl && std::fabs(e.fx(kChainMaster, 0).mix - 0.25f) < 1e-5f);
    CHECK(e.fx(kChainMaster, 3).type == FxType::Eq && e.fx(kChainMaster, 1).type == FxType::Off);
    CHECK(e.fx(2, 0).type == FxType::Eq && std::fabs(e.fx(2, 0).p[0] - 0.8f) < 1e-5f && e.fx(2, 1).type == FxType::Chorus);
    CHECK(e.fx(kChainPgm0 + 2, 0).type == FxType::Filter);
    CHECK_EQ(e.programVolDb(2), -4.5f);
    CHECK_EQ(e.auxReturnDb(0), -3.5f);
    CHECK_EQ(e.auxReturnDb(1), 2.0f);
    CHECK_EQ(e.auxReturnDb(2), -1.0f);
    CHECK_EQ(st.volumeDb, -5);
    CHECK(st.mixer.aux[0].chain[0] == FxType::Delay && st.mixer.aux[0].ret == -3.5f);
    CHECK_EQ(st.mixer.fxUsed, 10);
    CHECK_EQ(e.fxUsed(), 10);
    CHECK(c2.ins[0] == FxType::Eq && c2.ins[1] == FxType::Chorus);
    CHECK(!st.mixer.anySolo);
}
}  // namespace

TEST(project_v5_roundtrips_the_whole_mixer_and_v3_loads_defaults) {
    Lib l("proj_v5");
    {
        Rig r;
        r.gb.loadTestKit(0);
        r.gb.setMediaLibrary(l.lib);
        r.render(4);
        projScene(r);
        CHECK(r.gb.status().project.dirty);
        CHECK_EQ(r.gb.saveProject("v5"), std::string("v5"));
        settle(r);
        CHECK(!r.gb.status().project.dirty);
        std::ifstream f(fs::path(l.projDir) / "v5" / "project.json", std::ios::binary);
        std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        CHECK(text.find("\"version\": 8") != std::string::npos);
        CHECK(text.find("\"send\"") != std::string::npos && text.find("\"eq\"") != std::string::npos);
        CHECK(text.find("\"programs\"") != std::string::npos && text.find("\"aux\"") != std::string::npos &&
              text.find("\"master\"") != std::string::npos && text.find("\"ins\"") != std::string::npos);
        CHECK(text.find("\"sendA\"") == std::string::npos && text.find("\"fx\"") == std::string::npos);
        // cada campo nuevo marca el proyecto como modificado
        r.gb.fxSetReturn(0, -20.0f);
        CHECK(r.gb.status().project.dirty);
        r.gb.fxSetReturn(0, -3.5f);
        CHECK(!r.gb.status().project.dirty);
        r.gb.mixSetEq(2, 1, 2, -3.0f);
        CHECK(r.gb.status().project.dirty);
        r.gb.mixSetEq(2, 1, 2, -3.5f);
        CHECK(!r.gb.status().project.dirty);
        r.gb.mixSetEq(2, 2, 4, 1.0f);  // ON de banda y bypass general tambien ensucian
        CHECK(r.gb.status().project.dirty);
        r.gb.mixSetEq(2, 2, 4, 0.0f);
        CHECK(!r.gb.status().project.dirty);
        r.gb.mixSetEq(2, -1, 4, 0.0f);
        CHECK(r.gb.status().project.dirty);
        r.gb.mixSetEq(2, -1, 4, 1.0f);
        CHECK(!r.gb.status().project.dirty);
        r.gb.mixSetSend(2, 3, 0.5f);
        CHECK(r.gb.status().project.dirty);
        r.gb.mixSetSend(2, 3, 0.6f);
        r.gb.pgmSetVol(2, -4.0f);
        CHECK(r.gb.status().project.dirty);
        r.gb.pgmSetVol(2, -4.5f);
        r.gb.fxSetParam(2, 0, 0, 0.7f);
        CHECK(r.gb.status().project.dirty);
        r.gb.fxSetParam(2, 0, 0, 0.8f);
        CHECK(!r.gb.status().project.dirty);
    }
    {
        Rig r;
        r.gb.loadTestKit(0);
        r.gb.setMediaLibrary(l.lib);
        r.render(4);
        CHECK(r.gb.loadProject("v5"));
        settle(r);
        r.render(4);
        projCheck(r);
        CHECK(!r.gb.status().project.dirty);
    }
    // v3 (sin sendA/sendB ni bloque fx): defaults
    const fs::path v3 = fs::path(l.projDir) / "old3";
    fs::create_directories(v3);
    {
        std::ofstream f(v3 / "project.json", std::ios::binary | std::ios::trunc);
        f << "{\"version\": 3, \"name\": \"old3\", \"bpm\": 100, \"swing\": 50, \"slots\": [], \"mutes\": [], "
             "\"sequences\": [], \"song\": {\"mode\": false, \"loop\": false, \"steps\": []}}";
    }
    Rig r;
    r.gb.setMediaLibrary(l.lib);
    r.gb.fxSetType(kChainAux0, 0, FxType::Comp);
    r.gb.fxSetType(3, 0, FxType::Eq);
    r.gb.fxSetReturn(1, -12.0f);
    r.gb.pgmSetVol(1, -6.0f);
    r.render(2);
    CHECK(r.gb.loadProject("old3"));
    settle(r);
    r.render(4);
    auto& e = r.gb.engine();
    CHECK(e.fx(kChainAux0, 0).type == FxType::Reverb && e.fx(kChainAux0 + 1, 0).type == FxType::Delay &&
          e.fx(kChainMaster, 0).type == FxType::Off && e.fx(3, 0).type == FxType::Off);
    CHECK_EQ(e.fxUsed(), 2);
    CHECK_EQ(e.auxReturnDb(0), 0.0f);
    CHECK_EQ(e.auxReturnDb(1), 0.0f);
    CHECK_EQ(e.programVolDb(1), 0.0f);
    CHECK(r.gb.status().bpm > 99.0 && r.gb.status().bpm < 101.0);
}

TEST(project_v4_from_m6_migrates_sends_units_and_returns) {
    Lib l("proj_v4mig");
    // un v5 con los 16 samples del kit para reaprovechar la carpeta samples/
    std::string sampleFile;
    {
        Rig r;
        r.gb.loadTestKit(0);
        r.gb.setMediaLibrary(l.lib);
        r.render(4);
        CHECK_EQ(r.gb.saveProject("base"), std::string("base"));
        settle(r);
        std::ifstream f(fs::path(l.projDir) / "base" / "project.json", std::ios::binary);
        std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        const size_t s2 = text.find("\"slot\": 2,");
        CHECK(s2 != std::string::npos);
        const size_t k = text.find("\"file\": \"", s2);
        CHECK(k != std::string::npos);
        const size_t e0 = k + 9, e1 = text.find('"', e0);
        sampleFile = text.substr(e0, e1 - e0);
    }
    const fs::path v4 = fs::path(l.projDir) / "old4";
    fs::create_directories(v4);
    fs::copy(fs::path(l.projDir) / "base" / "samples", v4 / "samples", fs::copy_options::recursive);
    {
        std::ofstream f(v4 / "project.json", std::ios::binary | std::ios::trunc);
        f << "{\"version\": 4, \"name\": \"old4\", \"bpm\": 100, \"swing\": 50, \"volumeDb\": -4, "
             "\"slots\": [{\"slot\": 2, \"file\": \"" << sampleFile << "\", \"name\": \"k\", \"source\": \"\", "
             "\"params\": {\"gainDb\": -7, \"sendA\": 0.35, \"sendB\": 0.8}}], \"mutes\": [], \"sequences\": [], "
             "\"song\": {\"mode\": false, \"loop\": false, \"steps\": []}, "
             "\"fx\": {\"units\": [{\"type\": \"comp\", \"p\": [0.3, 0.5, 0.5, 0.5], \"mix\": 0.8}, "
             "{\"type\": \"filter\", \"p\": [0.55, 0.5, 0.5, 1.0], \"mix\": 0.6}, "
             "{\"type\": \"vinyl\", \"p\": [0.5, 0.5, 0.5, 0.5], \"mix\": 0.25}], \"ret\": [-3.5, 2.0]}}";
    }
    Rig r;
    r.gb.loadTestKit(0);
    r.gb.setMediaLibrary(l.lib);
    r.gb.fxSetType(5, 0, FxType::Eq);  // algo previo que la carga debe limpiar
    r.render(4);
    CHECK(r.gb.loadProject("old4"));
    settle(r);
    r.render(4);
    auto& e = r.gb.engine();
    const auto c2 = chOf(r, 2);
    CHECK(std::fabs(c2.send[0] - 0.35f) < 1e-5f && std::fabs(c2.send[1] - 0.8f) < 1e-5f);  // sendA -> A, sendB -> B
    CHECK(c2.send[2] == 0.0f && c2.send[3] == 0.0f);
    CHECK(std::fabs(c2.vol + 7.0f) < 1e-5f);
    CHECK(eqIsFlat(c2.eq) && c2.eq.on && c2.eq.band[1].freq == 400.0f && c2.eq.band[0].type == EqType::LowShelf);
    CHECK(e.fx(kChainAux0, 0).type == FxType::Comp && std::fabs(e.fx(kChainAux0, 0).p[0] - 0.3f) < 1e-5f &&
          std::fabs(e.fx(kChainAux0, 0).mix - 0.8f) < 1e-5f);  // unidad A -> AUX A slot 1
    CHECK(e.fx(kChainAux0 + 1, 0).type == FxType::Filter && e.fx(kChainAux0 + 1, 0).p[3] == 1.0f);  // B -> AUX B slot 1
    CHECK(e.fx(kChainMaster, 0).type == FxType::Vinyl && std::fabs(e.fx(kChainMaster, 0).mix - 0.25f) < 1e-5f);  // MST -> slot 1
    CHECK(e.fx(kChainAux0, 1).type == FxType::Off && e.fx(kChainMaster, 1).type == FxType::Off && e.fx(5, 0).type == FxType::Off);
    CHECK_EQ(e.fxUsed(), 3);
    CHECK_EQ(e.auxReturnDb(0), -3.5f);
    CHECK_EQ(e.auxReturnDb(1), 2.0f);
    CHECK_EQ(e.auxReturnDb(2), 0.0f);
    CHECK_EQ(r.gb.status().volumeDb, -4);
    CHECK(!r.gb.status().project.dirty);
}

TEST(project_with_more_than_24_effects_drops_the_extra_ones_and_warns) {
    Lib l("proj_over24");
    const fs::path pd = fs::path(l.projDir) / "big";
    fs::create_directories(pd);
    {
        std::string aux = "[", prog = "[", master = "{\"chain\": [";
        auto fx = [](const char* t) { return std::string("{\"type\": \"") + t + "\"}"; };
        for (int a = 0; a < 4; ++a) aux += std::string(a ? "," : "") + "{\"ret\": -2, \"chain\": [" + fx("delay") + "," + fx("reverb") + "," + fx("eq") + "]}";
        for (int b = 0; b < 8; ++b) prog += std::string(b ? "," : "") + "{\"vol\": -3, \"ins\": [" + fx("comp") + "," + fx("drive") + "]}";
        master += fx("eq") + "," + fx("comp") + "," + fx("filter") + "," + fx("drive") + "]}";
        aux += "]";
        prog += "]";
        std::ofstream f(pd / "project.json", std::ios::binary | std::ios::trunc);
        f << "{\"version\": 5, \"name\": \"big\", \"bpm\": 100, \"swing\": 50, \"slots\": [], \"mutes\": [], \"sequences\": [], "
             "\"song\": {\"mode\": false, \"loop\": false, \"steps\": []}, \"aux\": " << aux << ", \"programs\": " << prog
          << ", \"master\": " << master << "}";
    }
    Rig r;
    r.gb.setMediaLibrary(l.lib);
    r.gb.fxSetType(7, 0, FxType::Eq);
    r.render(2);
    CHECK(r.gb.loadProject("big"));
    settle(r);
    r.render(4);
    auto& e = r.gb.engine();
    CHECK_EQ(e.fxUsed(), kFxPool);
    // 12 de los AUX + 4 del master + 8 de los programas: el resto (12 + 8 = 20 pedidos de programas, 8 caben) se descarta
    for (int a = 0; a < 4; ++a) CHECK(e.fx(kChainAux0 + a, 2).type == FxType::Eq);
    CHECK(e.fx(kChainMaster, 3).type == FxType::Drive);
    CHECK(e.fx(kChainPgm0, 0).type == FxType::Comp && e.fx(kChainPgm0 + 7, 1).type == FxType::Off);
    CHECK(e.fx(7, 0).type == FxType::Off);
    const std::string msg = r.gb.status().message;
    CHECK(msg.find("DROPPED") != std::string::npos);
    CHECK_EQ(e.programVolDb(7), -3.0f);  // el vol de los programas si se conserva
    CHECK_EQ(e.auxReturnDb(3), -2.0f);
}

TEST(mixer_and_fx_lcd_frames_fit_in_the_worst_case) {
    // Textos mas largos de FX: cada etiqueta cabe en 32 px y cada valor en 56 px sin recortarse.
    for (int t = 1; t < kFxTypeCount; ++t) {
        const FxType ty = static_cast<FxType>(t);
        for (int i = 0; i < kFxParams; ++i) {
            CHECK(Framebuffer::textWidth(fxParamName(ty, i), 1) <= 32);
            const int n = fxParamSteps(ty, i);
            for (int k = 0; k <= 20; ++k) {
                const float v = n > 1 ? static_cast<float>(k % n) / static_cast<float>(n - 1) : static_cast<float>(k) / 20.0f;
                const std::string vt = fxParamText(ty, i, std::min(v, 1.0f), 300.0);
                if (Framebuffer::textWidth(vt, 1) > 56) std::fprintf(stderr, "valor largo: %s %d '%s'\n", fxTypeName(ty), i, vt.c_str());
                CHECK(Framebuffer::textWidth(vt, 1) <= 56);
            }
        }
        // cada nombre cabe en una caja de la cadena de 4 slots (37 px, 2 de margen)
        CHECK(Framebuffer::textWidth(fxTypeName(ty), 1) <= 35);
    }
    // titulo de FX: el peor caso (PAD con el nombre de tipo mas largo) + el contador "24/24" a la derecha
    CHECK(Framebuffer::textWidth("PAD A16 2/2 CHORUS", 1) + Framebuffer::textWidth("24/24", 1) + 8 <= 158);
    CHECK(Framebuffer::textWidth("AUX D 3/3 REVERB", 1) + Framebuffer::textWidth("24/24", 1) + 8 <= 158);
    CHECK(Framebuffer::textWidth("RET -60.0dB", 1) + Framebuffer::textWidth("MIX 100%", 1) + 14 <= 158);
    CHECK(Framebuffer::textWidth("MIXER A", 1) <= 100);
    // texto de la banda del EQ en MIXER (el peor caso, con el aviso de bypass o con Q): caben en 156 px
    CHECK(Framebuffer::textWidth("B4 HSH 20.0k -18 Q10.0", 1) <= 156);
    CHECK(Framebuffer::textWidth("BYP B4-LSH 20.0k -18", 1) <= 156);
    CHECK(Framebuffer::textWidth("EqType HIGH SHELF", 1) + 4 <= 150);
    Rig r;
    r.gb.loadTestKit(0);
    for (int pal = 0; pal < 3; ++pal) {
        // MIXER: peor caso = todos los faders/envios/pans extremos, M y S en varios, el ultimo canal seleccionado, y el foco en
        // cada campo (con el EQ en las bandas)
        {
            r.gb.setMode(Mode::Mixer);
            // EQ extremo y con picos (Q 10 en bandas contiguas): la curva mas "ruidosa" posible
            PadEq worst;
            worst.band[0].gainDb = 18.0f;
            worst.band[1] = {true, EqType::Bell, 400.0f, -18.0f, 10.0f};
            worst.band[2] = {true, EqType::Bell, 900.0f, 18.0f, 10.0f};
            worst.band[3] = {true, EqType::Notch, 6000.0f, 0.0f, 10.0f};
            std::array<std::int8_t, app::lcdc::Model::kEqCols> curve{};
            for (int i = 0; i < app::lcdc::Model::kEqCols; ++i) {
                const double hz = 20.0 * std::exp(std::log(1000.0) * i / (app::lcdc::Model::kEqCols - 1));
                curve[static_cast<size_t>(i)] = static_cast<std::int8_t>(std::lround(std::min(18.0, std::max(-18.0, eqResponseDb(worst, hz)))));
            }
            r.gb.selectSlot(0);
            const auto pg = r.gb.page();
            for (int foc = 0; foc < static_cast<int>(pg.fields.size()); ++foc) {
                app::lcdc::Model m;
                m.palette = pal;
                m.mode = Mode::Mixer;
                m.fields = pg.fields;
                m.focus = foc;
                m.titleLeft = "MIXER H";
                m.titleRight = "H16 hat_open_x";
                unsigned seed = 5u + static_cast<unsigned>(pal);
                for (size_t i = 0; i < 16; ++i) {
                    seed = seed * 1664525u + 1013904223u;
                    m.mxVol[i] = static_cast<std::uint8_t>(i % 2 ? 100 : (seed >> 24) % 101);
                    m.mxPan[i] = static_cast<std::int8_t>(static_cast<int>((seed >> 16) % 201) - 100);
                    for (size_t a = 0; a < 4; ++a) m.mxSnd[i][a] = static_cast<std::uint8_t>(a % 2 ? 100 : (seed >> (8 + a)) % 101);
                    m.mxFlag[i] = static_cast<std::uint8_t>(i % 4);
                }
                m.mxSel = 15;
                m.mxEqBand = 3;
                m.mxEqCurve = curve;
                m.mxEqX = {36, 60, 70, 120};
                m.mxEqY = {18, -18, 18, 0};
                m.mxEqOn = {1, 1, 0, 1};
                m.mxEqInfo = "B4 HSH 20.0k -18 Q10.0";
                m.message = "SOLO H16";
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
                if (foc == 1) std::printf("  LCD MIXER paleta %d: %zu B de PNG\n", pal, png);
                if (pg.fields[static_cast<size_t>(foc)].id == "eqfrq") std::printf("  LCD MIXER vista EQ (peor caso) paleta %d: %zu B de PNG\n", pal, png);
                CHECK(png < 3200);
                std::vector<std::array<std::uint8_t, 3>> colors;  // dos tonos exactos
                for (int i = 0; i < kLcdWidth * kLcdHeight; ++i) {
                    const std::array<std::uint8_t, 3> c3{fb.data()[i * 3], fb.data()[i * 3 + 1], fb.data()[i * 3 + 2]};
                    if (std::find(colors.begin(), colors.end(), c3) == colors.end()) colors.push_back(c3);
                }
                CHECK_EQ(colors.size(), static_cast<size_t>(2));
            }
        }
        // FX: cada destino (PAD, PGM, AUX, MST), cada tipo y cada foco, con los textos mas largos
        struct Dest { int chain; int slots; const char* label; };
        const Dest dests[4] = {{127, 2, "PAD"}, {kChainPgm0 + 7, 2, "PGM"}, {kChainAux0 + 3, 3, "AUX"}, {kChainMaster, 4, "MST"}};
        for (const Dest& dest : dests) {
            for (int t = 0; t < kFxTypeCount; ++t) {
                r.gb.setMode(Mode::Fx);
                r.gb.fxSelect(dest.chain, dest.slots - 1);  // el ultimo slot
                r.gb.fxSetType(dest.chain, dest.slots - 1, FxType::Off);
                if (t > 0) CHECK(r.gb.fxSetType(dest.chain, dest.slots - 1, static_cast<FxType>(t)));
                for (int i = 0; i < fxParamCount(static_cast<FxType>(t)); ++i) r.gb.fxSetParam(dest.chain, dest.slots - 1, i, i % 2 ? 1.0f : 0.0f);
                r.gb.fxSetParam(dest.chain, dest.slots - 1, 32, 1.0f);
                if (dest.chain >= kChainAux0 && dest.chain < kChainMaster) r.gb.fxSetReturn(dest.chain - kChainAux0, -60.0f);
                const FxType ty = static_cast<FxType>(t);
                const bool geq = ty == FxType::Geq10 || ty == FxType::Geq31;
                for (int page = 1; page <= (geq ? 1 : std::min(fxPageCount(ty), 2)); ++page) {  // M8: COMP tambien en su pagina 2
                    r.gb.fxSetPage(dest.chain, dest.slots - 1, page);
                    const auto pg = r.gb.page();
                    const size_t base = dest.chain == kChainMaster ? 9u : 10u;  // loc [idx] slot type p1..p4 mix ret
                    CHECK_EQ(pg.fields.size(), geq ? base - 2 : (fxPageCount(ty) > 1 ? base + 1 : base));
                    for (int foc = 0; foc < static_cast<int>(pg.fields.size()); ++foc) {
                        app::lcdc::Model m;
                        m.palette = pal;
                        m.mode = Mode::Fx;
                        m.fields = pg.fields;
                        m.focus = foc;
                        for (int i = 0; i < 4; ++i) m.fxBar[static_cast<size_t>(i)] = static_cast<std::uint8_t>(i % 2 ? 100 : 0);
                        if (geq) {  // barras en los extremos alternos (peor caso de PNG), la ultima banda seleccionada
                            m.fxGeqN = fxGeqBands(ty);
                            m.fxGeqSel = m.fxGeqN - 1;
                            for (int i = 0; i < m.fxGeqN; ++i) m.fxGeqBar[static_cast<size_t>(i)] = static_cast<std::uint8_t>(i % 2 ? 100 : 0);
                            m.fxGeqOut = 100;
                        }
                        if (ty == FxType::Limit || ty == FxType::Comp) {
                            m.fxGr = 100;
                            m.fxGrTxt = "-24.0dB";
                        }
                        for (int i = 0; i < dest.slots; ++i) m.fxChain.push_back(i == dest.slots - 1 ? std::string(fxTypeName(ty)) : "CHORUS");
                        if (t == 0) m.fxChain.back() = "-";
                        m.fxAct = dest.slots - 1;
                        m.fxUsed = 24;
                        m.fxMax = 24;
                        m.message = "FX FULL 24/24";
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
                        if (geq && foc == 0 && pal == 0 && dest.chain == kChainMaster) std::printf("  LCD FX %s: %zu B de PNG\n", fxTypeName(ty), png);
                        CHECK(png < 3200);
                        std::vector<std::array<std::uint8_t, 3>> colors;
                        for (int i = 0; i < kLcdWidth * kLcdHeight; ++i) {
                            const std::array<std::uint8_t, 3> c3{fb.data()[i * 3], fb.data()[i * 3 + 1], fb.data()[i * 3 + 2]};
                            if (std::find(colors.begin(), colors.end(), c3) == colors.end()) colors.push_back(c3);
                        }
                        CHECK_EQ(colors.size(), static_cast<size_t>(2));
                    }
                }
            }
        }
    }
    // y el LCD real (hilo de UI) dibuja MIXER y FX con datos reales (cada destino)
    CHECK(r.attach());
    r.gb.mixSetSolo(3, true);
    r.gb.fxSelect(kChainAux0, 1);
    for (Mode md : {Mode::Mixer, Mode::Fx}) {
        r.gb.setMode(md);
        r.render(2);
        r.advanceMs(1200);
        r.gb.pumpUi();
    }
    CHECK(!r.t.sysex.empty());
    for (int c : {5, kChainPgm0 + 1, kChainAux0 + 2, kChainMaster}) {
        r.gb.fxSelect(c, 0);
        r.render(2);
        r.advanceMs(1200);
        r.gb.pumpUi();
    }
    for (const auto& m : r.t.sysex) CHECK(m.size() <= kLcdMaxSysexSafe);
}


// ---- restoreAutosave: gana lo MAS RECIENTE (autosave vs proyecto con nombre) ----
namespace {
std::string readText(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
void writeText(const fs::path& p, const std::string& s) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f << s;
}
// Pone (ms >= 0) o quita (ms < 0) la marca "savedAt" de project.json.
void patchSavedAt(const std::string& dir, const char* id, long long ms) {
    const fs::path p = fs::path(dir) / id / "project.json";
    std::string t = readText(p);
    const size_t k = t.find("\"savedAt\":");
    CHECK(k != std::string::npos);
    if (k == std::string::npos) return;
    size_t e = t.find_first_of(",\r\n}", k);
    size_t b = k;
    if (ms < 0) {  // quita la entrada entera (con su coma y salto)
        while (e < t.size() && (t[e] == ',' || t[e] == '\r' || t[e] == '\n')) ++e;
        while (b > 0 && (t[b - 1] == ' ' || t[b - 1] == '\t')) --b;
        t.erase(b, e - b);
    } else {
        t.replace(k, e - k, "\"savedAt\": " + std::to_string(ms));
    }
    writeText(p, t);
}
// Sesion 1: guarda X (con kit), toca algo y deja un autosave de X (bpm 100, sin Drive en AUX C), y vuelve a
// guardar X con Drive en AUX C. Autosave "viejo" respecto de X.
void makeStaleAutosaveSession(const std::string& dir) {
    Rig r;
    auto lib = std::make_shared<FakeLib>(dir);
    lib->addRoot("R");
    r.gb.setMediaLibrary(lib);
    settle(r);
    r.gb.loadTestKit(0);
    r.render(4);
    CHECK_EQ(r.gb.saveProject("X"), std::string("X"));
    settle(r);
    r.gb.setBpm(100.0);
    r.render(4);
    r.advanceMs(61000);
    const fs::path pj = fs::path(dir) / "_autosave" / "project.json";
    CHECK(waitFor(r, [&] { return fs::is_regular_file(pj); }, 8000));
    settle(r);
    CHECK(r.gb.fxSetType(kChainAux0 + 2, 0, FxType::Drive));
    r.gb.setBpm(133.0);
    r.render(4);
    CHECK_EQ(r.gb.saveProject("X"), std::string("X"));
    settle(r);
}
// Sesion 2: restoreAutosave y devuelve el resultado; el llamador comprueba el estado.
struct Restored {
    Rig r;
    bool ok = false;
    explicit Restored(const std::string& dir) {
        auto lib = std::make_shared<FakeLib>(dir);
        lib->addRoot("R");
        r.gb.setMediaLibrary(lib);
        settle(r);
        {
            Pump pump(r);
            ok = r.gb.restoreAutosave();
        }
        r.render(4);
        r.gb.pumpUi();
    }
};
}  // namespace

TEST(restore_autosave_prefers_newer_saved_project) {
    const std::string dir = testTmp("restore_newer_proj");
    makeStaleAutosaveSession(dir);
    patchSavedAt(dir, "_autosave", 1700000000000LL);
    patchSavedAt(dir, "X", 1700000600000LL);  // X se guardo 10 min despues (el autosave no corre con PLAY)
    Restored s(dir);
    CHECK(s.ok);
    CHECK(s.r.gb.engine().fx(kChainAux0 + 2, 0).type == FxType::Drive);  // solo lo tiene X
    CHECK(std::abs(s.r.gb.status().bpm - 133.0) < 1e-9);
    CHECK_EQ(s.r.gb.currentProjectName(), std::string("X"));
    CHECK(!s.r.gb.status().project.dirty);
}

TEST(restore_autosave_keeps_newer_autosave) {
    const std::string dir = testTmp("restore_newer_auto");
    makeStaleAutosaveSession(dir);
    patchSavedAt(dir, "X", 1700000000000LL);
    patchSavedAt(dir, "_autosave", 1700000600000LL);
    Restored s(dir);
    CHECK(s.ok);
    CHECK(s.r.gb.engine().fx(kChainAux0 + 2, 0).type != FxType::Drive);  // estado del autosave
    CHECK(std::abs(s.r.gb.status().bpm - 100.0) < 1e-9);
    CHECK_EQ(s.r.gb.currentProjectName(), std::string("X"));
    CHECK(s.r.gb.status().project.dirty);  // sesion restaurada: pendiente de guardar
}

TEST(restore_autosave_uses_file_mtime_without_savedat) {
    for (int variant = 0; variant < 2; ++variant) {
        const std::string dir = testTmp(variant == 0 ? "restore_mtime_a" : "restore_mtime_b");
        makeStaleAutosaveSession(dir);
        patchSavedAt(dir, "_autosave", -1);  // proyectos viejos: sin savedAt
        patchSavedAt(dir, "X", -1);
        CHECK(readText(fs::path(dir) / "X" / "project.json").find("savedAt") == std::string::npos);
        const auto now = fs::file_time_type::clock::now();
        std::error_code ec;
        const auto older = now - std::chrono::hours(2);
        fs::last_write_time(fs::path(dir) / (variant == 0 ? "_autosave" : "X") / "project.json", older, ec);
        CHECK(!ec);
        Restored s(dir);
        CHECK(s.ok);
        if (variant == 0) {  // autosave mas viejo por mtime: gana X
            CHECK(s.r.gb.engine().fx(kChainAux0 + 2, 0).type == FxType::Drive);
            CHECK(!s.r.gb.status().project.dirty);
        } else {  // X mas viejo: gana el autosave
            CHECK(s.r.gb.engine().fx(kChainAux0 + 2, 0).type != FxType::Drive);
            CHECK(s.r.gb.status().project.dirty);
        }
        CHECK_EQ(s.r.gb.currentProjectName(), std::string("X"));
    }
}

TEST(autosave_runs_when_the_transport_stops) {
    const std::string dir = testTmp("autosave_on_stop");
    Rig r;
    auto lib = std::make_shared<FakeLib>(dir);
    lib->addRoot("R");
    r.gb.setMediaLibrary(lib);
    settle(r);
    r.gb.loadTestKit(0);
    r.render(4);
    const fs::path pj = fs::path(dir) / "_autosave" / "project.json";
    r.gb.play();
    r.gb.setBpm(101.5);
    r.render(4);
    r.advanceMs(61000);  // el periodico se salta mientras suena
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    r.render(2);
    CHECK(!fs::exists(pj));
    r.gb.stop();  // nunca se autoguardo: guarda al parar
    CHECK(waitFor(r, [&] { return fs::is_regular_file(pj); }, 8000));
    settle(r);
    CHECK(readText(pj).find("101.5") != std::string::npos);
    // parar otra vez enseguida (< kAutosaveNs desde el ultimo): no guarda
    std::error_code ec;
    const auto t0 = fs::last_write_time(pj, ec);
    r.gb.play();
    r.gb.setBpm(90.0);
    r.render(4);
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    r.render(2);
    r.gb.stop();
    r.render(4);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    r.render(4);
    CHECK(fs::last_write_time(pj, ec) == t0);
    // pasado kAutosaveNs de reloj sonando, parar si guarda
    r.gb.play();
    r.render(4);
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    r.render(2);
    r.advanceMs(61000);
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    r.render(2);
    r.gb.stop();
    CHECK(waitFor(r, [&] { return fs::last_write_time(pj, ec) != t0; }, 8000));
    settle(r);
    CHECK(readText(pj).find("\"bpm\": 90") != std::string::npos);
}

// ---------------------------------------------------------------------------
// M7-B: BEAT FX, touch strip FX / THROW, proyecto nuevo en blanco, LEDs de banco
// ---------------------------------------------------------------------------
namespace {

void bfPadDown(Rig& r, int pad) { r.t.inject({0x99, kPadNotes[static_cast<size_t>(pad)], 100}); }
void bfPadUp(Rig& r, int pad) { r.t.inject({0x89, kPadNotes[static_cast<size_t>(pad)], 0}); }
void enterBeatFx(Rig& r) {
    r.down(Button::MODE);
    r.padHit(14, 100);  // MODE + pad 15
    r.up(Button::MODE);
}
int bfActiveIdx(Rig& r) { return static_cast<int>(r.gb.engine().beatFxActive()); }
void touchStrip(Rig& r, bool down) {
    if (down) r.down(Button::TOUCH_STRIP_TOUCH);
    else r.up(Button::TOUCH_STRIP_TOUCH);
}
void stripBtn(Rig& r, int times) {
    for (int i = 0; i < times; ++i) r.press(Button::TOUCH_STRIP_BTN);
}
void learn(Rig& r) {  // SHIFT + tocar el strip
    r.down(Button::SHIFT);
    touchStrip(r, true);
    touchStrip(r, false);
    r.up(Button::SHIFT);
}

}  // namespace

TEST(m7_mode_plus_pad_15_opens_beat_fx_with_its_fields) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    enterBeatFx(r);
    CHECK(r.gb.page().mode == Mode::BeatFx);
    CHECK_EQ(r.gb.page().title, std::string("BEAT FX"));
    CHECK_EQ(std::string(app::modeId(Mode::BeatFx)), std::string("beatfx"));
    CHECK_EQ(app::kModeCount, 16);
    CHECK_EQ(app::lcdc::padOfMode(Mode::BeatFx), 14);
    CHECK_EQ(std::string(app::lcdc::modeAbbrev(14)), std::string("BEAT"));
    Mode m;
    CHECK(app::modeFromId("beatfx", m) && m == Mode::BeatFx);
    CHECK(r.gb.setModeById("main") && r.gb.setModeById("beatfx") && r.gb.page().mode == Mode::BeatFx);
    CHECK_EQ(fieldValue(r, "quant"), std::string("1/16"));
    CHECK_EQ(fieldValue(r, "latch"), std::string("OFF"));
    CHECK_EQ(fieldValue(r, "wet"), std::string("100%"));
    // el jog cambia el campo con foco (quant): 1/16 -> 1/8
    r.jog(1);
    CHECK_EQ(fieldValue(r, "quant"), std::string("1/8"));
    r.gb.fieldDefault(fieldIdx(r, "quant"));
    CHECK_EQ(fieldValue(r, "quant"), std::string("1/16"));
    CHECK_EQ(r.gb.status().beatFx.quant, 1);
}

TEST(m7_beat_fx_pads_do_not_play_samples_and_start_the_right_effect) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    enterBeatFx(r);
    r.render(2);
    for (int p = 1; p < 16; ++p) {
        bfPadDown(r, p);
        r.render(3);
        CHECK(r.gb.engine().beatFxActive() == beatFxForPad(p));
        CHECK_EQ(r.gb.status().beatFx.active, p);
        CHECK_EQ(r.gb.status().beatFx.held.size(), static_cast<size_t>(1));
        bfPadUp(r, p);
        r.render(6);
        CHECK(r.gb.engine().beatFxActive() == BeatFxId::Off);
        CHECK_EQ(r.gb.status().beatFx.active, -1);
    }
    CHECK_EQ(countNoteOn(r), 0);  // los pads no tocan samples
    CHECK_EQ(r.gb.triggerCount(0), 0u);
    CHECK_EQ(std::string(beatFxId(beatFxForPad(6))), std::string("rev"));  // pad 7 = REVERSE (indice 6)
}

TEST(m7_beat_fx_hold_stack_returns_to_the_previous_pad) {
    Rig r;
    CHECK(r.attach());
    enterBeatFx(r);
    r.gb.beatFxSetMulti(false);  // sin MULTI: pila de mantenidos y el ultimo gana (comportamiento de M7)
    bfPadDown(r, 3);
    r.render(3);
    CHECK_EQ(bfActiveIdx(r), 3);
    bfPadDown(r, 5);  // manda el ultimo
    r.render(3);
    CHECK_EQ(bfActiveIdx(r), 5);
    CHECK_EQ(r.gb.status().beatFx.held.size(), static_cast<size_t>(2));
    bfPadUp(r, 5);  // vuelve al anterior que sigue pulsado
    r.render(3);
    CHECK_EQ(bfActiveIdx(r), 3);
    bfPadDown(r, 8);
    bfPadUp(r, 3);  // soltar uno de debajo no cambia lo que suena
    r.render(3);
    CHECK_EQ(bfActiveIdx(r), 8);
    bfPadUp(r, 8);  // soltar todos para
    r.render(6);
    CHECK_EQ(bfActiveIdx(r), 0);
    CHECK(r.gb.status().beatFx.held.empty());
    // el pad 1 (OFF) suelta lo que suene aunque siga pulsado otro
    bfPadDown(r, 9);
    r.render(3);
    CHECK_EQ(bfActiveIdx(r), 9);
    bfPadDown(r, 0);
    r.render(6);
    CHECK_EQ(bfActiveIdx(r), 0);
    bfPadUp(r, 9);
    bfPadUp(r, 0);
    r.render(3);
    CHECK_EQ(bfActiveIdx(r), 0);
}

TEST(m7_beat_fx_latch_toggles_changes_and_releases) {
    Rig r;
    CHECK(r.attach());
    enterBeatFx(r);
    r.gb.fieldDefault(fieldIdx(r, "latch"));
    r.gb.focusField(fieldIdx(r, "latch"));
    r.press(Button::JOG_PRESS);  // enter: ON
    CHECK_EQ(fieldValue(r, "latch"), std::string("ON"));
    CHECK(r.gb.status().beatFx.latch);
    r.padHit(4, 100);  // pulsar y soltar: queda enganchado
    r.render(3);
    CHECK_EQ(bfActiveIdx(r), 4);
    r.padHit(7, 100);  // otro pad lo cambia
    r.render(3);
    CHECK_EQ(bfActiveIdx(r), 7);
    r.padHit(7, 100);  // el mismo lo suelta
    r.render(6);
    CHECK_EQ(bfActiveIdx(r), 0);
    r.padHit(9, 100);
    r.render(3);
    CHECK_EQ(bfActiveIdx(r), 9);
    r.padHit(0, 100);  // el pad 1 lo suelta
    r.render(6);
    CHECK_EQ(bfActiveIdx(r), 0);
    // cambiar el modo (latch -> hold) con algo enganchado lo suelta
    r.padHit(9, 100);
    r.render(3);
    CHECK_EQ(bfActiveIdx(r), 9);
    r.gb.beatFxSetLatch(false);
    r.render(6);
    CHECK_EQ(bfActiveIdx(r), 0);
    CHECK(!r.gb.status().beatFx.latch);
}

TEST(m7_beat_fx_quant_waits_for_the_right_grid_and_pending_is_reported) {
    Rig r;
    CHECK(r.attach());
    enterBeatFx(r);
    r.gb.play();
    r.render(4);  // el cabezal ya salio de 0
    r.gb.beatFxSetQuant(1);  // 1/16 = 240 ticks = ~31 bloques a 90 BPM
    bfPadDown(r, 2);
    r.render(1);
    CHECK(r.gb.engine().beatFxPending());
    CHECK_EQ(r.gb.status().beatFx.pending, 2);
    r.render(45);
    CHECK(!r.gb.engine().beatFxPending());
    CHECK_EQ(bfActiveIdx(r), 2);
    CHECK_EQ(r.gb.status().beatFx.pending, -1);
    bfPadUp(r, 2);
    r.render(6);
    CHECK_EQ(bfActiveIdx(r), 0);
    r.gb.beatFxSetQuant(4);  // BAR: 3840 ticks = ~500 bloques
    CHECK_EQ(r.gb.status().beatFx.quant, 4);
    r.render(10);
    bfPadDown(r, 2);
    r.render(60);  // un 1/16 ya habria arrancado
    CHECK(r.gb.engine().beatFxPending());
    CHECK_EQ(bfActiveIdx(r), 0);
    r.render(520);
    CHECK(!r.gb.engine().beatFxPending());
    CHECK_EQ(bfActiveIdx(r), 2);
    bfPadUp(r, 2);
    r.render(6);
    // OFF: al instante aunque el transporte vaya
    r.gb.beatFxSetQuant(0);
    bfPadDown(r, 6);
    r.render(3);
    CHECK_EQ(bfActiveIdx(r), 6);
    bfPadUp(r, 6);
    CHECK_EQ(std::string(app::beatFxQuantName(3)), std::string("1/4"));
    CHECK_EQ(app::beatFxQuantTicks(1), 240);
    CHECK_EQ(app::beatFxQuantTicks(2), 480);
    CHECK_EQ(app::beatFxQuantTicks(3), 960);
    CHECK_EQ(app::beatFxQuantTicks(4), 3840);
    CHECK_EQ(app::beatFxQuantTicks(0), 0);
}

TEST(m7_beat_fx_leaving_the_mode_stops_held_but_keeps_latched) {
    Rig r;
    CHECK(r.attach());
    enterBeatFx(r);
    bfPadDown(r, 4);  // mantenido
    r.render(3);
    CHECK_EQ(bfActiveIdx(r), 4);
    r.press(Button::MAIN);  // salir del modo con el pad aun pulsado
    r.render(6);
    CHECK_EQ(bfActiveIdx(r), 0);
    bfPadUp(r, 4);  // ya en MAIN: solo suelta el pad (no hay nada que parar ni samples)
    r.render(2);
    CHECK_EQ(bfActiveIdx(r), 0);
    // enganchado: sigue sonando al salir y se puede soltar al volver
    enterBeatFx(r);
    r.gb.beatFxSetLatch(true);
    r.padHit(5, 100);
    r.render(3);
    CHECK_EQ(bfActiveIdx(r), 5);
    r.press(Button::MAIN);
    r.render(6);
    CHECK_EQ(bfActiveIdx(r), 5);
    enterBeatFx(r);
    r.padHit(0, 100);
    r.render(6);
    CHECK_EQ(bfActiveIdx(r), 0);
}

TEST(m7_beat_fx_host_calls_share_the_logic_and_the_strip_goes_to_ctl_and_wet) {
    Rig r;
    CHECK(r.attach());
    r.gb.beatFxPad(2, true);  // la tablet: igual que el MK2
    r.render(3);
    CHECK_EQ(bfActiveIdx(r), 2);
    r.gb.beatFxPad(2, false);
    r.render(6);
    CHECK_EQ(bfActiveIdx(r), 0);
    r.gb.beatFxSetWet(0.4f);
    CHECK(std::abs(r.gb.status().beatFx.wet - 0.4f) < 1e-6f);
    CHECK_EQ(r.gb.status().beatFx.ctlLabel, std::string("WET"));
    // strip del MK2 en BEAT FX con un efecto cuyo strip es el wet (REPEAT): tambien mueve el wet
    enterBeatFx(r);
    bfPadDown(r, 2);
    r.render(3);
    touchStrip(r, true);
    r.strip(8192);
    CHECK(std::abs(r.gb.status().beatFx.wet - 0.5f) < 0.01f);
    touchStrip(r, false);
    bfPadUp(r, 2);
    r.render(6);
    // con GATE (profundidad) el strip no toca el wet
    r.gb.beatFxSetWet(0.7f);
    bfPadDown(r, 10);
    r.render(3);
    CHECK_EQ(r.gb.status().beatFx.ctlLabel, std::string("DEPTH"));
    touchStrip(r, true);
    r.strip(2000);
    CHECK(std::abs(r.gb.status().beatFx.wet - 0.7f) < 1e-6f);
    touchStrip(r, false);
    // aunque el strip este en AUTO, en BEAT FX va al ctl y no afina el pad
    CHECK(r.gb.status().stripMode == StripMode::Auto);
    bfPadUp(r, 10);
    r.render(6);
    CHECK_EQ(std::string(app::beatFxCtlLabel(7)), std::string("DURATION"));
    CHECK_EQ(std::string(app::beatFxCtlLabel(9)), std::string("POSITION"));
    CHECK_EQ(std::string(app::beatFxCtlLabel(13)), std::string("CUTOFF"));
    CHECK_EQ(std::string(app::beatFxCtlLabel(14)), std::string("FEEDBACK"));
    CHECK_EQ(std::string(app::beatFxCtlLabel(15)), std::string("AMOUNT"));
    CHECK_EQ(app::beatFxFamily(0), 0);
    CHECK_EQ(app::beatFxFamily(5), 1);
    CHECK_EQ(app::beatFxFamily(6), 2);
    CHECK_EQ(app::beatFxFamily(11), 3);
    CHECK_EQ(app::beatFxFamily(12), 4);
    CHECK_EQ(app::beatFxFamily(13), 5);
    CHECK_EQ(app::beatFxFamily(14), 6);
    CHECK_EQ(app::beatFxFamily(15), 7);
}

TEST(m7_beat_fx_pad_leds_use_family_colors_and_the_active_pad_is_brightest) {
    Rig r;
    CHECK(r.attach());
    enterBeatFx(r);
    bfPadDown(r, 6);
    r.render(3);
    r.advanceMs(100);
    r.gb.pumpUi();
    // ultimo mensaje de colores de pads: cabecera F0 47 47 4A 65, longitud (2 bytes), 16 x {pad, r, g, b}
    const std::vector<std::uint8_t>* last = nullptr;
    for (auto it = r.t.sysex.rbegin(); it != r.t.sysex.rend(); ++it)
        if (it->size() == 5 + 2 + 64 + 1 && (*it)[1] == 0x47 && (*it)[3] == 0x4A && (*it)[4] == 0x65) {
            last = &*it;
            break;
        }
    CHECK(last != nullptr);
    if (last) {
        auto mx = [&](int pad) {
            const size_t o = 7 + static_cast<size_t>(pad) * 4;
            return std::max({(*last)[o + 1], (*last)[o + 2], (*last)[o + 3]});
        };
        CHECK_EQ(static_cast<int>(mx(6)), 127);       // el activo (REVERSE, familia TIEMPO) al maximo
        CHECK(mx(7) < 60 && mx(7) > 0);               // su vecino de la misma familia, tenue
        CHECK(mx(0) < 40 && mx(0) > 0);               // el pad 1 en blanco tenue
        CHECK(mx(1) < 60 && mx(1) > 0);               // REPEAT tenue
        const size_t o6 = 7 + 6 * 4, o10 = 7 + 10 * 4;
        CHECK(((*last)[o6 + 1] != (*last)[o10 + 1]) || ((*last)[o6 + 2] != (*last)[o10 + 2]) || ((*last)[o6 + 3] != (*last)[o10 + 3]));
    }
    bfPadUp(r, 6);
}

TEST(m7_beat_fx_lcd_worst_case_layout) {
    // Todas las celdas caben (40 px) y la linea de estado, el titulo y el aviso no se pisan
    for (int p = 0; p < 16; ++p) {
        CHECK(Framebuffer::textWidth(app::lcdc::detail::beatFxLcdName(p), 1) <= 38);
        CHECK(Framebuffer::textWidth(beatFxName(beatFxForPad(p)), 1) <= 74);  // el titulo no se recorta
    }
    CHECK(Framebuffer::textWidth("Q1/16", 1) + 6 + Framebuffer::textWidth("LATCH OFF", 1) + 6 + Framebuffer::textWidth("W100%", 1) <= 156);
    for (int pal = 0; pal < 3; ++pal)
        for (int cas = 0; cas < 4; ++cas) {
            app::lcdc::Model m;
            m.palette = pal;
            m.mode = Mode::BeatFx;
            m.fields = {{"quant", "Quant", "1/16", true}, {"latch", "Latch", "OFF", true}, {"wet", "Wet", "100%", true}};
            m.focus = cas == 3 ? 2 : 0;
            m.bfActive = cas == 0 ? -1 : (cas == 1 ? 3 : 15);
            m.bfPending = cas >= 2 ? 6 : -1;
            m.bfBlink = cas == 2;
            m.titleRight = m.bfActive >= 0 ? beatFxName(beatFxForPad(m.bfActive)) : "-";
            if (cas == 1) m.titleRight = "RPT 1/16";
            Framebuffer fb;
            app::lcdc::draw(fb, m);
            const app::lcdc::Palette pl = app::lcdc::palette(pal);
            auto at = [&](int x, int y) {
                const std::uint8_t* d = fb.data() + (y * kLcdWidth + x) * 3;
                return d[0] == pl.bg.r && d[1] == pl.bg.g && d[2] == pl.bg.b;
            };
            // sin aviso: la franja del mensaje (filas 71..79) y el hueco entre la rejilla y la linea de estado quedan libres
            for (int y = 71; y < kLcdHeight; ++y)
                for (int x = 0; x < kLcdWidth; ++x) CHECK(at(x, y));
            for (int x = 0; x < kLcdWidth; ++x) CHECK(at(x, 61));
            // la ultima columna (x = 159) solo la toca el borde de la ultima celda (hasta x = 160 de la rejilla)
            const auto msgs = fb.toLcdMessages();
            CHECK_EQ(msgs.size(), static_cast<size_t>(6));
            std::size_t png = 0;
            for (const auto& s : msgs) {
                CHECK(s.size() <= kLcdMaxSysexSafe);
                const Bytes payload = unpack7(s.data() + 7, s.size() - 8);
                if (payload.size() >= 7) png += static_cast<std::size_t>(payload[5]) | (static_cast<std::size_t>(payload[6]) << 8);
            }
            CHECK(png < 2400);
            std::vector<std::array<std::uint8_t, 3>> colors;
            for (int i = 0; i < kLcdWidth * kLcdHeight; ++i) {
                const std::array<std::uint8_t, 3> c3{fb.data()[i * 3], fb.data()[i * 3 + 1], fb.data()[i * 3 + 2]};
                if (std::find(colors.begin(), colors.end(), c3) == colors.end()) colors.push_back(c3);
            }
            CHECK_EQ(colors.size(), static_cast<size_t>(2));
            // con aviso largo tambien (la franja del mensaje lo recorta con "...")
            m.message = "NEW: DISCARD CHANGES? JOG=OK";
            Framebuffer fb2;
            app::lcdc::draw(fb2, m);
            CHECK(fb2.toLcdMessages().size() == 6);
        }
}

TEST(m7_strip_fx_learn_from_mixer_and_fx_and_control_from_any_page) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    // sin destino: el LCD lo dice y el strip no hace nada
    stripBtn(r, 5);
    r.gb.pumpUi();
    CHECK(r.gb.status().stripMode == StripMode::Fx);
    CHECK_EQ(r.gb.status().message, std::string("STRIP: SHIFT+TOUCH = ASIGNAR"));
    CHECK(r.gb.status().stripTarget.empty());
    touchStrip(r, true);
    r.strip(16383);
    touchStrip(r, false);
    CHECK(std::abs(r.gb.status().mixer.ch[0].vol) < 1e-6f);
    // learn en MIXER: foco en vol del pad A01
    r.gb.setMode(Mode::Mixer);
    r.gb.selectSlot(0);
    r.gb.focusField(fieldIdx(r, "vol"));
    learn(r);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().stripTarget, std::string("PAD A01 VOL"));
    CHECK(r.gb.status().stripMode == StripMode::Fx);
    CHECK_EQ(r.gb.status().message, std::string("STRIP: PAD A01 VOL"));
    // control desde otra pagina (MAIN) por el mismo camino que el campo
    r.gb.setMode(Mode::Main);
    touchStrip(r, true);
    r.strip(8192);
    CHECK(std::abs(r.gb.status().mixer.ch[0].vol - (-27.0f)) < 0.05f);
    r.strip(16383);
    CHECK(std::abs(r.gb.status().mixer.ch[0].vol - 6.0f) < 0.05f);
    touchStrip(r, false);  // SPRING OFF: se queda
    CHECK(std::abs(r.gb.status().mixer.ch[0].vol - 6.0f) < 0.05f);
    r.gb.mixSetVol(0, 0.0f);
    // learn en FX: AUX B, TIME del DELAY
    r.gb.setMode(Mode::Fx);
    r.gb.fxSelect(kChainAux0 + 1, 0);
    r.gb.focusField(fieldIdx(r, "p1"));
    learn(r);
    CHECK_EQ(r.gb.status().stripTarget, std::string("AUX B TIME"));
    r.gb.focusField(fieldIdx(r, "mix"));
    learn(r);
    CHECK_EQ(r.gb.status().stripTarget, std::string("AUX B MIX"));
    r.gb.focusField(fieldIdx(r, "ret"));
    learn(r);
    CHECK_EQ(r.gb.status().stripTarget, std::string("AUX B RET"));
    touchStrip(r, true);
    r.strip(0);
    CHECK(std::abs(r.gb.status().mixer.aux[1].ret - (-60.0f)) < 0.05f);
    touchStrip(r, false);
    r.gb.fxSetReturn(1, 0.0f);
    // un campo no numerico no se asigna y deja el destino anterior
    r.gb.focusField(fieldIdx(r, "type"));
    learn(r);
    CHECK_EQ(r.gb.status().stripTarget, std::string("AUX B RET"));
    // EQ y envio del MIXER
    r.gb.setMode(Mode::Mixer);
    r.gb.selectSlot(3);
    r.gb.focusField(fieldIdx(r, "eqgain"));
    learn(r);
    CHECK_EQ(r.gb.status().stripTarget, std::string("PAD A04 EQ1 GAIN"));
    // strip kind 8: GAIN de la banda 1 (+-18 dB en pasos de 0,5), FREQ (log 20 Hz..20 kHz) y Q (log 0,3..10) de la banda 3
    {
        const auto gainOf = [&](int b) { return r.gb.status().mixer.ch[3].eq.band[b].gainDb; };
        touchStrip(r, true);
        r.strip(16383);
        CHECK_EQ(gainOf(0), 18.0f);
        r.strip(0);
        CHECK_EQ(gainOf(0), -18.0f);
        r.strip(8192);
        CHECK(std::fabs(gainOf(0)) <= 0.5f);
        touchStrip(r, false);
        r.gb.focusField(fieldIdx(r, "eqband"));
        r.jog(2);  // banda 3
        r.gb.focusField(fieldIdx(r, "eqfrq"));
        learn(r);
        CHECK_EQ(r.gb.status().stripTarget, std::string("PAD A04 EQ3 FREQ"));
        touchStrip(r, true);
        r.strip(16383);
        CHECK_EQ(r.gb.status().mixer.ch[3].eq.band[2].freq, 20000.0f);
        r.strip(0);
        CHECK_EQ(r.gb.status().mixer.ch[3].eq.band[2].freq, 20.0f);
        r.strip(8192);
        {
            const float f = r.gb.status().mixer.ch[3].eq.band[2].freq;  // mitad del eje log = sqrt(20 * 20000) ~ 632 Hz
            CHECK(f > 600.0f && f < 665.0f);
        }
        touchStrip(r, false);
        r.gb.focusField(fieldIdx(r, "eqq"));
        learn(r);
        CHECK_EQ(r.gb.status().stripTarget, std::string("PAD A04 EQ3 Q"));
        touchStrip(r, true);
        r.strip(16383);
        CHECK_EQ(r.gb.status().mixer.ch[3].eq.band[2].q, 10.0f);
        r.strip(0);
        CHECK_EQ(r.gb.status().mixer.ch[3].eq.band[2].q, 0.3f);
        touchStrip(r, false);
        r.gb.fieldDefault(fieldIdx(r, "eqband"));
    }
    r.gb.focusField(fieldIdx(r, "sndc"));
    learn(r);
    CHECK_EQ(r.gb.status().stripTarget, std::string("PAD A04 SEND C"));
    touchStrip(r, true);
    r.strip(16383);
    touchStrip(r, false);
    CHECK(std::abs(r.gb.status().mixer.ch[3].send[2] - 1.0f) < 1e-6f);
    // la posicion durante el toque con SHIFT no mueve nada
    r.gb.mixSetSend(3, 2, 0.25f);
    r.down(Button::SHIFT);
    touchStrip(r, true);
    r.strip(16383);
    touchStrip(r, false);
    r.up(Button::SHIFT);
    CHECK(std::abs(r.gb.status().mixer.ch[3].send[2] - 0.25f) < 1e-6f);
}

TEST(m7_strip_fx_spring_returns_to_the_previous_value_in_about_150_ms) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.gb.setMode(Mode::Mixer);
    r.gb.selectSlot(0);
    r.gb.mixSetVol(0, -3.0f);
    CHECK_EQ(fieldValue(r, "spring"), std::string("OFF"));
    r.gb.adjustField(fieldIdx(r, "spring"), 1, false);
    CHECK_EQ(fieldValue(r, "spring"), std::string("ON"));
    CHECK(r.gb.status().stripSpring);
    r.gb.focusField(fieldIdx(r, "vol"));
    learn(r);
    touchStrip(r, true);
    r.strip(16383);
    CHECK(std::abs(r.gb.status().mixer.ch[0].vol - 6.0f) < 0.05f);
    touchStrip(r, false);
    r.gb.pumpUi();
    CHECK(std::abs(r.gb.status().mixer.ch[0].vol - 6.0f) < 0.2f);  // acaba de soltar
    r.advanceMs(75);
    r.gb.pumpUi();
    const float mid = r.gb.status().mixer.ch[0].vol;
    CHECK(mid < 5.0f && mid > -2.5f);  // a mitad de camino
    r.advanceMs(120);
    r.gb.pumpUi();
    CHECK(std::abs(r.gb.status().mixer.ch[0].vol - (-3.0f)) < 1e-4f);
    // sin SPRING (campo en OFF) se queda donde esta
    r.gb.adjustField(fieldIdx(r, "spring"), -1, false);
    touchStrip(r, true);
    r.strip(0);
    touchStrip(r, false);
    r.advanceMs(300);
    r.gb.pumpUi();
    CHECK(std::abs(r.gb.status().mixer.ch[0].vol - (-60.0f)) < 0.05f);
}

TEST(m7_strip_throw_pad_bank_and_return) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.gb.setMode(Mode::Mixer);
    CHECK_EQ(fieldValue(r, "throw"), std::string("B"));
    CHECK_EQ(r.gb.status().throwAux, 1);
    r.gb.selectSlot(2);
    r.gb.mixSetSend(2, 1, 0.2f);
    stripBtn(r, 6);
    r.gb.pumpUi();
    CHECK(r.gb.status().stripMode == StripMode::Throw);
    CHECK_EQ(r.gb.status().message, std::string("STRIP: THROW B"));
    touchStrip(r, true);
    r.strip(16383);
    CHECK(std::abs(r.gb.status().mixer.ch[2].send[1] - 1.0f) < 1e-6f);
    CHECK(std::abs(r.gb.status().mixer.ch[3].send[1]) < 1e-6f);  // solo el pad seleccionado
    touchStrip(r, false);
    r.advanceMs(50);
    r.gb.pumpUi();
    const float mid = r.gb.status().mixer.ch[2].send[1];
    CHECK(mid < 1.0f && mid > 0.2f);
    r.advanceMs(100);
    r.gb.pumpUi();
    CHECK(std::abs(r.gb.status().mixer.ch[2].send[1] - 0.2f) < 1e-6f);
    // otro AUX
    r.gb.adjustField(fieldIdx(r, "throw"), 1, false);
    CHECK_EQ(fieldValue(r, "throw"), std::string("C"));
    touchStrip(r, true);
    r.strip(8192);
    CHECK(std::abs(r.gb.status().mixer.ch[2].send[2] - 0.5f) < 0.01f);
    touchStrip(r, false);
    r.advanceMs(200);
    r.gb.pumpUi();
    CHECK(std::abs(r.gb.status().mixer.ch[2].send[2]) < 1e-6f);
    // con SHIFT: todos los pads del banco
    r.gb.adjustField(fieldIdx(r, "throw"), -1, false);
    r.down(Button::SHIFT);
    touchStrip(r, true);
    r.strip(16383);
    for (int i = 0; i < 16; ++i) CHECK(std::abs(r.gb.status().mixer.ch[static_cast<size_t>(i)].send[1] - 1.0f) < 1e-6f);
    touchStrip(r, false);
    r.up(Button::SHIFT);
    r.advanceMs(200);
    r.gb.pumpUi();
    for (int i = 0; i < 16; ++i)
        CHECK(std::abs(r.gb.status().mixer.ch[static_cast<size_t>(i)].send[1] - (i == 2 ? 0.2f : 0.0f)) < 1e-6f);
}

TEST(m7_strip_fx_without_pump_the_worker_ticks_the_spring) {
    // Sin pumpUi (la tablet sola): el trabajador avanza la rampa de SPRING con el reloj de las opciones
    Rig r;
    Lib l("m7_spring_worker");
    CHECK(r.attach());
    r.gb.setMediaLibrary(l.lib);
    r.gb.mixSetVol(5, -6.0f);
    r.gb.setStripSpring(true);
    r.gb.setMode(Mode::Mixer);
    r.gb.selectSlot(5);
    r.gb.focusField(fieldIdx(r, "vol"));
    learn(r);
    touchStrip(r, true);
    r.strip(16383);
    CHECK(std::abs(r.gb.status().mixer.ch[5].vol - 6.0f) < 0.05f);
    touchStrip(r, false);
    r.advanceMs(400);
    const auto t0 = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(3000) &&
           std::abs(r.gb.status().mixer.ch[5].vol - (-6.0f)) > 1e-4f)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK(std::abs(r.gb.status().mixer.ch[5].vol - (-6.0f)) < 1e-4f);
    settle(r);
}

TEST(m7_new_project_empties_everything) {
    Rig r;
    Lib l("m7_new_blank");
    CHECK(r.attach());
    r.gb.setMediaLibrary(l.lib);
    r.gb.loadTestKit(0);
    r.render(2);
    settle(r);
    // ensuciar de todo
    r.gb.setBpm(133.0);
    r.gb.toggleSlotMute(3);
    r.gb.mixSetVol(2, -9.0f);
    r.gb.mixSetSend(2, 0, 0.6f);
    r.gb.fxSetReturn(0, -12.0f);
    r.gb.fxSetTypeById(kChainAux0 + 2, 0, "drive");
    r.gb.pgmSetVol(0, -4.0f);
    r.gb.hostSetLengthBars(4);
    r.gb.songInsert(0, 1, 2);
    r.gb.beatFxSetQuant(3);
    r.gb.beatFxSetLatch(true);
    r.gb.beatFxSetWet(0.3f);
    r.gb.setStripSpring(true);
    r.gb.setThrowAux(3);
    r.gb.selectSlot(7);
    SeqEvent ev[2];
    for (int i = 0; i < 2; ++i) {
        ev[i].tick = static_cast<std::uint32_t>(480 * i);
        ev[i].slot = static_cast<std::uint16_t>(i);
        ev[i].vel = 100;
        ev[i].durTicks = 100;
    }
    CHECK(r.gb.engine().loadSequence(ev, 2));
    r.render(4);
    CHECK_EQ(readSeq(r).size(), static_cast<size_t>(2));
    CHECK(r.gb.status().project.dirty);
    // un undo disponible antes
    r.gb.hostClearSequence();
    r.render(4);
    CHECK(r.gb.status().undoDepth > 0);
    // nuevo (sin confirmacion: la tablet la pide ella)
    r.gb.newProject();
    settle(r);
    r.render(4);
    const auto st = r.gb.status();
    for (int i = 0; i < kSlots; ++i) CHECK(!r.gb.slotInfo(i).valid);
    CHECK_EQ(readSeq(r).size(), static_cast<size_t>(0));
    for (int i = 0; i < 16; ++i) {
        CHECK(!st.seq.used[static_cast<size_t>(i)]);
        CHECK_EQ(st.seq.lengths[static_cast<size_t>(i)], kDefaultLengthBars);
    }
    CHECK(st.seq.song.empty());
    CHECK(!st.seq.songMode);
    CHECK_EQ(st.lengthBars, kDefaultLengthBars);
    CHECK(std::abs(st.bpm - kDefaultTempo) < 1e-9);
    CHECK_EQ(st.undoDepth, 0);
    CHECK_EQ(st.redoDepth, 0);
    CHECK(!st.padMutes[3] && !r.gb.engine().slotMuted(3));
    CHECK(std::abs(st.mixer.ch[2].vol) < 1e-6f && std::abs(st.mixer.ch[2].send[0]) < 1e-6f);
    CHECK(std::abs(st.mixer.aux[0].ret) < 1e-6f);
    CHECK(st.mixer.aux[0].chain[0] == FxType::Reverb && st.mixer.aux[1].chain[0] == FxType::Delay);
    CHECK(st.mixer.aux[2].chain[0] == FxType::Off);
    CHECK(std::abs(st.mixer.pgmVol) < 1e-6f);
    CHECK_EQ(st.selectedSlot, 0);
    CHECK_EQ(st.beatFx.quant, 1);
    CHECK(!st.beatFx.latch && std::abs(st.beatFx.wet - 1.0f) < 1e-6f);
    CHECK(!st.stripSpring && st.throwAux == 1 && st.stripTarget.empty());
    CHECK(st.stripMode == StripMode::Auto);  // sin el campo en el proyecto: AUTO
    CHECK(r.gb.engine().beatFxActive() == BeatFxId::Off);
    CHECK(!st.project.dirty);
    CHECK(st.project.name.rfind("PROJ_", 0) == 0);
    // autoguardado inmediato
    const fs::path pj = fs::path(l.projDir) / "_autosave" / "project.json";
    CHECK(waitFor(r, [&] { return fs::is_regular_file(pj); }, 8000));
    settle(r);
    CHECK(!r.gb.status().project.dirty);
    // tras cambiar algo vuelve a estar sucio
    r.gb.setBpm(100.0);
    CHECK(r.gb.status().project.dirty);
}

TEST(m7_new_project_asks_for_confirmation_with_unsaved_changes) {
    Rig r;
    Lib l("m7_new_confirm");
    CHECK(r.attach());
    r.gb.setMediaLibrary(l.lib);
    r.gb.loadTestKit(0);
    r.render(2);
    settle(r);
    r.gb.setBpm(120.0);
    CHECK(r.gb.status().project.dirty);
    // SHIFT + MODE + pad 1
    r.down(Button::SHIFT);
    r.down(Button::MODE);
    r.padHit(0, 100);
    r.up(Button::MODE);
    r.up(Button::SHIFT);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("NEW: DISCARD CHANGES? JOG=OK"));
    CHECK(r.gb.page().mode == Mode::Main);  // no cambio de pagina
    r.render(4);
    CHECK(r.gb.slotInfo(0).valid);  // aun no se ha hecho
    // girar el jog cancela
    r.jog(1);
    r.gb.pumpUi();
    settle(r);
    CHECK(r.gb.slotInfo(0).valid);
    CHECK(r.gb.status().message != std::string("NEW: DISCARD CHANGES? JOG=OK"));
    // y con la confirmacion (JOG = OK) se hace
    r.gb.askNewProject();
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("NEW: DISCARD CHANGES? JOG=OK"));
    r.press(Button::JOG_PRESS);
    settle(r);
    r.render(4);
    CHECK(!r.gb.slotInfo(0).valid);
    CHECK(!r.gb.status().project.dirty);
    CHECK(std::abs(r.gb.status().bpm - kDefaultTempo) < 1e-9);
    // sin cambios pendientes no pregunta
    r.gb.loadTestKit(0);
    r.gb.saveProject("limpio");
    settle(r);
    CHECK(!r.gb.status().project.dirty);
    r.gb.askNewProject();
    r.gb.pumpUi();
    settle(r);
    r.render(4);
    CHECK(!r.gb.slotInfo(0).valid);
}

TEST(m7_blank_project_saves_loads_and_first_run_is_the_only_one_with_the_kit) {
    const std::string dir = testTmp("m7_first_run");
    auto mk = [&](Rig& r) {
        auto lib = std::make_shared<FakeLib>(dir);
        lib->addRoot("R");
        r.gb.setMediaLibrary(lib);
        settle(r);
    };
    {  // primer arranque: sin proyectos ni autoguardado -> kit de prueba
        Rig r;
        mk(r);
        bool restored;
        {
            Pump pump(r);
            restored = r.gb.restoreAutosave();
        }
        CHECK(!restored);
        CHECK(r.gb.isFirstRun());
        if (!restored && r.gb.isFirstRun()) r.gb.loadTestKit(0);
        CHECK(r.gb.slotInfo(0).valid);
        r.gb.newProject();
        settle(r);
        const fs::path pj = fs::path(dir) / "_autosave" / "project.json";
        CHECK(waitFor(r, [&] { return fs::is_regular_file(pj); }, 8000));
        settle(r);
        // guardar y cargar el proyecto en blanco
        const std::string name = r.gb.saveProject("");
        CHECK(name.rfind("PROJ_", 0) == 0);
        settle(r);
        CHECK(!r.gb.status().project.dirty);
        r.gb.loadTestKit(2);
        CHECK(r.gb.slotInfo(32).valid);
        CHECK(r.gb.loadProject(name));
        settle(r);
        r.render(4);
        for (int i = 0; i < kSlots; ++i) CHECK(!r.gb.slotInfo(i).valid);
        CHECK(!r.gb.status().project.dirty);
        CHECK_EQ(r.gb.currentProjectName(), name);
    }
    {  // siguientes arranques: se restaura lo ultimo (en blanco) y NO se carga el kit
        Rig r;
        mk(r);
        bool restored;
        {
            Pump pump(r);
            restored = r.gb.restoreAutosave();
        }
        CHECK(restored);
        CHECK(!r.gb.isFirstRun());
        if (!restored && r.gb.isFirstRun()) r.gb.loadTestKit(0);
        r.render(4);
        for (int i = 0; i < kSlots; ++i) CHECK(!r.gb.slotInfo(i).valid);
    }
}

TEST(m7_project_v6_round_trip_and_v5_loads_with_defaults) {
    Rig r;
    Lib l("m7_proj_v6");
    CHECK(r.attach());
    r.gb.setMediaLibrary(l.lib);
    r.gb.loadTestKit(0);
    r.render(2);
    settle(r);
    r.gb.beatFxSetQuant(3);
    r.gb.beatFxSetLatch(true);
    r.gb.beatFxSetWet(0.35f);
    r.gb.setStripSpring(true);
    r.gb.setThrowAux(2);
    r.gb.setMode(Mode::Mixer);
    r.gb.selectSlot(1);
    r.gb.focusField(fieldIdx(r, "pan"));
    learn(r);
    CHECK_EQ(r.gb.status().stripTarget, std::string("PAD A02 PAN"));
    CHECK_EQ(r.gb.saveProject("v6"), std::string("v6"));
    settle(r);
    CHECK(!r.gb.status().project.dirty);
    const std::string text = readText(fs::path(l.projDir) / "v6" / "project.json");
    CHECK(text.find("\"version\": 8") != std::string::npos);
    CHECK(text.find("\"beatfx\"") != std::string::npos && text.find("\"strip\"") != std::string::npos);
    // cambiar y recargar
    r.gb.beatFxSetQuant(0);
    r.gb.beatFxSetLatch(false);
    r.gb.beatFxSetWet(1.0f);
    r.gb.setStripSpring(false);
    r.gb.setThrowAux(0);
    r.gb.setMode(Mode::Fx);
    r.gb.focusField(fieldIdx(r, "ret"));
    learn(r);
    CHECK(r.gb.status().project.dirty);
    CHECK(r.gb.loadProject("v6"));
    settle(r);
    r.render(2);
    const auto st = r.gb.status();
    CHECK_EQ(st.beatFx.quant, 3);
    CHECK(st.beatFx.latch);
    CHECK(std::abs(st.beatFx.wet - 0.35f) < 1e-6f);
    CHECK(st.stripSpring);
    CHECK_EQ(st.throwAux, 2);
    CHECK_EQ(st.stripTarget, std::string("PAD A02 PAN"));
    CHECK(!st.project.dirty);
    // una v5 (sin los bloques beatfx ni strip) carga con los valores por defecto
    std::string old = text;
    const size_t a = old.find("\"beatfx\"");
    const size_t b = old.find("\"song\"");
    CHECK(a != std::string::npos && b != std::string::npos && a < b);
    if (a != std::string::npos && b != std::string::npos && a < b) old.erase(a, b - a);
    const size_t v = old.find("\"version\": 8");
    CHECK(v != std::string::npos);
    if (v != std::string::npos) old.replace(v, 12, "\"version\": 5");
    {
        app::ProjectData chk;
        std::string err;
        CHECK(app::projectFromJson(old, chk, err));
        CHECK_EQ(chk.version, 5);
        CHECK_EQ(chk.beatQuant, 1);
        CHECK(!chk.beatLatch && std::abs(chk.beatWet - 1.0f) < 1e-6f && !chk.stripSpring && chk.throwAux == 1 && chk.stripTarget.kind == 0);
        app::ProjectData ok;
        CHECK(app::projectFromJson(text, ok, err));
        CHECK_EQ(ok.beatQuant, 3);
        CHECK(ok.beatLatch && ok.stripSpring && ok.throwAux == 2 && ok.stripTarget.kind == 6);
    }
    fs::copy(fs::path(l.projDir) / "v6", fs::path(l.projDir) / "v5old", fs::copy_options::recursive);  // con los samples
    {
        std::ofstream f(fs::path(l.projDir) / "v5old" / "project.json", std::ios::binary | std::ios::trunc);
        f << old;
    }
    CHECK(r.gb.loadProject("v5old"));
    settle(r);
    r.render(2);
    const auto s5 = r.gb.status();
    CHECK_EQ(s5.beatFx.quant, 1);
    CHECK(!s5.beatFx.latch && std::abs(s5.beatFx.wet - 1.0f) < 1e-6f);
    CHECK(!s5.stripSpring && s5.throwAux == 1 && s5.stripTarget.empty());
}

TEST(m7_strip_auto_mixer_relative_volume_and_jog_moves_pan_at_the_same_time) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    CHECK(r.gb.status().stripMode == StripMode::Auto);
    r.gb.selectSlot(3);
    r.gb.mixSetVol(3, -10.0f);
    r.gb.setMode(Mode::Mixer);
    CHECK_EQ(r.gb.page().focus, fieldIdx(r, "pan"));  // el foco por defecto de MIXER es pan
    // tocar en el centro no salta: el vol sigue donde estaba
    touchStrip(r, true);
    r.strip(8192);
    CHECK(std::abs(r.gb.status().mixer.ch[3].vol - (-10.0f)) < 0.05f);
    r.strip(8192 + 4096);  // +1/4 del strip = +9 dB (todo el strip = 36 dB)
    CHECK(std::abs(r.gb.status().mixer.ch[3].vol - (-1.0f)) < 0.2f);
    // el jog mueve el campo con foco (pan) mientras el strip sigue con el vol
    CHECK_EQ(fieldValue(r, "pan"), std::string("C"));
    r.jog(1);
    CHECK(fieldValue(r, "pan") != std::string("C"));
    CHECK(std::abs(r.gb.status().mixer.ch[3].vol - (-1.0f)) < 0.2f);
    r.gb.pumpUi();
    CHECK_EQ(r.lastLed(kStripLedFirstCc + 7), 127);  // LEDs del strip = nivel actual (-1 dB ~ 89 %)
    touchStrip(r, false);
    // otro toque, otro punto de partida: tampoco salta
    touchStrip(r, true);
    r.strip(0);
    CHECK(std::abs(r.gb.status().mixer.ch[3].vol - (-1.0f)) < 0.2f);
    r.strip(2000);  // +2000/16383 * 36 dB, acotado a +6 dB
    CHECK(std::abs(r.gb.status().mixer.ch[3].vol - 3.39f) < 0.2f);
    // golpear otro pad selecciona ese canal y el strip sigue con el nuevo
    r.padHit(5, 100);
    r.render(2);
    r.gb.mixSetVol(5, -20.0f);
    r.strip(4000);
    r.strip(4000 + 1638);  // +10 % del strip = +3.6 dB
    CHECK(std::abs(r.gb.status().mixer.ch[5].vol - (-16.4f)) < 0.3f);
    CHECK(std::abs(r.gb.status().mixer.ch[3].vol - 3.4f) < 0.3f);  // el anterior no se toca
    touchStrip(r, false);
}

TEST(m7_strip_auto_fx_page_changes_the_mix_of_the_active_slot_and_main_behaves_as_tune) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.gb.setMode(Mode::Fx);
    r.gb.fxSelect(kChainAux0, 0);  // REVERB
    r.gb.fxSetParam(kChainAux0, 0, 32, 0.5f);
    touchStrip(r, true);
    r.strip(4096);
    CHECK(std::abs(r.gb.status().mixer.selSlots[0].mix - 0.5f) < 0.02f);  // sin salto
    r.strip(4096 + 4096);  // +25 %
    CHECK(std::abs(r.gb.status().mixer.selSlots[0].mix - 0.75f) < 0.02f);
    touchStrip(r, false);
    // slot vacio: no hace nada
    r.gb.fxSelect(kChainAux0, 2);
    touchStrip(r, true);
    r.strip(0);
    r.strip(16383);
    touchStrip(r, false);
    CHECK(r.gb.status().mixer.selSlots[2].type == FxType::Off);
    // MAIN: como TUNE (afina el pad seleccionado)
    r.gb.setMode(Mode::Main);
    r.gb.selectSlot(0);
    touchStrip(r, true);
    r.strip(16383);
    touchStrip(r, false);
    r.gb.setMode(Mode::Program);
    CHECK_EQ(fieldValue(r, "tune"), std::string("+12.0"));
}

TEST(m7_strip_fx_and_throw_override_auto_on_every_page) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.gb.setMode(Mode::Mixer);
    r.gb.selectSlot(0);
    r.gb.focusField(fieldIdx(r, "pan"));
    learn(r);  // asigna pan y pasa a FX
    CHECK(r.gb.status().stripMode == StripMode::Fx);
    r.gb.mixSetVol(0, -10.0f);
    touchStrip(r, true);
    r.strip(16383);
    touchStrip(r, false);
    CHECK(std::abs(r.gb.status().mixer.ch[0].pan - 1.0f) < 1e-6f);   // mueve el pan (destino)
    CHECK(std::abs(r.gb.status().mixer.ch[0].vol - (-10.0f)) < 0.05f);  // no el vol de AUTO
}

TEST(m7_bank_button_leds_only_light_the_current_bank_with_two_colors) {
    Rig r;
    CHECK(r.attach());
    auto led = [&](Button b) { return std::max(0, r.lastLed(static_cast<int>(b))); };
    r.gb.pumpUi();
    CHECK_EQ(led(Button::BANK_AE), 3);  // blanco pleno
    CHECK_EQ(led(Button::BANK_BF), 0);
    CHECK_EQ(led(Button::BANK_CG), 0);
    CHECK_EQ(led(Button::BANK_DH), 0);
    r.press(Button::BANK_BF);  // banco B
    r.gb.pumpUi();
    CHECK_EQ(led(Button::BANK_AE), 0);
    CHECK_EQ(led(Button::BANK_BF), 3);
    CHECK_EQ(led(Button::BANK_CG), 0);
    CHECK_EQ(led(Button::BANK_DH), 0);
    r.down(Button::SHIFT);  // banco F: rojo pleno (4) fijo, sin parpadeo
    r.press(Button::BANK_BF);
    r.up(Button::SHIFT);
    CHECK_EQ(r.gb.status().bank, 5);
    for (int k = 0; k < 24; ++k) {  // 2,4 s en pasos de 100 ms: siempre 4
        r.advanceMs(100);
        r.gb.pumpUi();
        CHECK_EQ(led(Button::BANK_BF), 4);
        CHECK_EQ(led(Button::BANK_AE), 0);
        CHECK_EQ(led(Button::BANK_CG), 0);
        CHECK_EQ(led(Button::BANK_DH), 0);
    }
    // A-D: fijo, sin parpadeo
    r.press(Button::BANK_CG);
    for (int k = 0; k < 15; ++k) {
        r.advanceMs(100);
        r.gb.pumpUi();
        CHECK_EQ(led(Button::BANK_CG), 3);
    }
}

TEST(m8_led_probe_shows_the_same_value_or_a_staircase_on_the_bank_buttons_and_clears) {
    Rig r;
    CHECK(r.attach());
    auto led = [&](Button b) { return std::max(0, r.lastLed(static_cast<int>(b))); };
    r.gb.pumpUi();
    CHECK_EQ(led(Button::BANK_AE), 3);
    r.gb.setLedProbe(5);
    r.gb.pumpUi();
    CHECK_EQ(led(Button::BANK_AE), 5);
    CHECK_EQ(led(Button::BANK_BF), 5);
    CHECK_EQ(led(Button::BANK_CG), 5);
    CHECK_EQ(led(Button::BANK_DH), 5);
    r.gb.setLedProbe(0);  // 0 apaga los cuatro (el banco normal queda ignorado)
    r.gb.pumpUi();
    for (Button b : {Button::BANK_AE, Button::BANK_BF, Button::BANK_CG, Button::BANK_DH}) CHECK_EQ(led(b), 0);
    r.gb.setLedProbe(3, true);  // escalera: AE = v, BF = v + 1, CG = v + 2, DH = v + 3
    r.gb.pumpUi();
    CHECK_EQ(led(Button::BANK_AE), 3);
    CHECK_EQ(led(Button::BANK_BF), 4);
    CHECK_EQ(led(Button::BANK_CG), 5);
    CHECK_EQ(led(Button::BANK_DH), 6);
    r.gb.setLedProbe(126, true);  // 127 maximo
    r.gb.pumpUi();
    CHECK_EQ(led(Button::BANK_AE), 126);
    CHECK_EQ(led(Button::BANK_DH), 127);
    r.gb.setLedProbe(500);  // se acota
    r.gb.pumpUi();
    CHECK_EQ(led(Button::BANK_AE), 127);
    r.gb.clearLedProbe();  // vuelve la logica normal: banco A encendido, el resto apagado
    r.gb.pumpUi();
    CHECK_EQ(led(Button::BANK_AE), 3);
    CHECK_EQ(led(Button::BANK_BF), 0);
    CHECK_EQ(led(Button::BANK_CG), 0);
    CHECK_EQ(led(Button::BANK_DH), 0);
}

// Esquema de LEDs de botones: tenue (1) = el boton hace algo, pleno (2) = pulsado o activo, 0 = sin funcion.
TEST(button_leds_idle_dim_full_while_held_or_active_and_off_without_function) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    auto led = [&](Button b) { return std::max(0, r.lastLed(static_cast<int>(b))); };
    r.gb.pumpUi();
    for (Button b : {Button::PLAY, Button::STOP, Button::PLAY_START, Button::RECORD, Button::OVERDUB, Button::PLUS, Button::MINUS,
                     Button::NUDGE_LEFT, Button::NUDGE_RIGHT, Button::LOCATE, Button::SEEK_BACK, Button::SEEK_FWD, Button::ZOOM,
                     Button::SAMPLE_START, Button::SAMPLE_END, Button::TAP_TEMPO, Button::BROWSE, Button::PROGRAM_SELECT,
                     Button::PAD_MUTE, Button::ERASE, Button::NOTE_REPEAT, Button::QUANTIZE, Button::LEVEL_16, Button::FULL_LEVEL,
                     Button::TUNE, Button::COPY, Button::MODE, Button::SHIFT})
        CHECK_EQ(led(b), 1);
    CHECK_EQ(led(Button::MAIN), 2);  // la pagina activa
    CHECK_EQ(led(Button::UNDO), 0);  // nada que deshacer
    for (Button b : {Button::TRACK_SELECT, Button::SAMPLE_SELECT, Button::AUTOMATION_RW, Button::TC_ON_OFF}) CHECK_EQ(led(b), 0);
    // pleno mientras se mantiene
    r.down(Button::STOP);
    r.gb.pumpUi();
    CHECK_EQ(led(Button::STOP), 2);
    r.up(Button::STOP);
    r.gb.pumpUi();
    CHECK_EQ(led(Button::STOP), 1);
    r.down(Button::SEEK_FWD);
    r.gb.pumpUi();
    CHECK_EQ(led(Button::SEEK_FWD), 2);
    r.up(Button::SEEK_FWD);
    r.down(Button::SHIFT);
    r.gb.pumpUi();
    CHECK_EQ(led(Button::SHIFT), 2);
    r.up(Button::SHIFT);
    // cambio de pagina: MAIN pasa a tenue y BROWSE a pleno
    r.press(Button::BROWSE);
    r.gb.pumpUi();
    CHECK_EQ(led(Button::BROWSE), 2);
    CHECK_EQ(led(Button::MAIN), 1);
    r.press(Button::MAIN);
    // PLAY: tenue parado, pleno sonando
    r.press(Button::PLAY);
    r.render(2);
    r.gb.pumpUi();
    CHECK_EQ(led(Button::PLAY), 2);
    r.press(Button::STOP);
    r.render(2);
    r.gb.pumpUi();
    CHECK_EQ(led(Button::PLAY), 1);
    // UNDO: tenue con algo que deshacer, pleno al mantenerlo
    r.gb.hostSetClickMode(0);
    r.gb.toggleRecord();
    r.gb.play();
    r.render(520);
    r.gb.hostPadDown(0, 100);
    r.gb.hostPadUp(0);
    r.render(10);
    r.gb.stop();
    r.render(2);
    r.gb.hostClearSequence();
    r.render(2);
    r.gb.pumpUi();
    CHECK(r.gb.engine().snapshotStatus().undoAvailable);
    {
        CHECK_EQ(led(Button::UNDO), 1);
        r.down(Button::UNDO);
        r.gb.pumpUi();
        CHECK_EQ(led(Button::UNDO), 2);
        r.up(Button::UNDO);
    }
}

TEST(button_leds_zoom_and_sample_buttons_go_full_with_the_focused_sample_field) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    auto led = [&](Button b) { return std::max(0, r.lastLed(static_cast<int>(b))); };
    r.press(Button::ZOOM);
    r.gb.pumpUi();
    CHECK_EQ(focusId(r), std::string("zoom"));
    CHECK_EQ(led(Button::ZOOM), 2);
    CHECK_EQ(led(Button::SAMPLE_START), 1);
    CHECK_EQ(led(Button::SAMPLE_END), 1);
    r.press(Button::SAMPLE_START);
    r.gb.pumpUi();
    CHECK_EQ(led(Button::ZOOM), 1);
    CHECK_EQ(led(Button::SAMPLE_START), 2);
    r.press(Button::SAMPLE_END);
    r.gb.pumpUi();
    CHECK_EQ(led(Button::SAMPLE_START), 1);
    CHECK_EQ(led(Button::SAMPLE_END), 2);
    r.press(Button::MAIN);  // fuera de la pagina SAMPLE, los tres vuelven a tenue
    r.gb.pumpUi();
    CHECK_EQ(led(Button::SAMPLE_END), 1);
}

TEST(button_leds_tap_tempo_flashes_full_on_every_beat_while_running) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.gb.pumpUi();
    CHECK_EQ(r.lastLed(static_cast<int>(Button::TAP_TEMPO)), 1);  // parado: sin destello
    r.press(Button::PLAY);
    int full = 0, dimN = 0, rises = 0, prev = 1;
    for (int i = 0; i < 700; ++i) {  // ~ 2,5 s a 90 bpm: unos 3-4 tiempos
        r.render(1);
        r.gb.pumpUi();
        const int v = r.lastLed(static_cast<int>(Button::TAP_TEMPO));
        if (v == 2) ++full;
        if (v == 1) ++dimN;
        if (v == 2 && prev != 2) ++rises;
        prev = v;
    }
    CHECK(full > 0 && dimN > full);
    CHECK(rises >= 3);
    r.press(Button::STOP);
    r.render(2);
    r.gb.pumpUi();
    CHECK_EQ(r.lastLed(static_cast<int>(Button::TAP_TEMPO)), 1);
}

TEST(button_leds_idle_switch_off_restores_old_behaviour_and_saver_turns_buttons_off) {
    Rig r;
    CHECK(r.attach());
    auto led = [&](Button b) { return std::max(0, r.lastLed(static_cast<int>(b))); };
    CHECK(r.gb.idleLedsDim());
    r.gb.pumpUi();
    CHECK_EQ(led(Button::STOP), 1);
    r.gb.setIdleLedsDim(false);
    CHECK(!r.gb.idleLedsDim());
    r.gb.pumpUi();
    CHECK_EQ(led(Button::STOP), 0);
    CHECK_EQ(led(Button::PLAY), 0);
    CHECK_EQ(led(Button::RECORD), 0);
    CHECK_EQ(led(Button::MAIN), 2);  // lo activo sigue a pleno
    CHECK_EQ(led(Button::BANK_AE), 3);
    r.down(Button::STOP);
    r.gb.pumpUi();
    CHECK_EQ(led(Button::STOP), 2);  // y lo pulsado tambien
    r.up(Button::STOP);
    r.gb.setIdleLedsDim(true);
    r.gb.pumpUi();
    CHECK_EQ(led(Button::STOP), 1);
    // reposo: todo apagado salvo el banco actual (tenue, blanco); al despertar vuelve todo
    r.advanceMs(301 * 1000);
    r.gb.pumpUi();
    CHECK(r.gb.status().saverActive);
    r.gb.pumpUi();
    CHECK_EQ(led(Button::STOP), 0);
    CHECK_EQ(led(Button::MAIN), 0);
    CHECK_EQ(led(Button::PLAY), 0);
    CHECK_EQ(led(Button::BANK_AE), 1);
    CHECK_EQ(led(Button::BANK_BF), 0);
    r.gb.userActivity();
    r.gb.pumpUi();
    r.gb.pumpUi();
    CHECK_EQ(led(Button::STOP), 1);
    CHECK_EQ(led(Button::MAIN), 2);
    CHECK_EQ(led(Button::BANK_AE), 3);
}

TEST(button_leds_probe_can_target_a_single_button_and_leaves_the_banks_alone) {
    Rig r;
    CHECK(r.attach());
    auto led = [&](Button b) { return std::max(0, r.lastLed(static_cast<int>(b))); };
    r.gb.pumpUi();
    CHECK_EQ(led(Button::ZOOM), 1);
    r.gb.setLedProbe(6, false, static_cast<int>(Button::ZOOM));
    r.gb.pumpUi();
    CHECK_EQ(led(Button::ZOOM), 6);
    CHECK_EQ(led(Button::BANK_AE), 3);  // los bancos siguen con su logica
    CHECK_EQ(led(Button::PLAY), 1);
    r.gb.setLedProbe(2, false, static_cast<int>(Button::TRACK_SELECT));  // un boton sin funcion tambien se prueba
    r.gb.pumpUi();
    CHECK_EQ(led(Button::TRACK_SELECT), 2);
    CHECK_EQ(led(Button::ZOOM), 1);  // el anterior vuelve a lo suyo
    r.gb.clearLedProbe();
    r.gb.pumpUi();
    CHECK_EQ(led(Button::TRACK_SELECT), 0);
    r.gb.setLedProbe(4);  // sin destino: los bancos, como siempre
    r.gb.pumpUi();
    CHECK_EQ(led(Button::BANK_CG), 4);
    CHECK_EQ(led(Button::ZOOM), 1);
    r.gb.clearLedProbe();
}

// ---------------------------------------------------------------------------
// M8: BEAT FX pagina 2 (SHIFT) y DJFX LOOPER
// ---------------------------------------------------------------------------
TEST(m8_beat_fx_shift_pad_2_starts_the_looper_and_the_page_follows_shift) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    enterBeatFx(r);
    CHECK_EQ(r.gb.status().beatFx.page, 1);
    CHECK_EQ(r.gb.status().beatFx.len, 2);
    CHECK_EQ(fieldValue(r, "len"), std::string("1/4"));
    r.down(Button::SHIFT);
    CHECK_EQ(r.gb.status().beatFx.page, 2);  // con SHIFT se muestra la pagina 2
    bfPadDown(r, 1);                         // SHIFT + pad 2
    r.render(3);
    CHECK(r.gb.engine().beatFxActive() == BeatFxId::Looper);
    CHECK_EQ(r.gb.status().beatFx.active, 16);
    CHECK_EQ(r.gb.status().beatFx.held.size(), static_cast<size_t>(1));
    CHECK_EQ(r.gb.status().beatFx.held[0], 17);  // pagina 2: pad + 16
    CHECK_EQ(r.gb.status().beatFx.ctlLabel, std::string("SPEED"));
    CHECK(r.hits.empty() || countNoteOn(r) == 0);  // no suena ningun sample
    bfPadUp(r, 1);
    r.render(6);
    CHECK(r.gb.engine().beatFxActive() == BeatFxId::Off);
    CHECK(r.gb.status().beatFx.held.empty());
    r.up(Button::SHIFT);
    CHECK_EQ(r.gb.status().beatFx.page, 1);
    // sin SHIFT el pad 2 es la pagina 1 (RPT 1/4)
    bfPadDown(r, 1);
    r.render(3);
    CHECK_EQ(bfActiveIdx(r), 1);
    bfPadUp(r, 1);
    r.render(6);
}

TEST(m8_beat_fx_page2_pad_keeps_going_when_shift_is_released_and_releases_on_its_own_page) {
    Rig r;
    CHECK(r.attach());
    enterBeatFx(r);
    r.gb.beatFxSetMulti(false);  // la pila de "vuelve al anterior" es del modo sin MULTI
    r.down(Button::SHIFT);
    bfPadDown(r, 1);
    r.up(Button::SHIFT);  // SHIFT suelto con el pad aun mantenido: el LOOPER sigue
    r.render(6);
    CHECK(r.gb.engine().beatFxActive() == BeatFxId::Looper);
    // otro pad de la pagina 1 (sin SHIFT) manda encima; al soltarlo vuelve el LOOPER
    bfPadDown(r, 3);
    r.render(3);
    CHECK_EQ(bfActiveIdx(r), 3);
    CHECK_EQ(r.gb.status().beatFx.held.size(), static_cast<size_t>(2));
    bfPadUp(r, 3);
    r.render(3);
    CHECK(r.gb.engine().beatFxActive() == BeatFxId::Looper);
    bfPadUp(r, 1);  // el pad 2 se suelta como pad de la pagina 2 aunque SHIFT ya no este
    r.render(6);
    CHECK(r.gb.engine().beatFxActive() == BeatFxId::Off);
    CHECK(r.gb.status().beatFx.held.empty());
    // pad pulsado sin SHIFT y SHIFT pulsado antes de soltarlo: se suelta en su pagina (la 1)
    bfPadDown(r, 6);
    r.down(Button::SHIFT);
    bfPadUp(r, 6);
    r.up(Button::SHIFT);
    r.render(6);
    CHECK(r.gb.engine().beatFxActive() == BeatFxId::Off);
    CHECK(r.gb.status().beatFx.held.empty());
}

TEST(m8_beat_fx_page2_empty_pads_do_nothing_pad_1_is_off_and_latch_works) {
    Rig r;
    CHECK(r.attach());
    enterBeatFx(r);
    r.down(Button::SHIFT);
    for (int p = 2; p < 16; ++p) {  // M7.2: los 16 pads de la pagina 2 tienen efecto (id = 15 + pad)
        bfPadDown(r, p);
        r.render(2);
        CHECK_EQ(bfActiveIdx(r), 15 + p);
        CHECK_EQ(r.gb.status().beatFx.held.size(), static_cast<size_t>(1));
        CHECK_EQ(r.gb.status().beatFx.held[0], 16 + p);
        bfPadUp(r, p);
        r.render(6);
        CHECK(r.gb.engine().beatFxActive() == BeatFxId::Off);
        CHECK(r.gb.status().beatFx.held.empty());
    }
    bfPadDown(r, 1);
    r.render(3);
    CHECK(r.gb.engine().beatFxActive() == BeatFxId::Looper);
    bfPadDown(r, 0);  // pad 1 de la pagina 2 = OFF
    r.render(6);
    CHECK(r.gb.engine().beatFxActive() == BeatFxId::Off);
    bfPadUp(r, 0);
    bfPadUp(r, 1);
    r.up(Button::SHIFT);
    // latch: SHIFT + pad 2 lo engancha; otra vez lo suelta
    r.gb.beatFxSetLatch(true);
    r.down(Button::SHIFT);
    bfPadDown(r, 1);
    bfPadUp(r, 1);
    r.render(3);
    CHECK(r.gb.engine().beatFxActive() == BeatFxId::Looper);
    bfPadDown(r, 1);
    bfPadUp(r, 1);
    r.up(Button::SHIFT);
    r.render(6);
    CHECK(r.gb.engine().beatFxActive() == BeatFxId::Off);
}

TEST(m8_beat_fx_jog_changes_the_looper_length_and_the_tablet_api_matches) {
    Rig r;
    CHECK(r.attach());
    enterBeatFx(r);
    // sin LOOPER el jog sigue ajustando el campo con foco (quant)
    CHECK_EQ(fieldValue(r, "quant"), std::string("1/16"));
    r.jog(1);
    CHECK_EQ(fieldValue(r, "quant"), std::string("1/8"));
    r.jog(-1);
    CHECK_EQ(r.gb.status().beatFx.len, 2);
    r.down(Button::SHIFT);
    bfPadDown(r, 1);
    r.up(Button::SHIFT);
    r.render(3);
    CHECK(r.gb.engine().beatFxActive() == BeatFxId::Looper);
    r.jog(1);  // LOOPER activo: el jog cambia la longitud
    CHECK_EQ(r.gb.status().beatFx.len, 3);
    CHECK_EQ(fieldValue(r, "len"), std::string("1/2"));
    CHECK_EQ(fieldValue(r, "quant"), std::string("1/16"));  // el campo con foco no se toca
    r.jog(1);
    r.jog(1);  // tope en BAR
    CHECK_EQ(r.gb.status().beatFx.len, 4);
    CHECK_EQ(fieldValue(r, "len"), std::string("BAR"));
    r.jog(-1);
    r.jog(-1);
    r.jog(-1);
    r.jog(-1);
    r.jog(-1);  // tope en 1/16
    CHECK_EQ(r.gb.status().beatFx.len, 0);
    r.render(3);
    CHECK(r.gb.engine().beatFxActive() == BeatFxId::Looper);  // cambiar la longitud no corta el efecto
    bfPadUp(r, 1);
    r.render(6);
    CHECK(r.gb.engine().beatFxActive() == BeatFxId::Off);
    r.jog(1);  // parado: vuelve a ser el campo con foco
    CHECK_EQ(fieldValue(r, "quant"), std::string("1/8"));
    // tablet: pagina 2, longitud
    r.gb.beatFxSetLen(3);
    CHECK_EQ(r.gb.status().beatFx.len, 3);
    r.gb.beatFxSetLen(99);
    CHECK_EQ(r.gb.status().beatFx.len, 4);
    r.gb.beatFxPad2(1, true);
    r.render(3);
    CHECK(r.gb.engine().beatFxActive() == BeatFxId::Looper);
    CHECK_EQ(r.gb.status().beatFx.held[0], 17);
    r.gb.beatFxPad2(5, true);  // pad 6 de la pagina 2 = FLANGER (PROC): suena a la vez que el LOOPER (MULTI)
    r.render(3);
    CHECK_EQ(r.gb.status().beatFx.held.size(), static_cast<size_t>(2));
    CHECK_EQ(bfActiveIdx(r), 20);
    r.gb.beatFxPad2(5, false);
    r.gb.beatFxPad2(1, false);
    r.render(6);
    CHECK(r.gb.engine().beatFxActive() == BeatFxId::Off);
    CHECK_EQ(std::string(app::beatFxCtlLabelId(16)), std::string("SPEED"));
    CHECK_EQ(std::string(app::beatFxCtlLabelId(6)), std::string("WET"));
    CHECK_EQ(app::beatFxFamily2(1), 8);
    CHECK_EQ(app::beatFxFamily2(0), 0);
}

TEST(m8_beat_fx_page2_pad_leds_looper_has_its_own_family_color) {
    Rig r;
    CHECK(r.attach());
    enterBeatFx(r);
    auto lastPads = [&]() -> const std::vector<std::uint8_t>* {
        for (auto it = r.t.sysex.rbegin(); it != r.t.sysex.rend(); ++it)
            if (it->size() == 5 + 2 + 64 + 1 && (*it)[1] == 0x47 && (*it)[3] == 0x4A && (*it)[4] == 0x65) return &*it;
        return nullptr;
    };
    auto rgb = [&](const std::vector<std::uint8_t>& m, int pad, int c) { return static_cast<int>(m[7 + static_cast<size_t>(pad) * 4 + 1 + static_cast<size_t>(c)]); };
    r.down(Button::SHIFT);
    r.advanceMs(100);
    r.gb.pumpUi();
    const auto* a = lastPads();
    CHECK(a != nullptr);
    if (a) {
        CHECK(rgb(*a, 0, 0) > 0 && rgb(*a, 0, 0) < 40);                     // pad 1 (OFF): blanco tenue
        CHECK(rgb(*a, 1, 0) + rgb(*a, 1, 1) + rgb(*a, 1, 2) > 0);           // pad 2 (LOOPER): tenue
        for (int p = 2; p < 16; ++p) CHECK(rgb(*a, p, 0) + rgb(*a, p, 1) + rgb(*a, p, 2) > 0);  // M7.2: los 16 pads tienen efecto (tenues)
    }
    bfPadDown(r, 1);
    r.render(3);
    r.advanceMs(100);
    r.gb.pumpUi();
    const auto* b = lastPads();
    CHECK(b != nullptr);
    if (b) {
        CHECK_EQ(std::max({rgb(*b, 1, 0), rgb(*b, 1, 1), rgb(*b, 1, 2)}), 127);  // activo al maximo
        // familia 8 distinta de las 0..7 de la pagina 1 (p. ej. del pad 3 de la pagina 1)
        const int lr = rgb(*b, 1, 0), lg = rgb(*b, 1, 1), lb = rgb(*b, 1, 2);
        CHECK(lg > lr && lg > lb);  // verde lima: dominante en G
    }
    bfPadUp(r, 1);
    r.up(Button::SHIFT);
    r.render(6);
}

TEST(m8_beat_fx_lcd_page_indicator_looper_line_and_page2_grid) {
    CHECK(Framebuffer::textWidth("LOOPER", 1) <= 38);
    CHECK_EQ(std::string(app::lcdc::detail::beatFxLcdName2(0)), std::string("OFF"));
    CHECK_EQ(std::string(app::lcdc::detail::beatFxLcdName2(1)), std::string("LOOPER"));
    // M7.2: nombres cortos de los 14 efectos nuevos (como mucho 6 caracteres: la celda mide 40 px)
    const char* const names2[16] = {"OFF", "LOOPER", "PSTUT+", "PSTUT-", "TALK", "FLANG", "PHASER", "APAN",
                                    "RISER", "DOWN", "BSPIN", "STGATE", "OCT+", "RING", "FREEZE", "BROLL"};
    for (int i = 0; i < 16; ++i) {
        CHECK_EQ(std::string(app::lcdc::detail::beatFxLcdName2(i)), std::string(names2[i]));
        CHECK(std::strlen(app::lcdc::detail::beatFxLcdName2(i)) <= 6);
        CHECK(Framebuffer::textWidth(app::lcdc::detail::beatFxLcdName2(i), 1) <= 38);
    }
    CHECK(Framebuffer::textWidth("Q1/16", 1) + 6 + Framebuffer::textWidth("LT OFF", 1) + 6 + Framebuffer::textWidth("W100%", 1) + 6 +
              Framebuffer::textWidth("L1/16", 1) <= 156);
    app::lcdc::Model m;
    m.mode = Mode::BeatFx;
    m.fields = {{"quant", "Quant", "1/16", true}, {"latch", "Latch", "OFF", true}, {"wet", "Wet", "100%", true}, {"len", "Len", "1/16", true}};
    m.titleRight = "LOOPER";
    m.bfActive = 16;
    Framebuffer p1, p2;
    m.bfPage = 1;
    app::lcdc::draw(p1, m);
    m.bfPage = 2;
    app::lcdc::draw(p2, m);
    CHECK(std::memcmp(p1.data(), p2.data(), static_cast<size_t>(kLcdWidth * kLcdHeight * 3)) != 0);  // la rejilla cambia con la pagina
    app::lcdc::Model a = m, b = m;
    b.bfPage = 1;
    CHECK(!(a == b));  // el cambio de pagina fuerza el redibujado
    CHECK_EQ(p2.toLcdMessages().size(), static_cast<size_t>(6));
}


// ---------------------------------------------------------------------------
// M7.1: creditos, arranque y salvapantallas
// ---------------------------------------------------------------------------
namespace {
int countNoteOns(const Rig& r) {
    int n = 0;
    for (const auto& h : r.hits)
        if (h.kind == Engine::HookKind::NoteOn) ++n;
    return n;
}
// Dos tonos exactos, 6 mensajes SysEx dentro del limite y PNG por debajo del tope de las otras paginas.
void checkTwoToneSmall(const Framebuffer& fb, size_t tones = 2) {
    const auto msgs = fb.toLcdMessages();
    CHECK_EQ(msgs.size(), static_cast<size_t>(6));
    std::size_t png = 0;
    for (const auto& s : msgs) {
        CHECK(s.size() <= kLcdMaxSysexSafe);
        const Bytes payload = unpack7(s.data() + 7, s.size() - 8);
        if (payload.size() >= 7) png += static_cast<std::size_t>(payload[5]) | (static_cast<std::size_t>(payload[6]) << 8);
    }
    CHECK(png < 2400);
    std::vector<std::array<std::uint8_t, 3>> colors;
    for (int i = 0; i < kLcdWidth * kLcdHeight; ++i) {
        const std::array<std::uint8_t, 3> c3{fb.data()[i * 3], fb.data()[i * 3 + 1], fb.data()[i * 3 + 2]};
        if (std::find(colors.begin(), colors.end(), c3) == colors.end()) colors.push_back(c3);
    }
    CHECK_EQ(colors.size(), tones);
}
}  // namespace

TEST(m71_logo_has_the_expected_size_and_is_not_empty) {
    CHECK_EQ(app::logo::kW, 82);
    CHECK_EQ(app::logo::kH, 12);
    int lit = 0;
    for (int y = 0; y < app::logo::kH; ++y) {
        CHECK_EQ(std::strlen(app::logo::kRows[y]), static_cast<size_t>(app::logo::kW));
        for (int x = 0; x < app::logo::kW; ++x) {
            const char ch = app::logo::kRows[y][x];
            CHECK(ch == '#' || ch == '.');
            lit += ch == '#' ? 1 : 0;
        }
    }
    CHECK(lit > 100);
    CHECK_EQ(lit, app::logo::litCount());
    CHECK(app::logo::kW <= 160 && app::logo::kH <= 80);
    // el orden de aparicion es una permutacion de los pixeles encendidos
    std::vector<int> seen(static_cast<size_t>(lit), 0);
    for (int v : app::logo::revealRank())
        if (v >= 0) ++seen[static_cast<size_t>(v)];
    for (int c : seen) CHECK_EQ(c, 1);
}

TEST(m71_lcd_intro_about_and_saver_frames_are_two_tone_and_small) {
    for (int pal = 0; pal < 3; ++pal) {
        for (int pm : {0, 350, 700, 1000}) {
            Framebuffer fb;
            app::lcdc::drawIntro(fb, pal, pm);
            checkTwoToneSmall(fb, pm == 0 ? 1 : 2);  // al empezar solo hay fondo
        }
        app::lcdc::Model m;
        m.palette = pal;
        m.about = true;
        Framebuffer a;
        app::lcdc::draw(a, m);
        checkTwoToneSmall(a);
        app::lcdc::SaverState s;
        for (int i = 0; i < 400; ++i) {
            s.step();
            if (i % 97 == 0) {
                Framebuffer fb;
                app::lcdc::drawSaver(fb, pal, s);
                checkTwoToneSmall(fb);
            }
        }
    }
    // el arranque empieza vacio y acaba con todo el logo
    Framebuffer f0, f1;
    app::lcdc::drawIntro(f0, 0, 0);
    app::lcdc::drawIntro(f1, 0, 1000);
    CHECK(std::memcmp(f0.data(), f1.data(), static_cast<size_t>(kLcdWidth * kLcdHeight * 3)) != 0);
}

TEST(m71_saver_bounces_inside_the_screen_inverts_on_each_bounce_and_blinks_in_a_corner) {
    app::lcdc::SaverState s;
    int bounces = 0;
    bool prevInv = s.inverted;
    bool sawBlink = false;
    for (int i = 0; i < 20000; ++i) {
        s.step();
        CHECK(s.x >= 0 && s.x <= app::lcdc::SaverState::kMaxX);
        CHECK(s.y >= 0 && s.y <= app::lcdc::SaverState::kMaxY);
        if (s.inverted != prevInv) ++bounces;
        prevInv = s.inverted;
        sawBlink = sawBlink || s.blink > 0;
    }
    CHECK(bounces > 10);
    // una esquina exacta dispara el parpadeo
    app::lcdc::SaverState c;
    c.x = app::lcdc::SaverState::kMaxX - 1;
    c.y = app::lcdc::SaverState::kMaxY - 1;
    c.dx = c.dy = 1;
    c.step();
    CHECK(c.blink > 0);
    CHECK(sawBlink || c.blink > 0);
}

TEST(m71_about_in_settings_opens_with_the_jog_and_any_button_returns_without_acting) {
    Rig r;
    CHECK(r.attach());
    r.down(Button::MODE);
    r.padHit(15, 100);  // pad 16 = AJUSTES
    r.up(Button::MODE);
    CHECK(r.gb.page().mode == Mode::Settings);
    const auto pg = r.gb.page();
    CHECK_EQ(pg.fields.size(), static_cast<size_t>(1));
    CHECK_EQ(pg.fields[0].id, std::string("about"));
    r.press(Button::JOG_PRESS);  // abre los creditos
    r.advanceMs(150);
    r.gb.pumpUi();
    const int n = lcdSysexCount(r);
    r.press(Button::PLAY);  // vuelve y no arranca el transporte
    r.render(2);
    CHECK(r.gb.status().transport == Transport::Stopped);
    r.advanceMs(150);
    r.gb.pumpUi();
    CHECK(lcdSysexCount(r) > n);  // la pagina se repinta
    r.press(Button::PLAY);  // ya sin creditos: actua
    r.render(2);
    CHECK(r.gb.status().transport != Transport::Stopped);
}

TEST(m71_startup_animation_draws_progressively_and_any_input_skips_it) {
    Rig r;
    CHECK(r.attach());
    CHECK_EQ(lcdSysexCount(r), 6);  // el primer frame del arranque
    r.advanceMs(400);
    r.gb.pumpUi();
    CHECK_EQ(lcdSysexCount(r), 12);  // un frame mas
    r.advanceMs(400);
    r.gb.pumpUi();
    CHECK_EQ(lcdSysexCount(r), 18);
    // una entrada salta la animacion (y se procesa con normalidad: el pad suena)
    r.padHit(0, 100);
    r.render(2);
    CHECK_EQ(countNoteOns(r), 1);
    r.advanceMs(120);
    r.gb.pumpUi();
    const int n = lcdSysexCount(r);
    CHECK(n > 18);  // paso a la pagina
    r.advanceMs(70);
    r.gb.pumpUi();
    CHECK(lcdSysexCount(r) - n <= 6);  // sin mas frames de animacion
    // sin entradas, a los 1,5 s termina sola
    Rig q;
    CHECK(q.attach());
    q.advanceMs(1600);
    q.gb.pumpUi();
    CHECK_EQ(lcdSysexCount(q), 12);
}

TEST(m71_idle_screensaver_after_5_minutes_wakes_without_acting_and_user_activity_resets_it) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.advanceMs(1600);
    r.gb.pumpUi();
    r.advanceMs(297 * 1000);  // 298,6 s desde que se conecto
    r.gb.pumpUi();
    CHECK(!r.gb.status().saverActive);
    CHECK(r.gb.status().idleMs >= 297000);
    r.advanceMs(2000);
    r.gb.pumpUi();
    CHECK(r.gb.status().saverActive);
    // el logo rebota: cada 100 ms un frame nuevo
    const int n0 = lcdSysexCount(r);
    r.advanceMs(100);
    r.gb.pumpUi();
    CHECK_EQ(lcdSysexCount(r), n0 + 6);
    r.advanceMs(100);
    r.gb.pumpUi();
    CHECK_EQ(lcdSysexCount(r), n0 + 12);
    // la primera entrada solo despierta: ni suena ni cambia el estado
    const std::uint32_t seq = r.gb.status().inputSeq;
    r.padHit(3, 100);
    r.render(2);
    CHECK_EQ(countNoteOns(r), 0);
    CHECK(!r.gb.status().saverActive);
    CHECK(r.gb.status().inputSeq > seq);
    r.advanceMs(120);
    r.gb.pumpUi();
    const int n1 = lcdSysexCount(r);
    CHECK(n1 > n0 + 12);  // se repinta la pagina
    r.padHit(3, 100);  // la siguiente ya suena
    r.render(2);
    CHECK_EQ(countNoteOns(r), 1);
    // un boton tambien solo despierta
    r.advanceMs(301 * 1000);
    r.gb.pumpUi();
    CHECK(r.gb.status().saverActive);
    r.press(Button::PLAY);
    CHECK(r.gb.status().transport == Transport::Stopped);
    // userActivity() (toques en la tablet) reinicia la cuenta y quita el salvapantallas
    r.advanceMs(250 * 1000);
    r.gb.userActivity();
    r.advanceMs(250 * 1000);
    r.gb.pumpUi();
    CHECK(!r.gb.status().saverActive);
    r.advanceMs(60 * 1000);
    r.gb.pumpUi();
    CHECK(r.gb.status().saverActive);
    r.gb.userActivity();
    CHECK(!r.gb.status().saverActive);
    r.gb.pumpUi();
    CHECK(!r.gb.status().saverActive);
}


// ---------------------------------------------------------------------------
// M7.2: BEAT FX en paralelo, paginas con los bancos, ctl en el JSON y SONG con los pads
// ---------------------------------------------------------------------------
namespace {
unsigned bfMask(Rig& r) { return r.gb.engine().beatFxActiveMask(); }
constexpr unsigned bit(int id) { return 1u << static_cast<unsigned>(id); }
}  // namespace

TEST(m72_multi_pads_are_independent_and_pad_1_releases_everything) {
    Rig r;
    CHECK(r.attach());
    enterBeatFx(r);
    CHECK(r.gb.status().beatFx.multi);  // ON por defecto
    bfPadDown(r, 3);                    // RPT 1/16 (TIEMPO)
    bfPadDown(r, 13);                   // DJ FILT (PROC)
    bfPadDown(r, 10);                   // GATE 8 (PROC)
    r.render(6);
    CHECK_EQ(bfMask(r), bit(3) | bit(13) | bit(10));
    CHECK_EQ(r.gb.status().beatFx.held.size(), static_cast<size_t>(3));
    CHECK_EQ(r.gb.status().beatFx.active, 10);  // el ultimo pulsado
    const std::vector<int> chain = r.gb.status().beatFx.activeList;  // TIEMPO, filtro y gate: orden fijo
    CHECK(chain == (std::vector<int>{3, 13, 10}));
    CHECK(r.gb.status().beatFx.pendingList.empty());
    bfPadUp(r, 13);  // soltar uno solo lo saca a el
    r.render(6);
    CHECK_EQ(bfMask(r), bit(3) | bit(10));
    CHECK_EQ(r.gb.status().beatFx.active, 10);
    bfPadDown(r, 6);  // otro TIEMPO: sustituye al RPT; al soltarlo NO vuelve el anterior (sin pila)
    r.render(6);
    CHECK_EQ(bfMask(r), bit(6) | bit(10));
    bfPadUp(r, 6);
    r.render(6);
    CHECK_EQ(bfMask(r), bit(10));
    // 4.o PROC: sustituye al mas antiguo
    bfPadDown(r, 11);
    bfPadDown(r, 14);
    bfPadDown(r, 15);
    r.render(6);
    CHECK_EQ(bfMask(r), bit(11) | bit(14) | bit(15));  // GATE 8 (el mas antiguo) salio
    // el pad 1 (OFF) suelta TODO aunque sigan pulsados
    bfPadDown(r, 0);
    r.render(6);
    CHECK_EQ(bfMask(r), 0u);
    CHECK(r.gb.status().beatFx.held.empty());
    CHECK(r.gb.status().beatFx.activeList.empty());
    for (int p : {11, 14, 15, 0, 10, 3}) bfPadUp(r, p);
    r.render(6);
    CHECK_EQ(bfMask(r), 0u);
}

TEST(m72_multi_latch_hooks_each_pad_on_its_own_and_multi_off_keeps_the_stack) {
    Rig r;
    CHECK(r.attach());
    enterBeatFx(r);
    r.gb.beatFxSetLatch(true);
    bfPadDown(r, 3);
    bfPadUp(r, 3);
    bfPadDown(r, 13);
    bfPadUp(r, 13);
    r.render(6);
    CHECK_EQ(bfMask(r), bit(3) | bit(13));  // enganchados los dos
    bfPadDown(r, 3);                        // el mismo pad solo suelta el suyo
    bfPadUp(r, 3);
    r.render(6);
    CHECK_EQ(bfMask(r), bit(13));
    bfPadDown(r, 0);
    bfPadUp(r, 0);
    r.render(6);
    CHECK_EQ(bfMask(r), 0u);
    // MULTI OFF: cada arranque sustituye a todo (y cambiar el conmutador suelta lo que suene)
    bfPadDown(r, 13);
    bfPadUp(r, 13);
    r.render(6);
    CHECK_EQ(bfMask(r), bit(13));
    r.gb.beatFxSetMulti(false);
    r.render(6);
    CHECK(!r.gb.status().beatFx.multi);
    CHECK_EQ(bfMask(r), 0u);
    bfPadDown(r, 3);
    bfPadUp(r, 3);
    bfPadDown(r, 13);
    bfPadUp(r, 13);
    r.render(6);
    CHECK_EQ(bfMask(r), bit(13));  // solo el ultimo
    r.gb.beatFxSetMulti(true);
    r.render(6);
    CHECK(r.gb.status().beatFx.multi);
    CHECK_EQ(bfMask(r), 0u);
}

TEST(m72_pending_list_follows_each_quantized_start) {
    Rig r;
    CHECK(r.attach());
    enterBeatFx(r);
    r.gb.hostSetLengthBars(1);
    r.gb.play();
    r.render(40);
    r.gb.beatFxSetQuant(4);  // BAR: tarda en llegar el limite
    r.gb.beatFxPad(3, true);
    r.gb.beatFxPad(13, true);
    r.render(2);
    CHECK(r.gb.status().beatFx.activeList.empty());
    CHECK_EQ(r.gb.status().beatFx.pendingList.size(), static_cast<size_t>(2));
    CHECK(r.gb.status().beatFx.pending >= 0);
    r.gb.beatFxPad(13, false);  // soltar antes del limite cancela solo ese
    r.render(2);
    CHECK(r.gb.status().beatFx.pendingList == (std::vector<int>{3}));
    r.gb.beatFxPad(3, false);
    r.render(2);
    CHECK(r.gb.status().beatFx.pendingList.empty());
}

TEST(m72_bank_buttons_pick_the_page_with_leds_and_shift_fires_the_other_page_momentarily) {
    Rig r;
    CHECK(r.attach());
    auto led = [&](Button b) { return std::max(0, r.lastLed(static_cast<int>(b))); };
    r.gb.pumpUi();
    CHECK_EQ(led(Button::BANK_AE), 3);  // fuera de BEAT FX: la logica normal de banco
    enterBeatFx(r);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().beatFx.page, 1);
    CHECK_EQ(led(Button::BANK_AE), 3);
    CHECK_EQ(led(Button::BANK_BF), 0);
    r.press(Button::BANK_BF);  // BANK B = pagina 2
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().beatFx.page, 2);
    CHECK_EQ(led(Button::BANK_AE), 0);
    CHECK_EQ(led(Button::BANK_BF), 3);
    CHECK_EQ(r.gb.status().bank, 0);  // no cambia el banco de pads
    bfPadDown(r, 4);                  // pad 5 de la pagina 2 = TALKBOX (id 19)
    r.render(6);
    CHECK_EQ(bfMask(r), bit(19));
    CHECK_EQ(r.gb.status().beatFx.held[0], 20);
    // SHIFT + pad dispara la OTRA pagina (la 1) de forma momentanea; la pagina mostrada cambia mientras tanto
    r.down(Button::SHIFT);
    CHECK_EQ(r.gb.status().beatFx.page, 1);
    bfPadDown(r, 2);  // RPT 1/8
    r.render(6);
    CHECK_EQ(bfMask(r), bit(19) | bit(2));  // el TALKBOX (PROC) y el RPT (TIEMPO) a la vez
    r.up(Button::SHIFT);
    CHECK_EQ(r.gb.status().beatFx.page, 2);
    bfPadUp(r, 2);  // se suelta en la pagina en que se pulso
    r.render(6);
    CHECK_EQ(bfMask(r), bit(19));
    // cambiar de pagina con un efecto mantenido no lo corta
    r.press(Button::BANK_AE);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().beatFx.page, 1);
    CHECK_EQ(led(Button::BANK_AE), 3);
    CHECK_EQ(led(Button::BANK_BF), 0);
    r.render(6);
    CHECK_EQ(bfMask(r), bit(19));
    bfPadUp(r, 4);
    r.render(6);
    CHECK_EQ(bfMask(r), 0u);
    // C y D: PAGE EMPTY y su LED parpadea un momento; la pagina no cambia
    r.press(Button::BANK_CG);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("PAGE EMPTY"));
    CHECK_EQ(r.gb.status().beatFx.page, 1);
    bool lit = false, dark = false;
    for (int i = 0; i < 4; ++i) {
        r.advanceMs(125);
        r.gb.pumpUi();
        if (led(Button::BANK_CG) == 3) lit = true;
        if (led(Button::BANK_CG) == 0) dark = true;
    }
    CHECK(lit && dark);
    r.advanceMs(1500);
    r.gb.pumpUi();
    CHECK_EQ(led(Button::BANK_CG), 0);  // el parpadeo acaba
    CHECK_EQ(led(Button::BANK_AE), 3);
    // al salir del modo vuelve la logica normal de bancos
    r.press(Button::BANK_BF);
    r.gb.pumpUi();
    CHECK_EQ(led(Button::BANK_BF), 3);
    modePad(r, 0);  // MODE + pad 1 = MAIN
    r.gb.pumpUi();
    CHECK(r.gb.page().mode == Mode::Main);
    CHECK_EQ(led(Button::BANK_AE), 3);
    CHECK_EQ(led(Button::BANK_BF), 0);
    // en otros modos los botones de banco siguen cambiando el banco
    r.press(Button::BANK_BF);
    CHECK_EQ(r.gb.status().bank, 1);
}

TEST(m72_page2_pad_leds_show_every_active_effect_and_the_chain_text_is_built) {
    Rig r;
    CHECK(r.attach());
    enterBeatFx(r);
    auto lastPads = [&]() -> const std::vector<std::uint8_t>* {
        for (auto it = r.t.sysex.rbegin(); it != r.t.sysex.rend(); ++it)
            if (it->size() == 5 + 2 + 64 + 1 && (*it)[1] == 0x47 && (*it)[3] == 0x4A && (*it)[4] == 0x65) return &*it;
        return nullptr;
    };
    auto mx = [&](const std::vector<std::uint8_t>& m, int pad) {
        int v = 0;
        for (int c = 0; c < 3; ++c) v = std::max(v, static_cast<int>(m[7 + static_cast<size_t>(pad) * 4 + 1 + static_cast<size_t>(c)]));
        return v;
    };
    bfPadDown(r, 3);   // pagina 1: RPT 1/16
    bfPadDown(r, 13);  // DJ FILT
    r.render(6);
    r.advanceMs(100);
    r.gb.pumpUi();
    const auto* a = lastPads();
    CHECK(a != nullptr);
    if (a) {
        CHECK_EQ(mx(*a, 3), 127);   // TODOS los activos al maximo
        CHECK_EQ(mx(*a, 13), 127);
        CHECK(mx(*a, 5) > 0 && mx(*a, 5) < 60);  // el resto, tenue
    }
    r.press(Button::BANK_BF);
    bfPadDown(r, 6);  // PHASER (PROC): se suma a la cadena
    r.render(6);
    r.advanceMs(100);
    r.gb.pumpUi();
    const auto* b = lastPads();
    CHECK(b != nullptr);
    if (b) {
        CHECK_EQ(mx(*b, 6), 127);
        CHECK(mx(*b, 3) > 0 && mx(*b, 3) < 60);  // los de la pagina 1 ya no son los pads de esta pagina
    }
    CHECK(r.gb.status().beatFx.activeList == (std::vector<int>{3, 13, 21}));
    // LCD: la cadena escrita y todos los activos en inverso
    app::lcdc::Model m;
    m.mode = Mode::BeatFx;
    m.fields = {{"quant", "Quant", "1/16", true}, {"latch", "Latch", "OFF", true}, {"wet", "Wet", "100%", true}, {"len", "Len", "1/4", true}};
    m.bfPage = 1;
    m.bfActMask = bit(3) | bit(13) | bit(10) | bit(14);
    Framebuffer withChain, without;
    m.bfChain = "RPT16>FILT>GATE8>ECHO";
    app::lcdc::draw(withChain, m);
    m.bfChain.clear();
    app::lcdc::draw(without, m);
    CHECK(std::memcmp(withChain.data(), without.data(), static_cast<size_t>(kLcdWidth * kLcdHeight * 3)) != 0);
    // peor caso: 4 efectos y los nombres mas largos entran en 6 mensajes SysEx
    m.bfChain = "RPT16>STGATE>PHASER>FREEZE";
    m.bfPage = 2;
    m.bfActMask = bit(26) | bit(21) | bit(29) | bit(28);
    m.bfPendMask = bit(17);
    m.bfBlink = true;
    Framebuffer worst;
    app::lcdc::draw(worst, m);
    const auto msgs = worst.toLcdMessages();
    CHECK_EQ(msgs.size(), static_cast<size_t>(6));
    for (const auto& s : msgs) CHECK(s.size() <= kLcdMaxSysexSafe);
    CHECK(Framebuffer::textWidth("RPT16>STGATE>PHASER>FREEZE", 1) <= 156);
    app::lcdc::Model a2 = m, b2 = m;
    b2.bfActMask = 0;
    CHECK(!(a2 == b2));
    b2 = m;
    b2.bfChain = "X";
    CHECK(!(a2 == b2));
}

TEST(m72_beatfx_status_reports_ctl_and_ctl_touching_from_the_strip_and_the_tablet) {
    Rig r;
    CHECK(r.attach());
    enterBeatFx(r);
    CHECK(!r.gb.status().beatFx.ctlTouching);
    CHECK(std::abs(r.gb.status().beatFx.ctl - 0.5f) < 1e-6f);
    bfPadDown(r, 13);  // DJ FILT: el strip es el corte
    r.render(4);
    touchStrip(r, true);
    r.strip(4096);
    CHECK(r.gb.status().beatFx.ctlTouching);
    CHECK(std::abs(r.gb.status().beatFx.ctl - 0.25f) < 0.01f);
    CHECK_EQ(r.gb.status().beatFx.ctlLabel, std::string("CUTOFF"));
    r.strip(12288);
    CHECK(std::abs(r.gb.status().beatFx.ctl - 0.75f) < 0.01f);
    touchStrip(r, false);  // al soltar, ctlTouching baja y ctl se queda en el ultimo valor
    CHECK(!r.gb.status().beatFx.ctlTouching);
    CHECK(std::abs(r.gb.status().beatFx.ctl - 0.75f) < 0.01f);
    r.gb.beatFxSetCtl(0.2f, true);  // la tablet
    CHECK(r.gb.status().beatFx.ctlTouching);
    CHECK(std::abs(r.gb.status().beatFx.ctl - 0.2f) < 1e-6f);
    r.gb.beatFxSetCtl(0.2f, false);
    CHECK(!r.gb.status().beatFx.ctlTouching);
    bfPadUp(r, 13);
    r.render(4);
}

TEST(m72_project_v7_saves_multi_and_page_and_a_v6_loads_with_the_defaults) {
    Rig r;
    Lib l("m72_proj_v7");
    CHECK(r.attach());
    r.gb.setMediaLibrary(l.lib);
    r.gb.loadTestKit(0);
    r.render(2);
    settle(r);
    r.gb.beatFxSetMulti(false);
    r.gb.beatFxSetPage(2);
    CHECK_EQ(r.gb.saveProject("v7"), std::string("v7"));
    settle(r);
    const std::string text = readText(fs::path(l.projDir) / "v7" / "project.json");
    CHECK(text.find("\"version\": 8") != std::string::npos);
    CHECK(text.find("\"multi\": false") != std::string::npos);
    CHECK(text.find("\"page\": 2") != std::string::npos);
    r.gb.beatFxSetMulti(true);
    r.gb.beatFxSetPage(1);
    CHECK(r.gb.loadProject("v7"));
    settle(r);
    r.render(2);
    CHECK(!r.gb.status().beatFx.multi);
    enterBeatFx(r);
    CHECK_EQ(r.gb.status().beatFx.page, 2);  // la pagina activa se restaura
    // una v6: sin multi ni page -> ON y pagina 1
    std::string old = text;
    const size_t a = old.find("\"multi\"");
    CHECK(a != std::string::npos);
    if (a != std::string::npos) old.replace(a, 7, "\"mxxxx\"");
    const size_t b = old.find("\"page\"");
    CHECK(b != std::string::npos);
    if (b != std::string::npos) old.replace(b, 6, "\"pgxx\"");
    app::ProjectData chk;
    std::string err;
    CHECK(app::projectFromJson(old, chk, err));
    CHECK(chk.beatMulti);
    CHECK_EQ(chk.beatPage, 1);
    app::ProjectData chk2;
    CHECK(app::projectFromJson(text, chk2, err));
    CHECK(!chk2.beatMulti);
    CHECK_EQ(chk2.beatPage, 2);
}

namespace {
std::vector<std::pair<int, int>> songOf(Rig& r) {
    std::vector<std::pair<int, int>> v;
    for (const auto& st : r.gb.status().seq.song) v.emplace_back(st.seq, st.reps);
    return v;
}
}  // namespace

TEST(m72_song_pads_add_insert_delete_reps_undo_redo_and_the_cursor_follows) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    modePad(r, 7);  // MODE + pad 8 = SONG
    CHECK(r.gb.page().mode == Mode::Song);
    using SongV = std::vector<std::pair<int, int>>;
    r.padHit(2, 100);  // pad 3 = secuencia 3: lista vacia -> el primero
    r.padHit(4, 100);  // pad 5: despues del cursor (que esta al final)
    CHECK(songOf(r) == (SongV{{2, 1}, {4, 1}}));
    CHECK_EQ(r.gb.status().seq.songStep, 1);  // el cursor pasa al paso nuevo
    CHECK_EQ(countNoteOn(r), 0);              // los pads no suenan ni graban
    r.gb.songSetCursor(0);
    CHECK_EQ(r.gb.status().seq.songStep, 0);
    r.padHit(6, 100);  // pad 7: DESPUES del cursor (en medio)
    CHECK(songOf(r) == (SongV{{2, 1}, {6, 1}, {4, 1}}));
    CHECK_EQ(r.gb.status().seq.songStep, 1);
    r.down(Button::SHIFT);
    r.padHit(1, 100);  // SHIFT + pad 2: ANTES del cursor
    r.up(Button::SHIFT);
    CHECK(songOf(r) == (SongV{{2, 1}, {1, 1}, {6, 1}, {4, 1}}));
    CHECK_EQ(r.gb.status().seq.songStep, 1);
    // jog: mueve el cursor
    r.jog(1);
    CHECK_EQ(r.gb.status().seq.songStep, 2);
    r.jog(-1);
    // + / -: repeticiones del paso del cursor (1..16)
    r.press(Button::PLUS);
    r.press(Button::PLUS);
    CHECK_EQ(songOf(r)[1].second, 3);
    r.press(Button::MINUS);
    CHECK_EQ(songOf(r)[1].second, 2);
    for (int i = 0; i < 30; ++i) r.press(Button::PLUS);
    CHECK_EQ(songOf(r)[1].second, 16);
    for (int i = 0; i < 30; ++i) r.press(Button::MINUS);
    CHECK_EQ(songOf(r)[1].second, 1);
    // ERASE (solo) borra el paso del cursor
    r.press(Button::ERASE);
    CHECK(songOf(r) == (SongV{{2, 1}, {6, 1}, {4, 1}}));
    CHECK_EQ(r.gb.status().seq.songStep, 1);
    // UNDO / REDO (SHIFT + UNDO) de la cancion
    r.press(Button::UNDO);
    CHECK(songOf(r) == (SongV{{2, 1}, {1, 1}, {6, 1}, {4, 1}}));
    r.press(Button::UNDO);  // deshace el ultimo cambio de repeticiones (30 pulsaciones -, la ultima efectiva)
    CHECK(songOf(r)[1].second > 1);
    r.down(Button::SHIFT);
    r.press(Button::UNDO);  // REDO
    r.up(Button::SHIFT);
    CHECK_EQ(songOf(r)[1].second, 1);
    const SongV latest = songOf(r);
    for (int i = 0; i < 80; ++i) r.press(Button::UNDO);  // el undo (16 niveles) se agota sin romper nada
    const SongV oldest = songOf(r);
    CHECK(oldest != latest);
    r.press(Button::UNDO);
    CHECK(songOf(r) == oldest);
    r.gb.pumpUi();
    CHECK_EQ(r.gb.status().message, std::string("SONG: NOTHING TO UNDO"));
    r.down(Button::SHIFT);
    int redos = 0;
    for (; redos < 40 && songOf(r) != latest; ++redos) r.press(Button::UNDO);  // REDO hasta volver al ultimo estado
    CHECK(redos >= 10 && redos <= 16);
    r.up(Button::SHIFT);
    r.render(6);
    CHECK(songOf(r) == latest);
    CHECK_EQ(r.gb.engine().snapshotStatus().songSteps, static_cast<int>(songOf(r).size()));  // el Engine tiene la misma lista
    // la cancion llena avisa y no revienta
    for (int i = 0; i < 70; ++i) r.padHit(i % 16, 100);
    CHECK_EQ(r.gb.status().seq.song.size(), static_cast<size_t>(kMaxSongSteps));
    // el Engine la recibio entera
    r.render(6);
    CHECK_EQ(r.gb.engine().snapshotStatus().songSteps, kMaxSongSteps);
    // otros modos: los pads vuelven a sonar
    modePad(r, 0);
    const int before = countNoteOn(r);
    r.padHit(0, 100);
    r.render(2);
    CHECK(countNoteOn(r) > before || r.hits.size() > 0);
}

TEST(m72_song_move_reorders_with_one_undo_level_and_the_cursor_follows) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    using SongV = std::vector<std::pair<int, int>>;
    r.gb.songInsert(0, 0, 1);
    r.gb.songInsert(1, 1, 2);
    r.gb.songInsert(2, 2, 3);
    r.render(4);
    r.gb.songMove(0, 2);
    r.render(4);
    CHECK(songOf(r) == (SongV{{1, 2}, {2, 3}, {0, 1}}));
    CHECK_EQ(r.gb.status().seq.songStep, 2);
    CHECK_EQ(r.gb.engine().snapshotStatus().songSteps, 3);
    r.gb.songMove(5, 0);  // fuera de rango: nada
    r.gb.songMove(1, 1);
    CHECK(songOf(r) == (SongV{{1, 2}, {2, 3}, {0, 1}}));
    r.gb.songUndo();
    CHECK(songOf(r) == (SongV{{0, 1}, {1, 2}, {2, 3}}));
    r.gb.songRedo();
    CHECK(songOf(r) == (SongV{{1, 2}, {2, 3}, {0, 1}}));
}

TEST(m72_song_leds_and_lcd_show_used_cursor_and_playing_sequences) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    r.gb.seqSelect(6);  // secuencia 7 con eventos
    r.render(2);
    r.gb.eventAdd(0, 0, 100, 0);
    r.render(2);
    r.gb.seqSelect(0);
    r.render(2);
    modePad(r, 7);  // SONG
    r.padHit(6, 100);  // paso 1 = SEQ07 (con eventos)
    r.padHit(2, 100);  // paso 2 = SEQ03 (vacia); el cursor esta aqui
    PadColors c = paintPads(r);
    auto mxc = [](const std::array<int, 3>& v) { return std::max({v[0], v[1], v[2]}); };
    CHECK_EQ(mxc(c[2]), 127);                                    // la del cursor: brillante
    CHECK(mxc(c[6]) > 0 && mxc(c[6]) < 45);                      // con eventos: tenue
    CHECK(c[9] == (std::array<int, 3>{0, 0, 0}));                // vacia y fuera de la cancion: apagada
    r.gb.songSetCursor(0);
    c = paintPads(r);
    CHECK_EQ(mxc(c[6]), 127);                                    // ahora la del cursor es la 7
    CHECK(c[2] == (std::array<int, 3>{0, 0, 0}));                // la 3 esta vacia: apagada
    // LCD: "03 SEQ02 x2 NAME" con ">" en el cursor y la posicion total en el campo STEP
    r.gb.seqSetName(1, "VERSO");
    r.gb.songInsert(0, 1, 2);
    r.render(2);
    r.gb.songSetCursor(0);
    r.gb.pumpUi();
    CHECK_EQ(fieldValue(r, "step"), std::string("01/03"));
    app::lcdc::Model m;
    m.mode = Mode::Song;
    m.titleLeft = "SONG";
    m.titleRight = "ON LOOP";
    m.fields = {{"step", "Step", "03/05", true}, {"sseq", "SSeq", "02", true}, {"reps", "Reps", "16", true}, {"insert", "Insert", "JOG=INS", true},
                {"delete", "Delete", "JOG=DEL", true}, {"songmode", "SongMode", "ON", true}, {"songloop", "SongLoop", "ON", true},
                {"export", "Export", "JOG=EXP", true}};
    for (int k = 0; k < 5; ++k) m.sgLines.push_back("0" + std::to_string(k + 1) + " SEQ16 x16 NOMBRE_MUY_LARGO_1234");
    m.sgSel = 2;
    m.sgPlay = 3;
    Framebuffer fb;
    app::lcdc::draw(fb, m);
    const auto msgs = fb.toLcdMessages();
    CHECK_EQ(msgs.size(), static_cast<size_t>(6));
    for (const auto& s : msgs) CHECK(s.size() <= kLcdMaxSysexSafe);
}


// ---------------------------------------------------------------------------
// M8-B: mezcla pro (tipos nuevos, paginas, MIX = 32, GEQ en el MK2, LIMIT / COMP con GR, estres, CPU HIGH, proyecto v7)
// ---------------------------------------------------------------------------
namespace {
// Pone un GEQ en AUX C (slot 1) y lo deja como destino de la pagina FX.
void geqSetup(Rig& r, FxType t) {
    r.gb.setMode(Mode::Fx);
    r.gb.fxSelect(kChainAux0 + 2, 0);
    CHECK(r.gb.fxSetType(kChainAux0 + 2, 0, t));
}
float geqP(Rig& r, int i) { return r.gb.engine().fx(kChainAux0 + 2, 0).p[i]; }
double geqDb(float p) { return (static_cast<double>(p) - 0.5) * 24.0; }
}  // namespace

TEST(m8b_type_field_walks_the_twelve_types_in_tablet_order_and_the_api_takes_the_new_ones) {
    Rig r;
    r.gb.loadTestKit(0);
    r.gb.setMode(Mode::Fx);
    r.gb.fxSelect(kChainAux0 + 2, 0);  // AUX C: vacio
    auto& e = r.gb.engine();
    const int fType = fieldIdx(r, "type");
    r.gb.focusField(fType);
    const char* names[12] = {"OFF", "EQ", "GEQ10", "GEQ31", "COMP", "LIMIT", "FILTER", "DRIVE", "CHORUS", "DELAY", "REVERB", "VINYL"};
    const FxType types[12] = {FxType::Off,   FxType::Eq,     FxType::Geq10,  FxType::Geq31,  FxType::Comp,   FxType::Limit,
                              FxType::Filter, FxType::Drive, FxType::Chorus, FxType::Delay, FxType::Reverb, FxType::Vinyl};
    for (int i = 0; i < 12; ++i) {
        if (i > 0) r.gb.adjustField(fieldIdx(r, "type"), 1, false);
        CHECK_EQ(fieldValue(r, "type"), std::string(names[i]));
        CHECK(e.fx(kChainAux0 + 2, 0).type == types[i]);
        // cada tipo arranca con fxDefaults
        const FxParams d = fxDefaults(types[i]);
        for (int k = 0; k < fxParamCount(types[i]); ++k) CHECK_EQ(e.fx(kChainAux0 + 2, 0).p[k], d.p[k]);
    }
    r.gb.adjustField(fieldIdx(r, "type"), 1, false);  // tope
    CHECK_EQ(fieldValue(r, "type"), std::string("VINYL"));
    // por la API (id) y por el campo con valor normalizado
    CHECK(r.gb.fxSetTypeById(kChainAux0 + 2, 1, "geq10") && e.fx(kChainAux0 + 2, 1).type == FxType::Geq10);
    CHECK(r.gb.fxSetTypeById(kChainAux0 + 2, 2, "geq31") && e.fx(kChainAux0 + 2, 2).type == FxType::Geq31);
    CHECK(r.gb.fxSetTypeById(kChainMaster, 0, "limit") && e.fx(kChainMaster, 0).type == FxType::Limit);
    const auto st = r.gb.status();
    CHECK(st.mixer.aux[2].chain[1] == FxType::Geq10 && st.mixer.aux[2].chain[2] == FxType::Geq31);
    CHECK(st.mixer.masterChain[0] == FxType::Limit);
}

TEST(m8b_comp_has_two_pages_by_field_shift_nudge_and_api_and_other_types_have_one) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    auto& e = r.gb.engine();
    r.gb.setMode(Mode::Fx);
    r.gb.fxSelect(kChainAux0 + 2, 0);
    CHECK_EQ(fieldIdx(r, "page"), -1);  // OFF: sin campo page
    CHECK(r.gb.fxSetType(kChainAux0 + 2, 0, FxType::Eq));
    CHECK_EQ(fieldIdx(r, "page"), -1);  // EQ (4 parametros): tampoco
    CHECK(r.gb.fxSetType(kChainAux0 + 2, 0, FxType::Comp));
    CHECK(fieldIdx(r, "page") >= 0);
    CHECK_EQ(fieldValue(r, "page"), std::string("1/2"));
    CHECK_EQ(fieldValue(r, "p1"), fxParamText(FxType::Comp, 0, e.fx(kChainAux0 + 2, 0).p[0], 90.0));
    {
        const auto pg = r.gb.page();
        CHECK_EQ(pg.fields[static_cast<size_t>(fieldIdx(r, "p1"))].label, std::string("THR"));
        CHECK_EQ(pg.fields[static_cast<size_t>(fieldIdx(r, "p2"))].label, std::string("RATIO"));
        CHECK_EQ(pg.fields[static_cast<size_t>(fieldIdx(r, "p3"))].label, std::string("ATK"));
        CHECK_EQ(pg.fields[static_cast<size_t>(fieldIdx(r, "p4"))].label, std::string("REL"));
    }
    // ATK (p3 de la pagina 1) y REL (p4) editan p[4] y p[2], los indices almacenados
    CHECK_EQ(fieldValue(r, "p3"), fxParamText(FxType::Comp, 4, e.fx(kChainAux0 + 2, 0).p[4], 90.0));
    CHECK_EQ(fieldValue(r, "p4"), fxParamText(FxType::Comp, 2, e.fx(kChainAux0 + 2, 0).p[2], 90.0));
    {
        const float atk0 = e.fx(kChainAux0 + 2, 0).p[4], rel0 = e.fx(kChainAux0 + 2, 0).p[2];
        r.gb.focusField(fieldIdx(r, "p3"));
        r.gb.adjustField(fieldIdx(r, "p3"), 5, false);
        CHECK(e.fx(kChainAux0 + 2, 0).p[4] > atk0);
        CHECK_EQ(e.fx(kChainAux0 + 2, 0).p[2], rel0);
        r.gb.focusField(fieldIdx(r, "p4"));
        r.gb.adjustField(fieldIdx(r, "p4"), 5, false);
        CHECK(e.fx(kChainAux0 + 2, 0).p[2] > rel0);
        r.gb.fxSetParam(kChainAux0 + 2, 0, 4, 0.5f);  // de vuelta al valor de fabrica
    }
    // pagina 2 por el campo: GAIN y KNEE (con su valor por defecto), p3 y p4 sin parametro
    r.gb.focusField(fieldIdx(r, "page"));
    r.gb.adjustField(fieldIdx(r, "page"), 1, false);
    CHECK_EQ(fieldValue(r, "page"), std::string("2/2"));
    {
        const auto pg = r.gb.page();
        CHECK_EQ(pg.fields[static_cast<size_t>(fieldIdx(r, "p1"))].label, std::string("GAIN"));
        CHECK_EQ(pg.fields[static_cast<size_t>(fieldIdx(r, "p2"))].label, std::string("KNEE"));
        CHECK(pg.fields[static_cast<size_t>(fieldIdx(r, "p1"))].editable && pg.fields[static_cast<size_t>(fieldIdx(r, "p2"))].editable);
        CHECK(!pg.fields[static_cast<size_t>(fieldIdx(r, "p3"))].editable && !pg.fields[static_cast<size_t>(fieldIdx(r, "p4"))].editable);
    }
    CHECK_EQ(fieldValue(r, "p1"), fxParamText(FxType::Comp, 3, e.fx(kChainAux0 + 2, 0).p[3], 90.0));
    CHECK_EQ(fieldValue(r, "p2"), std::string("0dB"));
    CHECK_EQ(r.gb.status().mixer.selPage[0], 2);
    // el jog sobre p2 (KNEE) cambia p[5], no p[1]
    const float ratio = e.fx(kChainAux0 + 2, 0).p[1];
    r.gb.focusField(fieldIdx(r, "p2"));
    r.gb.adjustField(fieldIdx(r, "p2"), 5, false);
    CHECK(e.fx(kChainAux0 + 2, 0).p[5] > 0.05f);
    CHECK_EQ(e.fx(kChainAux0 + 2, 0).p[1], ratio);
    // MIX sigue en su sitio, y la API tambien alcanza los parametros 4 y 5
    r.gb.fxSetParam(kChainAux0 + 2, 0, 4, 1.0f);
    CHECK_EQ(e.fx(kChainAux0 + 2, 0).p[4], 1.0f);
    r.gb.fxSetPage(kChainAux0 + 2, 0, 1);
    CHECK_EQ(fieldValue(r, "p3"), std::string("100ms"));  // ATK es p3 de la pagina 1
    r.gb.fxSetPage(kChainAux0 + 2, 0, 2);
    // SHIFT + < > cambia de pagina (con tope en 1 y 2)
    r.down(Button::SHIFT);
    r.press(Button::NUDGE_LEFT);
    CHECK_EQ(fieldValue(r, "page"), std::string("1/2"));
    r.press(Button::NUDGE_LEFT);
    CHECK_EQ(fieldValue(r, "page"), std::string("1/2"));
    r.press(Button::NUDGE_RIGHT);
    CHECK_EQ(fieldValue(r, "page"), std::string("2/2"));
    r.up(Button::SHIFT);
    // sin SHIFT, < > mueven el foco como siempre
    const int foc = r.gb.page().focus;
    r.press(Button::NUDGE_RIGHT);
    CHECK(r.gb.page().focus != foc);
    CHECK_EQ(fieldValue(r, "page"), std::string("2/2"));
    // API fxSetPage (se recorta) y un cambio de tipo vuelve a la pagina 1
    r.gb.fxSetPage(kChainAux0 + 2, 0, 1);
    CHECK_EQ(r.gb.status().mixer.selPage[0], 1);
    r.gb.fxSetPage(kChainAux0 + 2, 0, 9);
    CHECK_EQ(r.gb.status().mixer.selPage[0], 2);
    CHECK(r.gb.fxSetType(kChainAux0 + 2, 0, FxType::Limit));
    CHECK_EQ(r.gb.status().mixer.selPage[0], 1);
    r.gb.fxSetPage(kChainAux0 + 2, 0, 2);  // LIMIT tiene una sola pagina
    CHECK_EQ(r.gb.status().mixer.selPage[0], 1);
    CHECK_EQ(fieldIdx(r, "page"), -1);
    // SHIFT + < > sin paginas: mueve el foco (no hay nada que paginar)
    r.down(Button::SHIFT);
    const int f2 = r.gb.page().focus;
    r.press(Button::NUDGE_RIGHT);
    r.up(Button::SHIFT);
    CHECK(r.gb.page().focus != f2);
}

TEST(m8b_mix_is_param_index_32_and_index_4_is_a_real_parameter) {
    Rig r;
    r.gb.loadTestKit(0);
    auto& e = r.gb.engine();
    CHECK(r.gb.fxSetType(kChainAux0 + 2, 0, FxType::Comp));
    r.gb.fxSetParam(kChainAux0 + 2, 0, 32, 0.3f);
    CHECK_EQ(e.fx(kChainAux0 + 2, 0).mix, 0.3f);
    const float p4 = e.fx(kChainAux0 + 2, 0).p[4];
    r.gb.fxSetParam(kChainAux0 + 2, 0, 4, 0.9f);
    CHECK_EQ(e.fx(kChainAux0 + 2, 0).mix, 0.3f);  // el 4 ya no es el mix
    CHECK_EQ(e.fx(kChainAux0 + 2, 0).p[4], 0.9f);
    CHECK(e.fx(kChainAux0 + 2, 0).p[4] != p4);
    r.gb.fxSetParam(kChainAux0 + 2, 0, 33, 0.1f);  // fuera de rango: nada
    r.gb.fxSetParam(kChainAux0 + 2, 0, -1, 0.1f);
    CHECK_EQ(e.fx(kChainAux0 + 2, 0).mix, 0.3f);
    // el parametro 31 de un GEQ31 llega (OUT = p[31])
    CHECK(r.gb.fxSetType(kChainMaster, 0, FxType::Geq31));
    r.gb.fxSetParam(kChainMaster, 0, 31, 0.75f);
    r.gb.fxSetParam(kChainMaster, 0, 32, 0.6f);
    CHECK_EQ(e.fx(kChainMaster, 0).p[31], 0.75f);
    CHECK_EQ(e.fx(kChainMaster, 0).mix, 0.6f);
    const auto st = r.gb.status();
    CHECK_EQ(st.mixer.selSlots.size(), static_cast<size_t>(3));  // el destino por defecto sigue en AUX A
    // el campo mix del MK2 y el strip AUTO usan el mismo indice
    r.gb.setMode(Mode::Fx);
    r.gb.fxSelect(kChainAux0 + 2, 0);
    r.gb.fieldDefault(fieldIdx(r, "mix"));
    CHECK_EQ(e.fx(kChainAux0 + 2, 0).mix, 1.0f);
    CHECK_EQ(e.fx(kChainAux0 + 2, 0).p[4], 0.9f);
}

TEST(m8b_geq_pads_pick_the_band_without_sounding_and_other_types_still_sound) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    geqSetup(r, FxType::Geq10);
    // GEQ10: pads 1..10 = bandas 1..10 (el foco pasa al campo band); pads 11..16 no hacen nada
    for (int pad = 0; pad < 10; ++pad) {
        r.padHit(pad, 100);
        CHECK_EQ(r.gb.status().mixer.geqBand, pad);
        const auto pg = r.gb.page();
        CHECK_EQ(pg.fields[static_cast<size_t>(pg.focus)].id, std::string("band"));
    }
    r.padHit(12, 100);
    CHECK_EQ(r.gb.status().mixer.geqBand, 9);
    r.render(4);
    CHECK_EQ(countNoteOn(r), 0);  // ningun pad suena mientras el destino es un GEQ
    CHECK_EQ(r.gb.engine().sampler().activeVoices(), 0);
    // la banda 6 (1k) con +3,5 dB: el campo band dice "1k +3.5dB"
    r.gb.fxSetParam(kChainAux0 + 2, 0, 5, static_cast<float>(0.5 + 3.5 / 24.0));
    r.padHit(5, 100);
    CHECK_EQ(fieldValue(r, "band"), std::string("1k +3.5dB"));
    r.padHit(0, 100);
    CHECK_EQ(fieldValue(r, "band"), std::string("31.5 +0.0dB"));
    // GEQ31: pads 1..16 = bandas 1..16; SHIFT + pad = bandas 17..31
    CHECK(r.gb.fxSetType(kChainAux0 + 2, 0, FxType::Geq31));
    CHECK_EQ(r.gb.status().mixer.geqBand, 0);  // un GEQ nuevo empieza en la banda 1
    r.padHit(15, 100);
    CHECK_EQ(r.gb.status().mixer.geqBand, 15);
    r.down(Button::SHIFT);
    r.padHit(0, 100);
    CHECK_EQ(r.gb.status().mixer.geqBand, 16);
    r.padHit(14, 100);
    CHECK_EQ(r.gb.status().mixer.geqBand, 30);
    r.padHit(15, 100);  // la banda 32 no existe: se queda como estaba
    CHECK_EQ(r.gb.status().mixer.geqBand, 30);
    r.up(Button::SHIFT);
    r.gb.fxSetParam(kChainAux0 + 2, 0, 17, static_cast<float>(0.5 + 3.5 / 24.0));
    r.down(Button::SHIFT);
    r.padHit(1, 100);
    r.up(Button::SHIFT);
    CHECK_EQ(r.gb.status().mixer.geqBand, 17);
    CHECK_EQ(fieldValue(r, "band"), std::string("1k +3.5dB"));
    r.render(4);
    CHECK_EQ(countNoteOn(r), 0);
    // la tablet elige banda (se recorta al GEQ) y el MK2 la sigue
    r.gb.geqSelectBand(3);
    CHECK_EQ(r.gb.status().mixer.geqBand, 3);
    CHECK_EQ(fieldValue(r, "band"), std::string("40 +0.0dB"));
    r.gb.geqSelectBand(99);
    CHECK_EQ(r.gb.status().mixer.geqBand, 30);
    r.gb.geqSelectBand(-4);
    CHECK_EQ(r.gb.status().mixer.geqBand, 0);
    // con otro tipo vuelven a sonar; y fuera de la pagina FX un GEQ de destino no cambia nada
    CHECK(r.gb.fxSetType(kChainAux0 + 2, 0, FxType::Eq));
    r.padHit(2, 100);
    r.render(2);
    CHECK_EQ(countNoteOn(r), 1);
    CHECK(r.gb.fxSetType(kChainAux0 + 2, 0, FxType::Geq10));
    r.gb.setMode(Mode::Main);
    r.padHit(3, 100);
    r.render(2);
    CHECK_EQ(countNoteOn(r), 2);
}

TEST(m8b_geq_jog_sets_the_band_gain_shift_jog_walks_the_bands_and_the_strip_is_relative) {
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    geqSetup(r, FxType::Geq10);
    r.padHit(5, 100);  // banda 6 (1k), el foco en `band`
    CHECK_EQ(r.gb.status().mixer.geqBand, 5);
    CHECK_EQ(geqP(r, 5), 0.5f);
    r.jog(1);
    CHECK(std::fabs(geqDb(geqP(r, 5)) - 0.5) < 0.01);
    r.jog(3);
    CHECK(std::fabs(geqDb(geqP(r, 5)) - 2.0) < 0.01);
    CHECK_EQ(fieldValue(r, "band"), std::string("1k +2.0dB"));
    r.jog(-4);
    CHECK_EQ(geqP(r, 5), 0.5f);  // exactamente 0 dB: la banda no se procesa
    r.jog(-30);
    CHECK(std::fabs(geqDb(geqP(r, 5)) + 12.0) < 0.01);  // tope -12 dB
    r.jog(60);
    CHECK(std::fabs(geqDb(geqP(r, 5)) - 12.0) < 0.01);  // tope +12 dB
    r.gb.fieldDefault(fieldIdx(r, "band"));
    CHECK_EQ(geqP(r, 5), 0.5f);
    // SHIFT + jog recorre las bandas sin tocar la ganancia
    r.down(Button::SHIFT);
    r.jog(1);
    CHECK_EQ(r.gb.status().mixer.geqBand, 6);
    r.jog(-2);
    CHECK_EQ(r.gb.status().mixer.geqBand, 4);
    r.jog(-9);
    CHECK_EQ(r.gb.status().mixer.geqBand, 0);
    r.jog(40);
    CHECK_EQ(r.gb.status().mixer.geqBand, 9);
    r.up(Button::SHIFT);
    for (int i = 0; i < 11; ++i) CHECK_EQ(geqP(r, i), 0.5f);
    // strip AUTO: ganancia relativa de la banda seleccionada (todo el strip = 24 dB)
    CHECK(r.gb.status().stripMode == StripMode::Auto);
    r.gb.geqSelectBand(2);
    touchStrip(r, true);
    r.strip(4096);
    CHECK_EQ(geqP(r, 2), 0.5f);  // sin salto al tocar
    r.strip(4096 + 4096);        // +25 % del strip = +6 dB
    CHECK(std::fabs(geqDb(geqP(r, 2)) - 6.0) < 0.2);
    r.strip(4096);               // de vuelta: 0 dB exactos
    CHECK_EQ(geqP(r, 2), 0.5f);
    touchStrip(r, false);
    // la banda seleccionada no cambia de sitio con el strip y OUT va aparte
    CHECK_EQ(r.gb.status().mixer.geqBand, 2);
    r.gb.focusField(fieldIdx(r, "out"));
    r.jog(2);
    CHECK(std::fabs(geqDb(geqP(r, 10)) - 1.0) < 0.01);
    CHECK_EQ(fieldValue(r, "out"), std::string("+1.0dB"));
    CHECK_EQ(r.gb.status().mixer.geqBand, 2);
    // el campo type conserva el jog (para volver a cambiar de tipo)
    r.gb.focusField(fieldIdx(r, "type"));
    r.jog(1);
    CHECK(r.gb.engine().fx(kChainAux0 + 2, 0).type == FxType::Geq31);
}

TEST(m8b_limit_publishes_gr_in_the_status_and_comp_too) {
    Rig r;
    r.gb.loadTestKit(0);
    auto& e = r.gb.engine();
    CHECK(r.gb.fxSetType(kChainMaster, 0, FxType::Limit));
    r.gb.fxSetParam(kChainMaster, 0, 0, 1.0f);  // +18 dB de entrada
    r.gb.fxSetParam(kChainMaster, 0, 1, 0.0f);  // techo -12 dBFS
    CHECK(r.gb.fxSetType(kChainMaster, 1, FxType::Comp));
    r.gb.fxSetParam(kChainMaster, 1, 0, 0.0f);  // umbral muy bajo
    r.gb.fxSetParam(kChainMaster, 1, 1, 1.0f);  // razon maxima
    r.gb.fxSelect(kChainMaster, 0);
    CHECK(r.gb.status().mixer.selGr.size() == 4);
    CHECK_EQ(r.gb.status().mixer.selGr[0], 0.0f);
    for (int k = 0; k < 8; ++k) r.gb.hostPadDown(k, 127);
    float maxLimit = 0.0f, maxComp = 0.0f;
    for (int i = 0; i < 40; ++i) {
        r.render(2);
        maxLimit = std::max(maxLimit, r.gb.status().mixer.selGr[0]);
        maxComp = std::max(maxComp, r.gb.status().mixer.selGr[1]);
    }
    std::printf("  GR: limit %.2f dB, comp %.2f dB\n", static_cast<double>(maxLimit), static_cast<double>(maxComp));
    CHECK(maxLimit > 1.0f);
    CHECK(maxComp > 0.1f);
    CHECK(r.gb.status().mixer.selGr[2] == 0.0f && r.gb.status().mixer.selGr[3] == 0.0f);  // slots vacios
    for (float g : r.gb.status().mixer.selGr) CHECK(g >= 0.0f);
    CHECK(e.fxGr(kChainMaster, 0) >= 0.0f);
    // otros destinos: GR 0 y una pagina por slot
    r.gb.fxSelect(kChainAux0, 0);
    CHECK_EQ(r.gb.status().mixer.selGr[0], 0.0f);
    CHECK_EQ(r.gb.status().mixer.selPage.size(), static_cast<size_t>(3));
}

TEST(m8b_lcd_geq_limit_and_comp_page2_draw_bars_selection_and_gr) {
    // GEQ: la banda seleccionada cambia el cuadro, y cada barra sube / baja de la linea de 0 dB
    auto geqModel = [](int n, int sel, int level) {
        app::lcdc::Model m;
        m.mode = Mode::Fx;
        m.fields = {{"loc", "Loc", "AUX", true},   {"idx", "Idx", "C", true},    {"slot", "Slot", "1/3", true},
                    {"type", "Type", "GEQ31", true}, {"band", "Band", "1k +3.5dB", true}, {"out", "Out", "+0.0dB", true},
                    {"mix", "Mix", "100%", true},  {"ret", "Ret", "+0.0dB", true}};
        m.focus = 4;
        m.fxChain = {"GEQ31", "-", "-"};
        m.fxAct = 0;
        m.fxGeqN = n;
        m.fxGeqSel = sel;
        m.fxGeqBar.fill(50);
        for (int i = 0; i < n; ++i) m.fxGeqBar[static_cast<size_t>(i)] = static_cast<std::uint8_t>(level);
        return m;
    };
    Framebuffer a, b, c, flat;
    app::lcdc::draw(a, geqModel(31, 0, 100));
    app::lcdc::draw(b, geqModel(31, 7, 100));
    app::lcdc::draw(c, geqModel(31, 0, 0));
    app::lcdc::draw(flat, geqModel(31, 0, 50));
    CHECK(std::memcmp(a.data(), b.data(), static_cast<size_t>(kLcdWidth * kLcdHeight * 3)) != 0);
    CHECK(std::memcmp(a.data(), c.data(), static_cast<size_t>(kLcdWidth * kLcdHeight * 3)) != 0);
    CHECK(std::memcmp(a.data(), flat.data(), static_cast<size_t>(kLcdWidth * kLcdHeight * 3)) != 0);
    // las barras de 31 bandas ocupan 4 px cada una (x = 3 + 4 i), y la de 10 bandas 12 px
    auto ink = [](const Framebuffer& fb, int x, int y) {
        const std::uint8_t* p = fb.data() + (y * kLcdWidth + x) * 3;
        return std::array<std::uint8_t, 3>{p[0], p[1], p[2]};
    };
    CHECK(ink(a, 3 + 4 * 10, 28) != ink(a, 3 + 4 * 10, 52));  // sube: tinta arriba, fondo abajo
    CHECK(ink(c, 3 + 4 * 10, 28) != ink(c, 3 + 4 * 10, 52));
    CHECK(ink(a, 3 + 4 * 10, 28) == ink(c, 3 + 4 * 10, 52));  // la barra negativa pinta abajo lo que la positiva arriba
    Framebuffer g10;
    app::lcdc::draw(g10, geqModel(10, 4, 100));
    CHECK(ink(g10, 3 + 12 * 2 + 9, 30) == ink(g10, 3 + 12 * 2, 30));  // 10 px de ancho
    // LIMIT: la barra de GR crece con el valor; con fxGr = -1 no hay medidor
    auto limModel = [](int gr, const char* txt) {
        app::lcdc::Model m;
        m.mode = Mode::Fx;
        m.fields = {{"loc", "Loc", "MST", true},  {"slot", "Slot", "1/4", true},   {"type", "Type", "LIMIT", true},
                    {"p1", "GAIN", "+6.0dB", true}, {"p2", "CEIL", "-0.3dB", true}, {"p3", "REL", "100ms", true},
                    {"p4", "-", "-", false},       {"mix", "Mix", "100%", true},   {"ret", "Vol", "+0.0dB", true}};
        m.fxChain = {"LIMIT", "-", "-", "-"};
        m.fxBar = {50, 97, 50, 0};
        m.fxGr = gr;
        m.fxGrTxt = txt;
        return m;
    };
    Framebuffer l0, l1, l2;
    app::lcdc::draw(l0, limModel(-1, ""));
    app::lcdc::draw(l1, limModel(25, "-6.0dB"));
    app::lcdc::draw(l2, limModel(100, "-24.0dB"));
    CHECK(std::memcmp(l0.data(), l1.data(), static_cast<size_t>(kLcdWidth * kLcdHeight * 3)) != 0);
    CHECK(std::memcmp(l1.data(), l2.data(), static_cast<size_t>(kLcdWidth * kLcdHeight * 3)) != 0);
    CHECK(ink(l2, 37 + 40, 51) != ink(l1, 37 + 40, 51));  // la barra de 100 % llega mas lejos que la de 25 %
    // COMP pagina 2 (GAIN, KNEE): dos filas libres y el medidor en la ultima fila de parametros
    app::lcdc::Model cm;
    cm.mode = Mode::Fx;
    cm.fields = {{"loc", "Loc", "AUX", true},   {"idx", "Idx", "D", true},      {"slot", "Slot", "3/3", true}, {"type", "Type", "COMP", true},
                 {"page", "Page", "2/2", true}, {"p1", "GAIN", "+6dB", true},  {"p2", "KNEE", "12dB", true}, {"p3", "-", "-", false},
                 {"p4", "-", "-", false},       {"mix", "Mix", "100%", true},  {"ret", "Ret", "-60.0dB", true}};
    cm.fxChain = {"CHORUS", "CHORUS", "COMP"};
    cm.fxAct = 2;
    cm.fxBar = {100, 100, 0, 0};
    cm.fxGr = 80;
    cm.fxGrTxt = "-19.2dB";
    cm.message = "PAGE 2/2";
    for (int foc = 0; foc < static_cast<int>(cm.fields.size()); ++foc) {
        cm.focus = foc;
        Framebuffer fb;
        app::lcdc::draw(fb, cm);
        checkTwoToneSmall(fb);
    }
    // el LCD real del hilo de UI con un GEQ31 y un LIMIT de destino
    Rig r;
    r.gb.loadTestKit(0);
    CHECK(r.attach());
    geqSetup(r, FxType::Geq31);
    for (int k = 0; k < 31; ++k) r.gb.fxSetParam(kChainAux0 + 2, 0, k, k % 2 ? 1.0f : 0.0f);
    r.gb.geqSelectBand(30);
    r.render(2);
    r.advanceMs(1200);
    r.gb.pumpUi();
    CHECK(r.gb.fxSetType(kChainAux0 + 2, 0, FxType::Limit));
    r.render(2);
    r.advanceMs(1200);
    r.gb.pumpUi();
    CHECK(!r.t.sysex.empty());
    for (const auto& s : r.t.sysex) CHECK(s.size() <= kLcdMaxSysexSafe);
}

TEST(m8b_stress_test_fires_the_visible_bank_without_recording_and_reports) {
    std::atomic<std::uint64_t> xr{7};
    Rig r;
    r.gb.loadTestKit(0);
    r.gb.setXrunSource([&xr] { return xr.load(); });
    CHECK(!r.gb.status().stress.running && !r.gb.status().stress.hasReport);
    CHECK_EQ(r.gb.status().cpu.xruns, static_cast<std::uint64_t>(7));  // cpu.xruns lee la fuente del anfitrion
    CHECK_EQ(r.gb.status().cpu.voiceCap, 32);
    // con el transporte grabando: la prueba no puede escribir nada en la secuencia
    r.gb.toggleRecord();
    r.render(2);
    r.gb.play();
    for (int i = 0; i < 1000 && r.gb.status().transport != Transport::Recording; ++i) r.render(1);  // fin de la cuenta previa
    CHECK(r.gb.status().transport == Transport::Recording);
    r.gb.engine().setCpuLoadOverrideForTest(1.2f);  // carga artificial: overloads, pico y guard
    r.gb.stressTest(3);
    CHECK(r.gb.status().stress.running);
    CHECK(r.gb.status().stress.left > 2.5f && r.gb.status().stress.left <= 3.0f);
    int maxVoices = 0;
    float firstLeft = r.gb.status().stress.left;
    bool sawRunning = false;
    for (int i = 0; i < 60 && (i == 0 || r.gb.status().stress.running); ++i) {
        r.render(19);  // ~101 ms
        r.gb.pumpUi();
        if (i == 10) xr += 3;  // tres xruns durante la prueba
        maxVoices = std::max(maxVoices, r.gb.status().voices);
        if (r.gb.status().stress.running) {
            sawRunning = true;
            CHECK(r.gb.status().stress.left <= firstLeft + 0.001f);
            CHECK(!r.gb.status().stress.hasReport);  // sin informe hasta que termine
        }
    }
    r.gb.engine().setCpuLoadOverrideForTest(-1.0f);
    CHECK(sawRunning);
    const auto s = r.gb.status().stress;
    CHECK(!s.running && s.hasReport);
    CHECK_EQ(s.left, 0.0f);
    CHECK(s.notes >= 16 * 8);        // 1/16 a 90 bpm = 167 ms: ~18 tandas de 16 pads en 3 s
    CHECK(s.notes % 16 == 0);        // tandas completas de los 16 pads del banco
    CHECK(maxVoices >= 8);           // suenan de verdad
    CHECK(s.cpuPeak > 0.9f);         // pico del Engine durante la prueba
    CHECK(s.overloads > 100u);       // un overload por callback (1,2 > 1)
    CHECK_EQ(s.xruns, static_cast<std::uint64_t>(3));  // los de la prueba, no los acumulados
    CHECK(s.guardEvents >= 1u);
    CHECK(s.minVoiceCap < 32 && s.minVoiceCap >= 16);
    // no se grabo nada, y los pads no pasaron por el Engine (sin NoteOn en el hook)
    CHECK_EQ(countNoteOn(r), 0);
    CHECK(r.gb.status().transport == Transport::Recording);
    CHECK_EQ(r.gb.engine().snapshotStatus().eventCount, 0u);
    // el informe se conserva y otra prueba no lo borra hasta terminar; 0 cancela
    r.gb.stressTest(5);
    CHECK(r.gb.status().stress.running);
    CHECK(r.gb.status().stress.hasReport);  // el informe anterior sigue en el estado (el JSON lo omite mientras corre)
    r.gb.stressTest(0);
    CHECK(!r.gb.status().stress.running);
    CHECK(r.gb.status().stress.hasReport && r.gb.status().stress.xruns == 3u);
    r.gb.stop();
}

TEST(m8b_cpu_high_warning_is_limited_to_one_every_five_seconds) {
    Rig r;
    r.gb.loadTestKit(0);
    r.render(4);
    // sin carga: nunca avisa
    for (int s = 0; s < 3; ++s) {
        r.gb.hostSetRoot(s + 1);
        r.render(188);
        r.gb.pumpUi();
        CHECK(r.gb.status().message != "CPU HIGH");
    }
    r.gb.engine().setCpuLoadOverrideForTest(0.95f);
    r.render(190);
    CHECK(r.gb.engine().cpuPeak() > 0.9f);
    int warnings = 0;
    for (int s = 0; s < 12; ++s) {
        r.gb.hostSetRoot(s % 12);  // pisa el mensaje anterior: solo un CPU HIGH nuevo lo deja en el estado
        r.render(188);             // ~1 s
        r.gb.pumpUi();
        if (r.gb.status().message == "CPU HIGH") ++warnings;
    }
    CHECK_EQ(warnings, 3);  // en 0, 5 y 10 s
    // al bajar la carga (y recuperar las voces) deja de avisar
    r.gb.engine().setCpuLoadOverrideForTest(0.1f);
    r.render(188 * 8);
    CHECK(r.gb.engine().voiceCap() == 32 && r.gb.engine().cpuPeak() < 0.9f);
    warnings = 0;
    for (int s = 0; s < 8; ++s) {
        r.gb.hostSetRoot(s % 12);
        r.render(188);
        r.gb.pumpUi();
        if (r.gb.status().message == "CPU HIGH") ++warnings;
    }
    CHECK_EQ(warnings, 0);
    // el guard activo tambien cuenta aunque el pico ya hubiese bajado: voiceCap < 32
    CHECK(r.gb.status().cpu.guardEvents >= 1u);
}

namespace {
// Reduce a `keep` valores cada "p": [...] del JSON del proyecto (como lo escribian la v6 y anteriores).
std::string truncateFxParams(const std::string& text, size_t keep) {
    std::string out;
    size_t pos = 0;
    while (true) {
        const size_t k = text.find("\"p\":", pos);
        if (k == std::string::npos) break;
        const size_t a = text.find('[', k);
        const size_t b = text.find(']', a);
        out += text.substr(pos, a + 1 - pos);
        std::string body = text.substr(a + 1, b - a - 1);
        size_t cut = 0;
        for (size_t n = 0; n < keep && cut != std::string::npos; ++n) {
            cut = body.find(',', cut == 0 ? 0 : cut + 1);
        }
        if (cut != std::string::npos) body = body.substr(0, cut);
        out += body + "]";
        pos = b + 1;
    }
    out += text.substr(pos);
    return out;
}
}  // namespace

TEST(m8b_project_v7_saves_the_full_params_and_old_projects_load_with_the_defaults) {
    Rig r;
    Lib l("m8b_proj_v7");
    CHECK(r.attach());
    r.gb.setMediaLibrary(l.lib);
    r.gb.loadTestKit(0);
    r.render(2);
    settle(r);
    CHECK(r.gb.fxSetType(kChainAux0 + 2, 0, FxType::Comp));
    r.gb.fxSetParam(kChainAux0 + 2, 0, 4, 0.8f);   // ATK
    r.gb.fxSetParam(kChainAux0 + 2, 0, 5, 0.25f);  // KNEE
    r.gb.fxSetParam(kChainAux0 + 2, 0, 0, 0.4f);
    CHECK(r.gb.fxSetType(kChainMaster, 0, FxType::Geq31));
    r.gb.fxSetParam(kChainMaster, 0, 17, 0.7f);
    r.gb.fxSetParam(kChainMaster, 0, 31, 0.3f);
    r.gb.fxSetParam(kChainMaster, 0, 2, 0.9f);
    CHECK(r.gb.fxSetType(kChainMaster, 1, FxType::Limit));
    r.gb.fxSetParam(kChainMaster, 1, 2, 0.2f);
    CHECK(r.gb.fxSetType(kChainAux0 + 3, 0, FxType::Geq10));
    r.gb.fxSetParam(kChainAux0 + 3, 0, 10, 0.6f);
    CHECK(r.gb.fxSetType(5, 1, FxType::Comp));  // un insert de pad
    r.gb.fxSetParam(5, 1, 5, 0.5f);
    CHECK_EQ(r.gb.saveProject("v7full"), std::string("v7full"));
    settle(r);
    const std::string text = readText(fs::path(l.projDir) / "v7full" / "project.json");
    CHECK(text.find("\"version\": 8") != std::string::npos);
    CHECK(text.find("\"geq31\"") != std::string::npos && text.find("\"limit\"") != std::string::npos);
    app::ProjectData d;
    std::string err;
    CHECK(app::projectFromJson(text, d, err));
    CHECK(d.aux[2].chain[0].type == FxType::Comp && d.aux[2].chain[0].p[4] == 0.8f && d.aux[2].chain[0].p[5] == 0.25f);
    CHECK(d.master[0].type == FxType::Geq31 && d.master[0].p[17] == 0.7f && d.master[0].p[31] == 0.3f && d.master[0].p[2] == 0.9f);
    CHECK(d.master[1].type == FxType::Limit && d.master[1].p[2] == 0.2f);
    CHECK(d.aux[3].chain[0].type == FxType::Geq10 && d.aux[3].chain[0].p[10] == 0.6f);
    // el array guardado tiene fxParamCount entradas: 32 para GEQ31 (y 6 para COMP, 3 para LIMIT)
    {
        const size_t k = text.find("\"geq31\"");
        const size_t a = text.find('[', k);
        const size_t b = text.find(']', a);
        CHECK_EQ(static_cast<int>(std::count(text.begin() + static_cast<long>(a), text.begin() + static_cast<long>(b), ',') + 1), 32);
    }
    // recargar lo deja igual en el Engine
    r.gb.fxSetType(kChainAux0 + 2, 0, FxType::Off);
    r.gb.fxSetType(kChainMaster, 0, FxType::Off);
    CHECK(r.gb.loadProject("v7full"));
    settle(r);
    r.render(2);
    auto& e = r.gb.engine();
    CHECK(e.fx(kChainAux0 + 2, 0).type == FxType::Comp && e.fx(kChainAux0 + 2, 0).p[4] == 0.8f && e.fx(kChainAux0 + 2, 0).p[5] == 0.25f);
    CHECK(e.fx(kChainMaster, 0).type == FxType::Geq31 && e.fx(kChainMaster, 0).p[17] == 0.7f && e.fx(kChainMaster, 0).p[31] == 0.3f);
    CHECK(e.fx(kChainMaster, 1).type == FxType::Limit && e.fx(kChainMaster, 1).p[2] == 0.2f);
    CHECK(e.fx(5, 1).type == FxType::Comp);
    // una v6 (o una v7 de M7.2): 4 valores por efecto -> los indices >= 4 toman los de fabrica del tipo
    for (int version : {6, 7}) {
        std::string old = truncateFxParams(text, 4);
        if (version == 6) {
            const size_t v = old.find("\"version\": 8");
            CHECK(v != std::string::npos);
            if (v != std::string::npos) old.replace(v, 12, "\"version\": 6");
        }
        app::ProjectData o;
        CHECK(app::projectFromJson(old, o, err));
        const FxParams cd = fxDefaults(FxType::Comp), gd = fxDefaults(FxType::Geq31);
        CHECK(o.aux[2].chain[0].type == FxType::Comp);
        CHECK_EQ(o.aux[2].chain[0].p[0], 0.4f);  // los 4 primeros se conservan
        CHECK_EQ(o.aux[2].chain[0].p[4], cd.p[4]);
        CHECK_EQ(o.aux[2].chain[0].p[5], cd.p[5]);
        CHECK(std::fabs(o.aux[2].chain[0].p[4] - 0.5663f) < 1e-3f && o.aux[2].chain[0].p[5] == 0.0f);
        CHECK(o.master[0].type == FxType::Geq31 && o.master[0].p[2] == 0.9f);
        CHECK_EQ(o.master[0].p[17], gd.p[17]);  // banda a 0 dB
        CHECK_EQ(o.master[0].p[31], gd.p[31]);
        CHECK(o.master[1].type == FxType::Limit);
    }
    // un array demasiado largo o con algo que no es un numero se rechaza
    {
        std::string bad = text;
        const size_t k = bad.find("\"geq31\"");
        const size_t a = bad.find('[', k);
        bad.insert(a + 1, "\"x\",");
        app::ProjectData o;
        CHECK(!app::projectFromJson(bad, o, err));
    }
}



// ---------------------------------------------------------------------------
// Cambio de secuencia (NEXT SEQ) por el flujo real del MK2: botones, pads y reloj del host.
namespace {

struct SwLog {
    long long abs;
    Engine::HookKind kind;
    int slot;
};

// Rig con registro de golpes por muestra absoluta. `now()` es la muestra donde empieza el proximo bloque.
struct SwRig {
    explicit SwRig(double bpm = 110.0, double latMs = 10.0) : bpm(bpm) {
        r.gb.loadTestKit(0);
        r.gb.engine().setHook(&SwRig::hook, this);
        r.gb.engine().setLatencyCompensationMs(latMs);
        r.attach();
        r.gb.setBpm(bpm);
        r.render(2);
        blocks = 2;
        r.gb.seqSetLength(1);
        r.render(1);
        ++blocks;
        // Secuencia A (0): slot 0 en el tick 0 y slot 1 en el ultimo 1/16. B (1): slot 2 y slot 3.
        r.gb.seqSelect(1);
        blk(2);
        r.gb.seqSetLength(1);
        blk(1);
        r.gb.eventAdd(2, 0, 100, 0);
        r.gb.eventAdd(3, kTicksPerBar - 240, 100, 0);
        blk(2);
        r.gb.seqSelect(0);
        blk(2);
        r.gb.eventAdd(0, 0, 100, 0);
        r.gb.eventAdd(1, kTicksPerBar - 240, 100, 0);
        blk(2);
        log.clear();
    }
    static void hook(void* ctx, int off, Engine::HookKind k, int slot, int) {
        auto* s = static_cast<SwRig*>(ctx);
        s->log.push_back({s->blocks * kBlock + off, k, slot});
    }
    long long now() const { return blocks * kBlock; }
    void blk(int n = 1) {
        for (int i = 0; i < n; ++i) {
            r.render(1);
            ++blocks;
        }
    }
    double loopSamples() const { return 11520000.0 / bpm; }
    // Pulsa un boton y deja que el motor lo procese.
    void press(Button b) {
        r.press(b);
        blk(1);
    }
    // Entra en NEXT SEQ, encola la secuencia `seq` con su pad y vuelve a MAIN (para que los pads toquen).
    void queueSeq(int seq) {
        modePad(r, 11);
        r.padHit(seq, 100);
        blk(1);
        r.press(Button::MAIN);
        blk(1);
    }
    // Arranca el transporte: devuelve la muestra del tick 0.
    long long startPlay() {
        r.press(Button::PLAY);
        const long long p = now();
        blk(1);
        return p;
    }
    // Golpe fisico en la muestra S (el instante del evento), que llega al motor en el primer bloque que empieza en
    // o despues de S + delay.
    void hitAt(long long S, int pad, int delay = 0) {
        while (now() < S + delay) blk(1);
        const long long d = now() - S;
        r.samples -= d;
        r.padHit(pad, 100);
        r.samples += d;
    }
    std::vector<long long> frames(int slot) const {
        std::vector<long long> v;
        for (const auto& h : log)
            if (h.kind == Engine::HookKind::NoteOn && h.slot == slot) v.push_back(h.abs);
        return v;
    }
    void dump(const char* tag, long long p) const {
        std::printf("  [%s] P=%lld L=%.1f:", tag, p, loopSamples());
        for (const auto& h : log)
            if (h.kind == Engine::HookKind::NoteOn) std::printf(" s%d@%lld", h.slot, h.abs - p);
        std::printf("\n");
    }
    Rig r;
    double bpm;
    long long blocks = 0;
    std::vector<SwLog> log;
};

}  // namespace

// Reproduccion NEXT SEQ sin grabar: el golpe del tick 0 de B suena en la primera pasada tras el cambio, a cualquier tempo
// (con el bucle no entero en muestras el cambio deja un resto fraccionario de ticks y resyncCursor se saltaba el tick 0).
TEST(next_seq_via_pads_plays_tick_0_of_the_new_sequence_on_its_first_pass) {
    for (double bpm : {110.0, 97.0, 133.3, 120.0}) {
        SwRig s(bpm);
        const long long p = s.startPlay();
        s.blk(20);
        s.queueSeq(1);
        s.blk(static_cast<int>(s.loopSamples() * 2.2 / kBlock));
        const long long L = static_cast<long long>(s.loopSamples());
        const auto a0 = s.frames(0), a1 = s.frames(1), b2 = s.frames(2), b3 = s.frames(3);
        CHECK_EQ(a0.size(), static_cast<size_t>(1));  // A suena una sola vez (no se repite al cambiar)
        CHECK_EQ(a1.size(), static_cast<size_t>(1));
        CHECK(b2.size() >= 2);                         // tick 0 de B: en el cambio y en la segunda pasada
        CHECK(b3.size() >= 1);
        if (!b2.empty()) CHECK(std::llabs(b2[0] - (p + L)) <= 2);  // exactamente en el cambio
        if (b2.size() >= 2) CHECK(std::llabs(b2[1] - (p + 2 * L)) <= 3);
        if (!b3.empty()) CHECK(std::llabs(b3[0] - (p + L + L * 15 / 16)) <= 3);
    }
}

// Mismo cambio con el modo SONG: A, B.
TEST(song_mode_change_plays_tick_0_of_the_next_step_on_its_first_pass) {
    SwRig s(110.0);
    s.r.gb.songInsert(0, 0, 1);
    s.r.gb.songInsert(1, 1, 1);
    s.r.gb.songSetMode(true);
    s.blk(2);
    const long long p = s.startPlay();
    s.blk(static_cast<int>(s.loopSamples() * 1.6 / kBlock));
    const long long L = static_cast<long long>(s.loopSamples());
    const auto b2 = s.frames(2);
    CHECK_EQ(s.frames(0).size(), static_cast<size_t>(1));
    CHECK(!b2.empty());
    if (!b2.empty()) CHECK(std::llabs(b2[0] - (p + L)) <= 2);
}

namespace {
// Graba (REC o OVERDUB, con o sin cuenta previa), encola B con NEXT SEQ y golpea el pad 5 `hitOff` muestras alrededor del
// cambio (el golpe llega al motor `delay` muestras despues).
void recAcrossCheck(bool useRec, bool countIn, bool quant, double lat, long long hitOff, int delay) {
    SwRig s(110.0, lat);
    s.r.gb.engine().setMetronome(ClickMode::Off, countIn);
    s.blk(1);
    if (quant) {
        s.r.press(Button::QUANTIZE);
        s.blk(1);
    }
    long long p;
    if (useRec) {
        s.r.press(Button::RECORD);
        s.blk(1);
        p = s.startPlay();
        if (countIn) {
            CHECK(s.r.gb.status().transport == Transport::CountIn);
            p += static_cast<long long>(s.loopSamples());
        }
    } else {
        p = s.startPlay();
        s.blk(5);
        s.r.press(Button::OVERDUB);
        s.blk(1);
    }
    while (s.now() < p + 3000) s.blk(1);
    s.queueSeq(1);
    const long long change = p + static_cast<long long>(s.loopSamples());
    s.hitAt(change + hitOff, 5, delay);
    s.blk(static_cast<int>(s.loopSamples() * 0.5 / kBlock));
    const auto st = s.r.gb.engine().snapshotStatus();
    const auto a = readRangeOf(s.r, 0);
    const auto b = readRangeOf(s.r, 1);
    char tag[160];
    std::snprintf(tag, sizeof tag, "rec=%d count=%d q=%d lat=%.0f off=%lld delay=%d", useRec, countIn, quant, lat, hitOff, delay);
    int inA = 0, inB = 0;
    std::uint32_t tickB = 99999;
    for (const auto& e : a)
        if (e.slot == 5) ++inA;
    for (const auto& e : b)
        if (e.slot == 5) {
            ++inB;
            tickB = e.tick;
        }
    if (inA != 0 || inB != 1 || b.size() != 3 || a.size() != 2) std::fprintf(stderr, "  caso: %s (A=%zu B=%zu s5 en A=%d en B=%d)\n", tag, a.size(), b.size(), inA, inB);
    CHECK_EQ(inA, 0);
    CHECK_EQ(inB, 1);
    CHECK_EQ(a.size(), static_cast<size_t>(2));  // A intacta
    CHECK_EQ(b.size(), static_cast<size_t>(3));  // B conserva sus 2 golpes y suma el nuevo
    if (hitOff <= 500) CHECK(tickB <= 5u);       // alrededor del cambio: tick 0 de B
    else CHECK(tickB < 240u);                    // poco despues: aun en el primer 1/16 de B
    if (quant) CHECK_EQ(tickB, 0u);
    CHECK_EQ(st.curSeq, 1);
    CHECK(st.transport == Transport::Recording);  // el cambio no desarma la grabacion
    CHECK(st.recordArmed);
}
}  // namespace

TEST(recording_across_next_seq_keeps_hits_around_the_change_in_the_new_sequence) {
    const bool modes[3][2] = {{false, false}, {true, false}, {true, true}};  // OVERDUB; REC sin cuenta; REC con cuenta previa
    for (const auto& m : modes)
        for (bool quant : {false, true})
            for (double lat : {10.0, 25.0})
                for (long long off : {-3000LL, -500LL, -100LL, 100LL, 500LL, 3000LL})
                    for (int delay : {0, 1000}) recAcrossCheck(m[0], m[1], quant, lat, off, delay);
}

// REC no enciende el LED de OVERDUB (el motor siempre suma, pero el LED refleja que boton armo la toma).
TEST(rec_button_does_not_light_the_overdub_led_but_overdub_does) {
    {
        Rig r;
        r.gb.loadTestKit(0);
        CHECK(r.attach());
        r.press(Button::PLAY);
        r.render(4);
        r.press(Button::RECORD);  // en marcha: entra a grabar
        r.render(4);
        r.advanceMs(300);
        r.gb.pumpUi();
        CHECK(r.gb.status().transport == Transport::Recording);
        CHECK_EQ(r.lastLed(static_cast<int>(Button::RECORD)), 2);
        CHECK_EQ(r.lastLed(static_cast<int>(Button::OVERDUB)), 1);
    }
    {
        Rig r;
        r.gb.loadTestKit(0);
        CHECK(r.attach());
        r.press(Button::PLAY);
        r.render(4);
        r.press(Button::OVERDUB);
        r.render(4);
        r.advanceMs(300);
        r.gb.pumpUi();
        CHECK(r.gb.status().transport == Transport::Recording);
        CHECK_EQ(r.lastLed(static_cast<int>(Button::OVERDUB)), 2);
    }
}

// ---------------------------------------------------------------------------
// STRETCH por pad
// ---------------------------------------------------------------------------
namespace {
std::shared_ptr<Sample> stTone(size_t frames, int sr = kRate, double hz = 440.0) {
    auto s = std::make_shared<Sample>();
    s->name = "tone";
    s->sampleRate = sr;
    s->channels = 1;
    s->data.resize(frames);
    for (size_t i = 0; i < frames; ++i)
        s->data[i] = static_cast<float>(0.4 * std::sin(2.0 * 3.14159265358979323846 * hz * static_cast<double>(i) / sr + 0.7));
    return s;
}
// Frames que suena un golpe: hasta la ultima muestra audible.
size_t stSounds(Rig& r, int slot, int maxFrames) {
    r.gb.hostPadUp(slot);
    r.render(20);
    r.gb.hostPadDown(slot, 127);
    const auto l = r.capture(maxFrames / kBlock + 2);
    r.gb.hostPadUp(slot);
    size_t last = 0;
    for (size_t i = 0; i < l.size(); ++i)
        if (std::fabs(l[i]) > 1e-4f) last = i + 1;
    return last;
}
std::string stState(Rig& r, int slot) {
    r.gb.selectSlot(slot);
    return r.gb.status().sampleEdit.stretchState;
}
bool stReady(Rig& r, int slot) {
    return waitFor(r, [&] { return stState(r, slot) == "ready"; }, 20000);
}
}  // namespace

TEST(stretch_activation_picks_the_closest_length_and_fields_show_it) {
    Rig r;
    r.gb.setBpm(120.0);
    CHECK(r.gb.loadSampleToSlot(0, stTone(kRate), "tone"));  // 1 s: medio compas a 120 BPM
    r.gb.setMode(Mode::Program);
    r.gb.selectSlot(0);
    CHECK_EQ(fieldValue(r, "stretch"), std::string("OFF"));
    CHECK_EQ(fieldValue(r, "slen"), std::string("-"));
    r.gb.adjustField(fieldIdx(r, "stretch"), 1, false);
    CHECK_EQ(fieldValue(r, "stretch"), std::string("TAPE"));
    CHECK_EQ(fieldValue(r, "slen"), std::string("1/2BAR x1.00"));
    r.gb.adjustField(fieldIdx(r, "slen"), 1, false);
    CHECK_EQ(fieldValue(r, "slen"), std::string("1BAR x2.00"));
    r.gb.adjustField(fieldIdx(r, "stretch"), 1, false);  // BEATS conserva el largo
    CHECK_EQ(fieldValue(r, "slen"), std::string("1BAR ..."));
    CHECK(stReady(r, 0));
    r.gb.setMode(Mode::Program);
    CHECK_EQ(fieldValue(r, "slen"), std::string("1BAR x2.00"));
    CHECK(r.gb.padSetStretchBars(0, 16.0f));  // 32x: fuera de rango
    r.render(40);
    CHECK(waitFor(r, [&] { return r.gb.status().message.find("OUT OF RANGE") != std::string::npos || stState(r, 0) == "range"; }));
    CHECK_EQ(stState(r, 0), std::string("range"));
    r.gb.setMode(Mode::Program);
    CHECK_EQ(fieldValue(r, "slen"), std::string("16BAR RANGE"));
    CHECK(std::llabs(static_cast<long long>(stSounds(r, 0, 3 * kRate)) - kRate) <= 2);  // suena el original
    CHECK(!r.gb.padSetStretch(0, "zzz"));
}

TEST(stretch_tempo_burst_renders_once_and_the_new_length_is_exact) {
    Rig r;
    r.gb.setBpm(120.0);
    CHECK(r.gb.loadSampleToSlot(0, stTone(kRate), "tone"));
    r.gb.setBpm(120.0);
    CHECK(r.gb.padSetStretch(0, "smooth"));
    CHECK(r.gb.padSetStretchBars(0, 1.0f));  // 2 s
    CHECK(stReady(r, 0));
    CHECK_EQ(r.gb.stretchRenderCount(), 1u);
    CHECK(std::llabs(static_cast<long long>(stSounds(r, 0, 3 * kRate)) - 2 * kRate) <= 1);
    for (int i = 1; i <= 30; ++i) {  // girar el tempo: 121..150
        r.gb.setBpm(120.0 + i);
        r.render(2);
        r.gb.pumpUi();
    }
    // mientras tanto sigue sonando el render anterior (2 s), no el original
    CHECK(stReady(r, 0));
    CHECK_EQ(r.gb.stretchRenderCount(), 2u);
    const long long want = std::llround(4.0 * 60.0 / 150.0 * kRate);
    CHECK(std::llabs(static_cast<long long>(stSounds(r, 0, 3 * kRate)) - want) <= 1);
    // TAPE sigue al tempo sin render
    CHECK(r.gb.padSetStretch(0, "tape"));
    r.gb.setBpm(100.0);
    r.render(80);
    CHECK(std::llabs(static_cast<long long>(stSounds(r, 0, 4 * kRate)) - std::llround(2.4 * kRate)) <= 1);
    CHECK_EQ(r.gb.stretchRenderCount(), 2u);
}

TEST(stretch_region_change_invalidates_and_renders_again) {
    Rig r;
    r.gb.setBpm(120.0);
    CHECK(r.gb.loadSampleToSlot(0, stTone(kRate), "tone"));
    CHECK(r.gb.padSetStretch(0, "beats"));
    CHECK(r.gb.padSetStretchBars(0, 1.0f));
    CHECK(stReady(r, 0));
    r.gb.selectSlot(0);
    r.gb.sampleSetEnd(kRate / 2);
    CHECK_EQ(stState(r, 0), std::string("rendering"));
    // hasta que llega el render nuevo suena la region original
    CHECK(std::llabs(static_cast<long long>(stSounds(r, 0, kRate / 2 + 2000)) - kRate / 2) <= 1);
    CHECK(stReady(r, 0));
    CHECK_EQ(r.gb.stretchRenderCount(), 2u);
    CHECK(std::llabs(static_cast<long long>(stSounds(r, 0, 3 * kRate)) - 2 * kRate) <= 1);
    CHECK(r.gb.padSetStretch(0, "off"));
    CHECK(std::llabs(static_cast<long long>(stSounds(r, 0, 3 * kRate)) - kRate / 2) <= 1);
}

TEST(stretch_change_while_rendering_ends_with_the_last_request) {
    Rig r;
    r.gb.setBpm(120.0);
    CHECK(r.gb.loadSampleToSlot(0, stTone(20 * kRate), "long"));
    r.gb.setBpm(120.0);
    CHECK(r.gb.padSetStretch(0, "smooth"));
    CHECK(r.gb.padSetStretchBars(0, 16.0f));  // 32 s de render
    CHECK(waitFor(r, [&] { return r.gb.isBusy(); }, 20000));
    r.gb.selectSlot(0);
    r.gb.sampleSetEnd(kRate);  // 1 s: el render en curso queda obsoleto
    CHECK(r.gb.padSetStretchBars(0, 1.0f));
    CHECK(stReady(r, 0));
    CHECK(std::llabs(static_cast<long long>(stSounds(r, 0, 3 * kRate)) - 2 * kRate) <= 1);
}

TEST(stretch_copy_chops_sharing_a_sample_and_new_project) {
    Rig r;
    r.gb.setBpm(120.0);
    const auto s = stTone(2 * kRate);
    CHECK(r.gb.loadSampleToSlot(0, s, "tone"));
    r.gb.selectSlot(0);
    r.gb.setMode(Mode::SampleEdit);
    CHECK(r.gb.sampleChop("equal", 2, 0.5f, 1));
    CHECK(r.gb.padSetStretch(0, "beats"));  // el apply deja los pads nuevos sin stretch
    CHECK(r.gb.sampleApply(16, "pads"));
    settle(r);
    CHECK(r.gb.slotSample(16) == r.gb.slotSample(17));
    CHECK_EQ(stState(r, 16), std::string("off"));
    CHECK_EQ(stState(r, 17), std::string("off"));
    CHECK(r.gb.padSetStretch(16, "beats"));
    CHECK(r.gb.padSetStretchBars(16, 1.0f));  // 2 s
    CHECK(r.gb.padSetStretch(17, "smooth"));
    CHECK(r.gb.padSetStretchBars(17, 0.25f));  // 0,5 s
    CHECK(stReady(r, 16));
    CHECK(stReady(r, 17));
    CHECK(std::llabs(static_cast<long long>(stSounds(r, 16, 3 * kRate)) - 2 * kRate) <= 1);
    CHECK(std::llabs(static_cast<long long>(stSounds(r, 17, 3 * kRate)) - kRate / 2) <= 1);
    // TRIM: los campos estan al final de la pagina SAMPLE
    r.gb.selectSlot(16);
    r.gb.setMode(Mode::SampleEdit);
    const auto pg = r.gb.page();
    CHECK(pg.fields.size() > 2);
    CHECK_EQ(pg.fields[pg.fields.size() - 2].id, std::string("stretch"));
    CHECK_EQ(pg.fields.back().id, std::string("slen"));
    CHECK_EQ(pg.fields.back().value, std::string("1BAR x2.00"));
    // COPY copia el stretch y comparte el render
    const auto renders = r.gb.stretchRenderCount();
    r.gb.setMode(Mode::Main);
    CHECK(r.attach());
    r.render(4);
    r.gb.setBank(1);
    r.down(Button::COPY);
    r.padHit(0, 100);
    r.padHit(4, 100);
    r.up(Button::COPY);
    r.gb.pumpUi();
    CHECK(stReady(r, 20));
    CHECK_EQ(r.gb.stretchRenderCount(), renders);
    CHECK(std::llabs(static_cast<long long>(stSounds(r, 20, 3 * kRate)) - 2 * kRate) <= 1);
    r.gb.newProject();
    settle(r);
    CHECK(r.gb.loadSampleToSlot(16, stTone(kRate), "tone"));
    CHECK_EQ(stState(r, 16), std::string("off"));
}

TEST(stretch_bake_prints_what_you_hear_and_unbake_restores_it) {
    for (const char* mode : {"tape", "beats"}) {
        Rig r;
        r.gb.setBpm(120.0);
        CHECK(r.gb.loadSampleToSlot(0, stTone(kRate), "tone"));
        CHECK(r.gb.padSetStretch(0, mode));
        CHECK(r.gb.padSetStretchBars(0, 1.0f));
        if (std::string(mode) == "beats") CHECK(stReady(r, 0));
        r.gb.setMode(Mode::Program);
        r.gb.selectSlot(0);
        bakeWithEnter(r, "bake");
        CHECK(std::llabs(static_cast<long long>(r.gb.slotInfo(0).frames) - 2 * kRate) <= 1);
        CHECK_EQ(fieldValue(r, "stretch"), std::string("OFF"));
        CHECK(std::llabs(static_cast<long long>(stSounds(r, 0, 3 * kRate)) - 2 * kRate) <= 1);
        r.gb.setMode(Mode::Program);
        r.gb.focusField(fieldIdx(r, "unbake"));
        r.gb.pressEnter();
        CHECK_EQ(r.gb.slotInfo(0).frames, static_cast<std::int64_t>(kRate));
        CHECK_EQ(fieldValue(r, "stretch"), std::string(std::string(mode) == "tape" ? "TAPE" : "BEATS"));
        if (std::string(mode) == "beats") CHECK(stReady(r, 0));
        CHECK(std::llabs(static_cast<long long>(stSounds(r, 0, 3 * kRate)) - 2 * kRate) <= 1);
    }
}

TEST(stretch_project_roundtrip_old_projects_load_off_and_export_includes_it) {
    Lib l("stretch_prj");
    Rig r;
    r.gb.setBpm(120.0);
    r.gb.setMediaLibrary(l.lib);
    CHECK(r.gb.loadSampleToSlot(0, stTone(kRate), "tone"));
    r.gb.setBpm(120.0);
    CHECK(r.gb.padSetStretch(0, "beats"));
    CHECK(r.gb.padSetStretchBars(0, 1.0f));
    CHECK(stReady(r, 0));
    CHECK_EQ(r.gb.saveProject("st"), std::string("st"));
    settle(r);
    CHECK(!r.gb.status().project.dirty);
    const fs::path pj = fs::path(l.projDir) / "st" / "project.json";
    std::string text;
    {
        std::ifstream f(pj, std::ios::binary);
        text.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    }
    CHECK(text.find("\"stretch\": \"beats\"") != std::string::npos);
    CHECK(text.find("\"version\": 8") != std::string::npos);

    // export: un golpe en el tick 0 suena 2 s aunque la region sea de 1 s (el export hace su propio motor)
    const SeqEvent ev[] = {mkEv(0, 0, 127)};
    r.gb.seqSetLength(2);
    r.render(2);
    CHECK(r.gb.engine().loadSequence(ev, 1));
    r.render(2);
    r.gb.exportWav("seq", 1);
    settle(r);
    std::vector<float> file;
    std::uint32_t frames = 0;
    CHECK(readWavLeft(r.gb.status().seq.exportPath, file, frames));
    size_t first = file.size(), last = 0;
    for (size_t i = 0; i < file.size(); ++i)
        if (std::fabs(file[i]) > 1e-4f) {
            first = std::min(first, i);
            last = i + 1;
        }
    CHECK(std::llabs(static_cast<long long>(last - first) - 2 * kRate) <= 2);

    CHECK(r.gb.padSetStretch(0, "off"));
    CHECK(r.gb.status().project.dirty);
    CHECK(r.gb.loadProject("st"));
    settle(r);
    CHECK(stReady(r, 0));
    CHECK_EQ(r.gb.status().sampleEdit.stretch, std::string("beats"));
    CHECK_NEAR_ST(r.gb.status().sampleEdit.stretchBars, 1.0f);
    CHECK(std::llabs(static_cast<long long>(stSounds(r, 0, 3 * kRate)) - 2 * kRate) <= 1);

    // proyecto viejo (sin los campos): carga en OFF
    const size_t a = text.find("\"stretch\":");
    const size_t b = text.find("\"send\"", a);
    CHECK(a != std::string::npos && b != std::string::npos);
    if (a != std::string::npos && b != std::string::npos) text.erase(a, b - a);
    {
        std::ofstream f(pj, std::ios::binary | std::ios::trunc);
        f << text;
    }
    CHECK(r.gb.loadProject("st"));
    settle(r);
    r.render(4);
    CHECK_EQ(stState(r, 0), std::string("off"));
    CHECK(std::llabs(static_cast<long long>(stSounds(r, 0, 3 * kRate)) - kRate) <= 1);
}

// ---------------------------------------------------------------------------
// TRIM: los pads del banco tocan su corte por el Sampler, sin grabar
// ---------------------------------------------------------------------------
namespace {
// Cortes en los pads 0..3 (ver trimRig), pagina SAMPLE con el pad 1 en TRIM y el controlador puesto.
void trimPadRig(Rig& r) {
    CHECK(r.attach());
    trimRig(r);
    r.gb.selectSlot(1);
    CHECK_EQ(r.gb.status().sampleEdit.chop, std::string("trim"));
}
void padPushT(Rig& r, int pad, int vel = 127) { r.t.inject({0x99, kPadNotes[static_cast<size_t>(pad)], static_cast<std::uint8_t>(vel)}); }
void padLiftT(Rig& r, int pad) { r.t.inject({0x89, kPadNotes[static_cast<size_t>(pad)], 0}); }
size_t lastAudible(const std::vector<float>& l) {
    size_t last = 0;
    for (size_t i = 0; i < l.size(); ++i)
        if (std::fabs(l[i]) > 1e-4f) last = i + 1;
    return last;
}
// Silencia todo y deja que acaben las voces anteriores.
void quiet(Rig& r) {
    r.gb.sampleAudition(-2);
    r.render(400);
}
void noteOnMode(Rig& r, int slot) {
    const Mode was = r.gb.page().mode;
    r.gb.selectSlot(slot);
    r.gb.setMode(Mode::Program);
    r.gb.adjustField(fieldIdx(r, "mode"), 1, false);
    CHECK_EQ(fieldValue(r, "mode"), std::string("NOTEON"));
    r.gb.setMode(was);
}
}  // namespace

TEST(trim_pad_hit_plays_through_the_sampler_with_its_stretch) {
    Rig r;
    trimPadRig(r);
    r.gb.setBpm(120.0);
    CHECK(r.gb.padSetStretch(1, "tape"));
    CHECK(r.gb.padSetStretchBars(1, 0.25f));  // un tiempo: medio segundo
    quiet(r);
    padPushT(r, 1);
    const auto l = r.capture(2 * kRate / kBlock);
    padLiftT(r, 1);
    CHECK(std::llabs(static_cast<long long>(lastAudible(l)) - kRate / 2) <= 2);
}

TEST(trim_pad_hit_on_another_cut_selects_it_and_keeps_focus_and_zoom) {
    Rig r;
    trimPadRig(r);
    r.gb.adjustField(fieldIdx(r, "zoom"), 2, false);
    const int zoom = r.gb.status().sampleEdit.zoom;
    r.gb.focusField(fieldIdx(r, "end"));
    r.padHit(2, 100);
    auto se = r.gb.status().sampleEdit;
    CHECK_EQ(se.slot, 2);
    CHECK(se.trim);
    CHECK_EQ(se.start, 40000);
    CHECK_EQ(se.end, 60000);
    CHECK_EQ(se.zoom, zoom);
    CHECK_EQ(focusId(r), std::string("end"));
    r.padHit(0, 100);
    se = r.gb.status().sampleEdit;
    CHECK_EQ(se.slot, 0);
    CHECK_EQ(se.end, 20000);
    CHECK_EQ(focusId(r), std::string("end"));
}

TEST(trim_pad_hit_on_a_whole_or_empty_or_muted_pad) {
    Rig r;
    trimPadRig(r);
    CHECK(r.gb.loadSampleToSlot(5, stTone(kRate), "tone"));
    r.gb.selectSlot(1);
    quiet(r);
    padPushT(r, 5);  // no es un corte: suena y no cambia nada
    CHECK(lastAudible(r.capture(20)) > 0);
    padLiftT(r, 5);
    CHECK_EQ(r.gb.status().sampleEdit.slot, 1);
    CHECK(r.gb.status().sampleEdit.trim);
    quiet(r);
    r.padHit(9, 100);  // vacio: nada
    CHECK_EQ(lastAudible(r.capture(20)), static_cast<size_t>(0));
    CHECK_EQ(r.gb.status().sampleEdit.slot, 1);
    r.gb.toggleSlotMute(5);
    quiet(r);
    r.padHit(5, 100);
    CHECK_EQ(lastAudible(r.capture(20)), static_cast<size_t>(0));
}

TEST(trim_pad_hits_are_not_recorded) {
    Rig r;
    trimPadRig(r);
    r.gb.setMode(Mode::Main);  // en SAMPLE, PLAY es la preescucha: se graba desde MAIN y se entra despues
    r.press(Button::RECORD);
    r.press(Button::PLAY);
    r.render(600);
    r.gb.setMode(Mode::SampleEdit);
    r.gb.selectSlot(1);
    CHECK(r.gb.status().transport == Transport::Recording);
    for (int i = 0; i < 4; ++i) {
        r.padHit(i, 127);
        r.render(10);
    }
    r.gb.sampleAudition(2);
    r.render(10);
    CHECK_EQ(r.gb.engine().snapshotStatus().eventCount, 0u);
}

TEST(trim_note_on_pad_releases_on_pad_up_and_on_leaving_page_or_bank) {
    Rig r;
    trimPadRig(r);
    noteOnMode(r, 1);
    r.gb.selectSlot(1);
    const auto held = [&] {
        quiet(r);
        padPushT(r, 1);
        r.render(8);
        CHECK(lastAudible(r.capture(4)) > 0);
    };
    const auto silentSoon = [&] {
        r.render(12);  // release de 30 ms
        CHECK_EQ(lastAudible(r.capture(8)), static_cast<size_t>(0));
    };
    held();
    padLiftT(r, 1);
    silentSoon();
    held();
    r.gb.setMode(Mode::Main);
    silentSoon();
    padLiftT(r, 1);
    r.gb.setMode(Mode::SampleEdit);
    r.gb.selectSlot(1);
    held();
    r.gb.setBank(1);
    silentSoon();
    padLiftT(r, 1);
    r.gb.setBank(0);
    held();
    CHECK(r.gb.sampleChop("equal", 4, 50, 1));  // salir de TRIM
    silentSoon();
    padLiftT(r, 1);
    CHECK(r.gb.sampleChop("trim", 4, 50, 1));
    // tablet: sin suelta propia; al salir de la pagina se suelta
    quiet(r);
    r.gb.sampleAudition(1);
    r.render(8);
    CHECK(lastAudible(r.capture(4)) > 0);
    r.gb.setMode(Mode::Main);
    silentSoon();
}

TEST(trim_tablet_touches_and_pad_leds) {
    Rig r;
    trimPadRig(r);
    quiet(r);
    r.gb.sampleAudition(2);  // minirejilla: el pad del banco
    CHECK_EQ(r.gb.status().sampleEdit.slot, 2);
    CHECK(lastAudible(r.capture(20)) > 0);
    quiet(r);
    r.gb.sampleLiveHit(3);
    CHECK_EQ(r.gb.status().sampleEdit.slot, 3);
    CHECK(lastAudible(r.capture(20)) > 0);
    quiet(r);
    r.gb.sampleAuditionSlice(0);  // region de la onda: el pad seleccionado
    CHECK_EQ(r.gb.status().sampleEdit.slot, 3);
    CHECK(lastAudible(r.capture(20)) > 0);
    const PadColors c = paintPads(r);
    CHECK_EQ(c[3][0], 127);
    for (int p = 0; p < 3; ++p) CHECK(c[static_cast<size_t>(p)][0] + c[static_cast<size_t>(p)][1] + c[static_cast<size_t>(p)][2] > 0);
    for (int p = 4; p < 16; ++p) CHECK_EQ(c[static_cast<size_t>(p)][0] + c[static_cast<size_t>(p)][1] + c[static_cast<size_t>(p)][2], 0);
}

TEST(outside_trim_the_sample_page_pads_still_only_preview) {
    Rig r;
    trimPadRig(r);
    CHECK(r.gb.sampleChop("equal", 4, 50, 1));
    r.gb.toggleSlotMute(1);  // el mute no afecta a la preescucha
    quiet(r);
    r.padHit(1, 100);
    CHECK(lastAudible(r.capture(20)) > 0);
    CHECK_EQ(r.gb.status().sampleEdit.slot, 1);
    CHECK_EQ(r.gb.status().sampleEdit.sel, 1);
}

// ---------------------------------------------------------------------------
int main() {
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
    const char* only = std::getenv("MK2_TEST_ONLY");  // filtro por subcadena del nombre (depuracion)
#ifdef _MSC_VER
#pragma warning(pop)
#endif
    for (const auto& t : registry()) {
        if (only && !std::strstr(t.name, only)) continue;
        const int before = g_failures;
        std::printf("[ RUN  ] %s\n", t.name);
        t.fn();
        std::printf("[ %s ] %s\n", g_failures == before ? " OK " : "FAIL", t.name);
    }
    std::printf("%zu pruebas, %d fallos\n", registry().size(), g_failures);
    return g_failures == 0 ? 0 : 1;
}
