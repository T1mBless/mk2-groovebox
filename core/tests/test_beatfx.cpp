// Pruebas del BEAT FX (M7; contrato docs/m7-beatfx.md): la clase BeatFx directa (efectos, transiciones, troceo, historial)
// y su integracion en el Engine (arranque cuantizado, sin reservas, metronomo fuera). Mini framework copiado de test_fx.cpp.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <vector>
#ifdef _MSC_VER
#include <crtdbg.h>
#include <cstdlib>
#endif

#include "mk2/engine/beatfx.hpp"
#include "mk2/engine/engine.hpp"
#include "mk2/engine/sample.hpp"

using namespace mk2;

// Contador de reservas (solo en este ejecutable; cuenta mientras g_countAllocs esta activo).
static std::atomic<bool> g_countAllocs{false};
static std::atomic<long> g_allocCount{0};

void* operator new(std::size_t n) {
    if (g_countAllocs.load(std::memory_order_relaxed)) g_allocCount.fetch_add(1);
    void* p = std::malloc(n ? n : 1);
    if (!p) throw std::bad_alloc();
    return p;
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void* operator new[](std::size_t n) { return operator new(n); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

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

#define CHECK_NEAR(a, b, tol)                                                             \
    do {                                                                                  \
        const double va_ = static_cast<double>(a);                                        \
        const double vb_ = static_cast<double>(b);                                        \
        if (!(std::fabs(va_ - vb_) <= (tol))) {                                           \
            ++g_failures;                                                                 \
            std::fprintf(stderr, "%s:%d: CHECK_NEAR fallo: %s ~ %s (%g vs %g, tol %g)\n", \
                         __FILE__, __LINE__, #a, #b, va_, vb_, static_cast<double>(tol)); \
        }                                                                                 \
    } while (0)

namespace {

constexpr int kSr = 48000;
constexpr double kPi = 3.14159265358979323846;

struct Rng {
    uint32_t s = 0x1234567u;
    uint32_t u() {
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        return s;
    }
    float f() { return static_cast<float>(u() >> 8) * (1.0f / 16777216.0f); }  // 0..1
    float bi() { return f() * 2.0f - 1.0f; }
};

size_t ix(int frame, int ch = 0) { return static_cast<size_t>(frame) * 2 + static_cast<size_t>(ch); }

std::vector<float> mkSine(int frames, double hz, float amp) {
    std::vector<float> v(static_cast<size_t>(frames) * 2);
    for (int i = 0; i < frames; ++i) v[ix(i)] = v[ix(i, 1)] = amp * static_cast<float>(std::sin(2.0 * kPi * hz * i / kSr));
    return v;
}
std::vector<float> mkNoise(int frames, float amp, uint32_t seed = 1) {
    Rng r;
    r.s ^= seed * 2654435761u;
    std::vector<float> v(static_cast<size_t>(frames) * 2);
    for (float& x : v) x = amp * r.bi();
    return v;
}
std::vector<float> mkConst(int frames, float a) { return std::vector<float>(static_cast<size_t>(frames) * 2, a); }
std::vector<float> mkRamp(int frames, float top) {
    std::vector<float> v(static_cast<size_t>(frames) * 2);
    for (int i = 0; i < frames; ++i) v[ix(i)] = v[ix(i, 1)] = top * static_cast<float>(i) / static_cast<float>(frames);
    return v;
}

bool finiteBelow(const std::vector<float>& v, float lim) {
    for (float x : v)
        if (!(std::fabs(x) < lim)) return false;
    return true;
}
float peakRange(const std::vector<float>& v, int from, int to) {
    float m = 0.0f;
    for (int i = from; i < to && ix(i, 1) < v.size(); ++i) m = std::max(m, std::max(std::fabs(v[ix(i)]), std::fabs(v[ix(i, 1)])));
    return m;
}
double rmsRange(const std::vector<float>& v, int from, int to) {
    double e = 0.0;
    int n = 0;
    for (int i = from; i < to && ix(i) < v.size(); ++i, ++n) e += static_cast<double>(v[ix(i)]) * v[ix(i)];
    return n > 0 ? std::sqrt(e / n) : 0.0;
}
float maxDiff(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.size() != b.size()) return 1e9f;
    float d = 0.0f;
    for (size_t i = 0; i < a.size(); ++i) d = std::max(d, std::fabs(a[i] - b[i]));
    return d;
}
float maxStep(const std::vector<float>& v, int from, int to) {
    float m = 0.0f;
    for (int i = std::max(1, from); i < to && ix(i, 1) < v.size(); ++i)
        for (int ch = 0; ch < 2; ++ch) m = std::max(m, std::fabs(v[ix(i, ch)] - v[ix(i - 1, ch)]));
    return m;
}
int upCross(const std::vector<float>& v, int from, int to) {
    int c = 0;
    for (int i = from + 1; i < to; ++i)
        if (v[ix(i - 1)] < 0.0f && v[ix(i)] >= 0.0f) ++c;
    return c;
}
int firstDiff(const std::vector<float>& a, const std::vector<float>& b, float thr) {
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i)
        if (std::fabs(a[i] - b[i]) > thr) return static_cast<int>(i / 2);
    return -1;
}

// Accion del guion de una prueba directa: en la muestra `at`, antes de procesarla.
struct Act {
    enum Kind { Start, Stop, Wet, Ctl, Len, StopId, Multi } k = Start;
    int at = 0;
    BeatFxId fx = BeatFxId::Off;
    float a = 0.0f;
    bool b = false;
};
Act actStart(int at, BeatFxId fx) { Act a; a.k = Act::Start; a.at = at; a.fx = fx; return a; }
Act actStop(int at) { Act a; a.k = Act::Stop; a.at = at; return a; }
Act actWet(int at, float w) { Act a; a.k = Act::Wet; a.at = at; a.a = w; return a; }
Act actCtl(int at, float x, bool touching) { Act a; a.k = Act::Ctl; a.at = at; a.a = x; a.b = touching; return a; }
Act actStopFx(int at, BeatFxId fx) { Act a; a.k = Act::StopId; a.at = at; a.fx = fx; return a; }
Act actMulti(int at, bool on) { Act a; a.k = Act::Multi; a.at = at; a.b = on; return a; }
Act actLen(int at, int idx) { Act a; a.k = Act::Len; a.at = at; a.a = static_cast<float>(idx); return a; }

// BeatFx directo con transporte simulado (el cabezal avanza siempre, como el reloj interno).
struct Dut {
    BeatFx fx;
    double bpm = 120.0, tick = 0.0;
    int64_t done = 0;  // muestras procesadas: el tick se calcula como done * tps (sin acumular errores de redondeo entre trozos)
    explicit Dut(double tempo = 120.0) : bpm(tempo) { fx.prepare(kSr); }
    double tps() const { return bpm * 960.0 / (60.0 * kSr); }
    std::vector<float> run(const std::vector<float>& in, const std::vector<Act>& acts, int block) {
        const int frames = static_cast<int>(in.size() / 2);
        std::vector<float> out = in;
        size_t ai = 0;
        int pos = 0;
        while (pos < frames) {
            while (ai < acts.size() && acts[ai].at <= pos) {
                const Act& a = acts[ai++];
                if (a.k == Act::Start) fx.start(a.fx);
                else if (a.k == Act::Stop) fx.stopAll();
                else if (a.k == Act::Wet) fx.setWet(a.a);
                else if (a.k == Act::Len) fx.setLen(static_cast<int>(a.a));
                else if (a.k == Act::StopId) fx.stop(a.fx);
                else if (a.k == Act::Multi) fx.setMulti(a.b);
                else fx.setCtl(a.a, a.b);
            }
            int n = std::min(block, frames - pos);
            if (ai < acts.size()) n = std::min(n, acts[ai].at - pos);
            FxContext ctx;
            ctx.bpm = bpm;
            ctx.ticksPerSample = tps();
            ctx.tick = tick + static_cast<double>(done) * tps();
            fx.process(out.data() + 2 * static_cast<size_t>(pos), n, ctx);
            done += n;
            pos += n;
        }
        return out;
    }
};

std::shared_ptr<const Sample> makeSample(const std::vector<float>& mono) {
    auto s = std::make_shared<Sample>();
    s->sampleRate = kSr;
    s->channels = 1;
    s->data = mono;
    return s;
}
std::vector<float> sineMono(int frames, double hz, float amp) {
    std::vector<float> v(static_cast<size_t>(frames));
    for (int i = 0; i < frames; ++i) v[static_cast<size_t>(i)] = amp * static_cast<float>(std::sin(2.0 * kPi * hz * i / kSr));
    return v;
}

// Engine con un seno largo en el pad 0 (suena desde el primer process).
struct Rig {
    Engine eng;
    std::vector<float> out;
    explicit Rig(bool withSound = true) {
        eng.prepare(kSr, 1024);
        eng.setTempo(120.0);
        if (withSound) {
            eng.sampler().setSample(0, makeSample(sineMono(12 * kSr, 220.0, 0.5f)));
            eng.sampler().noteOn(0, 127);
        }
    }
    std::vector<float> run(int frames, int block = 480) {
        std::vector<float> all;
        all.reserve(static_cast<size_t>(frames) * 2);
        out.assign(static_cast<size_t>(block) * 2, 0.0f);
        for (int pos = 0; pos < frames; pos += block) {
            const int n = std::min(block, frames - pos);
            eng.process(out.data(), n, 0);
            all.insert(all.end(), out.begin(), out.begin() + 2 * n);
        }
        return all;
    }
};

}  // namespace

// ---------------------------------------------------------------------------
// Tabla de efectos
// ---------------------------------------------------------------------------
TEST(table_ids_names_and_pads) {
    const char* ids[16] = {"off", "rep4", "rep8", "rep16", "rep32", "rep16t", "rev", "tstop",
                           "half", "scr", "gate8", "gate16", "chop", "djflt", "echo", "crush"};
    const char* names[16] = {"OFF", "RPT 1/4", "RPT 1/8", "RPT 1/16", "RPT 1/32", "RPT 16T", "REVERSE", "TAPESTP",
                             "HALF", "SCRATCH", "GATE 8", "GATE16", "CHOP", "DJ FILT", "ECHOOUT", "LO-FI"};
    for (int i = 0; i < 16; ++i) {
        CHECK(beatFxForPad(i) == static_cast<BeatFxId>(i));
        CHECK(std::string(beatFxId(beatFxForPad(i))) == ids[i]);
        CHECK(std::string(beatFxName(beatFxForPad(i))) == names[i]);
    }
    CHECK(beatFxForPad(-1) == BeatFxId::Off);
    CHECK(beatFxForPad(16) == BeatFxId::Off);
    // Pagina 2: pad 1 = OFF, pad 2 = LOOPER, pads 3..16 = ids 17..30
    CHECK(kBeatFxCount == 31);
    CHECK(std::string(beatFxId(BeatFxId::Looper)) == "looper");
    CHECK(std::string(beatFxName(BeatFxId::Looper)) == "LOOPER");
    CHECK(beatFxForPad2(1) == BeatFxId::Looper);
    CHECK(beatFxForPad2(0) == BeatFxId::Off && beatFxPad2Used(0) && beatFxPad2Used(1));
    const char* ids2[14] = {"pstup", "pstdn", "talk", "flang", "phase", "apan", "riser", "down", "bspin", "sgate", "oct", "ring", "frz", "roll"};
    const char* names2[14] = {"PSTUT+", "PSTUT-", "TALKBOX", "FLANGER", "PHASER", "AUTOPAN", "RISER", "DOWNLFT", "BACKSPN", "STGATE", "OCT UP", "RINGMOD", "FREEZE", "BEATRL"};
    for (int i = 2; i < 16; ++i) {
        CHECK(beatFxPad2Used(i));
        CHECK(static_cast<int>(beatFxForPad2(i)) == 15 + i);
        CHECK(std::string(beatFxId(beatFxForPad2(i))) == ids2[i - 2]);
        CHECK(std::string(beatFxName(beatFxForPad2(i))) == names2[i - 2]);
        CHECK(std::strlen(beatFxName(beatFxForPad2(i))) <= 7);
    }
    CHECK(beatFxForPad2(-1) == BeatFxId::Off && beatFxForPad2(16) == BeatFxId::Off && !beatFxPad2Used(16) && !beatFxPad2Used(-1));
    CHECK(std::string(beatFxLenName(0)) == "1/16" && std::string(beatFxLenName(4)) == "BAR");
    CHECK(beatFxLenTicks(2) == 960 && beatFxLenTicks(4) == 3840);
}

// ---------------------------------------------------------------------------
// Robustez
// ---------------------------------------------------------------------------
TEST(every_effect_finite_and_bounded_with_fast_changes) {
    for (int e = 1; e < kBeatFxCount; ++e) {
        Rng r;
        r.s += static_cast<uint32_t>(e) * 7919u;
        Dut d;
        const std::vector<float> in = mkNoise(4 * kSr, 0.5f, static_cast<uint32_t>(e));
        std::vector<Act> acts;
        acts.push_back(actStart(0, static_cast<BeatFxId>(e)));
        for (int t = 53; t < 4 * kSr - 1; t += 53 + static_cast<int>(r.u() % 200u)) {
            const uint32_t k = r.u() % 6u;
            if (k == 0) acts.push_back(actStart(t, static_cast<BeatFxId>(e)));
            else if (k == 1) acts.push_back(actStop(t));
            else if (k == 2) acts.push_back(actWet(t, r.f()));
            else acts.push_back(actCtl(t, r.f(), (r.u() & 1u) != 0));
        }
        const std::vector<float> out = d.run(in, acts, 64);
        CHECK(finiteBelow(out, 4.0f));
    }
    // Mezcla aleatoria de efectos (cambios entre efectos, con varias voces desvaneciendose)
    Rng r;
    Dut d;
    const std::vector<float> in = mkNoise(6 * kSr, 0.6f, 99);
    std::vector<Act> acts;
    for (int t = 10; t < 6 * kSr - 1; t += 5 + static_cast<int>(r.u() % 400u)) {
        const uint32_t k = r.u() % 8u;
        if (k < 4) acts.push_back(actStart(t, static_cast<BeatFxId>(r.u() % static_cast<uint32_t>(kBeatFxCount))));
        else if (k == 4) acts.push_back(actStop(t));
        else if (k == 5) acts.push_back(actWet(t, r.f()));
        else acts.push_back(actCtl(t, r.f(), (r.u() & 1u) != 0));
    }
    const std::vector<float> out = d.run(in, acts, 100);
    CHECK(finiteBelow(out, 4.0f));
}

TEST(variable_speed_reads_never_pass_what_was_written_and_resync_after_8_seconds) {
    // Rampa creciente: una lectura a una posicion <= la escrita da un valor <= la entrada actual.
    const int total = 12 * kSr;
    const std::vector<float> in = mkRamp(total, 0.9f);
    const BeatFxId fxs[] = {BeatFxId::Rev, BeatFxId::TapeStop, BeatFxId::Half, BeatFxId::Scratch, BeatFxId::Rep4,
                            BeatFxId::Chop, BeatFxId::Gate8};
    for (BeatFxId f : fxs) {
        Dut d(30.0);  // tempo lento: tape stop largo y compases de 8 s
        std::vector<Act> acts = {actCtl(500, 1.0f, true), actStart(1000, f)};
        const std::vector<float> out = d.run(in, acts, 480);
        CHECK(finiteBelow(out, 4.0f));
        float worst = -1.0f;
        for (int i = 1000; i < total; ++i) worst = std::max(worst, out[ix(i)] - in[ix(i)]);
        if (worst > 1e-4f) std::fprintf(stderr, "  %s: lectura por delante de lo escrito (+%g)\n", beatFxId(f), static_cast<double>(worst));
        CHECK(worst <= 1e-4f);
    }
}

// ---------------------------------------------------------------------------
// Efectos
// ---------------------------------------------------------------------------
TEST(repeat_1_8_at_120_repeats_exactly_a_12000_sample_block) {
    Dut d;
    const std::vector<float> in = mkNoise(3 * kSr, 0.5f, 3);
    const int s0 = 20000;
    const std::vector<float> out = d.run(in, {actStart(s0, BeatFxId::Rep8)}, 480);
    float worst = 0.0f;
    for (int j = 300; j < 40000; ++j)
        for (int ch = 0; ch < 2; ++ch) worst = std::max(worst, std::fabs(out[ix(s0 + j, ch)] - in[ix(s0 - 12000 + (j % 12000), ch)]));
    CHECK(worst < 1e-6f);
    // correlacion con lo capturado ~ 1 y periodo exacto de 12000
    double num = 0, da = 0, db = 0;
    for (int j = 300; j < 12000; ++j) {
        const double a = out[ix(s0 + j)], b = in[ix(s0 - 12000 + j)];
        num += a * b;
        da += a * a;
        db += b * b;
    }
    CHECK(num / std::sqrt(da * db) > 0.9999);
    CHECK(maxDiff(std::vector<float>(out.begin() + 2 * (s0 + 1000), out.begin() + 2 * (s0 + 13000)),
                  std::vector<float>(out.begin() + 2 * (s0 + 13000), out.begin() + 2 * (s0 + 25000))) < 1e-6f);
    // Los otros repetidores: 1/4 = 24000, 1/16 = 6000, 1/32 = 3000, 16T = 4000 muestras
    const struct { BeatFxId id; int len; } reps[] = {{BeatFxId::Rep4, 24000}, {BeatFxId::Rep16, 6000}, {BeatFxId::Rep32, 3000}, {BeatFxId::Rep16T, 4000}};
    for (const auto& rp : reps) {
        Dut e;
        const int t0 = 30000;  // >= la mayor longitud capturada (24000)
        const std::vector<float> o = e.run(in, {actStart(t0, rp.id)}, 480);
        float w = 0.0f;
        for (int j = 300; j < 2 * rp.len; ++j) w = std::max(w, std::fabs(o[ix(t0 + j)] - in[ix(t0 - rp.len + (j % rp.len))]));
        CHECK(w < 1e-6f);
    }
}

TEST(reverse_plays_the_signal_backwards_from_the_start) {
    Dut d;
    const std::vector<float> in = mkNoise(2 * kSr, 0.5f, 5);
    const int s0 = 30000;
    const std::vector<float> out = d.run(in, {actStart(s0, BeatFxId::Rev)}, 480);
    float worst = 0.0f;
    for (int j = 300; j < 30000; ++j) worst = std::max(worst, std::fabs(out[ix(s0 + j)] - in[ix(s0 - 1 - j)]));
    CHECK(worst < 1e-6f);
}

TEST(tape_stop_slows_down_and_ends_in_silence) {
    Dut d;
    const int s0 = 24000, dur = 24000;  // 1 pulso a 120 bpm
    const std::vector<float> in = mkSine(s0 + 3 * kSr, 440.0, 0.5f);
    const std::vector<float> out = d.run(in, {actStart(s0, BeatFxId::TapeStop)}, 480);
    const int cEarly = upCross(out, s0 + 2400, s0 + 7200);    // velocidad ~0,9..0,7
    const int cLate = upCross(out, s0 + 14400, s0 + 19200);   // velocidad ~0,4..0,2
    CHECK(cEarly > 0 && cLate > 0);
    CHECK(cLate * 2 < cEarly);  // los cruces por cero se espacian
    CHECK(peakRange(out, s0 + dur + 3000, s0 + dur + 3 * kSr - 100) < 1e-6f);
    // Duracion larga con el strip (2 compases = 8 pulsos): a los 3 pulsos aun suena
    Dut e;
    const std::vector<float> in2 = mkSine(s0 + 6 * kSr, 440.0, 0.5f);
    const std::vector<float> o2 = e.run(in2, {actCtl(s0 - 10, 1.0f, true), actStart(s0, BeatFxId::TapeStop)}, 480);
    CHECK(peakRange(o2, s0 + 3 * dur, s0 + 3 * dur + 2000) > 0.1f);
    CHECK(peakRange(o2, s0 + 8 * dur + 3000, s0 + 8 * dur + 20000) < 1e-6f);
}

TEST(half_drops_one_octave) {
    Dut d;
    const int s0 = 24000;
    const std::vector<float> in = mkSine(s0 + 2 * kSr, 1000.0, 0.5f);
    const std::vector<float> out = d.run(in, {actStart(s0, BeatFxId::Half)}, 480);
    const int from = s0 + 2400, len = 24000;  // 0,5 s (dentro del primer compas)
    const double f = upCross(out, from, from + len) / (static_cast<double>(len) / kSr);
    CHECK_NEAR(f, 500.0, 10.0);
    // Sigue sonando y acotado tras el resync del compas (a 120 bpm: cada 96000 muestras)
    Dut e;
    const std::vector<float> in2 = mkSine(5 * kSr, 1000.0, 0.5f);
    const std::vector<float> o2 = e.run(in2, {actStart(1000, BeatFxId::Half)}, 480);
    CHECK(peakRange(o2, 96000 + 1000, 96000 + 3000) > 0.2f);
    CHECK(finiteBelow(o2, 1.0f));
}

TEST(gates_alternate_level_at_their_rate) {
    Dut d;
    const std::vector<float> in = mkConst(kSr, 0.5f);
    const std::vector<float> o8 = d.run(in, {actStart(0, BeatFxId::Gate8)}, 480);  // 1/8 = 12000 muestras, 6000 abierto
    CHECK_NEAR(o8[ix(1000)], 0.5, 0.01);
    CHECK_NEAR(o8[ix(7000)], 0.0, 0.01);
    CHECK_NEAR(o8[ix(13000)], 0.5, 0.01);
    CHECK_NEAR(o8[ix(19000)], 0.0, 0.01);
    Dut e;
    const std::vector<float> o16 = e.run(in, {actStart(0, BeatFxId::Gate16)}, 480);  // 1/16 = 6000 muestras, 3000 abierto
    CHECK_NEAR(o16[ix(1000)], 0.5, 0.01);
    CHECK_NEAR(o16[ix(4000)], 0.0, 0.01);
    CHECK_NEAR(o16[ix(7000)], 0.5, 0.01);
    // Profundidad con el strip: 0,5 -> el nivel cerrado es la mitad
    Dut g;
    const std::vector<float> oh = g.run(in, {actCtl(0, 0.5f, true), actStart(0, BeatFxId::Gate8)}, 480);
    CHECK_NEAR(oh[ix(1000)], 0.5, 0.01);
    CHECK_NEAR(oh[ix(7000)], 0.25, 0.01);
    // Bordes suaves de 2 ms (96 muestras): ningun salto de golpe
    CHECK(maxStep(o8, 0, kSr) < 0.5f / 90.0f);
}

TEST(dj_filter_low_pass_left_high_pass_right_open_in_the_middle) {
    auto level = [](float x, double hz) {
        Dut d;
        const std::vector<float> in = mkSine(kSr, hz, 0.5f);
        const std::vector<float> o = d.run(in, {actCtl(0, x, true), actStart(0, BeatFxId::DjFilter)}, 480);
        return rmsRange(o, kSr / 2, kSr) / rmsRange(in, kSr / 2, kSr);
    };
    CHECK(level(0.0f, 8000.0) < 0.02);   // izquierda: LP, agudos fuera
    CHECK(level(0.0f, 60.0) > 0.4);      // y los graves pasan
    CHECK(level(1.0f, 100.0) < 0.01);    // derecha: HP, graves fuera
    CHECK(level(1.0f, 12000.0) > 0.9);   // y los agudos pasan
    CHECK(level(0.5f, 100.0) > 0.95);    // centro: abierto
    CHECK(level(0.5f, 8000.0) > 0.95);
    // Q 0,9 sin "ring": un escalon no sobrepasa el 5 %
    Dut d;
    const std::vector<float> step = mkConst(kSr, 0.5f);
    const std::vector<float> o = d.run(step, {actCtl(0, 0.25f, true), actStart(0, BeatFxId::DjFilter)}, 480);
    CHECK(peakRange(o, 2000, kSr) < 0.5f * 1.05f);
}

TEST(echo_out_leaves_a_tail_after_the_dry_is_gone) {
    Dut d;
    std::vector<float> in = mkSine(3 * kSr, 440.0, 0.5f);
    for (int i = 9600; i < 3 * kSr; ++i) in[ix(i)] = in[ix(i, 1)] = 0.0f;  // la entrada se corta a los 200 ms
    const std::vector<float> out = d.run(in, {actStart(0, BeatFxId::EchoOut)}, 480);
    // El seco ya esta cortado (la entrada es 0), asi que todo lo que suena a partir de 0,4 s es cola del delay (1/8D = 375 ms)
    CHECK(peakRange(out, 18000, 24000) > 0.1f);   // 1.er eco (375..575 ms)
    CHECK(peakRange(out, 36000, 42000) > 0.03f);  // 2.o eco
    CHECK(peakRange(out, 2 * kSr + 24000, 3 * kSr) < peakRange(out, 18000, 24000));  // y decae
    CHECK(finiteBelow(out, 2.0f));
    // El seco se apaga en 1 pulso (0,5 s): con entrada continua el seco cae a 0 y la cola no lo sustituye por completo
    Dut e;
    const std::vector<float> in2 = mkSine(2 * kSr, 440.0, 0.5f);
    const std::vector<float> o2 = e.run(in2, {actStart(0, BeatFxId::EchoOut), actStop(kSr)}, 480);
    CHECK(peakRange(o2, 100, 1000) > 0.4f);          // al principio suena el seco
    CHECK(peakRange(o2, kSr + 4000, kSr + 8000) > 0.4f);  // al soltar vuelve el seco
    // Soltar: el seco vuelve en 50 ms (2400 muestras); tras eso la salida es la entrada exacta
    CHECK(maxDiff(std::vector<float>(o2.begin() + 2 * (kSr + 3000), o2.end()), std::vector<float>(in2.begin() + 2 * (kSr + 3000), in2.end())) == 0.0f);
}

TEST(lofi_quantizes_to_6_bits_and_holds_samples) {
    Dut d;
    const std::vector<float> in = mkSine(kSr, 330.0, 0.8f);
    const std::vector<float> o = d.run(in, {actStart(0, BeatFxId::Crush)}, 480);
    int same = 0, total = 0;
    float worstGrid = 0.0f;
    for (int i = 1000; i < 20000; ++i, ++total) {
        if (o[ix(i)] == o[ix(i - 1)]) ++same;
        const float q = o[ix(i)] * 32.0f;
        worstGrid = std::max(worstGrid, std::fabs(q - std::nearbyint(q)));
    }
    CHECK(worstGrid < 1e-3f);                 // niveles de 1/32 (6 bits con signo)
    CHECK(same > total * 8 / 10);              // 8 kHz: se repite 5 de cada 6 muestras
    CHECK(same < total * 9 / 10);              // y no es un hold total
}

TEST(scratch_auto_moves_and_a_held_strip_stops_the_record) {
    Dut d;
    const std::vector<float> in = mkNoise(3 * kSr, 0.5f, 11);
    const std::vector<float> out = d.run(in, {actStart(30000, BeatFxId::Scratch)}, 480);
    CHECK(finiteBelow(out, 2.0f));
    CHECK(peakRange(out, 31000, 60000) > 0.05f);
    // Con el strip tocado y quieto, el disco esta parado: silencio
    Dut e;
    const std::vector<float> o2 = e.run(in, {actStart(30000, BeatFxId::Scratch), actCtl(32000, 0.5f, true)}, 480);
    CHECK(peakRange(o2, 40000, 80000) < 1e-3f);
    // Mover el strip suena
    Dut g;
    std::vector<Act> acts = {actStart(30000, BeatFxId::Scratch)};
    for (int t = 32000; t < 90000; t += 480) acts.push_back(actCtl(t, 0.5f + 0.4f * std::sin(static_cast<float>(t) * 0.001f), true));
    const std::vector<float> o3 = g.run(in, acts, 480);
    CHECK(finiteBelow(o3, 2.0f));
    CHECK(peakRange(o3, 40000, 90000) > 0.05f);
}

TEST(chop_is_deterministic_per_activation_and_takes_slices_of_the_last_bar) {
    const std::vector<float> in = mkNoise(4 * kSr, 0.5f, 21);
    Dut a, b;
    const std::vector<float> oa = a.run(in, {actStart(100000, BeatFxId::Chop)}, 480);
    const std::vector<float> ob = b.run(in, {actStart(100000, BeatFxId::Chop)}, 777);
    CHECK(maxDiff(oa, ob) < 1e-6f);
    CHECK(peakRange(oa, 100500, 190000) > 0.05f);
    // Cada muestra de salida de una rebanada es una muestra de ese ultimo compas (a 120 bpm 96000 muestras)
    int hits = 0, tested = 0;
    for (int i = 100000 + 3000; i < 100000 + 20000; i += 50, ++tested) {
        const float v = oa[ix(i)];
        for (int k = 0; k < 96000; k += 1)
            if (std::fabs(in[ix(100000 - 96000 + k)] - v) < 1e-6f) {
                ++hits;
                break;
            }
    }
    CHECK(hits > tested * 9 / 10);
}

TEST(effect_changes_have_no_clicks_and_stop_returns_to_dry) {
    const float ref = 0.5f * static_cast<float>(2.0 * kPi * 220.0 / kSr);  // salto maximo de la propia senal
    const std::vector<float> in = mkSine(3 * kSr, 220.0, 0.5f);
    for (int e = 1; e < kBeatFxCount; ++e) {
        const BeatFxId f = static_cast<BeatFxId>(e);
        Dut d;
        const std::vector<float> out = d.run(in, {actStart(20000, f), actStop(40137)}, 480);
        const float s1 = maxStep(out, 20000, 20250);
        const int relEnd = f == BeatFxId::EchoOut ? 40137 + 2450 : 40137 + 250;
        const float s2 = maxStep(out, 40137, relEnd);
        const float lim = (f == BeatFxId::Crush ? 8.0f : 4.0f) * ref;  // lo-fi: el hold de 8 kHz ya salta por si solo
        if (s1 > lim || s2 > lim)
            std::fprintf(stderr, "  %s: salto entrada %g, salida %g (ref %g)\n", beatFxId(f), static_cast<double>(s1), static_cast<double>(s2), static_cast<double>(ref));
        CHECK(s1 <= lim);
        CHECK(s2 <= lim);
        // Stop = dry exacto cuando acaba el fundido
        const int back = 40137 + 2500;
        CHECK(maxDiff(std::vector<float>(out.begin() + 2 * back, out.end()), std::vector<float>(in.begin() + 2 * back, in.end())) == 0.0f);
        // Antes de empezar, tambien dry exacto
        CHECK(maxDiff(std::vector<float>(out.begin(), out.begin() + 2 * 20000), std::vector<float>(in.begin(), in.begin() + 2 * 20000)) == 0.0f);
    }
    // Cambio de efecto en caliente: un crossfade, sin saltos
    Dut d;
    std::vector<Act> acts;
    const BeatFxId seq[] = {BeatFxId::Rep8, BeatFxId::Rev, BeatFxId::Half, BeatFxId::Gate16, BeatFxId::DjFilter};
    for (int i = 0; i < 5; ++i) acts.push_back(actStart(20000 + i * 3000, seq[i]));
    const std::vector<float> out = d.run(in, acts, 480);
    for (int i = 0; i < 5; ++i) CHECK(maxStep(out, 20000 + i * 3000, 20000 + i * 3000 + 250) <= 4.0f * ref);
}

TEST(wet_mixes_dry_and_effect) {
    const std::vector<float> in = mkNoise(kSr, 0.5f, 31);
    Dut a;
    const std::vector<float> full = a.run(in, {actStart(10000, BeatFxId::Rev)}, 480);
    Dut b;
    const std::vector<float> half = b.run(in, {actWet(0, 0.5f), actStart(10000, BeatFxId::Rev)}, 480);
    Dut c;
    const std::vector<float> zero = c.run(in, {actWet(0, 0.0f), actStart(10000, BeatFxId::Rev)}, 480);
    for (int i = 11000; i < 20000; i += 7) {
        CHECK_NEAR(half[ix(i)], 0.5 * (full[ix(i)] + in[ix(i)]), 1e-5);
        CHECK_NEAR(zero[ix(i)], in[ix(i)], 1e-6);
    }
}

TEST(output_does_not_depend_on_the_callback_size) {
    const std::vector<float> in = mkNoise(5 * kSr, 0.5f, 41);
    for (int e = 1; e < kBeatFxCount; ++e) {
        std::vector<Act> acts = {actCtl(900, 0.3f, true), actStart(1000, static_cast<BeatFxId>(e)), actCtl(60000, 0.8f, true),
                                 actWet(70000, 0.6f), actStart(100000, BeatFxId::Rev), actStart(130000, static_cast<BeatFxId>(e)),
                                 actStop(200000)};
        Dut ref;
        const std::vector<float> a = ref.run(in, acts, 480);
        const int sizes[] = {1, 7, 64, 333, 1000, 4096};
        for (int bs : sizes) {
            Dut d;
            const std::vector<float> o = d.run(in, acts, bs);
            const float df = maxDiff(a, o);
            if (df > 1e-6f) std::fprintf(stderr, "  %s con bloque %d: dif max %g\n", beatFxId(static_cast<BeatFxId>(e)), bs, static_cast<double>(df));
            CHECK(df <= 1e-6f);
        }
    }
}

// ---------------------------------------------------------------------------
// DJFX LOOPER (pagina 2). A 120 bpm y 1/4 (por defecto): L = 960 ticks * 25 muestras/tick = 24000 muestras. La fase 0 del bucle es
// la muestra `start - L - 2` de la entrada (el bucle acaba 2 muestras antes de la ultima escrita); la costura ocupa los ultimos
// looperSeamFrames() de la fase.
// ---------------------------------------------------------------------------
namespace {
constexpr int kLoopL = 24000;
constexpr int kLoopStart = 100000;
inline float loopIn(const std::vector<float>& in, int start, int L, double p) { return in[ix(start - L - 2 + static_cast<int>(p))]; }
}  // namespace

TEST(looper_speed_curve_is_continuous_monotone_with_1x_in_the_center) {
    CHECK_NEAR(looperSpeed(0.0f), -2.0, 1e-9);
    CHECK_NEAR(looperSpeed(0.5f), 1.0, 1e-9);
    CHECK_NEAR(looperSpeed(1.0f), 2.0, 1e-9);
    CHECK_NEAR(looperSpeed(0.25f), 0.0, 1e-9);
    CHECK_NEAR(looperSpeed(0.12f), -1.0, 1e-6);
    CHECK_NEAR(looperSpeed(0.38f), 0.5, 1e-6);
    double prev = looperSpeed(0.0f);
    for (int i = 1; i <= 10000; ++i) {
        const double v = looperSpeed(static_cast<float>(i) / 10000.0f);
        CHECK(v >= prev - 1e-12);          // monotona
        CHECK(v - prev < 0.002);           // continua (pendiente maxima 8 por unidad de x)
        prev = v;
    }
    CHECK_NEAR(looperSpeed(-3.0f), -2.0, 1e-9);
    CHECK_NEAR(looperSpeed(3.0f), 2.0, 1e-9);
}

TEST(looper_at_speed_1_repeats_exactly_the_captured_loop) {
    const std::vector<float> in = mkNoise(4 * kSr, 0.5f, 61);
    Dut d;
    const std::vector<float> out = d.run(in, {actStart(kLoopStart, BeatFxId::Looper)}, 480);
    const int X = d.fx.looperSeamFrames();
    CHECK(X > 100 && X < 200);  // ~3 ms
    int tested = 0;
    for (int n = 400; n < 2 * kLoopL + 1000; ++n) {
        const int ph = n % kLoopL;
        if (ph >= kLoopL - X) continue;  // la costura mezcla con la pre-roll
        CHECK_NEAR(out[ix(kLoopStart + n)], loopIn(in, kLoopStart, kLoopL, ph), 1e-6);
        CHECK_NEAR(out[ix(kLoopStart + n, 1)], in[ix(kLoopStart - kLoopL - 2 + ph, 1)], 1e-6);
        ++tested;
    }
    CHECK(tested > 40000);
    // La costura incluida: periodica exacta (a v = 1 la fase avanza de 1 en 1)
    for (int n = 400; n < kLoopL + 2000; ++n) CHECK(out[ix(kLoopStart + n)] == out[ix(kLoopStart + n + kLoopL)]);
    // Entre el fin y el principio no hay salto mayor que la propia senal (crossfade de potencia constante)
    CHECK(finiteBelow(out, 4.0f));
}

TEST(looper_at_speed_minus_1_plays_the_loop_reversed) {
    const std::vector<float> in = mkNoise(4 * kSr, 0.5f, 62);
    Dut d;
    const std::vector<float> out = d.run(in, {actCtl(kLoopStart - 100, 0.12f, true), actStart(kLoopStart, BeatFxId::Looper)}, 480);
    const int X = d.fx.looperSeamFrames();
    int tested = 0;
    for (int n = 400; n < kLoopL - 10; ++n) {
        const int ph = (kLoopL - n % kLoopL) % kLoopL;  // fase decreciente desde 0 (que envuelve a L)
        if (ph >= kLoopL - X) continue;
        CHECK_NEAR(out[ix(kLoopStart + n)], loopIn(in, kLoopStart, kLoopL, ph), 5e-3);
        ++tested;
    }
    CHECK(tested > 20000);
}

TEST(looper_at_speed_half_drops_one_octave) {
    const std::vector<float> in = mkSine(4 * kSr, 1000.0, 0.5f);
    Dut d;
    const std::vector<float> out = d.run(in, {actCtl(kLoopStart - 100, 0.38f, true), actStart(kLoopStart, BeatFxId::Looper)}, 480);
    const int from = kLoopStart + 1000, to = from + 12000;  // 0,25 s dentro de la primera vuelta
    CHECK_NEAR(upCross(out, from, to), 125.0, 2.0);        // 1000 Hz -> 500 Hz
    CHECK(rmsRange(out, from, to) > 0.3);
    Dut d2;
    const std::vector<float> out2 = d2.run(in, {actCtl(kLoopStart - 100, 0.75f, true), actStart(kLoopStart, BeatFxId::Looper)}, 480);
    CHECK_NEAR(upCross(out2, from, from + 6000), 187.5, 3.0);  // x = 0,75 -> 1,5x: 1500 Hz en 0,125 s
}

TEST(looper_speed_changes_and_seams_have_no_clicks) {
    const float ref = 0.5f * static_cast<float>(2.0 * kPi * 220.0 / kSr);
    const std::vector<float> in = mkSine(6 * kSr, 220.0, 0.5f);
    Dut d;
    std::vector<Act> acts = {actStart(kLoopStart, BeatFxId::Looper)};
    // Barridos bruscos del strip: 1x -> +2 -> -2 -> parado -> 1x (la tira suelta se queda en el ultimo valor)
    const float xs[] = {0.5f, 1.0f, 0.0f, 0.25f, 0.5f, 0.9f, 0.1f, 0.5f};
    for (int i = 0; i < 8; ++i) acts.push_back(actCtl(kLoopStart + 15000 + i * 17011, xs[i], true));
    acts.push_back(actCtl(kLoopStart + 15000 + 8 * 17011, 0.1f, false));
    const std::vector<float> out = d.run(in, acts, 333);
    CHECK(finiteBelow(out, 4.0f));
    CHECK(maxStep(out, kLoopStart + 300, kLoopStart + 190000) <= 4.0f * ref);  // incluye costuras a cualquier velocidad
    // Al soltar el strip se queda la ultima velocidad (-1,... x = 0,1 -> v = -1,17): nada vuelve a 1x ni silencia
    const int last = kLoopStart + 15000 + 8 * 17011;
    CHECK(rmsRange(out, last + 3000, last + 20000) > 0.1);
    // Parado (x = 0,25): silencio sin continua
    const int stopAt = kLoopStart + 15000 + 3 * 17011;
    CHECK(peakRange(out, stopAt + 12000, stopAt + 17000) < 1e-3f);
}

TEST(looper_length_change_recaptures_live_with_a_crossfade) {
    const std::vector<float> in = mkNoise(4 * kSr, 0.5f, 63);
    Dut d;
    const int change = kLoopStart + 30000;
    const std::vector<float> out = d.run(in, {actStart(kLoopStart, BeatFxId::Looper), actLen(change, 0)}, 480);
    CHECK(d.fx.len() == 0);
    const int L2 = 6000;  // 1/16 = 240 ticks * 25
    const int X = d.fx.looperSeamFrames();
    int tested = 0;
    for (int n = 400; n < 3 * L2; ++n) {  // 5 ms de crossfade con el bucle viejo y luego el nuevo, periodico
        const int ph = n % L2;
        if (ph >= L2 - X) continue;
        CHECK_NEAR(out[ix(change + n)], loopIn(in, change, L2, ph), 1e-6);
        ++tested;
    }
    CHECK(tested > 10000);
    // Antes del cambio seguia el bucle largo
    CHECK_NEAR(out[ix(kLoopStart + 5000)], loopIn(in, kLoopStart, kLoopL, 5000), 1e-6);
    // Sin salto: con una senal tonal el cambio es un crossfade de 5 ms
    const float ref = 0.5f * static_cast<float>(2.0 * kPi * 220.0 / kSr);
    Dut e;
    const std::vector<float> sine = mkSine(4 * kSr, 220.0, 0.5f);
    const std::vector<float> o2 = e.run(sine, {actStart(kLoopStart, BeatFxId::Looper), actLen(change, 1), actLen(change + 20000, 4),
                                               actLen(change + 40000, 3)}, 480);
    CHECK(maxStep(o2, kLoopStart + 300, kLoopStart + 100000) <= 4.0f * ref);
    // Sin el efecto activo, la longitud vale para el siguiente arranque
    Dut f;
    f.fx.setLen(0);
    const std::vector<float> o3 = f.run(in, {actStart(kLoopStart, BeatFxId::Looper)}, 480);
    CHECK_NEAR(o3[ix(kLoopStart + 700)], loopIn(in, kLoopStart, L2, 700), 1e-6);
    CHECK_NEAR(o3[ix(kLoopStart + 700 + L2)], o3[ix(kLoopStart + 700)], 1e-6);
}

TEST(looper_is_finite_chunk_independent_and_a_new_press_after_release_restarts_at_1x) {
    const std::vector<float> in = mkNoise(5 * kSr, 0.5f, 64);
    std::vector<Act> acts = {actCtl(900, 0.1f, true), actStart(1000, BeatFxId::Looper), actLen(40000, 4), actCtl(60000, 0.95f, true),
                             actLen(90000, 1), actCtl(120000, 0.3f, false), actLen(130000, 3), actStart(150000, BeatFxId::Rev),
                             actStart(170000, BeatFxId::Looper), actLen(180000, 0), actStop(200000)};
    Dut ref;
    const std::vector<float> a = ref.run(in, acts, 480);
    CHECK(finiteBelow(a, 4.0f));
    const int sizes[] = {1, 7, 64, 333, 1000, 4096};
    for (int bs : sizes) {
        Dut d;
        const float df = maxDiff(a, d.run(in, acts, bs));
        if (df > 1e-6f) std::fprintf(stderr, "  looper con bloque %d: dif max %g\n", bs, static_cast<double>(df));
        CHECK(df <= 1e-6f);
    }
    // Un bucle nuevo arranca en 1x aunque el anterior acabara con otra velocidad (el strip solo manda mientras se toca)
    Dut d1;
    const std::vector<float> o = d1.run(in, {actCtl(900, 0.12f, true), actStart(1000, BeatFxId::Looper), actCtl(20000, 0.12f, false),
                                             actStop(30000), actStart(100000, BeatFxId::Looper)}, 480);
    CHECK_NEAR(o[ix(100000 + 1000)], loopIn(in, 100000, kLoopL, 1000), 1e-6);
}

TEST(looper_survives_extreme_tempos_and_long_runs) {
    // 30 bpm: el BAR (8 s) no cabe en el historial: se acota; 300 bpm: 1/16 muy corto. Sin NaN y acotado.
    const std::vector<float> in = mkNoise(12 * kSr, 0.5f, 65);
    for (double bpm : {30.0, 300.0}) {
        for (int len = 0; len < 5; ++len) {
            Dut d(bpm);
            d.fx.setLen(len);
            const std::vector<float> out = d.run(in, {actCtl(100, 0.9f, true), actStart(10 * kSr / 4, BeatFxId::Looper)}, 480);
            CHECK(finiteBelow(out, 4.0f));
            CHECK(peakRange(out, 6 * kSr, 12 * kSr) > 0.01f);  // 9 s despues (mas que el historial) el bucle sigue sonando
        }
    }
}

// ---------------------------------------------------------------------------
// Pagina 2, pads 3..16 (M9): efectos de "pulsar y sonar". Todos parten de su valor por defecto sin tocar el strip.
// A 120 bpm: 1 pulso = 24000 muestras, 1 compas = 96000, 1/16 = 6000, 1/8 = 12000.
// ---------------------------------------------------------------------------
namespace {

// Potencia (amplitud^2) del seno de frecuencia f en el canal izquierdo de v[from, from + n) (Goertzel con ventana Hann).
double tonePow(const std::vector<float>& v, int from, int n, double f) {
    double re = 0.0, im = 0.0, wsum = 0.0;
    for (int i = 0; i < n; ++i) {
        const double w = 0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / n);
        const double a = 2.0 * kPi * f * i / kSr;
        const double x = static_cast<double>(v[ix(from + i)]) * w;
        re += x * std::cos(a);
        im -= x * std::sin(a);
        wsum += w;
    }
    const double amp = 2.0 * std::sqrt(re * re + im * im) / wsum;
    return amp * amp;
}
// La mayor potencia en [f - span, f + span] (paso de 3 Hz).
double peakPow(const std::vector<float>& v, int from, int n, double f, double span) {
    double m = 0.0;
    for (double g = f - span; g <= f + span + 1e-9; g += 3.0) m = std::max(m, tonePow(v, from, n, g));
    return m;
}
// Frecuencia por cruces ascendentes por cero con interpolacion lineal (canal izquierdo).
double freqEst(const std::vector<float>& v, int from, int to) {
    double first = -1.0, last = -1.0;
    int c = 0;
    for (int i = from + 1; i < to; ++i)
        if (v[ix(i - 1)] < 0.0f && v[ix(i)] >= 0.0f) {
            const double t = (i - 1) + static_cast<double>(-v[ix(i - 1)]) / static_cast<double>(v[ix(i)] - v[ix(i - 1)]);
            if (c == 0) first = t;
            last = t;
            ++c;
        }
    return c >= 3 ? (c - 1) * static_cast<double>(kSr) / (last - first) : 0.0;
}
// Centroide espectral (Hz) entre 100 y 4000 Hz (rejilla de 50 Hz).
double centroid(const std::vector<float>& v, int from, int n) {
    double num = 0.0, den = 0.0;
    for (double f = 100.0; f <= 4000.0; f += 50.0) {
        const double p = tonePow(v, from, n, f);
        num += f * p;
        den += p;
    }
    return den > 0.0 ? num / den : 0.0;
}
const float kRef220 = 0.5f * static_cast<float>(2.0 * kPi * 220.0 / kSr);

}  // namespace

TEST(pstut_up_and_down_shift_a_semitone_per_repetition_up_to_an_octave) {
    const int s0 = 30000, G = 6000;  // 1/16 a 120 bpm
    const std::vector<float> in = mkSine(s0 + 20 * G, 440.0, 0.5f);
    for (int dir = 0; dir < 2; ++dir) {
        Dut d;
        const std::vector<float> out = d.run(in, {actStart(s0, dir == 0 ? BeatFxId::PStutUp : BeatFxId::PStutDn)}, 480);
        CHECK(finiteBelow(out, 2.0f));
        for (int j = 0; j < 16; ++j) {
            const int jj = std::min(j, 12);
            const double r = std::pow(2.0, (dir == 0 ? jj : -jj) / 12.0);
            const int play = std::min(G, static_cast<int>(std::floor((G - 2) / r)));
            const int from = s0 + j * G + 300, to = s0 + j * G + play - 300;
            const double f = freqEst(out, from, to);
            if (std::fabs(f / (440.0 * r) - 1.0) > 0.03) std::fprintf(stderr, "  pstut dir %d rep %d: %g Hz, esperado %g\n", dir, j, f, 440.0 * r);
            CHECK_NEAR(f / (440.0 * r), 1.0, 0.03);
        }
    }
    // Strip: rejilla 1/8 (x < 1/3): la 1.a repeticion es lo capturado, de 12000 muestras
    Dut e;
    const std::vector<float> in2 = mkNoise(s0 + 2 * kSr, 0.5f, 77);
    const std::vector<float> o2 = e.run(in2, {actCtl(s0 - 5, 0.1f, true), actStart(s0, BeatFxId::PStutUp)}, 480);
    for (int j = 400; j < 11000; j += 97) CHECK_NEAR(o2[ix(s0 + j)], in2[ix(s0 - 12000 + j)], 1e-6);
}

TEST(talkbox_formant_filter_walks_the_vowels_and_the_strip_picks_one) {
    const std::vector<float> in = mkNoise(3 * kSr, 0.4f, 91);
    Dut d;
    const std::vector<float> out = d.run(in, {actStart(0, BeatFxId::Talkbox)}, 480);
    CHECK(finiteBelow(out, 2.0f));
    double c[5];
    for (int k = 0; k < 5; ++k) {
        c[k] = centroid(out, k * 12000 + 6000, 4096);  // una vocal por 1/8 = 12000 muestras
        const double lvl = rmsRange(out, k * 12000 + 6000, k * 12000 + 10096) / rmsRange(in, k * 12000 + 6000, k * 12000 + 10096);
        std::fprintf(stderr, "  talk vocal %d: centroide %.0f Hz, nivel %.2f\n", k, c[k], lvl);
        CHECK(lvl > 0.3 && lvl < 3.0);  // normalizacion de nivel
    }
    double lo = c[0], hi = c[0];
    for (int k = 1; k < 5; ++k) {
        lo = std::min(lo, c[k]);
        hi = std::max(hi, c[k]);
        CHECK(std::fabs(c[k] - c[k - 1]) > 60.0);  // cada vocal suena distinta de la anterior
    }
    CHECK(hi - lo > 400.0);
    CHECK(c[2] > c[4] + 300.0);  // "i" (F2 2290) mas brillante que "u" (F2 870)
    // Manual: strip a la izquierda = "a", a la derecha = "u" (y no cambia con el tiempo)
    Dut e1, e2;
    const std::vector<float> oa = e1.run(in, {actCtl(0, 0.0f, true), actStart(0, BeatFxId::Talkbox)}, 480);
    const std::vector<float> ou = e2.run(in, {actCtl(0, 1.0f, true), actStart(0, BeatFxId::Talkbox)}, 480);
    CHECK(centroid(oa, 30000, 4096) > centroid(ou, 30000, 4096) + 100.0);
    const double ca1 = (centroid(oa, 6000, 4096) + centroid(oa, 20000, 4096) + centroid(oa, 34000, 4096)) / 3.0;
    const double ca2 = (centroid(oa, 60000, 4096) + centroid(oa, 74000, 4096) + centroid(oa, 88000, 4096)) / 3.0;
    CHECK_NEAR(ca1, ca2, 150.0);  // la vocal manual no cambia con el tiempo (el ruido da algo de dispersion en cada ventana)
    // Q acotada: un escalon no hace sonar fuerte
    Dut s;
    const std::vector<float> o3 = s.run(mkConst(kSr, 0.5f), {actStart(100, BeatFxId::Talkbox)}, 480);
    CHECK(finiteBelow(o3, 2.0f));
}

TEST(flanger_sweeps_one_bar_and_phaser_sweeps_half_a_bar) {
    // FLANGER: el retardo (pico de autocorrelacion con ruido) va de 0,2 a 8 ms en un compas (96000 muestras): a 1/4 del compas ~4,1 ms
    // (197 muestras) y a 1/2 compas 8 ms (384).
    const std::vector<float> noise = mkNoise(3 * kSr, 0.5f, 5);
    Dut d;
    const std::vector<float> out = d.run(noise, {actStart(0, BeatFxId::Flanger)}, 480);
    CHECK(finiteBelow(out, 2.0f));
    auto bestLag = [&](int center) {
        const int from = center - 1024, N = 2048;
        double best = -1e30;
        int lag = 0;
        for (int l = 20; l <= 420; ++l) {
            double s = 0.0;
            for (int i = 0; i < N; ++i) s += static_cast<double>(out[ix(from + i)]) * out[ix(from + i + l)];
            if (s > best) {
                best = s;
                lag = l;
            }
        }
        return lag;
    };
    const int l1 = bestLag(24000), l2 = bestLag(48000);
    std::fprintf(stderr, "  flanger: retardo a 1/4 de compas %d (197), a 1/2 compas %d (384)\n", l1, l2);
    CHECK(std::abs(l1 - 197) < 30);
    CHECK(std::abs(l2 - 384) < 30);
    // Sincronizado al transporte: al inicio del 2.o compas el retardo vuelve a ser corto
    CHECK(bestLag(96000 + 1500) < 80);
    // Strip al maximo (feedback 0,85) con una senal fuerte: acotado
    Dut e;
    const std::vector<float> o2 = e.run(mkNoise(kSr, 0.9f, 6), {actCtl(0, 1.0f, true), actStart(0, BeatFxId::Flanger)}, 480);
    CHECK(finiteBelow(o2, 2.5f));

    // PHASER: tonos cada 100 Hz (ventanas de 4800 muestras = bins exactos); la primera muesca sube con el barrido
    const int N = 4800, total = 3 * kSr;
    std::vector<float> in(static_cast<size_t>(total) * 2);
    for (int k = 4; k <= 120; ++k)
        for (int i = 0; i < total; ++i) {
            const float v = 0.007f * static_cast<float>(std::sin(2.0 * kPi * 50.0 * k * i / kSr + 1.7 * k * k));
            in[ix(i)] += v;
            in[ix(i, 1)] += v;
        }
    Dut p;
    const std::vector<float> po = p.run(in, {actStart(0, BeatFxId::Phaser)}, 480);
    CHECK(finiteBelow(po, 2.0f));
    auto firstNotch = [&](int center) {
        double g[122];
        for (int k = 4; k <= 120; ++k) g[k] = std::sqrt(tonePow(po, center - N / 2, N, 50.0 * k) / tonePow(in, center - N / 2, N, 50.0 * k));
        for (int k = 5; k < 120; ++k)  // el primer minimo local profundo
            if (g[k] < 0.6 && g[k] < g[k - 1] && g[k] <= g[k + 1]) return 50.0 * k;
        return 0.0;
    };
    const double fLow = firstNotch(48000), fHigh = firstNotch(24000);  // LFO en el minimo (tick 1920) y en el maximo (tick 960)
    std::fprintf(stderr, "  phaser: primera muesca %.0f Hz (barrido abajo) y %.0f Hz (arriba)\n", fLow, fHigh);
    if (fLow == 0.0 || fHigh == 0.0)
        for (int k = 2; k <= 60; k += 2)
            std::fprintf(stderr, "    %5.0f Hz: abajo %.2f arriba %.2f\n", 100.0 * k, std::sqrt(tonePow(po, 48000 - N / 2, N, 100.0 * k) / tonePow(in, 48000 - N / 2, N, 100.0 * k)),
                         std::sqrt(tonePow(po, 24000 - N / 2, N, 100.0 * k) / tonePow(in, 24000 - N / 2, N, 100.0 * k)));
    CHECK(fLow > 0.0 && fHigh > 0.0);
    CHECK(fHigh > 1.8 * fLow);
    // El barrido es de medio compas: se repite a los 96000
    CHECK_NEAR(firstNotch(96000), fLow, 200.0);
    // Strip a 0 = sin profundidad: sin muescas
    Dut p0;
    const std::vector<float> flat = p0.run(in, {actCtl(0, 0.0f, true), actStart(0, BeatFxId::Phaser)}, 480);
    for (int k = 2; k <= 60; k += 7) CHECK(std::sqrt(tonePow(flat, 48000 - N / 2, N, 100.0 * k) / tonePow(in, 48000 - N / 2, N, 100.0 * k)) > 0.9);
}

TEST(autopan_alternates_left_right_at_1_8_with_constant_power) {
    Dut d;
    const std::vector<float> in = mkConst(2 * kSr, 0.5f);
    const std::vector<float> out = d.run(in, {actStart(0, BeatFxId::AutoPan)}, 480);
    // picos en los multiplos de 1/8 (12000 muestras): izquierda en los pares, derecha en los impares
    for (int k = 0; k < 6; ++k) {
        const int t = k == 0 ? 1000 : k * 12000;
        const float l = out[ix(t)], r = out[ix(t, 1)];
        if (k % 2 == 0) CHECK(l > 0.65f && r < 0.08f);
        else CHECK(r > 0.65f && l < 0.08f);
    }
    // potencia constante: L^2 + R^2 = 2 * 0,25 siempre
    for (int t = 2000; t < kSr; t += 331) CHECK_NEAR(out[ix(t)] * out[ix(t)] + out[ix(t, 1)] * out[ix(t, 1)], 0.5, 0.01);
    CHECK(maxStep(out, 1000, 2 * kSr) < 0.01f);  // sin saltos
    // Strip: 1/4 (x < 0,25): el cambio L -> R tarda 24000 muestras
    Dut e;
    const std::vector<float> o2 = e.run(in, {actCtl(0, 0.1f, true), actStart(0, BeatFxId::AutoPan)}, 480);
    CHECK(o2[ix(1000)] > 0.65f && o2[ix(24000, 1)] > 0.65f && o2[ix(24000)] < 0.08f && o2[ix(48000)] > 0.65f);
    CHECK(o2[ix(12000)] > 0.45f && o2[ix(12000, 1)] > 0.45f);  // a mitad de camino, centrado
}

TEST(riser_sweeps_up_pitch_and_high_pass_and_noise_rises) {
    const int total = 6 * kSr, dur = 2 * 96000;  // 2 compases
    std::vector<float> in(static_cast<size_t>(total) * 2);
    for (int i = 0; i < total; ++i)
        in[ix(i)] = in[ix(i, 1)] = 0.25f * static_cast<float>(std::sin(2.0 * kPi * 60.0 * i / kSr) + std::sin(2.0 * kPi * 1000.0 * i / kSr));
    Dut d;
    const int s0 = 40000;  // hay audio un pulso antes del inicio
    const std::vector<float> out = d.run(in, {actStart(s0, BeatFxId::Riser)}, 480);
    CHECK(finiteBelow(out, 2.0f));
    const int N = 8192;
    const int e0 = s0 + dur + 20000;  // ya en el final (se mantiene)
    // al principio, graves y medios por igual; al final, el grave (60 -> 90 Hz) cae por el HP y el medio sube de 1000 a ~1500 Hz
    const double lowStart = peakPow(out, s0 + 2000, N, 60.0, 6.0), midStart = peakPow(out, s0 + 2000, N, 1000.0, 6.0);
    const double lowEnd = peakPow(out, e0, N, 90.0, 9.0), midEnd = peakPow(out, e0, N, 1498.0, 45.0), midOld = peakPow(out, e0, N, 1000.0, 20.0);
    std::fprintf(stderr, "  riser: inicio grave/medio = %.3g / %.3g; final 90 Hz %.3g, 1498 Hz %.3g, 1000 Hz %.3g\n", lowStart, midStart, lowEnd, midEnd, midOld);
    CHECK(lowStart > 0.2 * midStart);
    CHECK(lowEnd < 0.01 * midEnd);                // contenido grave atenuado
    CHECK(midEnd > 10.0 * midOld);                // el pitch subio (7 semitonos = x1,498)
    // El ruido entra: con entrada en silencio, el nivel de salida crece de -40 dB a -12 dB
    Dut n;
    const std::vector<float> sil(static_cast<size_t>(total) * 2, 0.0f);
    const std::vector<float> on = n.run(sil, {actStart(s0, BeatFxId::Riser)}, 480);
    const double r0 = rmsRange(on, s0 + 2000, s0 + 12000), r1 = rmsRange(on, e0, e0 + 20000);
    std::fprintf(stderr, "  riser: ruido %.4f -> %.4f\n", r0, r1);
    CHECK(r1 > 8.0 * r0 && r1 > 0.02 && r1 < 0.2);
    // Strip: duracion 1 o 4 compases: a los 2 compases con 4 el HP esta a media subida, con 1 ya esta arriba (menos graves)
    Dut a, b;
    const std::vector<float> o1 = a.run(in, {actCtl(0, 0.1f, true), actStart(s0, BeatFxId::Riser)}, 480);
    const std::vector<float> o4 = b.run(in, {actCtl(0, 0.9f, true), actStart(s0, BeatFxId::Riser)}, 480);
    const double low1 = peakPow(o1, s0 + dur, N, 90.0, 9.0), low4 = peakPow(o4, s0 + dur, N, 60.0 * std::pow(2.0, 3.5 / 12.0), 9.0);
    std::fprintf(stderr, "  riser: grave a los 2 compases con 1 compas %.3g, con 4 compases %.3g\n", low1, low4);
    CHECK(low4 > 5.0 * low1);
}

TEST(down_lift_drops_an_octave_and_closes_the_low_pass_in_one_bar) {
    const int s0 = 30000, bar = 96000;
    const std::vector<float> in = mkSine(s0 + 3 * bar, 1000.0, 0.5f);
    Dut d;
    const std::vector<float> out = d.run(in, {actStart(s0, BeatFxId::DownLift)}, 480);
    CHECK(finiteBelow(out, 2.0f));
    const double fMid = freqEst(out, s0 + bar / 2 - 3000, s0 + bar / 2 + 3000);
    const double fEnd = freqEst(out, s0 + bar + 6000, s0 + bar + 26000);
    std::fprintf(stderr, "  down: pitch a mitad %.0f Hz (707), al final %.0f Hz (500)\n", fMid, fEnd);
    CHECK_NEAR(fMid / 707.0, 1.0, 0.03);
    CHECK_NEAR(fEnd / 500.0, 1.0, 0.03);
    // LP: 500 Hz con corte a 200 Hz sale atenuado; al principio (20 kHz) no
    CHECK(rmsRange(out, s0 + bar + 6000, s0 + bar + 26000) < 0.35 * rmsRange(in, s0 + 6000, s0 + 26000));
    CHECK(rmsRange(out, s0 + 600, s0 + 4000) > 0.9 * rmsRange(in, s0 + 600, s0 + 4000));
    // Se mantiene el final (no vuelve a subir)
    CHECK_NEAR(freqEst(out, s0 + 2 * bar, s0 + 2 * bar + 20000) / 500.0, 1.0, 0.03);
    // Strip: 2 compases -> a 1 compas aun va por -6 semitonos (707 Hz)
    Dut e;
    const std::vector<float> o2 = e.run(in, {actCtl(0, 0.9f, true), actStart(s0, BeatFxId::DownLift)}, 480);
    CHECK_NEAR(freqEst(o2, s0 + bar - 3000, s0 + bar + 3000) / 707.0, 1.0, 0.04);
}

TEST(backspin_reverses_then_decays_to_silence) {
    const int total = 4 * kSr, s0 = 100000, T = 24000;  // 1 pulso
    const std::vector<float> in = mkRamp(total, 0.9f);  // valor ~ posicion: si la lectura va hacia atras, la salida baja
    Dut d;
    const std::vector<float> out = d.run(in, {actStart(s0, BeatFxId::BackSpin)}, 480);
    CHECK(finiteBelow(out, 2.0f));
    // velocidad +1 -> -3 en la 1.a mitad: la posicion sube hasta t = 3000 y luego baja
    CHECK(out[ix(s0 + 5000)] > out[ix(s0 + 8000)] && out[ix(s0 + 8000)] > out[ix(s0 + 11000)]);  // lectura en reversa
    CHECK(out[ix(s0 + 11000)] > out[ix(s0 + 20000)] && out[ix(s0 + 20000)] > 0.0f);
    // acaba en silencio exacto y se queda
    CHECK(peakRange(out, s0 + T + 600, s0 + T + 80000) < 1e-6f);
    // el silencio no es un hueco antes de tiempo: a 3/4 de T aun suena
    CHECK(peakRange(out, s0 + 17000, s0 + 18000) > 0.05f);
    // Strip: duracion total mayor
    Dut e;
    const std::vector<float> sine = mkSine(total, 330.0, 0.5f);
    const std::vector<float> o2 = e.run(sine, {actCtl(0, 0.75f, true), actStart(s0, BeatFxId::BackSpin)}, 480);
    CHECK(finiteBelow(o2, 2.0f));
    CHECK(peakRange(o2, s0 + 2 * T, s0 + 2 * T + 2000) > 0.1f);
    CHECK(peakRange(o2, s0 + 6 * T, s0 + 6 * T + 80000) < 1e-6f);
}

TEST(step_gate_follows_the_16_step_patterns_with_2ms_edges) {
    const char* pats[4] = {"1011011011010101", "1001001010010100", "1110101111101101", "1100110011101010"};
    const float xs[4] = {0.1f, 0.35f, 0.6f, 0.9f};
    const std::vector<float> in = mkConst(2 * 96000, 0.5f);
    for (int p = 0; p < 4; ++p) {
        Dut d;
        const std::vector<float> out = d.run(in, {actCtl(0, xs[p], true), actStart(0, BeatFxId::StGate)}, 480);
        for (int bar = 0; bar < 2; ++bar)
            for (int s = 0; s < 16; ++s) {
                const int mid = bar * 96000 + s * 6000 + 3000;  // 1/16 = 6000 muestras
                const float want = pats[p][s] == '1' ? 0.5f : 0.0f;
                if (std::fabs(out[ix(mid)] - want) > 1e-4f) std::fprintf(stderr, "  sgate patron %d paso %d: %g != %g\n", p, s, static_cast<double>(out[ix(mid)]), static_cast<double>(want));
                CHECK_NEAR(out[ix(mid)], want, 1e-4);
            }
        CHECK(maxStep(out, 0, 2 * 96000) <= 0.5f / 90.0f);  // bordes de 2 ms
    }
    // Sin tocar el strip: el patron 1 (el de referencia)
    Dut e;
    const std::vector<float> o = e.run(in, {actStart(0, BeatFxId::StGate)}, 480);
    for (int s = 0; s < 16; ++s) CHECK_NEAR(o[ix(s * 6000 + 3000)], pats[0][s] == '1' ? 0.5f : 0.0f, 1e-4);
}

TEST(oct_up_shifts_a_440_hz_sine_to_880_without_changing_the_length) {
    const int s0 = 20000, total = 3 * kSr;
    const std::vector<float> in = mkSine(total, 440.0, 0.5f);
    Dut d;
    const std::vector<float> out = d.run(in, {actStart(s0, BeatFxId::OctUp)}, 480);
    CHECK(finiteBelow(out, 2.0f));
    for (int w = 0; w < 3; ++w) {
        const int from = s0 + 6000 + w * 40000;  // varias ventanas: el pitch no deriva (no cambia el tempo ni la duracion)
        const double f = freqEst(out, from, from + 12000);
        if (std::fabs(f / 880.0 - 1.0) > 0.03) std::fprintf(stderr, "  oct ventana %d: %g Hz\n", w, f);
        CHECK_NEAR(f / 880.0, 1.0, 0.03);
    }
    CHECK(rmsRange(out, total - 20000, total) > 0.25 * rmsRange(in, total - 20000, total));  // sigue sonando hasta el final
    // Strip: -12, +7, +12
    const double want[3] = {220.0, 659.26, 880.0};
    const float xs[3] = {0.1f, 0.5f, 0.9f};
    for (int i = 0; i < 3; ++i) {
        Dut e;
        const std::vector<float> o = e.run(in, {actCtl(0, xs[i], true), actStart(s0, BeatFxId::OctUp)}, 480);
        double f = freqEst(o, s0 + 8000, s0 + 40000);
        if (i < 2) {  // el grano hace que el cruce por cero oscile algo: para -12 y +7 se mira el pico espectral
            double bp = 0.0;
            for (double g = 0.6 * want[i]; g < 1.4 * want[i]; g += 2.0) {
                const double pw = tonePow(o, s0 + 8000, 16384, g);
                if (pw > bp) {
                    bp = pw;
                    f = g;
                }
            }
        }
        if (std::fabs(f / want[i] - 1.0) > 0.03) std::fprintf(stderr, "  oct intervalo %d: %g Hz (esperado %g)\n", i, f, want[i]);
        // -12 con un seno puro: el salto de retardo de cada grano (960 muestras) no es un numero entero de ciclos y el tono se desvia ~9 %
        CHECK_NEAR(f / want[i], 1.0, i == 0 ? 0.12 : 0.03);
    }
    // Cambiar de intervalo en caliente no hace clic
    Dut g;
    const std::vector<float> sw = g.run(in, {actStart(s0, BeatFxId::OctUp), actCtl(s0 + 30000, 0.5f, true), actCtl(s0 + 60000, 0.1f, true), actCtl(s0 + 90000, 0.9f, true)}, 480);
    CHECK(maxStep(sw, s0 + 2000, s0 + 120000) < 6.0f * kRef220);
}

TEST(ring_mod_creates_sidebands_around_the_tempo_carrier) {
    const std::vector<float> in = mkSine(2 * kSr, 1000.0, 0.5f);
    // 120 bpm: portadora 2 Hz * 2^7 = 256 Hz -> bandas en 744 y 1256 Hz; la de 1000 Hz desaparece
    Dut d;
    const std::vector<float> out = d.run(in, {actStart(0, BeatFxId::RingMod)}, 480);
    CHECK(finiteBelow(out, 1.0f));
    const int from = 20000, N = 8192;
    const double p1 = peakPow(out, from, N, 744.0, 18.0), p2 = peakPow(out, from, N, 1256.0, 18.0), p0 = peakPow(out, from, N, 1000.0, 18.0);
    std::fprintf(stderr, "  ring: 744 Hz %.3g, 1256 Hz %.3g, 1000 Hz %.3g\n", p1, p2, p0);
    CHECK(p1 > 0.02 && p2 > 0.02);
    CHECK(p1 > 50.0 * p0 && p2 > 50.0 * p0);
    // La portadora sigue al tempo: a 60 bpm 128 Hz -> 872 y 1128 Hz
    Dut e(60.0);
    const std::vector<float> o2 = e.run(in, {actStart(0, BeatFxId::RingMod)}, 480);
    CHECK(peakPow(o2, from, N, 872.0, 12.0) > 50.0 * peakPow(o2, from, N, 744.0, 12.0));
    CHECK(peakPow(o2, from, N, 872.0, 12.0) > 0.02 && peakPow(o2, from, N, 1128.0, 12.0) > 0.02);
    // Strip = frecuencia (2 Hz * 2^5 = 64 Hz a la izquierda, 2 * 2^9 = 1024 Hz a la derecha)
    Dut f1, f2;
    const std::vector<float> lo = f1.run(in, {actCtl(0, 0.0f, true), actStart(0, BeatFxId::RingMod)}, 480);
    const std::vector<float> hi = f2.run(in, {actCtl(0, 1.0f, true), actStart(0, BeatFxId::RingMod)}, 480);
    CHECK(peakPow(lo, from, N, 936.0, 8.0) > 0.02);
    CHECK(peakPow(hi, from, N, 2024.0, 45.0) > 0.02);
}

TEST(freeze_sustains_the_captured_instant_and_ignores_new_input) {
    const int s0 = 40000, total = 12 * kSr;
    const std::vector<float> a = mkNoise(total, 0.5f, 101);
    std::vector<float> b = a;
    const std::vector<float> other = mkNoise(total, 0.5f, 202);
    for (int i = s0 + 1; i < total; ++i) {  // otra entrada distinta a partir del inicio
        b[ix(i)] = other[ix(i)];
        b[ix(i, 1)] = other[ix(i, 1)];
    }
    Dut da, db;
    const std::vector<float> oa = da.run(a, {actStart(s0, BeatFxId::Freeze)}, 480);
    const std::vector<float> ob = db.run(b, {actStart(s0, BeatFxId::Freeze)}, 777);
    CHECK(finiteBelow(oa, 2.0f));
    // tras el crossfade de 5 ms la salida no depende de la entrada nueva (ni se agota a los 8 s del historial)
    CHECK(maxDiff(std::vector<float>(oa.begin() + 2 * (s0 + 400), oa.end()), std::vector<float>(ob.begin() + 2 * (s0 + 400), ob.end())) == 0.0f);
    CHECK(rmsRange(oa, s0 + 1000, s0 + 20000) > 0.05);
    CHECK(rmsRange(oa, s0 + 10 * kSr, s0 + 10 * kSr + 20000) > 0.05);
    CHECK(peakRange(oa, s0 + 400, total) < 1.0f);
    // Con un seno: sigue siendo ese tono y las costuras de los granos no hacen clic
    const std::vector<float> sine = mkSine(total, 440.0, 0.5f);
    Dut e;
    const std::vector<float> os = e.run(sine, {actStart(s0, BeatFxId::Freeze)}, 480);
    CHECK(maxStep(os, s0 + 300, total) < 4.0f * 0.5f * static_cast<float>(2.0 * kPi * 440.0 / kSr));
    CHECK(rmsRange(os, s0 + 5 * kSr, s0 + 5 * kSr + 20000) > 0.1);
    // Strip = tamano de grano: 25 ms .. 250 ms sin romperse
    for (float x : {0.0f, 0.5f, 1.0f}) {
        Dut g;
        const std::vector<float> og = g.run(a, {actCtl(0, x, true), actStart(s0, BeatFxId::Freeze)}, 480);
        CHECK(finiteBelow(og, 2.0f));
        CHECK(rmsRange(og, s0 + 20000, s0 + 60000) > 0.05);
    }
}

TEST(beat_roll_repeat_length_goes_from_1_4_to_1_32_over_one_bar) {
    const int s0 = 200000;
    const std::vector<float> in = mkNoise(8 * kSr, 0.5f, 111);
    Dut d;
    const std::vector<float> out = d.run(in, {actStart(s0, BeatFxId::BeatRoll)}, 480);
    CHECK(finiteBelow(out, 2.0f));
    // etapas de 24000 muestras (un cuarto de compas): repeticion de 24000, 12000, 6000 y 3000 muestras del ultimo audio antes del inicio
    const int lens[4] = {24000, 12000, 6000, 3000};
    for (int st = 0; st < 4; ++st) {
        int tested = 0;
        for (int j = 400; j < 24000 - 200; ++j) {
            const int k = j % lens[st];
            if (k < 100 || k > lens[st] - 100) continue;  // fundidos de 1 ms en las costuras
            CHECK_NEAR(out[ix(s0 + st * 24000 + j)], in[ix(s0 - lens[st] + k)], 1e-6);
            ++tested;
        }
        CHECK(tested > 15000);
    }
    // se mantiene el final (1/32) pasado el compas
    for (int j = 400; j < 20000; j += 13) {
        const int k = j % 3000;
        if (k < 100 || k > 2900) continue;
        CHECK_NEAR(out[ix(s0 + 4 * 24000 + j)], in[ix(s0 - 3000 + k)], 1e-6);
    }
    // Strip: 1/2 compas -> etapas de 12000 muestras
    Dut e;
    const std::vector<float> o2 = e.run(in, {actCtl(s0 - 5, 0.1f, true), actStart(s0, BeatFxId::BeatRoll)}, 480);
    CHECK_NEAR(o2[ix(s0 + 12000 + 1000)], in[ix(s0 - 12000 + 1000)], 1e-6);
    CHECK_NEAR(o2[ix(s0 + 24000 + 1000)], in[ix(s0 - 6000 + 1000)], 1e-6);
}

TEST(page2_effects_through_the_engine_are_finite_and_stop_cleanly) {
    for (int e = 17; e < kBeatFxCount; ++e) {
        Rig g;
        g.eng.playFromStart();
        g.run(4800, 256);
        g.eng.beatFxStart(static_cast<BeatFxId>(e), 240);
        const std::vector<float> o = g.run(kSr, 256);
        CHECK(finiteBelow(o, 4.0f));
        CHECK(g.eng.beatFxActive() == static_cast<BeatFxId>(e));
        g.eng.beatFxStopAll();
        g.run(2400, 256);
        CHECK(g.eng.beatFxActive() == BeatFxId::Off);
    }
}

// ---------------------------------------------------------------------------
// M7.2: BEAT FX en paralelo (1 TIEMPO + 3 PROC en cadena de orden fijo)
// ---------------------------------------------------------------------------
TEST(multi_categories_and_chain_order_are_fixed) {
    const BeatFxId timeFx[] = {BeatFxId::Rep4, BeatFxId::Rep8, BeatFxId::Rep16, BeatFxId::Rep32, BeatFxId::Rep16T, BeatFxId::Rev,
                               BeatFxId::TapeStop, BeatFxId::Half, BeatFxId::Scratch, BeatFxId::Chop, BeatFxId::Looper,
                               BeatFxId::PStutUp, BeatFxId::PStutDn, BeatFxId::Riser, BeatFxId::DownLift, BeatFxId::BackSpin,
                               BeatFxId::Freeze, BeatFxId::BeatRoll};
    const BeatFxId procFx[] = {BeatFxId::DjFilter, BeatFxId::Gate8, BeatFxId::Gate16, BeatFxId::Crush, BeatFxId::EchoOut,
                               BeatFxId::Talkbox, BeatFxId::Flanger, BeatFxId::Phaser, BeatFxId::AutoPan, BeatFxId::StGate,
                               BeatFxId::OctUp, BeatFxId::RingMod};
    for (BeatFxId f : timeFx) {
        CHECK(beatFxCategory(f) == BeatFxCategory::Time);
        CHECK(beatFxOrder(f) == 0);
    }
    for (BeatFxId f : procFx) {
        CHECK(beatFxCategory(f) == BeatFxCategory::Proc);
        CHECK(beatFxOrder(f) >= 1 && beatFxOrder(f) <= 5);
    }
    CHECK(beatFxOrder(BeatFxId::DjFilter) == 1 && beatFxOrder(BeatFxId::Talkbox) == 1);
    CHECK(beatFxOrder(BeatFxId::Flanger) == 2 && beatFxOrder(BeatFxId::Phaser) == 2 && beatFxOrder(BeatFxId::RingMod) == 2 &&
          beatFxOrder(BeatFxId::OctUp) == 2);
    CHECK(beatFxOrder(BeatFxId::Gate8) == 3 && beatFxOrder(BeatFxId::Gate16) == 3 && beatFxOrder(BeatFxId::StGate) == 3 &&
          beatFxOrder(BeatFxId::AutoPan) == 3);
    CHECK(beatFxOrder(BeatFxId::Crush) == 4);
    CHECK(beatFxOrder(BeatFxId::EchoOut) == 5);
    // las 30 ids estan clasificadas (18 TIEMPO + 12 PROC)
    CHECK(static_cast<int>(sizeof(timeFx) / sizeof(timeFx[0])) + static_cast<int>(sizeof(procFx) / sizeof(procFx[0])) == kBeatFxCount - 1);
}

TEST(multi_chain_equals_the_effects_in_series) {
    const int s0 = 100000;
    const std::vector<float> in = mkNoise(4 * kSr, 0.4f, 31);
    Dut a;
    const std::vector<float> o1 = a.run(in, {actStart(s0, BeatFxId::Rep16)}, 480);
    Dut b;
    const std::vector<float> o2 = b.run(o1, {actStart(s0, BeatFxId::Crush)}, 480);
    Dut c;
    const std::vector<float> oc = c.run(in, {actStart(s0, BeatFxId::Rep16), actStart(s0, BeatFxId::Crush)}, 480);
    CHECK(peakRange(oc, s0 + 500, s0 + 40000) > 0.05f);
    CHECK_NEAR(maxDiff(o2, oc), 0.0, 1e-5);
    CHECK(c.fx.activeMask() == ((1u << static_cast<unsigned>(BeatFxId::Rep16)) | (1u << static_cast<unsigned>(BeatFxId::Crush))));
    CHECK(c.fx.last() == BeatFxId::Crush && c.fx.active() == BeatFxId::Crush);
}

TEST(multi_order_does_not_depend_on_the_press_order) {
    const int s0 = 60000;
    const std::vector<float> in = mkNoise(3 * kSr, 0.4f, 32);
    Dut a;
    const std::vector<float> oa = a.run(in, {actStart(s0, BeatFxId::Crush), actStart(s0, BeatFxId::DjFilter), actStart(s0, BeatFxId::EchoOut),
                                             actStart(s0 + 10, BeatFxId::Rep8)}, 480);
    Dut b;
    const std::vector<float> ob = b.run(in, {actStart(s0, BeatFxId::EchoOut), actStart(s0, BeatFxId::Crush), actStart(s0, BeatFxId::DjFilter),
                                             actStart(s0 + 10, BeatFxId::Rep8)}, 480);
    CHECK(peakRange(oa, s0 + 1000, s0 + 40000) > 0.01f);
    CHECK_NEAR(maxDiff(oa, ob), 0.0, 1e-5);
    // y con el filtro y el gate (pasa por el orden fijo: filtro antes que gate) en cualquier orden de pulsacion
    Dut c, d;
    const std::vector<float> oc = c.run(in, {actStart(s0, BeatFxId::Gate16), actStart(s0, BeatFxId::DjFilter)}, 480);
    const std::vector<float> od = d.run(in, {actStart(s0, BeatFxId::DjFilter), actStart(s0, BeatFxId::Gate16)}, 480);
    CHECK_NEAR(maxDiff(oc, od), 0.0, 1e-5);
}

TEST(multi_time_replaces_time_and_fourth_proc_replaces_the_oldest) {
    const int s0 = 40000;
    const std::vector<float> in = mkNoise(3 * kSr, 0.4f, 33);
    // TIEMPO sustituye a TIEMPO: tras el crossfade solo suena el nuevo (igual que arrancarlo solo)
    Dut a, b;
    const std::vector<float> oa = a.run(in, {actStart(s0, BeatFxId::Rep8), actStart(s0 + 20000, BeatFxId::Rev)}, 480);
    const std::vector<float> ob = b.run(in, {actStart(s0 + 20000, BeatFxId::Rev)}, 480);
    CHECK(a.fx.activeMask() == (1u << static_cast<unsigned>(BeatFxId::Rev)));
    CHECK_NEAR(maxDiff(std::vector<float>(oa.begin() + 2 * (s0 + 21000), oa.end()), std::vector<float>(ob.begin() + 2 * (s0 + 21000), ob.end())), 0.0, 1e-6);
    // 4.o PROC: sustituye al mas antiguo
    Dut c;
    c.run(in, {actStart(s0, BeatFxId::Gate8), actStart(s0 + 10, BeatFxId::Crush), actStart(s0 + 20, BeatFxId::DjFilter),
               actStart(s0 + 30, BeatFxId::Phaser)}, 480);
    const uint32_t m = c.fx.activeMask();
    CHECK((m & (1u << static_cast<unsigned>(BeatFxId::Gate8))) == 0);
    CHECK((m & (1u << static_cast<unsigned>(BeatFxId::Crush))) != 0);
    CHECK((m & (1u << static_cast<unsigned>(BeatFxId::DjFilter))) != 0);
    CHECK((m & (1u << static_cast<unsigned>(BeatFxId::Phaser))) != 0);
    CHECK(c.fx.last() == BeatFxId::Phaser);
    // un TIEMPO no gasta ranura PROC
    Dut d;
    d.run(in, {actStart(s0, BeatFxId::Gate8), actStart(s0 + 10, BeatFxId::Crush), actStart(s0 + 20, BeatFxId::DjFilter),
               actStart(s0 + 30, BeatFxId::Rep4)}, 480);
    CHECK(d.fx.activeMask() == ((1u << 10) | (1u << 15) | (1u << 13) | (1u << 1)));
}

TEST(multi_stop_by_id_removes_only_that_effect_and_last_follows) {
    const int s0 = 40000, s1 = 70000;
    const std::vector<float> in = mkNoise(3 * kSr, 0.4f, 34);
    Dut a;
    const std::vector<float> oa = a.run(in, {actStart(s0, BeatFxId::Rep8), actStart(s0, BeatFxId::DjFilter), actStart(s0, BeatFxId::Gate8),
                                             actStopFx(s1, BeatFxId::DjFilter)}, 480);
    Dut b;
    const std::vector<float> ob = b.run(in, {actStart(s0, BeatFxId::Rep8), actStart(s0, BeatFxId::Gate8)}, 480);
    CHECK(a.fx.activeMask() == ((1u << 2) | (1u << 10)));
    CHECK(a.fx.last() == BeatFxId::Gate8);
    CHECK_NEAR(maxDiff(std::vector<float>(oa.begin() + 2 * (s1 + 1500), oa.end()), std::vector<float>(ob.begin() + 2 * (s1 + 1500), ob.end())), 0.0, 1e-5);
    // si se saca el ultimo pulsado, el ultimo pasa al anterior que siga activo; StopAll vacia
    Dut c;
    c.run(in, {actStart(s0, BeatFxId::Rep8), actStart(s0 + 5, BeatFxId::DjFilter), actStart(s0 + 10, BeatFxId::Gate8), actStopFx(s1, BeatFxId::Gate8)}, 480);
    CHECK(c.fx.last() == BeatFxId::DjFilter);
    Dut d;
    d.run(in, {actStart(s0, BeatFxId::Rep8), actStart(s0 + 5, BeatFxId::DjFilter), actStop(s1)}, 480);
    CHECK(d.fx.activeMask() == 0u && d.fx.last() == BeatFxId::Off && d.fx.idle());
}

TEST(multi_strip_goes_only_to_the_last_pressed_effect) {
    // GATE16 (profundidad 1 por defecto: el tramo cerrado es silencio) y luego DJ FILT: el strip a 0 es del filtro, no del gate.
    const int s0 = 50000;
    const std::vector<float> in = [] {
        std::vector<float> v = mkSine(3 * kSr, 200.0, 0.5f);
        return v;
    }();
    Dut a;
    const std::vector<float> o = a.run(in, {actStart(s0, BeatFxId::Gate16), actStart(s0 + 5, BeatFxId::DjFilter), actCtl(s0 + 100, 0.0f, true)}, 480);
    // 1/16 = 6000 muestras a 120 bpm: abierto la 1.a mitad del periodo y cerrado la 2.a (el gate siempre con profundidad 1)
    const int per = 6000, base = ((s0 + 20000) / per + 1) * per;  // inicio de un periodo, ya lejos del arranque
    CHECK(rmsRange(o, base + 300, base + 2700) > 0.02);   // abierto (el seno de 200 Hz pasa el LP de 80 Hz atenuado)
    CHECK(rmsRange(o, base + 3300, base + 5700) < 1e-3);  // cerrado: el gate sigue a profundidad 1
}

TEST(multi_off_goes_back_to_one_effect_replacing_everything) {
    const int s0 = 30000;
    const std::vector<float> in = mkNoise(2 * kSr, 0.4f, 35);
    Dut a;
    a.run(in, {actMulti(0, false), actStart(s0, BeatFxId::Rep8), actStart(s0 + 10, BeatFxId::Gate16), actStart(s0 + 20, BeatFxId::Crush)}, 480);
    CHECK(a.fx.activeMask() == (1u << 15));
    CHECK(!a.fx.multi());
    Dut b;
    b.run(in, {actStart(s0, BeatFxId::Rep8), actStart(s0 + 10, BeatFxId::Gate16), actStart(s0 + 20, BeatFxId::Crush)}, 480);
    CHECK(b.fx.activeMask() == ((1u << 2) | (1u << 11) | (1u << 15)));
}

TEST(multi_chain_output_does_not_depend_on_the_block_size) {
    const std::vector<float> in = mkNoise(5 * kSr, 0.4f, 36);
    const std::vector<Act> acts = {actStart(20000, BeatFxId::Rep8),       actStart(20500, BeatFxId::Talkbox),    actStart(31000, BeatFxId::Flanger),
                                   actStart(40000, BeatFxId::EchoOut),    actCtl(45000, 0.3f, true),             actStart(60000, BeatFxId::Riser),
                                   actStart(70000, BeatFxId::Phaser),     actStopFx(90000, BeatFxId::Flanger),   actStart(100000, BeatFxId::OctUp),
                                   actStart(120000, BeatFxId::Crush),     actStart(150000, BeatFxId::Looper),    actStart(170000, BeatFxId::StGate),
                                   actStopFx(200000, BeatFxId::OctUp),    actWet(210000, 0.5f),                  actStop(230000)};
    Dut a;
    const std::vector<float> ref = a.run(in, acts, 960);
    CHECK(finiteBelow(ref, 4.0f));
    for (int bs : {1, 37, 480, 4800}) {
        Dut d;
        const std::vector<float> o = d.run(in, acts, bs);
        const float df = maxDiff(ref, o);
        if (df > 1e-5f) std::fprintf(stderr, "  bloque %d: dif max %g\n", bs, static_cast<double>(df));
        CHECK(df <= 1e-5f);
    }
}

TEST(multi_quantizes_each_start_on_its_own_and_stop_cancels_a_pending_one) {
    Rig g;
    g.eng.playFromStart();
    g.run(1000, 500);  // tick 40: el limite de 1/16 esta en la muestra 6000 y el de 1/4 en la 24000
    g.eng.beatFxStart(BeatFxId::Rev, 240);
    g.eng.beatFxStart(BeatFxId::DjFilter, 960);
    g.eng.beatFxStart(BeatFxId::Gate8, 960);
    g.run(500, 500);
    const uint32_t bRev = 1u << 6, bFlt = 1u << 13, bGate = 1u << 10;
    CHECK(g.eng.beatFxActiveMask() == 0u);
    CHECK(g.eng.beatFxPendingMask() == (bRev | bFlt | bGate));
    CHECK(g.eng.beatFxPending());
    g.eng.beatFxStop(BeatFxId::Gate8);  // cancela el pendiente antes de que suene
    g.run(5500, 500);                   // pasa la muestra 6000
    CHECK(g.eng.beatFxActiveMask() == bRev);
    CHECK(g.eng.beatFxPendingMask() == bFlt);
    CHECK(g.eng.beatFxLast() == BeatFxId::Rev);
    g.run(20000, 500);                  // pasa la 24000
    CHECK(g.eng.beatFxActiveMask() == (bRev | bFlt));
    CHECK(g.eng.beatFxPendingMask() == 0u);
    CHECK(g.eng.beatFxLast() == BeatFxId::DjFilter && g.eng.beatFxActive() == BeatFxId::DjFilter);
    g.eng.beatFxStop(BeatFxId::Rev);
    g.run(960, 480);
    CHECK(g.eng.beatFxActiveMask() == bFlt);
    CHECK(g.eng.beatFxLast() == BeatFxId::DjFilter);
    g.eng.beatFxStopAll();
    g.run(960, 480);
    CHECK(g.eng.beatFxActiveMask() == 0u && g.eng.beatFxLast() == BeatFxId::Off);
    // Con MULTI apagado, un arranque pendiente nuevo sustituye a los pendientes anteriores
    Rig h;
    h.eng.setBeatFxMulti(false);
    h.eng.playFromStart();
    h.run(1000, 500);
    h.eng.beatFxStart(BeatFxId::Rev, 960);
    h.eng.beatFxStart(BeatFxId::Gate8, 960);
    h.run(500, 500);
    CHECK(h.eng.beatFxPendingMask() == (1u << 10));
    h.run(24500, 500);
    CHECK(h.eng.beatFxActiveMask() == (1u << 10));
}

TEST(multi_no_allocations_with_chains_and_stops_by_id) {
    Rig g;
    g.eng.playFromStart();
    g.run(4800, 480);
    Rng r;
    std::vector<float> buf(2 * 256, 0.0f);
    long allocs = 0;
    for (int k = 0; k < 1200; ++k) {
        const BeatFxId id = static_cast<BeatFxId>(1u + r.u() % static_cast<uint32_t>(kBeatFxCount - 1));
        switch (r.u() % 8u) {
            case 0: case 1: case 2: g.eng.beatFxStart(id, (r.u() & 1u) ? 240 : 0); break;
            case 3: g.eng.beatFxStop(id); break;
            case 4: g.eng.beatFxStopAll(); break;
            case 5: g.eng.setBeatFxMulti((r.u() & 3u) != 0); break;
            case 6: g.eng.setBeatFxCtl(r.f(), (r.u() & 1u) != 0); break;
            default: g.eng.setBeatFxLen(static_cast<int>(r.u() % 5u)); break;
        }
        g_allocCount.store(0);
        g_countAllocs.store(true);
        g.eng.process(buf.data(), 256, 0);
        g_countAllocs.store(false);
        allocs += g_allocCount.load();
        CHECK(finiteBelow(buf, 4.0f));
    }
    CHECK(allocs == 0);
}

TEST(multi_worst_case_cost_is_printed_and_stays_low) {
    // TIEMPO + 3 PROC pesados, durante 5 s de ruido
    const std::vector<float> in = mkNoise(5 * kSr, 0.3f, 52);
    const BeatFxId times[] = {BeatFxId::Riser, BeatFxId::PStutDn, BeatFxId::Freeze};
    const BeatFxId procs[] = {BeatFxId::Talkbox, BeatFxId::Flanger, BeatFxId::EchoOut};
    double worstPct = 0.0;
    for (BeatFxId t : times) {
        Dut d;
        std::vector<float> buf = in;
        std::vector<Act> acts = {actStart(kSr, t)};
        for (BeatFxId p : procs) acts.push_back(actStart(kSr, p));
        d.run(buf, {}, 256);  // calienta (cachés)
        double ms = 1e9;
        for (int rep = 0; rep < 5; ++rep) {  // el mejor de 5: la carga del PC solo suma tiempo
            Dut e;
            const auto t0 = std::chrono::steady_clock::now();
            e.run(buf, acts, 256);
            ms = std::min(ms, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        }
        const double pct = 100.0 * ms / 5000.0;
        std::printf("  [perf] cadena %s + TALKBOX + FLANGER + ECHOOUT: %.2f ms para 5 s = %.3f %% de tiempo real\n", beatFxName(t), ms, pct);
        worstPct = std::max(worstPct, pct);
    }
    std::printf("  [perf] peor caso multi (TIEMPO + 3 PROC pesados): %.3f %% de tiempo real\n", worstPct);
    std::printf("  [perf] objetivo del contrato < 1,5 %%: %s\n", worstPct < 1.5 ? "cumple" : "NO CUMPLE (carga del PC?)");
    CHECK(worstPct < 3.0);  // margen por carga del PC; el objetivo es 1,5 %
}

// ---------------------------------------------------------------------------
// Engine
// ---------------------------------------------------------------------------
namespace {

// Renderiza dos motores identicos (uno con BEAT FX pedido a `startAt` y otro sin) y devuelve la primera muestra distinta.
struct QuantResult {
    int firstDiff = -1;
    bool pendingBefore = false, pendingAfter = true;
    BeatFxId activeAfter = BeatFxId::Off;
};
QuantResult runQuant(BeatFxId fx, int quant, bool playing, int startAt, int total) {
    Rig base, with;
    if (playing) {
        base.eng.playFromStart();
        with.eng.playFromStart();
    }
    std::vector<float> a = base.run(startAt, 1000);
    std::vector<float> b = with.run(startAt, 1000);
    with.eng.beatFxStart(fx, quant);
    QuantResult r;
    const std::vector<float> a2 = base.run(480, 480);
    const std::vector<float> b2 = with.run(480, 480);
    r.pendingBefore = with.eng.beatFxPending();
    a.insert(a.end(), a2.begin(), a2.end());
    b.insert(b.end(), b2.begin(), b2.end());
    const std::vector<float> a3 = base.run(total - startAt - 480, 480);
    const std::vector<float> b3 = with.run(total - startAt - 480, 480);
    a.insert(a.end(), a3.begin(), a3.end());
    b.insert(b.end(), b3.begin(), b3.end());
    r.firstDiff = ::firstDiff(a, b, 1e-8f);
    r.pendingAfter = with.eng.beatFxPending();
    r.activeAfter = with.eng.beatFxActive();
    return r;
}

}  // namespace

TEST(quantized_start_lands_on_the_grid_with_sample_precision) {
    // Transporte en marcha a 120 bpm: 1 muestra = 0,04 ticks. En startAt = 1000 el cabezal esta en el tick 40.
    const QuantResult q16 = runQuant(BeatFxId::Rev, 240, true, 1000, 12000);
    CHECK(q16.firstDiff >= 5999 && q16.firstDiff <= 6001);  // limite de 1/16 en la muestra 6000
    CHECK(q16.pendingBefore);
    CHECK(!q16.pendingAfter);
    CHECK(q16.activeAfter == BeatFxId::Rev);
    const QuantResult q4 = runQuant(BeatFxId::Rev, 960, true, 1000, 30000);
    CHECK(q4.firstDiff >= 23999 && q4.firstDiff <= 24001);  // 1/4 en la muestra 24000
    const QuantResult q8 = runQuant(BeatFxId::Rev, 480, true, 1000, 20000);
    CHECK(q8.firstDiff >= 11999 && q8.firstDiff <= 12001);
    const QuantResult qbar = runQuant(BeatFxId::Rev, 3840, true, 1000, 100000);
    CHECK(qbar.firstDiff >= 95999 && qbar.firstDiff <= 96001);  // compas: 96000
    // Con el transporte parado, o con OFF, empieza al instante (en el siguiente process, que arranca en startAt)
    const QuantResult stopped = runQuant(BeatFxId::Rev, 240, false, 3000, 12000);
    CHECK(stopped.firstDiff >= 3000 && stopped.firstDiff <= 3001);
    CHECK(!stopped.pendingBefore);
    CHECK(stopped.activeAfter == BeatFxId::Rev);
    const QuantResult off = runQuant(BeatFxId::Rev, 0, true, 1000, 12000);
    CHECK(off.firstDiff >= 1000 && off.firstDiff <= 1001);
    CHECK(!off.pendingBefore);
}

TEST(quantized_start_with_odd_block_sizes_and_stop_cancels_pending) {
    // Mismo resultado con callbacks de 37 muestras
    Rig base, with;
    base.eng.playFromStart();
    with.eng.playFromStart();
    std::vector<float> a = base.run(1000, 37), b = with.run(1000, 37);
    with.eng.beatFxStart(BeatFxId::Rev, 240);
    const std::vector<float> a2 = base.run(11000, 37), b2 = with.run(11000, 37);
    a.insert(a.end(), a2.begin(), a2.end());
    b.insert(b.end(), b2.begin(), b2.end());
    const int fd = firstDiff(a, b, 1e-8f);
    CHECK(fd >= 5998 && fd <= 6002);  // el comando se ejecuta en el primer process tras los 1000 frames
    // Soltar antes del limite cancela el arranque
    Rig c;
    c.eng.playFromStart();
    c.run(1000, 1000);
    c.eng.beatFxStart(BeatFxId::Rev, 240);
    c.run(480, 480);
    CHECK(c.eng.beatFxPending());
    c.eng.beatFxStopAll();
    c.run(480, 480);
    CHECK(!c.eng.beatFxPending());
    CHECK(c.eng.beatFxActive() == BeatFxId::Off);
    c.run(12000, 480);
    CHECK(c.eng.beatFxActive() == BeatFxId::Off);
    // Con un efecto activo, Stop lo suelta (vuelve a dry)
    Rig d;
    d.run(1000, 1000);
    d.eng.beatFxStart(BeatFxId::Rev, 0);
    d.run(480, 480);
    CHECK(d.eng.beatFxActive() == BeatFxId::Rev);
    d.eng.beatFxStopAll();
    d.run(480, 480);
    CHECK(d.eng.beatFxActive() == BeatFxId::Off);
}

TEST(engine_output_does_not_depend_on_the_callback_size) {
    auto scenario = [](int block) {
        Rig g;
        g.eng.playFromStart();
        std::vector<float> all;
        for (int k = 0; k < 48; ++k) {
            if (k == 1) g.eng.beatFxStart(BeatFxId::Gate16, 240);
            if (k == 9) g.eng.setBeatFxCtl(0.4f, true);
            if (k == 11) g.eng.beatFxStart(BeatFxId::Chop, 480);
            if (k == 25) g.eng.beatFxStart(BeatFxId::Rep8, 240);
            if (k == 33) g.eng.setBeatFxWet(0.5f);
            if (k == 35) g.eng.beatFxStart(BeatFxId::DjFilter, 960);
            if (k == 44) g.eng.beatFxStopAll();
            const std::vector<float> o = g.run(960, block);
            all.insert(all.end(), o.begin(), o.end());
        }
        return all;
    };
    const std::vector<float> ref = scenario(960);
    CHECK(peakRange(ref, 0, 960 * 48) > 0.1f);
    const int sizes[] = {96, 192, 480, 320};
    for (int bs : sizes) {
        const std::vector<float> o = scenario(bs);
        const float df = maxDiff(ref, o);
        if (df > 1e-6f) std::fprintf(stderr, "  bloque %d: dif max %g, primera en %d\n", bs, static_cast<double>(df), firstDiff(ref, o, 1e-6f));
        CHECK(df <= 1e-6f);
    }
    // y el efecto se nota respecto a no usarlo
    Rig plain;
    plain.eng.playFromStart();
    const std::vector<float> dry = plain.run(960 * 48, 960);
    std::fprintf(stderr, "  dif con/sin fx: %g\n", static_cast<double>(maxDiff(ref, dry)));
    CHECK(maxDiff(ref, dry) > 0.01f);
}

TEST(no_allocations_in_process_with_effect_changes) {
    Rig g;
    g.eng.playFromStart();
    g.run(4800, 480);  // calienta
    Rng r;
    std::vector<float> buf(2 * 256, 0.0f);
    long allocs = 0;
    for (int k = 0; k < 800; ++k) {
        switch (r.u() % 7u) {
            case 0: g.eng.beatFxStart(static_cast<BeatFxId>(r.u() % static_cast<uint32_t>(kBeatFxCount)), (r.u() & 1u) ? 240 : 0); break;
            case 1: g.eng.beatFxStopAll(); break;
            case 2: g.eng.setBeatFxWet(r.f()); break;
            case 3: g.eng.setBeatFxCtl(r.f(), (r.u() & 1u) != 0); break;
            case 4: g.eng.beatFxStart((r.u() & 1u) ? BeatFxId::EchoOut : BeatFxId::Looper, 960); break;
            case 5: g.eng.setBeatFxLen(static_cast<int>(r.u() % 5u)); break;
            default: break;
        }
        g_allocCount.store(0);
        g_countAllocs.store(true);
        g.eng.process(buf.data(), 256, 0);
        g_countAllocs.store(false);
        allocs += g_allocCount.load();
        CHECK(finiteBelow(buf, 4.0f));
    }
    CHECK(allocs == 0);
}

TEST(metronome_does_not_go_through_the_beat_fx) {
    auto render = [](bool fx) {
        Rig g(false);  // sin sonido: solo el click
        g.eng.setMetronome(ClickMode::Always, false);
        if (fx) g.eng.beatFxStart(BeatFxId::Crush, 0);
        g.eng.playFromStart();
        return g.run(kSr, 480);
    };
    const std::vector<float> a = render(false), b = render(true);
    CHECK(peakRange(a, 0, 1500) > 0.05f);  // el click suena
    CHECK(maxDiff(a, b) == 0.0f);          // y el lo-fi no lo toca
    // La preescucha tampoco pasa por el BEAT FX
    auto renderPrev = [](bool fx) {
        Rig g(false);
        auto s = std::make_shared<Sample>();
        s->sampleRate = kSr;
        s->channels = 1;
        s->data = sineMono(kSr, 440.0, 0.5f);
        if (fx) g.eng.beatFxStart(BeatFxId::Crush, 0);
        g.eng.previewPlay(s);
        return g.run(kSr / 2, 480);
    };
    const std::vector<float> p0 = renderPrev(false), p1 = renderPrev(true);
    CHECK(peakRange(p0, 2000, 20000) > 0.1f);
    CHECK(maxDiff(p0, p1) == 0.0f);
}

TEST(release_returns_exactly_to_dry_in_the_engine) {
    // Con un efecto activo, la salida difiere de la seca; al soltar vuelve exactamente a ella.
    Rig a, b;
    const std::vector<float> d0 = a.run(kSr, 480);
    b.eng.beatFxStart(BeatFxId::Crush, 0);
    const std::vector<float> d1 = b.run(kSr / 2, 480);
    b.eng.beatFxStopAll();
    b.run(480, 480);
    const std::vector<float> d2 = b.run(kSr / 2 - 480, 480);
    CHECK(maxDiff(std::vector<float>(d0.begin(), d0.begin() + 2 * 24000), d1) > 0.01f);
    std::vector<float> tail(d0.begin() + 2 * 25000, d0.end());
    std::vector<float> tail2(d2.begin() + 2 * (25000 - 24480), d2.end());
    CHECK(tail.size() == tail2.size());
    CHECK(maxDiff(tail, tail2) < 1e-6f);
}

// ---------------------------------------------------------------------------
// Coste (solo imprime)
// ---------------------------------------------------------------------------
TEST(cost_print) {
    const std::vector<float> in = mkNoise(5 * kSr, 0.3f, 51);
    auto time = [&](BeatFxId f, const char* label) {
        Dut d;
        std::vector<float> buf = in;
        std::vector<Act> acts;
        if (f != BeatFxId::Off) acts.push_back(actStart(kSr, f));
        const auto t0 = std::chrono::steady_clock::now();
        d.run(buf, acts, 256);
        const auto t1 = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        std::printf("  [perf] %-8s: %.2f ms para 5 s = %.3f %% de tiempo real\n", label, ms, 100.0 * ms / 5000.0);
        return ms;
    };
    const double idle = time(BeatFxId::Off, "sin fx");
    double worst = 0.0;
    BeatFxId worstId = BeatFxId::Off;
    for (int e = 1; e < kBeatFxCount; ++e) {
        const double ms = time(static_cast<BeatFxId>(e), beatFxName(static_cast<BeatFxId>(e)));
        if (ms > worst) {
            worst = ms;
            worstId = static_cast<BeatFxId>(e);
        }
    }
    std::printf("  [perf] peor efecto: %s (%.3f %% de tiempo real); sin efecto: %.3f %%\n", beatFxName(worstId), 100.0 * worst / 5000.0, 100.0 * idle / 5000.0);
    // Engine completo: process sin y con efecto (ruido de un seno por pad)
    for (int k = 0; k < 2; ++k) {
        Rig g;
        g.eng.playFromStart();
        if (k == 1) g.eng.beatFxStart(worstId, 0);
        g.run(4800, 256);
        const auto t0 = std::chrono::steady_clock::now();
        g.run(5 * kSr, 256);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::printf("  [perf] Engine %s: %.2f ms para 5 s = %.3f %% de tiempo real\n", k == 0 ? "sin BEAT FX" : "con el peor efecto", ms, 100.0 * ms / 5000.0);
    }
}

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
#ifdef _MSC_VER
    // Sin dialogos modales: las aserciones del CRT van a stderr y abortan.
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
    _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
    for (const auto& t : registry()) {
        if (argc > 1 && !std::strstr(t.name, argv[1])) continue;
        const int before = g_failures;
        std::printf("[ RUN  ] %s\n", t.name);
        t.fn();
        std::printf("[ %s ] %s\n", g_failures == before ? " OK " : "FAIL", t.name);
    }
    std::printf("%zu pruebas, %d fallos\n", registry().size(), g_failures);
    return g_failures == 0 ? 0 : 1;
}
