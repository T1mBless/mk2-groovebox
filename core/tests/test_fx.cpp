// Pruebas de los FX y el mezclador (M6 / M6.1): efectos (FxUnit, Eq3), textos de parametros, canales de pad, programas, AUX,
// cadena MASTER, reserva de efectos y memoria bajo demanda del Engine. Mini framework copiado de test_engine.cpp.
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

FxUnit makeUnit(const FxParams& p) {
    FxUnit u;
    u.prepare(kSr);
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

float maxDiff(const std::vector<float>& a, const std::vector<float>& b) {
    float d = 0.0f;
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i) d = std::max(d, std::fabs(a[i] - b[i]));
    return a.size() == b.size() ? d : 1e9f;
}

float stepVal(int idx, int n) { return static_cast<float>(idx) / static_cast<float>(n - 1); }

std::shared_ptr<const Sample> makeSample(const std::vector<float>& mono) {
    auto s = std::make_shared<Sample>();
    s->sampleRate = kSr;
    s->channels = 1;
    s->data = mono;
    return s;
}

// Estereo: `l` y `r` intercalados.
std::shared_ptr<const Sample> makeStereoSample(const std::vector<float>& l, const std::vector<float>& r) {
    auto s = std::make_shared<Sample>();
    s->sampleRate = kSr;
    s->channels = 2;
    s->data.resize(l.size() * 2);
    for (size_t i = 0; i < l.size(); ++i) {
        s->data[2 * i] = l[i];
        s->data[2 * i + 1] = r[i];
    }
    return s;
}

std::vector<float> sineMono(int frames, double hz, float amp) {
    std::vector<float> v(static_cast<size_t>(frames));
    for (int i = 0; i < frames; ++i) v[static_cast<size_t>(i)] = amp * static_cast<float>(std::sin(2.0 * kPi * hz * i / kSr));
    return v;
}

// Motor de pruebas: Engine preparado, parado, con un sample por slot.
struct Rig {
    Engine eng;
    std::vector<float> out;
    Rig() {
        eng.prepare(kSr, 1024);
        eng.setTempo(120.0);
    }
    // Renderiza `frames` frames en callbacks de `block`; devuelve la salida estereo intercalada.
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

FxParams delayNoFb(int step = 4) {
    FxParams a = fxDefaults(FxType::Delay);
    a.p[0] = stepVal(step, 10);  // 4 = 1/8 = 250 ms a 120 bpm
    a.p[1] = 0.0f;
    a.p[2] = 1.0f;
    a.p[3] = 0.0f;
    return a;
}

// Gana (dB) de un Eq3 a la frecuencia dada, con el seno ya asentado.
double eqGainDb(float lowDb, float midDb, float midHz, float highDb, double f) {
    Eq3 e;
    e.prepare(kSr);
    e.setTargets(lowDb, midDb, midHz, highDb, true);
    const int frames = 2 * kSr;
    std::vector<float> v = sine(frames, f, 0.1f);
    e.process(v.data(), frames);
    const double rin = 0.1 / std::sqrt(2.0);
    double acc = 0.0;
    int n = 0;
    for (int i = frames - kSr / 2; i < frames; ++i, ++n) acc += static_cast<double>(v[static_cast<size_t>(i) * 2]) * v[static_cast<size_t>(i) * 2];
    return 20.0 * std::log10(std::sqrt(acc / n) / rin);
}

}  // namespace

// ---------------------------------------------------------------------------
// Textos y tipos
// ---------------------------------------------------------------------------
TEST(fx_types_ids_names_and_text) {
    const FxType all[] = {FxType::Off,  FxType::Delay, FxType::Reverb, FxType::Filter, FxType::Vinyl,
                          FxType::Comp, FxType::Eq,    FxType::Chorus, FxType::Drive};
    for (FxType t : all) {
        FxType back = FxType::Comp;
        CHECK(fxTypeFromId(fxTypeId(t), back));
        CHECK(back == t);
        for (int i = 0; i < kFxParams; ++i) {
            const std::string n = fxParamName(t, i);
            if (t == FxType::Off) CHECK(n.empty());
            else CHECK(!n.empty() && n.size() <= 5);
            if (t != FxType::Off) CHECK(!fxParamText(t, i, 0.5f, 120).empty());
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

    // Tipos nuevos (M6.1)
    CHECK(std::string(fxTypeId(FxType::Eq)) == "eq" && std::string(fxTypeName(FxType::Eq)) == "EQ");
    CHECK(std::string(fxTypeId(FxType::Chorus)) == "chorus" && std::string(fxTypeName(FxType::Chorus)) == "CHORUS");
    CHECK(std::string(fxTypeId(FxType::Drive)) == "drive" && std::string(fxTypeName(FxType::Drive)) == "DRIVE");
    CHECK(std::string(fxParamName(FxType::Eq, 0)) == "LOW" && std::string(fxParamName(FxType::Eq, 2)) == "FREQ");
    CHECK(std::string(fxParamName(FxType::Chorus, 2)) == "FDBK" && std::string(fxParamName(FxType::Drive, 2)) == "BITS");
    CHECK(fxParamText(FxType::Eq, 0, 0.5f, 120) == "0.0dB");
    CHECK(fxParamText(FxType::Eq, 0, 1.0f, 120) == "+15.0dB");
    CHECK(fxParamText(FxType::Eq, 3, 0.0f, 120) == "-15.0dB");
    CHECK(fxParamText(FxType::Eq, 2, 0.0f, 120) == "200Hz");
    CHECK(fxParamText(FxType::Eq, 2, 1.0f, 120) == "8.0kHz");
    CHECK(fxParamText(FxType::Chorus, 0, 0.0f, 120) == "0.1Hz");
    CHECK(fxParamText(FxType::Chorus, 0, 1.0f, 120) == "5.0Hz");
    CHECK(fxParamText(FxType::Chorus, 2, 1.0f, 120) == "70%");
    CHECK(fxParamText(FxType::Drive, 0, 1.0f, 120) == "30dB");
    CHECK(fxParamText(FxType::Drive, 1, 0.0f, 120) == "1.0kHz");
    CHECK(fxParamText(FxType::Drive, 1, 1.0f, 120) == "20kHz");
    CHECK(fxParamSteps(FxType::Drive, 2) == 10 && fxParamSteps(FxType::Drive, 3) == 6);
    CHECK(fxParamSteps(FxType::Eq, 0) == 0 && fxParamSteps(FxType::Chorus, 0) == 0);
    CHECK(fxParamText(FxType::Drive, 2, stepVal(0, 10), 120) == "OFF");
    CHECK(fxParamText(FxType::Drive, 2, stepVal(1, 10), 120) == "12");
    CHECK(fxParamText(FxType::Drive, 2, stepVal(9, 10), 120) == "4");
    CHECK(fxParamText(FxType::Drive, 3, stepVal(0, 6), 120) == "OFF");
    CHECK(fxParamText(FxType::Drive, 3, stepVal(1, 6), 120) == "22k");
    CHECK(fxParamText(FxType::Drive, 3, stepVal(5, 6), 120) == "6k");
    const FxParams eq = fxDefaults(FxType::Eq);
    CHECK(eq.mix == 1.0f && eq.p[0] == 0.5f && eq.p[1] == 0.5f && eq.p[3] == 0.5f);
    CHECK_NEAR(eq.p[2], std::log(5.0) / std::log(40.0), 1e-6);  // 1 kHz
    const FxParams dr = fxDefaults(FxType::Drive);
    CHECK(dr.mix == 1.0f && dr.p[0] == 0.0f && dr.p[2] == 0.0f && dr.p[3] == 0.0f);

    const FxParams d = fxDefaults(FxType::Delay);
    CHECK(d.type == FxType::Delay && d.mix == 1.0f);
    CHECK(fxParamText(FxType::Delay, 0, d.p[0], 120) == "1/8");

    // Direcciones
    CHECK(chainSlots(0) == 2 && chainSlots(127) == 2 && chainSlots(kChainPgm0) == 2 && chainSlots(kChainAux0 - 1) == 2);
    CHECK(chainSlots(kChainAux0) == 3 && chainSlots(kChainMaster - 1) == 3);
    CHECK(chainSlots(kChainMaster) == 4 && chainSlots(kChains) == 0 && chainSlots(-1) == 0);
    CHECK(kChainPad0 == 0 && kChainPgm0 == 128 && kChainAux0 == 136 && kChainMaster == 140 && kChains == 141);
}

// ---------------------------------------------------------------------------
// Estabilidad: ningun efecto produce NaN/Inf ni sale de rango, ni con cambios bruscos
// ---------------------------------------------------------------------------
TEST(fx_all_types_stay_finite_and_bounded_with_abrupt_changes) {
    const FxType types[] = {FxType::Off,  FxType::Delay, FxType::Reverb, FxType::Filter, FxType::Vinyl,
                            FxType::Comp, FxType::Eq,    FxType::Chorus, FxType::Drive};
    for (int startType = 1; startType <= 8; ++startType) {
        Rng rng;
        rng.s += static_cast<uint32_t>(startType * 77);
        FxUnit u = makeUnit(fxDefaults(types[startType]));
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
                if ((pos / 33600) != ((pos + m) / 33600)) p.type = types[rng.u() % 9u];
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
                if (!(std::fabs(x) < 8.0f)) ok = false;
                worst = std::max(worst, std::fabs(x));
            }
            pos += m;
        }
        if (!ok) std::fprintf(stderr, "  tipo inicial %d: pico %g\n", startType, static_cast<double>(worst));
        CHECK(ok);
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
        FxParams p = delayNoFb(c.step);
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
    FxUnit u = makeUnit(delayNoFb(6));  // 1/4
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
    CHECK(maxDiff(o, o2) < 1e-3f);
}

// ---------------------------------------------------------------------------
// VINYL y COMP
// ---------------------------------------------------------------------------
TEST(vinyl_all_zero_is_transparent) {
    FxParams p;
    p.type = FxType::Vinyl;
    for (float& v : p.p) v = 0.0f;
    p.mix = 1.0f;
    FxUnit u = makeUnit(p);
    const std::vector<float> in = sine(kSr, 1000.0, 0.5f);
    const std::vector<float> o = runUnit(u, in, 256);
    CHECK_NEAR(energyRange(o, kSr / 2, kSr) / energyRange(in, kSr / 2, kSr), 1.0, 0.01);
    FxUnit s = makeUnit(p);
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
    FxUnit u = makeUnit(p);
    const std::vector<float> in = sine(4800, 300.0, 0.5f);
    const std::vector<float> o = runUnit(u, in, 100);
    CHECK(maxDiff(in, o) < 1e-6f);
    FxUnit off = makeUnit(FxParams());
    const std::vector<float> o2 = runUnit(off, in, 100);
    CHECK(o2 == in);
    CHECK(!off.active());
}

TEST(type_change_crossfades_without_click) {
    FxParams p = fxDefaults(FxType::Filter);
    p.p[0] = 1.0f;  // abierto
    FxUnit u = makeUnit(p);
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
// EQ, CHORUS, DRIVE
// ---------------------------------------------------------------------------
TEST(eq_each_band_reaches_plus_minus_15_db_and_flat_is_untouched) {
    // MID: pico, +-15 dB exactos a su frecuencia (200 Hz, 1 kHz y 8 kHz).
    const float hzs[] = {200.0f, 1000.0f, 8000.0f};
    for (float hz : hzs) {
        CHECK_NEAR(eqGainDb(0, 15, hz, 0, hz), 15.0, 1.0);
        CHECK_NEAR(eqGainDb(0, -15, hz, 0, hz), -15.0, 1.0);
        CHECK_NEAR(eqGainDb(0, 0, hz, 0, hz), 0.0, 0.05);
    }
    // LOW / HIGH son shelfs con el punto medio (+-7,5 dB) en 100 Hz / 8 kHz y la meseta de +-15 dB mas alla: se mide en
    // la meseta (a 20 Hz y a 20 kHz) y en el punto medio.
    CHECK_NEAR(eqGainDb(15, 0, 1000, 0, 20.0), 15.0, 1.0);
    CHECK_NEAR(eqGainDb(-15, 0, 1000, 0, 20.0), -15.0, 1.0);
    CHECK_NEAR(eqGainDb(15, 0, 1000, 0, 100.0), 7.5, 1.0);
    CHECK_NEAR(eqGainDb(15, 0, 1000, 0, 2000.0), 0.0, 1.0);  // por encima del shelf grave no hay efecto
    CHECK_NEAR(eqGainDb(0, 0, 1000, 15, 18000.0), 15.0, 1.0);
    CHECK_NEAR(eqGainDb(0, 0, 1000, -15, 18000.0), -15.0, 1.0);
    CHECK_NEAR(eqGainDb(0, 0, 1000, 15, 8000.0), 7.5, 1.0);
    CHECK_NEAR(eqGainDb(0, 0, 1000, 15, 500.0), 0.0, 1.0);
    // Plano: no se procesa (salida identica bit a bit).
    Eq3 e;
    e.prepare(kSr);
    CHECK(!e.active());
    std::vector<float> v = sine(4800, 440.0, 0.7f), w = v;
    e.process(v.data(), 4800);
    CHECK(v == w);
    // Mismo resultado como efecto (FxUnit de tipo EQ): LOW +15 a 20 Hz
    FxParams p = fxDefaults(FxType::Eq);
    p.p[0] = 1.0f;
    FxUnit u = makeUnit(p);
    const std::vector<float> in = sine(2 * kSr, 20.0, 0.1f);
    const std::vector<float> o = runUnit(u, in, 300);
    CHECK_NEAR(20.0 * std::log10(peakRange(o, kSr, 2 * kSr) / 0.1), 15.0, 1.0);
    // EQ plano como efecto: salida == entrada
    FxUnit flat = makeUnit(fxDefaults(FxType::Eq));
    const std::vector<float> in2 = sine(9600, 330.0, 1.3f);  // incluso por encima de 1
    CHECK(runUnit(flat, in2, 77) == in2);
}

TEST(eq_gain_changes_are_smoothed) {
    Eq3 e;
    e.prepare(kSr);
    e.setTargets(0, 0, 1000, 0, true);
    std::vector<float> v = sine(kSr, 440.0, 0.5f);
    e.process(v.data(), kSr / 2);
    e.setTargets(15, 15, 1000, 15);  // salto brusco de ganancia
    e.process(v.data() + kSr, kSr / 2);
    float jump = 0.0f;
    for (int i = kSr / 2 + 1; i < kSr; ++i)
        jump = std::max(jump, std::fabs(v[static_cast<size_t>(i) * 2] - v[static_cast<size_t>(i - 1) * 2]));
    CHECK(jump < 0.35f);  // un seno de 440 Hz a 0,5 cambia < 0,03/muestra; con +15 dB (x5,6) hasta ~0,17
    // vuelve a plano: se asienta en 0 dB y deja de procesar
    e.setTargets(0, 0, 1000, 0);
    std::vector<float> z(static_cast<size_t>(2 * kSr) * 2, 0.0f);
    e.process(z.data(), 2 * kSr);
    CHECK(!e.active());
}

TEST(chorus_and_drive_behaviour) {
    // CHORUS: modula (la salida no es una copia retardada fija) y no cambia el nivel medio mucho.
    FxParams c = fxDefaults(FxType::Chorus);
    c.mix = 1.0f;
    FxUnit u = makeUnit(c);
    const std::vector<float> in = sine(2 * kSr, 800.0, 0.4f);
    const std::vector<float> o = runUnit(u, in, 256);
    const double ratio = energyRange(o, kSr, 2 * kSr) / energyRange(in, kSr, 2 * kSr);
    CHECK(ratio > 0.5 && ratio < 1.5);
    CHECK(allFiniteBelow(o, 1.6f));
    // Flanger: FDBK 70 % acota la salida
    c.p[2] = 1.0f;
    c.p[1] = 1.0f;
    FxUnit f = makeUnit(c);
    CHECK(allFiniteBelow(runUnit(f, in, 300), 4.0f));
    // DRIVE: a 0 dB es casi transparente; a 30 dB satura (el pico baja respecto a una ganancia lineal) y BITS/RATE alteran
    FxParams d = fxDefaults(FxType::Drive);
    FxUnit d0 = makeUnit(d);
    const std::vector<float> in2 = sine(kSr, 500.0, 0.2f);
    CHECK(maxDiff(runUnit(d0, in2, 128), in2) < 1e-6f);
    d.p[0] = 1.0f;
    FxUnit d1 = makeUnit(d);
    const std::vector<float> o1 = runUnit(d1, in2, 128);
    CHECK(peakRange(o1, kSr / 2, kSr) < 1.5f);
    // con mucho drive la onda se aplana: crest factor bajo (RMS/pico alto)
    const double rms = std::sqrt(energyRange(o1, kSr / 2, kSr) / (kSr / 2) / 2.0), pk = peakRange(o1, kSr / 2, kSr);
    CHECK(rms / pk > 0.85);
    FxParams b = fxDefaults(FxType::Drive);
    b.p[2] = stepVal(9, 10);  // 4 bits
    FxUnit d2 = makeUnit(b);
    const std::vector<float> o2 = runUnit(d2, in2, 128);
    CHECK(maxDiff(o2, in2) > 0.01f && allFiniteBelow(o2, 1.6f));
    b.p[2] = 0.0f;
    b.p[3] = stepVal(5, 6);  // 6 kHz
    FxUnit d3 = makeUnit(b);
    CHECK(maxDiff(runUnit(d3, in2, 128), in2) > 0.01f);
    b.p[3] = 0.0f;
    b.p[1] = 0.0f;  // TONE 1 kHz: atenua 10 kHz
    FxUnit d4 = makeUnit(b);
    CHECK(peakRange(runUnit(d4, sine(kSr, 10000.0, 0.5f), 200), kSr / 2, kSr) < 0.05f);
}

// ---------------------------------------------------------------------------
// Canales de pad: camino rapido == canal, EQ, inserts y cola
// ---------------------------------------------------------------------------
namespace {
std::vector<float> identityScenario(bool force, bool programRoute) {
    Rig g;
    g.eng.sampler().setForceChannelPath(force);
    Rng rng;
    std::vector<float> n1(2 * kSr), n2l(2 * kSr), n2r(2 * kSr);
    for (float& x : n1) x = 0.25f * rng.bi();
    for (float& x : n2l) x = 0.25f * rng.bi();
    for (float& x : n2r) x = 0.25f * rng.bi();
    g.eng.sampler().setSample(0, makeSample(n1));                 // mono
    g.eng.sampler().setSample(1, makeStereoSample(n2l, n2r));     // estereo
    g.eng.sampler().setSample(17, makeSample(n1));                // mono en el banco B
    PadParams a;
    a.gainDb = -3.0f;
    a.pan = -0.5f;
    a.attackMs = 2.0f;
    a.send[2] = 0.5f;  // AUX C y D estan vacios: devuelven la senal tal cual
    a.send[3] = 0.25f;
    g.eng.sampler().setPadParams(0, a);
    a.pan = 0.6f;
    a.gainDb = 2.0f;
    g.eng.sampler().setPadParams(1, a);
    a.pan = 1.0f;
    a.gainDb = -8.0f;
    a.send[2] = 0.0f;
    g.eng.sampler().setPadParams(17, a);
    if (programRoute) {
        g.eng.setProgramVolDb(0, -4.0f);  // el banco A pasa por su bus de programa
        g.eng.setProgramVolDb(1, 1.5f);
    }
    g.eng.setAuxReturnDb(2, -2.0f);
    g.run(4800);
    g.eng.sampler().noteOn(0, 110);
    g.eng.sampler().noteOn(1, 90);
    g.eng.sampler().noteOn(17, 127);
    std::vector<float> all = g.run(kSr / 4);
    // cambios en vivo de vol/pan (rampa de 5 ms): ambos caminos deben coincidir tambien durante la rampa
    a.pan = 0.1f;
    a.gainDb = -6.0f;
    a.send[2] = 0.5f;
    g.eng.sampler().setPadParams(0, a);
    a.pan = -1.0f;
    g.eng.sampler().setPadParams(1, a);
    const std::vector<float> b = g.run(kSr / 2, 333);
    all.insert(all.end(), b.begin(), b.end());
    return all;
}
}  // namespace

TEST(fast_path_and_channel_buffer_give_identical_output) {
    for (int prog = 0; prog < 2; ++prog) {
        const std::vector<float> fast = identityScenario(false, prog == 1);
        const std::vector<float> chan = identityScenario(true, prog == 1);
        CHECK(peakRange(fast, 0, kSr) > 0.05f);
        const float d = maxDiff(fast, chan);
        if (d > 1e-6f) std::fprintf(stderr, "  programa %d: dif max %g\n", prog, static_cast<double>(d));
        CHECK(d <= 1e-6f);
    }
    // Y la ruta de canal se usa de verdad cuando se fuerza.
    Rig g;
    g.eng.sampler().setForceChannelPath(true);
    g.eng.sampler().setSample(0, makeSample(std::vector<float>(kSr, 0.1f)));
    g.eng.sampler().noteOn(0, 100);
    g.run(2400);
    CHECK(g.eng.sampler().activeChannels() == 1);
    Rig h;
    h.eng.sampler().setSample(0, makeSample(std::vector<float>(kSr, 0.1f)));
    h.eng.sampler().noteOn(0, 100);
    h.run(2400);
    CHECK(h.eng.sampler().activeChannels() == 0);
}

TEST(pad_eq_uses_a_channel_and_shapes_the_sound) {
    float lvl[2] = {0, 0};
    for (int k = 0; k < 2; ++k) {
        Rig g;
        g.eng.sampler().setSample(0, makeSample(sineMono(2 * kSr, 50.0, 0.1f)));
        PadParams pp;
        pp.eqLowDb = k == 0 ? 0.0f : 15.0f;
        pp.pan = -1.0f;  // todo a L con ganancia unidad (mono: cos 0 = 1)
        g.eng.sampler().setPadParams(0, pp);
        g.run(4800);
        g.eng.sampler().noteOn(0, 127);
        const std::vector<float> o = g.run(kSr);
        lvl[k] = peakRange(o, kSr / 2, kSr);
        CHECK(g.eng.sampler().activeChannels() == (k == 0 ? 0 : 1));
    }
    CHECK_NEAR(lvl[0], 0.1, 0.005);
    CHECK_NEAR(20.0 * std::log10(lvl[1] / lvl[0]), 15.0 - 0.0, 1.5);  // 50 Hz: shelf de 100 Hz casi en meseta (~+13 dB)
    CHECK(lvl[1] > 3.0f * lvl[0]);
}

TEST(pad_insert_tail_keeps_sounding_after_the_note_and_channel_is_freed) {
    float echo[2] = {0, 0};
    for (int k = 0; k < 2; ++k) {
        Rig g;
        std::vector<float> d(64, 0.0f);
        d[0] = 1.0f;
        g.eng.sampler().setSample(0, makeSample(d));
        PadParams pp;
        pp.pan = -1.0f;
        g.eng.sampler().setPadParams(0, pp);
        FxParams fp = delayNoFb(4);
        fp.mix = 0.5f;
        if (k == 0) CHECK(g.eng.setFx(0, 0, fp));  // pad 0, insert 1: delay 1/8 con mix 0,5
        g.run(4800);
        g.eng.sampler().noteOn(0, 127);
        const std::vector<float> o = g.run(kSr / 2);
        CHECK_NEAR(o[0], k == 0 ? 0.5 : 0.9762, 0.005);                   // dry (con el insert: mitad)
        echo[k] = peakRange(o, 12000 - 1, 12000 + 2);                   // 250 ms despues de que acabase la nota (64 muestras)
        if (k == 0) {
            CHECK(g.eng.sampler().activeChannels() == 1);               // la nota acabo hace rato pero aun tiene cola
            g.run(3 * kSr);                                             // >1 s por debajo de -90 dB
            CHECK(g.eng.sampler().activeChannels() == 0);               // el canal vuelve a la reserva
        }
    }
    CHECK_NEAR(echo[0], 0.5, 0.02);
    CHECK(echo[1] < 1e-6f);
}

TEST(channel_reserve_is_32_and_overflow_falls_back_to_fast_path) {
    Rig g;
    auto smp = makeSample(std::vector<float>(2 * kSr, 0.02f));
    PadParams pp;
    pp.eqMidDb = 6.0f;
    for (int i = 0; i < 33; ++i) {
        g.eng.sampler().setSample(i, smp);
        g.eng.sampler().setPadParams(i, pp);
    }
    g.run(4800);
    for (int i = 0; i < 33; ++i) g.eng.sampler().noteOn(i, 100);
    const std::vector<float> o = g.run(kSr / 2);
    CHECK(g.eng.sampler().activeChannels() == kChannels);
    CHECK(g.eng.sampler().chanOverflow() == 1);  // un episodio por pad (no uno por trozo)
    CHECK(allFiniteBelow(o, 1.0001f));
    CHECK(peakRange(o, kSr / 4, kSr / 2) > 0.1f);  // el que no cupo suena igual por el camino rapido
}

// ---------------------------------------------------------------------------
// Envios, AUX, programas y MASTER
// ---------------------------------------------------------------------------
TEST(sends_a_to_d_reach_their_aux) {
    for (int k = 0; k < 4; ++k) {
        Rig g;
        g.eng.setFx(kChainAux0, 0, FxParams());      // AUX A y B (REVERB y DELAY por defecto) vacios: devuelven la copia
        g.eng.setFx(kChainAux0 + 1, 0, FxParams());
        g.eng.sampler().setSample(0, makeSample(std::vector<float>(kSr, 0.3f)));
        PadParams pp;
        pp.send[k] = 1.0f;
        g.eng.sampler().setPadParams(0, pp);
        g.run(4800);
        g.eng.sampler().noteOn(0, 127);
        g.run(4800);
        for (int a = 0; a < 4; ++a) {
            if (a == k) CHECK(g.eng.auxMeter(a, 0) > 0.05f && g.eng.auxMeter(a, 1) > 0.05f);
            else CHECK(g.eng.auxMeter(a, 0) == 0.0f && g.eng.auxMeter(a, 1) == 0.0f);
        }
        CHECK(g.eng.auxMeter(7, 0) == 0.0f && g.eng.auxMeter(0, 3) == 0.0f);
    }
}

TEST(empty_aux_returns_the_sent_signal_and_defaults) {
    Rig g;
    CHECK(g.eng.fx(kChainAux0, 0).type == FxType::Reverb && g.eng.fx(kChainAux0, 0).mix == 1.0f);
    CHECK(g.eng.fx(kChainAux0 + 1, 0).type == FxType::Delay && g.eng.fx(kChainAux0 + 1, 0).mix == 1.0f);
    for (int s = 1; s < 3; ++s) CHECK(g.eng.fx(kChainAux0, s).type == FxType::Off);
    for (int a = 2; a < 4; ++a)
        for (int s = 0; s < 3; ++s) CHECK(g.eng.fx(kChainAux0 + a, s).type == FxType::Off);
    for (int s = 0; s < 4; ++s) CHECK(g.eng.fx(kChainMaster, s).type == FxType::Off);
    CHECK(g.eng.fxUsed() == 2);
    for (int a = 0; a < 4; ++a) CHECK(g.eng.auxReturnDb(a) == 0.0f);
    for (int b = 0; b < 8; ++b) CHECK(g.eng.programVolDb(b) == 0.0f);

    float lvl[3] = {0, 0, 0};
    for (int k = 0; k < 3; ++k) {
        Rig h;
        h.eng.sampler().setSample(0, makeSample(std::vector<float>(kSr, 0.2f)));
        PadParams pp;
        pp.send[2] = k == 0 ? 0.0f : 1.0f;
        h.eng.sampler().setPadParams(0, pp);
        if (k == 2) h.eng.setAuxReturnDb(2, -6.0206f);
        h.run(4800);
        h.eng.sampler().noteOn(0, 127);
        const std::vector<float> o = h.run(kSr / 2);
        lvl[k] = o[o.size() - 2];
    }
    CHECK_NEAR(lvl[0], 0.2 * 0.70711, 1e-4);
    CHECK_NEAR(lvl[1], 2.0 * lvl[0], 1e-4);          // dry + copia a 0 dB
    CHECK_NEAR(lvl[2], 1.5 * lvl[0], 1e-4);          // dry + copia a -6 dB
}

TEST(aux_slot_mix_blends_dry_and_wet_in_the_chain) {
    // Un AUX con un FILTER LP al 50 %: la copia devuelta es mitad filtrada y mitad directa.
    float lvl[2] = {0, 0};
    for (int k = 0; k < 2; ++k) {
        Rig g;
        g.eng.sampler().setSample(0, makeSample(sineMono(kSr, 10000.0, 0.4f)));
        PadParams pp;
        pp.send[2] = 1.0f;
        pp.pan = -1.0f;
        g.eng.sampler().setPadParams(0, pp);
        FxParams f = fxDefaults(FxType::Filter);
        f.p[0] = 0.3f;
        f.p[1] = 0.0f;
        f.mix = k == 0 ? 1.0f : 0.5f;
        CHECK(g.eng.setFx(kChainAux0 + 2, 1, f));  // en el slot 2 (indice 1) del AUX C
        g.run(4800);
        g.eng.sampler().noteOn(0, 127);
        const std::vector<float> o = g.run(kSr / 2);
        lvl[k] = peakRange(o, kSr / 4, kSr / 2);
    }
    CHECK_NEAR(lvl[0], 0.4, 0.01);              // solo el dry del pad (la copia filtrada de 10 kHz casi no pasa)
    CHECK_NEAR(lvl[1], 0.4 + 0.2, 0.02);        // dry + la mitad de la copia directa
}

TEST(program_volume_and_inserts_per_bank) {
    float lvl[3] = {0, 0, 0};
    for (int k = 0; k < 3; ++k) {
        Rig g;
        g.eng.sampler().setSample(0, makeSample(sineMono(kSr, 6000.0, 0.4f)));   // banco A
        g.eng.sampler().setSample(16, makeSample(sineMono(kSr, 6000.0, 0.4f)));  // banco B
        PadParams pp;
        pp.pan = -1.0f;
        g.eng.sampler().setPadParams(0, pp);
        g.eng.sampler().setPadParams(16, pp);
        if (k == 1) g.eng.setProgramVolDb(0, -6.0206f);
        if (k == 2) {
            FxParams f = fxDefaults(FxType::Filter);
            f.p[0] = 0.3f;
            f.p[1] = 0.0f;
            CHECK(g.eng.setFx(kChainPgm0, 0, f));
        }
        g.run(4800);
        g.eng.sampler().noteOn(0, 127);
        const std::vector<float> o = g.run(kSr / 2);
        lvl[k] = peakRange(o, kSr / 4, kSr / 2);
        if (k == 1) CHECK_NEAR(g.eng.programMeter(0, 0), 0.4 * 0.5, 0.02);
        if (k == 0) CHECK_NEAR(g.eng.programMeter(0, 0), 0.4, 0.02);  // suma directa: maximo de los pads
        if (k == 2) CHECK(g.eng.programMeter(0, 0) < 0.01f);
        // El banco B no se toca
        g.eng.sampler().noteOn(16, 127);
        const std::vector<float> o2 = g.run(kSr / 2);
        const float both = peakRange(o2, kSr / 4, kSr / 2);
        if (k != 0) CHECK(both > lvl[k] + 0.2f);  // el pad 16 suena entero
    }
    CHECK_NEAR(lvl[0], 0.4, 0.01);
    CHECK_NEAR(lvl[1], 0.2, 0.01);
    CHECK(lvl[2] < 0.01f);
}

TEST(master_chain_has_four_slots_in_series) {
    float db[2] = {0, 0};
    float base = 0.0f;
    for (int k = 0; k < 3; ++k) {
        Rig g;
        g.eng.sampler().setSample(0, makeSample(sineMono(kSr, 2500.0, 0.4f)));
        PadParams pp;
        pp.pan = -1.0f;
        g.eng.sampler().setPadParams(0, pp);
        FxParams f = fxDefaults(FxType::Filter);
        f.p[0] = 0.6f;  // ~1,26 kHz
        f.p[1] = 0.0f;
        if (k >= 1) CHECK(g.eng.setFx(kChainMaster, 0, f));
        if (k == 2)
            for (int s = 1; s < 4; ++s) CHECK(g.eng.setFx(kChainMaster, s, f));
        CHECK(!g.eng.setFx(kChainMaster, 4, f));  // solo hay 4 slots
        g.run(4800);
        g.eng.sampler().noteOn(0, 127);
        const std::vector<float> o = g.run(kSr / 2);
        const float pk = peakRange(o, kSr / 4, kSr / 2);
        if (k == 0) base = pk;
        else db[k - 1] = 20.0f * std::log10(pk / base);
    }
    CHECK(db[0] < -6.0f);
    CHECK_NEAR(db[1], 4.0 * db[0], 1.5);
}

TEST(fx_pool_of_24_fails_the_25th_and_frees_on_off) {
    Rig g;
    CHECK(g.eng.fxUsed() == 2);
    int used = 2;
    for (int c = 0; used < kFxPool; ++c) {
        CHECK(g.eng.setFx(c, 0, fxDefaults(FxType::Comp)));
        ++used;
        CHECK(g.eng.fxUsed() == used);
    }
    CHECK(g.eng.fxUsed() == kFxPool);
    CHECK(!g.eng.setFx(40, 1, fxDefaults(FxType::Eq)));       // el 25.o falla...
    CHECK(g.eng.fx(40, 1).type == FxType::Off);               // ...y no cambia nada
    CHECK(g.eng.fxUsed() == kFxPool);
    CHECK(g.eng.setFx(0, 0, fxDefaults(FxType::Drive)));      // cambiar un ocupado a otro tipo no necesita sitio
    CHECK(g.eng.fxUsed() == kFxPool);
    FxParams p = g.eng.fx(0, 0);
    p.mix = 0.3f;
    CHECK(g.eng.setFx(0, 0, p) && g.eng.fx(0, 0).mix == 0.3f);  // solo parametros: tambien
    CHECK(g.eng.setFx(0, 0, FxParams()));                      // liberar uno...
    CHECK(g.eng.fxUsed() == kFxPool - 1);
    CHECK(g.eng.setFx(40, 1, fxDefaults(FxType::Eq)));         // ...permite otro
    CHECK(g.eng.fxUsed() == kFxPool);
    CHECK(!g.eng.setFx(kChains, 0, fxDefaults(FxType::Eq)));   // direcciones invalidas
    CHECK(!g.eng.setFx(0, 2, fxDefaults(FxType::Eq)));
    CHECK(!g.eng.setFx(kChainAux0, 3, fxDefaults(FxType::Eq)));
    CHECK(!g.eng.setFx(-1, 0, fxDefaults(FxType::Eq)));
    CHECK(g.eng.fx(kChains, 0).type == FxType::Off);
    g.run(9600);  // el audio acepta todo sin problemas
}

TEST(swap_fx_reorders_without_clicks_and_keeps_each_effect) {
    auto make = [](bool swapped) {
        auto g = std::make_unique<Rig>();
        g->eng.sampler().setSample(0, makeSample(sineMono(8 * kSr, 700.0, 0.5f)));
        PadParams pp;
        pp.pan = -1.0f;
        g->eng.sampler().setPadParams(0, pp);
        FxParams flt = fxDefaults(FxType::Filter);
        flt.p[0] = 0.55f;
        flt.p[1] = 0.3f;
        FxParams drv = fxDefaults(FxType::Drive);
        drv.p[0] = 0.5f;
        drv.p[1] = 0.45f;
        g->eng.setFx(kChainMaster, swapped ? 1 : 0, flt);
        g->eng.setFx(kChainMaster, swapped ? 0 : 1, drv);
        return g;
    };
    auto a = make(false);  // [DRIVE, FILTER]... (slot0 = filtro? ver abajo)
    auto b = make(true);
    // `a`: slot0 = FILTER, slot1 = DRIVE. `b` (referencia): slot0 = DRIVE, slot1 = FILTER.
    CHECK(a->eng.fx(kChainMaster, 0).type == FxType::Filter && b->eng.fx(kChainMaster, 0).type == FxType::Drive);
    a->run(4800);
    b->run(4800);
    a->eng.sampler().noteOn(0, 127);
    b->eng.sampler().noteOn(0, 127);
    a->run(kSr / 2);
    b->run(kSr / 2);
    CHECK(a->eng.swapFx(kChainMaster, 0, 1));
    CHECK(a->eng.fx(kChainMaster, 0).type == FxType::Drive && a->eng.fx(kChainMaster, 1).type == FxType::Filter);
    CHECK(!a->eng.swapFx(kChainMaster, 1, 1));
    CHECK(!a->eng.swapFx(kChainMaster, 0, 4));
    const std::vector<float> oa = a->run(kSr, 256);
    const std::vector<float> ob = b->run(kSr, 256);
    float jump = 0.0f;
    for (size_t i = 2; i < oa.size(); i += 2) jump = std::max(jump, std::fabs(oa[i] - oa[i - 2]));
    float jumpRef = 0.0f;
    for (size_t i = 2; i < ob.size(); i += 2) jumpRef = std::max(jumpRef, std::fabs(ob[i] - ob[i - 2]));
    std::printf("  swap: salto max %.4f (referencia sin swap %.4f)\n", static_cast<double>(jump), static_cast<double>(jumpRef));
    CHECK(jump < 2.5f * jumpRef);  // sin clics (un corte en seco saltaria casi la amplitud entera)
    // Tras asentarse suena como la cadena en el orden nuevo
    const double ea = energyRange(oa, kSr / 2, kSr), eb = energyRange(ob, kSr / 2, kSr);
    CHECK_NEAR(10.0 * std::log10(ea / eb), 0.0, 0.5);
    // Con el orden sin cambiar las energias de FILTER->DRIVE y DRIVE->FILTER difieren (el orden importa)
    auto c = make(false);
    c->run(4800);
    c->eng.sampler().noteOn(0, 127);
    c->run(kSr / 2);
    const std::vector<float> oc = c->run(kSr, 256);
    const double ec = energyRange(oc, kSr / 2, kSr);
    CHECK(std::fabs(10.0 * std::log10(ec / eb)) > 0.3);
}

// ---------------------------------------------------------------------------
// Memoria bajo demanda
// ---------------------------------------------------------------------------
TEST(effects_are_created_in_setfx_and_freed_by_collect_garbage) {
    Rig g;
    g.run(4800);
    const int alive0 = fxEffectsAlive();
    g_allocCount = 0;
    g_countAllocs = true;
    CHECK(g.eng.setFx(kChainMaster, 0, fxDefaults(FxType::Delay)));
    g_countAllocs = false;
    CHECK(g_allocCount.load() > 0L);          // el efecto se creo (y reservo sus 3 s de delay) en el hilo de control
    CHECK(fxEffectsAlive() == alive0 + 1);    // antes de que el audio vea el comando
    // Cambiar solo parametros no reserva nada
    FxParams p = g.eng.fx(kChainMaster, 0);
    p.p[1] = 0.7f;
    p.mix = 0.4f;
    g_allocCount = 0;
    g_countAllocs = true;
    for (int i = 0; i < 20; ++i) {
        p.p[0] = static_cast<float>(i) / 20.0f;
        CHECK(g.eng.setFx(kChainMaster, 0, p));
    }
    g_countAllocs = false;
    CHECK(g_allocCount.load() == 0L);
    CHECK(fxEffectsAlive() == alive0 + 1);
    g.run(4800);
    // Cambio de tipo: el nuevo se crea en setFx, el viejo sale por la cola de basura tras el fundido
    CHECK(g.eng.setFx(kChainMaster, 0, fxDefaults(FxType::Comp)));
    CHECK(fxEffectsAlive() == alive0 + 2);
    g.run(4800);                              // fundido de ~8 ms
    CHECK(fxEffectsAlive() == alive0 + 2);    // el viejo sigue vivo hasta que el hilo de control lo libere
    g.eng.collectGarbage();
    CHECK(fxEffectsAlive() == alive0 + 1);
    // Pasar a OFF tambien devuelve el efecto
    CHECK(g.eng.setFx(kChainMaster, 0, FxParams()));
    g.run(4800);
    g.eng.collectGarbage();
    CHECK(fxEffectsAlive() == alive0);
    // Solo se reserva lo que el tipo necesita: un FILTER no cuesta los 3 s de delay.
    g_allocCount = 0;
    g_countAllocs = true;
    CHECK(g.eng.setFx(kChainMaster, 1, fxDefaults(FxType::Filter)));
    g_countAllocs = false;
    CHECK(g_allocCount.load() <= 3L);
    g.run(4800);
    g.eng.collectGarbage();
}

TEST(process_with_fx_does_not_allocate_even_when_types_change) {
    Rig g;
    g.eng.sampler().setSample(0, makeSample(std::vector<float>(kSr, 0.3f)));
    g.eng.sampler().setSample(1, makeSample(std::vector<float>(kSr, 0.2f)));
    PadParams pp;
    pp.send[0] = 0.8f;
    pp.send[1] = 0.8f;
    pp.send[2] = 0.8f;
    pp.eqLowDb = 6.0f;
    g.eng.sampler().setPadParams(0, pp);
    g.eng.sampler().setPadParams(1, pp);
    std::vector<float> buf(2 * 480);
    g.eng.process(buf.data(), 480, 0);  // calentamiento
    const FxType types[] = {FxType::Delay, FxType::Reverb, FxType::Filter, FxType::Vinyl, FxType::Comp,
                            FxType::Eq,    FxType::Chorus, FxType::Drive,  FxType::Off};
    g.eng.sampler().noteOn(0, 100);
    g.eng.sampler().noteOn(1, 100);
    // Los comandos (y la creacion de los efectos) se hacen fuera del conteo: son del hilo de control.
    for (int round = 0; round < 6; ++round) {
        for (int i = 0; i < 9; ++i) {
            g.eng.setFx(i % 2, i % 2, fxDefaults(types[(i + round) % 9]));  // canales de pad 0 y 1
            g.eng.setFx(kChainAux0 + 2, i % 3, fxDefaults(types[(i + round + 3) % 9]));
            g.eng.setFx(kChainPgm0, i % 2, fxDefaults(types[(i + round + 5) % 9]));
            g.eng.setFx(kChainMaster, i % 4, fxDefaults(types[(i + round + 1) % 9]));
            g.eng.setAuxReturnDb(i % 4, -3.0f * static_cast<float>(i));
            g.eng.setProgramVolDb(0, -2.0f * static_cast<float>(i));
            if (i % 3 == 0) g.eng.swapFx(kChainMaster, 0, 3);
        }
        g_allocCount = 0;
        g_countAllocs = true;
        for (int b = 0; b < 40; ++b) g.eng.process(buf.data(), 480, 0);
        g_countAllocs = false;
        CHECK(g_allocCount.load() == 0L);
        g.eng.collectGarbage();
        g.eng.sampler().noteOn(0, 100);
    }
    g.eng.collectGarbage();
}

TEST(garbage_queue_never_overflows_with_many_type_changes) {
    Rig g;
    std::vector<float> buf(2 * 480);
    int failed = 0;
    for (int i = 0; i < 3000; ++i) {
        if (!g.eng.setFx(kChainMaster, 0, fxDefaults(i % 2 ? FxType::Comp : FxType::Filter))) ++failed;
        g.eng.process(buf.data(), 480, 0);  // sin collectGarbage: setFx drena por su cuenta
    }
    CHECK(failed == 0);
    CHECK(fxEffectsAlive() < 600);
}

// ---------------------------------------------------------------------------
// Engine: envios, mute, troceo, medidores, master
// ---------------------------------------------------------------------------
TEST(engine_defaults_and_control_copies) {
    Engine e;
    e.prepare(kSr, 512);
    FxParams p = fxDefaults(FxType::Comp);
    p.p[0] = 2.0f;  // fuera de rango: se limita
    CHECK(e.setFx(kChainMaster, 0, p));
    CHECK(e.fx(kChainMaster, 0).type == FxType::Comp);
    CHECK(e.fx(kChainMaster, 0).p[0] == 1.0f);
    e.setAuxReturnDb(1, 30.0f);
    CHECK(e.auxReturnDb(1) == 6.0f);
    e.setAuxReturnDb(0, -100.0f);
    CHECK(e.auxReturnDb(0) == -60.0f);
    e.setProgramVolDb(3, 30.0f);
    CHECK(e.programVolDb(3) == 6.0f);
    e.setProgramVolDb(9, 3.0f);  // banco invalido: ignorado
    CHECK(e.programVolDb(9) == 0.0f);
    // prepare restablece los defaults
    e.prepare(kSr, 512);
    CHECK(e.fx(kChainMaster, 0).type == FxType::Off && e.auxReturnDb(0) == 0.0f && e.programVolDb(3) == 0.0f);
    CHECK(e.fxUsed() == 2);
    CHECK(e.fx(kChainAux0, 0).type == FxType::Reverb && e.fx(kChainAux0 + 1, 0).type == FxType::Delay);
    e.setAuxReturnDb(1, -3.0f);
    CHECK(e.auxReturnDb(1) == -3.0f);
}

TEST(send_a_with_delay_produces_echo_and_send_zero_does_not) {
    float echo[2] = {0, 0};
    for (int k = 0; k < 2; ++k) {
        Rig g;
        std::vector<float> d(64, 0.0f);
        d[0] = 1.0f;
        g.eng.sampler().setSample(0, makeSample(d));
        g.eng.setFx(kChainAux0, 0, delayNoFb(4));
        g.eng.setFx(kChainAux0 + 1, 0, FxParams());
        PadParams pp;
        pp.send[0] = k == 0 ? 1.0f : 0.0f;
        g.eng.sampler().setPadParams(0, pp);
        g.run(4800);  // aplica la config y deja pasar el cambio de tipo (~16 ms)
        g.eng.sampler().noteOn(0, 127);
        const std::vector<float> o = g.run(kSr);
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
    g.eng.setFx(kChainAux0 + 1, 0, delayNoFb(4));
    g.eng.setFx(kChainAux0, 0, FxParams());
    PadParams pp;
    pp.send[1] = 0.5f;
    g.eng.sampler().setPadParams(0, pp);
    g.run(4800);
    g.eng.sampler().noteOn(0, 127);
    const std::vector<float> o0 = g.run(kSr);
    const float e0 = peakRange(o0, 11999, 12002);
    CHECK_NEAR(e0, 0.5f * 0.7071f, 0.02);  // pan central de un sample mono (-3 dB) x envio 0,5
    // Retorno -6 dB: la mitad.
    Rig h;
    h.eng.sampler().setSample(0, makeSample(d));
    h.eng.setFx(kChainAux0 + 1, 0, delayNoFb(4));
    h.eng.setFx(kChainAux0, 0, FxParams());
    h.eng.setAuxReturnDb(1, -6.0206f);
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
        g.eng.setFx(kChainAux0, 0, delayNoFb(0));
        g.eng.setFx(kChainAux0 + 1, 0, FxParams());
        PadParams pp;
        pp.send[0] = 1.0f;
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
    // Lo mismo por el camino de canal (EQ en el pad)
    float lc[2] = {0, 0};
    for (int k = 0; k < 2; ++k) {
        Rig g;
        g.eng.sampler().setSample(0, makeSample(std::vector<float>(2 * kSr, 0.5f)));
        g.eng.setFx(kChainAux0, 0, delayNoFb(0));
        g.eng.setFx(kChainAux0 + 1, 0, FxParams());
        PadParams pp;
        pp.send[0] = 1.0f;
        pp.eqHighDb = 3.0f;
        g.eng.sampler().setPadParams(0, pp);
        g.run(4800);
        g.eng.sampler().noteOn(0, 127);
        g.run(kSr / 4);
        CHECK(g.eng.sampler().activeChannels() == 1);
        if (k == 1) g.eng.setSlotMute(0, true);
        const std::vector<float> o = g.run(kSr / 2);
        lc[k] = o[o.size() - 2];
    }
    CHECK(lc[0] > 1.5f * lc[1]);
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
        g.eng.sampler().setSample(17, makeSample(noise));
        PadParams pp;
        pp.send[0] = 0.7f;
        pp.send[1] = 0.4f;
        pp.send[2] = 0.3f;
        pp.attackMs = 3.0f;
        pp.eqLowDb = 6.0f;
        pp.eqMidDb = -5.0f;
        pp.eqMidHz = 2500.0f;
        g.eng.sampler().setPadParams(0, pp);
        pp.pan = -0.5f;
        pp.eqLowDb = 0.0f;
        g.eng.sampler().setPadParams(1, pp);
        pp.eqMidDb = 0.0f;
        pp.pan = 0.3f;
        g.eng.sampler().setPadParams(17, pp);
        FxParams padFx = fxDefaults(FxType::Chorus);
        g.eng.setFx(0, 0, padFx);
        g.eng.setFx(0, 1, fxDefaults(FxType::Drive));
        g.eng.setFx(kChainPgm0, 0, fxDefaults(FxType::Comp));
        g.eng.setProgramVolDb(1, -3.0f);
        g.eng.setFx(kChainAux0, 0, fxDefaults(FxType::Reverb));
        FxParams b = fxDefaults(FxType::Delay);
        b.p[3] = 1.0f;
        b.p[1] = 0.6f;
        g.eng.setFx(kChainAux0 + 1, 0, b);
        g.eng.setFx(kChainAux0 + 2, 0, fxDefaults(FxType::Eq));
        FxParams m = fxDefaults(FxType::Filter);
        m.p[3] = stepVal(5, 8);  // LFO 1/4
        m.p[1] = 0.5f;
        m.mix = 0.6f;
        g.eng.setFx(kChainMaster, 0, m);
        g.eng.setFx(kChainMaster, 2, fxDefaults(FxType::Drive));
        g.eng.setAuxReturnDb(0, -3.0f);
        g.eng.setMetronome(ClickMode::Always, false);
        g.eng.eventAdd(0, 0, 100, 0);
        g.eng.eventAdd(1, 480, 90, 0);   // muestra 12000
        g.eng.eventAdd(17, 600, 90, 0);
        g.eng.eventAdd(0, 777, 127, 0);  // muestra 19425
        g.eng.play();
        const std::vector<float> o = g.run(kSr, blocks[bi]);
        CHECK(allFiniteBelow(o, 1.0f));
        if (bi == 0) {
            ref = o;
            CHECK(peakRange(o, 0, kSr) > 0.1f);
        } else {
            const float d = maxDiff(o, ref);
            if (d > 2e-4f) std::fprintf(stderr, "  bloque %d: dif max %g\n", blocks[bi], static_cast<double>(d));
            CHECK(d < 2e-4f);
        }
    }
}

TEST(meters_report_slot_aux_program_and_master_levels) {
    Rig g;
    g.eng.sampler().setSample(0, makeSample(std::vector<float>(kSr, 0.5f)));
    PadParams pp;
    pp.send[0] = 1.0f;
    g.eng.sampler().setPadParams(0, pp);
    g.run(4800);
    CHECK(g.eng.slotMeter(0) == 0.0f);
    g.eng.sampler().noteOn(0, 127);
    g.run(2400);
    CHECK_NEAR(g.eng.slotMeter(0), 0.5 * 0.7071, 0.01);
    CHECK(g.eng.slotMeter(1) == 0.0f);
    CHECK(g.eng.auxMeter(0, 0) > 0.0f);
    CHECK(g.eng.masterMeter(0) > 0.1f && g.eng.masterMeter(1) > 0.1f);
    CHECK(g.eng.auxMeter(1, 0) == 0.0f);
    CHECK(g.eng.auxMeter(9, 0) == 0.0f && g.eng.masterMeter(2) == 0.0f);
    CHECK(g.eng.programMeter(0, 0) > 0.1f && g.eng.programMeter(1, 0) == 0.0f);
    // Tras acabar la nota (a 1 s) el medidor cae ~20 dB/s: 2 s despues esta por debajo de -30 dB.
    g.run(3 * kSr);
    CHECK(g.eng.slotMeter(0) < 0.5f * 0.7071f * 0.04f);
    // El medidor del pad por el camino de canal coincide con el del camino rapido
    Rig h;
    h.eng.sampler().setSample(0, makeSample(std::vector<float>(kSr, 0.5f)));
    PadParams q;
    q.eqHighDb = 2.0f;
    h.eng.sampler().setPadParams(0, q);
    h.eng.sampler().noteOn(0, 127);
    h.run(2400);
    CHECK_NEAR(h.eng.slotMeter(0), 0.5 * 0.7071, 0.03);
}

TEST(final_output_keeps_master_gain_and_soft_clip_after_fx) {
    Rig g;
    g.eng.sampler().setSample(0, makeSample(std::vector<float>(kSr, 1.0f)));
    g.eng.setFx(kChainAux0, 0, FxParams());
    g.eng.setFx(kChainAux0 + 1, 0, FxParams());
    g.eng.sampler().setMasterGainDb(12.0f);  // satura: soft-clip < 1
    g.eng.sampler().noteOn(0, 127);
    const std::vector<float> o = g.run(kSr / 2);
    CHECK(peakRange(o, 0, kSr / 2) <= 1.0f);
    CHECK(peakRange(o, kSr / 4, kSr / 2) > 0.95f);
    CHECK(g.eng.sampler().clippedBlocks() > 0);
    CHECK(g.eng.sampler().peakL() > 0.9f && g.eng.sampler().peakL() <= 1.0f);
}

TEST(idle_aux_is_skipped_but_wakes_on_new_send) {
    Rig g;
    std::vector<float> d(64, 0.0f);
    d[0] = 1.0f;
    g.eng.sampler().setSample(0, makeSample(d));
    g.eng.setFx(kChainAux0, 0, delayNoFb(4));
    g.eng.setFx(kChainAux0 + 1, 0, FxParams());
    PadParams pp;
    pp.send[0] = 1.0f;
    g.eng.sampler().setPadParams(0, pp);
    g.run(4800);
    g.eng.sampler().noteOn(0, 127);
    g.run(kSr);
    g.run(4 * kSr);  // >2 s en silencio: el AUX se duerme
    g.eng.sampler().noteOn(0, 127);
    const std::vector<float> o = g.run(kSr);
    CHECK(peakRange(o, 11999, 12002) > 0.5f);
}

TEST(cpu_load_is_reported_and_smoothed) {
    Rig g;
    CHECK(g.eng.cpuLoad() == 0.0f);
    Rng rng;
    std::vector<float> noise(4 * kSr);
    for (float& x : noise) x = 0.05f * rng.bi();
    auto smp = makeSample(noise);
    for (int i = 0; i < 16; ++i) {
        g.eng.sampler().setSample(i, smp);
        g.eng.sampler().noteOn(i, 100);
    }
    g.run(kSr, 256);
    const float c = g.eng.cpuLoad();
    CHECK(c > 0.0f && c < 5.0f);
}

// ---------------------------------------------------------------------------
// Rendimiento (solo imprime; las comprobaciones son de finitud)
// ---------------------------------------------------------------------------
namespace {
double runPerf(Rig& g, int frames, const char* label) {
    const auto t0 = std::chrono::steady_clock::now();
    const std::vector<float> o = g.run(frames, 256);
    const auto t1 = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    const double pct = 100.0 * ms / (1000.0 * frames / kSr);
    std::printf("  [perf] %s: %.1f ms para %.1f s de audio = %.1f %% de tiempo real (cpuLoad %.1f %%)\n", label, ms,
                static_cast<double>(frames) / kSr, pct, 100.0 * static_cast<double>(g.eng.cpuLoad()));
    CHECK(allFiniteBelow(o, 1.0001f));
    return pct;
}
}  // namespace

TEST(perf_scenario_16_pads_eq_8_inserts_aux_ab_and_2_master) {
    Rig g;
    Rng rng;
    std::vector<float> noise(6 * kSr);
    for (float& x : noise) x = 0.05f * rng.bi();
    auto smp = makeSample(noise);
    PadParams pp;
    pp.eqLowDb = 4.0f;
    pp.eqMidDb = -3.0f;
    pp.eqHighDb = 2.0f;
    pp.send[0] = 0.4f;
    pp.send[1] = 0.4f;
    for (int i = 0; i < 16; ++i) {
        g.eng.sampler().setSample(i, smp);
        g.eng.sampler().setPadParams(i, pp);
    }
    // 8 inserts ocupados en los pads
    const FxType ins[] = {FxType::Comp, FxType::Drive, FxType::Chorus, FxType::Filter, FxType::Comp, FxType::Drive, FxType::Chorus, FxType::Filter};
    for (int i = 0; i < 8; ++i) g.eng.setFx(i, 0, fxDefaults(ins[i]));
    g.eng.setFx(kChainAux0, 0, fxDefaults(FxType::Reverb));
    g.eng.setFx(kChainAux0 + 1, 0, fxDefaults(FxType::Delay));
    g.eng.setFx(kChainMaster, 0, fxDefaults(FxType::Comp));
    g.eng.setFx(kChainMaster, 1, fxDefaults(FxType::Eq));
    g.run(4800);
    for (int i = 0; i < 16; ++i) g.eng.sampler().noteOn(i, 100);
    CHECK(g.eng.fxUsed() == 12);
    const double pct = runPerf(g, 3 * kSr, "escenario: 16 pads con EQ + 8 inserts + AUX A/B (REVERB, DELAY) + 2 en master");
    CHECK(g.eng.sampler().activeChannels() == 16);
    std::printf("  [perf] objetivo del contrato: < 15 %% -> %s\n", pct < 15.0 ? "cumple" : "NO cumple");
}

TEST(perf_worst_case_24_effects_32_voices_32_channels) {
    Rig g;
    Rng rng;
    std::vector<float> noise(6 * kSr);
    for (float& x : noise) x = 0.03f * rng.bi();
    auto smp = makeSample(noise);
    PadParams pp;
    pp.eqLowDb = 4.0f;
    pp.eqMidDb = -3.0f;
    pp.eqHighDb = 2.0f;
    for (float& s : pp.send) s = 0.4f;
    for (int i = 0; i < 32; ++i) {
        g.eng.sampler().setSample(i, smp);
        g.eng.sampler().setPadParams(i, pp);
    }
    // 24 ocupados: AUX A..D con 3 slots (12), master 4, programas A y B con 2 (4) y 4 inserts de pad.
    const FxType heavy[] = {FxType::Reverb, FxType::Delay, FxType::Chorus, FxType::Vinyl, FxType::Comp, FxType::Drive, FxType::Filter, FxType::Eq};
    int n = 0;
    auto put = [&](int chain, int slot) {
        FxParams p = fxDefaults(heavy[n % 8]);
        p.mix = 0.5f;
        if (g.eng.setFx(chain, slot, p)) ++n;
    };
    for (int a = 0; a < 4; ++a)
        for (int s = 0; s < 3; ++s) put(kChainAux0 + a, s);
    for (int s = 0; s < 4; ++s) put(kChainMaster, s);
    for (int b = 0; b < 2; ++b)
        for (int s = 0; s < 2; ++s) put(kChainPgm0 + b, s);
    for (int i = 0; i < 4; ++i) put(i, 0);
    CHECK(g.eng.fxUsed() == kFxPool);
    g.run(4800);
    for (int i = 0; i < 32; ++i) g.eng.sampler().noteOn(i, 100);
    runPerf(g, 3 * kSr, "peor caso: 24 efectos, 32 voces, 32 canales con EQ, 4 envios por pad");
    CHECK(g.eng.sampler().activeChannels() == 32);
    // Por efecto (un slot, 5 s de ruido)
    const FxType types[] = {FxType::Delay, FxType::Reverb, FxType::Filter, FxType::Vinyl, FxType::Comp, FxType::Eq, FxType::Chorus, FxType::Drive};
    for (FxType t : types) {
        FxParams p = fxDefaults(t);
        if (t == FxType::Eq) p.p[0] = 0.9f;
        FxUnit u = makeUnit(p);
        std::vector<float> in(static_cast<size_t>(5 * kSr) * 2);
        for (float& x : in) x = 0.3f * rng.bi();
        const auto a = std::chrono::steady_clock::now();
        runUnit(u, in, 256);
        const auto b = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(b - a).count();
        std::printf("  [perf] %-6s: %.1f ms para 5 s = %.2f %% de tiempo real\n", fxTypeName(t), ms, 100.0 * ms / 5000.0);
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
