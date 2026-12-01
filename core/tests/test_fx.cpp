// Pruebas de los FX del mezclador (M6): unidades (FxUnit), textos de parametros y envios/buses del Engine.
// Mini framework copiado de test_engine.cpp.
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
#include <vector>

#include "mk2/engine/engine.hpp"
#include "mk2/engine/fx.hpp"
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
    float f() { return static_cast<float>(u() >> 8) * (1.0f / 16777216.0f); }       // 0..1
    float bi() { return f() * 2.0f - 1.0f; }                                         // -1..1
};

// Procesa `in` (estereo intercalado) por la unidad en bloques de `block` frames.
std::vector<float> runUnit(FxUnit& u, const std::vector<float>& in, int block, double bpm = 120.0) {
    std::vector<float> out(in.size());
    const int frames = static_cast<int>(in.size() / 2);
    FxContext ctx;
    ctx.bpm = bpm;
    ctx.ticksPerSample = bpm * 960.0 / (60.0 * kSr);
    for (int pos = 0; pos < frames; pos += block) {
        const int n = std::min(block, frames - pos);
        ctx.tick = pos * ctx.ticksPerSample;
        u.process(in.data() + 2 * pos, out.data() + 2 * pos, n, ctx);
    }
    return out;
}

FxUnit makeUnit(const FxParams& p, bool insert = false) {
    FxUnit u;
    u.prepare(kSr, 512);
    u.setInsert(insert);
    u.setParams(p, true);
    return u;
}

std::vector<float> impulse(int frames, int at = 0, float a = 1.0f) {
    std::vector<float> v(static_cast<size_t>(frames) * 2, 0.0f);
    v[static_cast<size_t>(at) * 2] = a;
    v[static_cast<size_t>(at) * 2 + 1] = a;
    return v;
}

std::vector<float> sine(int frames, double hz, float amp) {
    std::vector<float> v(static_cast<size_t>(frames) * 2);
    for (int i = 0; i < frames; ++i) {
        const float s = amp * static_cast<float>(std::sin(2.0 * kPi * hz * i / kSr));
        v[static_cast<size_t>(i) * 2] = v[static_cast<size_t>(i) * 2 + 1] = s;
    }
    return v;
}

float peakRange(const std::vector<float>& v, int from, int to) {
    float m = 0.0f;
    for (int i = from; i < to && static_cast<size_t>(i) * 2 + 1 < v.size(); ++i)
        m = std::max(m, std::max(std::fabs(v[static_cast<size_t>(i) * 2]), std::fabs(v[static_cast<size_t>(i) * 2 + 1])));
    return m;
}

double energyRange(const std::vector<float>& v, int from, int to) {
    double e = 0.0;
    for (int i = from; i < to && static_cast<size_t>(i) * 2 + 1 < v.size(); ++i)
        e += static_cast<double>(v[static_cast<size_t>(i) * 2]) * v[static_cast<size_t>(i) * 2] +
             static_cast<double>(v[static_cast<size_t>(i) * 2 + 1]) * v[static_cast<size_t>(i) * 2 + 1];
    return e;
}

bool allFiniteBelow(const std::vector<float>& v, float lim) {
    for (float x : v)
        if (!(std::fabs(x) < lim)) return false;
    return true;
}

float stepVal(int idx, int n) { return static_cast<float>(idx) / static_cast<float>(n - 1); }

std::shared_ptr<const Sample> makeSample(const std::vector<float>& mono) {
    auto s = std::make_shared<Sample>();
    s->sampleRate = kSr;
    s->channels = 1;
    s->data = mono;
    return s;
}

// Motor de pruebas: Engine preparado, parado, con un sample por slot.
struct Rig {
    Engine eng;
    std::vector<float> out;
    Rig() {
        eng.prepare(kSr, 1024);
        eng.setTempo(120.0);
    }
    // Renderiza `frames` frames en callbacks de `block`; devuelve la salida L (si `st` != nullptr, tambien R intercalado).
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
// Textos y tipos
// ---------------------------------------------------------------------------
TEST(fx_types_ids_names_and_text) {
    const FxType all[] = {FxType::Off, FxType::Delay, FxType::Reverb, FxType::Filter, FxType::Vinyl, FxType::Comp};
    for (FxType t : all) {
        FxType back = FxType::Comp;
        CHECK(fxTypeFromId(fxTypeId(t), back));
        CHECK(back == t);
        for (int i = 0; i < kFxParams; ++i) {
            const std::string n = fxParamName(t, i);
            if (t == FxType::Off) CHECK(n.empty());
            else CHECK(!n.empty() && n.size() <= 5);
        }
    }
    FxType dummy;
    CHECK(!fxTypeFromId("nada", dummy));
    CHECK(std::string(fxTypeName(FxType::Reverb)) == "REVERB");
    CHECK(std::string(fxParamName(FxType::Delay, 0)) == "TIME");
    CHECK(std::string(fxParamName(FxType::Comp, 3)) == "GAIN");

    CHECK(fxParamSteps(FxType::Delay, 0) == 10);
    CHECK(fxParamSteps(FxType::Delay, 1) == 0);
    CHECK(fxParamSteps(FxType::Filter, 2) == 3);
    CHECK(fxParamSteps(FxType::Filter, 3) == 8);
    CHECK(fxParamSteps(FxType::Reverb, 0) == 0);

    CHECK(fxParamText(FxType::Delay, 0, stepVal(0, 10), 120) == "1/32");
    CHECK(fxParamText(FxType::Delay, 0, stepVal(4, 10), 120) == "1/8");
    CHECK(fxParamText(FxType::Delay, 0, stepVal(5, 10), 120) == "1/8D");
    CHECK(fxParamText(FxType::Delay, 0, stepVal(9, 10), 120) == "1 BAR");
    CHECK(fxParamText(FxType::Delay, 1, 0.5f, 120) == "48%");  // 47,5 redondea a 48
    CHECK(fxParamText(FxType::Delay, 1, 1.0f, 120) == "95%");
    CHECK(fxParamText(FxType::Reverb, 0, 0.0f, 120) == "0.3s");
    CHECK(fxParamText(FxType::Reverb, 0, 1.0f, 120) == "10.0s");
    CHECK(fxParamText(FxType::Reverb, 2, 0.1f, 120) == "20ms");
    CHECK(fxParamText(FxType::Reverb, 1, 0.4f, 120) == "40%");
    CHECK(fxParamText(FxType::Filter, 2, stepVal(0, 3), 120) == "LP");
    CHECK(fxParamText(FxType::Filter, 2, stepVal(1, 3), 120) == "BP");
    CHECK(fxParamText(FxType::Filter, 2, stepVal(2, 3), 120) == "HP");
    CHECK(fxParamText(FxType::Filter, 3, stepVal(0, 8), 120) == "OFF");
    CHECK(fxParamText(FxType::Filter, 3, stepVal(7, 8), 120) == "1/16");
    CHECK(fxParamText(FxType::Filter, 0, 0.0f, 120) == "20Hz");
    CHECK(fxParamText(FxType::Filter, 0, 1.0f, 120) == "20kHz");
    CHECK(fxParamText(FxType::Comp, 0, 0.5f, 120) == "-20dB");
    CHECK(fxParamText(FxType::Comp, 3, 0.25f, 120) == "+6dB");
    CHECK(fxParamText(FxType::Comp, 1, 0.0f, 120) == "1.0:1");

    const FxParams d = fxDefaults(FxType::Delay);
    CHECK(d.type == FxType::Delay && d.mix == 1.0f);
    CHECK(fxParamText(FxType::Delay, 0, d.p[0], 120) == "1/8");
}

// ---------------------------------------------------------------------------
// Estabilidad: ningun efecto produce NaN/Inf ni sale de rango, ni con cambios bruscos
// ---------------------------------------------------------------------------
TEST(fx_all_types_stay_finite_and_bounded_with_abrupt_changes) {
    const FxType types[] = {FxType::Off, FxType::Delay, FxType::Reverb, FxType::Filter, FxType::Vinyl, FxType::Comp};
    for (int mode = 0; mode < 2; ++mode) {  // 0 = envio, 1 = insert
        for (int startType = 1; startType <= 5; ++startType) {
            Rng rng;
            rng.s += static_cast<uint32_t>(startType * 77 + mode);
            FxUnit u;
            u.prepare(kSr, 512);
            u.setInsert(mode == 1);
            u.setParams(fxDefaults(types[startType]), true);
            const int total = 10 * kSr;
            FxContext ctx;
            ctx.bpm = 120.0;
            ctx.ticksPerSample = 0.04;
            std::vector<float> in, out;
            int pos = 0;
            float worst = 0.0f;
            bool ok = true;
            while (pos < total) {
                const int n = 1 + static_cast<int>(rng.u() % 700u);
                const int m = std::min(n, total - pos);
                // Cada ~50 ms parametros al azar (a veces extremos); cada ~0,7 s cambio de tipo.
                if ((pos / 2400) != ((pos + m) / 2400) || pos == 0) {
                    FxParams p;
                    p.type = u.type();
                    if ((pos / 33600) != ((pos + m) / 33600)) p.type = types[rng.u() % 6u];
                    else if (p.type == FxType::Off) p.type = FxType::Delay;
                    for (float& v : p.p) {
                        const uint32_t k = rng.u() % 5u;
                        v = k == 0 ? 0.0f : (k == 1 ? 1.0f : rng.f());
                    }
                    p.mix = rng.f() < 0.3f ? 1.0f : rng.f();
                    u.setParams(p);
                }
                in.assign(static_cast<size_t>(m) * 2, 0.0f);
                for (int i = 0; i < m; ++i) {
                    float l = 0.5f * rng.bi(), r = 0.5f * rng.bi();
                    if (((pos + i) % 12000) == 0) l = r = 1.0f;
                    in[static_cast<size_t>(i) * 2] = l;
                    in[static_cast<size_t>(i) * 2 + 1] = r;
                }
                out.assign(in.size(), 0.0f);
                ctx.tick = pos * ctx.ticksPerSample;
                u.process(in.data(), out.data(), m, ctx);
                for (float x : out) {
                    if (!(std::fabs(x) < 4.0f)) ok = false;
                    worst = std::max(worst, std::fabs(x));
                }
                pos += m;
            }
            if (!ok) std::fprintf(stderr, "  tipo inicial %d modo %d: pico %g\n", startType, mode, static_cast<double>(worst));
            CHECK(ok);
        }
    }
}

// ---------------------------------------------------------------------------
// DELAY
// ---------------------------------------------------------------------------
TEST(delay_impulse_reappears_at_synced_time) {
    struct Case {
        int step;
        double beats;
    } cases[] = {{4, 0.5}, {6, 1.0}, {5, 0.75}, {0, 0.125}, {9, 4.0}};
    for (const auto& c : cases) {
        FxParams p = fxDefaults(FxType::Delay);
        p.p[0] = stepVal(c.step, 10);
        p.p[1] = 0.0f;  // sin feedback
        p.p[2] = 1.0f;
        p.p[3] = 0.0f;
        FxUnit u = makeUnit(p);
        const int frames = 3 * kSr;
        const std::vector<float> o = runUnit(u, impulse(frames), 256, 120.0);
        int best = 0;
        float bm = 0.0f;
        for (int i = 1; i < frames; ++i)
            if (std::fabs(o[static_cast<size_t>(i) * 2]) > bm) {
                bm = std::fabs(o[static_cast<size_t>(i) * 2]);
                best = i;
            }
        const double expect = c.beats * 0.5 * kSr;  // 120 bpm: negra = 0,5 s
        CHECK_NEAR(best, expect, 1.0);
        CHECK(bm > 0.9f);
    }
}

TEST(delay_time_follows_tempo_and_glides) {
    FxParams p = fxDefaults(FxType::Delay);
    p.p[0] = stepVal(6, 10);  // 1/4
    p.p[1] = 0.0f;
    p.p[2] = 1.0f;
    p.p[3] = 0.0f;
    FxUnit u = makeUnit(p);
    // A 60 bpm el 1/4 dura 1 s.
    const std::vector<float> o = runUnit(u, impulse(2 * kSr), 480, 60.0);
    int best = 0;
    float bm = 0.0f;
    for (int i = 1; i < 2 * kSr; ++i)
        if (std::fabs(o[static_cast<size_t>(i) * 2]) > bm) {
            bm = std::fabs(o[static_cast<size_t>(i) * 2]);
            best = i;
        }
    CHECK_NEAR(best, kSr, 1.0);
}

TEST(delay_feedback_095_decays) {
    FxParams p = fxDefaults(FxType::Delay);
    p.p[0] = stepVal(0, 10);  // 1/32 = 62,5 ms
    p.p[1] = 1.0f;            // 95 %
    p.p[2] = 0.6f;
    p.p[3] = 0.0f;
    for (int ping = 0; ping < 2; ++ping) {
        p.p[3] = static_cast<float>(ping);
        FxUnit u = makeUnit(p);
        const int frames = 12 * kSr;
        const std::vector<float> o = runUnit(u, impulse(frames), 512, 120.0);
        const float first = peakRange(o, 1, kSr / 4);
        const float late = peakRange(o, 10 * kSr, frames);
        CHECK(first > 0.5f);
        CHECK(late < 0.1f * first);
        CHECK(allFiniteBelow(o, 4.0f));
    }
}

TEST(delay_ping_pong_alternates_channels) {
    FxParams p = fxDefaults(FxType::Delay);
    p.p[0] = stepVal(4, 10);  // 250 ms a 120 bpm
    p.p[1] = 0.8f;
    p.p[2] = 1.0f;
    p.p[3] = 1.0f;  // ping-pong completo
    FxUnit u = makeUnit(p);
    const std::vector<float> o = runUnit(u, impulse(kSr), 256, 120.0);
    const int t1 = kSr / 4, t2 = kSr / 2;
    CHECK(std::fabs(o[static_cast<size_t>(t1) * 2]) > 0.5f);       // 1.er eco en L
    CHECK(std::fabs(o[static_cast<size_t>(t1) * 2 + 1]) < 1e-4f);  // R vacio
    CHECK(std::fabs(o[static_cast<size_t>(t2) * 2 + 1]) > 0.1f);   // 2.o eco en R
}

// ---------------------------------------------------------------------------
// REVERB
// ---------------------------------------------------------------------------
TEST(reverb_tail_depends_on_size) {
    double tail[2] = {0, 0}, early[2] = {0, 0};
    for (int k = 0; k < 2; ++k) {
        FxParams p = fxDefaults(FxType::Reverb);
        p.p[0] = k == 0 ? 0.0f : 1.0f;  // 0,3 s / 10 s
        p.p[1] = 0.0f;
        p.p[2] = 0.0f;
        FxUnit u = makeUnit(p);
        Rng rng;
        std::vector<float> in(static_cast<size_t>(8 * kSr) * 2, 0.0f);
        for (int i = 0; i < kSr / 5; ++i) {  // rafaga de ruido de 200 ms
            in[static_cast<size_t>(i) * 2] = 0.5f * rng.bi();
            in[static_cast<size_t>(i) * 2 + 1] = 0.5f * rng.bi();
        }
        const std::vector<float> o = runUnit(u, in, 300);
        early[k] = energyRange(o, kSr / 5, kSr / 5 + kSr / 10);
        tail[k] = energyRange(o, kSr, kSr + kSr / 5);  // 0,8 s despues del final
        const double late = energyRange(o, 5 * kSr, 5 * kSr + kSr / 5);
        CHECK(allFiniteBelow(o, 4.0f));
        if (k == 1) CHECK(late < tail[k]);  // la cola larga tambien decae
        if (k == 1) CHECK(late > 0.0);
    }
    CHECK(tail[0] > 0.0);
    CHECK(tail[1] > 100.0 * tail[0]);  // la cola larga es >20 dB mas fuerte que la corta
    CHECK(early[0] > 0.0 && early[1] > 0.0);
}

TEST(reverb_predelay_and_width) {
    FxParams p = fxDefaults(FxType::Reverb);
    p.p[2] = 1.0f;  // 200 ms
    p.p[3] = 1.0f;
    FxUnit u = makeUnit(p);
    const std::vector<float> o = runUnit(u, impulse(kSr), 256);
    CHECK(peakRange(o, 0, kSr / 10) < 1e-6f);  // nada antes del predelay (~200 ms)
    CHECK(peakRange(o, kSr / 4, kSr / 2) > 1e-3f);
    // WIDTH 0: salida mono.
    p.p[3] = 0.0f;
    FxUnit m = makeUnit(p);
    const std::vector<float> om = runUnit(m, impulse(kSr / 2), 256);
    float diff = 0.0f;
    for (size_t i = 0; i + 1 < om.size(); i += 2) diff = std::max(diff, std::fabs(om[i] - om[i + 1]));
    CHECK(diff < 1e-6f);
}

// ---------------------------------------------------------------------------
// FILTER
// ---------------------------------------------------------------------------
TEST(filter_lp_attenuates_10k_with_low_cut) {
    FxParams p = fxDefaults(FxType::Filter);
    p.p[0] = 0.3f;  // ~160 Hz
    p.p[1] = 0.0f;
    p.p[2] = stepVal(0, 3);  // LP
    p.p[3] = 0.0f;
    FxUnit u = makeUnit(p);
    const std::vector<float> hi = runUnit(u, sine(kSr, 10000.0, 0.8f), 256);
    CHECK(peakRange(hi, kSr / 2, kSr) < 0.01f);
    FxUnit u2 = makeUnit(p);
    const std::vector<float> lo = runUnit(u2, sine(kSr, 40.0, 0.8f), 256);
    CHECK(peakRange(lo, kSr / 2, kSr) > 0.6f);
    // HP: lo contrario.
    p.p[2] = stepVal(2, 3);
    FxUnit u3 = makeUnit(p);
    const std::vector<float> hp = runUnit(u3, sine(kSr, 10000.0, 0.8f), 256);
    CHECK(peakRange(hp, kSr / 2, kSr) > 0.7f);
}

TEST(filter_lfo_moves_cutoff_in_sync_with_transport) {
    FxParams p = fxDefaults(FxType::Filter);
    p.p[0] = 0.5f;
    p.p[1] = 0.0f;
    p.p[2] = stepVal(0, 3);
    p.p[3] = stepVal(3, 8);  // 1 BAR
    FxUnit u = makeUnit(p);
    // Seno de 1 kHz: la amplitud de salida varia con el barrido del corte.
    std::vector<float> o = runUnit(u, sine(2 * kSr, 1500.0, 0.5f), 333);
    float mn = 1e9f, mx = 0.0f;
    for (int w = 0; w < 2 * kSr - 480; w += 480) {
        const float pk = peakRange(o, w, w + 480);
        if (w > 4800) mn = std::min(mn, pk);
        mx = std::max(mx, pk);
    }
    CHECK(mx > 1.5f * mn);
    // Misma salida con otro troceo (el LFO depende del tick, no del bloque).
    FxUnit u2 = makeUnit(p);
    const std::vector<float> o2 = runUnit(u2, sine(2 * kSr, 1500.0, 0.5f), 1000);
    float d = 0.0f;
    for (size_t i = 0; i < o.size(); ++i) d = std::max(d, std::fabs(o[i] - o2[i]));
    CHECK(d < 1e-3f);
}

// ---------------------------------------------------------------------------
// VINYL y COMP
// ---------------------------------------------------------------------------
TEST(vinyl_all_zero_is_transparent) {
    FxParams p;
    p.type = FxType::Vinyl;
    for (float& v : p.p) v = 0.0f;
    p.mix = 1.0f;
    FxUnit u = makeUnit(p, true);
    const std::vector<float> in = sine(kSr, 1000.0, 0.5f);
    const std::vector<float> o = runUnit(u, in, 256);
    CHECK_NEAR(energyRange(o, kSr / 2, kSr) / energyRange(in, kSr / 2, kSr), 1.0, 0.01);
    FxUnit s = makeUnit(p, true);
    const std::vector<float> z = runUnit(s, std::vector<float>(static_cast<size_t>(kSr) * 2, 0.0f), 256);
    CHECK(peakRange(z, 0, kSr) < 1e-7f);  // sin ruido: silencio exacto
}

TEST(vinyl_adds_noise_and_stays_bounded) {
    FxParams p = fxDefaults(FxType::Vinyl);
    p.p[0] = 1.0f;
    p.p[1] = 1.0f;
    p.p[2] = 1.0f;
    p.p[3] = 1.0f;
    FxUnit u = makeUnit(p);
    const std::vector<float> o = runUnit(u, std::vector<float>(static_cast<size_t>(2 * kSr) * 2, 0.0f), 256);
    CHECK(energyRange(o, 0, 2 * kSr) > 1e-4);
    CHECK(allFiniteBelow(o, 1.6f));
}

TEST(comp_reduces_peak_of_loud_sine) {
    FxParams p = fxDefaults(FxType::Comp);
    p.p[0] = 0.5f;  // -20 dB
    p.p[1] = 0.6f;  // ~6:1
    p.p[2] = 0.3f;
    p.p[3] = 0.0f;  // sin make-up
    FxUnit u = makeUnit(p);
    const std::vector<float> in = sine(kSr, 440.0, 0.9f);
    const std::vector<float> o = runUnit(u, in, 256);
    const float pin = peakRange(in, kSr / 2, kSr), pout = peakRange(o, kSr / 2, kSr);
    CHECK(pout < 0.6f * pin);
    CHECK(pout > 0.05f);
    // Make-up de +12 dB sube el nivel.
    p.p[3] = 0.5f;
    FxUnit u2 = makeUnit(p);
    const std::vector<float> o2 = runUnit(u2, in, 256);
    CHECK(peakRange(o2, kSr / 2, kSr) > 2.0f * pout);
}

TEST(insert_mix_zero_is_dry_and_off_is_passthrough) {
    FxParams p = fxDefaults(FxType::Delay);
    p.mix = 0.0f;
    FxUnit u = makeUnit(p, true);
    const std::vector<float> in = sine(4800, 300.0, 0.5f);
    const std::vector<float> o = runUnit(u, in, 100);
    float d = 0.0f;
    for (size_t i = 0; i < in.size(); ++i) d = std::max(d, std::fabs(in[i] - o[i]));
    CHECK(d < 1e-6f);
    FxUnit off = makeUnit(FxParams(), true);
    const std::vector<float> o2 = runUnit(off, in, 100);
    CHECK(o2 == in);
    FxUnit offSend = makeUnit(FxParams(), false);
    const std::vector<float> o3 = runUnit(offSend, in, 100);
    CHECK(peakRange(o3, 0, 2400) == 0.0f);
}

TEST(type_change_crossfades_without_click) {
    FxParams p = fxDefaults(FxType::Filter);
    p.p[0] = 1.0f;  // abierto
    FxUnit u = makeUnit(p, true);
    const std::vector<float> in = sine(kSr, 220.0, 0.5f);
    std::vector<float> o(in.size());
    FxContext ctx;
    ctx.ticksPerSample = 0.04;
    u.process(in.data(), o.data(), 12000, ctx);
    FxParams q = fxDefaults(FxType::Reverb);
    u.setParams(q);
    u.process(in.data() + 24000, o.data() + 24000, kSr - 12000, ctx);
    // Sin saltos grandes entre muestras consecutivas (un seno de 220 Hz a 0,5 cambia < 0,05/muestra).
    float jump = 0.0f;
    for (int i = 12001; i < 20000; ++i)
        jump = std::max(jump, std::fabs(o[static_cast<size_t>(i) * 2] - o[static_cast<size_t>(i - 1) * 2]));
    CHECK(jump < 0.1f);
    CHECK(u.type() == FxType::Reverb);
}

// ---------------------------------------------------------------------------
// Engine: envios, buses, mute, troceo, medidores
// ---------------------------------------------------------------------------
namespace {
void setupSendRig(Rig& g, FxType t, float sendA, float sendB = 0.0f) {
    FxParams a = fxDefaults(t);
    if (t == FxType::Delay) {
        a.p[0] = stepVal(4, 10);  // 1/8 = 250 ms a 120 bpm
        a.p[1] = 0.0f;
        a.p[2] = 1.0f;
        a.p[3] = 0.0f;
    }
    g.eng.setFx(0, a);
    FxParams off;
    g.eng.setFx(1, off);
    PadParams pp;
    pp.sendA = sendA;
    pp.sendB = sendB;
    g.eng.sampler().setPadParams(0, pp);
    g.run(4800);  // aplica la config y deja pasar el cambio de tipo (~16 ms)
}
}  // namespace

TEST(engine_defaults_and_control_copies) {
    Engine e;
    e.prepare(kSr, 512);
    CHECK(e.fx(0).type == FxType::Reverb);
    CHECK(e.fx(1).type == FxType::Delay);
    CHECK(e.fx(2).type == FxType::Off);
    CHECK(e.fx(0).mix == 1.0f && e.fx(1).mix == 1.0f);
    CHECK(e.busReturnDb(0) == 0.0f && e.busReturnDb(1) == 0.0f);
    FxParams p = fxDefaults(FxType::Comp);
    p.p[0] = 2.0f;  // fuera de rango: se limita
    e.setFx(2, p);
    CHECK(e.fx(2).type == FxType::Comp);
    CHECK(e.fx(2).p[0] == 1.0f);
    e.setBusReturnDb(1, 30.0f);
    CHECK(e.busReturnDb(1) == 6.0f);
    e.setBusReturnDb(0, -100.0f);
    CHECK(e.busReturnDb(0) == -60.0f);
    e.setFx(7, p);  // unidad invalida: ignorada
    CHECK(e.fx(7).type == FxType::Off);
}

TEST(send_a_with_delay_produces_echo_and_send_zero_does_not) {
    float echo[2] = {0, 0};
    for (int k = 0; k < 2; ++k) {
        Rig g;
        std::vector<float> d(64, 0.0f);
        d[0] = 1.0f;
        g.eng.sampler().setSample(0, makeSample(d));
        setupSendRig(g, FxType::Delay, k == 0 ? 1.0f : 0.0f);
        g.eng.sampler().noteOn(0, 127);
        const std::vector<float> o = g.run(kSr);
        // Dry: el impulso en la muestra 0; eco: 250 ms despues (+-1 muestra).
        CHECK(std::fabs(o[0]) > 0.5f);
        echo[k] = peakRange(o, 12000 - 1, 12000 + 2);
        if (k == 1) CHECK(peakRange(o, 100, kSr) < 1e-6f);
    }
    CHECK(echo[0] > 0.5f);
    CHECK(echo[1] < 1e-6f);
}

TEST(send_b_and_return_level) {
    Rig g;
    std::vector<float> d(64, 0.0f);
    d[0] = 1.0f;
    g.eng.sampler().setSample(0, makeSample(d));
    FxParams b = fxDefaults(FxType::Delay);
    b.p[0] = stepVal(4, 10);
    b.p[1] = 0.0f;
    b.p[2] = 1.0f;
    b.p[3] = 0.0f;
    g.eng.setFx(1, b);
    g.eng.setFx(0, FxParams());
    PadParams pp;
    pp.sendB = 0.5f;
    g.eng.sampler().setPadParams(0, pp);
    g.run(4800);
    g.eng.sampler().noteOn(0, 127);
    const std::vector<float> o0 = g.run(kSr);
    const float e0 = peakRange(o0, 11999, 12002);
    CHECK_NEAR(e0, 0.5f * 0.7071f, 0.02);  // pan central de un sample mono (-3 dB) x envio 0,5
    // Retorno -6 dB: la mitad.
    Rig h;
    h.eng.sampler().setSample(0, makeSample(d));
    h.eng.setFx(1, b);
    h.eng.setFx(0, FxParams());
    h.eng.setBusReturnDb(1, -6.0206f);
    h.eng.sampler().setPadParams(0, pp);
    h.run(4800);
    h.eng.sampler().noteOn(0, 127);
    const std::vector<float> o1 = h.run(kSr);
    CHECK_NEAR(peakRange(o1, 11999, 12002), 0.5 * e0, 0.02);
}

TEST(mute_cuts_the_send_too) {
    float level[2] = {0, 0};
    for (int k = 0; k < 2; ++k) {
        Rig g;
        g.eng.sampler().setSample(0, makeSample(std::vector<float>(2 * kSr, 0.5f)));
        // Delay de 62,5 ms sin feedback: el retorno de una nota constante es otra constante.
        FxParams a = fxDefaults(FxType::Delay);
        a.p[0] = stepVal(0, 10);
        a.p[1] = 0.0f;
        a.p[2] = 1.0f;
        a.p[3] = 0.0f;
        g.eng.setFx(0, a);
        g.eng.setFx(1, FxParams());
        PadParams pp;
        pp.sendA = 1.0f;
        g.eng.sampler().setPadParams(0, pp);
        g.run(4800);
        g.eng.sampler().noteOn(0, 127);
        g.run(kSr / 4);
        if (k == 1) g.eng.setSlotMute(0, true);
        const std::vector<float> o = g.run(kSr / 2);
        level[k] = o[o.size() - 2];
    }
    CHECK_NEAR(level[0], 2.0 * 0.5 * 0.7071, 0.02);  // dry + eco
    CHECK_NEAR(level[1], 0.5 * 0.7071, 0.02);        // solo dry (la voz en curso sigue; el envio se corta)
}

TEST(output_is_identical_for_any_callback_split) {
    std::vector<float> ref;
    const int blocks[] = {480, 64, 1000, 1024, 77};
    for (int bi = 0; bi < 5; ++bi) {
        Rig g;
        Rng rng;
        std::vector<float> noise(kSr / 2);
        for (float& x : noise) x = 0.6f * rng.bi();
        g.eng.sampler().setSample(0, makeSample(noise));
        g.eng.sampler().setSample(1, makeSample(noise));
        PadParams pp;
        pp.sendA = 0.7f;
        pp.sendB = 0.4f;
        pp.attackMs = 3.0f;
        g.eng.sampler().setPadParams(0, pp);
        pp.pan = -0.5f;
        g.eng.sampler().setPadParams(1, pp);
        g.eng.setFx(0, fxDefaults(FxType::Reverb));
        FxParams b = fxDefaults(FxType::Delay);
        b.p[3] = 1.0f;
        b.p[1] = 0.6f;
        g.eng.setFx(1, b);
        FxParams m = fxDefaults(FxType::Filter);
        m.p[3] = stepVal(5, 8);  // LFO 1/4
        m.p[1] = 0.5f;
        m.mix = 0.6f;
        g.eng.setFx(2, m);
        g.eng.setBusReturnDb(0, -3.0f);
        g.eng.setMetronome(ClickMode::Always, false);
        g.eng.eventAdd(0, 0, 100, 0);
        g.eng.eventAdd(1, 480, 90, 0);   // muestra 12000
        g.eng.eventAdd(0, 777, 127, 0);  // muestra 19425
        g.eng.play();
        const std::vector<float> o = g.run(kSr, blocks[bi]);
        CHECK(allFiniteBelow(o, 1.0f));
        if (bi == 0) {
            ref = o;
            CHECK(peakRange(o, 0, kSr) > 0.1f);
        } else {
            float d = 0.0f;
            for (size_t i = 0; i < o.size(); ++i) d = std::max(d, std::fabs(o[i] - ref[i]));
            if (d > 2e-4f) std::fprintf(stderr, "  bloque %d: dif max %g\n", blocks[bi], static_cast<double>(d));
            CHECK(d < 2e-4f);
        }
    }
}

TEST(meters_report_slot_and_fx_levels) {
    Rig g;
    g.eng.sampler().setSample(0, makeSample(std::vector<float>(kSr, 0.5f)));
    PadParams pp;
    pp.sendA = 1.0f;
    g.eng.sampler().setPadParams(0, pp);
    g.run(4800);
    CHECK(g.eng.slotMeter(0) == 0.0f);
    g.eng.sampler().noteOn(0, 127);
    g.run(2400);
    CHECK_NEAR(g.eng.slotMeter(0), 0.5 * 0.7071, 0.01);
    CHECK(g.eng.slotMeter(1) == 0.0f);
    CHECK(g.eng.fxMeter(0, 0) > 0.0f);
    CHECK(g.eng.fxMeter(2, 0) > 0.1f);
    CHECK(g.eng.fxMeter(1, 0) == 0.0f);
    CHECK(g.eng.fxMeter(9, 0) == 0.0f);
    // Tras acabar la nota (a 1 s) el medidor cae ~20 dB/s: 2 s despues esta por debajo de -30 dB.
    g.run(3 * kSr);
    CHECK(g.eng.slotMeter(0) < 0.5f * 0.7071f * 0.04f);
}

TEST(final_output_keeps_master_gain_and_soft_clip_after_fx) {
    Rig g;
    g.eng.sampler().setSample(0, makeSample(std::vector<float>(kSr, 1.0f)));
    g.eng.setFx(0, FxParams());
    g.eng.setFx(1, FxParams());
    g.eng.sampler().setMasterGainDb(12.0f);  // satura: soft-clip < 1
    g.eng.sampler().noteOn(0, 127);
    const std::vector<float> o = g.run(kSr / 2);
    CHECK(peakRange(o, 0, kSr / 2) <= 1.0f);
    CHECK(peakRange(o, kSr / 4, kSr / 2) > 0.95f);
    CHECK(g.eng.sampler().clippedBlocks() > 0);
    CHECK(g.eng.sampler().peakL() > 0.9f && g.eng.sampler().peakL() <= 1.0f);
}

TEST(process_with_fx_does_not_allocate) {
    Rig g;
    g.eng.sampler().setSample(0, makeSample(std::vector<float>(kSr, 0.3f)));
    g.eng.sampler().setSample(1, makeSample(std::vector<float>(kSr, 0.2f)));
    PadParams pp;
    pp.sendA = 0.8f;
    pp.sendB = 0.8f;
    g.eng.sampler().setPadParams(0, pp);
    g.eng.sampler().setPadParams(1, pp);
    std::vector<float> buf(2 * 480);
    g.eng.process(buf.data(), 480, 0);  // calentamiento
    const FxType types[] = {FxType::Delay, FxType::Reverb, FxType::Filter, FxType::Vinyl, FxType::Comp, FxType::Off};
    // Los comandos se encolan fuera del conteo (la cola es SPSC con mutex del lado productor).
    for (int i = 0; i < 12; ++i) {
        g.eng.setFx(i % 3, fxDefaults(types[i % 6]));
        g.eng.setBusReturnDb(i % 2, -3.0f * static_cast<float>(i));
    }
    g.eng.sampler().noteOn(0, 100);
    g.eng.sampler().noteOn(1, 100);
    g_allocCount = 0;
    g_countAllocs = true;
    for (int b = 0; b < 150; ++b) {
        if (b % 10 == 0) g.eng.process(buf.data(), 480, 0);
        else g.eng.process(buf.data(), 480, 0);
    }
    g_countAllocs = false;
    CHECK(g_allocCount.load() == 0L);
    for (int i = 0; i < 6; ++i) {  // cambios de tipo durante el proceso (cola ya encolada fuera del conteo)
        g.eng.setFx(0, fxDefaults(types[i]));
        g.eng.setFx(2, fxDefaults(types[(i + 2) % 6]));
    }
    g_allocCount = 0;
    g_countAllocs = true;
    for (int b = 0; b < 100; ++b) g.eng.process(buf.data(), 480, 0);
    g_countAllocs = false;
    CHECK(g_allocCount.load() == 0L);
}

TEST(idle_bus_is_skipped_but_wakes_on_new_send) {
    Rig g;
    std::vector<float> d(64, 0.0f);
    d[0] = 1.0f;
    g.eng.sampler().setSample(0, makeSample(d));
    FxParams a = fxDefaults(FxType::Delay);
    a.p[0] = stepVal(4, 10);
    a.p[1] = 0.0f;
    a.p[2] = 1.0f;
    a.p[3] = 0.0f;
    g.eng.setFx(0, a);
    g.eng.setFx(1, FxParams());
    PadParams pp;
    pp.sendA = 1.0f;
    g.eng.sampler().setPadParams(0, pp);
    g.run(4800);
    g.eng.sampler().noteOn(0, 127);
    g.run(kSr);
    g.run(4 * kSr);  // >2 s en silencio: el bus se duerme
    g.eng.sampler().noteOn(0, 127);
    const std::vector<float> o = g.run(kSr);
    CHECK(peakRange(o, 11999, 12002) > 0.5f);
}

TEST(perf_three_units_32_voices_reports_time) {
    Rig g;
    Rng rng;
    std::vector<float> noise(4 * kSr);
    for (float& x : noise) x = 0.05f * rng.bi();
    auto smp = makeSample(noise);
    PadParams pp;
    pp.sendA = 0.5f;
    pp.sendB = 0.5f;
    pp.mode = PadParams::OneShot;
    for (int i = 0; i < 32; ++i) {
        g.eng.sampler().setSample(i, smp);
        g.eng.sampler().setPadParams(i, pp);
    }
    g.eng.setFx(0, fxDefaults(FxType::Reverb));
    g.eng.setFx(1, fxDefaults(FxType::Delay));
    g.eng.setFx(2, fxDefaults(FxType::Comp));
    g.run(4800);
    for (int i = 0; i < 32; ++i) g.eng.sampler().noteOn(i, 100);
    const int frames = 3 * kSr;
    const auto t0 = std::chrono::steady_clock::now();
    const std::vector<float> o = g.run(frames, 256);
    const auto t1 = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    std::printf("  [perf] 32 voces + 3 FX (REVERB, DELAY, COMP): %.1f ms para %.1f s de audio = %.1f %% de tiempo real\n", ms,
                static_cast<double>(frames) / kSr, 100.0 * ms / (1000.0 * frames / kSr));
    CHECK(allFiniteBelow(o, 1.0001f));
    // Por unidad (insert, 10 s de ruido).
    const FxType types[] = {FxType::Delay, FxType::Reverb, FxType::Filter, FxType::Vinyl, FxType::Comp};
    for (FxType t : types) {
        FxUnit u = makeUnit(fxDefaults(t), true);
        std::vector<float> in(static_cast<size_t>(5 * kSr) * 2);
        for (float& x : in) x = 0.3f * rng.bi();
        const auto a = std::chrono::steady_clock::now();
        runUnit(u, in, 256);
        const auto b = std::chrono::steady_clock::now();
        const double us = std::chrono::duration<double, std::milli>(b - a).count();
        std::printf("  [perf] %-6s: %.1f ms para 5 s = %.2f %% de tiempo real\n", fxTypeName(t), us, 100.0 * us / 5000.0);
    }
}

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
