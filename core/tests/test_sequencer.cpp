// Pruebas del secuenciador (Engine + Sequence + API de audio del Sampler).
// Mini framework copiado de test_engine.cpp. Todo offline y determinista: process() se llama
// con hostTimeNs sintético que avanza frames/rate; los instantes exactos se verifican con el
// hook del Engine (frame absoluto, slot, vel) y con un sample de impulso en la salida.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <new>
#include <string>
#include <thread>
#include <vector>

#include "mk2/engine/engine.hpp"
#include "mk2/engine/sampler.hpp"
#include "mk2/engine/sequence.hpp"

using namespace mk2;

// ---------------------------------------------------------------------------
// Contador de reservas (solo cuenta con g_countAllocs activo)
// ---------------------------------------------------------------------------
static std::atomic<bool> g_countAllocs{false};
static std::atomic<long> g_allocCount{0};
static std::atomic<long> g_freeCount{0};

void* operator new(std::size_t n) {
    if (g_countAllocs.load(std::memory_order_relaxed)) g_allocCount.fetch_add(1);
    void* p = std::malloc(n ? n : 1);
    if (!p) throw std::bad_alloc();
    return p;
}
void operator delete(void* p) noexcept {
    if (p && g_countAllocs.load(std::memory_order_relaxed)) g_freeCount.fetch_add(1);
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept { operator delete(p); }
void* operator new[](std::size_t n) { return operator new(n); }
void operator delete[](void* p) noexcept { operator delete(p); }
void operator delete[](void* p, std::size_t) noexcept { operator delete(p); }

// ---------------------------------------------------------------------------
// Framework
// ---------------------------------------------------------------------------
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

#define CHECK_NEAR(a, b, tol)                                                               \
    do {                                                                                    \
        const double va_ = static_cast<double>(a);                                          \
        const double vb_ = static_cast<double>(b);                                          \
        if (!(std::fabs(va_ - vb_) <= (tol))) {                                             \
            ++g_failures;                                                                   \
            std::fprintf(stderr, "%s:%d: CHECK_NEAR fallo: %s ~ %s (%g vs %g, tol %g)\n",   \
                         __FILE__, __LINE__, #a, #b, va_, vb_, static_cast<double>(tol));   \
        }                                                                                   \
    } while (0)

// ---------------------------------------------------------------------------
// Utilidades
// ---------------------------------------------------------------------------
namespace {

constexpr int kSr = 48000;
constexpr double kCenter = 0.70710678118654752;  // cos(pi/4): ganancia del pan central

struct Hit {
    int64_t frame;
    Engine::HookKind kind;
    int slot;
    int vel;
};

struct ModHit {
    int64_t frame;
    int slot;
    HitMods m;
};

struct Rig {
    Engine eng;
    std::vector<Hit> hits;
    std::vector<ModHit> modHits;  // modificadores con que suena cada NoteOn (ModHook)
    std::vector<float> audioL;  // si capture
    std::vector<float> buf;
    bool capture = false;
    bool recordHits = true;
    int64_t frame = 0;
    int64_t blockStart = 0;

    Rig() : buf(8192 * 2) {
        eng.prepare(kSr, 8192);
        eng.setHook(&Rig::hook, this);
        eng.setModHook(&Rig::modHook, this);
        eng.setMetronome(false, false);
    }
    static void modHook(void* ctx, int off, int slot, const HitMods& m) {
        Rig* r = static_cast<Rig*>(ctx);
        if (r->recordHits) r->modHits.push_back({r->blockStart + off, slot, m});
    }
    static void hook(void* ctx, int off, Engine::HookKind k, int slot, int vel) {
        Rig* r = static_cast<Rig*>(ctx);
        if (r->recordHits) r->hits.push_back({r->blockStart + off, k, slot, vel});
    }
    static int64_t hostAt(int64_t f) {
        return 1000000000LL + static_cast<int64_t>(std::llround(static_cast<double>(f) * 1e9 / kSr));
    }
    int64_t at(int64_t f) const { return hostAt(f); }

    void run(int frames) {
        blockStart = frame;
        eng.process(buf.data(), frames, hostAt(frame));
        if (capture)
            for (int i = 0; i < frames; ++i) audioL.push_back(buf[static_cast<size_t>(2 * i)]);
        frame += frames;
    }
    // Avanza hasta el frame absoluto `target` en bloques de `block`.
    void runTo(int64_t target, int block = 441) {
        while (frame < target) run(static_cast<int>(std::min<int64_t>(block, target - frame)));
    }
    std::vector<int64_t> frames(Engine::HookKind k, int slot = -1) const {
        std::vector<int64_t> v;
        for (const Hit& h : hits)
            if (h.kind == k && (slot < 0 || h.slot == slot)) v.push_back(h.frame);
        return v;
    }
    std::vector<Hit> hitsOf(Engine::HookKind k, int slot) const {
        std::vector<Hit> v;
        for (const Hit& h : hits)
            if (h.kind == k && h.slot == slot) v.push_back(h);
        return v;
    }
    // Lee la secuencia mediante copySequence mientras otro hilo "de control" espera.
    std::vector<SeqEvent> readSeq() {
        std::vector<SeqEvent> out;
        std::atomic<bool> done{false};
        bool ok = false;
        std::thread t([&] {
            ok = eng.copySequence(out, 5000);
            done = true;
        });
        while (!done.load()) {
            run(64);
            std::this_thread::yield();
        }
        t.join();
        CHECK(ok);
        return out;
    }
};

std::shared_ptr<Sample> impulse() {
    auto s = std::make_shared<Sample>();
    s->name = "impulse";
    s->sampleRate = kSr;
    s->channels = 1;
    s->data.assign(100, 0.0f);
    s->data[0] = 1.0f;
    return s;
}

std::shared_ptr<Sample> makeConst(size_t frames, float value) {
    auto s = std::make_shared<Sample>();
    s->name = "const";
    s->sampleRate = kSr;
    s->channels = 1;
    s->data.assign(frames, value);
    return s;
}

SeqEvent ev(uint32_t tick, int slot, int vel = 127, uint32_t dur = 0) {
    SeqEvent e;
    e.tick = tick;
    e.slot = static_cast<uint16_t>(slot);
    e.vel = static_cast<uint8_t>(vel);
    e.durTicks = dur;
    e.pass = 0;
    return e;
}

std::vector<int64_t> v64(std::initializer_list<int64_t> l) { return std::vector<int64_t>(l); }

}  // namespace

// ---------------------------------------------------------------------------
// Sequence / Grid
// ---------------------------------------------------------------------------
TEST(grid_ticks_and_order) {
    CHECK_EQ(static_cast<int>(Grid::Q4), 0);
    CHECK_EQ(static_cast<int>(Grid::Q4T), 1);
    CHECK_EQ(static_cast<int>(Grid::Q32T), 7);
    const uint32_t want[8] = {960, 640, 480, 320, 240, 160, 120, 80};
    for (int i = 0; i < 8; ++i) CHECK_EQ(gridTicks(static_cast<Grid>(i)), want[i]);
    CHECK_EQ(kTicksPerBar, 3840u);
}

TEST(sequence_insert_erase_sorted) {
    Sequence s;
    CHECK_EQ(s.insert(ev(500, 1)), 0);
    CHECK_EQ(s.insert(ev(100, 2)), 0);
    CHECK_EQ(s.insert(ev(500, 3)), 2);  // tras el de su mismo tick
    CHECK_EQ(s.insert(ev(300, 4)), 1);
    CHECK_EQ(s.size(), 4u);
    CHECK_EQ(s[0].slot, 2);
    CHECK_EQ(s[1].slot, 4);
    CHECK_EQ(s[2].slot, 1);
    CHECK_EQ(s[3].slot, 3);
    CHECK_EQ(s.lowerBound(300), 1u);
    CHECK_EQ(s.lowerBound(501), 4u);
    CHECK_EQ(s.eraseRange(100, 500, -1), 2u);  // [100,500): ticks 100 y 300
    CHECK_EQ(s.size(), 2u);
    CHECK_EQ(s.eraseRange(0, 1000, 3), 1u);
    CHECK_EQ(s.size(), 1u);
    CHECK_EQ(s[0].slot, 1);
    CHECK_EQ(s.eraseSlot(1), 1u);
    CHECK(s.empty());
    Sequence a, b;
    a.insert(ev(10, 1));
    a.insert(ev(20, 2));
    b.copyFrom(a);
    CHECK_EQ(b.size(), 2u);
    SeqEvent tmp[4];
    CHECK_EQ(b.copyTo(tmp, 4), 2u);
    CHECK_EQ(tmp[1].slot, 2);
    const SeqEvent unsorted[3] = {ev(30, 1), ev(10, 2), ev(30, 3)};
    CHECK_EQ(b.assign(unsorted, 3), 3u);
    CHECK_EQ(b[0].slot, 2);
    CHECK_EQ(b[1].slot, 1);
    CHECK_EQ(b[2].slot, 3);  // estable
}

TEST(sequence_capacity_8192_plus_1) {
    Sequence s;
    uint32_t x = 12345;
    int accepted = 0, rejected = 0;
    for (uint32_t i = 0; i < kMaxSeqEvents + 1; ++i) {
        x = x * 1664525u + 1013904223u;
        const int idx = s.insert(ev(x % 7680u, static_cast<int>(i % 128)));
        if (idx >= 0) ++accepted;
        else ++rejected;
    }
    CHECK_EQ(accepted, 8192);
    CHECK_EQ(rejected, 1);
    CHECK_EQ(s.size(), 8192u);
    bool sorted = true;
    for (uint32_t i = 1; i < s.size(); ++i)
        if (s[i].tick < s[i - 1].tick) sorted = false;
    CHECK(sorted);
    // Lo que no cabe no corrompe: sigue pudiendo borrar e insertar.
    CHECK(s.insert(ev(1, 1)) < 0);
    s.removeAt(0);
    CHECK_EQ(s.size(), 8191u);
    CHECK(s.insert(ev(1, 1)) >= 0);
    CHECK_EQ(s.size(), 8192u);
}

// ---------------------------------------------------------------------------
// Sampler: API de audio sin cola y sub-bloques
// ---------------------------------------------------------------------------
TEST(sampler_noteOnNow_exact_offset) {
    Sampler sm;
    sm.prepare(kSr, 256);
    sm.setSample(0, impulse());
    std::vector<float> buf(2 * 128, 0.0f);
    sm.beginBlock();  // aplica setSample
    sm.renderPart(buf.data(), 37);
    sm.noteOnNow(0, 127);
    sm.renderPart(buf.data() + 2 * 37, 91);
    for (int i = 0; i < 128; ++i) {
        const double want = (i == 37) ? kCenter : 0.0;
        CHECK_NEAR(buf[static_cast<size_t>(2 * i)], want, 1e-5);
        CHECK_NEAR(buf[static_cast<size_t>(2 * i + 1)], want, 1e-5);
    }
    sm.noteOnNow(0, 0);   // vel 0 = noteOff, no revienta
    sm.noteOnNow(-1, 5);  // slot inválido
    sm.noteOffNow(999);
}

TEST(sampler_chunked_render_equals_single_block) {
    std::vector<float> a(2 * 1000), b(2 * 1000);
    for (int pass = 0; pass < 2; ++pass) {
        Sampler sm;
        sm.prepare(kSr, 1000);
        auto s = std::make_shared<Sample>();
        s->sampleRate = 44100;
        s->channels = 1;
        for (int i = 0; i < 5000; ++i) s->data.push_back(0.5f * std::sin(0.05f * static_cast<float>(i)));
        sm.setSample(3, s);
        sm.setMasterGainDb(-9.0f);  // la rampa master no debe depender del troceo
        sm.noteOn(3, 100);
        std::vector<float>& o = pass == 0 ? a : b;
        if (pass == 0) {
            sm.render(o.data(), 1000);
        } else {
            sm.beginBlock();
            int pos = 0;
            for (int n : {1, 7, 300, 2, 690}) {
                sm.renderPart(o.data() + 2 * pos, n);
                pos += n;
            }
            CHECK_EQ(pos, 1000);
        }
    }
    bool same = true;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i] != b[i]) same = false;
    CHECK(same);
}

TEST(sampler_stats_accumulate_per_callback) {
    Sampler sm;
    sm.prepare(kSr, 256);
    auto s = makeConst(100, 0.8f);
    sm.setSample(0, s);
    std::vector<float> buf(2 * 256);
    sm.noteOn(0, 127);
    sm.beginBlock();
    sm.renderPart(buf.data(), 50);  // suena
    const float pk1 = sm.peakL();
    CHECK(pk1 > 0.5f);
    sm.renderPart(buf.data() + 100, 150);  // el resto: silencio
    CHECK(sm.peakL() >= pk1);              // el pico del callback se conserva
    // Saturación: un callback troceado cuenta un solo bloque.
    Sampler sm2;
    sm2.prepare(kSr, 256);
    for (int i = 0; i < 32; ++i) {
        sm2.setSample(i, makeConst(1000, 0.2f));
        sm2.noteOn(i, 127);
    }
    sm2.beginBlock();
    sm2.renderPart(buf.data(), 100);
    sm2.renderPart(buf.data() + 200, 100);
    CHECK_EQ(sm2.clippedBlocks(), static_cast<uint64_t>(1));
}

// ---------------------------------------------------------------------------
// Reproducción exacta
// ---------------------------------------------------------------------------
TEST(play_exact_sample_offsets_any_block_size) {
    for (int mode = 0; mode < 3; ++mode) {
        Rig r;
        r.capture = true;
        r.eng.sampler().setSample(0, impulse());
        r.eng.setTempo(120.0);
        const SeqEvent evs[3] = {ev(0, 0), ev(960, 0), ev(1920, 0)};
        CHECK(r.eng.loadSequence(evs, 3));
        r.eng.play();
        uint32_t lcg = 777;
        while (r.frame < 60000) {
            int n = 128;
            if (mode == 1) n = 441;
            if (mode == 2) {
                lcg = lcg * 1664525u + 1013904223u;
                n = 1 + static_cast<int>((lcg >> 16) % 1000u);
            }
            r.run(n);
        }
        CHECK(r.frames(Engine::HookKind::NoteOn) == v64({0, 24000, 48000}));
        // El impulso aparece exactamente en esas muestras del audio de salida.
        for (size_t i = 0; i < r.audioL.size(); ++i) {
            const bool spike = i == 0 || i == 24000 || i == 48000;
            if (spike) CHECK_NEAR(r.audioL[i], kCenter, 1e-5);
            else if (std::fabs(r.audioL[i]) > 1e-6f) {
                CHECK_EQ(static_cast<int>(i), -1);
                break;
            }
        }
    }
}

TEST(play_loop_wrap_last_tick_and_zero) {
    Rig r;
    r.eng.setTempo(120.0);
    const SeqEvent evs[2] = {ev(0, 0), ev(7679, 0)};
    r.eng.loadSequence(evs, 2);
    r.eng.play();
    r.runTo(384100, 441);
    // lazo = 7680 ticks = 192000 muestras; tick 7679 = muestra 191975.
    CHECK(r.frames(Engine::HookKind::NoteOn) == v64({0, 191975, 192000, 383975, 384000}));
}

TEST(play_tempo_change_keeps_coherence) {
    // Bloques de 500: el cambio entra en la muestra 30000 (tick 1200 a 120 BPM).
    {
        Rig r;
        r.eng.setTempo(120.0);
        const SeqEvent evs[4] = {ev(0, 0), ev(960, 0), ev(1920, 0), ev(2880, 0)};
        r.eng.loadSequence(evs, 4);
        r.eng.play();
        r.runTo(30000, 500);
        r.eng.setTempo(60.0);  // 0,02 ticks/muestra
        r.runTo(140000, 500);
        // 1920 -> 30000 + 720/0.02 = 66000; 2880 -> 66000 + 960/0.02 = 114000
        CHECK(r.frames(Engine::HookKind::NoteOn) == v64({0, 24000, 66000, 114000}));
    }
    // Bloques de 441: el cambio entra en 29988 (tick 1199,52).
    {
        Rig r;
        r.eng.setTempo(120.0);
        const SeqEvent evs[3] = {ev(0, 0), ev(960, 0), ev(1920, 0)};
        r.eng.loadSequence(evs, 3);
        r.eng.play();
        r.runTo(29988, 441);
        r.eng.setTempo(240.0);  // 0,08 ticks/muestra
        r.runTo(60000, 441);
        const int64_t want = 29988 + static_cast<int64_t>(std::ceil((1920.0 - 29988 * 0.04) / 0.08 - 1e-6));
        CHECK(r.frames(Engine::HookKind::NoteOn) == v64({0, 24000, want}));
    }
}

TEST(play_note_duration_schedules_noteoff) {
    Rig r;
    r.eng.setTempo(120.0);
    const SeqEvent evs[1] = {ev(960, 7, 100, 480)};  // dura 480 ticks = 12000 muestras
    r.eng.loadSequence(evs, 1);
    r.eng.play();
    r.runTo(60000, 300);
    CHECK(r.frames(Engine::HookKind::NoteOn, 7) == v64({24000}));
    CHECK(r.frames(Engine::HookKind::NoteOff, 7) == v64({36000}));
}

TEST(transport_stop_rewind_and_notes_off) {
    Rig r;
    r.eng.setTempo(120.0);
    r.eng.sampler().setSample(0, makeConst(kSr * 2, 0.5f));
    const SeqEvent evs[1] = {ev(0, 0)};
    r.eng.loadSequence(evs, 1);
    r.eng.play();
    r.runTo(10000, 500);
    CHECK(r.eng.snapshotStatus().transport == Transport::Playing);
    CHECK(r.eng.snapshotStatus().tick == 400u);
    r.eng.stop();
    r.run(500);
    CHECK(r.eng.snapshotStatus().transport == Transport::Stopped);
    CHECK_EQ(r.eng.snapshotStatus().tick, 400u);  // stop no rebobina
    CHECK(r.eng.sampler().activeVoices() == 1);   // la muestra OneShot sigue sonando
    r.eng.stopAndRewind();                         // segundo stop
    r.run(500);
    CHECK_EQ(r.eng.snapshotStatus().tick, 0u);
    r.run(500);
    CHECK_EQ(r.eng.sampler().activeVoices(), 0);
    r.eng.play();  // continúa desde 0
    r.run(500);
    CHECK(r.eng.snapshotStatus().transport == Transport::Playing);
    r.eng.playFromStart();
    r.run(1);
    CHECK(r.eng.snapshotStatus().tick == 0u);
    // setLengthBars solo con el transporte parado
    r.eng.setLengthBars(1);
    r.run(10);
    CHECK_EQ(r.eng.snapshotStatus().lengthBars, 2);
    r.eng.stop();
    r.eng.setLengthBars(3);  // inválido
    r.run(10);
    CHECK_EQ(r.eng.snapshotStatus().lengthBars, 2);
    r.eng.setLengthBars(8);
    r.run(10);
    CHECK_EQ(r.eng.snapshotStatus().lengthBars, 8);
    CHECK_EQ(r.eng.snapshotStatus().loopTicks, 8u * 3840u);
}

// ---------------------------------------------------------------------------
// Grabación
// ---------------------------------------------------------------------------
namespace {

// Rig grabando desde el inicio (sin cuenta previa) a 120 BPM.
void startRecording(Rig& r) {
    r.eng.setTempo(120.0);
    r.eng.setMetronome(false, false);
    r.eng.setRecordArmed(true);
    r.eng.play();
}

// Pulsa un pad en un frame absoluto (avanza hasta ahí) y deja la pulsación en cola.
void hitAt(Rig& r, int64_t frame, int slot, uint8_t vel = 100) {
    r.runTo(frame, 1000);
    r.eng.padDown(slot, vel, r.at(frame));
}

}  // namespace

TEST(record_tick_with_and_without_latency_compensation) {
    for (int lat = 0; lat < 2; ++lat) {
        Rig r;
        startRecording(r);
        if (lat) r.eng.setLatencyCompensationMs(10.0);  // 480 muestras = 19,2 ticks
        hitAt(r, 10000, 3, 100);                         // 10000 * 0,04 = tick 400
        r.run(1000);
        // El pad suena de inmediato en el offset de su timestamp (frame 10000).
        CHECK(r.frames(Engine::HookKind::NoteOn, 3) == v64({10000}));
        r.eng.stop();
        const auto s = r.readSeq();
        CHECK_EQ(s.size(), static_cast<size_t>(1));
        if (s.size() == 1) {
            CHECK_EQ(s[0].tick, lat ? 381u : 400u);  // 380,8 -> 381
            CHECK_EQ(s[0].slot, 3);
            CHECK_EQ(s[0].vel, 100);
            CHECK_EQ(s[0].durTicks, 0u);
        }
    }
}

TEST(record_mid_block_timestamp_offsets_sound_and_tick) {
    Rig r;
    startRecording(r);
    r.runTo(9000, 1000);
    r.eng.padDown(2, 90, r.at(10000));  // cae a 1000 muestras dentro del siguiente bloque
    r.run(3000);
    CHECK(r.frames(Engine::HookKind::NoteOn, 2) == v64({10000}));
    r.eng.stop();
    const auto s = r.readSeq();
    CHECK_EQ(s.size(), static_cast<size_t>(1));
    if (s.size() == 1) CHECK_EQ(s[0].tick, 400u);
    // Un timestamp anterior al bloque suena en el offset 0 del siguiente process.
    Rig q;
    startRecording(q);
    q.runTo(5000, 1000);
    q.eng.padDown(2, 90, q.at(4500));
    q.run(1000);
    CHECK(q.frames(Engine::HookKind::NoteOn, 2) == v64({5000}));
    q.eng.stop();
    const auto s2 = q.readSeq();
    if (s2.size() == 1) CHECK_EQ(s2[0].tick, 180u);  // 4500 * 0,04: el tick sí refleja el instante real
}

// ---- Golpes en el borde de la toma (pre-roll) ----
// Lee una secuencia concreta (no solo la activa) con otro hilo "de control" mientras el motor procesa.
static std::vector<SeqEvent> readSeqOf(Rig& r, int seq) {
    std::vector<SeqEvent> out;
    std::atomic<bool> done{false};
    bool ok = false;
    std::thread t([&] {
        ok = r.eng.copySequenceRange(seq, 0, 1000000u, out, 5000);
        done = true;
    });
    while (!done.load()) {
        r.run(64);
        std::this_thread::yield();
    }
    t.join();
    CHECK(ok);
    return out;
}

TEST(record_first_hit_before_first_block_goes_to_tick_0) {
    // PLAY+REC: el transporte arranca al inicio del siguiente bloque; un golpe cuyo timestamp es anterior al bloque
    // (el musico toco justo antes de que el audio recogiera el PLAY) cae en tick negativo: debe grabarse en el 0.
    Rig r;
    r.eng.setTempo(120.0);
    r.eng.setMetronome(false, false);
    r.eng.setRecordArmed(true);
    r.run(1000);  // armado y parado
    r.eng.play();
    r.eng.padDown(3, 100, r.at(r.frame - 200));  // 200 muestras antes del bloque del PLAY = -8 ticks
    r.run(1000);
    r.eng.stop();
    const auto s = r.readSeq();
    CHECK_EQ(s.size(), static_cast<size_t>(1));
    if (s.size() == 1) CHECK_EQ(s[0].tick, 0u);
}

TEST(record_first_hit_inside_first_block_keeps_its_tick) {
    Rig r;
    r.eng.setTempo(120.0);
    r.eng.setMetronome(false, false);
    r.eng.setRecordArmed(true);
    r.run(1000);
    r.eng.play();
    r.eng.padDown(3, 100, r.at(r.frame + 100));  // +4 ticks: sin cambios
    r.run(1000);
    r.eng.stop();
    const auto s = r.readSeq();
    CHECK_EQ(s.size(), static_cast<size_t>(1));
    if (s.size() == 1) CHECK_EQ(s[0].tick, 4u);
}

TEST(record_hit_just_before_count_in_end_goes_to_tick_0) {
    for (int quant = 0; quant < 2; ++quant) {
        Rig r;
        r.eng.setTempo(120.0);
        r.eng.setMetronome(false, true);  // con cuenta previa de un compas (96000 muestras)
        if (quant) r.eng.setQuantize(true, Grid::Q16);
        r.eng.setRecordArmed(true);
        r.eng.play();
        const int64_t down = 96000;                 // fin de la cuenta = downbeat de la toma
        hitAt(r, down - 1200, 3, 100);              // 30 ms antes: 48 ticks
        r.runTo(down + 5000, 1000);
        CHECK_EQ(r.eng.snapshotStatus().transport, Transport::Recording);
        r.eng.stop();
        const auto s = r.readSeq();
        CHECK_EQ(s.size(), static_cast<size_t>(1));
        if (s.size() == 1) {
            CHECK_EQ(s[0].tick, 0u);
            CHECK_EQ(s[0].slot, 3);
        }
        // Suena una sola vez (en vivo): el golpe grabado en la entrada no se redispara al empezar la toma.
        CHECK_EQ(r.frames(Engine::HookKind::NoteOn, 3).size(), static_cast<size_t>(1));
    }
}

TEST(record_hit_70ms_before_count_in_end_with_50ms_latency_goes_to_tick_0) {
    Rig r;
    r.eng.setTempo(120.0);
    r.eng.setMetronome(false, true);
    r.eng.setLatencyCompensationMs(50.0);
    r.eng.setRecordArmed(true);
    r.eng.play();
    hitAt(r, 96000 - 3360, 3, 100);  // 70 ms fisicos antes del downbeat: dentro de la ventana fija de 80 ms
    r.runTo(96000 + 5000, 1000);
    r.eng.stop();
    const auto s = r.readSeq();
    CHECK_EQ(s.size(), static_cast<size_t>(1));
    if (s.size() == 1) CHECK_EQ(s[0].tick, 0u);
}

TEST(record_hit_far_before_count_in_end_is_not_recorded) {
    Rig r;
    r.eng.setTempo(120.0);
    r.eng.setMetronome(false, true);
    r.eng.setRecordArmed(true);
    r.eng.play();
    hitAt(r, 96000 - 24000, 3, 100);  // una negra antes: es de la cuenta previa, no de la toma
    r.runTo(96000 + 5000, 1000);
    r.eng.stop();
    CHECK_EQ(r.readSeq().size(), static_cast<size_t>(0));
}

TEST(record_hit_with_latency_comp_near_loop_start) {
    // Primera pasada: el tick compensado negativo no hay "final de bucle anterior": va al 0.
    {
        Rig r;
        startRecording(r);
        r.eng.setLatencyCompensationMs(10.0);  // 19,2 ticks
        hitAt(r, 100, 3, 100);                 // 4 ticks - 19,2 = -15,2
        r.run(1000);
        r.eng.stop();
        const auto s = r.readSeq();
        CHECK_EQ(s.size(), static_cast<size_t>(1));
        if (s.size() == 1) CHECK_EQ(s[0].tick, 0u);
    }
    // Pasadas siguientes: ya hay un final de bucle anterior, el golpe se envuelve (no se pierde).
    {
        Rig r;
        startRecording(r);
        r.eng.setLatencyCompensationMs(10.0);
        hitAt(r, 192000 + 100, 3, 100);  // bucle de 2 compases = 192000 muestras
        r.run(1000);
        r.eng.stop();
        const auto s = r.readSeq();
        CHECK_EQ(s.size(), static_cast<size_t>(1));
        if (s.size() == 1) CHECK_EQ(s[0].tick, 7680u - 15u);
    }
}

TEST(record_hit_at_sequence_change_goes_to_new_sequence_tick_0) {
    // A) golpe unos ms antes del cambio de secuencia: pertenece a la nueva, en su tick 0.
    {
        Rig r;
        startRecording(r);
        r.eng.selectSequence(1);  // NEXT: cambia al acabar el bucle (192000 muestras)
        hitAt(r, 192000 - 960, 3, 100);  // 20 ms = 38 ticks antes
        r.runTo(192000 + 3000, 1000);
        r.eng.stop();
        const auto n = readSeqOf(r, 1);
        const auto o = readSeqOf(r, 0);
        CHECK_EQ(n.size(), static_cast<size_t>(1));
        if (n.size() == 1) CHECK_EQ(n[0].tick, 0u);
        CHECK_EQ(o.size(), static_cast<size_t>(0));
        CHECK_EQ(r.frames(Engine::HookKind::NoteOn, 3).size(), static_cast<size_t>(1));
    }
    // B) golpe justo despues del cambio con compensacion de latencia (tick negativo): tick 0 de la nueva.
    {
        Rig r;
        startRecording(r);
        r.eng.setLatencyCompensationMs(10.0);
        r.eng.selectSequence(1);
        hitAt(r, 192000 + 100, 3, 100);
        r.run(3000);
        r.eng.stop();
        const auto n = readSeqOf(r, 1);
        CHECK_EQ(n.size(), static_cast<size_t>(1));
        if (n.size() == 1) CHECK_EQ(n[0].tick, 0u);
    }
    // C) sin cambio de secuencia el golpe de antes del final del bucle se queda al final (no se mueve).
    {
        Rig r;
        startRecording(r);
        hitAt(r, 192000 - 960, 3, 100);
        r.runTo(192000 + 3000, 1000);
        r.eng.stop();
        const auto o = readSeqOf(r, 0);
        CHECK_EQ(o.size(), static_cast<size_t>(1));
        if (o.size() == 1) CHECK_EQ(o[0].tick, 7680u - 38u);
    }
}

TEST(timing_res_96_rounds_recorded_ticks_to_multiples_of_10) {
    const int64_t frames[] = {10123, 10130, 20001, 30007, 40013};  // 0,04 ticks por muestra
    const uint32_t want960[] = {405, 405, 800, 1200, 1601};          // 404,92; 405,2; 800,04; 1200,28; 1600,52
    const uint32_t want96[] = {400, 410, 800, 1200, 1600};
    for (int res : {960, 96}) {
        Rig r;
        r.eng.setTimingRes(res);
        startRecording(r);
        r.eng.setLengthBars(4);
        for (size_t i = 0; i < 5; ++i) hitAt(r, frames[i], static_cast<int>(i), 100);
        r.run(500);
        r.eng.stop();
        const auto sq = r.readSeq();
        CHECK_EQ(sq.size(), static_cast<size_t>(5));
        for (const SeqEvent& e : sq) {
            const uint32_t w = (res == 96 ? want96 : want960)[e.slot];
            CHECK_EQ(e.tick, w);
            if (res == 96) CHECK_EQ(e.tick % 10u, 0u);
        }
    }
    // Con quantize + swing la posicion final tambien cae en la rejilla de 10 ticks (swing 60 %: 288 -> 290)
    {
        Rig r;
        r.eng.setTimingRes(96);
        r.eng.setQuantize(true, Grid::Q16);
        r.eng.setSwing(60.0f);
        startRecording(r);
        hitAt(r, 6000, 1, 100);  // tick 240 exacto (paso impar con swing: 240 + 0,2*240 = 288)
        r.run(500);
        r.eng.stop();
        const auto sq = r.readSeq();
        CHECK_EQ(sq.size(), static_cast<size_t>(1));
        if (sq.size() == 1) CHECK_EQ(sq[0].tick % 10u, 0u);
    }
    // Volver a 960 deja de redondear; prepare() devuelve a 960
    {
        Rig r;
        r.eng.setTimingRes(96);
        r.eng.setTimingRes(960);
        startRecording(r);
        hitAt(r, 10123, 2, 100);
        r.run(500);
        r.eng.stop();
        const auto sq = r.readSeq();
        CHECK_EQ(sq.size(), static_cast<size_t>(1));
        if (sq.size() == 1) CHECK_EQ(sq[0].tick, 405u);
    }
}

TEST(record_quantize_16_8t_and_swing) {
    {
        Rig r;
        startRecording(r);
        r.eng.setQuantize(true, Grid::Q16);  // 240 ticks
        hitAt(r, 6250, 1);                   // tick 250 -> 240
        hitAt(r, 11750, 2);                  // tick 470 -> 480
        r.run(1000);
        r.eng.stop();
        const auto s = r.readSeq();
        CHECK_EQ(s.size(), static_cast<size_t>(2));
        if (s.size() == 2) {
            CHECK_EQ(s[0].tick, 240u);
            CHECK_EQ(s[1].tick, 480u);
        }
    }
    {
        Rig r;
        startRecording(r);
        r.eng.setQuantize(true, Grid::Q8T);  // 320 ticks
        hitAt(r, 11750, 1);                  // 470 -> 320
        hitAt(r, 13000, 2);                  // 520 -> 640 (|520-640|=120 < |520-320|=200)
        r.run(1000);
        r.eng.stop();
        const auto s = r.readSeq();
        CHECK_EQ(s.size(), static_cast<size_t>(2));
        if (s.size() == 2) {
            CHECK_EQ(s[0].tick, 320u);
            CHECK_EQ(s[1].tick, 640u);
        }
    }
    {
        Rig r;  // swing 66 % en 1/16: los pasos impares se retrasan 0,32 * 240 = 76,8 ticks
        startRecording(r);
        r.eng.setQuantize(true, Grid::Q16);
        r.eng.setSwing(66.0f);
        hitAt(r, 8000, 1);   // tick 320 -> paso 1 (impar) en 316,8 -> 317
        hitAt(r, 12500, 2);  // tick 500 -> paso 2 (par) en 480
        hitAt(r, 19000, 3);  // tick 760 -> paso 3 (impar) en 720+76,8 = 796,8 -> 797 (|760-797|<|760-720|... ver abajo)
        r.run(1000);
        r.eng.stop();
        const auto s = r.readSeq();
        CHECK_EQ(s.size(), static_cast<size_t>(3));
        if (s.size() == 3) {
            CHECK_EQ(s[0].tick, 317u);
            CHECK_EQ(s[1].tick, 480u);
            // candidatos: 480, 796,8 (paso 3), 960: 760 queda a 36,8 de 796,8 y a 200 de 960
            CHECK_EQ(s[2].tick, 797u);
        }
    }
}

TEST(record_not_retriggered_in_same_pass_but_next_lap) {
    Rig r;
    startRecording(r);
    hitAt(r, 10000, 3, 100);
    r.runTo(205000, 441);
    // 1) suena al pulsar (frame 10000); 2) NO se redispara en la misma pasada; 3) sí en la
    // siguiente vuelta: 192000 + 10000.
    CHECK(r.frames(Engine::HookKind::NoteOn, 3) == v64({10000, 202000}));
}

TEST(record_noteon_pad_records_duration) {
    Rig r;
    PadParams p;
    p.mode = PadParams::NoteOn;
    r.eng.sampler().setPadParams(3, p);
    startRecording(r);
    hitAt(r, 10000, 3, 100);
    r.runTo(12400, 400);
    r.eng.padUp(3, r.at(12400));
    r.runTo(205000, 441);
    CHECK(r.frames(Engine::HookKind::NoteOff, 3).size() >= 2);
    r.eng.stop();
    const auto s = r.readSeq();
    CHECK_EQ(s.size(), static_cast<size_t>(1));
    if (s.size() == 1) CHECK_EQ(s[0].durTicks, 96u);  // 2400 muestras * 0,04
    // En la vuelta siguiente el noteOff cae a 204400.
    const auto offs = r.frames(Engine::HookKind::NoteOff, 3);
    CHECK(std::find(offs.begin(), offs.end(), 204400) != offs.end());
    CHECK(std::find(offs.begin(), offs.end(), 12400) != offs.end());
}

TEST(record_oneshot_pad_keeps_zero_duration) {
    Rig r;
    startRecording(r);
    hitAt(r, 10000, 3, 100);
    r.runTo(12400, 400);
    r.eng.padUp(3, r.at(12400));
    r.run(100);
    r.eng.stop();
    const auto s = r.readSeq();
    CHECK_EQ(s.size(), static_cast<size_t>(1));
    if (s.size() == 1) CHECK_EQ(s[0].durTicks, 0u);
}

TEST(pad_sounds_immediately_when_stopped_and_not_recorded) {
    Rig r;
    r.eng.setTempo(120.0);
    r.run(1000);
    r.eng.padDown(9, 77, r.at(1000));
    r.run(1000);
    CHECK(r.frames(Engine::HookKind::NoteOn, 9) == v64({1000}));
    CHECK_EQ(r.hitsOf(Engine::HookKind::NoteOn, 9)[0].vel, 77);
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 0u);
}

// ---------------------------------------------------------------------------
// Note repeat
// ---------------------------------------------------------------------------
TEST(note_repeat_running_6000_samples_with_pressure) {
    for (int withPressure = 0; withPressure < 2; ++withPressure) {
        Rig r;
        r.eng.setTempo(120.0);
        r.eng.setNoteRepeat(true, Grid::Q16);
        r.eng.play();
        r.runTo(1000, 1000);
        r.eng.padDown(5, 80, r.at(1000));
        r.runTo(3000, 1000);
        if (withPressure) r.eng.padPressure(5, 100);
        r.runTo(30000, 441);
        r.eng.padUp(5, r.at(30000));
        r.runTo(40000, 441);
        const auto h = r.hitsOf(Engine::HookKind::NoteOn, 5);
        // alineado al loop: tick 40 -> el primer golpe cae en el tick 240 = muestra 6000
        // padUp en la muestra 30000 se ejecuta antes que el golpe de ese instante: 4 golpes
        CHECK_EQ(h.size(), static_cast<size_t>(4));
        std::vector<int64_t> fr;
        for (const Hit& x : h) fr.push_back(x.frame);
        for (size_t i = 0; i < fr.size(); ++i) CHECK_EQ(fr[i], 6000 * static_cast<int64_t>(i + 1));
        for (const Hit& x : h) CHECK_EQ(x.vel, withPressure ? 100 : 80);
        // Soltar el pad corta el repeat.
        CHECK(r.frames(Engine::HookKind::NoteOff, 5).size() >= 1);
    }
}

TEST(note_repeat_stopped_free_clock_6000_samples) {
    Rig r;
    r.eng.setTempo(120.0);
    r.eng.setNoteRepeat(true, Grid::Q16);
    r.runTo(1000, 1000);
    r.eng.padDown(5, 80, r.at(1000));
    r.runTo(3000, 1000);
    r.eng.padPressure(5, 100);
    r.runTo(26000, 333);
    r.eng.padUp(5, r.at(26000));
    r.runTo(40000, 333);
    const auto h = r.hitsOf(Engine::HookKind::NoteOn, 5);
    // El reloj libre arranca en el primer pad: 1000, 7000, 13000, 19000, 25000
    CHECK_EQ(h.size(), static_cast<size_t>(5));
    for (size_t i = 0; i < h.size(); ++i) CHECK_EQ(h[i].frame, 1000 + 6000 * static_cast<int64_t>(i));
    if (h.size() == 5) {
        CHECK_EQ(h[0].vel, 80);  // sin presión previa: velocity inicial
        CHECK_EQ(h[1].vel, 100);
        CHECK_EQ(h[4].vel, 100);
    }
    // Nada se grabó (parado).
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 0u);
}

TEST(note_repeat_is_recorded_when_recording) {
    Rig r;
    startRecording(r);
    r.eng.setNoteRepeat(true, Grid::Q16);
    r.runTo(100, 100);
    r.eng.padDown(4, 90, r.at(100));
    r.runTo(30000, 441);
    r.eng.padUp(4, r.at(30000));
    r.run(100);
    r.eng.stop();
    const auto s = r.readSeq();
    // golpes en los ticks 240, 480, 720, 960 (muestras 6000..24000); el de 30000 lo gana el padUp
    CHECK_EQ(s.size(), static_cast<size_t>(4));
    for (size_t i = 0; i < s.size(); ++i) CHECK_EQ(s[i].tick, 240u * (static_cast<uint32_t>(i) + 1));
}

// ---------------------------------------------------------------------------
// Cuenta previa y metrónomo
// ---------------------------------------------------------------------------
TEST(countin_four_clicks_then_record_and_count_in_hits_not_recorded) {
    Rig r;
    r.capture = true;
    r.eng.setTempo(120.0);
    r.eng.setMetronome(false, true);  // sin click durante grabación; cuenta previa sí
    r.eng.setRecordArmed(true);
    r.eng.play();
    r.runTo(50000, 441);
    CHECK(r.eng.snapshotStatus().transport == Transport::CountIn);
    CHECK_EQ(r.eng.snapshotStatus().countInBeat, 3u);  // 50000/24000 = 2,08 -> tiempo 3
    r.eng.padDown(6, 100, r.at(50000));  // durante la cuenta previa
    r.runTo(100000, 441);
    // 4 clicks exactos: compás completo = 96000 muestras
    CHECK(r.frames(Engine::HookKind::Click) == v64({0, 24000, 48000, 72000}));
    CHECK(r.eng.snapshotStatus().transport == Transport::Recording);
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 0u);  // el golpe de la cuenta previa no se grabó
    CHECK(r.frames(Engine::HookKind::NoteOn, 6) == v64({50000}));  // pero sí sonó
    // acento solo en el primero
    CHECK_EQ(r.hits[0].kind == Engine::HookKind::Click ? r.hits[0].slot : -1, 1);
    int accents = 0;
    for (const Hit& h : r.hits)
        if (h.kind == Engine::HookKind::Click && h.slot == 1) ++accents;
    CHECK_EQ(accents, 1);
    // el click se oye: nivel ~ -12 dBFS
    float pk = 0.0f;
    for (size_t i = 0; i < 720; ++i) pk = std::max(pk, std::fabs(r.audioL[i]));
    CHECK(pk > 0.2f && pk <= 0.26f);
    // Tras la cuenta previa se graba, con tick relativo al inicio (96000 -> tick 0)
    hitAt(r, 100000, 6);
    r.run(1000);
    r.eng.stop();
    const auto s = r.readSeq();
    CHECK_EQ(s.size(), static_cast<size_t>(1));
    if (s.size() == 1) CHECK_EQ(s[0].tick, 160u);
    CHECK_EQ(r.frames(Engine::HookKind::Click).size(), static_cast<size_t>(4));
}

TEST(metronome_click_modes_off_reconly_always) {
    // RecOnly: sin click al reproducir; click al pasar a grabar (en el siguiente tiempo).
    {
        Rig r;
        r.eng.setTempo(120.0);
        r.eng.setMetronome(ClickMode::RecOnly, false);
        r.eng.play();
        r.runTo(60000, 441);
        CHECK_EQ(r.frames(Engine::HookKind::Click).size(), static_cast<size_t>(0));
        CHECK(r.eng.snapshotStatus().clickMode == ClickMode::RecOnly);
        r.eng.setRecordArmed(true);  // en marcha: Playing -> Recording
        r.run(441);
        CHECK(r.eng.snapshotStatus().transport == Transport::Recording);
        r.runTo(130000, 441);
        CHECK(r.frames(Engine::HookKind::Click) == v64({72000, 96000, 120000}));
        r.eng.setRecordArmed(false);  // vuelve a Playing: se acaban los clicks
        r.run(441);
        const size_t n = r.frames(Engine::HookKind::Click).size();
        r.runTo(250000, 441);
        CHECK_EQ(r.frames(Engine::HookKind::Click).size(), n);
    }
    // Always: click tanto al reproducir como al grabar.
    {
        Rig r;
        r.eng.setTempo(120.0);
        r.eng.setMetronome(ClickMode::Always, false);
        r.eng.play();
        r.runTo(60000, 441);
        CHECK(r.frames(Engine::HookKind::Click) == v64({0, 24000, 48000}));
        r.eng.setRecordArmed(true);
        r.run(441);
        r.runTo(100000, 441);
        CHECK(r.frames(Engine::HookKind::Click) == v64({0, 24000, 48000, 72000, 96000}));
        CHECK(r.eng.snapshotStatus().clickMode == ClickMode::Always);
    }
    // Off con cuenta previa: 4 clicks de la cuenta y ninguno después, ni grabando.
    {
        Rig r;
        r.eng.setTempo(120.0);
        r.eng.setMetronome(ClickMode::Off, true);
        r.eng.setRecordArmed(true);
        r.eng.play();
        r.runTo(250000, 441);
        CHECK(r.eng.snapshotStatus().transport == Transport::Recording);
        CHECK(r.frames(Engine::HookKind::Click) == v64({0, 24000, 48000, 72000}));
        CHECK(r.eng.snapshotStatus().clickMode == ClickMode::Off);
    }
    // RecOnly con cuenta previa: cuenta + clicks grabando.
    {
        Rig r;
        r.eng.setTempo(120.0);
        r.eng.setMetronome(ClickMode::RecOnly, true);
        r.eng.setRecordArmed(true);
        r.eng.play();
        r.runTo(130000, 441);
        CHECK(r.frames(Engine::HookKind::Click) == v64({0, 24000, 48000, 72000, 96000, 120000}));
    }
}

TEST(metronome_click_pitch_and_accent_while_playing) {
    Rig r;
    r.capture = true;
    r.eng.setTempo(120.0);
    r.eng.setMetronome(true, false);
    r.eng.play();
    r.runTo(100000, 441);
    const auto c = r.frames(Engine::HookKind::Click);
    CHECK(c == v64({0, 24000, 48000, 72000, 96000}));
    CHECK_EQ(r.hits[0].slot, 1);
    CHECK_EQ(r.hits[1].slot, 0);
    CHECK_EQ(r.hits[4].slot, 1);  // tiempo 1 del compás siguiente
    auto crossings = [&](size_t from) {
        int n = 0;
        for (size_t i = from + 1; i < from + 720; ++i)
            if ((r.audioL[i - 1] < 0.0f) != (r.audioL[i] < 0.0f)) ++n;
        return n;
    };
    CHECK_NEAR(crossings(0), 45, 3);      // 1500 Hz durante 15 ms
    CHECK_NEAR(crossings(24000), 30, 3);  // 1000 Hz
}

// ---------------------------------------------------------------------------
// Erase, undo, capacidad
// ---------------------------------------------------------------------------
TEST(erase_only_held_slot_in_traversed_span) {
    Rig r;
    r.eng.setTempo(120.0);
    std::vector<SeqEvent> evs;
    for (uint32_t b = 0; b < 8; ++b) {
        evs.push_back(ev(b * 960, 1));
        evs.push_back(ev(b * 960, 2));
    }
    r.eng.loadSequence(evs.data(), evs.size());
    r.eng.play();
    r.runTo(30000, 441);  // tick 1200
    r.eng.setErase(true);
    r.eng.padDown(1, 100, r.at(30000));
    r.runTo(82000, 441);  // tick 3280: pasan los ticks 1920 y 2880
    r.eng.setErase(false);
    r.eng.padUp(1, r.at(82000));
    r.runTo(110000, 441);
    CHECK(r.frames(Engine::HookKind::NoteOn, 1) == v64({0, 24000, 96000}));  // 0, 960, 3840
    CHECK_EQ(r.frames(Engine::HookKind::NoteOn, 2).size(), static_cast<size_t>(5));  // ticks 0..3840 intactos
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 14u);
    CHECK(r.eng.snapshotStatus().undoAvailable);
    // El pad en erase no sonó.
    for (const Hit& h : r.hitsOf(Engine::HookKind::NoteOn, 1)) CHECK(h.frame != 30000);
    // undo restaura (los eventos borrados son solo del slot 1)
    r.eng.stop();
    r.eng.undo();
    r.run(64);
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 16u);
}

TEST(undo_redo_pass_and_clear) {
    Rig r;
    startRecording(r);
    hitAt(r, 1000, 1);
    hitAt(r, 2000, 2);
    hitAt(r, 3000, 3);
    r.runTo(10000, 1000);
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 3u);
    // Segunda pasada: una nota más
    r.runTo(192000 + 500, 1000);
    hitAt(r, 192000 + 600, 4);
    r.run(1000);
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 4u);
    r.eng.undo();  // deshace SOLO la segunda pasada
    r.run(64);
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 3u);
    r.eng.redo();
    r.run(64);
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 4u);
    r.eng.clearSequence();
    r.run(64);
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 0u);
    CHECK(r.eng.snapshotStatus().undoAvailable);
    r.eng.undo();
    r.run(64);
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 4u);
    r.eng.redo();
    r.run(64);
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 0u);
}

TEST(slot_mute_silences_live_sequence_repeat_and_recording) {
    Rig r;
    r.eng.setTempo(120.0);
    const std::vector<SeqEvent> evs = {ev(0, 1), ev(960, 1), ev(0, 2)};
    r.eng.loadSequence(evs.data(), evs.size());
    r.eng.setSlotMute(1, true);
    r.eng.play();
    r.runTo(60000, 441);  // pasa el tick 960 (24000) del slot 1
    CHECK(r.eng.slotMuted(1));
    CHECK(!r.eng.slotMuted(2));
    CHECK(r.frames(Engine::HookKind::NoteOn, 1).empty());     // secuencia silenciada
    CHECK(!r.frames(Engine::HookKind::NoteOn, 2).empty());    // el resto suena
    // En vivo
    r.eng.padDown(1, 100, r.at(r.frame));
    r.run(441);
    r.eng.padUp(1, r.at(r.frame));
    r.run(441);
    CHECK(r.frames(Engine::HookKind::NoteOn, 1).empty());
    // Repeat
    r.eng.stop();
    r.eng.setNoteRepeat(true, Grid::Q16);
    r.eng.padDown(1, 100, r.at(r.frame));
    r.runTo(r.frame + 12000, 441);
    r.eng.padUp(1, r.at(r.frame));
    r.run(441);
    CHECK(r.frames(Engine::HookKind::NoteOn, 1).empty());
    r.eng.setNoteRepeat(false, Grid::Q16);
    // Sin grabar los golpes silenciados
    r.eng.playFromStart();
    r.eng.setRecordArmed(true);
    r.run(441);
    r.eng.padDown(1, 100, r.at(r.frame));
    r.run(441);
    r.eng.padUp(1, r.at(r.frame));
    r.run(441);
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 3u);  // los 3 de la secuencia, ninguno nuevo
    // Quitar el mute: vuelve a sonar y a grabarse
    r.eng.setSlotMute(1, false);
    r.run(64);
    CHECK(!r.eng.slotMuted(1));
    r.eng.padDown(1, 100, r.at(r.frame));
    r.run(441);
    CHECK(!r.frames(Engine::HookKind::NoteOn, 1).empty());
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 4u);
}

TEST(locate_moves_playhead_without_stopping) {
    Rig r;
    r.eng.setTempo(120.0);
    r.eng.play();
    r.runTo(30000, 441);  // tick ~1200
    CHECK(r.eng.snapshotStatus().tick > 1000u);
    r.eng.locate(0);
    r.run(100);
    CHECK(r.eng.snapshotStatus().transport == Transport::Playing);
    CHECK(r.eng.snapshotStatus().tick < 10u);
    r.eng.locate(3840);  // un compas
    r.run(100);
    CHECK(r.eng.snapshotStatus().tick >= 3840u && r.eng.snapshotStatus().tick < 3850u);
    r.eng.locate(999999);  // se limita al loop
    r.run(10);
    CHECK(r.eng.snapshotStatus().tick < 2u * kTicksPerBar);
    // Parado: mueve el cabezal sin arrancar
    r.eng.stop();
    r.eng.locate(960);
    r.run(10);
    CHECK(r.eng.snapshotStatus().transport == Transport::Stopped);
    CHECK_EQ(r.eng.snapshotStatus().tick, 960u);
}

TEST(erase_slot_removes_events_with_undo) {
    Rig r;
    const std::vector<SeqEvent> evs = {ev(0, 1), ev(960, 2), ev(1920, 1), ev(2880, 3)};
    r.eng.loadSequence(evs.data(), evs.size());
    r.run(64);
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 4u);
    r.eng.eraseSlot(1);
    r.run(64);
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 2u);
    r.eng.eraseSlot(9);  // sin eventos: no cambia nada
    r.run(64);
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 2u);
    r.eng.undo();
    r.run(64);
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 4u);
}

TEST(undo_without_snapshot_is_noop) {
    Rig r;
    r.eng.undo();
    r.run(64);
    CHECK(!r.eng.snapshotStatus().undoAvailable);
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 0u);
}

TEST(multi_level_undo_redo_16_levels) {
    Rig r;
    // 20 operaciones: la i deja i eventos en la secuencia (cada una guarda un snapshot de undo).
    for (uint32_t i = 1; i <= 20; ++i) {
        std::vector<SeqEvent> evs;
        for (uint32_t k = 0; k < i; ++k) evs.push_back(ev(k * 10, 1));
        CHECK(r.eng.loadSequence(evs.data(), evs.size()));
        r.run(64);
        CHECK_EQ(r.eng.snapshotStatus().eventCount, i);
    }
    auto st = r.eng.snapshotStatus();
    CHECK_EQ(st.undoDepth, 16);  // de 20 snapshots solo se conservan los 16 mas recientes
    CHECK_EQ(st.redoDepth, 0);
    CHECK(st.undoAvailable);
    for (int i = 1; i <= 16; ++i) {  // restauran en orden inverso
        r.eng.undo();
        r.run(64);
        st = r.eng.snapshotStatus();
        CHECK_EQ(st.eventCount, static_cast<uint32_t>(20 - i));
        CHECK_EQ(st.undoDepth, 16 - i);
        CHECK_EQ(st.redoDepth, i);
    }
    r.eng.undo();  // el 17: no hay mas niveles
    r.run(64);
    st = r.eng.snapshotStatus();
    CHECK_EQ(st.eventCount, 4u);
    CHECK_EQ(st.undoDepth, 0);
    CHECK_EQ(st.redoDepth, 16);
    CHECK(!st.undoAvailable);
    for (uint32_t i = 1; i <= 3; ++i) {  // redo rehace en orden
        r.eng.redo();
        r.run(64);
        CHECK_EQ(r.eng.snapshotStatus().eventCount, 4u + i);
    }
    CHECK_EQ(r.eng.snapshotStatus().undoDepth, 3);
    CHECK_EQ(r.eng.snapshotStatus().redoDepth, 13);
    // Un cambio nuevo vacia la pila de redo
    const std::vector<SeqEvent> two = {ev(0, 1), ev(100, 2)};
    CHECK(r.eng.loadSequence(two.data(), two.size()));
    r.run(64);
    st = r.eng.snapshotStatus();
    CHECK_EQ(st.eventCount, 2u);
    CHECK_EQ(st.redoDepth, 0);
    CHECK_EQ(st.undoDepth, 4);
    r.eng.redo();  // nada que rehacer
    r.run(64);
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 2u);
    CHECK_EQ(r.eng.snapshotStatus().undoDepth, 4);
}

TEST(undo_levels_one_snapshot_per_pass_erase_slot_and_clear) {
    Rig r;
    startRecording(r);
    hitAt(r, 1000, 1);
    hitAt(r, 2000, 2);
    hitAt(r, 3000, 3);
    r.runTo(10000, 1000);
    CHECK_EQ(r.eng.snapshotStatus().undoDepth, 1);  // una sola pasada = un snapshot
    r.runTo(192000 + 500, 1000);
    hitAt(r, 192000 + 600, 4);
    hitAt(r, 192000 + 2600, 5);
    r.run(1000);
    CHECK_EQ(r.eng.snapshotStatus().undoDepth, 2);  // la segunda pasada, otro (aunque anada 2 notas)
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 5u);
    r.eng.stop();
    r.eng.eraseSlot(2);
    r.run(64);
    CHECK_EQ(r.eng.snapshotStatus().undoDepth, 3);
    r.eng.eraseSlot(99);  // sin eventos: no guarda snapshot
    r.run(64);
    CHECK_EQ(r.eng.snapshotStatus().undoDepth, 3);
    r.eng.clearSequence();
    r.run(64);
    CHECK_EQ(r.eng.snapshotStatus().undoDepth, 4);
    r.eng.clearSequence();  // ya vacia: no guarda snapshot
    r.run(64);
    CHECK_EQ(r.eng.snapshotStatus().undoDepth, 4);
    for (int i = 0; i < 4; ++i) r.eng.undo();
    r.run(64);
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 0u);  // el primer snapshot (secuencia vacia)
    CHECK_EQ(r.eng.snapshotStatus().redoDepth, 4);
}

TEST(hit_mods_are_recorded_replayed_clamped_and_kept_by_note_repeat) {
    Rig r;
    r.eng.sampler().setSample(1, impulse());
    r.eng.sampler().setSample(2, impulse());
    startRecording(r);
    HitMods m;
    m.tune = -5;
    m.cutoff = 120;
    m.length = 77;
    r.runTo(10000, 1000);
    r.eng.padDown(1, 100, m, r.at(10000));
    r.run(1000);
    r.eng.padUp(1, r.at(r.frame));
    r.runTo(20000, 1000);
    r.eng.padDown(2, 90, r.at(20000));  // sin modificadores
    r.run(1000);
    // En vivo suena con los modificadores del golpe
    CHECK_EQ(r.modHits.size(), static_cast<size_t>(2));
    if (r.modHits.size() == 2) {
        CHECK_EQ(r.modHits[0].slot, 1);
        CHECK_EQ(r.modHits[0].frame, 10000);
        CHECK(r.modHits[0].m.tune == -5 && r.modHits[0].m.cutoff == 120 && r.modHits[0].m.length == 77);
        CHECK(r.modHits[1].m.tune == 0 && r.modHits[1].m.cutoff == 0 && r.modHits[1].m.length == 0);
    }
    // Y se graban con el evento
    r.eng.stop();
    const auto seq = r.readSeq();
    CHECK_EQ(seq.size(), static_cast<size_t>(2));
    if (seq.size() == 2) {
        CHECK(seq[0].slot == 1 && seq[0].tune == -5 && seq[0].cutoff == 120 && seq[0].length == 77);
        CHECK(seq[1].slot == 2 && seq[1].tune == 0 && seq[1].cutoff == 0 && seq[1].length == 0);
    }
    // La reproduccion usa los mismos modificadores
    r.eng.setRecordArmed(false);
    r.eng.playFromStart();
    r.modHits.clear();
    r.runTo(r.frame + 40000, 441);
    int seen = 0;
    for (const auto& h : r.modHits) {
        if (h.slot == 1) {
            ++seen;
            CHECK(h.m.tune == -5 && h.m.cutoff == 120 && h.m.length == 77);
        } else if (h.slot == 2) {
            CHECK(h.m.tune == 0 && h.m.cutoff == 0 && h.m.length == 0);
        }
    }
    CHECK(seen >= 1);
    // Los modificadores de tune se limitan a +-48 (kMaxHitTune)
    r.eng.stop();
    r.modHits.clear();
    HitMods big;
    big.tune = 99;
    r.eng.padDown(1, 100, big, r.at(r.frame));
    big.tune = -99;
    r.eng.padDown(1, 100, big, r.at(r.frame));
    big.tune = -40;
    r.eng.padDown(1, 100, big, r.at(r.frame));
    r.run(256);
    CHECK_EQ(r.modHits.size(), static_cast<size_t>(3));
    if (r.modHits.size() == 3) {
        CHECK_EQ(r.modHits[0].m.tune, 48);
        CHECK_EQ(r.modHits[1].m.tune, -48);
        CHECK_EQ(r.modHits[2].m.tune, -40);
    }
}

TEST(note_repeat_uses_the_mods_of_the_hit_that_started_it) {
    Rig r;
    r.eng.sampler().setSample(1, impulse());
    r.eng.sampler().setSample(2, impulse());
    startRecording(r);
    r.eng.setNoteRepeat(true, Grid::Q16);
    HitMods m;
    m.tune = 7;
    m.cutoff = 200;
    m.length = 30;
    r.runTo(1000, 500);
    r.eng.padDown(1, 100, m, r.at(1000));
    r.runTo(40000, 441);
    r.eng.padUp(1, r.at(r.frame));
    r.eng.padDown(2, 100, r.at(r.frame));  // otro pad sin modificadores
    r.runTo(r.frame + 20000, 441);
    r.eng.padUp(2, r.at(r.frame));
    r.run(441);
    int n1 = 0, n2 = 0;
    for (const auto& h : r.modHits) {
        if (h.slot == 1) {
            ++n1;
            CHECK(h.m.tune == 7 && h.m.cutoff == 200 && h.m.length == 30);
        } else if (h.slot == 2) {
            ++n2;
            CHECK(h.m.tune == 0 && h.m.cutoff == 0 && h.m.length == 0);
        }
    }
    CHECK(n1 >= 4);
    CHECK(n2 >= 2);
    r.eng.stop();
    const auto seq = r.readSeq();  // los golpes del repeat se graban con los modificadores
    int rec1 = 0;
    for (const auto& e : seq)
        if (e.slot == 1) {
            ++rec1;
            CHECK(e.tune == 7 && e.cutoff == 200 && e.length == 30);
        }
    CHECK(rec1 >= 4);
}

TEST(engine_capacity_overflow_is_dropped_and_reported) {
    Rig r;
    r.recordHits = false;
    r.eng.setLengthBars(8);
    r.eng.setTempo(300.0);
    r.eng.setNoteRepeat(true, Grid::Q32T);
    r.eng.setRecordArmed(true);
    r.eng.play();
    r.run(64);
    for (int s = 0; s < 16; ++s) r.eng.padDown(s, 100, r.at(r.frame));
    r.runTo(650000, 4096);  // 8 compases a 300 BPM = 307200 muestras; 2+ vueltas
    const EngineStatus st = r.eng.snapshotStatus();
    CHECK_EQ(st.eventCount, 8192u);
    CHECK(st.droppedEvents > 0);
    r.eng.stop();
    const auto s = r.readSeq();
    CHECK_EQ(s.size(), static_cast<size_t>(8192));
    bool sorted = true;
    for (size_t i = 1; i < s.size(); ++i)
        if (s[i].tick < s[i - 1].tick) sorted = false;
    CHECK(sorted);
}

// ---------------------------------------------------------------------------
// tapTempo, export
// ---------------------------------------------------------------------------
TEST(tap_tempo) {
    Rig r;
    const int64_t ms = 1000000LL;
    for (int i = 0; i < 4; ++i) r.eng.tapTempo(10000 * ms + i * 500 * ms);
    r.run(64);
    CHECK_NEAR(r.eng.snapshotStatus().tempo, 120.0, 1e-6);
    // Pasan más de 2 s: se reinicia la serie (no se promedia con los intervalos viejos).
    r.eng.tapTempo(14000 * ms);
    r.eng.tapTempo(14400 * ms);
    r.run(64);
    CHECK_NEAR(r.eng.snapshotStatus().tempo, 150.0, 1e-6);
    // Un solo golpe nuevo no cambia nada.
    r.eng.tapTempo(30000 * ms);
    r.run(64);
    CHECK_NEAR(r.eng.snapshotStatus().tempo, 150.0, 1e-6);
    // Límites 30..300
    r.eng.setTempo(1000.0);
    r.run(64);
    CHECK_NEAR(r.eng.snapshotStatus().tempo, 300.0, 1e-9);
    r.eng.setTempo(1.0);
    r.run(64);
    CHECK_NEAR(r.eng.snapshotStatus().tempo, 30.0, 1e-9);
}

TEST(copy_sequence_protocol_and_timeout) {
    Rig r;
    std::vector<SeqEvent> out;
    out.push_back(ev(1, 1));
    // Sin hilo de audio: vence el timeout y `out` no se toca.
    const auto t0 = std::chrono::steady_clock::now();
    CHECK(!r.eng.copySequence(out, 30));
    const auto dt = std::chrono::steady_clock::now() - t0;
    CHECK(dt >= std::chrono::milliseconds(25));
    CHECK_EQ(out.size(), static_cast<size_t>(1));
    // Con audio en otro hilo.
    const SeqEvent evs[3] = {ev(5, 1, 90, 7), ev(10, 2), ev(10, 3)};
    CHECK(r.eng.loadSequence(evs, 3));
    r.run(64);
    const auto got = r.readSeq();
    CHECK_EQ(got.size(), static_cast<size_t>(3));
    if (got.size() == 3) {
        CHECK_EQ(got[0].tick, 5u);
        CHECK_EQ(got[0].vel, 90);
        CHECK_EQ(got[0].durTicks, 7u);
        CHECK_EQ(got[2].slot, 3);
    }
}

// ---------------------------------------------------------------------------
// Cero reservas en process
// ---------------------------------------------------------------------------
TEST(process_does_not_allocate_with_everything_active) {
    Rig r;
    r.recordHits = false;
    r.eng.setHook(nullptr, nullptr);
    for (int i = 0; i < 4; ++i) r.eng.sampler().setSample(i, makeConst(kSr, 0.1f));
    PadParams p;
    p.mode = PadParams::NoteOn;
    r.eng.sampler().setPadParams(1, p);
    PadParams pf;  // filtro con envolvente en los pads 0, 2 y 3
    pf.filterType = FilterType::LP;
    pf.cutoffHz = 900.0f;
    pf.reso = 0.8f;
    pf.filterEnvAmt = 2.0f;
    for (int i : {0, 2, 3}) r.eng.sampler().setPadParams(i, pf);
    std::vector<SeqEvent> evs;
    for (uint32_t i = 0; i < 64; ++i) {
        evs.push_back(ev(i * 120, static_cast<int>(i % 4), 100, i % 3 ? 0 : 200));
        if (i % 5 == 0) {  // algunos golpes con modificadores
            evs.back().tune = static_cast<int8_t>(static_cast<int>(i % 7) - 3);
            evs.back().cutoff = static_cast<uint8_t>(40 + i);
            evs.back().length = static_cast<uint8_t>(20 + i);
        }
    }
    r.run(256);  // calentamiento
    r.eng.loadSequence(evs.data(), evs.size());
    r.run(256);

    g_allocCount = 0;
    g_freeCount = 0;
    g_countAllocs = true;
    r.eng.setTempo(140.0);
    r.eng.setQuantize(true, Grid::Q16);
    r.eng.setSwing(60.0f);
    r.eng.setTimingRes(96);  // maquina de muestreo y Res 96 activas durante todo el recorrido
    {
        MachineParams mp = machinePreset(1).p;
        mp.aa = true;
        mp.dither = true;
        r.eng.sampler().setMachine(mp);
        PadParams pm = pf;
        pm.machine = 2;
        r.eng.sampler().setPadParams(3, pm);
        pm.machine = kMachineCustom;
        r.eng.sampler().setPadParams(2, pm);
    }
    r.eng.setMetronome(true, true);
    r.eng.setLatencyCompensationMs(5.0);
    r.eng.setRecordArmed(true);
    r.eng.play();
    for (int b = 0; b < 40; ++b) r.run(512);  // cuenta previa + grabación
    r.eng.padDown(0, 100, r.at(r.frame));
    r.eng.padDown(1, 90, r.at(r.frame));
    r.run(300);
    r.eng.padUp(1, r.at(r.frame));
    r.run(300);
    {
        HitMods hm;
        hm.tune = 3;
        hm.cutoff = 150;
        hm.length = 90;
        r.eng.padDown(3, 100, hm, r.at(r.frame));
        r.eng.setSlotPitchBend(3, 1.5f);
        r.run(300);
        r.eng.setSlotPitchBend(3, 0.0f);
        r.eng.padUp(3, r.at(r.frame));
        r.run(300);
    }
    r.eng.setNoteRepeat(true, Grid::Q32);
    r.eng.padDown(2, 100, r.at(r.frame));
    r.eng.padPressure(2, 110);
    for (int b = 0; b < 100; ++b) r.run(128);
    r.eng.padUp(2, r.at(r.frame));
    r.eng.setNoteRepeat(false, Grid::Q16);
    r.eng.setErase(true);
    r.eng.padDown(0, 100, r.at(r.frame));
    for (int b = 0; b < 100; ++b) r.run(512);
    r.eng.setErase(false);
    r.eng.padUp(0, r.at(r.frame));
    r.eng.undo();
    r.run(256);
    r.eng.undo();
    r.run(256);
    r.eng.redo();
    r.run(256);
    r.eng.tapTempo(5000000000LL);
    r.eng.tapTempo(5500000000LL);
    r.eng.clearSequence();
    r.run(256);
    r.eng.undo();
    r.eng.loadSequence(evs.data(), evs.size());
    r.run(256);
    r.eng.stop();
    r.eng.stopAndRewind();
    r.eng.allNotesOff();
    r.run(256);
    r.eng.playFromStart();
    r.run(256);
    (void)r.eng.snapshotStatus();
    g_countAllocs = false;
    CHECK_EQ(g_allocCount.load(), 0L);
    CHECK_EQ(g_freeCount.load(), 0L);
    r.eng.sampler().collectGarbage();
}

TEST(trigger_count_increments_on_sequence_pad_and_repeat) {
    Rig r;
    r.eng.sampler().setSample(0, impulse());
    r.eng.setTempo(120.0);
    CHECK_EQ(r.eng.triggerCount(0), 0u);
    CHECK_EQ(r.eng.triggerCount(5), 0u);
    CHECK_EQ(r.eng.triggerCount(-1), 0u);
    CHECK_EQ(r.eng.triggerCount(kSlots), 0u);
    // Secuencia: 3 eventos del slot 0 en el primer segundo.
    const SeqEvent evs[3] = {ev(0, 0), ev(960, 0), ev(1920, 0)};
    CHECK(r.eng.loadSequence(evs, 3));
    r.eng.play();
    r.runTo(60000);  // 1.25 s: los 3 eventos (0, 0.5 s, 1.0 s)
    CHECK_EQ(r.eng.triggerCount(0), 3u);
    CHECK_EQ(r.eng.triggerCount(1), 0u);
    r.eng.stop();
    r.run(128);
    // Pad golpeado a mano (parado): cuenta en su slot.
    r.eng.padDown(7, 100, r.at(r.frame));
    r.run(128);
    r.eng.padUp(7, r.at(r.frame));
    r.run(128);
    CHECK_EQ(r.eng.triggerCount(7), 1u);
    CHECK_EQ(r.eng.triggerCount(0), 3u);
    // Note repeat parado (reloj libre, 1/16 a 120 BPM = 6000 muestras): varios golpes.
    r.eng.setNoteRepeat(true, Grid::Q16);
    r.eng.padDown(9, 100, r.at(r.frame));
    r.runTo(r.frame + 13000);
    r.eng.padUp(9, r.at(r.frame));
    r.run(128);
    CHECK(r.eng.triggerCount(9) >= 3u);
}

// ---------------------------------------------------------------------------
// Rendimiento
// ---------------------------------------------------------------------------
TEST(perf_32_voices_dense_sequence) {
    Rig r;
    r.recordHits = false;
    r.eng.setHook(nullptr, nullptr);
    auto s = std::make_shared<Sample>();
    s->name = "perf";
    s->channels = 2;
    s->sampleRate = 44100;
    const size_t n = 44100u * 14u;
    s->data.resize(n * 2);
    for (size_t i = 0; i < n; ++i) {
        s->data[2 * i] = 0.01f * std::sin(static_cast<float>(i) * 0.05f);
        s->data[2 * i + 1] = 0.01f * std::sin(static_cast<float>(i) * 0.031f);
    }
    std::shared_ptr<const Sample> cs = s;
    for (int i = 0; i < 16; ++i) {
        r.eng.sampler().setSample(i, cs);
        PadParams p;
        p.tuneSemis = 0.1f * static_cast<float>(i);
        r.eng.sampler().setPadParams(i, p);
    }
    // 1/32 (120 ticks) en 16 slots durante 2 compases = 64 pasos * 16 = 1024 eventos
    std::vector<SeqEvent> evs;
    for (uint32_t step = 0; step < 64; ++step)
        for (int slot = 0; slot < 16; ++slot) evs.push_back(ev(step * 120, slot, 100));
    r.eng.setTempo(300.0);  // el peor caso: 4 veces más golpes por segundo que a 75 BPM
    r.eng.loadSequence(evs.data(), evs.size());
    r.eng.play();
    r.run(128);
    const int blocks = (10 * kSr) / 128;
    const auto t0 = std::chrono::steady_clock::now();
    float sink = 0.0f;
    for (int b = 0; b < blocks; ++b) {
        r.run(128);
        sink += r.buf[0];
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double secs = std::chrono::duration<double>(t1 - t0).count();
    const double audioSecs = static_cast<double>(blocks) * 128.0 / kSr;
    std::printf("  rendimiento: secuencia 1/32 x16 slots a 300 BPM, %d voces, %.2f s de audio en %.1f ms = %.2f%% de tiempo real (sink %g)\n",
                r.eng.sampler().activeVoices(), audioSecs, secs * 1000.0, 100.0 * secs / audioSecs,
                static_cast<double>(sink));
    CHECK_EQ(r.eng.sampler().activeVoices(), kMaxVoices);
    CHECK(secs < audioSecs);
}

// ---------------------------------------------------------------------------
// Canal de preescucha
// ---------------------------------------------------------------------------
TEST(preview_plays_at_minus_6_db_independent_of_the_slots) {
    Rig r;
    r.capture = true;
    r.eng.previewPlay(makeConst(kSr, 1.0f));  // 1 s a 48 kHz
    r.run(2048);
    CHECK(r.eng.previewActive());
    CHECK_EQ(r.eng.previewStartCount(), 1u);
    // Tras el fade de entrada (3 ms) el nivel es -6 dB exactos y es mono -> ambos canales
    const size_t n = r.audioL.size();
    CHECK_NEAR(r.audioL[n - 1], Engine::kPreviewGain, 1e-4);
    CHECK_NEAR(r.buf[2 * 2047 + 1], Engine::kPreviewGain, 1e-4);
    CHECK_NEAR(Engine::kPreviewGain, std::pow(10.0, -6.0 / 20.0), 1e-6);
    CHECK_NEAR(r.audioL[0], 0.0, 0.01);  // empieza con fade, sin clic
    // No consume voces ni slots
    CHECK_EQ(r.eng.sampler().activeVoices(), 0);
    CHECK_EQ(r.eng.triggerCount(0), 0u);
    r.eng.previewStop();
    r.audioL.clear();
    r.run(2048);
    CHECK(!r.eng.previewActive());
    CHECK_NEAR(r.audioL[0], Engine::kPreviewGain, 0.02);  // el fade de salida arranca desde el nivel pleno
    CHECK(r.audioL[400] > 0.0f && r.audioL[400] < Engine::kPreviewGain);  // a mitad de fade (15 ms = 720)
    CHECK_NEAR(r.audioL[1000], 0.0, 1e-6);                                // fade terminado
    r.eng.collectPreviewGarbage();
}

TEST(preview_does_not_go_through_the_machine) {
    Rig r;
    r.capture = true;
    MachineParams m = machinePreset(6).p;  // LOFI8: 8 kHz, 12 bits, filtro de salida a 3,8 kHz, drive
    m.drive = 100.0f;
    r.eng.sampler().setMachine(m);
    // Seno de 3 kHz (el filtro de la maquina lo cambiaria): la preescucha lo deja intacto a -6 dB.
    auto sn = std::make_shared<Sample>();
    sn->name = "sine";
    sn->sampleRate = kSr;
    sn->channels = 1;
    for (int i = 0; i < kSr; ++i) sn->data.push_back(static_cast<float>(std::sin(2.0 * 3.14159265358979 * 3000.0 * i / kSr)));
    r.eng.previewPlay(sn);
    r.run(4096);
    float mx = 0.0f;
    for (size_t i = 2048; i < r.audioL.size(); ++i) mx = std::max(mx, std::fabs(r.audioL[i]));
    CHECK_NEAR(mx, Engine::kPreviewGain, 2e-3);
    for (size_t i = 2048; i < 2100; ++i)
        CHECK_NEAR(r.audioL[i], Engine::kPreviewGain * sn->data[i], 1e-4);
    r.eng.previewStop();
    r.run(2048);
    r.eng.collectPreviewGarbage();
}

TEST(preview_resamples_and_ends_by_itself) {
    Rig r;
    r.capture = true;
    auto s = std::make_shared<Sample>();
    s->name = "lento";
    s->sampleRate = kSr / 2;  // 24 kHz: dura el doble
    s->channels = 2;
    s->data.assign(2 * 2400, 1.0f);  // 0,1 s -> 0,2 s a 48 kHz
    r.eng.previewPlay(s);
    r.run(4000);
    CHECK(r.eng.previewActive());  // 2400 frames a 24 kHz = 4800 a 48 kHz: aun suena
    CHECK_NEAR(r.audioL[3000], Engine::kPreviewGain, 1e-4);  // estereo constante, sin perdida de nivel
    r.run(1000);
    CHECK(!r.eng.previewActive());  // termino solo (el sample vuelve a la basura, no se libera en audio)
    r.eng.collectPreviewGarbage();
}

TEST(preview_replace_fades_old_and_starts_new) {
    Rig r;
    r.capture = true;
    r.eng.previewPlay(makeConst(kSr * 2, 0.8f));
    r.run(2000);
    r.eng.previewPlay(makeConst(kSr * 2, 0.4f));
    r.audioL.clear();
    r.run(2000);
    CHECK_EQ(r.eng.previewStartCount(), 2u);
    CHECK(r.eng.previewActive());
    // Tras el fade (15 ms) solo queda la nueva: 0,4 * -6 dB
    CHECK_NEAR(r.audioL[1500], 0.4 * Engine::kPreviewGain, 1e-4);
    // En el cruce nunca supera la suma de ambas ni da un salto brusco
    float maxStep = 0.0f;
    for (size_t i = 1; i < r.audioL.size(); ++i) maxStep = std::max(maxStep, std::fabs(r.audioL[i] - r.audioL[i - 1]));
    CHECK(maxStep < 0.01f);
    r.eng.previewPlay(nullptr);  // equivale a parar
    r.run(2000);
    CHECK(!r.eng.previewActive());
    r.eng.collectPreviewGarbage();
}

TEST(preview_does_not_allocate_in_process) {
    Rig r;
    auto a = makeConst(kSr, 0.5f), b = makeConst(1000, 0.25f);
    r.run(256);
    r.eng.previewPlay(a);
    r.eng.previewPlay(b);  // reemplaza con la anterior en fade
    r.eng.previewStop();
    r.eng.previewPlay(a);
    g_allocCount = 0;
    g_freeCount = 0;
    g_countAllocs = true;
    for (int i = 0; i < 40; ++i) r.run(256);  // incluye el fin natural de `b` y el fade
    g_countAllocs = false;
    CHECK_EQ(g_allocCount.load(), 0L);
    CHECK_EQ(g_freeCount.load(), 0L);  // ningun destructor de Sample en el hilo de audio
    r.eng.previewStop();
    r.run(2048);
    r.eng.collectPreviewGarbage();  // ahora si se libera, en el hilo de control
    CHECK_EQ(a.use_count(), 1L);
    CHECK_EQ(b.use_count(), 1L);
}

TEST(seq_revision_changes_with_undo_redo_and_recording) {
    Rig r;
    r.eng.sampler().setSample(0, impulse());
    const uint32_t r0 = r.eng.snapshotStatus().seqRevision;
    const SeqEvent evs[1] = {ev(0, 0)};
    CHECK(r.eng.loadSequence(evs, 1));
    r.run(64);
    const uint32_t r1 = r.eng.snapshotStatus().seqRevision;
    CHECK(r1 != r0);
    r.eng.undo();
    r.run(64);
    const uint32_t r2 = r.eng.snapshotStatus().seqRevision;
    CHECK(r2 != r1);
    r.run(64);
    CHECK_EQ(r.eng.snapshotStatus().seqRevision, r2);  // sin cambios, estable
}

// ---------------------------------------------------------------------------
// M5-A: varias secuencias, NEXT, song, edicion de eventos y vista de pasos
// ---------------------------------------------------------------------------
namespace {
std::vector<SeqEvent> readRange(Rig& r, int seq, uint32_t from, uint32_t to) {
    std::vector<SeqEvent> out;
    std::atomic<bool> done{false};
    bool ok = false;
    std::thread t([&] {
        ok = r.eng.copySequenceRange(seq, from, to, out, 5000);
        done = true;
    });
    while (!done.load()) {
        r.run(64);
        std::this_thread::yield();
    }
    t.join();
    CHECK(ok);
    return out;
}
// Carga `evs` en la secuencia `idx` (la selecciona con el transporte parado) con `bars` compases.
void loadInto(Rig& r, int idx, int bars, const std::vector<SeqEvent>& evs) {
    r.eng.setSequenceLength(idx, bars);
    r.eng.selectSequence(idx);
    r.run(8);
    r.eng.loadSequence(evs.data(), evs.size());
    r.run(8);
}
}  // namespace

TEST(next_seq_switches_exactly_at_the_end_of_the_loop_with_sample_precision) {
    Rig r;
    r.eng.setTempo(120.0);
    r.run(8);
    loadInto(r, 0, 1, {ev(0, 0)});
    loadInto(r, 1, 1, {ev(960, 1)});
    r.eng.selectSequence(0);
    r.run(8);
    CHECK_EQ(r.eng.snapshotStatus().curSeq, 0);
    const int64_t P = r.frame;
    r.eng.play();
    r.runTo(P + 50000);
    r.eng.selectSequence(1);  // en marcha: queda como NEXT
    r.runTo(P + 60000);
    CHECK_EQ(r.eng.snapshotStatus().curSeq, 0);
    CHECK_EQ(r.eng.snapshotStatus().nextSeq, 1);
    r.eng.selectSequence(0);  // misma secuencia = cancela el NEXT
    r.runTo(P + 70000);
    CHECK_EQ(r.eng.snapshotStatus().nextSeq, -1);
    r.eng.selectSequence(1);
    r.runTo(P + 96000 + 40000);
    CHECK_EQ(r.eng.snapshotStatus().curSeq, 1);
    CHECK_EQ(r.eng.snapshotStatus().nextSeq, -1);
    // 120 BPM, 1 compas = 96000 muestras: la secuencia 0 suena solo en P; la 1 en P + 96000 + 24000 (960 ticks)
    CHECK(r.frames(Engine::HookKind::NoteOn, 0) == v64({P}));
    CHECK(r.frames(Engine::HookKind::NoteOn, 1) == v64({P + 96000 + 24000}));
}

TEST(select_when_stopped_is_immediate_and_a_switch_releases_pending_noteoffs) {
    Rig r;
    r.eng.setTempo(120.0);
    r.eng.sampler().setSample(0, impulse());
    r.eng.sampler().setSample(1, impulse());
    PadParams pn;
    pn.mode = PadParams::NoteOn;
    r.eng.sampler().setPadParams(0, pn);
    r.run(8);
    loadInto(r, 0, 1, {ev(0, 0, 100, 5000)});  // NoteOn con noteOff pendiente (5000 ticks = 120000 muestras)
    loadInto(r, 2, 1, {ev(0, 1)});
    r.eng.selectSequence(0);
    r.run(8);
    r.eng.selectSequence(2);  // parado: inmediato
    r.run(8);
    CHECK_EQ(r.eng.snapshotStatus().curSeq, 2);
    CHECK_EQ(r.eng.snapshotStatus().nextSeq, -1);
    r.eng.selectSequence(0);
    r.run(8);
    const int64_t P = r.frame;
    r.eng.play();
    r.run(100);
    r.eng.selectSequence(2);
    r.runTo(P + 96000 + 1000);
    // el noteOff pendiente se solto al cambiar (en el fin del loop), no 24000 muestras despues
    const auto offs = r.frames(Engine::HookKind::NoteOff, 0);
    CHECK_EQ(offs.size(), static_cast<size_t>(1));
    if (!offs.empty()) CHECK_EQ(offs[0], P + 96000);
    CHECK_EQ(r.eng.snapshotStatus().undoDepth, 0);  // el undo se vacia al cambiar de secuencia
}

TEST(song_of_three_steps_with_repeats_runs_in_order_then_stops_or_loops) {
    for (int loop = 0; loop < 2; ++loop) {
        Rig r;
        r.eng.setTempo(120.0);
        r.run(8);
        for (int i = 0; i < 3; ++i) loadInto(r, i, 1, {ev(0, i)});
        r.eng.selectSequence(0);
        r.eng.songInsert(0, 0, 2);
        r.eng.songInsert(1, 1, 1);
        r.eng.songInsert(2, 2, 2);
        r.eng.setSongMode(true);
        r.eng.setSongLoop(loop == 1);
        r.run(8);
        auto st = r.eng.snapshotStatus();
        CHECK(st.songMode && st.songSteps == 3 && st.songPos == 0 && st.songRep == 0);
        CHECK(st.song[0].seq == 0 && st.song[0].reps == 2 && st.song[2].seq == 2);
        const int64_t P = r.frame;
        r.eng.playFromStart();
        r.run(100);
        st = r.eng.snapshotStatus();
        CHECK(st.songPos == 0 && st.songRep == 0);
        r.runTo(P + 96000 + 10);  // empieza la 2a repeticion del paso 1
        st = r.eng.snapshotStatus();
        CHECK(st.songPos == 0 && st.songRep == 1);
        r.runTo(P + 7 * 96000 - 1000);
        std::vector<int> order;
        std::vector<int64_t> at;
        for (const Hit& h : r.hits)
            if (h.kind == Engine::HookKind::NoteOn) {
                order.push_back(h.slot);
                at.push_back(h.frame);
            }
        if (loop == 0) {  // 0,0,1,2,2 y se para
            CHECK(order == (std::vector<int>{0, 0, 1, 2, 2}));
            CHECK(r.eng.snapshotStatus().transport == Transport::Stopped);
            CHECK_EQ(r.eng.snapshotStatus().songPos, 0);
        } else {  // da la vuelta: 0,0,1,2,2,0,0
            CHECK(order == (std::vector<int>{0, 0, 1, 2, 2, 0, 0}));
            CHECK(r.eng.snapshotStatus().transport == Transport::Playing);
        }
        for (size_t i = 0; i < at.size(); ++i) CHECK_EQ(at[i], P + static_cast<int64_t>(i) * 96000);  // a la muestra
    }
}

TEST(copy_and_clear_sequences_and_range_read) {
    Rig r;
    loadInto(r, 0, 2, {ev(0, 0), ev(960, 1), ev(1920, 2), ev(5000, 3)});
    r.eng.selectSequence(0);
    r.run(8);
    r.eng.setSequenceLength(0, 4);
    r.run(8);
    r.eng.copySequence(0, 3);
    r.run(8);
    auto all = readRange(r, 3, 0, 0xFFFFFFFFu);
    CHECK_EQ(all.size(), static_cast<size_t>(4));
    CHECK_EQ(r.eng.snapshotStatus().seqBars[3], 4);  // la longitud tambien se copia
    CHECK_EQ(r.eng.snapshotStatus().seqEventCount[3], 4u);
    auto part = readRange(r, 3, 900, 1930);  // [900, 1930): ticks 960 y 1920
    CHECK_EQ(part.size(), static_cast<size_t>(2));
    if (part.size() == 2) CHECK(part[0].tick == 960 && part[1].tick == 1920);
    CHECK_EQ(readRange(r, -1, 0, 100).size(), static_cast<size_t>(1));  // -1 = la activa
    CHECK_EQ(readRange(r, 3, 0, 0).size(), static_cast<size_t>(0));
    r.eng.clearSequence(3);  // no activa: sin undo
    r.run(8);
    CHECK_EQ(readRange(r, 3, 0, 0xFFFFFFFFu).size(), static_cast<size_t>(0));
    CHECK_EQ(readRange(r, 0, 0, 0xFFFFFFFFu).size(), static_cast<size_t>(4));
    r.eng.clearSequence(0);  // la activa: con undo
    r.run(8);
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 0u);
    CHECK(r.eng.snapshotStatus().undoDepth >= 1);
    r.eng.undo();
    r.run(8);
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 4u);
}

TEST(event_edits_add_remove_setvel_move_and_group_undo_within_500_ms) {
    Rig r;
    r.eng.setTempo(120.0);
    r.run(8);
    const uint32_t rev0 = r.eng.snapshotStatus().seqRevision;
    r.eng.eventAdd(3, 0, 100, 0);
    r.run(2000);  // 41 ms
    r.eng.eventAdd(3, 960, 90, 120);
    r.run(2000);
    r.eng.eventAdd(4, 1920, 80, 0);
    r.run(8);
    CHECK_EQ(r.eng.snapshotStatus().undoDepth, 1);  // 3 altas seguidas: un solo snapshot
    CHECK(r.eng.snapshotStatus().seqRevision != rev0);
    auto s = r.readSeq();
    CHECK_EQ(s.size(), static_cast<size_t>(3));
    r.runTo(r.frame + 30000);  // > 500 ms
    r.eng.eventSetVel(3, 961, 50);  // +-1 tick
    r.run(100);
    r.eng.eventMove(3, 0, 480);
    r.run(100);
    r.eng.eventRemove(4, 1919);
    r.run(8);
    CHECK_EQ(r.eng.snapshotStatus().undoDepth, 2);  // otro grupo
    s = r.readSeq();
    CHECK_EQ(s.size(), static_cast<size_t>(2));
    if (s.size() == 2) {
        CHECK(s[0].slot == 3 && s[0].tick == 480 && s[0].vel == 100);
        CHECK(s[1].slot == 3 && s[1].tick == 960 && s[1].vel == 50 && s[1].durTicks == 120);
    }
    r.eng.undo();  // deshace el grupo: vuelve al estado tras las altas
    r.run(8);
    s = r.readSeq();
    CHECK_EQ(s.size(), static_cast<size_t>(3));
    if (s.size() == 3) CHECK(s[0].tick == 0 && s[1].tick == 960 && s[1].vel == 90 && s[2].slot == 4);
    r.eng.undo();
    r.run(8);
    CHECK_EQ(r.readSeq().size(), static_cast<size_t>(0));
    r.eng.redo();
    r.run(8);
    CHECK_EQ(r.readSeq().size(), static_cast<size_t>(3));
    // fuera del loop (2 compases = 7680 ticks) y slot invalido: se ignoran; mover recorta al loop
    r.eng.eventAdd(1, 7680, 100, 0);
    r.eng.eventAdd(200, 10, 100, 0);
    r.eng.eventMove(4, 1920, 999999);
    r.run(8);
    s = r.readSeq();
    CHECK_EQ(s.size(), static_cast<size_t>(3));
    if (s.size() == 3) CHECK(s[2].slot == 4 && s[2].tick == 7679);
}

TEST(edited_events_sound_on_the_current_pass_and_removed_ones_do_not) {
    Rig r;
    r.eng.setTempo(120.0);
    r.eng.setLengthBars(1);
    r.eng.sampler().setSample(0, impulse());
    r.run(8);
    r.eng.play();
    r.runTo(30000);
    r.eng.eventAdd(0, 2400, 100, 0);  // 2400 ticks = 60000 muestras desde el inicio: aun por delante
    r.runTo(96000 + 70000);
    const auto f = r.frames(Engine::HookKind::NoteOn, 0);
    CHECK(f.size() == 2 && f[1] - f[0] == 96000);
    r.eng.eventRemove(0, 2400);
    r.runTo(2 * 96000 + 70000);
    CHECK_EQ(r.frames(Engine::HookKind::NoteOn, 0).size(), static_cast<size_t>(2));
}

TEST(step_toggle_and_accent_create_and_remove_steps_with_tolerance) {
    Rig r;
    r.run(8);
    r.eng.stepToggle(2, 480, 120, 100);
    r.run(8);
    auto s = r.readSeq();
    CHECK_EQ(s.size(), static_cast<size_t>(1));
    if (!s.empty()) CHECK(s[0].tick == 480 && s[0].vel == 100 && s[0].slot == 2);
    r.eng.stepAccent(2, 480, 120, 127, 100);  // acento
    r.run(8);
    s = r.readSeq();
    if (!s.empty()) CHECK_EQ(static_cast<int>(s[0].vel), 127);
    r.eng.stepAccent(2, 480, 120, 127, 100);  // otra vez: normal
    r.run(8);
    s = r.readSeq();
    if (!s.empty()) CHECK_EQ(static_cast<int>(s[0].vel), 100);
    r.eng.eventMove(2, 480, 530);  // un golpe en vivo desplazado respecto al paso
    r.run(8);
    r.eng.stepToggle(2, 480, 120, 100);  // lo borra (esta dentro de +-120 ticks)
    r.run(8);
    CHECK_EQ(r.readSeq().size(), static_cast<size_t>(0));
    r.eng.stepAccent(2, 960, 120, 127, 90);  // sin evento: lo crea con acento
    r.run(8);
    s = r.readSeq();
    CHECK_EQ(s.size(), static_cast<size_t>(1));
    if (!s.empty()) CHECK(s[0].tick == 960 && s[0].vel == 127);
}

TEST(step_view_publishes_masks_counts_and_accents_per_slot) {
    Rig r;
    loadInto(r, 0, 2, {ev(0, 5, 100), ev(960, 5, 100), ev(2020, 5, 127), ev(2025, 5, 100), ev(3840, 5, 100), ev(480, 6)});
    r.eng.selectSequence(0);
    r.run(8);
    const uint32_t gen = r.eng.setView(0, 240);
    r.run(8);
    CHECK(r.eng.viewGeneration() >= gen);
    CHECK_EQ(static_cast<int>(r.eng.viewMask(5)), (1 << 0) | (1 << 4) | (1 << 8));  // 2020 y 2025 caen en la celda 8
    CHECK_EQ(static_cast<int>(r.eng.viewAccent(5)), 1 << 8);
    CHECK_EQ(static_cast<int>(r.eng.viewCount(5)), 4);  // el de 3840 queda fuera de la ventana de 16 celdas
    CHECK_EQ(static_cast<int>(r.eng.viewMask(6)), 1 << 2);
    const uint32_t gen2 = r.eng.setView(3840, 240);  // segunda pagina
    r.run(8);
    CHECK(r.eng.viewGeneration() >= gen2);
    CHECK_EQ(static_cast<int>(r.eng.viewMask(5)), 1);
    CHECK_EQ(static_cast<int>(r.eng.viewMask(6)), 0);
    r.eng.eventAdd(5, 3840 + 240, 100, 0);  // una edicion actualiza la vista sin pedirla otra vez
    r.run(8);
    CHECK_EQ(static_cast<int>(r.eng.viewMask(5)), 3);
}

TEST(load_bank_replaces_all_sequences_song_and_current) {
    Rig r;
    SequenceBank b;
    b.events[0] = {ev(0, 1)};
    b.events[7] = {ev(10, 2), ev(20, 3)};
    b.bars[7] = 16;
    b.current = 7;
    b.song = {SongStep{7, 3}, SongStep{0, 1}};
    b.songMode = true;
    b.songLoop = true;
    CHECK(r.eng.loadBank(b));
    r.run(8);
    const auto st = r.eng.snapshotStatus();
    CHECK_EQ(st.curSeq, 7);
    CHECK_EQ(st.seqBars[7], 16);
    CHECK_EQ(st.lengthBars, 16);
    CHECK_EQ(st.seqEventCount[0], 1u);
    CHECK_EQ(st.seqEventCount[7], 2u);
    CHECK(st.songMode && st.songLoop && st.songSteps == 2 && st.song[0].reps == 3);
    CHECK_EQ(readRange(r, 0, 0, 0xFFFFFFFFu).size(), static_cast<size_t>(1));
}

TEST(sequences_song_and_edits_do_not_allocate_in_process) {
    Rig r;
    r.recordHits = false;
    r.eng.setHook(nullptr, nullptr);
    r.eng.setTempo(240.0);
    r.eng.sampler().setSample(0, makeConst(kSr, 0.1f));
    r.eng.sampler().setSample(1, makeConst(kSr, 0.1f));
    r.run(64);
    for (int i = 0; i < 3; ++i) loadInto(r, i, 1, {ev(0, 0), ev(960, 1, 100, 500), ev(1920, 0)});
    r.eng.selectSequence(0);
    r.run(64);
    g_allocCount = 0;
    g_freeCount = 0;
    g_countAllocs = true;
    r.eng.songInsert(0, 0, 1);
    r.eng.songInsert(1, 1, 2);
    r.eng.songInsert(2, 2, 1);
    r.eng.setSongMode(true);
    r.eng.setSongLoop(true);
    r.eng.setView(0, 240);
    r.eng.playFromStart();
    for (int b = 0; b < 60; ++b) {
        r.run(512);
        if (b == 5) r.eng.selectSequence(2);
        if (b == 10) {
            r.eng.eventAdd(1, 100, 90, 0);
            r.eng.eventSetVel(1, 100, 70);
            r.eng.eventMove(1, 100, 200);
            r.eng.eventRemove(1, 200);
            r.eng.stepToggle(0, 480, 120, 100);
            r.eng.stepAccent(0, 480, 120, 127, 100);
        }
        if (b == 15) {
            r.eng.copySequence(0, 4);
            r.eng.clearSequence(4);
            r.eng.songSet(0, 1, 2);
            r.eng.songRemove(2);
            r.eng.songInsert(1, 0, 1);
        }
        if (b == 20) {
            r.eng.undo();
            r.eng.redo();
            r.eng.setSequenceLength(5, 4);
            r.eng.setView(3840, 240);
        }
        if (b == 30) r.eng.selectSequence(1);
        if (b == 40) r.eng.setSongMode(false);
    }
    g_countAllocs = false;
    CHECK_EQ(g_allocCount.load(), 0L);
    CHECK_EQ(g_freeCount.load(), 0L);
}


// ---- Doblar (x2) y bifurcar ----
TEST(double_sequence_while_playing_repeats_the_second_half_sample_exact_without_retriggering) {
    Rig r;
    r.eng.setTempo(120.0);
    r.run(8);
    loadInto(r, 0, 1, {ev(0, 0), ev(960, 1), ev(2880, 2)});
    const int64_t P = r.frame;
    r.eng.play();
    r.runTo(P + 50000);  // tick 2000: ya sonaron 0 y 960
    r.eng.doubleSequence();
    r.runTo(P + 192000 + 25000);
    CHECK(r.frames(Engine::HookKind::NoteOn, 0) == v64({P, P + 96000, P + 192000}));
    CHECK(r.frames(Engine::HookKind::NoteOn, 1) == v64({P + 24000, P + 120000, P + 216000}));
    CHECK(r.frames(Engine::HookKind::NoteOn, 2) == v64({P + 72000, P + 168000}));
    const auto st = r.eng.snapshotStatus();
    CHECK_EQ(st.seqBars[0], 2);
    CHECK_EQ(st.loopTicks, 2u * 3840u);
    CHECK_EQ(st.eventCount, 6u);
    CHECK_EQ(st.undoDepth, 2);  // la carga y el x2
}

TEST(double_sequence_while_recording_plays_the_new_hit_in_the_second_half_and_keeps_recording) {
    Rig r;
    r.eng.setTempo(120.0);
    r.run(8);
    loadInto(r, 0, 1, {});
    r.eng.setRecordArmed(true);
    r.eng.setMetronome(false, false);
    const int64_t P = r.frame;
    r.eng.play();
    r.runTo(P + 48000);  // tick 1920
    r.eng.padDown(3, 100, r.at(r.frame));
    r.run(64);
    r.eng.padUp(3, r.at(r.frame));
    r.run(64);
    r.eng.doubleSequence();
    r.runTo(P + 180000);
    const auto on = r.frames(Engine::HookKind::NoteOn, 3);
    CHECK_EQ(on.size(), static_cast<size_t>(2));  // en vivo y su copia; la original no se redispara en esta pasada
    if (on.size() == 2) CHECK_EQ(on[1], P + 144000);
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 2u);
    CHECK(r.eng.snapshotStatus().transport == Transport::Recording);
}

TEST(double_sequence_undo_redo_restores_length_and_events_and_refuses_over_the_caps) {
    Rig r;
    loadInto(r, 0, 16, {ev(0, 0), ev(960, 1)});
    r.eng.doubleSequence();
    r.run(8);
    CHECK_EQ(r.eng.snapshotStatus().seqBars[0], 32);
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 4u);
    const int depth = r.eng.snapshotStatus().undoDepth;
    const uint32_t rev = r.eng.snapshotStatus().seqLenRev[0];
    r.eng.doubleSequence();  // 64 compases no caben: nada cambia
    r.run(8);
    CHECK_EQ(r.eng.snapshotStatus().seqBars[0], 32);
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 4u);
    CHECK_EQ(r.eng.snapshotStatus().undoDepth, depth);
    CHECK(r.eng.snapshotStatus().seqLenRev[0] != rev);
    r.eng.undo();
    r.run(8);
    CHECK_EQ(r.eng.snapshotStatus().seqBars[0], 16);
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 2u);
    r.eng.redo();
    r.run(8);
    CHECK_EQ(r.eng.snapshotStatus().seqBars[0], 32);
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 4u);
    r.eng.undo();
    r.run(8);
    CHECK_EQ(r.eng.snapshotStatus().seqBars[0], 16);
    // tope de eventos: 4097 x 2 > 8192
    std::vector<SeqEvent> many;
    for (uint32_t i = 0; i < 4097; ++i) many.push_back(ev(i % 3840, static_cast<int>(i % 16)));
    loadInto(r, 1, 1, many);
    CHECK_EQ(r.eng.snapshotStatus().loopEventCount, 4097u);
    const int d1 = r.eng.snapshotStatus().undoDepth;
    r.eng.doubleSequence();
    r.run(8);
    CHECK_EQ(r.eng.snapshotStatus().seqBars[1], 1);
    CHECK_EQ(r.eng.snapshotStatus().eventCount, 4097u);
    CHECK_EQ(r.eng.snapshotStatus().undoDepth, d1);
}

TEST(double_and_fork_sequences_do_not_allocate_in_the_audio_thread) {
    Rig r;
    r.recordHits = false;
    r.eng.setTempo(120.0);
    loadInto(r, 0, 1, {ev(0, 0), ev(960, 1)});
    r.eng.play();
    r.run(512);
    g_allocCount = 0;
    g_freeCount = 0;
    g_countAllocs = true;
    r.eng.doubleSequence();
    r.run(512);
    r.eng.undo();
    r.run(512);
    r.eng.redo();
    r.run(512);
    r.eng.forkSequence(0, 1);
    for (int b = 0; b < 500; ++b) r.run(512);
    g_countAllocs = false;
    CHECK_EQ(g_allocCount.load(), 0L);
    CHECK_EQ(g_freeCount.load(), 0L);
    CHECK_EQ(r.eng.snapshotStatus().curSeq, 1);
    CHECK_EQ(r.eng.snapshotStatus().forkDone, 1u);
}

TEST(fork_never_overwrites_a_sequence_with_events) {
    Rig r;
    loadInto(r, 1, 1, {ev(0, 5)});
    loadInto(r, 0, 2, {ev(0, 0), ev(960, 1)});
    r.eng.forkSequence(0, 1);
    r.run(8);
    CHECK_EQ(r.eng.snapshotStatus().curSeq, 0);
    CHECK_EQ(r.eng.snapshotStatus().seqEventCount[1], 1u);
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
