// Pruebas del motor de audio (sampler, WAV, cola SPSC, kit de prueba).
// Mini framework copiado de test_main.cpp (sin tocar mk2_tests).
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <new>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "mk2/engine/bake.hpp"
#include "mk2/engine/kit_loader.hpp"
#include "mk2/engine/sample.hpp"
#include "mk2/engine/sampler.hpp"
#include "mk2/engine/spsc_queue.hpp"
#include "mk2/engine/test_kit.hpp"

using namespace mk2;

// ---------------------------------------------------------------------------
// Contador de reservas: operator new/delete globales solo en este ejecutable.
// Cuenta únicamente mientras g_countAllocs está activo (durante render).
// ---------------------------------------------------------------------------
static std::atomic<bool> g_countAllocs{false};
static std::atomic<long> g_allocCount{0};
static std::atomic<long> g_freeCount{0};
// Un hilo con esto activo no cuenta (el trabajador del BAKE: sus reservas no son las del hilo de audio).
static thread_local bool t_skipCount = false;

void* operator new(std::size_t n) {
    if (g_countAllocs.load(std::memory_order_relaxed) && !t_skipCount) g_allocCount.fetch_add(1);
    void* p = std::malloc(n ? n : 1);
    if (!p) throw std::bad_alloc();
    return p;
}
void operator delete(void* p) noexcept {
    if (p && g_countAllocs.load(std::memory_order_relaxed) && !t_skipCount) g_freeCount.fetch_add(1);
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
// Utilidades: construcción de WAV en memoria
// ---------------------------------------------------------------------------
namespace {

struct WavOpt {
    int tag = 1;  // 1 PCM, 3 float
    int bits = 16;
    int ch = 1;
    int rate = 44100;
    bool ext = false;   // WAVE_FORMAT_EXTENSIBLE
    bool junk = false;  // chunk desconocido de tamaño impar antes de data
};

void put16(std::vector<uint8_t>& o, uint32_t v) {
    o.push_back(static_cast<uint8_t>(v));
    o.push_back(static_cast<uint8_t>(v >> 8));
}
void put32(std::vector<uint8_t>& o, uint32_t v) {
    for (int i = 0; i < 4; ++i) o.push_back(static_cast<uint8_t>(v >> (8 * i)));
}
void putTag(std::vector<uint8_t>& o, const char* t) { o.insert(o.end(), t, t + 4); }

void encodeValue(std::vector<uint8_t>& o, const WavOpt& w, double v) {
    if (w.tag == 3) {
        if (w.bits == 32) {
            const float f = static_cast<float>(v);
            uint8_t b[4];
            std::memcpy(b, &f, 4);
            o.insert(o.end(), b, b + 4);
        } else {
            uint8_t b[8];
            std::memcpy(b, &v, 8);
            o.insert(o.end(), b, b + 8);
        }
        return;
    }
    if (w.bits == 8) {
        long q = std::lrint(v * 128.0) + 128;
        q = std::max(0L, std::min(255L, q));
        o.push_back(static_cast<uint8_t>(q));
        return;
    }
    const double full = std::ldexp(1.0, w.bits - 1);
    double qd = std::nearbyint(v * full);
    qd = std::max(-full, std::min(full - 1.0, qd));
    const int64_t q = static_cast<int64_t>(qd);
    for (int i = 0; i < w.bits / 8; ++i) o.push_back(static_cast<uint8_t>((q >> (8 * i)) & 0xFF));
}

std::vector<uint8_t> buildWav(const WavOpt& w, const std::vector<double>& vals) {
    std::vector<uint8_t> o;
    putTag(o, "RIFF");
    put32(o, 0);  // se corrige al final
    putTag(o, "WAVE");
    putTag(o, "fmt ");
    if (w.ext) {
        put32(o, 40);
        put16(o, 0xFFFE);
    } else {
        put32(o, 16);
        put16(o, static_cast<uint32_t>(w.tag));
    }
    put16(o, static_cast<uint32_t>(w.ch));
    put32(o, static_cast<uint32_t>(w.rate));
    put32(o, static_cast<uint32_t>(w.rate * w.ch * w.bits / 8));
    put16(o, static_cast<uint32_t>(w.ch * w.bits / 8));
    put16(o, static_cast<uint32_t>(w.bits));
    if (w.ext) {
        put16(o, 22);
        put16(o, static_cast<uint32_t>(w.bits));
        put32(o, 3);  // máscara de canales
        put16(o, static_cast<uint32_t>(w.tag));
        static const uint8_t tail[14] = {0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80,
                                         0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};
        o.insert(o.end(), tail, tail + 14);
    }
    if (w.junk) {
        putTag(o, "LIST");
        put32(o, 3);
        o.push_back(1);
        o.push_back(2);
        o.push_back(3);
        o.push_back(0);  // relleno
    }
    putTag(o, "data");
    const size_t sizePos = o.size();
    put32(o, 0);
    const size_t start = o.size();
    for (double v : vals) encodeValue(o, w, v);
    const uint32_t dlen = static_cast<uint32_t>(o.size() - start);
    for (int i = 0; i < 4; ++i) o[sizePos + static_cast<size_t>(i)] = static_cast<uint8_t>(dlen >> (8 * i));
    if (dlen & 1u) o.push_back(0);
    const uint32_t riff = static_cast<uint32_t>(o.size() - 8);
    for (int i = 0; i < 4; ++i) o[4 + static_cast<size_t>(i)] = static_cast<uint8_t>(riff >> (8 * i));
    return o;
}

const std::vector<double> kVals = {0.0, 0.5, -0.5, 0.25, -1.0, 0.75};

void checkWav(const WavOpt& w, int expectCh, double tol) {
    std::string err;
    const auto bytes = buildWav(w, kVals);
    auto s = loadWavFromMemory(bytes.data(), bytes.size(), "t", err);
    CHECK(s != nullptr);
    if (!s) {
        std::fprintf(stderr, "  (tag %d bits %d ch %d ext %d): %s\n", w.tag, w.bits, w.ch, w.ext, err.c_str());
        return;
    }
    CHECK_EQ(s->channels, expectCh);
    CHECK_EQ(s->sampleRate, w.rate);
    CHECK_EQ(s->frames(), kVals.size() / static_cast<size_t>(w.ch));
    const size_t nf = s->frames();
    for (size_t f = 0; f < nf; ++f)
        for (int c = 0; c < expectCh; ++c) {
            const double want = kVals[f * static_cast<size_t>(w.ch) + static_cast<size_t>(c)];
            CHECK_NEAR(s->data[f * static_cast<size_t>(expectCh) + static_cast<size_t>(c)], want, tol);
        }
}

}  // namespace

// ---------------------------------------------------------------------------
// WAV
// ---------------------------------------------------------------------------
TEST(wav_formats) {
    struct F { int tag, bits; double tol; };
    const F fmts[] = {{1, 8, 0.01},  {1, 16, 1e-4}, {1, 24, 1e-6},
                      {1, 32, 1e-8}, {3, 32, 1e-8}, {3, 64, 1e-8}};
    for (const F& f : fmts)
        for (int ch : {1, 2})
            for (bool ext : {false, true}) {
                WavOpt w;
                w.tag = f.tag;
                w.bits = f.bits;
                w.ch = ch;
                w.ext = ext;
                checkWav(w, ch, f.tol);
            }
}

TEST(wav_unknown_chunk_and_odd_padding) {
    WavOpt w;
    w.junk = true;
    w.ch = 2;
    checkWav(w, 2, 1e-4);
    w.bits = 8;  // data de 6 bytes (par); con 24 bits mono quedan 3*? bytes impares
    checkWav(w, 2, 0.01);
    WavOpt o;
    o.bits = 24;
    o.ch = 1;
    o.junk = true;
    // 6 muestras de 3 bytes = 18 bytes (par); usa 5 valores para dejar data impar (15 bytes)
    std::vector<double> five(kVals.begin(), kVals.begin() + 5);
    std::string err;
    auto bytes = buildWav(o, five);
    auto s = loadWavFromMemory(bytes.data(), bytes.size(), "t", err);
    CHECK(s != nullptr);
    if (s) CHECK_EQ(s->frames(), static_cast<size_t>(5));
}

TEST(wav_multichannel_takes_first_two) {
    WavOpt w;
    w.ch = 3;
    std::string err;
    const auto bytes = buildWav(w, kVals);  // 2 frames de 3 canales
    auto s = loadWavFromMemory(bytes.data(), bytes.size(), "t", err);
    CHECK(s != nullptr);
    if (!s) return;
    CHECK_EQ(s->channels, 2);
    CHECK_EQ(s->frames(), static_cast<size_t>(2));
    CHECK_NEAR(s->data[0], 0.0, 1e-4);
    CHECK_NEAR(s->data[1], 0.5, 1e-4);
    CHECK_NEAR(s->data[2], 0.25, 1e-4);  // frame 1, canal 0
    CHECK_NEAR(s->data[3], -1.0, 1e-4);
}

TEST(wav_invalid_inputs) {
    std::string err;
    WavOpt w;
    w.ch = 2;
    const auto good = buildWav(w, kVals);
    CHECK(loadWavFromMemory(good.data(), good.size(), "t", err) != nullptr);

    CHECK(loadWavFromMemory(nullptr, 0, "t", err) == nullptr);
    CHECK(!err.empty());
    CHECK(loadWavFromMemory(good.data(), 5, "t", err) == nullptr);

    // truncado a mitad de data: ahora se carga lo que hay (2 frames de 3), con aviso
    {
        auto t = loadWavFromMemory(good.data(), good.size() - 4, "t", err);
        CHECK(t != nullptr);
        if (t) {
            CHECK_EQ(t->frames(), static_cast<size_t>(2));
            CHECK(!t->warning.empty());
        }
    }
    // tamaño de chunk data falso (enorme): igual, hasta el final del archivo
    auto bad = good;
    const size_t dataSizePos = 12 + 8 + 16 + 4;
    bad[dataSizePos + 3] = 0xFF;
    {
        auto t = loadWavFromMemory(bad.data(), bad.size(), "t", err);
        CHECK(t != nullptr);
        if (t) {
            CHECK_EQ(t->frames(), static_cast<size_t>(3));
            CHECK(!t->warning.empty());
        }
    }
    // truncado sin ningun frame completo: error
    CHECK(loadWavFromMemory(good.data(), 12 + 8 + 16 + 8 + 2, "t", err) == nullptr);
    // un chunk previo a data que se sale del archivo sigue siendo error
    {
        WavOpt jw;
        jw.ch = 2;
        jw.junk = true;
        const auto jb = buildWav(jw, kVals);
        CHECK(loadWavFromMemory(jb.data(), 12 + 8 + 16 + 8 + 1, "t", err) == nullptr);
    }
    // fmt ausente: renombrar el chunk
    bad = good;
    std::memcpy(bad.data() + 12, "fmtx", 4);
    CHECK(loadWavFromMemory(bad.data(), bad.size(), "t", err) == nullptr);
    CHECK(err.find("fmt") != std::string::npos);
    // data ausente
    bad = good;
    std::memcpy(bad.data() + 12 + 8 + 16, "dat?", 4);
    CHECK(loadWavFromMemory(bad.data(), bad.size(), "t", err) == nullptr);
    // no es RIFF / WAVE
    bad = good;
    bad[0] = 'X';
    CHECK(loadWavFromMemory(bad.data(), bad.size(), "t", err) == nullptr);
    bad = good;
    bad[8] = 'X';
    CHECK(loadWavFromMemory(bad.data(), bad.size(), "t", err) == nullptr);
    // 0 canales y bits no soportados
    bad = good;
    bad[22] = 0;
    CHECK(loadWavFromMemory(bad.data(), bad.size(), "t", err) == nullptr);
    bad = good;
    bad[34] = 12;  // 12 bits
    CHECK(loadWavFromMemory(bad.data(), bad.size(), "t", err) == nullptr);
    // formato no soportado (ADPCM = 2)
    bad = good;
    bad[20] = 2;
    CHECK(loadWavFromMemory(bad.data(), bad.size(), "t", err) == nullptr);
    // archivo inexistente
    CHECK(loadWav("no_existe_12345.wav", err) == nullptr);
    CHECK(!err.empty());
}

// ---------------------------------------------------------------------------
// WAV "del mundo real": DAWs, grabadoras y packs de samples
// ---------------------------------------------------------------------------
namespace {
// Construye un WAV con chunks arbitrarios antes y despues de data. fmtSize 16, 18 o 40 (extensible).
struct RealOpt {
    int tag = 1, bits = 16, ch = 2, rate = 44100, fmtSize = 16;
    int container = 0;  // 0 = igual que bits; 32 con bits=24 -> 24 validos en contenedor de 32 (extensible)
    std::vector<std::pair<std::string, std::vector<uint8_t>>> before, after;
    uint32_t dataSizeOverride = 0;
    bool overrideData = false;
    bool trimAfterData = false;  // quita todo lo posterior a data y el relleno (grabadora)
};
std::vector<uint8_t> buildReal(const RealOpt& r, const std::vector<double>& vals) {
    std::vector<uint8_t> o;
    putTag(o, "RIFF");
    put32(o, 0);
    putTag(o, "WAVE");
    const int cont = r.container ? r.container : r.bits;
    auto chunk = [&](const std::string& id, const std::vector<uint8_t>& body) {
        o.insert(o.end(), id.begin(), id.end());
        put32(o, static_cast<uint32_t>(body.size()));
        o.insert(o.end(), body.begin(), body.end());
        if (body.size() & 1u) o.push_back(0);
    };
    putTag(o, "fmt ");
    const int fs = r.container ? 40 : r.fmtSize;
    put32(o, static_cast<uint32_t>(fs));
    put16(o, fs == 40 ? 0xFFFE : static_cast<uint32_t>(r.tag));
    put16(o, static_cast<uint32_t>(r.ch));
    put32(o, static_cast<uint32_t>(r.rate));
    put32(o, static_cast<uint32_t>(r.rate * r.ch * cont / 8));
    put16(o, static_cast<uint32_t>(r.ch * cont / 8));
    put16(o, static_cast<uint32_t>(cont));
    if (fs >= 18) put16(o, fs == 40 ? 22 : 0);
    if (fs == 40) {
        put16(o, static_cast<uint32_t>(r.bits));  // validBits
        put32(o, 3);
        put16(o, static_cast<uint32_t>(r.tag));
        static const uint8_t tail[14] = {0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80,
                                         0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};
        o.insert(o.end(), tail, tail + 14);
    }
    for (const auto& c : r.before) chunk(c.first, c.second);
    putTag(o, "data");
    const size_t sizePos = o.size();
    put32(o, 0);
    const size_t start = o.size();
    WavOpt w;
    w.tag = r.tag;
    w.bits = cont;
    for (double v : vals) encodeValue(o, w, v);
    const uint32_t dlen = static_cast<uint32_t>(o.size() - start);
    const uint32_t decl = r.overrideData ? r.dataSizeOverride : dlen;
    for (int i = 0; i < 4; ++i) o[sizePos + static_cast<size_t>(i)] = static_cast<uint8_t>(decl >> (8 * i));
    if ((dlen & 1u) && !r.trimAfterData) o.push_back(0);
    if (!r.trimAfterData)
        for (const auto& c : r.after) chunk(c.first, c.second);
    const uint32_t riff = static_cast<uint32_t>(o.size() - 8);
    for (int i = 0; i < 4; ++i) o[4 + static_cast<size_t>(i)] = static_cast<uint8_t>(riff >> (8 * i));
    return o;
}
std::vector<uint8_t> bytesOf(std::initializer_list<uint32_t> words) {
    std::vector<uint8_t> v;
    for (uint32_t w : words) put32(v, w);
    return v;
}
}  // namespace

TEST(wav_real_world_extra_chunks_before_and_after_data) {
    RealOpt r;
    r.before = {{"bext", std::vector<uint8_t>(602, 7)},  // BWF (tamano par)
                {"JUNK", std::vector<uint8_t>(27, 0)},   // impar, con relleno
                {"PAD ", std::vector<uint8_t>(13, 0)},
                {"LIST", std::vector<uint8_t>(31, 1)},
                {"iXML", std::vector<uint8_t>(5, 'x')}};
    // smpl: 9 palabras de cabecera (numLoops en la 8a) y 1 loop (id, tipo, start, end, fraccion, repeticiones)
    std::vector<uint8_t> smpl = bytesOf({0, 0, 22675, 60, 0, 0, 0, 1, 0, 0, 0, 1, 4, 0, 0});
    std::vector<uint8_t> acid = bytesOf({0, 0, 0, 0, 0, 0});
    const float tempo = 93.5f;
    std::memcpy(&acid[20], &tempo, 4);
    r.after = {{"smpl", smpl}, {"acid", acid}, {"cue ", std::vector<uint8_t>(9, 0)}, {"LIST", std::vector<uint8_t>(7, 0)}};
    const std::vector<double> v = {0.0, 0.5, -0.5, 0.25, -1.0, 0.75, 0.1, -0.1};
    std::string err;
    const auto bytes = buildReal(r, v);
    auto s = loadWavFromMemory(bytes.data(), bytes.size(), "t", err);
    CHECK(s != nullptr);
    if (!s) return;
    CHECK_EQ(s->frames(), static_cast<size_t>(4));
    CHECK_NEAR(s->data[1], 0.5, 1e-4);
    CHECK(s->warning.empty());
    CHECK_NEAR(s->acidBpm, 93.5, 1e-6);
    CHECK(s->hasLoop);
    CHECK_EQ(s->loopStart, 1u);
    CHECK_EQ(s->loopEnd, 4u);
}

TEST(wav_real_world_fmt_sizes_bits_channels_and_rates) {
    const std::vector<double> v = {0.0, 0.5, -0.5, 0.25, -1.0, 0.75, 0.125, -0.125, 0.3, 0.2, -0.3, 0.6};
    std::string err;
    for (int fmtSize : {16, 18}) {
        RealOpt r;
        r.fmtSize = fmtSize;
        auto b = buildReal(r, v);
        auto s = loadWavFromMemory(b.data(), b.size(), "t", err);
        CHECK(s != nullptr);
        if (s) CHECK_EQ(s->frames(), static_cast<size_t>(6));
    }
    {  // 24 bits en contenedor de 32 (extensible, validBits = 24)
        RealOpt r;
        r.bits = 24;
        r.container = 32;
        auto b = buildReal(r, v);
        auto s = loadWavFromMemory(b.data(), b.size(), "t", err);
        CHECK(s != nullptr);
        if (s) {
            CHECK_EQ(s->frames(), static_cast<size_t>(6));
            CHECK_NEAR(s->data[1], 0.5, 1e-6);
            CHECK_NEAR(s->data[4], -1.0, 1e-6);
        }
    }
    for (int ch : {1, 2, 3, 6}) {  // 24 bits empaquetado, extensible de 40 bytes, mono a multicanal
        RealOpt r;
        r.bits = 24;
        r.ch = ch;
        r.fmtSize = 40;
        auto b = buildReal(r, v);
        auto s = loadWavFromMemory(b.data(), b.size(), "t", err);
        CHECK(s != nullptr);
        if (s) {
            CHECK_EQ(s->channels, ch == 1 ? 1 : 2);
            CHECK_EQ(s->frames(), v.size() / static_cast<size_t>(ch));
            CHECK_NEAR(s->data[0], 0.0, 1e-6);
            CHECK_NEAR(s->data[1], ch == 1 ? 0.5 : 0.5, 1e-6);
        }
    }
    for (int rate : {8000, 11025, 22050, 32000, 44100, 48000, 88200, 96000, 176400, 192000}) {
        RealOpt r;
        r.rate = rate;
        auto b = buildReal(r, v);
        auto s = loadWavFromMemory(b.data(), b.size(), "t", err);
        CHECK(s != nullptr);
        if (s) CHECK_EQ(s->sampleRate, rate);
    }
}

TEST(wav_real_world_truncated_and_streaming_data) {
    const std::vector<double> v = {0.0, 0.5, -0.5, 0.25, -1.0, 0.75, 0.125, -0.125};  // 4 frames estereo
    std::string err;
    {  // la cabecera declara mas data del que hay (grabadora cortada a mitad)
        RealOpt r;
        r.overrideData = true;
        r.dataSizeOverride = 4000;
        r.trimAfterData = true;
        auto b = buildReal(r, v);
        auto s = loadWavFromMemory(b.data(), b.size(), "t", err);
        CHECK(s != nullptr);
        if (s) {
            CHECK_EQ(s->frames(), static_cast<size_t>(4));
            CHECK(!s->warning.empty());
        }
        // cortado a mitad de un frame: se descarta el frame incompleto
        auto s2 = loadWavFromMemory(b.data(), b.size() - 3, "t", err);
        CHECK(s2 != nullptr);
        if (s2) CHECK_EQ(s2->frames(), static_cast<size_t>(3));
    }
    for (uint32_t decl : {0u, 0xFFFFFFFFu}) {  // escritura en streaming
        RealOpt r;
        r.overrideData = true;
        r.dataSizeOverride = decl;
        r.trimAfterData = true;
        auto b = buildReal(r, v);
        auto s = loadWavFromMemory(b.data(), b.size(), "t", err);
        CHECK(s != nullptr);
        if (s) {
            CHECK_EQ(s->frames(), static_cast<size_t>(4));
            CHECK(!s->warning.empty());
            CHECK_NEAR(s->data[2], -0.5, 1e-4);
        }
    }
    {  // sin ningun frame completo: sigue siendo error
        RealOpt r;
        r.overrideData = true;
        r.dataSizeOverride = 0xFFFFFFFFu;
        r.trimAfterData = true;
        auto b = buildReal(r, {});
        CHECK(loadWavFromMemory(b.data(), b.size(), "t", err) == nullptr);
    }
}

TEST(wav_fuzz_200_mutations) {
    WavOpt w;
    w.ch = 2;
    w.junk = true;
    std::vector<double> vals;
    for (int i = 0; i < 200; ++i) vals.push_back(std::sin(i * 0.1));
    const auto good = buildWav(w, vals);
    std::mt19937 rng(12345);
    int accepted = 0;
    for (int it = 0; it < 200; ++it) {
        std::vector<uint8_t> m = good;
        const int nm = 1 + static_cast<int>(rng() % 4);
        for (int k = 0; k < nm; ++k) {
            switch (rng() % 4) {
                case 0: m[rng() % m.size()] = static_cast<uint8_t>(rng()); break;
                case 1: m[rng() % 64] = static_cast<uint8_t>(rng()); break;
                case 2: m.resize(rng() % (m.size() + 1)); break;
                default: {
                    if (m.size() >= 4) {
                        const size_t p = rng() % (m.size() - 3);
                        const uint32_t v = (rng() & 1) ? 0xFFFFFFFFu : static_cast<uint32_t>(rng());
                        for (int i = 0; i < 4; ++i) m[p + static_cast<size_t>(i)] = static_cast<uint8_t>(v >> (8 * i));
                    }
                }
            }
            if (m.empty()) break;
        }
        // Copia exacta para que un desbordamiento de lectura tenga más opciones de fallar.
        std::unique_ptr<uint8_t[]> exact(new uint8_t[m.size() ? m.size() : 1]);
        if (!m.empty()) std::memcpy(exact.get(), m.data(), m.size());
        std::string err;
        auto s = loadWavFromMemory(exact.get(), m.size(), "fuzz", err);
        if (s) {
            ++accepted;
            CHECK_EQ(s->data.size(), s->frames() * static_cast<size_t>(s->channels));
            for (float v : s->data)
                if (!std::isfinite(v)) { CHECK(false); break; }
        } else {
            CHECK(!err.empty());
        }
    }
    std::printf("  fuzz: %d de 200 mutaciones aun son WAV validos\n", accepted);
}

TEST(wav_float32_write_is_bit_exact_through_loadWav) {
    Sample s;
    s.name = "f32";
    s.sampleRate = 44100;
    s.channels = 2;
    std::mt19937 rng(7);
    for (int i = 0; i < 5000; ++i) {
        // incluye valores fuera de [-1, 1], denormales y extremos: el float32 no recorta
        float v = (static_cast<float>(rng() % 20001) - 10000.0f) / 7919.0f;
        if (i % 97 == 0) v = 1e-39f;
        if (i % 101 == 0) v = -3.5f;
        s.data.push_back(v);
    }
    const std::string dir = std::string(MK2_TEST_OUT_DIR) + "/test_kit";
    std::filesystem::create_directories(dir);
    const std::string path = dir + "/_float32.wav";
    CHECK(writeWavFloat32(path, s));
    std::string err;
    auto r = loadWav(path, err);
    CHECK(r != nullptr);
    if (!r) return;
    CHECK_EQ(r->channels, 2);
    CHECK_EQ(r->sampleRate, 44100);
    CHECK_EQ(r->data.size(), s.data.size());
    CHECK(std::memcmp(r->data.data(), s.data.data(), s.data.size() * sizeof(float)) == 0);  // bit a bit
    // mono y en memoria
    Sample m;
    m.sampleRate = 8000;
    m.channels = 1;
    m.data = {0.0f, 0.5f, -0.25f};
    const auto bytes = encodeWavFloat32(m);
    auto r2 = loadWavFromMemory(bytes.data(), bytes.size(), "m", err);
    CHECK(r2 != nullptr);
    if (r2) CHECK(r2->data == m.data && r2->channels == 1 && r2->sampleRate == 8000);
    CHECK(!writeWavFloat32(dir + "/no_existe_dir/x.wav", s));
}

TEST(wav_write_read_roundtrip) {
    Sample s;
    s.name = "rt";
    s.sampleRate = 48000;
    s.channels = 2;
    for (int i = 0; i < 100; ++i) {
        s.data.push_back(0.5f * std::sin(i * 0.2f));
        s.data.push_back(-0.25f);
    }
    const std::string dir = std::string(MK2_TEST_OUT_DIR) + "/test_kit";
    std::filesystem::create_directories(dir);
    const std::string path = dir + "/_roundtrip.wav";
    CHECK(writeWav16(path, s));
    std::string err;
    auto r = loadWav(path, err);
    CHECK(r != nullptr);
    if (!r) return;
    CHECK_EQ(r->channels, 2);
    CHECK_EQ(r->sampleRate, 48000);
    CHECK_EQ(r->frames(), static_cast<size_t>(100));
    CHECK(r->name == "_roundtrip");
    for (size_t i = 0; i < s.data.size(); ++i) CHECK_NEAR(r->data[i], s.data[i], 1e-4);
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

// ---------------------------------------------------------------------------
// SPSC
// ---------------------------------------------------------------------------
TEST(spsc_basic) {
    SpscQueue<int, 4> q;
    int v = -1;
    CHECK(!q.try_pop(v));  // vacía
    CHECK(q.try_push(1));
    CHECK(q.try_push(2));
    CHECK(q.try_push(3));
    CHECK(q.try_push(4));
    CHECK(!q.try_push(5));  // llena
    CHECK_EQ(q.size_approx(), static_cast<size_t>(4));
    for (int i = 1; i <= 4; ++i) {
        CHECK(q.try_pop(v));
        CHECK_EQ(v, i);
    }
    CHECK(!q.try_pop(v));
    // vuelta al principio del buffer circular
    for (int round = 0; round < 10; ++round) {
        CHECK(q.try_push(round));
        CHECK(q.try_pop(v));
        CHECK_EQ(v, round);
    }
}

TEST(spsc_two_threads_1e6) {
    constexpr int kN = 1000000;
    SpscQueue<int, 1024> q;
    std::atomic<bool> orderOk{true};
    std::atomic<int> received{0};
    std::thread cons([&] {
        int expect = 0, v = 0;
        while (expect < kN) {
            if (q.try_pop(v)) {
                if (v != expect) orderOk = false;
                ++expect;
            } else {
                std::this_thread::yield();
            }
        }
        received = expect;
    });
    for (int i = 0; i < kN;) {
        if (q.try_push(i)) ++i;
        else std::this_thread::yield();
    }
    cons.join();
    CHECK(orderOk.load());
    CHECK_EQ(received.load(), kN);
}

// ---------------------------------------------------------------------------
// Sampler
// ---------------------------------------------------------------------------
namespace {

constexpr int kSr = 48000;
constexpr int kBlock = 128;

std::shared_ptr<Sample> makeConst(size_t frames, float value, int ch = 1, int sr = kSr) {
    auto s = std::make_shared<Sample>();
    s->name = "const";
    s->sampleRate = sr;
    s->channels = ch;
    s->data.assign(frames * static_cast<size_t>(ch), value);
    return s;
}

struct Out {
    std::vector<float> l, r;
};

struct Rig {
    Sampler sm;
    Rig() { sm.prepare(kSr, kBlock); }
    // Renderiza `frames` frames en bloques de 128 (el último puede ser menor).
    Out run(int frames) {
        Out o;
        std::vector<float> buf(kBlock * 2);
        int left = frames;
        while (left > 0) {
            const int n = std::min(left, kBlock);
            sm.render(buf.data(), n);
            for (int i = 0; i < n; ++i) {
                o.l.push_back(buf[static_cast<size_t>(2 * i)]);
                o.r.push_back(buf[static_cast<size_t>(2 * i + 1)]);
            }
            left -= n;
        }
        return o;
    }
};

float maxAbs(const std::vector<float>& v, size_t from = 0, size_t to = SIZE_MAX) {
    float m = 0.0f;
    for (size_t i = from; i < v.size() && i < to; ++i) m = std::max(m, std::fabs(v[i]));
    return m;
}
size_t countSounding(const std::vector<float>& v) {
    size_t n = 0;
    for (float x : v)
        if (std::fabs(x) > 1e-4f) ++n;
    return n;
}
bool allFinite(const Out& o) {
    for (float x : o.l) if (!std::isfinite(x)) return false;
    for (float x : o.r) if (!std::isfinite(x)) return false;
    return true;
}

}  // namespace

TEST(sampler_impulse_position_and_pan_center) {
    Rig g;
    auto s = makeConst(100, 0.0f);
    s->data[10] = 1.0f;
    g.sm.setSample(0, s);
    g.sm.noteOn(0, 127);
    const Out o = g.run(256);
    const double c = std::cos(3.14159265358979323846 / 4.0);
    for (size_t i = 0; i < o.l.size(); ++i) {
        const double want = (i == 10) ? c : 0.0;
        CHECK_NEAR(o.l[i], want, 1e-5);
        CHECK_NEAR(o.r[i], want, 1e-5);
    }
    CHECK_EQ(g.sm.activeVoices(), 0);
}

TEST(sampler_tune_plus12_halves_duration) {
    for (int tune : {0, 12}) {
        Rig g;
        g.sm.setSample(0, makeConst(4800, 0.5f));
        PadParams p;
        p.tuneSemis = static_cast<float>(tune);
        g.sm.setPadParams(0, p);
        g.sm.noteOn(0, 127);
        const Out o = g.run(12000);
        const double n = static_cast<double>(countSounding(o.l));
        CHECK_NEAR(n, tune == 0 ? 4800.0 : 2400.0, 2.0);
    }
}

TEST(sampler_sample_rate_conversion) {
    // Sample de 24 kHz sobre motor de 48 kHz: dura el doble en frames del motor.
    Rig g;
    g.sm.setSample(0, makeConst(2400, 0.5f, 1, 24000));
    g.sm.noteOn(0, 127);
    CHECK_NEAR(countSounding(g.run(12000).l), 4800.0, 2.0);
}

TEST(sampler_oneshot_vs_noteon_release) {
    for (int mode = 0; mode < 2; ++mode) {
        Rig g;
        g.sm.setSample(0, makeConst(kSr, 0.5f));
        PadParams p;
        p.mode = mode == 0 ? PadParams::OneShot : PadParams::NoteOn;
        g.sm.setPadParams(0, p);
        g.sm.noteOn(0, 127);
        g.run(1024);
        g.sm.noteOff(0);
        const Out o = g.run(kSr / 10);  // 100 ms (> release de 30 ms)
        if (mode == 0) {
            CHECK(maxAbs(o.l, o.l.size() - 128) > 0.3f);  // OneShot sigue sonando
        } else {
            CHECK(maxAbs(o.l, 0, 128) > 0.2f);            // empieza el release
            CHECK(maxAbs(o.l, 1800) == 0.0f);             // 30 ms = 1440 frames: ya terminó
            CHECK_EQ(g.sm.activeVoices(), 0);
        }
    }
}

TEST(sampler_adsr_attack_and_decay) {
    Rig g;
    g.sm.setSample(0, makeConst(kSr, 0.8f));
    PadParams p;
    p.pan = -1.0f;  // L = 1.0 (ganancia unidad) para leer la envolvente directamente
    p.attackMs = 10.0f;
    p.decayMs = 10.0f;
    p.sustain = 0.5f;
    g.sm.setPadParams(0, p);
    g.sm.noteOn(0, 127);
    const Out o = g.run(2400);
    CHECK(o.l[0] < 0.01f);
    CHECK_NEAR(o.l[240], 0.4, 0.02);   // mitad del ataque lineal (10 ms = 480 frames)
    CHECK_NEAR(o.l[480], 0.8, 0.01);   // pico al terminar el ataque
    CHECK_NEAR(o.l[720], 0.6, 0.02);  // mitad del decay hacia sustain 0.5
    CHECK_NEAR(o.l[2000], 0.4f, 1e-3);
}

TEST(sampler_choke_between_slots_4_and_5) {
    Rig g;
    g.sm.setSample(4, makeConst(kSr, 0.5f));
    g.sm.setSample(5, makeConst(kSr, 0.0f));
    PadParams p;
    p.chokeGroup = 1;
    g.sm.setPadParams(4, p);
    g.sm.setPadParams(5, p);
    g.sm.noteOn(4, 127);
    Out pre = g.run(1280);
    CHECK(maxAbs(pre.l, 1000) > 0.3f);
    g.sm.noteOn(5, 127);
    const Out o = g.run(3 * kBlock);
    // El choke se aplica al inicio del bloque; fade de 3 ms = 144 frames; luego silencio.
    CHECK(o.l[0] > o.l[100] && o.l[100] > 0.0f);  // en fade descendente
    CHECK_EQ(maxAbs(o.l, 144 + kBlock), 0.0f);    // <= 3 ms + 1 bloque: ya mudo
    CHECK_EQ(maxAbs(o.l, 144), 0.0f);
    // Sin choke group el 4 seguiría sonando.
    Rig h;
    h.sm.setSample(4, makeConst(kSr, 0.5f));
    h.sm.setSample(5, makeConst(kSr, 0.0f));
    h.sm.noteOn(4, 127);
    h.run(1280);
    h.sm.noteOn(5, 127);
    CHECK(maxAbs(h.run(512).l, 300) > 0.3f);
}

TEST(sampler_mono_mode_cuts_previous_voice) {
    for (int poly = 0; poly < 2; ++poly) {
        Rig g;
        g.sm.setSample(12, makeConst(kSr, 0.5f));
        PadParams p;
        p.poly = poly == 1;
        g.sm.setPadParams(12, p);
        g.sm.noteOn(12, 127);
        g.run(512);
        g.sm.noteOn(12, 127);
        const Out o = g.run(1024);
        CHECK_EQ(g.sm.activeVoices(), poly == 1 ? 2 : 1);
        // mono: nivel de una sola voz (0.5 * 0.707); poly: suman dos
        CHECK_NEAR(o.l.back(), (poly == 1 ? 2.0 : 1.0) * 0.5 * std::cos(3.14159265358979323846 / 4.0), 1e-3);
    }
}

TEST(sampler_40_simultaneous_notes) {
    Rig g;
    for (int i = 0; i < 40; ++i) {
        g.sm.setSample(i, makeConst(kSr, 0.1f));
        g.sm.noteOn(i, 127);
    }
    const Out o = g.run(2048);
    CHECK(g.sm.activeVoices() <= kMaxVoices);
    CHECK_EQ(g.sm.activeVoices(), kMaxVoices);
    CHECK(allFinite(o));
    CHECK(maxAbs(o.l) <= 1.0f);  // el soft-clip mantiene el pico bajo 1
    // 32 voces * 0.1 * 0.707 = 2.26: debe haberse recortado suavemente
    CHECK(g.sm.clippedBlocks() > 0);
    CHECK(g.sm.peakL() > 0.9f && g.sm.peakL() <= 1.0f);
}

TEST(sampler_setSample_during_playback_and_gc) {
    Rig g;
    auto s1 = makeConst(kSr, 0.5f);
    std::weak_ptr<const Sample> weak = s1;
    g.sm.setSample(0, s1);
    s1.reset();
    g.sm.noteOn(0, 127);
    g.run(512);
    CHECK(!weak.expired());  // el slot lo posee

    auto s2 = makeConst(kSr, 0.25f);
    g.sm.setSample(0, s2);   // con la voz sonando
    const Out o = g.run(512);
    CHECK(allFinite(o));
    CHECK_EQ(g.sm.activeVoices(), 0);  // la voz con el sample viejo se detuvo
    CHECK(maxAbs(o.l, 144 + kBlock) == 0.0f);
    CHECK(!weak.expired());  // en la cola de basura: no se destruye en el hilo de audio
    g.sm.collectGarbage();
    CHECK(weak.expired());   // destruido por collectGarbage

    // El slot nuevo suena, y limpiar el slot (nullptr) tampoco rompe nada.
    g.sm.noteOn(0, 127);
    CHECK_NEAR(g.run(256).l.back(), 0.25 * std::cos(3.14159265358979323846 / 4.0), 1e-4);
    g.sm.setSample(0, nullptr);
    g.run(512);
    g.sm.collectGarbage();
    CHECK_EQ(g.sm.activeVoices(), 0);

    // Muchos reemplazos seguidos sin collectGarbage: nunca se pierde ni se bloquea nada.
    int accepted = 0;
    for (int i = 0; i < 3000; ++i) {
        if (g.sm.setSample(1, makeConst(64, 0.1f))) ++accepted;
        if (i % 500 == 0) g.run(128);
    }
    g.run(256);
    g.sm.collectGarbage();
    CHECK(accepted > 0);
}

TEST(sampler_pan_hard_left_and_right) {
    for (int side = 0; side < 2; ++side) {
        Rig g;
        g.sm.setSample(0, makeConst(kSr, 0.5f));
        PadParams p;
        p.pan = side == 0 ? -1.0f : 1.0f;
        g.sm.setPadParams(0, p);
        g.sm.noteOn(0, 127);
        const Out o = g.run(512);
        const auto& loud = side == 0 ? o.l : o.r;
        const auto& quiet = side == 0 ? o.r : o.l;
        CHECK_NEAR(loud.back(), 0.5, 1e-4);
        CHECK(maxAbs(quiet) < 1e-6f);
    }
}

TEST(sampler_stereo_sample_keeps_both_channels) {
    Rig g;
    auto s = std::make_shared<Sample>();
    s->channels = 2;
    s->sampleRate = kSr;
    for (int i = 0; i < 4800; ++i) {
        s->data.push_back(0.4f);
        s->data.push_back(-0.2f);
    }
    g.sm.setSample(0, s);
    g.sm.noteOn(0, 127);
    const Out o = g.run(256);
    CHECK_NEAR(o.l.back(), 0.4, 1e-4);
    CHECK_NEAR(o.r.back(), -0.2, 1e-4);
}

TEST(sampler_velocity_sensitivity) {
    float peak[2] = {0, 0};
    for (int k = 0; k < 2; ++k) {
        Rig g;
        g.sm.setSample(0, makeConst(kSr, 0.5f));
        PadParams p;
        p.velSens = 1.0f;
        g.sm.setPadParams(0, p);
        g.sm.noteOn(0, k == 0 ? 127 : 1);
        peak[k] = maxAbs(g.run(512).l);
    }
    CHECK(peak[0] > 0.3f);
    CHECK(peak[1] > 0.0f);
    CHECK(peak[1] < 0.05f * peak[0]);
    // velSens 0: la velocity no cambia el volumen
    Rig g;
    g.sm.setSample(0, makeConst(kSr, 0.5f));
    PadParams p;
    p.velSens = 0.0f;
    g.sm.setPadParams(0, p);
    g.sm.noteOn(0, 1);
    CHECK_NEAR(maxAbs(g.run(512).l), peak[0], 1e-4);
}

TEST(sampler_master_gain) {
    Rig g;
    g.sm.setSample(0, makeConst(kSr, 0.5f));
    g.sm.setMasterGainDb(-6.0206f);
    g.sm.noteOn(0, 127);
    g.run(1024);
    CHECK_NEAR(g.run(256).l.back(), 0.5 * 0.70710678 * 0.5, 1e-3);
}

TEST(sampler_render_does_not_allocate) {
    Rig g;
    for (int i = 0; i < 8; ++i) g.sm.setSample(i, makeConst(kSr, 0.1f));
    std::vector<float> buf(kBlock * 2);
    g.sm.render(buf.data(), kBlock);  // calentamiento
    // Cola de comandos variada, encolada fuera del conteo.
    PadParams p;
    p.attackMs = 5.0f;
    p.chokeGroup = 2;
    for (int i = 0; i < 8; ++i) g.sm.setPadParams(i, p);
    for (int i = 0; i < 8; ++i) g.sm.noteOn(i, static_cast<uint8_t>(60 + i));
    g.sm.setMasterGainDb(-3.0f);
    g.sm.setSample(2, makeConst(kSr, 0.2f));  // reemplazo con voz sonando (retired + basura)
    g.sm.noteOff(1);
    for (int i = 0; i < 40; ++i) g.sm.noteOn(i % 8, 100);  // robo de voces y choke
    g.sm.allNotesOff();
    g.sm.noteOn(3, 100);

    g_allocCount = 0;
    g_freeCount = 0;
    g_countAllocs = true;
    for (int b = 0; b < 40; ++b) g.sm.render(buf.data(), kBlock);
    g_countAllocs = false;
    CHECK_EQ(g_allocCount.load(), 0L);
    CHECK_EQ(g_freeCount.load(), 0L);
    g.sm.collectGarbage();
}

// ---------------------------------------------------------------------------
// Filtro por pad (SVF TPT), modificadores por golpe y pitch bend
// ---------------------------------------------------------------------------
namespace {

std::shared_ptr<Sample> makeNoise(size_t frames, float amp, uint32_t seed = 12345, int ch = 1) {
    auto s = std::make_shared<Sample>();
    s->name = "noise";
    s->sampleRate = kSr;
    s->channels = ch;
    s->data.resize(frames * static_cast<size_t>(ch));
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> d(-1.0f, 1.0f);
    for (auto& v : s->data) v = amp * d(rng);
    return s;
}

std::shared_ptr<Sample> makeSine(size_t frames, double hz, float amp) {
    auto s = std::make_shared<Sample>();
    s->name = "sine";
    s->sampleRate = kSr;
    s->channels = 1;
    s->data.resize(frames);
    for (size_t i = 0; i < frames; ++i)
        s->data[i] = amp * static_cast<float>(std::sin(2.0 * 3.14159265358979323846 * hz * static_cast<double>(i) / kSr));
    return s;
}

void fft(std::vector<std::complex<double>>& a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const double ang = -2.0 * 3.14159265358979323846 / static_cast<double>(len);
        const std::complex<double> wl(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<double> w(1.0, 0.0);
            for (size_t k = 0; k < len / 2; ++k) {
                const auto u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= wl;
            }
        }
    }
}

// Potencia media (lineal) en la banda [f0, f1] Hz de x[from .. from+n) con ventana de Hann.
double bandPower(const std::vector<float>& x, size_t from, size_t n, double f0, double f1) {
    std::vector<std::complex<double>> a(n);
    for (size_t i = 0; i < n; ++i) {
        const double w = 0.5 - 0.5 * std::cos(2.0 * 3.14159265358979323846 * static_cast<double>(i) / static_cast<double>(n));
        a[i] = static_cast<double>(x[from + i]) * w;
    }
    fft(a);
    double sum = 0.0;
    size_t cnt = 0;
    for (size_t k = 1; k < n / 2; ++k) {
        const double f = static_cast<double>(k) * kSr / static_cast<double>(n);
        if (f >= f0 && f <= f1) {
            sum += std::norm(a[k]);
            ++cnt;
        }
    }
    return cnt ? sum / static_cast<double>(cnt) : 0.0;
}

double dbRatio(double p, double ref) { return 10.0 * std::log10((p + 1e-30) / (ref + 1e-30)); }

float maxDiff(const std::vector<float>& v, size_t from, size_t to) {
    float m = 0.0f;
    for (size_t i = from + 1; i < to && i < v.size(); ++i) m = std::max(m, std::fabs(v[i] - v[i - 1]));
    return m;
}

constexpr size_t kFftN = 16384;

// Renderiza `frames` de un pad con ruido blanco y los parametros dados.
Out renderNoisePad(const PadParams& p, int frames, uint8_t vel = 127) {
    Rig g;
    g.sm.setSample(0, makeNoise(static_cast<size_t>(frames) + 1000, 0.3f));
    g.sm.setPadParams(0, p);
    g.sm.noteOn(0, vel);
    return g.run(frames);
}

}  // namespace

TEST(svf_basic_response_lp_hp_bp) {
    PadParams off;
    const Out ref = renderNoisePad(off, 48000);
    const size_t from = 4000;
    const double refHi = bandPower(ref.l, from, kFftN, 2000.0, 20000.0);
    const double refLo = bandPower(ref.l, from, kFftN, 20.0, 1000.0);

    PadParams lp;
    lp.filterType = FilterType::LP;
    lp.cutoffHz = 500.0f;
    const Out o1 = renderNoisePad(lp, 48000);
    CHECK(allFinite(o1));
    const double lpHi = bandPower(o1.l, from, kFftN, 2000.0, 20000.0);
    std::printf("  LP 500 Hz: atenuacion por encima de 2 kHz = %.1f dB\n", -dbRatio(lpHi, refHi));
    CHECK(dbRatio(lpHi, refHi) < -12.0);
    // En la banda de paso casi no cambia
    CHECK(dbRatio(bandPower(o1.l, from, kFftN, 50.0, 200.0), bandPower(ref.l, from, kFftN, 50.0, 200.0)) > -3.0);

    PadParams hp;
    hp.filterType = FilterType::HP;
    hp.cutoffHz = 4000.0f;
    const Out o2 = renderNoisePad(hp, 48000);
    CHECK(allFinite(o2));
    const double hpLo = bandPower(o2.l, from, kFftN, 20.0, 1000.0);
    std::printf("  HP 4 kHz: atenuacion por debajo de 1 kHz = %.1f dB\n", -dbRatio(hpLo, refLo));
    CHECK(dbRatio(hpLo, refLo) < -12.0);
    CHECK(dbRatio(bandPower(o2.l, from, kFftN, 10000.0, 20000.0), bandPower(ref.l, from, kFftN, 10000.0, 20000.0)) > -3.0);

    PadParams bp;
    bp.filterType = FilterType::BP;
    bp.cutoffHz = 2000.0f;
    bp.reso = 0.6f;
    const Out o3 = renderNoisePad(bp, 48000);
    CHECK(allFinite(o3));
    const double bpMid = bandPower(o3.l, from, kFftN, 1700.0, 2300.0);
    CHECK(dbRatio(bandPower(o3.l, from, kFftN, 20.0, 250.0), bpMid) < -12.0);
    CHECK(dbRatio(bandPower(o3.l, from, kFftN, 12000.0, 20000.0), bpMid) < -12.0);
}

TEST(svf_stable_with_max_reso_and_10s_of_noise) {
    // Directamente sobre el filtro: 10 s de ruido de amplitud completa, todos los modos y varios cortes.
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> d(-1.0f, 1.0f);
    for (FilterType t : {FilterType::LP, FilterType::HP, FilterType::BP})
        for (float hz : {20.0f, 100.0f, 1000.0f, 8000.0f, 20000.0f}) {
            const SvfCoef c = svfCoef(hz, resoToQ(1.0f), kSr);
            SvfState st;
            float peak = 0.0f;
            bool finite = true;
            for (int i = 0; i < 10 * kSr; ++i) {
                const float y = svfTick(st, c, t, d(rng));
                if (!std::isfinite(y)) finite = false;
                peak = std::max(peak, std::fabs(y));
            }
            CHECK(finite);
            CHECK(peak < 40.0f);  // Q = 12 sobre ruido: lejos de explotar
            // Tras cortar la entrada, la oscilacion se extingue
            float last = 0.0f;
            for (int i = 0; i < 2 * kSr; ++i) last = svfTick(st, c, t, 0.0f);
            CHECK(std::fabs(last) < 1e-4f);
        }
    // Coeficientes extremos (corte fuera de rango, NaN) siguen siendo seguros
    for (float hz : {-5.0f, 0.0f, 1e9f, std::nanf("")}) {
        const SvfCoef c = svfCoef(hz, resoToQ(1.0f), kSr);
        CHECK(std::isfinite(c.a1) && std::isfinite(c.a2) && std::isfinite(c.a3) && std::isfinite(c.k));
    }
    CHECK_NEAR(resoToQ(0.0f), 0.5, 1e-6);
    CHECK_NEAR(resoToQ(1.0f), 12.0, 1e-4);
    CHECK_NEAR(resoToQ(-1.0f), 0.5, 1e-6);
    CHECK_NEAR(resoToQ(5.0f), 12.0, 1e-4);

    // Y a traves del Sampler: 10 s de ruido con reso maxima en los 3 modos y cortes distintos
    Rig g;
    auto smp = std::make_shared<Sample>();
    smp->name = "noise10";
    smp->sampleRate = kSr;
    smp->channels = 2;
    smp->data.resize(static_cast<size_t>(11 * kSr) * 2, 0.0f);  // 10 s de ruido + 1 s de silencio
    for (size_t i = 0; i < static_cast<size_t>(10 * kSr) * 2; ++i) smp->data[i] = d(rng);
    int pad = 0;
    for (FilterType t : {FilterType::LP, FilterType::HP, FilterType::BP})
        for (float hz : {120.0f, 3000.0f}) {
            g.sm.setSample(pad, smp);
            PadParams p;
            p.filterType = t;
            p.cutoffHz = hz;
            p.reso = 1.0f;
            p.filterEnvAmt = 3.0f;
            g.sm.setPadParams(pad, p);
            g.sm.noteOn(pad, 127);
            ++pad;
        }
    const Out o = g.run(10 * kSr);
    CHECK(allFinite(o));
    const Out tail = g.run(kSr);  // el silencio final: el filtro ya se ha extinguido
    CHECK(allFinite(tail));
    CHECK(maxAbs(tail.l, kSr / 2) < 1e-3f);
    CHECK(maxAbs(tail.r, kSr / 2) < 1e-3f);
}

TEST(svf_live_cutoff_sweep_has_no_large_discontinuities) {
    const size_t frames = 3 * kSr;
    auto sine = makeSine(frames + 1000, 1000.0, 0.5f);
    // Referencia sin filtro
    Out ref;
    {
        Rig g;
        g.sm.setSample(0, sine);
        g.sm.noteOn(0, 127);
        ref = g.run(static_cast<int>(frames));
    }
    const float d0 = maxDiff(ref.l, 1000, frames);
    for (FilterType t : {FilterType::LP, FilterType::HP}) {
        Rig g;
        g.sm.setSample(0, sine);
        PadParams p;
        p.filterType = t;
        p.cutoffHz = 8000.0f;
        g.sm.setPadParams(0, p);
        g.sm.noteOn(0, 127);
        g.run(kBlock);
        Out out;
        // Barrido en vivo (un setPadParams por bloque de 128): 8 kHz -> 150 Hz -> 8 kHz en 2 s
        const int blocks = static_cast<int>(frames) / kBlock - 1;
        for (int b = 0; b < blocks; ++b) {
            const double ph = std::fabs(2.0 * static_cast<double>(b) / (blocks - 1) - 1.0);  // 1 -> 0 -> 1
            p.cutoffHz = static_cast<float>(150.0 * std::pow(8000.0 / 150.0, ph));
            g.sm.setPadParams(0, p);
            const Out o = g.run(kBlock);
            out.l.insert(out.l.end(), o.l.begin(), o.l.end());
        }
        CHECK(allFinite(Out{out.l, out.l}));
        const float d1 = maxDiff(out.l, 0, out.l.size());
        std::printf("  barrido %s: max |dx| = %.4f (sin filtro %.4f)\n", t == FilterType::LP ? "LP" : "HP", d1, d0);
        CHECK(d1 <= 1.5f * d0);
    }
}

TEST(svf_cutoff_change_reaches_voices_already_sounding) {
    for (int mode = 0; mode < 2; ++mode) {  // 0: LP con corte alto -> bajo; 1: filtro OFF -> LP
        Rig g;
        g.sm.setSample(0, makeNoise(3 * kSr, 0.3f));
        PadParams p;
        if (mode == 0) {
            p.filterType = FilterType::LP;
            p.cutoffHz = 20000.0f;
        }
        g.sm.setPadParams(0, p);
        g.sm.noteOn(0, 127);
        const Out before = g.run(12000);
        p.filterType = FilterType::LP;
        p.cutoffHz = 300.0f;
        g.sm.setPadParams(0, p);  // la voz ya suena
        g.run(2400);              // deja pasar el suavizado
        const Out after = g.run(20000);
        const double hiBefore = bandPower(before.l, 4000, 4096, 2000.0, 20000.0);
        const double hiAfter = bandPower(after.l, 2000, 4096, 2000.0, 20000.0);
        std::printf("  corte en vivo (modo %d): %.1f dB por encima de 2 kHz\n", mode, dbRatio(hiAfter, hiBefore));
        CHECK(dbRatio(hiAfter, hiBefore) < -20.0);
        CHECK_EQ(g.sm.activeVoices(), 1);
    }
}

TEST(svf_filter_envelope_opens_then_closes) {
    PadParams p;
    p.filterType = FilterType::LP;
    p.cutoffHz = 200.0f;
    p.filterEnvAmt = 4.0f;  // pico a 3200 Hz
    p.filterEnvDecayMs = 150.0f;
    const Out o = renderNoisePad(p, kSr);
    const double early = bandPower(o.l, 100, 1024, 1500.0, 6000.0);        // ~2-23 ms: abierto
    const double late = bandPower(o.l, 24000, 1024, 1500.0, 6000.0);       // 0,5 s: de vuelta a 200 Hz
    std::printf("  envolvente del filtro: %.1f dB entre el pico y el reposo\n", dbRatio(early, late));
    CHECK(dbRatio(early, late) > 20.0);
    PadParams neg = p;
    neg.cutoffHz = 3000.0f;
    neg.filterEnvAmt = -4.0f;  // cierra en el ataque y reabre
    const Out n = renderNoisePad(neg, kSr);
    CHECK(dbRatio(bandPower(n.l, 100, 1024, 1500.0, 6000.0), bandPower(n.l, 24000, 1024, 1500.0, 6000.0)) < -10.0);
}

TEST(sampler_hit_mods_tune_length_cutoff) {
    // tune +12 halves duration
    {
        Rig g;
        g.sm.setSample(0, makeConst(4800, 0.5f));
        HitMods m;
        m.tune = 12;
        g.sm.noteOn(0, 127, m);
        const Out o = g.run(6000);
        CHECK_NEAR(static_cast<double>(countSounding(o.l)), 2400.0, 4.0);
    }
    {
        Rig g;
        g.sm.setSample(0, makeConst(4800, 0.5f));
        HitMods m;
        m.tune = -12;
        g.sm.noteOn(0, 127, m);
        const Out o = g.run(12000);
        CHECK_NEAR(static_cast<double>(countSounding(o.l)), 9600.0, 6.0);
    }
    // El mod se suma al tune del pad
    {
        Rig g;
        g.sm.setSample(0, makeConst(4800, 0.5f));
        PadParams p;
        p.tuneSemis = 7.0f;
        g.sm.setPadParams(0, p);
        HitMods m;
        m.tune = 5;
        g.sm.noteOn(0, 127, m);
        CHECK_NEAR(static_cast<double>(countSounding(g.run(6000).l)), 2400.0, 4.0);
    }
    // length: fraccion de la duracion + release de 10 ms
    for (int len : {64, 128, 200}) {
        Rig g;
        g.sm.setSample(0, makeConst(9600, 0.5f));
        HitMods m;
        m.length = static_cast<uint8_t>(len);
        g.sm.noteOn(0, 127, m);
        const Out o = g.run(12000);
        const double want = 9600.0 * len / 255.0 + 480.0;
        CHECK_NEAR(static_cast<double>(countSounding(o.l)), want, 30.0);
        CHECK(maxAbs(o.l, static_cast<size_t>(want) + 40) < 1e-4f);  // y despues, silencio
        // el release es una rampa (sin corte en seco): la ultima muestra audible es pequena
        float lastAudible = 0.0f;
        for (size_t i = 0; i < o.l.size(); ++i)
            if (std::fabs(o.l[i]) > 1e-4f) lastAudible = std::fabs(o.l[i]);
        CHECK(lastAudible < 0.02f);
    }
    {  // length 0 = completo, 255 = completo
        for (int len : {0, 255}) {
            Rig g;
            g.sm.setSample(0, makeConst(4800, 0.5f));
            HitMods m;
            m.length = static_cast<uint8_t>(len);
            g.sm.noteOn(0, 127, m);
            CHECK_NEAR(static_cast<double>(countSounding(g.run(6000).l)), 4800.0, 4.0);
        }
    }
    // cutoff: absoluto (40 Hz..18 kHz), aunque el filtro del pad este en OFF
    {
        CHECK_EQ(cutoffToByte(40.0f), 1);
        CHECK_EQ(cutoffToByte(18000.0f), 255);
        CHECK_NEAR(cutoffFromByte(1), 40.0, 1e-3);
        CHECK_NEAR(cutoffFromByte(255), 18000.0, 1.0);
        CHECK_EQ(cutoffFromByte(0), 0.0f);
        for (int b : {1, 50, 128, 200, 255}) CHECK_EQ(cutoffToByte(cutoffFromByte(static_cast<uint8_t>(b))), b);
        Out plain, low, high;
        for (int k = 0; k < 3; ++k) {
            Rig g;
            g.sm.setSample(0, makeNoise(kSr, 0.3f));
            HitMods m;
            if (k == 1) m.cutoff = cutoffToByte(300.0f);
            if (k == 2) m.cutoff = cutoffToByte(16000.0f);
            g.sm.noteOn(0, 127, m);
            (k == 0 ? plain : k == 1 ? low : high) = g.run(24000);
        }
        const double ref = bandPower(plain.l, 4000, 4096, 2000.0, 20000.0);
        CHECK(dbRatio(bandPower(low.l, 4000, 4096, 2000.0, 20000.0), ref) < -20.0);  // LP a 300 Hz
        CHECK(dbRatio(bandPower(high.l, 4000, 4096, 1000.0, 8000.0), bandPower(plain.l, 4000, 4096, 1000.0, 8000.0)) > -3.0);
    }
}

TEST(sampler_slot_pitch_bend_affects_active_and_new_voices_smoothly) {
    auto crossings = [](const std::vector<float>& v, size_t a, size_t b) {
        int n = 0;
        for (size_t i = a + 1; i < b; ++i)
            if ((v[i - 1] < 0.0f) != (v[i] < 0.0f)) ++n;
        return n;
    };
    {
        Rig g;
        g.sm.setSample(0, makeSine(4 * kSr, 1000.0, 0.5f));
        g.sm.noteOn(0, 127);
        const Out a = g.run(9600);  // 0,2 s a 1 kHz
        CHECK_NEAR(crossings(a.l, 0, a.l.size()), 400, 4);
        g.sm.setSlotPitchBend(0, 12.0f);  // la voz ya suena: sube una octava
        const Out b = g.run(480);         // 10 ms: aun en transicion (no salta de golpe)
        const int cb = crossings(b.l, 0, b.l.size());
        CHECK(cb > 22 && cb < 38);          // entre 1 kHz (20 cruces) y 2 kHz (40) en 10 ms: en transicion
        g.run(9600);                       // se estabiliza
        const Out c = g.run(9600);
        CHECK_NEAR(crossings(c.l, 0, c.l.size()), 800, 8);
        g.sm.setSlotPitchBend(0, 0.0f);    // al soltar vuelve a 0
        g.run(9600);
        const Out d = g.run(9600);
        CHECK_NEAR(crossings(d.l, 0, d.l.size()), 400, 6);
        g.sm.setSlotPitchBend(99, 5.0f);   // otro slot: no afecta
        const Out e = g.run(9600);
        CHECK_NEAR(crossings(e.l, 0, e.l.size()), 400, 6);
    }
    {  // una voz nueva mientras el bend sigue activo
        Rig g;
        g.sm.setSample(1, makeSine(4 * kSr, 1000.0, 0.5f));
        g.sm.setSlotPitchBend(1, -12.0f);
        g.run(256);
        g.sm.noteOn(1, 127);
        const Out a = g.run(9600);
        CHECK_NEAR(crossings(a.l, 0, a.l.size()), 200, 4);  // media octava abajo desde el primer instante
    }
    CHECK(!Sampler().setSlotPitchBend(-1, 1.0f));
    CHECK(!Sampler().setSlotPitchBend(kSlots, 1.0f));
}

TEST(sampler_hit_tune_plus_minus_48_and_extreme_read_step_are_stable) {
    // +48 st = x16 (2^4): 4800 frames duran 300; -48 st = /16: duran 76800
    {
        Rig g;
        g.sm.setSample(0, makeConst(4800, 0.5f));
        HitMods m;
        m.tune = 48;
        g.sm.noteOn(0, 127, m);
        CHECK_NEAR(static_cast<double>(countSounding(g.run(6000).l)), 300.0, 4.0);
    }
    {
        Rig g;
        g.sm.setSample(0, makeConst(4800, 0.5f));
        HitMods m;
        m.tune = -48;
        g.sm.noteOn(0, 127, m);
        CHECK_NEAR(static_cast<double>(countSounding(g.run(80000).l)), 76800.0, 40.0);
    }
    // Mas alla de +-48 se recorta
    {
        Rig g;
        g.sm.setSample(0, makeConst(4800, 0.5f));
        HitMods m;
        m.tune = 100;
        g.sm.noteOn(0, 127, m);
        CHECK_NEAR(static_cast<double>(countSounding(g.run(6000).l)), 300.0, 4.0);
    }
    // Caso extremo: tune del pad +24, golpe +48 y bend +24 = 2^8 muestras por frame de salida, estereo y
    // con filtro. Debe seguir finito, acotado, sin lecturas fuera del sample y sin reservas.
    Rig g;
    g.sm.setSample(0, makeNoise(kSr, 0.9f, 7, 2));
    g.sm.setSample(1, makeNoise(kSr / 100, 0.9f, 9, 1));  // sample muy corto: el paso salta mas que su longitud
    PadParams p;
    p.tuneSemis = 24.0f;
    p.filterType = FilterType::LP;
    p.cutoffHz = 3000.0f;
    g.sm.setPadParams(0, p);
    g.sm.setSlotPitchBend(0, 24.0f);
    std::vector<float> buf(kBlock * 2);
    g.sm.render(buf.data(), kBlock);
    HitMods m;
    m.tune = 48;
    g_allocCount = 0;
    g_freeCount = 0;
    g_countAllocs = true;
    bool finite = true;
    float peak = 0.0f;
    for (int b = 0; b < 60; ++b) {
        g.sm.noteOn(b % 2, 127, m);
        g.sm.render(buf.data(), kBlock);
        for (float x : buf) {
            if (!std::isfinite(x)) finite = false;
            peak = std::max(peak, std::fabs(x));
        }
    }
    g_countAllocs = false;
    CHECK(finite);
    CHECK(peak <= 1.0f);
    CHECK_EQ(g_allocCount.load(), 0L);
    CHECK_EQ(g_freeCount.load(), 0L);
    g.sm.collectGarbage();
}

TEST(sampler_filter_mods_and_bend_do_not_allocate) {
    Rig g;
    for (int i = 0; i < 8; ++i) g.sm.setSample(i, makeNoise(kSr, 0.1f, static_cast<uint32_t>(i + 1), 1 + i % 2));
    std::vector<float> buf(kBlock * 2);
    g.sm.render(buf.data(), kBlock);
    PadParams p;
    p.filterType = FilterType::BP;
    p.cutoffHz = 700.0f;
    p.reso = 0.9f;
    p.filterEnvAmt = 2.5f;
    for (int i = 0; i < 8; ++i) {
        p.filterType = static_cast<FilterType>(1 + i % 3);
        g.sm.setPadParams(i, p);
    }
    HitMods m;
    m.tune = 5;
    m.cutoff = 100;
    m.length = 120;
    for (int i = 0; i < 40; ++i) g.sm.noteOn(i % 8, 100, i % 2 ? m : HitMods());
    g.sm.setSlotPitchBend(2, 3.0f);
    g.sm.setSlotPitchBend(3, -7.0f);
    g.sm.render(buf.data(), kBlock);
    g_allocCount = 0;
    g_freeCount = 0;
    g_countAllocs = true;
    for (int b = 0; b < 40; ++b) {
        p.cutoffHz = 200.0f + 100.0f * static_cast<float>(b);
        g.sm.setPadParams(b % 8, p);
        g.sm.setSlotPitchBend(b % 8, static_cast<float>(b % 5) - 2.0f);
        g.sm.noteOn(b % 8, 90, m);
        g.sm.render(buf.data(), kBlock);
    }
    g_countAllocs = false;
    CHECK_EQ(g_allocCount.load(), 0L);
    CHECK_EQ(g_freeCount.load(), 0L);
    g.sm.collectGarbage();
}

// ---------------------------------------------------------------------------
// Kit de prueba y cargador de carpetas
// ---------------------------------------------------------------------------
TEST(test_kit_samples_valid_and_written) {
    const int sr = 48000;
    const auto kit = makeTestKit(sr);
    const std::string dir = std::string(MK2_TEST_OUT_DIR) + "/test_kit";
    std::filesystem::create_directories(dir);
    for (size_t i = 0; i < kit.size(); ++i) {
        CHECK(kit[i] != nullptr);
        if (!kit[i]) continue;
        const Sample& s = *kit[i];
        CHECK(!s.name.empty());
        CHECK_EQ(s.sampleRate, sr);
        CHECK(s.frames() >= static_cast<size_t>(0.1 * sr) - 1);
        CHECK(s.frames() <= static_cast<size_t>(1.0 * sr));
        float pk = 0.0f;
        bool finite = true;
        for (float v : s.data) {
            if (!std::isfinite(v)) finite = false;
            pk = std::max(pk, std::fabs(v));
        }
        CHECK(finite);
        CHECK(pk <= 1.0f);
        CHECK_NEAR(pk, std::pow(10.0, -1.0 / 20.0), 1e-3);
        char nn[8];
        std::snprintf(nn, sizeof(nn), "%02d_", static_cast<int>(i));
        CHECK(writeWav16(dir + "/" + nn + s.name + ".wav", s));
    }
}

TEST(kit_loader_folder) {
    namespace fs = std::filesystem;
    std::string err;
    const std::string dir = std::string(MK2_TEST_OUT_DIR) + "/test_kit";
    KitLoadResult r = loadKitFolder(dir, err);
    CHECK(err.empty());
    CHECK(r.errors.empty());
    CHECK(r.samples[0] && r.samples[15]);
    CHECK(r.names[0] == "00_kick");
    CHECK(r.names[15] == "15_bass_G2");

    loadKitFolder(dir + "/no_existe", err);
    CHECK(!err.empty());

    // Un .wav corrupto produce un error por archivo y no impide cargar los demás.
    const std::string bad = std::string(MK2_TEST_OUT_DIR) + "/kit_bad";
    fs::create_directories(bad);
    {
        std::ofstream f(bad + "/00_bad.wav", std::ios::binary);
        f << "esto no es un wav";
    }
    fs::copy_file(dir + "/00_kick.wav", bad + "/01_ok.wav", fs::copy_options::overwrite_existing);
    KitLoadResult r2 = loadKitFolder(bad, err);
    CHECK_EQ(r2.errors.size(), static_cast<size_t>(1));
    CHECK(r2.samples[0] == nullptr);
    CHECK(r2.samples[1] != nullptr);
    std::error_code ec;
    fs::remove_all(bad, ec);
}

// ---------------------------------------------------------------------------
// Rendimiento
// ---------------------------------------------------------------------------
TEST(perf_32_voices_10s) {
    Rig g;
    // Sample estéreo de 14 s a 44,1 kHz: remuestreo real con Hermite en las 32 voces.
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
    for (int i = 0; i < kMaxVoices; ++i) {
        g.sm.setSample(i, cs);
        PadParams p;
        p.tuneSemis = 0.07f * static_cast<float>(i);  // hasta ~2,2 semitonos
        p.attackMs = 2.0f;
        g.sm.setPadParams(i, p);
        g.sm.noteOn(i, 100);
    }
    std::vector<float> buf(kBlock * 2);
    g.sm.render(buf.data(), kBlock);  // aplica los comandos fuera de la medición
    const int blocks = (10 * kSr) / kBlock;
    const auto t0 = std::chrono::steady_clock::now();
    double sink = 0.0;
    for (int b = 0; b < blocks; ++b) {
        g.sm.render(buf.data(), kBlock);
        sink += buf[0];
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double secs = std::chrono::duration<double>(t1 - t0).count();
    const double audioSecs = static_cast<double>(blocks) * kBlock / kSr;
    std::printf("  rendimiento: 32 voces, %.2f s de audio en %.1f ms = %.2f%% de tiempo real (sink %g)\n",
                audioSecs, secs * 1000.0, 100.0 * secs / audioSecs, sink);
    CHECK_EQ(g.sm.activeVoices(), kMaxVoices);
    CHECK(secs < audioSecs);  // al menos tiempo real
}

TEST(perf_32_voices_with_filter_10s) {
    Rig g;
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
    for (int i = 0; i < kMaxVoices; ++i) {
        g.sm.setSample(i, cs);
        PadParams p;
        p.tuneSemis = 0.07f * static_cast<float>(i);
        p.attackMs = 2.0f;
        p.filterType = static_cast<FilterType>(1 + i % 3);  // LP / HP / BP
        p.cutoffHz = 400.0f + 150.0f * static_cast<float>(i);
        p.reso = 0.7f;
        p.filterEnvAmt = 1.5f;
        p.filterEnvDecayMs = 300.0f;
        g.sm.setPadParams(i, p);
        g.sm.noteOn(i, 100);
    }
    std::vector<float> buf(kBlock * 2);
    g.sm.render(buf.data(), kBlock);
    const int blocks = (10 * kSr) / kBlock;
    const auto t0 = std::chrono::steady_clock::now();
    double sink = 0.0;
    for (int b = 0; b < blocks; ++b) {
        g.sm.render(buf.data(), kBlock);
        sink += buf[0];
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double secs = std::chrono::duration<double>(t1 - t0).count();
    const double audioSecs = static_cast<double>(blocks) * kBlock / kSr;
    std::printf("  rendimiento CON FILTRO: 32 voces, %.2f s de audio en %.1f ms = %.2f%% de tiempo real (sink %g)\n",
                audioSecs, secs * 1000.0, 100.0 * secs / audioSecs, sink);
    CHECK_EQ(g.sm.activeVoices(), kMaxVoices);
    CHECK(secs < 0.10 * audioSecs);  // por debajo del 10 % de tiempo real
}

// ---------------------------------------------------------------------------
// Maquinas de muestreo (machine.hpp): aliasing, bits, interpolacion, AA, filtro de salida, drive, override
// por pad, cero reservas y rendimiento.
// ---------------------------------------------------------------------------
namespace {

MachineParams customMach(float rate, int bits, MachineInterp ip, bool aa, float outlp, float drive, bool dither = false) {
    MachineParams m;
    m.preset = kMachineCustom;
    m.rate = rate;
    m.bits = bits;
    m.interp = ip;
    m.aa = aa;
    m.outLpHz = outlp;
    m.drive = drive;
    m.dither = dither;
    return m;
}

std::shared_ptr<Sample> makeSineSr(size_t frames, double hz, float amp, int sr, int ch = 1) {
    auto s = std::make_shared<Sample>();
    s->name = "sine";
    s->sampleRate = sr;
    s->channels = ch;
    s->data.resize(frames * static_cast<size_t>(ch));
    for (size_t i = 0; i < frames; ++i) {
        const float v = amp * static_cast<float>(std::sin(2.0 * 3.14159265358979323846 * hz * static_cast<double>(i) / sr));
        for (int c = 0; c < ch; ++c) s->data[i * static_cast<size_t>(ch) + static_cast<size_t>(c)] = v;
    }
    return s;
}

// Renderiza un pad (slot 0) con el motor a `sr`; `gm` = maquina global (nullptr = sin tocar), `padMachine` = PadParams::machine.
std::vector<float> renderMach(int sr, std::shared_ptr<const Sample> smp, const MachineParams* gm, int padMachine, int frames,
                              float tune = 0.0f, uint8_t vel = 127, FilterType ft = FilterType::Off) {
    Sampler sm;
    sm.prepare(sr, kBlock);
    sm.setSample(0, std::move(smp));
    PadParams p;
    p.machine = padMachine;
    p.tuneSemis = tune;
    p.filterType = ft;
    p.cutoffHz = 9000.0f;
    sm.setPadParams(0, p);
    if (gm) sm.setMachine(*gm);
    sm.noteOn(0, vel);
    std::vector<float> out, buf(kBlock * 2);
    int left = frames;
    while (left > 0) {
        const int n = std::min(left, kBlock);
        sm.render(buf.data(), n);
        for (int i = 0; i < n; ++i) out.push_back(buf[static_cast<size_t>(2 * i)]);
        left -= n;
    }
    sm.collectGarbage();
    return out;
}

double bandPowerSr(const std::vector<float>& x, size_t from, size_t n, double f0, double f1, int sr) {
    std::vector<std::complex<double>> a(n);
    for (size_t i = 0; i < n; ++i) {
        const double w = 0.5 - 0.5 * std::cos(2.0 * 3.14159265358979323846 * static_cast<double>(i) / static_cast<double>(n));
        a[i] = static_cast<double>(x[from + i]) * w;
    }
    fft(a);
    double sum = 0.0;
    size_t cnt = 0;
    for (size_t k = 1; k < n / 2; ++k) {
        const double f = static_cast<double>(k) * sr / static_cast<double>(n);
        if (f >= f0 && f <= f1) {
            sum += std::norm(a[k]);
            ++cnt;
        }
    }
    return cnt ? sum / static_cast<double>(cnt) : 0.0;
}

bool sameBits(const std::vector<float>& a, const std::vector<float>& b) {
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
}

}  // namespace

TEST(machine_presets_table_and_clamp) {
    CHECK(std::string(machinePreset(0).id) == "clean");
    CHECK(std::string(machinePreset(1).name) == "12/26");
    CHECK(machinePreset(1).p.rate == 26040.0f && machinePreset(1).p.bits == 12 && machinePreset(1).p.interp == MachineInterp::Drop);
    CHECK(!machinePreset(1).p.aa && machinePreset(1).p.outLpHz == 14500.0f && machinePreset(1).p.drive == 15.0f);
    CHECK(machinePreset(2).p.aa && machinePreset(2).p.interp == MachineInterp::Lin && machinePreset(2).p.res == 96);
    int nres96 = 0;
    for (int i = 0; i < kMachineCount; ++i) nres96 += machinePreset(i).p.res == 96;
    CHECK_EQ(nres96, 1);  // Res 96 solo en 12/40
    int idx = -1;
    CHECK(machinePresetFromId("lofi8", idx) && idx == 6);
    CHECK(!machinePresetFromId("nope", idx));
    MachineParams m;
    m.rate = 1.0f;
    m.bits = 2;
    m.outLpHz = 5.0f;
    m.drive = 500.0f;
    m.res = 7;
    m = machineClamp(m);
    CHECK(m.rate == kMachineMinRate && m.bits == 4 && m.outLpHz == kMachineMinOutLp && m.drive == 100.0f && m.res == 960);
    m.rate = std::nanf("");
    CHECK(machineClamp(m).rate == kMachineMinRate);
    // outQ: 0,50..1,00, por defecto 0,55 en todos los presets
    for (int i = 0; i < kMachineCount; ++i) CHECK(machinePreset(i).p.outQ == kMachineDefaultOutQ);
    m.outQ = 0.1f;
    CHECK(machineClamp(m).outQ == kMachineMinOutQ);
    m.outQ = 5.0f;
    CHECK(machineClamp(m).outQ == kMachineMaxOutQ);
    m.outQ = std::nanf("");
    CHECK(machineClamp(m).outQ == kMachineDefaultOutQ);
    // presets revisados contra el ringing
    CHECK(machinePreset(1).p.outLpHz == 14500.0f && machinePreset(6).p.outLpHz == 4500.0f);
}

TEST(machine_clean_is_bit_identical_and_pad_override_works) {
    auto noise = makeNoise(kSr / 2, 0.3f, 7u, 2);
    // Regresion: sin maquina, con CLEAN global, con CLEAN en el pad y con otra global pero CLEAN en el pad: mismos bits.
    const MachineParams clean = machinePreset(kMachineClean).p;
    const MachineParams g1226 = machinePreset(1).p;
    for (float tune : {0.0f, 3.3f}) {
        const auto a = renderMach(kSr, noise, nullptr, kMachineGlobal, 20000, tune, 100, FilterType::LP);
        const auto b = renderMach(kSr, noise, &clean, kMachineGlobal, 20000, tune, 100, FilterType::LP);
        const auto c = renderMach(kSr, noise, &clean, kMachineClean, 20000, tune, 100, FilterType::LP);
        const auto d = renderMach(kSr, noise, &g1226, kMachineClean, 20000, tune, 100, FilterType::LP);  // override del pad
        CHECK(sameBits(a, b));
        CHECK(sameBits(a, c));
        CHECK(sameBits(a, d));
        // 12/26 global sin override suena distinto; por pad (global CLEAN) suena igual que como global
        const auto e = renderMach(kSr, noise, &g1226, kMachineGlobal, 20000, tune, 100, FilterType::LP);
        const auto f = renderMach(kSr, noise, &clean, 1, 20000, tune, 100, FilterType::LP);
        CHECK(!sameBits(a, e));
        CHECK(sameBits(e, f));
    }
    // Valor absoluto: tune 0, mono, ganancia del pan central
    auto mono = makeNoise(4000, 0.3f, 9u, 1);
    const auto a = renderMach(kSr, mono, nullptr, kMachineGlobal, 3000);
    for (size_t i = 0; i < 3000; ++i) CHECK_NEAR(a[i], mono->data[i] * 0.70710678118654752, 1e-6);
    // Un pad CUSTOM usa los campos globales aunque la global sea CLEAN
    MachineParams cu = customMach(8000.0f, 8, MachineInterp::Drop, false, 0.0f, 0.0f);
    cu.preset = kMachineClean;  // global CLEAN, campos de CUSTOM guardados
    const auto h = renderMach(kSr, noise, &cu, kMachineCustom, 20000);
    const auto k = renderMach(kSr, noise, &cu, kMachineGlobal, 20000);
    CHECK(sameBits(k, renderMach(kSr, noise, nullptr, kMachineGlobal, 20000)));  // la global sigue limpia
    CHECK(!sameBits(h, k));
}

TEST(machine_1226_creates_alias_image_near_fs_minus_f) {
    const int sr = 96000;  // el motor a 96 kHz deja ver la imagen real de 26040-1000 Hz
    auto sine = makeSineSr(sr, 1000.0, 0.5f, sr);
    const MachineParams m = machinePreset(1).p;
    const MachineParams clean = machinePreset(0).p;
    const auto wet = renderMach(sr, sine, &m, kMachineGlobal, 40000);
    const auto dry = renderMach(sr, sine, &clean, kMachineGlobal, 40000);
    const double fund = bandPowerSr(wet, 4096, kFftN, 900.0, 1100.0, sr);
    const double imgW = bandPowerSr(wet, 4096, kFftN, 24900.0, 25200.0, sr);
    const double imgD = bandPowerSr(dry, 4096, kFftN, 24900.0, 25200.0, sr);
    std::printf("  12/26 sobre 1 kHz: imagen en 25040 Hz = %.1f dB sobre la fundamental (limpio: %.1f dB)\n",
                dbRatio(imgW, fund), dbRatio(imgD, fund));
    CHECK(dbRatio(imgW, fund) > -70.0);
    CHECK(dbRatio(imgW, imgD) > 30.0);
}

TEST(machine_bits_limit_the_number_of_levels) {
    auto sine = makeSineSr(kSr, 997.0, 0.6f, kSr);
    for (int bits : {4, 8}) {
        const MachineParams m = customMach(32000.0f, bits, MachineInterp::Herm, false, 0.0f, 0.0f);
        const auto o = renderMach(kSr, sine, &m, kMachineGlobal, 24000);
        std::vector<int> lv;
        for (float x : o) lv.push_back(static_cast<int>(std::lround(static_cast<double>(x) * 1e6)));
        std::sort(lv.begin(), lv.end());
        lv.erase(std::unique(lv.begin(), lv.end()), lv.end());
        std::printf("  %d bits: %zu niveles distintos\n", bits, lv.size());
        CHECK(lv.size() <= (static_cast<size_t>(1) << bits));
        CHECK(lv.size() >= (static_cast<size_t>(1) << bits) / 4);  // y realmente usa varios
    }
    const MachineParams m0 = customMach(32000.0f, 0, MachineInterp::Herm, false, 0.0f, 0.0f);
    const auto o0 = renderMach(kSr, sine, &m0, kMachineGlobal, 24000);
    std::vector<int> lv0;
    for (float x : o0) lv0.push_back(static_cast<int>(std::lround(static_cast<double>(x) * 1e6)));
    std::sort(lv0.begin(), lv0.end());
    lv0.erase(std::unique(lv0.begin(), lv0.end()), lv0.end());
    CHECK(lv0.size() > 256);  // sin cuantizar hay muchos
    // El dither TPDF rompe los escalones (mas niveles distintos que sin dither)
    const MachineParams md = customMach(32000.0f, 4, MachineInterp::Herm, false, 0.0f, 0.0f, true);
    const auto od = renderMach(kSr, sine, &md, kMachineGlobal, 24000);
    bool finite = true;
    for (float x : od) finite = finite && std::isfinite(x);
    CHECK(finite);
}

TEST(machine_drop_has_more_distortion_than_herm_with_tune_plus_7) {
    auto sine = makeSineSr(kSr, 1000.0, 0.5f, kSr);
    const MachineParams drop = customMach(48000.0f, 0, MachineInterp::Drop, false, 0.0f, 0.0f);
    const MachineParams herm = customMach(48000.0f, 0, MachineInterp::Herm, false, 0.0f, 0.0f);
    const auto d = renderMach(kSr, sine, &drop, kMachineGlobal, 20000, 7.0f);
    const auto h = renderMach(kSr, sine, &herm, kMachineGlobal, 20000, 7.0f);
    const double pd = bandPower(d, 2048, kFftN, 5000.0, 22000.0);
    const double ph = bandPower(h, 2048, kFftN, 5000.0, 22000.0);
    std::printf("  tune +7: energia 5-22 kHz DROP vs HERM = %.1f dB\n", dbRatio(pd, ph));
    CHECK(dbRatio(pd, ph) > 20.0);
}

TEST(machine_anti_alias_reduces_the_alias_images) {
    const int sr = 96000;
    auto hi = makeSineSr(sr, 20000.0, 0.5f, sr);  // 20 kHz muestreada a 26040 -> alias en 6040 Hz
    const MachineParams off = customMach(26040.0f, 0, MachineInterp::Herm, false, 0.0f, 0.0f);
    const MachineParams on = customMach(26040.0f, 0, MachineInterp::Herm, true, 0.0f, 0.0f);
    const auto a = renderMach(sr, hi, &off, kMachineGlobal, 40000);
    const auto b = renderMach(sr, hi, &on, kMachineGlobal, 40000);
    const double pa = bandPowerSr(a, 4096, kFftN, 5900.0, 6200.0, sr);
    const double pb = bandPowerSr(b, 4096, kFftN, 5900.0, 6200.0, sr);
    std::printf("  AA ON vs OFF (alias de 20 kHz en 6040 Hz): %.1f dB\n", dbRatio(pb, pa));
    CHECK(dbRatio(pb, pa) < -12.0);
}

TEST(machine_output_lowpass_attenuates_above_the_cutoff) {
    auto noise = makeNoise(kSr, 0.3f, 99u, 1);
    const MachineParams off = customMach(48000.0f, 0, MachineInterp::Herm, false, 0.0f, 0.0f);
    const MachineParams on = customMach(48000.0f, 0, MachineInterp::Herm, false, 4000.0f, 0.0f);
    const auto a = renderMach(kSr, noise, &off, kMachineGlobal, 30000);
    const auto b = renderMach(kSr, noise, &on, kMachineGlobal, 30000);
    const double loA = bandPower(a, 4096, kFftN, 100.0, 1500.0), loB = bandPower(b, 4096, kFftN, 100.0, 1500.0);
    const double hiA = bandPower(a, 4096, kFftN, 10000.0, 20000.0), hiB = bandPower(b, 4096, kFftN, 10000.0, 20000.0);
    std::printf("  OutLP 4 kHz: graves %.1f dB, agudos 10-20 kHz %.1f dB\n", dbRatio(loB, loA), dbRatio(hiB, hiA));
    CHECK(std::fabs(dbRatio(loB, loA)) < 1.5);
    CHECK(dbRatio(hiB, hiA) < -15.0);
}

// Ringing: escalon e impulso a traves de las maquinas 12/40, 16/44W y LOFI16 (con AA y filtro de salida, sin drive ni
// cuantizacion para aislar los filtros). Medido con el motor a 48 kHz (sobreimpulso del escalon / tiempo del
// impulso desde el pico hasta quedar por debajo de -40 dB):
//   antes (AA Butterworth Q 0,54/1,31 a 0,45 R y OutLP Q 0,707):  12/40 9,9 % / 0,27 ms;  16/44W 10,7 % / 0,44 ms
//   ahora (AA Q 0,50/0,60, corte <= 0,27 * motor, OutLP Q 0,55):   12/40 3,5 % / 0,08 ms;  16/44W 2,2 % / 0,08 ms
// El resto del sobreimpulso es inherente a filtros discretos con corte cercano a Nyquist (16-18 kHz a 48 kHz).
// Umbrales: sobreimpulso < 5 % y caida a -40 dB en < 0,5 ms (margen sobre lo medido).
TEST(machine_has_little_ringing_on_step_and_impulse) {
    struct Case {
        const char* name;
        int preset;
    };
    for (const Case c : {Case{"12/40", 2}, Case{"16/44W", 3}, Case{"LOFI16", 5}}) {
        MachineParams m = machinePreset(c.preset).p;
        m.preset = kMachineCustom;
        m.drive = 0.0f;
        m.bits = 0;
        // escalon
        const auto st = renderMach(kSr, makeConst(8000, 0.5f), &m, kMachineGlobal, 6000);
        double settled = 0.0;
        for (size_t i = 5000; i < 6000; ++i) settled += static_cast<double>(st[i]);
        settled /= 1000.0;
        float peak = 0.0f;
        for (float x : st) peak = std::max(peak, x);
        const double over = (static_cast<double>(peak) - settled) / settled * 100.0;
        // impulso: tiempo desde el pico hasta caer (y quedarse) por debajo de -40 dB
        auto imp = std::make_shared<Sample>();
        imp->name = "imp";
        imp->sampleRate = kSr;
        imp->channels = 1;
        imp->data.assign(8000, 0.0f);
        imp->data[100] = 1.0f;
        const auto io = renderMach(kSr, imp, &m, kMachineGlobal, 4000);
        size_t pk = 0;
        for (size_t i = 0; i < io.size(); ++i)
            if (std::fabs(io[i]) > std::fabs(io[pk])) pk = i;
        size_t last = pk;
        for (size_t i = pk; i < io.size(); ++i)
            if (std::fabs(io[i]) > std::fabs(io[pk]) * 0.01f) last = i;
        const double decayMs = static_cast<double>(last - pk) * 1000.0 / kSr;
        std::printf("  ringing %s: escalon sobreimpulso %.2f %%, impulso a -40 dB en %.3f ms\n", c.name, over, decayMs);
        CHECK(over < 5.0);
        CHECK(decayMs < 0.5);
        CHECK(std::fabs(io[pk]) > 0.0f);
    }
}

TEST(machine_drive_is_bounded_finite_and_adds_harmonics) {
    // Estereo a +-1 (y mas): con drive 100 la salida no supera +-1 y no hay NaN.
    auto loud = makeNoise(kSr, 1.0f, 5u, 2);
    for (float v : {100.0f}) {
        const MachineParams m = customMach(44100.0f, 12, MachineInterp::Lin, true, 8000.0f, v);
        const auto o = renderMach(kSr, loud, &m, kMachineGlobal, 30000);
        bool ok = true;
        float mx = 0.0f;
        for (float x : o) {
            ok = ok && std::isfinite(x);
            mx = std::max(mx, std::fabs(x));
        }
        CHECK(ok);
        CHECK(mx <= 1.0f);
        CHECK(mx > 0.2f);
    }
    auto sine = makeSineSr(kSr, 1000.0, 0.5f, kSr);
    const MachineParams d0 = customMach(48000.0f, 0, MachineInterp::Herm, false, 0.0f, 0.0f);
    const MachineParams d1 = customMach(48000.0f, 0, MachineInterp::Herm, false, 0.0f, 100.0f);
    const auto a = renderMach(kSr, sine, &d0, kMachineGlobal, 20000);
    const auto b = renderMach(kSr, sine, &d1, kMachineGlobal, 20000);
    const double h3a = bandPower(a, 2048, kFftN, 2900.0, 3100.0), h3b = bandPower(b, 2048, kFftN, 2900.0, 3100.0);
    std::printf("  drive 100 %%: 3er armonico %.1f dB sobre el limpio\n", dbRatio(h3b, h3a));
    CHECK(dbRatio(h3b, h3a) > 30.0);
    // Compensacion de nivel: el nivel rms queda en el mismo orden (+-6 dB)
    double ra = 0.0, rb = 0.0;
    for (size_t i = 2048; i < 18000; ++i) {
        ra += static_cast<double>(a[i]) * a[i];
        rb += static_cast<double>(b[i]) * b[i];
    }
    CHECK(std::fabs(dbRatio(rb, ra)) < 6.0);
}

TEST(machine_live_switch_has_no_large_discontinuity) {
    auto sine = makeSineSr(kSr * 2, 100.0, 0.3f, kSr);
    Sampler sm;
    sm.prepare(kSr, kBlock);
    sm.setSample(0, sine);
    sm.noteOn(0, 127);
    std::vector<float> out, buf(kBlock * 2);
    auto run = [&](int frames) {
        for (int left = frames; left > 0; left -= kBlock) {
            sm.render(buf.data(), kBlock);
            for (int i = 0; i < kBlock; ++i) out.push_back(buf[static_cast<size_t>(2 * i)]);
        }
    };
    run(kBlock * 30);
    PadParams p;
    p.machine = 2;  // 12/40: AA, LIN, 12 bits, 16 kHz, drive 10
    sm.setPadParams(0, p);
    run(kBlock * 30);
    p.machine = kMachineGlobal;
    sm.setPadParams(0, p);
    run(kBlock * 30);
    float m0 = 0.0f;
    for (size_t i = 1; i < out.size(); ++i) m0 = std::max(m0, std::fabs(out[i] - out[i - 1]));
    std::printf("  cambio de maquina en vivo: max |dx| = %.4f (seno 100 Hz)\n", m0);
    CHECK(m0 < 0.02f);
    bool ok = true;
    for (float x : out) ok = ok && std::isfinite(x);
    CHECK(ok);
    sm.collectGarbage();
}

TEST(machine_render_does_not_allocate_with_everything_active) {
    Sampler sm;
    sm.prepare(kSr, kBlock);
    for (int i = 0; i < 8; ++i) sm.setSample(i, makeNoise(kSr, 0.3f, static_cast<uint32_t>(i + 1), 1 + i % 2));
    for (int i = 0; i < 8; ++i) {
        PadParams p;
        p.machine = i - 1;  // GLOBAL, CLEAN, 12/26, 12/40, 16/44W, LOFI32, LOFI16, LOFI8
        p.tuneSemis = static_cast<float>(i) - 3.0f;
        p.filterType = static_cast<FilterType>(i % 4);
        sm.setPadParams(i, p);
    }
    MachineParams g = customMach(20000.0f, 6, MachineInterp::Lin, true, 5000.0f, 40.0f, true);
    sm.setMachine(g);
    std::vector<float> buf(kBlock * 2);
    sm.render(buf.data(), kBlock);  // calentamiento
    for (int i = 0; i < 40; ++i) sm.noteOn(i % 8, 100);

    g_allocCount = 0;
    g_freeCount = 0;
    g_countAllocs = true;
    for (int b = 0; b < 60; ++b) {
        // Cambios en vivo de la maquina global y de los pads, tambien dentro de la ventana
        if (b % 7 == 0) {
            g.rate = 8000.0f + 500.0f * static_cast<float>(b);
            g.bits = b % 3 ? 4 + b % 12 : 0;
            g.aa = b % 2 == 0;
            g.outLpHz = b % 5 ? 1000.0f + 300.0f * static_cast<float>(b) : 0.0f;
            g.drive = static_cast<float>(b * 3 % 101);
            g.dither = b % 4 == 0;
            g.interp = static_cast<MachineInterp>(b % 3);
            g.preset = b % 2 ? kMachineCustom : 3;
            sm.setMachine(g);
        }
        if (b % 11 == 0) {
            PadParams p;
            p.machine = (b / 11) % 9 - 1;
            sm.setPadParams(b % 8, p);
            sm.noteOn(b % 8, 90);
        }
        sm.render(buf.data(), kBlock);
    }
    g_countAllocs = false;
    CHECK_EQ(g_allocCount.load(), 0L);
    CHECK_EQ(g_freeCount.load(), 0L);
    sm.collectGarbage();
}

namespace {
double perfMachine(const MachineParams& m, bool padMach, const char* label) {
    Rig g;
    auto s = std::make_shared<Sample>();
    s->name = "perf";
    s->channels = 2;
    s->sampleRate = 44100;
    const size_t n = 44100u * 14u;
    s->data.resize(n * 2);
    for (size_t i = 0; i < n; ++i) {
        s->data[2 * i] = 0.3f * std::sin(static_cast<float>(i) * 0.05f);
        s->data[2 * i + 1] = 0.3f * std::sin(static_cast<float>(i) * 0.031f);
    }
    std::shared_ptr<const Sample> cs = s;
    g.sm.setMachine(m);
    for (int i = 0; i < kMaxVoices; ++i) {
        g.sm.setSample(i, cs);
        PadParams p;
        p.tuneSemis = 0.07f * static_cast<float>(i);
        p.attackMs = 2.0f;
        p.filterType = static_cast<FilterType>(1 + i % 3);  // filtro de pad LP / HP / BP
        p.cutoffHz = 400.0f + 150.0f * static_cast<float>(i);
        p.reso = 0.7f;
        p.filterEnvAmt = 1.5f;
        p.filterEnvDecayMs = 300.0f;
        if (padMach) p.machine = 1;
        g.sm.setPadParams(i, p);
        g.sm.noteOn(i, 100);
    }
    std::vector<float> buf(kBlock * 2);
    g.sm.render(buf.data(), kBlock);
    const int blocks = (10 * kSr) / kBlock;
    const auto t0 = std::chrono::steady_clock::now();
    double sink = 0.0;
    for (int b = 0; b < blocks; ++b) {
        g.sm.render(buf.data(), kBlock);
        sink += buf[0];
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double secs = std::chrono::duration<double>(t1 - t0).count();
    const double audioSecs = static_cast<double>(blocks) * kBlock / kSr;
    std::printf("  rendimiento %s: 32 voces + filtro de pad, %.2f s de audio en %.1f ms = %.2f%% de tiempo real (sink %g)\n",
                label, audioSecs, secs * 1000.0, 100.0 * secs / audioSecs, sink);
    CHECK_EQ(g.sm.activeVoices(), kMaxVoices);
    return secs / audioSecs;
}
}  // namespace

TEST(perf_32_voices_machine_12_26_with_pad_filter) {
    const double a = perfMachine(machinePreset(1).p, false, "maquina 12/26 global");
    CHECK(a < 0.15);
    const double b = perfMachine(machinePreset(0).p, true, "maquina 12/26 por pad");
    CHECK(b < 0.15);
    const double c = perfMachine(machinePreset(2).p, false, "maquina 12/40 (AA + LIN)");
    CHECK(c < 0.25);  // con AA (2 biquads por canal) cuesta mas; el limite de 15 % es para 12/26
    const double d = perfMachine(customMach(30000.0f, 10, MachineInterp::Herm, true, 6000.0f, 60.0f, true), false,
                                 "maquina CUSTOM completa (AA, HERM, dither)");
    CHECK(d < 0.25);
}

// ---------------------------------------------------------------------------
// BAKE (M1.3): render offline de un pad
// ---------------------------------------------------------------------------
namespace {

// Un golpe en vivo (slot 0, vel 127) con el Sampler normal; devuelve L y R.
Out liveHit(const std::shared_ptr<Sample>& s, const PadParams& p, const MachineParams* gm, int frames) {
    Rig g;
    g.sm.setSample(0, s);
    g.sm.setPadParams(0, p);
    if (gm) g.sm.setMachine(*gm);
    g.sm.noteOn(0, 127);
    return g.run(frames);
}

// Pico del error entre el sample horneado y el golpe en vivo (L, compensando el -3 dB del pan central en mono).
double bakeVsLive(const std::shared_ptr<Sample>& s, const PadParams& p, const MachineParams& gm, const BakeOptions& o,
                  size_t* bakedFrames = nullptr) {
    std::string err;
    auto b = bakeRender(s, p, gm, kSr, o, err);
    CHECK(b != nullptr);
    if (!b) return 1e9;
    const size_t n = b->frames();
    if (bakedFrames) *bakedFrames = n;
    const Out live = liveHit(s, p, &gm, static_cast<int>(n) + 512);
    const double k = s->channels == 1 ? 1.0 / 0.70710678118654752 : 1.0;
    double worst = 0.0;
    const int ch = b->channels;
    for (size_t i = 0; i < n; ++i) {
        worst = std::max(worst, std::fabs(b->data[i * static_cast<size_t>(ch)] - live.l[i] * k));
        if (ch == 2) worst = std::max(worst, std::fabs(b->data[i * 2 + 1] - live.r[i] * k));
    }
    // Tras el ultimo frame horneado la voz del motor ya no suena
    for (size_t i = n; i < n + 512; ++i) CHECK(live.l[i] == 0.0f && live.r[i] == 0.0f);
    return worst;
}

double dbOf(double v) { return 20.0 * std::log10(std::max(v, 1e-12)); }

}  // namespace

TEST(bake_clean_with_nothing_to_change_is_identical_and_same_level_mono_and_stereo) {
    for (int ch : {1, 2}) {
        auto s = makeNoise(kSr / 2, 0.5f, 3u, ch);
        PadParams p;
        BakeOptions o;
        std::string err;
        auto b = bakeRender(s, p, MachineParams(), kSr, o, err);
        CHECK(b != nullptr);
        if (!b) continue;
        CHECK_EQ(b->frames(), s->frames());
        CHECK_EQ(b->channels, ch);
        CHECK_EQ(b->sampleRate, kSr);
        double worst = 0.0, e1 = 0.0, e2 = 0.0;
        for (size_t i = 0; i < s->data.size(); ++i) {
            worst = std::max(worst, static_cast<double>(std::fabs(b->data[i] - s->data[i])));
            e1 += static_cast<double>(s->data[i]) * s->data[i];
            e2 += static_cast<double>(b->data[i]) * b->data[i];
        }
        CHECK(dbOf(worst) < -90.0);
        CHECK(std::fabs(dbOf(std::sqrt(e2 / e1))) < 0.001);  // mismo nivel
        // La ganancia, el pan, la velocidad y el ADSR del pad no se hornean (se reinician al hornear solo lo marcado)
        PadParams q;
        q.gainDb = -12.0f;
        q.pan = 0.7f;
        q.velSens = 1.0f;
        auto b2 = bakeRender(s, q, MachineParams(), kSr, o, err);
        CHECK(b2 && b2->data == b->data);
    }
}

TEST(bake_tune_plus_12_halves_the_duration_and_resets_the_params) {
    auto s = makeNoise(kSr, 0.3f, 4u, 1);
    PadParams p;
    p.tuneSemis = 12.0f;
    p.sampleStart = 1000;
    p.sampleEnd = 9000;
    p.machine = 2;
    p.filterType = FilterType::LP;
    p.attackMs = 5.0f;
    BakeOptions o;
    o.trim = false;
    o.mach = false;
    std::string err;
    auto b = bakeRender(s, p, MachineParams(), kSr, o, err);
    CHECK(b != nullptr);
    if (!b) return;
    CHECK_EQ(b->frames(), s->frames() / 2);
    PadParams r = p;
    bakeResetParams(r, o, s->frames(), b->frames());
    CHECK(r.tuneSemis == 0.0f);
    CHECK_EQ(r.machine, 2);                      // no marcado: se conserva
    CHECK(r.filterType == FilterType::LP);        // no marcado
    CHECK_EQ(r.sampleStart, 500u);                // el trim sin hornear se reescala a la nueva duracion
    CHECK_EQ(r.sampleEnd, 4500u);
    CHECK(r.attackMs == 5.0f);
    // Con todo marcado, todo vuelve a neutro
    BakeOptions all;
    all.filt = all.env = true;
    PadParams r2 = p;
    r2.sustain = 0.4f;
    r2.releaseMs = 700.0f;
    bakeResetParams(r2, all, s->frames(), b->frames());
    CHECK(r2.tuneSemis == 0.0f && r2.machine == kMachineClean && r2.filterType == FilterType::Off);
    CHECK(r2.sampleStart == 0u && r2.sampleEnd == 0u);
    CHECK(r2.attackMs == 0.0f && r2.decayMs == 0.0f && r2.sustain == 1.0f && r2.releaseMs == 30.0f);
    // Otra frecuencia de origen: sale a la del motor
    auto s44 = makeNoise(44100, 0.3f, 5u, 2);
    s44->sampleRate = 44100;
    auto c = bakeRender(s44, PadParams(), MachineParams(), kSr, BakeOptions(), err);
    CHECK(c && c->sampleRate == kSr && c->channels == 2);
    if (c) CHECK(std::llabs(static_cast<long long>(c->frames()) - 48000) <= 1);
}

TEST(bake_matches_the_live_engine_sample_by_sample) {
    const MachineParams clean;
    BakeOptions o;
    o.filt = true;
    o.env = true;
    for (int ch : {1, 2}) {
        auto s = makeNoise(kSr / 4, 0.3f, 11u, ch);
        // 12/26 simple
        PadParams p;
        p.machine = 1;
        CHECK(bakeVsLive(s, p, clean, o) < 2e-6);
        // 12/26 con tune, filtro con envolvente y ADSR
        PadParams q;
        q.machine = 1;
        q.tuneSemis = 4.3f;
        q.filterType = FilterType::LP;
        q.cutoffHz = 3000.0f;
        q.reso = 0.4f;
        q.filterEnvAmt = 1.5f;
        q.attackMs = 12.0f;
        q.decayMs = 60.0f;
        q.sustain = 0.6f;
        q.sampleStart = 500;
        q.sampleEnd = 9000;
        CHECK(bakeVsLive(s, q, clean, o) < 2e-6);
        // maquina global (12/40) heredada por el pad, y CUSTOM (11025 Hz / 12 bits / LIN / AA)
        PadParams g;
        const MachineParams g1240 = machinePreset(2).p;
        CHECK(bakeVsLive(s, g, g1240, o) < 2e-6);
        MachineParams gm;
        PadParams cu;
        cu.machine = bakeQualityMachine(2, gm);
        CHECK_EQ(cu.machine, kMachineCustom);
        CHECK(bakeVsLive(s, cu, gm, o) < 2e-6);
    }
    // Pad NoteOn con ENV: el release cabe al final del sample (termina cerca de 0)
    auto s = makeNoise(kSr, 0.3f, 12u, 1);
    PadParams n;
    n.mode = PadParams::NoteOn;
    n.releaseMs = 100.0f;
    std::string err;
    auto b = bakeRender(s, n, clean, kSr, o, err);
    CHECK(b != nullptr);
    if (b) {
        CHECK(std::llabs(static_cast<long long>(b->frames()) - static_cast<long long>(s->frames())) <= 2);
        CHECK(std::fabs(b->data.back()) < 1e-3f);
        CHECK(std::fabs(b->data[b->data.size() - 2400]) < std::fabs(s->data[s->data.size() - 2400]));  // a mitad del release
    }
}

TEST(bake_env_off_ignores_the_adsr_and_normalize_and_trim_work) {
    auto s = makeNoise(kSr / 2, 0.2f, 13u, 1);
    PadParams p;
    p.attackMs = 200.0f;
    p.sustain = 0.2f;
    p.decayMs = 100.0f;
    p.gainDb = -20.0f;
    BakeOptions o;
    std::string err;
    auto off = bakeRender(s, p, MachineParams(), kSr, o, err);
    CHECK(off != nullptr);
    if (off) {
        double worst = 0.0;
        for (size_t i = 0; i < s->data.size(); ++i) worst = std::max(worst, static_cast<double>(std::fabs(off->data[i] - s->data[i])));
        CHECK(dbOf(worst) < -90.0);
    }
    o.env = true;
    auto on = bakeRender(s, p, MachineParams(), kSr, o, err);
    CHECK(on != nullptr);
    if (on) CHECK(std::fabs(on->data[10]) < std::fabs(s->data[10]) * 0.2f + 1e-4f);  // el ataque de 200 ms apenas ha empezado
    // normalizar: pico a -1 dBFS
    o = BakeOptions();
    o.normalize = true;
    auto nm = bakeRender(s, p, MachineParams(), kSr, o, err);
    CHECK(nm != nullptr);
    if (nm) {
        float pk = 0.0f;
        for (float v : nm->data) pk = std::max(pk, std::fabs(v));
        CHECK_NEAR(dbOf(pk), -1.0, 0.01);
    }
    // trim: solo el tramo marcado
    PadParams t;
    t.sampleStart = 1000;
    t.sampleEnd = 5000;
    o = BakeOptions();
    auto tr = bakeRender(s, t, MachineParams(), kSr, o, err);
    CHECK(tr != nullptr);
    if (tr) {
        CHECK_EQ(tr->frames(), static_cast<size_t>(4000));
        CHECK_NEAR(tr->data[0], s->data[1000], 1e-6);
    }
    // inicio >= fin o sample vacio: error, no crash
    t.sampleStart = 7000;
    t.sampleEnd = 6000;
    CHECK(bakeRender(s, t, MachineParams(), kSr, o, err) == nullptr && !err.empty());
    CHECK(bakeRender(nullptr, t, MachineParams(), kSr, o, err) == nullptr);
    // nombres
    CHECK(bakeNextName("kick") == "kick~1");
    CHECK(bakeNextName("kick~1") == "kick~2");
    CHECK(bakeNextName("kick~9") == "kick~10");
    CHECK(bakeNextName("a~b") == "a~b~1");
}

TEST(bake_over_5_minutes_is_cut_and_reported) {
    auto big = makeConst(static_cast<size_t>(kSr) * 301, 0.2f);
    std::string err;
    bool cut = false;
    auto b = bakeRender(big, PadParams(), MachineParams(), kSr, BakeOptions(), err, &cut);
    CHECK(b != nullptr && cut);
    if (b) CHECK_EQ(b->frames(), static_cast<size_t>(kSr) * 300);
    auto ok = makeConst(kSr, 0.2f);
    CHECK(bakeRender(ok, PadParams(), MachineParams(), kSr, BakeOptions(), err, &cut) != nullptr && !cut);
}

TEST(bake_quality_presets_and_chaining_degrade_more) {
    MachineParams g;
    CHECK_EQ(bakeQualityMachine(0, g), 4);
    CHECK_EQ(bakeQualityMachine(1, g), 5);
    CHECK_EQ(bakeQualityMachine(3, g), 6);
    CHECK(g.preset == kMachineClean);  // solo LONG toca los campos globales
    CHECK_EQ(bakeQualityMachine(2, g), kMachineCustom);
    CHECK(g.rate == 11025.0f && g.bits == 12 && g.interp == MachineInterp::Lin && g.aa && g.outLpHz == 4800.0f);
    auto s = makeSine(kSr / 2, 1500.0, 0.25f);  // contenido tonal (el ruido blanco se decorrela y no sirve para medir el error)
    {
        auto s2 = makeSine(kSr / 2, 3500.0, 0.25f);
        for (size_t i = 0; i < s->data.size(); ++i) s->data[i] += s2->data[i];
    }
    BakeOptions o;
    o.tune = o.trim = false;
    o.mach = true;
    std::string err;
    MachineParams gm;
    PadParams p;
    p.machine = bakeQualityMachine(3, gm);  // LO-FI = lofi8
    auto one = bakeRender(s, p, gm, kSr, o, err);
    CHECK(one != nullptr);
    if (!one) return;
    // = lofi8 aplicado en vivo
    CHECK(bakeVsLive(s, p, gm, o) < 2e-6);
    auto two = bakeRender(one, p, gm, kSr, o, err);
    CHECK(two != nullptr);
    if (!two) return;
    auto errEnergy = [&](const std::shared_ptr<Sample>& x) {
        double e = 0.0;
        for (size_t i = 0; i < s->data.size() && i < x->data.size(); ++i) {
            const double d = static_cast<double>(x->data[i]) - s->data[i];
            e += d * d;
        }
        return e;
    };
    CHECK(errEnergy(one) > 0.0);
    CHECK(errEnergy(two) > errEnergy(one) * 1.01);
}

TEST(bake_offline_render_does_not_allocate_in_the_audio_thread_before_during_and_after) {
    Rig g;
    for (int i = 0; i < 4; ++i) g.sm.setSample(i, makeNoise(kSr, 0.1f, static_cast<uint32_t>(i + 1), 1 + i % 2));
    std::vector<float> buf(kBlock * 2);
    g.sm.render(buf.data(), kBlock);
    auto big = makeNoise(20 * kSr, 0.3f, 99u, 2);
    std::atomic<bool> finished{false};
    std::atomic<bool> okBake{false};
    std::atomic<bool> go{false};
    std::thread worker([&] {
        t_skipCount = true;  // el trabajador del BAKE reserva memoria; el hilo de audio no
        while (!go.load()) std::this_thread::yield();
        BakeOptions o;
        o.filt = o.env = true;
        std::string err;
        PadParams p;
        p.machine = 2;
        p.tuneSemis = -5.0f;
        auto b = bakeRender(big, p, machinePreset(1).p, kSr, o, err);
        okBake = b && b->frames() > 0;
        finished = true;
    });
    g_allocCount = 0;
    g_freeCount = 0;
    g_countAllocs = true;
    go = true;
    long blocks = 0;
    while (!finished.load() || blocks < 50) {  // durante el BAKE y despues
        g.sm.noteOn(static_cast<int>(blocks % 4), 100);
        g.sm.render(buf.data(), kBlock);
        ++blocks;
    }
    g_countAllocs = false;
    worker.join();
    CHECK(okBake.load());
    CHECK(blocks >= 50);
    CHECK_EQ(g_allocCount.load(), 0L);
    CHECK_EQ(g_freeCount.load(), 0L);
    g.sm.collectGarbage();
}

// ---------------------------------------------------------------------------
// STRETCH
// ---------------------------------------------------------------------------
namespace {

constexpr double kStPi = 3.14159265358979323846;

std::shared_ptr<Sample> stSine(size_t frames, double hz, int sr = kSr, int ch = 1) {
    auto s = std::make_shared<Sample>();
    s->name = "sine";
    s->sampleRate = sr;
    s->channels = ch;
    s->data.resize(frames * static_cast<size_t>(ch));
    for (size_t i = 0; i < frames; ++i) {
        const float v = static_cast<float>(0.5 * std::sin(2.0 * kStPi * hz * static_cast<double>(i) / sr + 0.7));
        s->data[i * static_cast<size_t>(ch)] = v;
        if (ch == 2) s->data[i * 2 + 1] = -0.5f * v;  // R = -L/2: con la MISMA alineacion se mantiene exacto
    }
    return s;
}
double stFreq(const std::vector<float>& v, size_t step, size_t frames, int sr) {  // por cruces ascendentes
    double first = -1.0, last = -1.0;
    int n = 0;
    for (size_t i = 1; i < frames; ++i) {
        const float a = v[(i - 1) * step], b = v[i * step];
        if (a < 0.0f && b >= 0.0f) {
            const double t = static_cast<double>(i - 1) + static_cast<double>(-a) / static_cast<double>(b - a);
            if (first < 0.0) first = t;
            else ++n;
            last = t;
        }
    }
    return n > 0 ? static_cast<double>(n) * sr / (last - first) : 0.0;
}
size_t stLast(const std::vector<float>& v) {
    size_t last = 0;
    for (size_t i = 0; i < v.size(); ++i)
        if (std::fabs(v[i]) > 1e-5f) last = i + 1;
    return last;
}
PadParams stPad(StretchMode m, float bars) {
    PadParams p;
    p.velSens = 0.0f;
    p.stretchMode = m;
    p.stretchBars = bars;
    return p;
}

}  // namespace

TEST(stretch_ratio_limits_and_default_length) {
    CHECK_NEAR(stretchTargetSeconds(1.0f, 120.0), 2.0, 1e-12);
    CHECK_NEAR(stretchRatio(48000, 48000, 1.0f, 120.0), 2.0, 1e-12);
    CHECK(stretchCheck(StretchMode::Tape, 48000, 48000, 0.25f, 120.0) == StretchFit::Ok);   // 0,5
    CHECK(stretchCheck(StretchMode::Tape, 48000, 48000, 2.0f, 120.0) == StretchFit::Ok);    // 4
    CHECK(stretchCheck(StretchMode::Tape, 48000, 48000, 3.0f, 120.0) == StretchFit::Range); // 6
    CHECK(stretchCheck(StretchMode::Tape, 48000 * 9, 48000, 1.0f, 120.0) == StretchFit::Range);
    CHECK(stretchCheck(StretchMode::Beats, 48000 * 60, 48000, 16.0f, 40.0) == StretchFit::TooLong);  // 96 s
    CHECK(stretchCheck(StretchMode::Tape, 48000 * 60, 48000, 16.0f, 40.0) == StretchFit::Ok);
    CHECK_NEAR(stretchDefaultBars(48000, 48000, 120.0), 0.5f, 1e-6);
    CHECK_NEAR(stretchDefaultBars(48000 * 5, 48000, 120.0), 3.0f, 1e-6);  // 2,5 compases: en log, mas cerca de 3
    CHECK_NEAR(stretchDefaultBars(100, 48000, 120.0), 0.25f, 1e-6);
    CHECK_NEAR(stretchSnapBars(5.1f), 6.0f, 1e-6);
}

TEST(stretch_tape_duration_is_exact_and_changes_pitch) {
    for (const double bpm : {87.3, 120.0, 174.0})
        for (const float bars : {0.5f, 1.0f, 2.0f}) {
            const size_t frames = 44100;  // 1 s a 44,1 kHz sobre un motor de 48 kHz
            const double ratio = stretchRatio(frames, 44100, bars, bpm);
            if (ratio < 0.25 || ratio > 4.0) continue;
            Rig g;
            g.sm.setTempoBpm(bpm);
            g.sm.setSample(0, stSine(frames, 440.0, 44100));
            g.sm.setPadParams(0, stPad(StretchMode::Tape, bars));
            g.sm.noteOn(0, 127);
            const Out o = g.run(static_cast<int>(stretchTargetSeconds(bars, bpm) * kSr) + 4000);
            CHECK_NEAR(static_cast<double>(stLast(o.l)), stretchTargetSeconds(bars, bpm) * kSr, 1.5);
            CHECK_NEAR(stFreq(o.l, 1, stLast(o.l) - 8, kSr), 440.0 / ratio, 440.0 / ratio * 0.01);
        }
}

TEST(stretch_beats_and_smooth_keep_pitch_duration_coherence_and_have_no_jumps) {
    for (const StretchMode mode : {StretchMode::Beats, StretchMode::Smooth})
        for (const double ratio : {0.25, 0.5, 0.93, 1.5, 2.0, 3.7, 4.0})
            for (const double hz : {110.0, 440.0, 1500.0}) {
                const auto src = stSine(2 * kSr, hz, kSr, 2);
                const double dst = ratio * 2 * kSr;
                const auto r = stretchRender(src, 0, 2 * kSr, mode, dst);
                CHECK(r != nullptr);
                if (!r) continue;
                const auto& d = r->audio.data;
                CHECK_EQ(static_cast<long long>(r->audio.frames()), static_cast<long long>(std::ceil(dst - 1e-6)));
                float jump = 0.0f, incoh = 0.0f;
                bool fin = true;
                for (size_t i = 0; i < r->audio.frames(); ++i) {
                    fin = fin && std::isfinite(d[2 * i]) && std::isfinite(d[2 * i + 1]);
                    incoh = std::max(incoh, std::fabs(d[2 * i + 1] + 0.5f * d[2 * i]));
                    if (i) jump = std::max(jump, std::fabs(d[2 * i] - d[2 * i - 2]));
                }
                CHECK(fin);
                CHECK(incoh < 1e-5f);
                const float srcStep = static_cast<float>(0.5 * 2.0 * std::sin(kStPi * hz / kSr));
                CHECK(jump < 1.6f * srcStep + 0.01f);
                const double f = stFreq(d, 2, r->audio.frames(), kSr);
                CHECK_NEAR(f, hz, hz * 0.01);
            }
}

TEST(stretch_beats_keeps_every_attack_at_its_proportional_position) {
    auto s = std::make_shared<Sample>();
    s->sampleRate = kSr;
    s->channels = 1;
    s->data.assign(2 * kSr, 0.0f);
    const int at[] = {4800, 26400, 48000, 62400, 81600};
    std::mt19937 rng(5);
    std::uniform_real_distribution<float> d(-1.0f, 1.0f);
    for (const int a : at)
        for (int i = 0; i < 480; ++i) s->data[static_cast<size_t>(a + i)] = 0.8f * d(rng) * std::exp(-static_cast<float>(i) / 100.0f);
    for (const double ratio : {0.6, 1.0, 1.7, 3.0}) {
        const auto r = stretchRender(s, 0, 2 * kSr, StretchMode::Beats, ratio * 2 * kSr);
        CHECK(r != nullptr);
        if (!r) continue;
        std::vector<long> found;
        for (size_t i = 0; i < r->audio.data.size(); ++i)
            if (std::fabs(r->audio.data[i]) > 0.25f && (found.empty() || static_cast<long>(i) - found.back() > 2400))
                found.push_back(static_cast<long>(i));
        CHECK_EQ(static_cast<int>(found.size()), 5);
        for (size_t k = 0; k < found.size() && k < 5; ++k)
            CHECK_NEAR(static_cast<double>(found[k]), at[k] * ratio, 0.005 * kSr);
    }
}

TEST(stretch_very_short_regions_and_bad_input) {
    const auto s = stSine(kSr, 440.0);
    for (const std::uint32_t n : {1u, 3u, 10u, 100u, 500u, 2000u})
        for (const double ratio : {0.25, 0.7, 1.0, 4.0})
            for (const StretchMode m : {StretchMode::Beats, StretchMode::Smooth}) {
                const auto r = stretchRender(s, 100, 100 + n, m, ratio * n);
                CHECK(r != nullptr);
                if (!r) continue;
                CHECK(r->audio.frames() >= 1);
                bool fin = true;
                for (float v : r->audio.data) fin = fin && std::isfinite(v) && std::fabs(v) < 0.75f;
                CHECK(fin);
            }
    CHECK(!stretchRender(nullptr, 0, 10, StretchMode::Beats, 10.0));
    CHECK(!stretchRender(s, 10, 10, StretchMode::Beats, 10.0));
    CHECK(!stretchRender(s, 0, kSr + 1, StretchMode::Beats, 10.0));
    CHECK(!stretchRender(s, 0, 10, StretchMode::Tape, 10.0));
    CHECK(!stretchRender(s, 0, kSr, StretchMode::Smooth, 2.0 * kSr, [] { return true; }));  // cancelado
}

TEST(stretch_render_is_used_only_for_its_sample_and_region_and_off_is_bit_identical) {
    const auto s = stSine(kSr, 440.0);
    auto play = [&](const PadParams& p, bool install, double bpm) {
        Rig g;
        g.sm.setTempoBpm(bpm);
        g.sm.setSample(0, s);
        g.sm.setPadParams(0, p);
        if (install) g.sm.setStretch(0, stretchRender(s, 0, kSr, StretchMode::Beats, 2.0 * kSr));
        g.sm.noteOn(0, 127);
        return g.run(3 * kSr);
    };
    const Out base = play(stPad(StretchMode::Off, 1.0f), false, 120.0);
    const Out off = play(stPad(StretchMode::Off, 4.0f), true, 90.0);
    CHECK(base.l == off.l && base.r == off.r);
    const Out tapeBad = play(stPad(StretchMode::Tape, 16.0f), true, 120.0);  // fuera de rango: original
    CHECK(base.l == tapeBad.l && base.r == tapeBad.r);
    const Out on = play(stPad(StretchMode::Beats, 1.0f), true, 120.0);
    CHECK_NEAR(static_cast<double>(stLast(on.l)), 2.0 * kSr, 1.0);
    PadParams other = stPad(StretchMode::Beats, 1.0f);
    other.sampleEnd = kSr / 2;  // otra region: el render no vale
    CHECK_NEAR(static_cast<double>(stLast(play(other, true, 120.0).l)), kSr / 2.0, 1.0);
    PadParams tuned = stPad(StretchMode::Beats, 1.0f);
    tuned.tuneSemis = 12.0f;  // el tune va encima: mitad de duracion
    CHECK_NEAR(static_cast<double>(stLast(play(tuned, true, 120.0).l)), kSr * 1.0, 1.0);
    {  // otro sample en el pad: suena el nuevo, sin el render
        Rig g;
        g.sm.setSample(0, s);
        g.sm.setPadParams(0, stPad(StretchMode::Beats, 1.0f));
        g.sm.setStretch(0, stretchRender(s, 0, kSr, StretchMode::Beats, 2.0 * kSr));
        g.sm.noteOn(0, 127);
        g.run(512);
        g.sm.setSample(0, stSine(kSr / 4, 220.0));
        g.run(512);
        CHECK_EQ(g.sm.activeVoices(), 0);  // la voz del render viejo se corta como la del sample viejo
        g.sm.noteOn(0, 127);
        CHECK_NEAR(static_cast<double>(stLast(g.run(kSr).l)), kSr / 4.0, 1.0);
    }
}

TEST(stretch_replacing_renders_with_voices_playing_does_not_allocate_and_keeps_the_garbage_count) {
    Rig g;
    auto src = stSine(kSr / 4, 440.0);
    PadParams p = stPad(StretchMode::Smooth, 1.0f);
    for (int i = 0; i < 4; ++i) {
        g.sm.setSample(i, src);
        g.sm.setPadParams(i, p);
    }
    std::vector<std::weak_ptr<const StretchRender>> old;
    std::vector<float> buf(kBlock * 2);
    g.sm.render(buf.data(), kBlock);
    const auto shared = stretchRender(src, 0, kSr / 4, StretchMode::Smooth, kSr / 2.0);
    g_allocCount = 0;
    g_freeCount = 0;
    int accepted = 0;
    const int total = 3000;  // mas que la capacidad de la cola de basura
    for (int i = 0; i < total; ++i) {
        std::shared_ptr<const StretchRender> r = i % 7 == 0 ? shared : stretchRender(src, 0, kSr / 4, StretchMode::Smooth, 600.0 + i % 500);
        old.emplace_back(r);
        accepted += g.sm.setStretch(i % 4, r) ? 1 : 0;
        r.reset();
        g.sm.noteOn((i + 1) % 4, 100);
        g_countAllocs = true;
        g.sm.render(buf.data(), kBlock);
        g_countAllocs = false;
        if (i % 16 == 0) g.sm.collectGarbage();
    }
    CHECK_EQ(accepted, total);
    CHECK_EQ(g_allocCount.load(), 0L);
    CHECK_EQ(g_freeCount.load(), 0L);
    for (int i = 0; i < 4; ++i) g.sm.setStretch(i, nullptr);
    g.sm.allNotesOff();
    g.run(kSr);
    g.sm.collectGarbage();
    int alive = 0;
    for (const auto& w : old)
        if (!w.expired() && w.lock() != shared) ++alive;
    CHECK_EQ(alive, 0);
}

TEST(stretch_bake_render_has_the_stretched_length_and_resets_the_pad) {
    const auto s = stSine(kSr, 440.0);
    for (const StretchMode m : {StretchMode::Tape, StretchMode::Beats, StretchMode::Smooth}) {
        PadParams p = stPad(m, 1.0f);
        BakeOptions o;
        o.trim = false;
        o.bpm = 100.0;
        CHECK(bakeStretches(p, s->frames(), kSr, o.bpm));
        std::string err;
        const auto b = bakeRender(s, p, MachineParams(), kSr, o, err);
        CHECK(b != nullptr);
        if (!b) continue;
        CHECK_NEAR(static_cast<double>(b->frames()), 2.4 * kSr, 1.0);
        bakeResetParams(p, o, s->frames(), b->frames());
        CHECK(p.stretchMode == StretchMode::Off);
    }
}

TEST(stretch_render_time_of_a_10_second_stereo_loop) {
    auto s = makeNoise(10 * 44100, 0.02f, 3u, 2);
    s->sampleRate = 44100;
    for (size_t i = 0; i < s->frames(); ++i) {  // bombo cada 0,5 s y un tono de fondo
        const size_t k = i % 22050;
        const float v = static_cast<float>(0.7 * std::exp(-static_cast<double>(k) / 2000.0) * std::sin(2.0 * kStPi * 60.0 * k / 44100.0) +
                                           0.2 * std::sin(2.0 * kStPi * 330.0 * static_cast<double>(i) / 44100.0));
        s->data[2 * i] += v;
        s->data[2 * i + 1] += v;
    }
    for (const StretchMode m : {StretchMode::Beats, StretchMode::Smooth})
        for (const double ratio : {0.9, 1.1, 2.0}) {
            const auto t0 = std::chrono::steady_clock::now();
            const auto r = stretchRender(s, 0, 10 * 44100, m, ratio * 10 * 44100);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            CHECK(r != nullptr);
            std::printf("  STRETCH %s 10 s estereo x%.1f: %.0f ms\n", m == StretchMode::Beats ? "BEATS" : "SMOOTH", ratio, ms);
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
