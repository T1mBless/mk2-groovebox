// Pruebas de splitMidiStream (portable; compila en Windows y en Android).
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "midi_split.hpp"

using Bytes = std::vector<std::uint8_t>;

// ---------------------------------------------------------------------------
// Mini framework (copia del de core/tests/test_main.cpp)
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

std::string repr(const Bytes& v) {
    std::string s;
    char buf[8];
    for (auto b : v) {
        std::snprintf(buf, sizeof(buf), "%02X ", b);
        s += buf;
    }
    return "[" + s + "]";
}
std::string repr(const std::vector<Bytes>& v) {
    std::string s;
    for (const auto& m : v) s += repr(m) + " ";
    return "{" + s + "}";
}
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

// ---------------------------------------------------------------------------
namespace {

// Alimenta los paquetes en orden con un mismo estado y devuelve los mensajes emitidos.
std::vector<Bytes> run(const std::vector<Bytes>& packets) {
    mk2::MidiSplitState st;
    std::vector<Bytes> out;
    for (const auto& p : packets)
        mk2::splitMidiStream(st, p.data(), p.size(),
                             [&](const std::uint8_t* m, std::size_t n) { out.emplace_back(m, m + n); });
    return out;
}

}  // namespace

TEST(varios_mensajes_en_un_paquete) {
    const auto r = run({{0x90, 60, 100, 0x80, 60, 0, 0xC1, 5, 0xD2, 40, 0xE0, 1, 2}});
    CHECK_EQ(r, (std::vector<Bytes>{{0x90, 60, 100}, {0x80, 60, 0}, {0xC1, 5}, {0xD2, 40}, {0xE0, 1, 2}}));
}

TEST(running_status) {
    const auto r = run({{0x90, 60, 100, 62, 90, 64, 80}});
    CHECK_EQ(r, (std::vector<Bytes>{{0x90, 60, 100}, {0x90, 62, 90}, {0x90, 64, 80}}));
    // Running status que cruza paquetes y mensaje partido entre paquetes.
    const auto r2 = run({{0xB0, 7}, {100, 10}, {20}});
    CHECK_EQ(r2, (std::vector<Bytes>{{0xB0, 7, 100}, {0xB0, 10, 20}}));
    // Running status con mensajes de 2 bytes.
    const auto r3 = run({{0xC0, 1, 2, 3}});
    CHECK_EQ(r3, (std::vector<Bytes>{{0xC0, 1}, {0xC0, 2}, {0xC0, 3}}));
}

TEST(sysex_partido_en_tres_paquetes) {
    const auto r = run({{0xF0, 0x47, 0x7F}, {0x4A, 0x04, 0x00}, {0x01, 0xF7, 0x90, 60, 1}});
    CHECK_EQ(r, (std::vector<Bytes>{{0xF0, 0x47, 0x7F, 0x4A, 0x04, 0x00, 0x01, 0xF7}, {0x90, 60, 1}}));
}

TEST(tiempo_real_intercalado) {
    // F8 dentro de un mensaje de 3 bytes y dentro de un SysEx.
    const auto r = run({{0x90, 0xF8, 60, 0xF8, 100, 0xF0, 1, 0xFE, 2, 0xF7}});
    CHECK_EQ(r, (std::vector<Bytes>{{0xF8}, {0xF8}, {0x90, 60, 100}, {0xFE}, {0xF0, 1, 2, 0xF7}}));
    // No rompe el running status.
    const auto r2 = run({{0x90, 60, 100, 0xF8, 61, 90}});
    CHECK_EQ(r2, (std::vector<Bytes>{{0x90, 60, 100}, {0xF8}, {0x90, 61, 90}}));
}

TEST(basura_antes_del_primer_status) {
    const auto r = run({{1, 2, 3, 0x90, 60, 100}});
    CHECK_EQ(r, (std::vector<Bytes>{{0x90, 60, 100}}));
    // Datos sin running status tras un F7 suelto o sistema común.
    const auto r2 = run({{0xF7, 5, 6, 0xF6, 7, 0x80, 1, 2}});
    CHECK_EQ(r2, (std::vector<Bytes>{{0xF6}, {0x80, 1, 2}}));
}

TEST(system_common_y_sysex_abortado) {
    const auto r = run({{0xF1, 0x10, 0xF2, 1, 2, 0xF3, 5, 0x20, 0x21}});
    CHECK_EQ(r, (std::vector<Bytes>{{0xF1, 0x10}, {0xF2, 1, 2}, {0xF3, 5}}));  // sin running status
    // SysEx interrumpido por un status: se descarta y el nuevo mensaje se entrega.
    const auto r2 = run({{0xF0, 1, 2, 0x90, 60, 100}});
    CHECK_EQ(r2, (std::vector<Bytes>{{0x90, 60, 100}}));
}

TEST(longitudes) {
    CHECK_EQ(mk2::midiMessageLength(0x90), std::size_t(3));
    CHECK_EQ(mk2::midiMessageLength(0xC5), std::size_t(2));
    CHECK_EQ(mk2::midiMessageLength(0xDF), std::size_t(2));
    CHECK_EQ(mk2::midiMessageLength(0xF2), std::size_t(3));
    CHECK_EQ(mk2::midiMessageLength(0xF3), std::size_t(2));
    CHECK_EQ(mk2::midiMessageLength(0xFE), std::size_t(1));
    CHECK_EQ(mk2::midiMessageLength(0x40), std::size_t(0));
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
