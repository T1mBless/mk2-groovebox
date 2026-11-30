// Pruebas de input_convert.hpp (portable; sin dispositivos de audio).
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "input_convert.hpp"

using namespace mk2::audio::inconv;

// ---------------------------------------------------------------------------
// Mini framework (copia del de core/transport/amidi/test_midi_split.cpp)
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

#define CHECK_EQ(a, b)                                                                              \
    do {                                                                                            \
        const auto va_ = (a);                                                                       \
        const auto vb_ = (b);                                                                       \
        if (!(va_ == vb_)) {                                                                        \
            ++g_failures;                                                                           \
            std::fprintf(stderr, "%s:%d: CHECK_EQ fallo: %s == %s\n  izq: %.9g\n  der: %.9g\n",     \
                         __FILE__, __LINE__, #a, #b, static_cast<double>(va_),                      \
                         static_cast<double>(vb_));                                                 \
        }                                                                                           \
    } while (0)

namespace {

void put24(std::vector<std::uint8_t>& v, std::int32_t s) {
    v.push_back(static_cast<std::uint8_t>(s & 0xFF));
    v.push_back(static_cast<std::uint8_t>((s >> 8) & 0xFF));
    v.push_back(static_cast<std::uint8_t>((s >> 16) & 0xFF));
}

template <class T>
std::vector<std::uint8_t> bytesOf(const std::vector<T>& v) {
    std::vector<std::uint8_t> b(v.size() * sizeof(T));
    if (!v.empty()) std::memcpy(b.data(), v.data(), b.size());
    return b;
}

std::vector<float> conv(const std::vector<std::uint8_t>& src, SampleFormat f, int srcCh, int frames, int dstCh) {
    std::vector<float> out(static_cast<std::size_t>(frames) * static_cast<std::size_t>(dstCh), -99.0f);
    CHECK(convertInterleaved(src.data(), f, srcCh, frames, out.data(), dstCh));
    return out;
}

}  // namespace

TEST(i16_limites_y_ceros) {
    CHECK_EQ(i16ToFloat(0), 0.0f);
    CHECK_EQ(i16ToFloat(-32768), -1.0f);
    CHECK_EQ(i16ToFloat(32767), 32767.0f / 32768.0f);
    CHECK_EQ(i16ToFloat(16384), 0.5f);
    CHECK_EQ(i16ToFloat(-16384), -0.5f);
    CHECK_EQ(i16ToFloat(1), 1.0f / 32768.0f);
    CHECK(i16ToFloat(32767) < 1.0f);
}

TEST(i16_ida_y_vuelta_exacta) {
    // Redondeo: float -> x32768 -> entero recupera TODOS los valores de 16 bits.
    int bad = 0;
    for (int s = -32768; s <= 32767; ++s) {
        const float f = i16ToFloat(static_cast<std::int16_t>(s));
        if (std::lrintf(f * 32768.0f) != s) ++bad;
    }
    CHECK_EQ(bad, 0);
}

TEST(i24_empaquetado_signo_y_limites) {
    std::vector<std::uint8_t> b;
    put24(b, 0);
    put24(b, 8388607);   // max
    put24(b, -8388608);  // min
    put24(b, -1);
    put24(b, 4194304);   // 0.5
    const auto o = conv(b, SampleFormat::I24, 1, 5, 1);
    CHECK_EQ(o[0], 0.0f);
    CHECK_EQ(o[1], 8388607.0f / 8388608.0f);
    CHECK(o[1] < 1.0f);
    CHECK_EQ(o[2], -1.0f);
    CHECK_EQ(o[3], -1.0f / 8388608.0f);
    CHECK_EQ(o[4], 0.5f);
}

TEST(i24_ida_y_vuelta_completa) {
    int bad = 0;
    for (std::int32_t s = -8388608; s <= 8388607; s += 1) {
        const float f = i24ToFloat(s);
        if (static_cast<std::int32_t>(std::lrintf(f * 8388608.0f)) != s) ++bad;
    }
    CHECK_EQ(bad, 0);
    // readI24 con bytes crudos
    const std::uint8_t neg[3] = {0xFF, 0xFF, 0xFF};
    const std::uint8_t mn[3] = {0x00, 0x00, 0x80};
    const std::uint8_t mx[3] = {0xFF, 0xFF, 0x7F};
    CHECK_EQ(readI24(neg), -1);
    CHECK_EQ(readI24(mn), -8388608);
    CHECK_EQ(readI24(mx), 8388607);
}

TEST(i32_limites_y_redondeo) {
    CHECK_EQ(i32ToFloat(0), 0.0f);
    CHECK_EQ(i32ToFloat(INT32_MIN), -1.0f);
    CHECK_EQ(i32ToFloat(INT32_MAX), 1.0f);  // redondea al float mas cercano, nunca pasa de 1
    CHECK_EQ(i32ToFloat(1 << 30), 0.5f);
    CHECK_EQ(i32ToFloat(-(1 << 30)), -0.5f);
    // Un valor dentro de la precision de float32 es exacto.
    CHECK_EQ(i32ToFloat(256), 256.0f / 2147483648.0f);
    // Monotonia en los extremos
    CHECK(i32ToFloat(INT32_MAX - 1000000) <= 1.0f);
    CHECK(i32ToFloat(INT32_MIN + 1000000) >= -1.0f);
}

TEST(float_pasa_tal_cual) {
    const std::vector<float> in = {0.25f, -0.75f, 1.0f, -1.0f, 0.0f, 0.125f};
    const auto o = conv(bytesOf(in), SampleFormat::F32, 2, 3, 2);
    CHECK(o == in);
    // 2 -> 1 desde float
    const auto m = conv(bytesOf(in), SampleFormat::F32, 2, 3, 1);
    CHECK_EQ(m[0], 0.5f * (0.25f - 0.75f));
    CHECK_EQ(m[1], 0.0f);
    CHECK_EQ(m[2], 0.5f * 0.125f);
}

TEST(mono_a_estereo_duplica) {
    const std::vector<std::int16_t> in = {16384, -16384, 0, -32768};
    const auto o = conv(bytesOf(in), SampleFormat::I16, 1, 4, 2);
    const std::vector<float> exp = {0.5f, 0.5f, -0.5f, -0.5f, 0.0f, 0.0f, -1.0f, -1.0f};
    CHECK(o == exp);
    // float mono -> estereo
    const std::vector<float> fm = {0.3f, -0.6f};
    const auto of = conv(bytesOf(fm), SampleFormat::F32, 1, 2, 2);
    const std::vector<float> expf = {0.3f, 0.3f, -0.6f, -0.6f};
    CHECK(of == expf);
}

TEST(mono_a_mono_y_estereo_a_mono) {
    const std::vector<std::int16_t> mono = {8192, -8192};
    const auto o = conv(bytesOf(mono), SampleFormat::I16, 1, 2, 1);
    CHECK_EQ(o[0], 0.25f);
    CHECK_EQ(o[1], -0.25f);
    const std::vector<std::int16_t> st = {16384, 0, 32767, -32768, 8192, 8192};
    const auto m = conv(bytesOf(st), SampleFormat::I16, 2, 3, 1);
    CHECK_EQ(m[0], 0.25f);
    CHECK_EQ(m[1], 0.5f * (32767.0f / 32768.0f - 1.0f));
    CHECK_EQ(m[2], 0.25f);
}

TEST(cuatro_canales_a_estereo_toma_0_y_1) {
    // 2 frames x 4 canales
    const std::vector<std::int16_t> in = {16384, -16384, 1000, 2000, 8192, 4096, -1, -2};
    const auto o = conv(bytesOf(in), SampleFormat::I16, 4, 2, 2);
    const std::vector<float> exp = {0.5f, -0.5f, 0.25f, 0.125f};
    CHECK(o == exp);
    // 4 canales a mono: media de 0 y 1 (24 bits)
    std::vector<std::uint8_t> b;
    const std::int32_t v24[8] = {4194304, 0, 123, 456, -4194304, -8388608, 7, 8};
    for (auto v : v24) put24(b, v);
    const auto m = conv(b, SampleFormat::I24, 4, 2, 1);
    CHECK_EQ(m[0], 0.25f);
    CHECK_EQ(m[1], 0.5f * (-0.5f + -1.0f));
}

TEST(i32_estereo_y_6_canales) {
    const std::vector<std::int32_t> st = {INT32_MIN, INT32_MAX, 1 << 30, -(1 << 30)};
    const auto o = conv(bytesOf(st), SampleFormat::I32, 2, 2, 2);
    const std::vector<float> exp = {-1.0f, 1.0f, 0.5f, -0.5f};
    CHECK(o == exp);
    const std::vector<std::int32_t> six = {1 << 30, 1 << 29, 9, 9, 9, 9};
    const auto s6 = conv(bytesOf(six), SampleFormat::I32, 6, 1, 2);
    CHECK_EQ(s6[0], 0.5f);
    CHECK_EQ(s6[1], 0.25f);
}

TEST(parametros_invalidos_y_cero_frames) {
    float out[4] = {7, 7, 7, 7};
    const std::int16_t in[2] = {1, 2};
    CHECK(!convertInterleaved(in, SampleFormat::I16, 0, 1, out, 2));
    CHECK(!convertInterleaved(in, SampleFormat::I16, 2, 1, out, 3));
    CHECK(!convertInterleaved(in, SampleFormat::I16, 2, -1, out, 2));
    CHECK(!convertInterleaved(nullptr, SampleFormat::I16, 2, 1, out, 2));
    CHECK_EQ(out[0], 7.0f);
    CHECK(convertInterleaved(in, SampleFormat::I16, 2, 0, out, 2));
    CHECK_EQ(out[0], 7.0f);
    CHECK_EQ(bytesPerSample(SampleFormat::I24), 3);
}

TEST(origen_desalineado) {
    // Un I16 que empieza en un byte impar no debe fallar (memcpy interno).
    std::vector<std::uint8_t> b(1 + 4);
    const std::int16_t v[2] = {16384, -16384};
    std::memcpy(b.data() + 1, v, 4);
    float out[2] = {};
    CHECK(convertInterleaved(b.data() + 1, SampleFormat::I16, 1, 2, out, 1));
    CHECK_EQ(out[0], 0.5f);
    CHECK_EQ(out[1], -0.5f);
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
