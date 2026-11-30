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
