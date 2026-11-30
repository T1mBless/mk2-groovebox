// Mini framework de pruebas propio + pruebas de la librería mk2.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "mk2/device.hpp"
#include "mk2/framebuffer.hpp"
#include "mk2/png.hpp"
#include "mk2/protocol.hpp"
#include "mk2/app/mk2play_ui.hpp"
#include "mk2ui.hpp"

using namespace mk2;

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

std::string repr(const Bytes& v) {
    std::string s;
    char buf[8];
    for (auto b : v) {
        std::snprintf(buf, sizeof(buf), "%02X ", b);
        s += buf;
    }
    return "[" + s + "]";
}
template <typename T>
std::string repr(const T& v) {
    return std::to_string(static_cast<long long>(v));
}

}  // namespace

#define TEST(name)                          \
    static void name();                     \
    static Registrar reg_##name(#name, name); \
    static void name()

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            ++g_failures;                                                        \
            std::fprintf(stderr, "%s:%d: CHECK fallo: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                        \
    } while (0)

#define CHECK_EQ(a, b)                                                                     \
    do {                                                                                   \
        const auto& va_ = (a);                                                             \
        const auto& vb_ = (b);                                                             \
        if (!(va_ == vb_)) {                                                               \
            ++g_failures;                                                                  \
            std::fprintf(stderr, "%s:%d: CHECK_EQ fallo: %s == %s\n  izq: %s\n  der: %s\n", \
                         __FILE__, __LINE__, #a, #b, repr(va_).c_str(), repr(vb_).c_str()); \
        }                                                                                  \
    } while (0)

// ---------------------------------------------------------------------------
// Utilidades de test
// ---------------------------------------------------------------------------
namespace {

bool sysex7(const Bytes& m) {
    if (m.size() < 2 || m.front() != 0xF0 || m.back() != 0xF7) return false;
    for (std::size_t i = 1; i + 1 < m.size(); ++i)
        if (m[i] >= 0x80) return false;
    return true;
}

std::uint32_t refCrc32(const std::uint8_t* d, std::size_t n) {  // bit a bit, independiente de la tabla
    std::uint32_t c = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < n; ++i) {
        c ^= d[i];
        for (int k = 0; k < 8; ++k) c = (c & 1) ? (c >> 1) ^ 0xEDB88320u : (c >> 1);
    }
    return ~c;
}

std::uint32_t be32(const std::uint8_t* p) {
    return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) | p[3];
}

// Inflador propio de prueba: zlib con bloques stored y Huffman fijo.
// `used` = bytes consumidos del flujo zlib sin contar el Adler-32.
bool inflateZlib(const Bytes& z, Bytes& out, std::size_t& used) {
    static const int lenBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                    31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const int lenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                     2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const int distBase[30] = {1,    2,    3,    4,    5,    7,    9,    13,   17,   25,
                                     33,   49,   65,   97,   129,  193,  257,  385,  513,  769,
                                     1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const int distExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6,
                                      6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    if (z.size() < 6 || (z[0] & 0x0F) != 8 || ((z[0] * 256 + z[1]) % 31) != 0) return false;
    std::size_t bytePos = 2;
    int bitPos = 0;
    bool eof = false;
    auto bit = [&]() -> int {
        if (bytePos >= z.size()) {
            eof = true;
            return 0;
        }
        const int b = (z[bytePos] >> bitPos) & 1;
        if (++bitPos == 8) {
            bitPos = 0;
            ++bytePos;
        }
        return b;
    };
    auto bits = [&](int n) {  // LSB primero
        int v = 0;
        for (int i = 0; i < n; ++i) v |= bit() << i;
        return v;
    };
    auto codeBits = [&](int n) {  // código Huffman: MSB primero
        int v = 0;
        for (int i = 0; i < n; ++i) v = (v << 1) | bit();
        return v;
    };
    out.clear();
    bool fin = false;
    while (!fin && !eof) {
        fin = bit();
        const int type = bits(2);
        if (type == 0) {
            if (bitPos) {
                bitPos = 0;
                ++bytePos;
            }
            if (bytePos + 4 > z.size()) return false;
            const unsigned n = z[bytePos] | (z[bytePos + 1] << 8);
            const unsigned nn = z[bytePos + 2] | (z[bytePos + 3] << 8);
            if ((n ^ 0xFFFFu) != nn) return false;
            bytePos += 4;
            if (bytePos + n > z.size()) return false;
            out.insert(out.end(), z.begin() + long(bytePos), z.begin() + long(bytePos + n));
            bytePos += n;
        } else if (type == 1) {
            for (;;) {
                int code = codeBits(7), sym;
                if (code <= 0x17) {
                    sym = 256 + code;
                } else {
                    code = (code << 1) | bit();
                    if (code >= 0x30 && code <= 0xBF) sym = code - 0x30;
                    else if (code >= 0xC0 && code <= 0xC7) sym = 280 + code - 0xC0;
                    else {
                        code = (code << 1) | bit();
                        if (code < 0x190 || code > 0x1FF) return false;
                        sym = 144 + code - 0x190;
                    }
                }
                if (eof) return false;
                if (sym < 256) {
                    out.push_back(std::uint8_t(sym));
                } else if (sym == 256) {
                    break;
                } else {
                    const int li = sym - 257;
                    if (li > 28) return false;
                    const int len = lenBase[li] + bits(lenExtra[li]);
                    const int di = codeBits(5);
                    if (di > 29) return false;
                    const std::size_t dist = std::size_t(distBase[di] + bits(distExtra[di]));
                    if (dist > out.size()) return false;
                    for (int i = 0; i < len; ++i) out.push_back(out[out.size() - dist]);
                }
            }
        } else {
            return false;
        }
    }
    if (eof) return false;
    if (bitPos) ++bytePos;
    used = bytePos;
    return true;
}

struct PngInfo {
    bool ok = false;
    int w = 0, h = 0;
    Bytes ihdr;
    Bytes raw;  // datos descomprimidos (zlib stored)
    bool adlerOk = false;
    bool crcOk = true;
    bool endsWithIend = false;
};

PngInfo parsePng(const Bytes& png) {
    PngInfo info;
    static const std::uint8_t sig[8] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    if (png.size() < 8 || !std::equal(sig, sig + 8, png.begin())) return info;
    std::size_t pos = 8;
    Bytes idat;
    while (pos + 12 <= png.size()) {
        const std::uint32_t len = be32(&png[pos]);
        if (pos + 12 + len > png.size()) return info;
        const std::uint32_t crc = be32(&png[pos + 8 + len]);
        if (crc != refCrc32(&png[pos + 4], 4 + len)) info.crcOk = false;
        const std::string type(reinterpret_cast<const char*>(&png[pos + 4]), 4);
        if (type == "IHDR") info.ihdr.assign(png.begin() + long(pos + 8), png.begin() + long(pos + 8 + len));
        if (type == "IDAT") idat.insert(idat.end(), png.begin() + long(pos + 8), png.begin() + long(pos + 8 + len));
        if (type == "IEND") info.endsWithIend = (pos + 12 + len == png.size());
        pos += 12 + len;
    }
    if (info.ihdr.size() != 13) return info;
    info.w = int(be32(&info.ihdr[0]));
    info.h = int(be32(&info.ihdr[4]));
    std::size_t used = 0;
    if (!inflateZlib(idat, info.raw, used)) return info;
    if (used + 4 != idat.size()) return info;
    std::uint32_t a = 1, b = 0;
    for (auto v : info.raw) {
        a = (a + v) % 65521u;
        b = (b + a) % 65521u;
    }
    info.adlerOk = be32(&idat[used]) == ((b << 16) | a);
    info.ok = true;
    return info;
}

// Desfiltrado PNG (RGB 8 bits). Devuelve w*h*3 bytes o vacío si hay error.
Bytes unfilter(const PngInfo& info) {
    const std::size_t rb = std::size_t(info.w) * 3;
    if (info.raw.size() != std::size_t(info.h) * (rb + 1)) return {};
    Bytes out(std::size_t(info.h) * rb);
    for (int y = 0; y < info.h; ++y) {
        const std::uint8_t* src = &info.raw[std::size_t(y) * (rb + 1)];
        const int f = src[0];
        std::uint8_t* cur = &out[std::size_t(y) * rb];
        const std::uint8_t* prv = y ? cur - rb : nullptr;
        for (std::size_t x = 0; x < rb; ++x) {
            const int a = x >= 3 ? cur[x - 3] : 0;
            const int b = prv ? prv[x] : 0;
            const int c = (prv && x >= 3) ? prv[x - 3] : 0;
            int pred = 0;
            switch (f) {
                case 0: break;
                case 1: pred = a; break;
                case 2: pred = b; break;
                case 3: pred = (a + b) >> 1; break;
                case 4: {
                    const int p = a + b - c;
                    const int pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
                    pred = (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c);
                    break;
                }
                default: return {};
            }
            cur[x] = std::uint8_t(src[1 + x] + pred);
        }
    }
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------
// Pruebas
// ---------------------------------------------------------------------------
TEST(pack7_vector) {
    const Bytes in = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    const Bytes want = {0x01, 0x09, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x00, 0x0A};
    CHECK_EQ(pack7(in), want);
}

TEST(pack7_roundtrip) {
    std::uint32_t s = 12345;
    for (int n = 0; n <= 100; ++n) {
        Bytes d;
        for (int i = 0; i < n; ++i) {
            s = s * 1664525u + 1013904223u;
            d.push_back(static_cast<std::uint8_t>(s >> 24));
        }
        const Bytes p = pack7(d);
        CHECK_EQ(p.size(), std::size_t(n + (n + 6) / 7));
        CHECK_EQ(unpack7(p), d);
    }
}

TEST(len7_vectors) {
    CHECK_EQ(len7(1151), (Bytes{0x08, 0x7F}));
    CHECK_EQ(len7(4), (Bytes{0x00, 0x04}));
    CHECK_EQ(len7(64), (Bytes{0x00, 0x40}));
}

TEST(pad_messages) {
    CHECK_EQ(padColorMsg(0, 127, 0, 0),
             (Bytes{0xF0, 0x47, 0x47, 0x4A, 0x65, 0x00, 0x04, 0x00, 0x7F, 0x00, 0x00, 0xF7}));
    std::vector<PadRgb> v;
    for (int i = 0; i < 16; ++i)
        v.push_back({std::uint8_t(i), std::uint8_t(i * 8), std::uint8_t(127 - i), std::uint8_t(i)});
    const Bytes m = padColorsMsg(v);
    CHECK_EQ(m.size(), std::size_t(5 + 2 + 64 + 1));
    CHECK_EQ(m[5], std::uint8_t(0x00));
    CHECK_EQ(m[6], std::uint8_t(0x40));
    CHECK(sysex7(m));
    CHECK(sysex7(padColorMsg(15, 999, -5, 127)));  // se recortan
}

TEST(lcd_meta_vector) {
    const Bytes meta = {0x20, 0x00, 0x00, 0x00, 0x00, 1000 & 0xFF, (1000 >> 8) & 0xFF};
    CHECK_EQ(pack7(meta), (Bytes{0x20, 0x20, 0x00, 0x00, 0x00, 0x00, 0x68, 0x03}));
}

TEST(button_led_msg) {
    CHECK_EQ(buttonLedMsg(Button::PLAY, 2), (Bytes{0xB0, 82, 2}));
    CHECK_EQ(ccMsg(0, 57, 127), (Bytes{0xB0, 57, 127}));
}

TEST(decode_button_vs_pad) {
    const std::uint8_t b[] = {0x90, 37, 127};
    Event e = decode(b, 3);
    CHECK(e.kind == EventKind::Button);
    CHECK(e.button == Button::BANK_CG);
    CHECK(e.pressed);

    const std::uint8_t bo[] = {0x80, 37, 0};
    e = decode(bo, 3);
    CHECK(e.kind == EventKind::Button);
    CHECK(!e.pressed);

    const std::uint8_t p[] = {0x99, 37, 100};
    e = decode(p, 3);
    CHECK(e.kind == EventKind::Pad);
    CHECK_EQ(e.pad, 0);
    CHECK_EQ(e.value, 100);
    CHECK(e.pressed);

    const std::uint8_t p15[] = {0x99, 53, 1};
    e = decode(p15, 3);
    CHECK_EQ(e.pad, 15);

    const std::uint8_t po[] = {0x89, 36, 0};
    e = decode(po, 3);
    CHECK(e.kind == EventKind::Pad);
    CHECK_EQ(e.pad, 1);
    CHECK(!e.pressed);
}

TEST(decode_pressure_jog_unknown) {
    const std::uint8_t pt[] = {0xA9, 36, 50};
    Event e = decode(pt, 3);
    CHECK(e.kind == EventKind::PadPressure);
    CHECK_EQ(e.pad, 1);
    CHECK_EQ(e.value, 50);

    const std::uint8_t cp[] = {0xD9, 40};
    e = decode(cp, 2);
    CHECK(e.kind == EventKind::ChannelPressure);
    CHECK_EQ(e.value, 40);

    const std::uint8_t j1[] = {0xB0, 100, 1};
    const std::uint8_t j2[] = {0xB0, 100, 127};
    CHECK_EQ(decode(j1, 3).delta, 1);
    CHECK(decode(j1, 3).kind == EventKind::Jog);
    CHECK_EQ(decode(j2, 3).delta, -1);

    const std::uint8_t u1[] = {0xE0, 0, 64};
    const std::uint8_t u2[] = {0x90, 1, 100};      // nota de botón desconocida
    const std::uint8_t u3[] = {0x99, 1, 100};      // nota de pad desconocida
    const std::uint8_t u4[] = {0xB0, 7, 100};      // CC desconocido
    const std::uint8_t u5[] = {0xFE};              // active sensing
    CHECK(decode(u1, 3).kind == EventKind::Unknown);
    CHECK(decode(u2, 3).kind == EventKind::Unknown);
    CHECK(decode(u3, 3).kind == EventKind::Unknown);
    CHECK(decode(u4, 3).kind == EventKind::Unknown);
    CHECK(decode(u5, 1).kind == EventKind::Unknown);
    CHECK(decode(nullptr, 0).kind == EventKind::Unknown);
}

TEST(strip_tracker) {
    StripTracker t;
    const int seq[][2] = {{33, 127}, {34, 127}, {33, 126}, {34, 115}, {33, 125}, {34, 34}};
    std::vector<int> got;
    for (const auto& s : seq) {
        const std::uint8_t m[] = {0xB0, std::uint8_t(s[0]), std::uint8_t(s[1])};
        if (auto p = t.feed(decode(m, 3))) got.push_back(*p);
    }
    CHECK_EQ(got.size(), std::size_t(3));
    if (got.size() == 3) {
        CHECK_EQ(got[0], 16383);
        CHECK_EQ(got[1], 16243);
        CHECK_EQ(got[2], 16034);
    }
}

TEST(button_table) {
    CHECK_EQ(static_cast<int>(Button::JOG_PRESS), 111);
    CHECK_EQ(static_cast<int>(Button::TOUCH_STRIP_TOUCH), 78);
    for (Button b : allButtons()) {
        auto r = buttonFromNote(static_cast<std::uint8_t>(b));
        CHECK(r.has_value() && *r == b);
    }
    CHECK_EQ(allButtons().size(), std::size_t(41));
}

TEST(png_structure) {
    const int w = 60, h = 60;
    std::vector<std::uint8_t> rgb(std::size_t(w) * h * 3);
    for (std::size_t i = 0; i < rgb.size(); ++i) rgb[i] = std::uint8_t(i * 7 + (i >> 3));
    const Bytes png = encodePngRgb(w, h, rgb.data(), w * 3, PngCompression::Stored);
    CHECK_EQ(png.size(), std::size_t(10928));
    const PngInfo info = parsePng(png);
    CHECK(info.ok);
    CHECK(info.crcOk);
    CHECK(info.adlerOk);
    CHECK(info.endsWithIend);
    CHECK_EQ(info.w, w);
    CHECK_EQ(info.h, h);
    if (info.ihdr.size() == 13) {
        CHECK_EQ(info.ihdr[8], std::uint8_t(8));   // profundidad
        CHECK_EQ(info.ihdr[9], std::uint8_t(2));   // RGB
        CHECK_EQ(info.ihdr[10], std::uint8_t(0));
        CHECK_EQ(info.ihdr[11], std::uint8_t(0));
        CHECK_EQ(info.ihdr[12], std::uint8_t(0));
    }
    // El contenido descomprimido es filtro 0 + fila.
    CHECK_EQ(info.raw.size(), std::size_t(h) * (1 + w * 3));
    bool same = info.raw.size() == std::size_t(h) * (1 + w * 3);
    for (int y = 0; same && y < h; ++y) {
        const std::size_t o = std::size_t(y) * (1 + w * 3);
        if (info.raw[o] != 0) same = false;
        for (int x = 0; x < w * 3; ++x)
            if (info.raw[o + 1 + std::size_t(x)] != rgb[std::size_t(y) * w * 3 + std::size_t(x)]) same = false;
    }
    CHECK(same);
}

TEST(png_multiblock_and_stride) {
    // > 65535 bytes crudos: obliga a varios bloques stored. Con stride mayor que w*3.
    const int w = 200, h = 150, stride = w * 3 + 10;
    std::vector<std::uint8_t> buf(std::size_t(stride) * h, 0xAB);
    const Bytes png = encodePngRgb(w, h, buf.data(), stride, PngCompression::Stored);
    const PngInfo info = parsePng(png);
    CHECK(info.ok);
    CHECK(info.crcOk);
    CHECK(info.adlerOk);
    CHECK_EQ(info.raw.size(), std::size_t(h) * (1 + w * 3));
    CHECK(encodePngRgb(0, 10, buf.data(), 30).empty());
    // Deflate con stride mayor: roundtrip exacto
    const Bytes pd = encodePngRgb(w, h, buf.data(), stride);
    const PngInfo di = parsePng(pd);
    CHECK(di.ok && di.crcOk && di.adlerOk);
    const Bytes px = unfilter(di);
    bool same = px.size() == std::size_t(w) * h * 3;
    for (std::size_t i = 0; same && i < px.size(); ++i)
        if (px[i] != 0xAB) same = false;
    CHECK(same);
    CHECK(pd.size() < 2000);  // contenido constante: debe comprimir muchísimo
}

static Framebuffer makeTestFrame() {
    Framebuffer fb;
    fb.clear({10, 10, 40});
    fb.fillRect(5, 5, 50, 30, {220, 40, 40});
    fb.fillRect(70, 10, 40, 40, {40, 200, 40});
    fb.fillRect(125, 50, 30, 25, {250, 230, 30});
    fb.drawRect(0, 0, 160, 80, {255, 255, 255});
    fb.hline(0, 40, 160, {128, 128, 128});
    fb.vline(80, 0, 80, {128, 128, 128});
    fb.drawText(8, 8, "MK2 DEMO 0123", {255, 255, 255}, 1);
    fb.drawText(8, 50, "Hello, World! ~{}", {0, 255, 255}, 1);
    fb.drawText(20, 20, "PAD 7", {255, 255, 0}, 3);
    return fb;
}

TEST(framebuffer_lcd_messages) {
    const Framebuffer fb = makeTestFrame();
    const auto msgs = fb.toLcdMessages();
    CHECK_EQ(msgs.size(), std::size_t(6));
    const int expW[6] = {60, 60, 60, 60, 40, 40};
    const int expH[6] = {60, 20, 60, 20, 60, 20};
    for (std::size_t i = 0; i < msgs.size() && i < 6; ++i) {
        const Bytes& m = msgs[i];
        CHECK(sysex7(m));
        CHECK(m.size() > 8 && m[0] == 0xF0 && m[1] == 0x47 && m[2] == 0x7F && m[3] == 0x4A && m[4] == 0x04);
        const std::size_t declared = (std::size_t(m[5]) << 7) | m[6];
        CHECK_EQ(declared, m.size() - 8);
        CHECK(declared < 16384);
        const Bytes un = unpack7(m.data() + 7, m.size() - 8);
        CHECK(un.size() > 7);
        CHECK_EQ(un[0], std::uint8_t(0x20));
        CHECK_EQ(int(un[1]), kLcdChunks[i].x1);
        CHECK_EQ(int(un[3]), kLcdChunks[i].y1);
        const std::size_t P = un[5] | (std::size_t(un[6]) << 8);
        CHECK_EQ(P, un.size() - 7);
        const Bytes png(un.begin() + 7, un.end());
        const PngInfo info = parsePng(png);
        CHECK(info.ok && info.crcOk && info.adlerOk);
        CHECK_EQ(info.w, expW[i]);
        CHECK_EQ(info.h, expH[i]);
    }
}

TEST(framebuffer_primitives) {
    Framebuffer fb;
    fb.setPixel(-1, 0, {1, 2, 3});  // ignorado
    fb.setPixel(3, 4, {1, 2, 3});
    const std::size_t i = (4 * 160 + 3) * 3;
    CHECK_EQ(fb.data()[i], std::uint8_t(1));
    CHECK_EQ(fb.data()[i + 2], std::uint8_t(3));
    fb.fillRect(-10, -10, 1000, 1000, {9, 9, 9});  // recorta sin romper
    CHECK_EQ(fb.data()[0], std::uint8_t(9));
    CHECK_EQ(Framebuffer::textWidth("", 1), 0);
    CHECK_EQ(Framebuffer::textWidth("AB", 1), 11);
    CHECK_EQ(Framebuffer::textWidth("AB", 2), 22);
    Framebuffer a;
    a.drawText(0, 0, "I", {255, 255, 255});
    CHECK_EQ(a.data()[(0 * 160 + 2) * 3], std::uint8_t(255));  // 'I' fila 0 = 0x0E -> columnas 1..3
    CHECK_EQ(a.data()[(0 * 160 + 0) * 3], std::uint8_t(0));
}

static Framebuffer makeContent(int kind) {
    Framebuffer fb;
    if (kind == 0) {
        fb.clear({0, 0, 0});
    } else if (kind == 1) {
        fb = makeTestFrame();
    } else if (kind == 2) {  // degradado
        for (int y = 0; y < 80; ++y)
            for (int x = 0; x < 160; ++x)
                fb.setPixel(x, y, {std::uint8_t(x * 255 / 159), std::uint8_t(y * 255 / 79),
                                   std::uint8_t((x + y) & 0xFF)});
    } else {  // ruido pseudoaleatorio
        std::uint32_t s = 987654321u;
        for (int y = 0; y < 80; ++y)
            for (int x = 0; x < 160; ++x) {
                s = s * 1664525u + 1013904223u;
                fb.setPixel(x, y, {std::uint8_t(s >> 24), std::uint8_t(s >> 16), std::uint8_t(s >> 8)});
            }
    }
    return fb;
}

static void checkSlotFits(const mk2ui::Slot& s) {
    const int w = Framebuffer::textWidth(s.text, s.scale);
    if (s.x < 0 || s.x + w > kLcdWidth || s.y < 0 || s.y + 7 * s.scale > kLcdHeight)
        std::fprintf(stderr, "  no cabe: \"%s\" x=%d w=%d y=%d scale=%d\n", s.text.c_str(), s.x, w, s.y, s.scale);
    CHECK(s.x >= 0);
    CHECK(s.x + w <= kLcdWidth);
    CHECK(s.y >= 0);
    CHECK(s.y + 7 * s.scale <= kLcdHeight);
}

TEST(ui_layout_worst_cases_fit) {
    using namespace mk2ui;
    checkSlotFits(titleSlot());
    checkSlotFits(splashSlot());
    int worstPadW = 0;
    for (int pad = -1; pad < 16; ++pad) {
        const Slot s = padSlot(pad);
        checkSlotFits(s);
        worstPadW = std::max(worstPadW, Framebuffer::textWidth(s.text, s.scale));
    }
    for (int vel = 0; vel <= 127; ++vel) {
        const Slot v = velSlot(vel);
        checkSlotFits(v);
        // PAD (izquierda) y VEL (derecha) no se pisan, con al menos 4 px de hueco.
        CHECK(kMargin + worstPadW + 4 <= v.x);
        // Misma banda vertical: VEL queda dentro de la altura de PAD.
        CHECK(v.y >= kPadY && v.y + 7 * v.scale <= kPadY + 7 * kPadScale);
    }
    for (int jog : {0, 9, 64, 99, 127}) checkSlotFits(jogSlot(jog));
    checkSlotFits(jogSlot(-127));  // por si algún día se permite negativo
    // Las filas no se solapan verticalmente.
    CHECK(kTitleY + 7 * kTitleScale < kPadY);
    CHECK(kPadY + 7 * kPadScale < kVelBarY);
    CHECK(kVelBarY + kVelBarH < kJogY);
    CHECK(kJogY + 7 * kJogScale < kStripBarY);
    CHECK(kStripBarY + kStripBarH <= kLcdHeight);
    // La UI completa en el peor caso se codifica y cabe en el límite del LCD.
    UiState ui;
    ui.lastPad = 15;
    ui.lastVel = 127;
    ui.jog = 127;
    ui.strip = kStripMax;
    Framebuffer fb;
    drawUi(fb, ui);
    for (const auto& m : fb.toLcdMessages()) CHECK(m.size() <= kLcdMaxSysexSafe);
}

static bool rectsOverlap(const mk2playui::Rect& a, const mk2playui::Rect& b) {
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

static void checkRectFits(const mk2playui::Rect& r) {
    CHECK(r.x >= 0);
    CHECK(r.y >= 0);
    CHECK(r.x + r.w <= kLcdWidth);
    CHECK(r.y + r.h <= kLcdHeight);
}

TEST(mk2play_ui_layout_worst_cases) {
    using namespace mk2playui;
    const std::string longName =
        "un_nombre_de_sample_extremadamente_largo_para_el_lcd_WWWWWWWWWWWWWWWWWWWW.wav";
    const std::string utf8Name = "cafÃ©_æ¥æ¬_kick";
    const std::string longMsg = "UN MENSAJE TEMPORAL MUY LARGO QUE NO CABE EN EL LCD DE 160 PIXELES";
    // El texto recortado cabe y termina en "..." cuando se recorta; banco/pad y velocity siempre se ven.
    for (const std::string& n : {longName, utf8Name, std::string("kick"), std::string()}) {
        for (int bank : {0, 7}) {
            const Slot s = infoSlot(bank, 15, n, 127);
            CHECK(Framebuffer::textWidth(s.text, s.scale) <= kInfoMaxW);
            checkRectFits(slotRect(s));
            CHECK(s.text.size() > 4 && s.text.compare(s.text.size() - 5, 5, " v127") == 0);
        }
    }
    {
        const Slot s = infoSlot(7, 15, longName, 127);
        CHECK(s.text.find("... v127") != std::string::npos);
    }
    CHECK(infoSlot(0, 6, "snare", 96).text == "A7 snare v96");
    CHECK(infoSlot(1, -1, "x", 0).text == "B-");
    {
        const Slot m = messageSlot(longMsg);
        CHECK(Framebuffer::textWidth(m.text, m.scale) <= kInfoMaxW);
        checkRectFits(slotRect(m));
        CHECK(messageSlot("LEN 4 BARS").text == "LEN 4 BARS");
    }

    // Textos concretos
    CHECK(bpmSlot(90.0).text == "90.0");
    CHECK(bpmSlot(300.0).text == "300.0");
    CHECK(stateSlot(mk2::Transport::CountIn, 4).text == "CNT 4");
    CHECK(stateSlot(mk2::Transport::Recording, 0).text == "REC");
    CHECK(posSlot(8, 4).text == "8.4");
    CHECK(lenSlot(8).text == "/8");
    CHECK(quantSlot(true, mk2::Grid::Q32T).text == "Q 1/32T");
    CHECK(quantSlot(false, mk2::Grid::Q32T).text == "Q OFF");
    CHECK(flagsSlot(true, mk2::ClickMode::Always).text == "RPT CLK");
    CHECK(flagsSlot(true, mk2::ClickMode::RecOnly).text == "RPT CLK R");
    CHECK(flagsSlot(false, mk2::ClickMode::RecOnly).text == "CLK R");
    CHECK(flagsSlot(false, mk2::ClickMode::Off).text.empty());
    CHECK(volSlot(-40).text == "VOL -40dB");
    CHECK(cpuSlot(100).text == "CPU 100%");
    CHECK(voxSlot(32).text == "VOX 32");
    CHECK(progressPx(0, 7680) == 0);
    CHECK(progressPx(3840, 7680) == kBarW / 2);
    CHECK(progressPx(7679, 7680) <= kBarW);

    // Peor caso de cada texto; ninguno se solapa con otro. Variantes alternativas entre sí:
    // estado de transporte, fila 3 (info o mensaje) y fila 4 (VOL o AUDIO OFF).
    std::vector<Slot> states;
    for (auto t : {mk2::Transport::Stopped, mk2::Transport::CountIn, mk2::Transport::Playing,
                   mk2::Transport::Recording})
        states.push_back(stateSlot(t, 4));
    std::vector<Slot> infos = {infoSlot(7, 15, longName, 127), infoSlot(0, 0, "kick", 1), infoSlot(3, -1, "", 0),
                               messageSlot(longMsg), messageSlot("UNDO")};
    std::vector<Slot> vols = {volSlot(-40), volSlot(-6), volSlot(0), volSlot(6), audioOffSlot()};
    int combos = 0;
    for (const Slot& st : states)
        for (const Slot& in : infos)
            for (const Slot& v : vols) {
                std::vector<Rect> all = {slotRect(bpmSlot(300.0)),
                                         slotRect(st),
                                         slotRect(posSlot(8, 4)),
                                         slotRect(lenSlot(8)),
                                         slotRect(quantSlot(true, mk2::Grid::Q32T)),
                                         slotRect(flagsSlot(true, mk2::ClickMode::RecOnly)),
                                         progressRect(),
                                         slotRect(in),
                                         slotRect(v),
                                         slotRect(voxSlot(32)),
                                         slotRect(cpuSlot(100)),
                                         meterRect(0),
                                         meterRect(1),
                                         slotRect(clipSlot())};
                for (const Rect& r : all) checkRectFits(r);
                for (size_t a2 = 0; a2 < all.size(); ++a2)
                    for (size_t b2 = a2 + 1; b2 < all.size(); ++b2) CHECK(!rectsOverlap(all[a2], all[b2]));
                ++combos;
            }
    CHECK(combos == 4 * 5 * 5);
    checkRectFits(slotRect(splashSlot()));

    // Frame del peor caso completo (todo encendido) y variantes.
    UiState ui;
    ui.transport = mk2::Transport::CountIn;
    ui.tempo = 300.0;
    ui.countInBeat = 4;
    ui.bar = 8;
    ui.beat = 4;
    ui.lengthBars = 8;
    ui.progressPx = kBarW;
    ui.quantize = true;
    ui.quantGrid = mk2::Grid::Q32T;
    ui.repeat = true;
    ui.click = mk2::ClickMode::RecOnly;
    ui.bank = 7;
    ui.voices = 32;
    ui.cpu = 100;
    ui.lastPad = 15;
    ui.lastVel = 127;
    ui.name = longName;
    ui.volDb = -40;
    ui.meterL = 1.0f;
    ui.meterR = 0.5f;
    ui.clip = true;
    Framebuffer fb;
    drawUi(fb, ui);
    for (const auto& m : fb.toLcdMessages()) CHECK(m.size() <= kLcdMaxSysexSafe);
    ui.message = longMsg;
    ui.transport = mk2::Transport::Recording;
    ui.progressPx = kBarW / 3;
    drawUi(fb, ui);
    for (const auto& m : fb.toLcdMessages()) CHECK(m.size() <= kLcdMaxSysexSafe);
    ui.audioOff = true;
    ui.message.clear();
    ui.name = utf8Name;
    drawUi(fb, ui);
    for (const auto& m : fb.toLcdMessages()) CHECK(m.size() <= kLcdMaxSysexSafe);
    drawSplash(fb);
    for (const auto& m : fb.toLcdMessages()) CHECK(m.size() <= kLcdMaxSysexSafe);

    // sameView distingue lo visible y no lo invisible.
    UiState a, b2;
    CHECK(sameView(a, b2));
    b2.tempo = 90.04;
    CHECK(sameView(a, b2));
    b2.tempo = 92.0;
    CHECK(!sameView(a, b2));
    b2 = a;
    b2.message = "UNDO";
    CHECK(!sameView(a, b2));
}

TEST(png_roundtrip_framebuffer_chunks) {
    const char* names[4] = {"negro", "ui", "degradado", "ruido"};
    for (int kind = 0; kind < 4; ++kind) {
        const Framebuffer fb = makeContent(kind);
        for (const LcdRect& r : kLcdChunks) {
            const int w = r.x2 - r.x1, h = r.y2 - r.y1;
            const std::uint8_t* start = fb.data() + (std::size_t(r.y1) * 160 + std::size_t(r.x1)) * 3;
            for (PngCompression c : {PngCompression::Deflate, PngCompression::Stored}) {
                const Bytes png = encodePngRgb(w, h, start, 160 * 3, c);
                const PngInfo info = parsePng(png);
                CHECK(info.ok && info.crcOk && info.adlerOk);
                const Bytes px = unfilter(info);
                bool same = px.size() == std::size_t(w) * h * 3;
                for (int y = 0; same && y < h; ++y)
                    if (std::memcmp(&px[std::size_t(y) * w * 3], start + std::size_t(y) * 160 * 3,
                                    std::size_t(w) * 3) != 0)
                        same = false;
                if (!same) std::fprintf(stderr, "  roundtrip distinto: contenido %s\n", names[kind]);
                CHECK(same);
            }
        }
    }
}

TEST(deflate_sizes_and_timing) {
    // Frame de UI típico: todos los SysEx < 2000 B.
    const Framebuffer ui = makeTestFrame();
    const auto msgs = ui.toLcdMessages();
    CHECK_EQ(msgs.size(), std::size_t(6));
    for (const auto& m : msgs) {
        CHECK(m.size() < 2000);
        std::printf("  ui trozo: %zu bytes\n", m.size());
    }
    {  // Misma pantalla de inicio que la demo
        Framebuffer sp;
        mk2ui::drawSplash(sp);
        for (const auto& m : sp.toLcdMessages()) std::printf("  splash trozo: %zu bytes\n", m.size());
    }
    // Negro: mínimo. Ruido: nunca peor que stored (+ margen de cabeceras).
    for (const auto& m : makeContent(0).toLcdMessages()) CHECK(m.size() < 400);
    const auto noise = makeContent(3).toLcdMessages();
    CHECK_EQ(noise.size(), std::size_t(6));
    if (noise.size() == 6) CHECK(noise[0].size() <= 12506 + 16);

    using Clock = std::chrono::steady_clock;
    for (int kind : {1, 2, 3}) {
        const Framebuffer fb = makeContent(kind);
        const int iters = 20;
        const auto t0 = Clock::now();
        std::size_t total = 0;
        for (int i = 0; i < iters; ++i)
            for (const auto& m : fb.toLcdMessages()) total += m.size();
        const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count() / iters;
        std::printf("  codificacion frame (contenido %d): %.2f ms (media de %d), %zu B/frame\n", kind, ms, iters,
                    total / std::size_t(iters));
    }
}

TEST(write_lcd_test_syx) {
    const Framebuffer fb = makeTestFrame();
    {
        std::ofstream rgb(std::string(MK2_TEST_OUT_DIR) + "/lcd_test.rgb", std::ios::binary);
        CHECK(rgb.good());
        rgb.write(reinterpret_cast<const char*>(fb.data()), 160 * 80 * 3);
    }
    const auto msgs = fb.toLcdMessages();
    CHECK_EQ(msgs.size(), std::size_t(6));
    const std::string path = std::string(MK2_TEST_OUT_DIR) + "/lcd_test.syx";
    std::ofstream f(path, std::ios::binary);
    CHECK(f.good());
    for (const auto& m : msgs) {
        f.write(reinterpret_cast<const char*>(m.data()), std::streamsize(m.size()));
        std::printf("  trozo: %zu bytes\n", m.size());
    }
}

namespace {
class FakeTransport : public MidiTransport {
public:
    bool open(std::string_view) override { return true; }
    void close() override {}
    bool isOpen() const override { return true; }
    bool sendShort(std::uint8_t a, std::uint8_t b, std::uint8_t c) override {
        shorts.push_back({a, b, c});
        return true;
    }
    bool sendSysex(const std::vector<std::uint8_t>& m) override {
        sysex.push_back(m);
        return true;
    }
    void setReceiver(Receiver r) override { rx = std::move(r); }
    std::string lastError() const override { return {}; }
    Receiver rx;
    std::vector<Bytes> shorts, sysex;
};
}  // namespace

TEST(device_with_fake_transport) {
    FakeTransport t;
    std::vector<Event> evs;
    {
        Device d(t);
        d.onEvent([&](const Event& e) { evs.push_back(e); });
        const std::uint8_t seq[][3] = {{0xB0, 33, 126}, {0xB0, 34, 115}, {0x99, 36, 90}, {0xB0, 100, 127}};
        for (const auto& m : seq) t.rx(m, 3);
        CHECK_EQ(evs.size(), std::size_t(3));  // strip (1) + pad + jog
        if (evs.size() == 3) {
            CHECK(evs[0].kind == EventKind::Strip);
            CHECK_EQ(evs[0].pos14, 16243);
            CHECK(evs[1].kind == EventKind::Pad);
            CHECK(evs[2].kind == EventKind::Jog);
        }
        CHECK(d.setPad(3, 1, 2, 3));
        CHECK(d.allPadsOff());
        CHECK(d.setButtonLed(Button::PLAY, 2));
        CHECK(d.setStripBar(4));
        CHECK(d.showFrame(makeTestFrame()));
        CHECK_EQ(t.sysex.size(), std::size_t(2 + 6));
        CHECK_EQ(t.sysex[1].size(), std::size_t(72));
        {
            const LcdFrameStats st = d.lastFrameStats();
            CHECK_EQ(st.skipped, 0);
            CHECK_EQ(st.quantized, 0);
            for (auto b : st.sysexBytes) CHECK(b > 0 && b <= kLcdMaxSysexSafe);
        }
        CHECK_EQ(t.shorts.size(), std::size_t(1 + 9));
        CHECK(!d.setStripLed(9, 1));
        CHECK(d.allLedsOff());
        CHECK_EQ(t.shorts.size(), std::size_t(10 + 41 + 9 + 8));

        // Ruido: ningún trozo cabe en el límite ni con color reducido -> se omiten.
        const std::size_t before = t.sysex.size();
        CHECK(d.showFrame(makeContent(3)));
        const LcdFrameStats ns = d.lastFrameStats();
        CHECK(ns.skipped > 0);
        CHECK_EQ(t.sysex.size(), before + std::size_t(6 - ns.skipped));
        for (const auto& m : t.sysex) CHECK(m.size() <= 12506 + 16);
        // Degradado: se envía; los trozos grandes se recomprimen con color reducido si hace falta.
        const std::size_t before2 = t.sysex.size();
        d.showFrame(makeContent(2));
        const LcdFrameStats gs = d.lastFrameStats();
        std::printf("  degradado: skipped=%d quantized=%d\n", gs.skipped, gs.quantized);
        for (std::size_t i = before2; i < t.sysex.size(); ++i) CHECK(t.sysex[i].size() <= kLcdMaxSysexSafe);
    }
    CHECK(!t.rx);  // el destructor limpia el receptor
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
