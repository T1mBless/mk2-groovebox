// Pruebas de los FX y el mezclador (M6 / M6.1): efectos (FxUnit, Eq3), textos de parametros, canales de pad, programas, AUX,
// cadena MASTER, reserva de efectos y memoria bajo demanda del Engine. Mini framework copiado de test_engine.cpp.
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
    const FxType all[] = {FxType::Off,  FxType::Delay, FxType::Reverb, FxType::Filter, FxType::Vinyl, FxType::Comp,
                          FxType::Eq,   FxType::Chorus, FxType::Drive,  FxType::Geq10,  FxType::Geq31, FxType::Limit};
    for (FxType t : all) {
        FxType back = FxType::Comp;
        CHECK(fxTypeFromId(fxTypeId(t), back));
        CHECK(back == t);
        for (int i = 0; i < fxParamCount(t); ++i) {
            const std::string n = fxParamName(t, i);
            CHECK(!n.empty() && n.size() <= 5);
            CHECK(!fxParamText(t, i, 0.5f, 120).empty());
        }
        for (int i = fxParamCount(t); i < kFxParams; ++i) CHECK(std::string(fxParamName(t, i)).empty());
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
        pp.eq.band[0].gainDb = k == 0 ? 0.0f : 15.0f;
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
    pp.eq.band[1].gainDb = 6.0f;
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
    pp.eq.band[0].gainDb = 6.0f;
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
        pp.eq.band[3].gainDb = 3.0f;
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
        pp.eq.band[0].gainDb = 6.0f;
        pp.eq.band[1].gainDb = -5.0f;
        pp.eq.band[1].freq = 2500.0f;
        g.eng.sampler().setPadParams(0, pp);
        pp.pan = -0.5f;
        pp.eq.band[0].gainDb = 0.0f;
        g.eng.sampler().setPadParams(1, pp);
        pp.eq.band[1].gainDb = 0.0f;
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
    q.eq.band[3].gainDb = 2.0f;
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
// M8 parte A: parametros ampliados (32), COMP ATTACK/KNEE, GEQ10/GEQ31, LIMIT, CPU y proteccion de voces
// ---------------------------------------------------------------------------
namespace {

// Entrada determinista de la regresion: la misma con la que se capturo la salida de M6.1 (antes de M8) de cada tipo.
std::vector<float> goldenInput(int frames) {
    uint32_t s = 0x1234567u;
    auto rnd = [&s]() {
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        return static_cast<float>(s >> 8) * (1.0f / 16777216.0f) * 2.0f - 1.0f;
    };
    std::vector<float> in(static_cast<size_t>(frames) * 2);
    for (int i = 0; i < frames; ++i) {
        const float e = (i % 6000 < 1500) ? 1.0f : 0.25f;
        const float v = e * (0.5f * static_cast<float>(std::sin(2 * 3.14159265358979 * 220.0 * i / kSr)) + 0.2f * rnd());
        in[static_cast<size_t>(i) * 2] = v;
        in[static_cast<size_t>(i) * 2 + 1] = 0.8f * v + 0.05f * rnd();
    }
    return in;
}

double rmsLeft(const std::vector<float>& v, int from, int to) {
    double acc = 0.0;
    int n = 0;
    for (int i = from; i < to; ++i, ++n) acc += static_cast<double>(v[static_cast<size_t>(i) * 2]) * v[static_cast<size_t>(i) * 2];
    return std::sqrt(acc / std::max(1, n));
}

// Ganancia (dB) de un efecto a una frecuencia: seno de 0,1 asentado, medido en el ultimo medio segundo.
double fxGainDb(const FxParams& p, double hz, int frames = 2 * kSr) {
    FxUnit u = makeUnit(p);
    const std::vector<float> in = sine(frames, hz, 0.1f);
    const std::vector<float> out = runUnit(u, in, 480);
    return 20.0 * std::log10(rmsLeft(out, frames - kSr / 2, frames) / rmsLeft(in, frames - kSr / 2, frames));
}

// Renderiza `in` por un efecto suelto en bloques de `block` frames; si `gr` no es nulo, apunta grDb() tras cada bloque.
std::vector<float> renderFx(FxEffect& e, const std::vector<float>& in, int block, std::vector<float>* gr = nullptr) {
    std::vector<float> out(in.size());
    const int frames = static_cast<int>(in.size() / 2);
    FxContext ctx;
    for (int pos = 0; pos < frames; pos += block) {
        const int n = std::min(block, frames - pos);
        const float* w = e.render(in.data() + 2 * pos, n, ctx);
        std::copy(w, w + 2 * n, out.data() + 2 * pos);
        if (gr) gr->push_back(e.grDb());
    }
    return out;
}

// Como runUnit pero cambia los parametros (mismo tipo) al llegar a `changeAt` (multiplo del bloque).
std::vector<float> runUnitChange(const FxParams& a, const FxParams& b, int changeAt, const std::vector<float>& in, int block) {
    FxUnit u = makeUnit(a);
    std::vector<float> out(in.size());
    const int frames = static_cast<int>(in.size() / 2);
    FxContext ctx;
    for (int pos = 0; pos < frames; pos += block) {
        const int n = std::min(block, frames - pos);
        if (pos == changeAt) u.setParams(b);
        u.process(in.data() + 2 * pos, out.data() + 2 * pos, n, ctx);
    }
    return out;
}

std::vector<float> noiseStereo(int frames, float amp, uint32_t seed = 0x777u) {
    Rng rng;
    rng.s = seed;
    std::vector<float> v(static_cast<size_t>(frames) * 2);
    for (float& x : v) x = amp * rng.bi();
    return v;
}

// Estatico: GR (dB) de un COMP con una entrada constante de `levelDb` dBFS.
float compGrAt(float knee, double levelDb) {
    FxParams p = fxDefaults(FxType::Comp);
    p.p[0] = 0.5f;  // THR -20 dB
    p.p[1] = 1.0f;  // 20:1
    p.p[4] = 0.0f;  // ATTACK 0,1 ms
    p.p[5] = knee;
    auto e = fxCreate(p, kSr);
    const float a = static_cast<float>(std::pow(10.0, levelDb / 20.0));
    std::vector<float> in(static_cast<size_t>(kSr / 2) * 2, a);
    renderFx(*e, in, 480);
    return e->grDb();
}

}  // namespace

TEST(m8_param_counts_pages_names_and_texts) {
    CHECK(kFxParams == 32);
    CHECK(fxParamCount(FxType::Off) == 0 && fxParamCount(FxType::Delay) == 4 && fxParamCount(FxType::Reverb) == 4);
    CHECK(fxParamCount(FxType::Filter) == 4 && fxParamCount(FxType::Vinyl) == 4 && fxParamCount(FxType::Eq) == 4);
    CHECK(fxParamCount(FxType::Chorus) == 4 && fxParamCount(FxType::Drive) == 4);
    CHECK(fxParamCount(FxType::Comp) == 6 && fxParamCount(FxType::Geq10) == 11 && fxParamCount(FxType::Geq31) == 32);
    CHECK(fxParamCount(FxType::Limit) == 3);
    CHECK(fxPageCount(FxType::Off) == 0 && fxPageCount(FxType::Delay) == 1 && fxPageCount(FxType::Comp) == 2);
    CHECK(fxPageCount(FxType::Geq10) == 3 && fxPageCount(FxType::Geq31) == 8 && fxPageCount(FxType::Limit) == 1);
    // Nombres (maximo 5 caracteres) y textos para todo el rango declarado; vacio fuera de el.
    for (int t = 1; t < kFxTypeCount; ++t) {
        const FxType ty = static_cast<FxType>(t);
        for (int i = -1; i <= kFxParams; ++i) {
            const std::string n = fxParamName(ty, i);
            if (i >= 0 && i < fxParamCount(ty)) {
                CHECK(!n.empty() && n.size() <= 5);
                CHECK(!fxParamText(ty, i, 0.5f, 120).empty());
                CHECK(fxParamSteps(ty, i) == 0 || t <= 8);
            } else {
                CHECK(n.empty());
                CHECK(fxParamText(ty, i, 0.5f, 120).empty());
                CHECK(fxParamSteps(ty, i) == 0);
            }
        }
    }
    // Ids y nombres
    FxType back = FxType::Off;
    CHECK(fxTypeFromId("geq10", back) && back == FxType::Geq10);
    CHECK(fxTypeFromId("geq31", back) && back == FxType::Geq31);
    CHECK(fxTypeFromId("limit", back) && back == FxType::Limit);
    CHECK(std::string(fxTypeId(FxType::Geq31)) == "geq31" && std::string(fxTypeName(FxType::Limit)) == "LIMIT");
    CHECK(std::string(fxTypeName(FxType::Geq10)) == "GEQ10" && std::string(fxTypeName(FxType::Geq31)) == "GEQ31");
    // COMP pagina 2
    CHECK(std::string(fxParamName(FxType::Comp, 4)) == "ATK" && std::string(fxParamName(FxType::Comp, 5)) == "KNEE");
    const FxParams cd = fxDefaults(FxType::Comp);
    CHECK(fxParamText(FxType::Comp, 4, cd.p[4], 120) == "5.0ms");
    CHECK(fxParamText(FxType::Comp, 4, 0.0f, 120) == "0.1ms");
    CHECK(fxParamText(FxType::Comp, 4, 1.0f, 120) == "100ms");
    CHECK(fxParamText(FxType::Comp, 5, cd.p[5], 120) == "0dB");
    CHECK(fxParamText(FxType::Comp, 5, 1.0f, 120) == "12dB");
    // Orden de presentacion: COMP = THR RATIO ATK REL | GAIN KNEE; el resto, identidad; cada indice almacenado una sola vez
    {
        const char* const want[6] = {"THR", "RATIO", "ATK", "REL", "GAIN", "KNEE"};
        for (int s = 0; s < 6; ++s) CHECK(std::string(fxParamName(FxType::Comp, fxParamAt(FxType::Comp, s))) == want[s]);
        CHECK(fxParamAt(FxType::Comp, 6) == 6 && fxParamAt(FxType::Comp, -1) == -1);
        for (int ti = 0; ti < kFxTypeCount; ++ti) {
            const FxType ty = static_cast<FxType>(ti);
            const int n = fxParamCount(ty);
            std::vector<int> seen(static_cast<size_t>(kFxParams), 0);
            for (int s = 0; s < n; ++s) {
                const int i = fxParamAt(ty, s);
                CHECK(i >= 0 && i < n);
                if (i >= 0 && i < kFxParams) ++seen[static_cast<size_t>(i)];
                CHECK(fxParamSlot(ty, i) == s);  // la inversa
                if (ty != FxType::Comp) CHECK(i == s);
            }
            for (int i = 0; i < n; ++i) CHECK(seen[static_cast<size_t>(i)] == 1);
        }
    }
    // Unidades de COMP
    CHECK(fxParamText(FxType::Comp, 0, 0.5f, 120) == "-20dB" && fxParamText(FxType::Comp, 1, 0.0f, 120) == "1.0:1");
    CHECK(fxParamText(FxType::Comp, 2, 0.0f, 120) == "30ms" && fxParamText(FxType::Comp, 3, 0.25f, 120) == "+6dB");
    // GEQ
    CHECK(std::string(fxParamName(FxType::Geq10, 0)) == "31" && std::string(fxParamName(FxType::Geq10, 9)) == "16K");
    CHECK(std::string(fxParamName(FxType::Geq10, 10)) == "OUT" && std::string(fxParamName(FxType::Geq31, 31)) == "OUT");
    CHECK(std::string(fxParamName(FxType::Geq31, 0)) == "20" && std::string(fxParamName(FxType::Geq31, 30)) == "20K");
    CHECK(fxParamText(FxType::Geq10, 3, 0.5f, 120) == "0.0dB");
    CHECK(fxParamText(FxType::Geq10, 3, 1.0f, 120) == "+12.0dB");
    CHECK(fxParamText(FxType::Geq31, 31, 0.0f, 120) == "-12.0dB");
    CHECK(fxGeqBands(FxType::Geq10) == 10 && fxGeqBands(FxType::Geq31) == 31 && fxGeqBands(FxType::Comp) == 0);
    CHECK(fxGeqBandHz(FxType::Geq10, 5) == 1000.0f && fxGeqBandHz(FxType::Geq10, 9) == 16000.0f);
    CHECK(fxGeqBandHz(FxType::Geq31, 0) == 20.0f && fxGeqBandHz(FxType::Geq31, 17) == 1000.0f && fxGeqBandHz(FxType::Geq31, 30) == 20000.0f);
    CHECK(fxGeqBandHz(FxType::Geq31, 31) == 0.0f && fxGeqBandHz(FxType::Geq10, -1) == 0.0f);
    for (int b = 1; b < 31; ++b) CHECK(fxGeqBandHz(FxType::Geq31, b) > fxGeqBandHz(FxType::Geq31, b - 1));
    // LIMIT
    CHECK(std::string(fxParamName(FxType::Limit, 0)) == "GAIN" && std::string(fxParamName(FxType::Limit, 1)) == "CEIL");
    CHECK(std::string(fxParamName(FxType::Limit, 2)) == "REL");
    CHECK(fxParamText(FxType::Limit, 0, 1.0f, 120) == "+18.0dB" && fxParamText(FxType::Limit, 0, 0.0f, 120) == "0.0dB");
    CHECK(fxParamText(FxType::Limit, 1, 0.0f, 120) == "-12.0dB" && fxParamText(FxType::Limit, 1, 1.0f, 120) == "0.0dB");
    CHECK(fxParamText(FxType::Limit, 2, 0.0f, 120) == "10ms" && fxParamText(FxType::Limit, 2, 1.0f, 120) == "1.0s");
    // Todos los parametros normalizados de FxParams arrancan a 0,5; los GEQ son planos por defecto.
    const FxParams g = fxDefaults(FxType::Geq31);
    CHECK(g.type == FxType::Geq31 && g.mix == 1.0f);
    for (int i = 0; i < kFxParams; ++i) CHECK(g.p[i] == 0.5f);
}

TEST(m8_types_of_m61_sound_identical_with_default_params) {
    // Salida de cada tipo con sus parametros por defecto capturada ANTES de M8 (10 muestras L/R en 2000 + 2200 k).
    struct Gold {
        int type;
        float v[20];
    };
    static const Gold gold[] = {
        {1, {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, -0.388125002f, -0.150691733f, -0.0790975168f, -0.0147071071f, -0.141419649f, -0.0587403849f, -0.0862812847f, -0.0476037636f, -0.107534766f, -0.0649601817f}},
        {2, {0.0311244559f, 0.00722047128f, -0.00278675184f, -0.0373965241f, -0.0720228404f, -0.0157402474f, 0.0517547168f, -0.0331170298f, -0.00522824377f, 0.124163948f, -0.0525961891f, 0.11446438f, -0.0439365879f, 0.0238387138f, 0.0525604859f, 0.0506578013f, -0.132532895f, 0.143500954f, 0.0783605203f, 0.0595298298f}},
        {3, {0.0940573961f, 0.0689739883f, 0.122293331f, 0.100826211f, 0.49518016f, 0.405885905f, 0.0850952417f, 0.0672254339f, 0.0259113684f, 0.0241640899f, -0.150667578f, -0.123610511f, -0.0862996653f, -0.057400737f, -0.125540048f, -0.113839164f, -0.120739125f, -0.101035014f, -0.0875622705f, -0.067170918f}},
        {4, {0.120981038f, 0.10423103f, 0.125184149f, 0.141981483f, 0.309561998f, 0.252375782f, 0.0238089319f, 0.0287941061f, 0.0103720771f, 0.0101150814f, -0.308567613f, -0.271338016f, -0.0800802931f, -0.0355722718f, -0.12864098f, -0.112928413f, -0.134355903f, -0.0751008838f, -0.0838442519f, -0.0693811923f}},
        {5, {0.0575159006f, 0.0396657959f, 0.118535116f, 0.0929974318f, 0.364313841f, 0.308055997f, 0.0707119182f, 0.071774438f, -0.00319174747f, -0.0255455002f, -0.247578949f, -0.194366544f, -0.0394450352f, -0.0168133099f, -0.119037837f, -0.112867855f, -0.0532194935f, -0.0413594507f, -0.0397803448f, -0.0124151539f}},
        {6, {0.0935238972f, 0.0644986853f, 0.157684177f, 0.123712063f, 0.539984822f, 0.456599623f, 0.111454979f, 0.113129705f, -0.00412119646f, -0.0329844467f, -0.415977657f, -0.326571137f, -0.0590610653f, -0.0251745749f, -0.146789551f, -0.139181137f, -0.0919760764f, -0.0714790672f, -0.0559465177f, -0.0174604971f}},
        {7, {-0.00284328684f, 0.0675198734f, 0.022229638f, 0.0440824665f, 0.0452154428f, 0.173788652f, 0.0145337731f, 0.0151752084f, -0.041927781f, -0.052626349f, -0.323386043f, -0.305150777f, -0.0577994399f, -0.0430422984f, -0.102058157f, -0.0692435652f, -0.226884022f, 0.111572437f, -0.0940496549f, 0.0338015631f}},
        {8, {0.0935238972f, 0.0644986853f, 0.157684177f, 0.123712063f, 0.539984822f, 0.456599623f, 0.111454979f, 0.113129705f, -0.00412119646f, -0.0329844467f, -0.415977657f, -0.326571137f, -0.0590610653f, -0.0251745749f, -0.146789551f, -0.139181137f, -0.0919760764f, -0.0714790672f, -0.0559465177f, -0.0174604971f}},
    };
    const std::vector<float> in = goldenInput(24000);
    for (const Gold& g : gold) {
        FxUnit u = makeUnit(fxDefaults(static_cast<FxType>(g.type)));
        const std::vector<float> out = runUnit(u, in, 256);
        float worst = 0.0f;
        for (int k = 0; k < 10; ++k) {
            const size_t i = static_cast<size_t>(2000 + k * 2200);
            worst = std::max(worst, std::fabs(out[2 * i] - g.v[2 * k]));
            worst = std::max(worst, std::fabs(out[2 * i + 1] - g.v[2 * k + 1]));
        }
        if (worst > 1e-6f) std::fprintf(stderr, "  tipo %d: diferencia %g\n", g.type, static_cast<double>(worst));
        CHECK(worst <= 1e-6f);
    }
}

TEST(m8_comp_attack_slow_lets_the_transient_through_and_fast_catches_it) {
    const int frames = kSr, t0 = 4800;
    std::vector<float> in(static_cast<size_t>(frames) * 2, 0.0f);
    for (int i = t0; i < frames; ++i)
        in[static_cast<size_t>(i) * 2] = in[static_cast<size_t>(i) * 2 + 1] =
            0.9f * static_cast<float>(std::sin(2.0 * kPi * 440.0 * (i - t0) / kSr));
    auto peaks = [&](float atk, float& early, float& late) {
        FxParams p = fxDefaults(FxType::Comp);
        p.p[0] = 0.5f;  // -20 dB
        p.p[1] = 1.0f;  // 20:1
        p.p[2] = 0.3f;
        p.p[3] = 0.0f;
        p.p[4] = atk;
        FxUnit u = makeUnit(p);
        const std::vector<float> o = runUnit(u, in, 256);
        early = peakRange(o, t0, t0 + 240);          // primeros 5 ms
        late = peakRange(o, frames - 4800, frames);  // ultimos 100 ms
    };
    float fastE, fastL, midE, midL, slowE, slowL;
    peaks(0.0f, fastE, fastL);                        // 0,1 ms
    peaks(fxDefaults(FxType::Comp).p[4], midE, midL);  // 5 ms
    peaks(1.0f, slowE, slowL);                        // 100 ms
    CHECK(slowE > 0.8f * 0.9f);        // el transitorio pasa casi entero
    CHECK(fastE < 0.5f * slowE);       // con ataque rapido lo atrapa
    CHECK(fastE <= midE && midE <= slowE);
    CHECK(fastL < 0.5f && slowL < 0.5f);  // en regimen todos comprimen
    CHECK(slowL >= fastL - 1e-3f && slowL < 2.5f * fastL);  // el ataque lento sigue la media, no el pico: comprime algo menos
}

TEST(m8_comp_knee_smooths_the_transition_and_zero_is_the_classic_knee) {
    const float slope = 0.95f;  // 20:1
    // Rodilla de siempre (6 dB): 2 dB bajo el umbral, GR = slope * (1)^2 / 12.
    CHECK_NEAR(compGrAt(0.0f, -22.0), slope * 1.0f / 12.0f, 0.01);
    // Rodilla de 18 dB (KNEE 12 sumados a 6): ya hay compresion apreciable bajo el umbral, GR = slope * 7^2 / 36.
    CHECK_NEAR(compGrAt(1.0f, -22.0), slope * 49.0f / 36.0f, 0.03);
    CHECK(compGrAt(1.0f, -22.0) > 10.0f * compGrAt(0.0f, -22.0));
    // Por encima de la rodilla (10 dB sobre el umbral) la curva es la misma: GR = slope * 10.
    CHECK_NEAR(compGrAt(0.0f, -10.0), slope * 10.0f, 0.05);
    CHECK_NEAR(compGrAt(1.0f, -10.0), slope * 10.0f, 0.05);
    // La GR crece de forma monotona y continua con el nivel para cualquier rodilla.
    for (float k : {0.0f, 0.5f, 1.0f}) {
        float prev = -1.0f;
        for (int l = -40; l <= 0; l += 2) {
            const float g = compGrAt(k, static_cast<double>(l));
            CHECK(g >= prev - 1e-4f);
            prev = g;
        }
    }
}

TEST(m8_geq_each_band_reaches_plus_minus_12_db_at_its_frequency) {
    for (FxType t : {FxType::Geq10, FxType::Geq31}) {
        const int n = fxGeqBands(t);
        for (int b = 0; b < n; ++b) {
            const double hz = static_cast<double>(fxGeqBandHz(t, b));
            if (hz > 0.45 * kSr) continue;  // por encima de 0,45 fs no se procesa
            FxParams p = fxDefaults(t);
            p.p[b] = 1.0f;
            const double up = fxGainDb(p, hz);
            p.p[b] = 0.0f;
            const double dn = fxGainDb(p, hz);
            if (std::fabs(up - 12.0) > 1.0 || std::fabs(dn + 12.0) > 1.0)
                std::fprintf(stderr, "  %s banda %d (%g Hz): +12 -> %.2f dB, -12 -> %.2f dB\n", fxTypeName(t), b, hz, up, dn);
            CHECK_NEAR(up, 12.0, 1.0);
            CHECK_NEAR(dn, -12.0, 1.0);
        }
    }
    // OUT: +-12 dB en todo el espectro.
    for (FxType t : {FxType::Geq10, FxType::Geq31}) {
        FxParams p = fxDefaults(t);
        p.p[fxParamCount(t) - 1] = 1.0f;
        CHECK_NEAR(fxGainDb(p, 1000.0), 12.0, 0.1);
        p.p[fxParamCount(t) - 1] = 0.25f;
        CHECK_NEAR(fxGainDb(p, 300.0), -6.0, 0.1);
    }
    // Una banda no afecta de forma apreciable a las lejanas (GEQ31: 4 bandas = mas de 1 octava de separacion).
    FxParams p = fxDefaults(FxType::Geq31);
    p.p[17] = 1.0f;  // 1 kHz
    CHECK(std::fabs(fxGainDb(p, 250.0)) < 0.6);
    CHECK(std::fabs(fxGainDb(p, 4000.0)) < 0.6);
}

TEST(m8_geq_flat_is_bit_exact_transparent_and_returns_to_it) {
    const std::vector<float> in = noiseStereo(kSr, 0.5f);
    for (FxType t : {FxType::Geq10, FxType::Geq31}) {
        FxUnit u = makeUnit(fxDefaults(t));
        CHECK(maxDiff(runUnit(u, in, 333), in) == 0.0f);
        // Una banda y OUT suben y vuelven a 0 dB: pasado el suavizado la salida es la entrada bit a bit.
        FxParams p = fxDefaults(t);
        p.p[3] = 1.0f;
        p.p[fxParamCount(t) - 1] = 0.9f;
        u.setParams(p);
        runUnit(u, noiseStereo(kSr / 2, 0.3f), 480);
        u.setParams(fxDefaults(t));
        runUnit(u, noiseStereo(kSr / 2, 0.3f), 480);
        const std::vector<float> o = runUnit(u, in, 480);
        CHECK(maxDiff(o, in) == 0.0f);
    }
}

TEST(m8_geq_response_function_matches_the_measured_curve) {
    for (FxType t : {FxType::Geq10, FxType::Geq31}) {
        FxParams p = fxDefaults(t);
        const int n = fxParamCount(t);
        for (int b = 0; b < n - 1; ++b) p.p[b] = 0.5f + 0.4f * static_cast<float>(std::sin(0.9 * b + 0.3));
        p.p[n - 1] = 0.6f;  // OUT +2,4 dB
        const int kPts = 20;
        float freqs[kPts], resp[kPts];
        for (int i = 0; i < kPts; ++i) freqs[i] = static_cast<float>(30.0 * std::pow(15000.0 / 30.0, i / double(kPts - 1)));
        fxGeqResponse(t, p.p, freqs, resp, kPts);
        double worst = 0.0;
        for (int i = 0; i < kPts; ++i) {
            const double m = fxGainDb(p, static_cast<double>(freqs[i]), 3 * kSr / 2);
            worst = std::max(worst, std::fabs(m - static_cast<double>(resp[i])));
        }
        if (worst > 0.5) std::fprintf(stderr, "  %s: diferencia maxima %.3f dB\n", fxTypeName(t), worst);
        CHECK(worst <= 0.5);
    }
    // Plano = 0 dB; un tipo que no es GEQ deja 0.
    FxParams f = fxDefaults(FxType::Geq31);
    float fr[3] = {100.0f, 1000.0f, 10000.0f}, rs[3] = {9, 9, 9};
    fxGeqResponse(FxType::Geq31, f.p, fr, rs, 3);
    CHECK(rs[0] == 0.0f && rs[1] == 0.0f && rs[2] == 0.0f);
    fxGeqResponse(FxType::Comp, f.p, fr, rs, 3);
    CHECK(rs[0] == 0.0f && rs[1] == 0.0f && rs[2] == 0.0f);
    f.p[17] = 1.0f;
    fxGeqResponse(FxType::Geq31, f.p, fr, rs, 3);
    CHECK_NEAR(rs[1], 12.0, 0.01);
}

TEST(m8_geq_moves_without_clicks) {
    const double w = 2.0 * kPi * 1000.0 / kSr;
    for (FxType t : {FxType::Geq10, FxType::Geq31}) {
        const int band = t == FxType::Geq10 ? 5 : 17;  // 1 kHz
        FxParams p = fxDefaults(t);
        FxUnit u = makeUnit(p);
        const std::vector<float> in = sine(2 * kSr, 1000.0, 0.3f);
        std::vector<float> out;
        auto seg = [&](int from, int to) {
            FxContext ctx;
            std::vector<float> o(static_cast<size_t>(to - from) * 2);
            for (int pos = from; pos < to; pos += 480) {
                const int n = std::min(480, to - pos);
                u.process(in.data() + 2 * pos, o.data() + 2 * (pos - from), n, ctx);
            }
            out.insert(out.end(), o.begin(), o.end());
        };
        seg(0, kSr / 2);
        p.p[band] = 1.0f;  // 0 -> +12 dB de golpe
        u.setParams(p);
        seg(kSr / 2, kSr);
        p.p[band] = 0.0f;  // +12 -> -12 dB
        u.setParams(p);
        seg(kSr, 3 * kSr / 2);
        p.p[band] = 0.5f;  // -12 -> 0 dB: la banda sale de 0 dB y vuelve
        p.p[fxParamCount(t) - 1] = 1.0f;  // OUT +12 dB de golpe
        u.setParams(p);
        seg(3 * kSr / 2, 2 * kSr);
        // Maxima pendiente posible = amplitud maxima (0,3 * 4) por omega; con un margen del 15 %.
        float worst = 0.0f;
        for (size_t i = 2; i < out.size() / 2; ++i) worst = std::max(worst, std::fabs(out[2 * i] - out[2 * (i - 1)]));
        const float limit = 1.15f * 0.3f * 3.9811f * static_cast<float>(w);
        if (worst > limit) std::fprintf(stderr, "  %s: salto maximo %g (limite %g)\n", fxTypeName(t), static_cast<double>(worst), static_cast<double>(limit));
        CHECK(worst <= limit);
    }
}

TEST(m8_geq_and_limit_output_is_identical_for_any_block_split) {
    const int frames = 24000;
    std::vector<float> in = noiseStereo(frames, 0.4f, 0xABCDu);
    const std::vector<float> sn = sine(frames, 700.0, 0.3f);
    for (size_t i = 0; i < in.size(); ++i) in[i] += sn[i];
    struct Case {
        FxType type;
        FxParams a, b;
    };
    std::vector<Case> cases;
    {
        Case c{FxType::Geq31, fxDefaults(FxType::Geq31), fxDefaults(FxType::Geq31)};
        for (int k = 0; k < 31; k += 3) c.a.p[k] = 0.8f;
        c.b = c.a;
        for (int k = 0; k < 31; k += 2) c.b.p[k] = 0.15f;
        c.b.p[31] = 0.7f;
        cases.push_back(c);
    }
    {
        Case c{FxType::Geq10, fxDefaults(FxType::Geq10), fxDefaults(FxType::Geq10)};
        c.b.p[2] = 0.9f;
        c.b.p[7] = 0.1f;
        cases.push_back(c);
    }
    {
        Case c{FxType::Limit, fxDefaults(FxType::Limit), fxDefaults(FxType::Limit)};
        c.a.p[0] = 0.8f;
        c.a.p[1] = 0.6f;
        c.b = c.a;
        c.b.p[0] = 1.0f;
        c.b.p[1] = 0.3f;
        c.b.p[2] = 0.2f;
        cases.push_back(c);
    }
    {
        Case c{FxType::Comp, fxDefaults(FxType::Comp), fxDefaults(FxType::Comp)};
        c.a.p[0] = 0.5f;
        c.b = c.a;
        c.b.p[4] = 0.9f;
        c.b.p[5] = 0.8f;
        c.b.p[1] = 0.9f;
        cases.push_back(c);
    }
    for (const Case& c : cases) {
        const std::vector<float> ref = runUnitChange(c.a, c.b, 12000, in, 480);
        CHECK(allFiniteBelow(ref, 100.0f));
        for (int block : {1, 96, 100, 2400, 12000}) {
            const std::vector<float> o = runUnitChange(c.a, c.b, 12000, in, block);
            if (maxDiff(o, ref) != 0.0f) std::fprintf(stderr, "  %s: bloque %d difiere (%g)\n", fxTypeName(c.type), block, static_cast<double>(maxDiff(o, ref)));
            CHECK(maxDiff(o, ref) == 0.0f);
        }
    }
}

TEST(m8_limit_never_exceeds_the_ceiling_even_with_plus_18_db_of_gain) {
    const float ceils[] = {0.0f, 0.5f, 0.975f, 1.0f};  // -12, -6, -0,3 y 0 dBFS
    for (float cp : ceils) {
        FxParams p = fxDefaults(FxType::Limit);
        p.p[0] = 1.0f;  // +18 dB
        p.p[1] = cp;
        auto e = fxCreate(p, kSr);
        Rng rng;
        std::vector<float> in(static_cast<size_t>(2 * kSr) * 2);
        for (size_t i = 0; i < in.size(); ++i) in[i] = 0.4f * rng.bi();
        for (int i = 0; i < 2 * kSr; ++i) {  // seno fuerte, clics de fondo de escala y un tramo de silencio
            const float s = 0.8f * static_cast<float>(std::sin(2.0 * kPi * 110.0 * i / kSr));
            in[static_cast<size_t>(i) * 2] += s;
            in[static_cast<size_t>(i) * 2 + 1] -= s;
            if (i % 5000 == 77) in[static_cast<size_t>(i) * 2] = in[static_cast<size_t>(i) * 2 + 1] = (i % 10000 == 77) ? 1.0f : -1.0f;
            if (i > kSr + 20000 && i < kSr + 30000) in[static_cast<size_t>(i) * 2] = in[static_cast<size_t>(i) * 2 + 1] = 0.0f;
        }
        std::vector<float> gr;
        const std::vector<float> o = renderFx(*e, in, 480, &gr);
        const double ceil = std::pow(10.0, -12.0 * (1.0 - static_cast<double>(cp)) / 20.0);
        const float pk = peakRange(o, 0, 2 * kSr);
        const double over = 20.0 * std::log10(static_cast<double>(pk) / ceil);
        if (over > 0.01) std::fprintf(stderr, "  CEIL %g: pico %g sobre el techo %g (%.4f dB)\n", static_cast<double>(cp), static_cast<double>(pk), ceil, over);
        CHECK(over <= 0.01);
        CHECK(pk > 0.85 * ceil);  // y el limitador no se pasa de frenada
        CHECK(*std::max_element(gr.begin(), gr.end()) > 3.0f);
        CHECK(allFiniteBelow(o, 1.01f));
    }
    // Con el techo por encima de la senal (GAIN 0, CEIL 0 dB) pasa limpia, solo retardada 1,5 ms.
    FxParams p = fxDefaults(FxType::Limit);
    p.p[1] = 1.0f;
    auto e = fxCreate(p, kSr);
    CHECK(e->latencySamples() == 72);  // 1,5 ms a 48 kHz
    const std::vector<float> in = noiseStereo(kSr, 0.3f);
    std::vector<float> gr;
    const std::vector<float> o = renderFx(*e, in, 480, &gr);
    const int N = e->latencySamples();
    float worst = 0.0f;
    for (int i = N; i < kSr; ++i) {
        worst = std::max(worst, std::fabs(o[static_cast<size_t>(i) * 2] - in[static_cast<size_t>(i - N) * 2]));
        worst = std::max(worst, std::fabs(o[static_cast<size_t>(i) * 2 + 1] - in[static_cast<size_t>(i - N) * 2 + 1]));
    }
    CHECK(worst == 0.0f);
    CHECK(*std::max_element(gr.begin(), gr.end()) == 0.0f);
    CHECK(peakRange(o, 0, N) == 0.0f);
}

TEST(m8_limit_release_follows_the_release_time) {
    // 0,3 s de senal a fondo de escala con techo -6 dB y despues silencio: la ganancia vuelve a 1 con un polo (RELEASE).
    auto grCurve = [](float relNorm, std::vector<float>& gr) {
        FxParams p = fxDefaults(FxType::Limit);
        p.p[1] = 0.5f;  // -6 dB
        p.p[2] = relNorm;
        auto e = fxCreate(p, kSr);
        std::vector<float> in(static_cast<size_t>(2 * kSr) * 2, 0.0f);
        const int burst = kSr / 4;
        for (int i = 0; i < burst; ++i) in[static_cast<size_t>(i) * 2] = in[static_cast<size_t>(i) * 2 + 1] = 1.0f;
        renderFx(*e, in, 48, &gr);  // grDb tras cada bloque de 1 ms
        return burst;
    };
    std::vector<float> gr;
    const int burst = grCurve(0.5f, gr);  // 100 ms
    const int b0 = burst / 48;
    CHECK_NEAR(gr[static_cast<size_t>(b0 - 5)], 6.02f, 0.2f);  // limitando: 6 dB de GR
    // tras t ms desde el final de la senal: 1 - env = (1 - 0,5) * exp(-t / 100 ms), con 1,5 ms de retraso de la rampa
    auto expected = [&](double ms) { return -20.0 * std::log10(1.0 - 0.5012 * std::exp(-(ms - 1.5) / 100.0)); };
    for (double ms : {50.0, 100.0, 200.0}) {
        const float g = gr[static_cast<size_t>(b0 + static_cast<int>(ms))];
        if (std::fabs(g - expected(ms)) > 0.5) std::fprintf(stderr, "  release 100 ms, t = %g ms: GR %g (esperado %g)\n", ms, static_cast<double>(g), expected(ms));
        CHECK_NEAR(g, expected(ms), 0.5);
    }
    // Un RELEASE corto (10 ms) recupera mucho antes que uno largo (1 s).
    std::vector<float> grFast, grSlow;
    grCurve(0.0f, grFast);
    grCurve(1.0f, grSlow);
    CHECK(grFast[static_cast<size_t>(b0 + 60)] < 0.2f);
    CHECK(grSlow[static_cast<size_t>(b0 + 60)] > 4.0f);
    CHECK(grFast[static_cast<size_t>(b0 + 20)] < grSlow[static_cast<size_t>(b0 + 20)]);
}

TEST(m8_new_types_stay_finite_with_abrupt_parameter_and_type_changes) {
    const FxType types[] = {FxType::Geq10, FxType::Geq31, FxType::Limit, FxType::Comp, FxType::Eq, FxType::Delay};
    Rng rng;
    FxUnit u = makeUnit(fxDefaults(FxType::Geq31));
    FxContext ctx;
    bool ok = true;
    float worst = 0.0f;
    for (int blockNo = 0; blockNo < 600; ++blockNo) {
        FxParams p;
        p.type = u.type();
        if (blockNo % 40 == 0) p.type = types[rng.u() % 6u];
        for (float& v : p.p) {
            const uint32_t k = rng.u() % 4u;
            v = k == 0 ? 0.0f : (k == 1 ? 1.0f : rng.f());
        }
        p.mix = rng.f() < 0.5f ? 1.0f : rng.f();
        if (p.type == FxType::Off) p.type = FxType::Limit;
        u.setParams(p);
        std::vector<float> in(2 * 480), out(2 * 480);
        for (float& x : in) x = rng.bi();
        u.process(in.data(), out.data(), 480, ctx);
        for (float x : out) {
            worst = std::max(worst, std::fabs(x));
            if (!(std::fabs(x) < 400.0f)) ok = false;
        }
    }
    if (!ok) std::fprintf(stderr, "  pico %g\n", static_cast<double>(worst));
    CHECK(ok);
}

TEST(m8_engine_fx_gr_reports_limit_and_comp_and_zero_for_the_rest) {
    Rig g;
    auto smp = makeSample(std::vector<float>(4 * kSr, 0.8f));
    for (int i = 0; i < 8; ++i) g.eng.sampler().setSample(i, smp);
    FxParams lim = fxDefaults(FxType::Limit);
    lim.p[1] = 0.5f;  // -6 dB
    FxParams cmp = fxDefaults(FxType::Comp);
    cmp.p[0] = 0.5f;
    cmp.p[1] = 0.8f;
    CHECK(g.eng.setFx(kChainMaster, 0, lim));
    CHECK(g.eng.setFx(kChainMaster, 1, cmp));
    CHECK(g.eng.setFx(kChainMaster, 2, fxDefaults(FxType::Eq)));
    CHECK(g.eng.fxGr(kChainMaster, 0) == 0.0f);
    g.run(480);
    for (int i = 0; i < 8; ++i) g.eng.sampler().noteOn(i, 127);
    g.run(kSr / 2);
    CHECK(g.eng.fxGr(kChainMaster, 0) > 3.0f);   // LIMIT: la suma (8 x 0,8) pasa mucho del techo
    CHECK(g.eng.fxGr(kChainMaster, 1) > 1.0f);   // COMP (tras el limitador): comprime la senal limitada
    CHECK(g.eng.fxGr(kChainMaster, 2) == 0.0f);  // EQ: 0
    CHECK(g.eng.fxGr(kChainMaster, 3) == 0.0f);  // slot vacio
    CHECK(g.eng.fxGr(kChainAux0, 0) == 0.0f);    // REVERB
    CHECK(g.eng.fxGr(-1, 0) == 0.0f && g.eng.fxGr(kChains, 0) == 0.0f && g.eng.fxGr(0, 5) == 0.0f && g.eng.fxGr(0, -1) == 0.0f);
    // Quitar el limitador pone su GR a 0.
    g.eng.setFx(kChainMaster, 0, FxParams());
    g.run(kSr / 4);
    CHECK(g.eng.fxGr(kChainMaster, 0) == 0.0f);
    // El COMP solo (sin limitador delante) reporta GR.
    g.eng.setFx(kChainMaster, 1, cmp);
    g.run(kSr / 4);
    CHECK(g.eng.fxGr(kChainMaster, 1) > 1.0f);
    g.eng.collectGarbage();
}

TEST(m8_cpu_peak_holds_three_seconds_and_overloads_are_counted) {
    Rig g;
    CHECK(g.eng.cpuPeak() == 0.0f && g.eng.overloads() == 0u);
    g.eng.setCpuLoadOverrideForTest(0.9f);
    g.run(kSr / 2, 480);  // 0,5 s: la media suavizada sube hasta ~0,9
    const float peak = g.eng.cpuPeak();
    CHECK(peak > 0.85f && peak <= 0.9001f);
    CHECK(g.eng.overloads() == 0u);
    g.eng.setCpuLoadOverrideForTest(0.1f);
    g.run(kSr, 480);  // 1 s despues: cpuLoad ya bajo, el pico se mantiene
    CHECK(g.eng.cpuLoad() < 0.2f);
    CHECK_NEAR(g.eng.cpuPeak(), peak, 1e-6);
    g.run(kSr, 480);  // 2 s
    CHECK_NEAR(g.eng.cpuPeak(), peak, 1e-6);
    g.run(kSr * 3 / 2, 480);  // 3,5 s tras el pico: ya se solto
    CHECK(g.eng.cpuPeak() < 0.2f);
    // overloads: un callback por encima de 1,0
    g.eng.setCpuLoadOverrideForTest(1.5f);
    g.run(480 * 10, 480);
    CHECK(g.eng.overloads() == 10u);
    g.eng.setCpuLoadOverrideForTest(1.0f);  // justo en el limite: no cuenta
    g.run(480 * 10, 480);
    CHECK(g.eng.overloads() == 10u);
    g.eng.setCpuLoadOverrideForTest(-1.0f);  // medida real: el callback es mucho mas corto que su bloque
    g.run(480 * 10, 480);
    CHECK(g.eng.overloads() == 10u);
}

TEST(m8_voice_guard_steps_down_and_recovers_with_hysteresis_and_never_touches_effects) {
    Rig g;
    auto smp = makeSample(std::vector<float>(60 * kSr, 0.01f));
    for (int i = 0; i < 32; ++i) g.eng.sampler().setSample(i, smp);
    CHECK(g.eng.setFx(kChainMaster, 0, fxDefaults(FxType::Limit)));
    CHECK(g.eng.setFx(kChainAux0 + 2, 0, fxDefaults(FxType::Geq31)));
    const int used = g.eng.fxUsed();
    const int alive = fxEffectsAlive();
    for (int i = 0; i < 32; ++i) g.eng.sampler().noteOn(i, 100);
    g.run(480, 480);
    CHECK(g.eng.voiceCap() == 32 && g.eng.guardEvents() == 0u);
    CHECK(g.eng.sampler().activeVoices() == 32);

    g.eng.setCpuLoadOverrideForTest(0.95f);
    g.run(kSr * 15 / 100, 480);  // 0,15 s: la media aun no llega a 0,85
    CHECK(g.eng.voiceCap() == 32 && g.eng.guardEvents() == 0u);
    g.run(kSr * 55 / 100, 480);  // 0,70 s: > 0,85 desde ~0,22 s; a los 300 ms baja un escalon
    CHECK(g.eng.voiceCap() == 24 && g.eng.guardEvents() == 1u);
    CHECK(g.eng.sampler().activeVoices() <= 24);
    g.run(kSr / 2, 480);  // 1,20 s: segundo escalon
    CHECK(g.eng.voiceCap() == 16 && g.eng.guardEvents() == 2u);
    CHECK(g.eng.sampler().activeVoices() <= 16);
    g.run(kSr, 480);  // sigue alta: no baja de 16 ni cuenta mas
    CHECK(g.eng.voiceCap() == 16 && g.eng.guardEvents() == 2u);
    // Con el limite en 16, nuevas notas no pasan de 16 voces vivas.
    for (int i = 0; i < 32; ++i) g.eng.sampler().noteOn(i, 100);
    g.run(480, 480);
    CHECK(g.eng.sampler().activeVoices() <= 16);

    // Histeresis: entre 0,6 y 0,85 no sube ni baja, por mucho tiempo que pase.
    g.eng.setCpuLoadOverrideForTest(0.7f);
    g.run(5 * kSr, 480);
    CHECK(g.eng.voiceCap() == 16 && g.eng.guardEvents() == 2u);
    // Por debajo de 0,6 durante 2 s sube un escalon (y otros 2 s, el siguiente).
    g.eng.setCpuLoadOverrideForTest(0.3f);
    g.run(kSr * 3 / 2, 480);  // aun no han pasado los 2 s
    CHECK(g.eng.voiceCap() == 16);
    g.run(kSr, 480);
    CHECK(g.eng.voiceCap() == 24);
    g.run(kSr, 480);
    CHECK(g.eng.voiceCap() == 24);
    g.run(kSr * 3 / 2, 480);
    CHECK(g.eng.voiceCap() == 32);
    g.run(5 * kSr, 480);
    CHECK(g.eng.voiceCap() == 32 && g.eng.guardEvents() == 2u);
    // Los efectos no se tocaron.
    CHECK(g.eng.fxUsed() == used && fxEffectsAlive() == alive);
    CHECK(g.eng.fx(kChainMaster, 0).type == FxType::Limit && g.eng.fx(kChainAux0 + 2, 0).type == FxType::Geq31);
    // Y vuelve a haber hasta 32 voces.
    for (int i = 0; i < 32; ++i) g.eng.sampler().noteOn(i, 100);
    g.run(480, 480);
    CHECK(g.eng.sampler().activeVoices() == 32);
    // prepare() restablece el limite y las estadisticas.
    g.eng.setCpuLoadOverrideForTest(0.95f);
    g.run(kSr * 2, 480);
    CHECK(g.eng.voiceCap() < 32);
    g.eng.prepare(kSr, 1024);
    CHECK(g.eng.voiceCap() == 32 && g.eng.guardEvents() == 0u && g.eng.overloads() == 0u && g.eng.cpuPeak() == 0.0f);
    g.eng.collectGarbage();
}

TEST(m8_process_with_geq_limit_and_comp_pages_does_not_allocate) {
    Rig g;
    std::vector<float> mono(static_cast<size_t>(kSr));
    {
        Rng r;
        for (float& x : mono) x = 0.3f * r.bi();
    }
    auto smp = makeSample(mono);
    PadParams pp;
    pp.send[0] = 0.7f;
    for (int i = 0; i < 4; ++i) {
        g.eng.sampler().setSample(i, smp);
        g.eng.sampler().setPadParams(i, pp);
    }
    FxParams g31 = fxDefaults(FxType::Geq31), g10 = fxDefaults(FxType::Geq10), lim = fxDefaults(FxType::Limit),
             cmp = fxDefaults(FxType::Comp);
    CHECK(g.eng.setFx(0, 0, g31));
    CHECK(g.eng.setFx(1, 0, g10));
    CHECK(g.eng.setFx(2, 1, lim));
    CHECK(g.eng.setFx(kChainAux0, 1, g31));
    CHECK(g.eng.setFx(kChainMaster, 0, g31));
    CHECK(g.eng.setFx(kChainMaster, 1, lim));
    CHECK(g.eng.setFx(kChainMaster, 2, cmp));
    std::vector<float> buf(2 * 480);
    g.eng.process(buf.data(), 480, 0);
    for (int i = 0; i < 4; ++i) g.eng.sampler().noteOn(i, 100);
    Rng rng;
    long worst = 0;
    for (int round = 0; round < 80; ++round) {
        // Mover bandas, OUT, los parametros de la segunda pagina del COMP y del LIMIT (del hilo de control, sin contar).
        for (int k = 0; k < 32; ++k) g31.p[k] = rng.f();
        for (int k = 0; k < 11; ++k) g10.p[k] = rng.f();
        for (int k = 0; k < 4; ++k) lim.p[k] = rng.f();
        for (int k = 0; k < 6; ++k) cmp.p[k] = rng.f();
        g.eng.setFx(0, 0, g31);
        g.eng.setFx(1, 0, g10);
        g.eng.setFx(2, 1, lim);
        g.eng.setFx(kChainAux0, 1, g31);
        g.eng.setFx(kChainMaster, 0, g31);
        g.eng.setFx(kChainMaster, 1, lim);
        g.eng.setFx(kChainMaster, 2, cmp);
        if (round % 20 == 19) g.eng.swapFx(kChainMaster, 0, 1);
        g_allocCount = 0;
        g_countAllocs = true;
        for (int b = 0; b < 3; ++b) g.eng.process(buf.data(), 480, 0);
        g_countAllocs = false;
        worst = std::max(worst, g_allocCount.load());
        if (round % 10 == 9) g.eng.sampler().noteOn(round % 4, 100);
    }
    CHECK(worst == 0L);
    g.eng.collectGarbage();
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
    pp.eq.band[0].gainDb = 4.0f;
    pp.eq.band[1].gainDb = -3.0f;
    pp.eq.band[3].gainDb = 2.0f;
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
    pp.eq.band[0].gainDb = 4.0f;
    pp.eq.band[1].gainDb = -3.0f;
    pp.eq.band[3].gainDb = 2.0f;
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

TEST(perf_m8_geq_and_limit_cost_per_effect) {
    Rng rng;
    std::vector<float> in(static_cast<size_t>(5 * kSr) * 2);
    for (float& x : in) x = 0.3f * rng.bi();
    struct Item {
        const char* label;
        FxParams p;
    };
    std::vector<Item> items;
    auto geq = [&](FxType t, int active, const char* label) {
        FxParams p = fxDefaults(t);
        const int n = fxGeqBands(t);
        for (int k = 0; k < active && k < n; ++k) {
            const int b = active >= n ? k : k * n / active;  // repartidas por el espectro
            p.p[b] = (k % 2) ? 0.2f : 0.85f;
        }
        items.push_back({label, p});
    };
    geq(FxType::Geq10, 10, "GEQ10, 10 bandas activas");
    geq(FxType::Geq10, 4, "GEQ10, 4 bandas activas");
    geq(FxType::Geq31, 31, "GEQ31, 31 bandas activas");
    geq(FxType::Geq31, 4, "GEQ31, 4 bandas activas");
    FxParams lim = fxDefaults(FxType::Limit);
    lim.p[0] = 0.8f;
    lim.p[1] = 0.5f;
    items.push_back({"LIMIT limitando (+14 dB, techo -6 dB)", lim});
    FxParams cmp = fxDefaults(FxType::Comp);
    items.push_back({"COMP (defecto, para comparar)", cmp});
    for (const Item& it : items) {
        FxUnit u = makeUnit(it.p);
        const auto a = std::chrono::steady_clock::now();
        const std::vector<float> o = runUnit(u, in, 256);
        const auto b = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(b - a).count();
        std::printf("  [perf] %-40s: %.1f ms para 5 s = %.2f %% de tiempo real\n", it.label, ms, 100.0 * ms / 5000.0);
        CHECK(allFiniteBelow(o, 1000.0f));
    }
}

TEST(perf_m8_worst_case_of_m61_plus_geq31_in_master_and_limit) {
    Rig g;
    Rng rng;
    std::vector<float> noise(6 * kSr);
    for (float& x : noise) x = 0.03f * rng.bi();
    auto smp = makeSample(noise);
    PadParams pp;
    pp.eq.band[0].gainDb = 4.0f;
    pp.eq.band[1].gainDb = -3.0f;
    pp.eq.band[3].gainDb = 2.0f;
    for (float& s : pp.send) s = 0.4f;
    for (int i = 0; i < 32; ++i) {
        g.eng.sampler().setSample(i, smp);
        g.eng.sampler().setPadParams(i, pp);
    }
    // Como el peor caso de M6.1 (24 efectos) pero con el MASTER = GEQ31 (todas las bandas activas) + COMP + EQ + LIMIT.
    const FxType heavy[] = {FxType::Reverb, FxType::Delay, FxType::Chorus, FxType::Vinyl, FxType::Comp, FxType::Drive, FxType::Filter, FxType::Eq};
    int n = 0;
    auto put = [&](int chain, int slot) {
        FxParams p = fxDefaults(heavy[n % 8]);
        p.mix = 0.5f;
        if (g.eng.setFx(chain, slot, p)) ++n;
    };
    for (int a = 0; a < 4; ++a)
        for (int s = 0; s < 3; ++s) put(kChainAux0 + a, s);
    for (int b = 0; b < 2; ++b)
        for (int s = 0; s < 2; ++s) put(kChainPgm0 + b, s);
    for (int i = 0; i < 4; ++i) put(i, 0);
    FxParams g31 = fxDefaults(FxType::Geq31);
    for (int k = 0; k < 31; ++k) g31.p[k] = (k % 2) ? 0.3f : 0.7f;
    FxParams lim = fxDefaults(FxType::Limit);
    lim.p[0] = 0.5f;
    CHECK(g.eng.setFx(kChainMaster, 0, g31));
    CHECK(g.eng.setFx(kChainMaster, 1, fxDefaults(FxType::Comp)));
    CHECK(g.eng.setFx(kChainMaster, 2, fxDefaults(FxType::Eq)));
    CHECK(g.eng.setFx(kChainMaster, 3, lim));
    CHECK(g.eng.fxUsed() == kFxPool);
    g.run(4800);
    for (int i = 0; i < 32; ++i) g.eng.sampler().noteOn(i, 100);
    runPerf(g, 3 * kSr, "peor caso de M6.1 con MASTER = GEQ31 (31 bandas) + COMP + EQ + LIMIT");
    CHECK(g.eng.sampler().activeChannels() == 32);
    CHECK(g.eng.fxGr(kChainMaster, 3) >= 0.0f);
}

// ---------------------------------------------------------------------------
// EQ parametrico de 4 bandas del canal (PadEq / ParamEq)
// ---------------------------------------------------------------------------
namespace {
// Gana (dB, RMS) de un ParamEq a la frecuencia dada, con el seno ya asentado (2 s; se mide el ultimo medio segundo).
double peqGainDb(const PadEq& e, double f) {
    ParamEq q;
    q.prepare(kSr);
    q.setTargets(e, true);
    const int frames = 2 * kSr;
    std::vector<float> v = sine(frames, f, 0.1f);
    q.process(v.data(), frames);
    const double rin = 0.1 / std::sqrt(2.0);
    double acc = 0.0;
    int n = 0;
    for (int i = frames - kSr / 2; i < frames; ++i, ++n) acc += static_cast<double>(v[static_cast<size_t>(i) * 2]) * v[static_cast<size_t>(i) * 2];
    return 20.0 * std::log10(std::sqrt(acc / n + 1e-30) / rin);
}
// EQ con SOLO la banda 0 activa con esos valores (las demas apagadas).
PadEq oneBand(EqType t, float hz, float db, float q) {
    PadEq e;
    for (EqBand& b : e.band) b.on = false;
    e.band[0] = EqBand{true, t, hz, db, q};
    return e;
}
// Mayor salto entre muestras consecutivas (canal L), para detectar chasquidos.
float maxStep(const std::vector<float>& v, int from, int to) {
    float m = 0.0f;
    for (int i = std::max(from, 1); i < to; ++i) m = std::max(m, std::fabs(v[static_cast<size_t>(i) * 2] - v[static_cast<size_t>(i - 1) * 2]));
    return m;
}
}  // namespace

TEST(param_eq_defaults_ids_and_flatness) {
    PadEq e;
    CHECK(e.on);
    CHECK(e.band[0].type == EqType::LowShelf && e.band[0].freq == 100.0f);
    CHECK(e.band[1].type == EqType::Bell && e.band[1].freq == 400.0f && e.band[1].q == 1.0f);
    CHECK(e.band[2].type == EqType::Bell && e.band[2].freq == 2500.0f && e.band[2].q == 1.0f);
    CHECK(e.band[3].type == EqType::HighShelf && e.band[3].freq == 8000.0f);
    for (const EqBand& b : e.band) CHECK(b.on && b.gainDb == 0.0f);
    CHECK(eqIsFlat(e));
    for (int t = 0; t < kEqTypes; ++t) {
        EqType back = EqType::Bell;
        CHECK(eqTypeFromId(eqTypeId(static_cast<EqType>(t)), back) && back == static_cast<EqType>(t));
        CHECK(std::strlen(eqTypeName(static_cast<EqType>(t))) > 0 && std::strlen(eqTypeShort(static_cast<EqType>(t))) <= 4);
    }
    EqType x;
    CHECK(!eqTypeFromId("zzz", x));
    // gain no aplica a CUT / NOTCH: plano solo si ninguno de esos esta ON
    e.band[1].gainDb = 0.004f;
    CHECK(eqIsFlat(e));
    e.band[1].gainDb = 0.5f;
    CHECK(!eqIsFlat(e));
    e.on = false;
    CHECK(eqIsFlat(e));  // bypass
    e.on = true;
    e.band[1].on = false;
    CHECK(eqIsFlat(e));  // banda apagada
    e.band[1].on = true;
    e.band[1].gainDb = 0.0f;
    e.band[2].type = EqType::LowCut;
    CHECK(!eqIsFlat(e));
    e.band[2].type = EqType::Notch;
    CHECK(!eqIsFlat(e));
    e.band[2].on = false;
    CHECK(eqIsFlat(e));
    // sanitize: NaN y fuera de rango
    PadEq w;
    w.band[0].freq = std::nanf("");
    w.band[1].gainDb = 1e9f;
    w.band[2].q = -3.0f;
    w.band[3].freq = 1e9f;
    eqSanitize(w);
    CHECK(w.band[0].freq == 100.0f && w.band[1].gainDb == kEqMaxDb && w.band[2].q == kEqMinQ && w.band[3].freq == kEqMaxHz);
}

TEST(param_eq_bell_gain_at_its_frequency_and_flat_far_away) {
    const PadEq e = oneBand(EqType::Bell, 1000.0f, 6.0f, 1.0f);
    CHECK_NEAR(peqGainDb(e, 1000.0), 6.0, 0.15);
    CHECK_NEAR(peqGainDb(e, 50.0), 0.0, 0.2);
    CHECK_NEAR(peqGainDb(e, 15000.0), 0.0, 0.3);
    const PadEq c = oneBand(EqType::Bell, 1000.0f, -12.0f, 2.0f);
    CHECK_NEAR(peqGainDb(c, 1000.0), -12.0, 0.2);
    CHECK_NEAR(eqResponseDb(e, 1000.0, kSr), 6.0, 0.01);  // la funcion de transferencia pura coincide
    // Q estrecho: a media octava ya casi plano; Q ancho: no
    const PadEq nar = oneBand(EqType::Bell, 1000.0f, 12.0f, 10.0f), wide = oneBand(EqType::Bell, 1000.0f, 12.0f, 0.3f);
    CHECK(eqResponseDb(nar, 1414.0, kSr) < 2.0);
    CHECK(eqResponseDb(wide, 1414.0, kSr) > 8.0);
}

TEST(param_eq_low_cut_and_high_cut_are_12_db_per_octave) {
    const PadEq lc = oneBand(EqType::LowCut, 100.0f, 0.0f, 0.7071f);
    CHECK_NEAR(peqGainDb(lc, 100.0), -3.0, 0.25);
    CHECK(peqGainDb(lc, 25.0) < -20.0);  // 2 octavas por debajo: ~ -24 dB
    CHECK_NEAR(peqGainDb(lc, 50.0), -12.3, 1.0);
    CHECK_NEAR(peqGainDb(lc, 2000.0), 0.0, 0.1);
    const PadEq hc = oneBand(EqType::HighCut, 4000.0f, 0.0f, 0.7071f);
    CHECK_NEAR(peqGainDb(hc, 4000.0), -3.0, 0.3);
    CHECK(peqGainDb(hc, 16000.0) < -18.0);
    CHECK_NEAR(peqGainDb(hc, 200.0), 0.0, 0.1);
    // Q alto = resonancia en el corte
    const PadEq lcr = oneBand(EqType::LowCut, 200.0f, 0.0f, 8.0f);
    CHECK(eqResponseDb(lcr, 200.0, kSr) > 15.0);
}

TEST(param_eq_shelves_and_notch) {
    const PadEq ls = oneBand(EqType::LowShelf, 200.0f, 9.0f, 0.7071f);
    CHECK_NEAR(peqGainDb(ls, 30.0), 9.0, 0.5);
    CHECK_NEAR(peqGainDb(ls, 200.0), 4.5, 0.3);  // en su frecuencia: la mitad de la ganancia
    CHECK_NEAR(peqGainDb(ls, 5000.0), 0.0, 0.2);
    const PadEq hs = oneBand(EqType::HighShelf, 4000.0f, -6.0f, 0.7071f);
    CHECK_NEAR(peqGainDb(hs, 18000.0), -6.0, 0.8);
    CHECK_NEAR(peqGainDb(hs, 4000.0), -3.0, 0.3);
    CHECK_NEAR(peqGainDb(hs, 200.0), 0.0, 0.1);
    const PadEq nt = oneBand(EqType::Notch, 1000.0f, 0.0f, 5.0f);
    CHECK(peqGainDb(nt, 1000.0) < -30.0);
    CHECK_NEAR(peqGainDb(nt, 2000.0), 0.0, 0.5);
    CHECK_NEAR(peqGainDb(nt, 500.0), 0.0, 0.5);
    // las 4 bandas se suman en dB (a 0 dB entre las demas): B1 +6 en 100 Hz y B4 -6 en 8 kHz
    PadEq e;
    e.band[0].gainDb = 6.0f;
    e.band[3].gainDb = -6.0f;
    CHECK_NEAR(peqGainDb(e, 20.0), eqResponseDb(e, 20.0, kSr), 0.2);
    CHECK_NEAR(peqGainDb(e, 20000.0), eqResponseDb(e, 20000.0, kSr), 0.4);
    e.on = false;
    CHECK(eqResponseDb(e, 100.0, kSr) == 0.0);
}

TEST(param_eq_flat_or_bypassed_is_bit_identical_and_does_nothing) {
    Rng rng;
    std::vector<float> in(2 * 4096);
    for (float& x : in) x = 0.5f * rng.bi();
    auto same = [&](const PadEq& e, bool snap) {
        ParamEq q;
        q.prepare(kSr);
        q.setTargets(e, snap);
        CHECK(!q.active());
        std::vector<float> v = in;
        q.process(v.data(), 4096);
        return std::memcmp(v.data(), in.data(), v.size() * sizeof(float)) == 0;
    };
    PadEq flat;
    CHECK(same(flat, true) && same(flat, false));
    PadEq byp;
    byp.band[0].gainDb = 12.0f;
    byp.band[2].type = EqType::HighCut;
    byp.on = false;
    CHECK(same(byp, true) && same(byp, false));
    PadEq off = byp;
    off.on = true;
    for (EqBand& b : off.band) b.on = false;
    CHECK(same(off, true));
    // activo y luego en bypass: tras el fundido (6 ms) la salida vuelve a ser identica y el procesador se duerme
    ParamEq q;
    q.prepare(kSr);
    PadEq e;
    e.band[1].gainDb = 9.0f;
    e.band[2].type = EqType::LowCut;
    e.band[2].freq = 300.0f;
    q.setTargets(e, true);
    CHECK(q.active());
    std::vector<float> v(2 * 2048);
    for (float& x : v) x = 0.3f * rng.bi();
    q.process(v.data(), 2048);
    e.on = false;
    q.setTargets(e);
    CHECK(q.active());  // sigue hasta acabar el fundido
    std::vector<float> w(2 * 2048), w0;
    for (float& x : w) x = 0.3f * rng.bi();
    w0 = w;
    q.process(w.data(), 2048);
    CHECK(!q.active());
    CHECK(std::memcmp(w.data() + 2 * 1024, w0.data() + 2 * 1024, 2 * 1024 * sizeof(float)) == 0);
}

TEST(param_eq_changes_are_smooth_no_clicks) {
    const int frames = kSr;
    auto run = [&](double hz, float amp, auto&& setup) {
        ParamEq q;
        q.prepare(kSr);
        PadEq e;
        q.setTargets(e, true);
        std::vector<float> v = sine(frames, hz, amp);
        bool done = false;
        for (int pos = 0; pos < frames; pos += 128) {
            if (!done && pos >= kSr / 2) {
                setup(q);
                done = true;
            }
            q.process(v.data() + 2 * pos, std::min(128, frames - pos));
        }
        return v;
    };
    // ganancia de una campana de 0 a +12 dB con un seno de 1 kHz (salto maximo estacionario: 2*pi*f/fs*A ~ 0,26 con A = 2)
    {
        const auto v = run(1000.0, 0.5f, [](ParamEq& q) {
            PadEq e;
            e.band[2].freq = 1000.0f;
            e.band[2].gainDb = 12.0f;
            q.setTargets(e);
        });
        CHECK(maxStep(v, 0, frames) < 0.3f);
        CHECK(peakRange(v, frames - 4800, frames) > 1.9f);  // llega a ~ +12 dB (x4)
    }
    // activar un LOW CUT, un HIGH CUT y un NOTCH con senal grave de amplitud alta (una discontinuidad se veria como un salto grande)
    for (EqType t : {EqType::LowCut, EqType::HighCut, EqType::Notch}) {
        const auto v = run(150.0, 0.5f, [t](ParamEq& q) {
            PadEq e;
            e.band[1] = EqBand{true, t, t == EqType::HighCut ? 60.0f : 200.0f, 0.0f, 1.0f};
            q.setTargets(e);
        });
        CHECK(maxStep(v, 0, frames) < 0.05f);  // salto maximo del seno de 150 Hz a 0,5: 0,0098
    }
    // cambio de TIPO con la banda sonando (BELL +12 -> HIGH CUT), ON / OFF de banda y bypass
    {
        PadEq a;
        a.band[1] = EqBand{true, EqType::Bell, 150.0f, 12.0f, 1.0f};
        auto start = [&](double hz, float amp, auto&& change) {
            ParamEq q;
            q.prepare(kSr);
            q.setTargets(a, true);
            std::vector<float> v = sine(frames, hz, amp);
            for (int pos = 0; pos < frames; pos += 100) {
                if (pos == kSr / 2) change(q);
                q.process(v.data() + 2 * pos, std::min(100, frames - pos));
            }
            return v;
        };
        const float lim = 2.0f * 3.14159265f * 150.0f / kSr * 0.5f * 4.0f * 1.5f;  // seno de 150 Hz a A = 0,5 * 4 (+12 dB), con margen
        auto v = start(150.0, 0.5f, [&](ParamEq& q) {
            PadEq b = a;
            b.band[1].type = EqType::HighCut;
            b.band[1].freq = 70.0f;
            q.setTargets(b);
        });
        CHECK(maxStep(v, 0, frames) < lim);
        v = start(150.0, 0.5f, [&](ParamEq& q) {
            PadEq b = a;
            b.band[1].on = false;
            q.setTargets(b);
        });
        CHECK(maxStep(v, 0, frames) < lim);
        v = start(150.0, 0.5f, [&](ParamEq& q) {
            PadEq b = a;
            b.on = false;
            q.setTargets(b);
        });
        CHECK(maxStep(v, 0, frames) < lim);
        // y volver a encender tras el bypass
        v = start(150.0, 0.5f, [&](ParamEq& q) {
            PadEq b = a;
            b.on = false;
            q.setTargets(b);
            std::vector<float> junk(2 * 1000, 0.0f);
            q.process(junk.data(), 1000);
            q.setTargets(a);
        });
        CHECK(maxStep(v, 0, frames) < lim * 1.2f);
    }
    // movimiento continuo de frecuencia (barrido) y de ganancia: sin saltos
    {
        ParamEq q;
        q.prepare(kSr);
        PadEq e;
        e.band[1] = EqBand{true, EqType::Bell, 300.0f, 10.0f, 2.0f};
        q.setTargets(e, true);
        std::vector<float> v = sine(frames, 220.0, 0.3f);
        for (int pos = 0, k = 0; pos < frames; pos += 64, ++k) {
            e.band[1].freq = 300.0f * std::pow(2.0f, 4.0f * std::sin(static_cast<float>(k) * 0.02f));
            e.band[1].gainDb = 10.0f * std::sin(static_cast<float>(k) * 0.05f);
            q.setTargets(e);
            q.process(v.data() + 2 * pos, std::min(64, frames - pos));
        }
        CHECK(allFiniteBelow(v, 10.0f));
        CHECK(maxStep(v, 0, frames) < 0.5f);
    }
}

TEST(param_eq_extreme_parameters_never_produce_nan) {
    Rng rng;
    const float freqs[] = {20.0f, 21.0f, 8000.0f, 19000.0f, 20000.0f, 1e9f, -5.0f, std::nanf("")};
    const float gains[] = {-18.0f, 18.0f, 1e9f, -1e9f, std::nanf("")};
    const float qs[] = {0.3f, 10.0f, 0.0f, 1e6f, std::nanf("")};
    for (int sr : {44100, 48000, 96000}) {
        for (int t = 0; t < kEqTypes; ++t) {
            ParamEq q;
            q.prepare(sr);
            PadEq e;
            std::vector<float> v(2 * 4000);
            for (float f : freqs)
                for (float g : gains)
                    for (float qq : qs) {
                        for (EqBand& b : e.band) b = EqBand{true, static_cast<EqType>(t), f, g, qq};
                        q.setTargets(e, (static_cast<int>(f) + t) % 3 == 0);
                        for (float& x : v) x = rng.bi();  // ruido a escala completa
                        q.process(v.data(), 2000);
                        // 4 bandas iguales a +-18 dB con Q 10 pueden sumar > 120 dB: solo se exige que sea finito y acotado
                        CHECK(allFiniteBelow(v, 1e9f));
                    }
        }
    }
    // todas las bandas con Q 10 y +18 dB a la vez, con ruido: finito y acotado
    ParamEq q;
    q.prepare(kSr);
    PadEq e;
    for (int i = 0; i < kEqBands; ++i) e.band[i] = EqBand{true, EqType::Bell, 300.0f * static_cast<float>(i + 1), 18.0f, 10.0f};
    q.setTargets(e, true);
    std::vector<float> v(2 * kSr);
    for (float& x : v) x = rng.bi();
    q.process(v.data(), kSr);
    CHECK(allFiniteBelow(v, 1e4f));
    // parametros aleatorios cambiando cada 32 muestras
    uint32_t seed = 7;
    auto rnd = [&seed](float lo, float hi) {
        seed = seed * 1664525u + 1013904223u;
        return lo + (hi - lo) * static_cast<float>(seed >> 8) / 16777216.0f;
    };
    for (int pos = 0; pos < kSr; pos += 32) {
        for (EqBand& b : e.band) {
            b.type = static_cast<EqType>(static_cast<int>(rnd(0.0f, 6.0f)) % 6);
            b.freq = 20.0f * std::pow(1000.0f, rnd(0.0f, 1.0f));
            b.gainDb = rnd(-18.0f, 18.0f);
            b.q = rnd(0.3f, 10.0f);
            b.on = rnd(0.0f, 1.0f) > 0.2f;
        }
        e.on = rnd(0.0f, 1.0f) > 0.1f;
        q.setTargets(e);
        q.process(v.data() + 2 * pos, std::min(32, kSr - pos));
    }
    CHECK(allFiniteBelow(v, 1e5f));
}

TEST(param_eq_is_independent_of_block_size) {
    Rng rng;
    std::vector<float> in(2 * 9600);
    for (float& x : in) x = 0.3f * rng.bi();
    PadEq e;
    e.band[0] = EqBand{true, EqType::LowCut, 90.0f, 0.0f, 0.9f};
    e.band[1].gainDb = -7.0f;
    e.band[3].gainDb = 5.0f;
    std::vector<float> a[2];
    int k = 0;
    for (int block : {7, 480}) {
        ParamEq q;
        q.prepare(kSr);
        PadEq flat;
        q.setTargets(flat, true);
        a[k] = in;
        for (int pos = 0; pos < 9600; pos += block) {
            if (pos >= 2400 && pos - block < 2400) q.setTargets(e);  // el cambio llega entre bloques
            q.process(a[k].data() + 2 * pos, std::min(block, 9600 - pos));
        }
        ++k;
    }
    // el instante de recepcion del cambio difiere unas muestras entre troceos: la diferencia queda en el orden de la rampa
    CHECK(maxDiff(a[0], a[1]) < 0.05f);
    // y con el mismo instante y distinto troceo es identico
    std::vector<float> b[2];
    k = 0;
    for (int block : {64, 16}) {
        ParamEq q;
        q.prepare(kSr);
        q.setTargets(e, true);
        b[k] = in;
        for (int pos = 0; pos < 9600; pos += block) q.process(b[k].data() + 2 * pos, std::min(block, 9600 - pos));
        ++k;
    }
    CHECK(maxDiff(b[0], b[1]) < 1e-6f);
}

TEST(param_eq_in_the_mixer_channels_flat_uses_no_channel_and_cuts_shape_the_sound) {
    float lvl[3] = {0, 0, 0};
    for (int k = 0; k < 3; ++k) {
        Rig g;
        g.eng.sampler().setSample(0, makeSample(sineMono(2 * kSr, 100.0, 0.5f)));
        PadParams pp;
        pp.pan = -1.0f;
        if (k == 1) pp.eq.band[0] = EqBand{true, EqType::LowCut, 1000.0f, 0.0f, 0.7071f};  // sin ganancia: no plano
        if (k == 2) {                                                                       // el mismo pero en bypass: plano
            pp.eq.band[0] = EqBand{true, EqType::LowCut, 1000.0f, 0.0f, 0.7071f};
            pp.eq.on = false;
        }
        g.eng.sampler().setPadParams(0, pp);
        g.run(4800);
        g.eng.sampler().noteOn(0, 127);
        const std::vector<float> o = g.run(kSr);
        lvl[k] = peakRange(o, kSr / 2, kSr);
        CHECK(g.eng.sampler().activeChannels() == (k == 1 ? 1 : 0));
    }
    CHECK(lvl[0] > 0.2f);
    CHECK(lvl[1] < lvl[0] * 0.03f);  // 100 Hz por un LOW CUT de 1 kHz: -40 dB
    CHECK(std::fabs(lvl[2] - lvl[0]) < 1e-6f);
    // el canal se libera al quitar el EQ y su cola acaba
    Rig g;
    g.eng.sampler().setSample(0, makeSample(std::vector<float>(kSr, 0.1f)));
    PadParams pp;
    pp.eq.band[2] = EqBand{true, EqType::Bell, 1000.0f, 6.0f, 1.0f};
    g.eng.sampler().setPadParams(0, pp);
    g.eng.sampler().noteOn(0, 100);
    g.run(4800);
    CHECK(g.eng.sampler().activeChannels() == 1);
    pp.eq.band[2].gainDb = 0.0f;
    g.eng.sampler().setPadParams(0, pp);
    g.run(2 * kSr);
    CHECK(g.eng.sampler().activeChannels() == 0);
}

TEST(param_eq_does_not_allocate_in_the_audio_thread) {
    Rig g;
    g.eng.sampler().setSample(0, makeSample(std::vector<float>(4 * kSr, 0.3f)));
    g.eng.sampler().setSample(1, makeSample(sineMono(4 * kSr, 440.0, 0.3f)));
    PadParams pp;
    pp.eq.band[1].gainDb = 6.0f;
    g.eng.sampler().setPadParams(0, pp);
    g.eng.sampler().setPadParams(1, pp);
    std::vector<float> buf(2 * 480);
    g.eng.process(buf.data(), 480, 0);
    g.eng.sampler().noteOn(0, 100);
    g.eng.sampler().noteOn(1, 100);
    for (int round = 0; round < 8; ++round) {
        // los comandos (copia de PadParams a la cola) van fuera del conteo; el audio los consume dentro
        PadParams q = pp;
        q.eq.band[round % 4] = EqBand{round % 3 != 0, static_cast<EqType>(round % kEqTypes), 80.0f * static_cast<float>(round + 1), 9.0f - round, 0.5f + round};
        q.eq.on = round != 5;
        g.eng.sampler().setPadParams(0, q);
        g.eng.sampler().setPadParams(1, q);
        g_allocCount = 0;
        g_countAllocs = true;
        for (int b = 0; b < 30; ++b) g.eng.process(buf.data(), 480, 0);
        g_countAllocs = false;
        CHECK(g_allocCount.load() == 0L);
    }
    // y el ParamEq suelto
    ParamEq e;
    e.prepare(kSr);
    PadEq pe;
    std::vector<float> v(2 * 1000, 0.1f);
    g_allocCount = 0;
    g_countAllocs = true;
    for (int i = 0; i < 100; ++i) {
        pe.band[i % 4].gainDb = static_cast<float>(i % 13) - 6.0f;
        pe.band[(i + 1) % 4].type = static_cast<EqType>(i % kEqTypes);
        e.setTargets(pe, i % 10 == 0);
        e.process(v.data(), 1000);
    }
    g_countAllocs = false;
    CHECK(g_allocCount.load() == 0L);
}

TEST(perf_param_eq_16_channels_with_4_active_bands) {
    Rng rng;
    std::vector<float> noise(6 * kSr);
    for (float& x : noise) x = 0.05f * rng.bi();
    auto smp = makeSample(noise);
    double pct[3] = {0, 0, 0};
    const char* label[3] = {"16 pads con EQ plano (camino rapido)", "16 pads con 1 banda activa", "16 pads con las 4 bandas activas"};
    for (int k = 0; k < 3; ++k) {
        Rig g;
        PadParams pp;
        if (k >= 1) pp.eq.band[0].gainDb = 4.0f;
        if (k == 2) {
            pp.eq.band[1] = EqBand{true, EqType::Bell, 400.0f, -3.0f, 1.0f};
            pp.eq.band[2] = EqBand{true, EqType::LowCut, 80.0f, 0.0f, 0.7071f};
            pp.eq.band[3].gainDb = 2.0f;
        }
        for (int i = 0; i < 16; ++i) {
            g.eng.sampler().setSample(i, smp);
            g.eng.sampler().setPadParams(i, pp);
        }
        g.run(4800);
        for (int i = 0; i < 16; ++i) g.eng.sampler().noteOn(i, 100);
        pct[k] = runPerf(g, 3 * kSr, label[k]);
        CHECK(g.eng.sampler().activeChannels() == (k == 0 ? 0 : 16));
    }
    // ParamEq a pelo: 16 canales x 4 bandas, bloques de 256, 3 s
    {
        std::vector<ParamEq> eqs(16);
        PadEq e;
        e.band[0].gainDb = 4.0f;
        e.band[1] = EqBand{true, EqType::Bell, 400.0f, -3.0f, 1.0f};
        e.band[2] = EqBand{true, EqType::LowCut, 80.0f, 0.0f, 0.7071f};
        e.band[3].gainDb = 2.0f;
        for (ParamEq& q : eqs) {
            q.prepare(kSr);
            q.setTargets(e, true);
        }
        std::vector<float> v(2 * 256);
        for (float& x : v) x = 0.1f * rng.bi();
        const auto t0 = std::chrono::steady_clock::now();
        for (int blk = 0; blk < 3 * kSr / 256; ++blk)
            for (ParamEq& q : eqs) q.process(v.data(), 256);
        const auto t1 = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        const double p = 100.0 * ms / 3000.0;
        std::printf("  [perf] ParamEq 16 canales x 4 bandas: %.1f ms para 3 s = %.2f %% de tiempo real\n", ms, p);
        CHECK(p < 15.0);
    }
    std::printf("  [perf] el EQ de 4 bandas anade %.1f puntos de tiempo real a 16 pads (plano %.1f %%, 4 bandas %.1f %%)\n", pct[2] - pct[0], pct[0], pct[2]);
    CHECK(pct[2] < 25.0);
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
