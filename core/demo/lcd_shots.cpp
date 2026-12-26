// lcd_shots: herramienta de desarrollo que genera las capturas del LCD del MK2 para el manual (docs/manual/img).
//
// No reproduce la pantalla "a mano": arranca un Groovebox con un transporte falso, lo lleva a cada pagina, recoge los
// SysEx del LCD que habria recibido el MK2, decodifica sus PNG y compone la imagen de 160x80. Despues la amplia por
// vecino mas proximo. El contenido de ejemplo es sintetico (kit de prueba y un bucle generado aqui).
//
// Uso: mk2_lcd_shots <carpeta_png> <carpeta_de_trabajo_vacia>
// Opcion de CMake: -DMK2_BUILD_LCD_SHOTS=ON (apagada por defecto).
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "fs_media_library.hpp"
#include "mk2/app/groovebox.hpp"
#include "mk2/engine/test_kit.hpp"
#include "mk2/png.hpp"
#include "mk2/protocol.hpp"
#include "mk2/transport.hpp"

using namespace mk2;
using app::Groovebox;
using app::Mode;
namespace fs = std::filesystem;

namespace {

constexpr int kRate = 48000;
constexpr int kBlock = 256;
constexpr int kScale = 6;

class CaptureTransport : public MidiTransport {
public:
    bool open(std::string_view) override { return true; }
    void close() override {}
    bool isOpen() const override { return true; }
    bool sendShort(std::uint8_t, std::uint8_t, std::uint8_t) override { return true; }
    bool sendSysex(const std::vector<std::uint8_t>& m) override {
        sysex.push_back(m);
        return true;
    }
    void setReceiver(Receiver r) override { rx = std::move(r); }
    std::string lastError() const override { return {}; }
    void send(std::uint8_t a, std::uint8_t b, std::uint8_t c) {
        const std::uint8_t d[3] = {a, b, c};
        if (rx) rx(d, 3);
    }
    Receiver rx;
    std::vector<std::vector<std::uint8_t>> sysex;
};

// ---- Inflate minimo: bloques sin comprimir y Huffman fijo (lo unico que emite encodePngRgb) ----
struct Bits {
    const std::uint8_t* d;
    std::size_t n, pos = 0;
    std::uint32_t bit() {
        if (pos / 8 >= n) throw std::runtime_error("deflate truncado");
        const std::uint32_t b = (d[pos / 8] >> (pos % 8)) & 1u;
        ++pos;
        return b;
    }
    std::uint32_t get(int k) {
        std::uint32_t v = 0;
        for (int i = 0; i < k; ++i) v |= bit() << i;
        return v;
    }
    std::uint32_t code(int k) {  // codigo Huffman: el bit mas significativo primero
        std::uint32_t v = 0;
        for (int i = 0; i < k; ++i) v = (v << 1) | bit();
        return v;
    }
};

std::vector<std::uint8_t> inflateZlib(const std::vector<std::uint8_t>& z) {
    static const int lenBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                    31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const int lenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const int distBase[30] = {1,   2,   3,   4,   5,    7,    9,    13,   17,   25,   33,   49,    65,    97,    129,
                                     193, 257, 385, 513, 769,  1025, 1537, 2049, 3073, 4097, 6145, 8193,  12289, 16385, 24577};
    static const int distExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                      6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    Bits in{z.data() + 2, z.size() - 2};
    std::vector<std::uint8_t> out;
    bool last = false;
    while (!last) {
        last = in.get(1) != 0;
        const std::uint32_t type = in.get(2);
        if (type == 0) {
            in.pos = (in.pos + 7) / 8 * 8;
            const std::uint32_t len = in.get(16);
            in.get(16);
            for (std::uint32_t i = 0; i < len; ++i) out.push_back(static_cast<std::uint8_t>(in.get(8)));
            continue;
        }
        if (type != 1) throw std::runtime_error("tipo de bloque deflate no esperado");
        for (;;) {
            int sym;
            std::uint32_t c = in.code(7);
            if (c <= 0x17) {
                sym = 256 + static_cast<int>(c);
            } else {
                c = (c << 1) | in.bit();
                if (c >= 0x30 && c <= 0xBF) sym = static_cast<int>(c) - 0x30;
                else if (c >= 0xC0 && c <= 0xC7) sym = 280 + static_cast<int>(c) - 0xC0;
                else sym = 144 + static_cast<int>(((c << 1) | in.bit()) - 0x190);
            }
            if (sym == 256) break;
            if (sym < 256) {
                out.push_back(static_cast<std::uint8_t>(sym));
                continue;
            }
            const int li = sym - 257;
            const int len = lenBase[li] + static_cast<int>(in.get(lenExtra[li]));
            const int di = static_cast<int>(in.code(5));
            const int dist = distBase[di] + static_cast<int>(in.get(distExtra[di]));
            for (int i = 0; i < len; ++i) out.push_back(out[out.size() - static_cast<std::size_t>(dist)]);
        }
    }
    return out;
}

std::uint32_t be32(const std::uint8_t* p) {
    return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) | p[3];
}

// Pega el PNG (RGB de 8 bits) en `screen` (160x80 RGB) en (x0, y0).
void blitPng(const std::uint8_t* png, std::size_t n, int x0, int y0, std::vector<std::uint8_t>& screen) {
    std::size_t p = 8;
    int w = 0, h = 0;
    std::vector<std::uint8_t> idat;
    while (p + 12 <= n) {
        const std::uint32_t len = be32(png + p);
        const std::string tag(reinterpret_cast<const char*>(png + p + 4), 4);
        const std::uint8_t* body = png + p + 8;
        if (tag == "IHDR") {
            w = static_cast<int>(be32(body));
            h = static_cast<int>(be32(body + 4));
        } else if (tag == "IDAT") {
            idat.insert(idat.end(), body, body + len);
        }
        p += 12 + len;
    }
    const std::vector<std::uint8_t> raw = inflateZlib(idat);
    const int rb = w * 3;
    if (raw.size() < static_cast<std::size_t>((rb + 1) * h)) throw std::runtime_error("PNG incompleto");
    std::vector<std::uint8_t> prev(static_cast<std::size_t>(rb), 0), cur(static_cast<std::size_t>(rb), 0);
    for (int y = 0; y < h; ++y) {
        const std::uint8_t* src = raw.data() + static_cast<std::size_t>((rb + 1) * y);
        const int filter = src[0];
        for (int x = 0; x < rb; ++x) {
            const int a = x >= 3 ? cur[static_cast<std::size_t>(x - 3)] : 0;
            const int b = prev[static_cast<std::size_t>(x)];
            const int c = x >= 3 ? prev[static_cast<std::size_t>(x - 3)] : 0;
            int pred = 0;
            if (filter == 1) pred = a;
            else if (filter == 2) pred = b;
            else if (filter == 3) pred = (a + b) / 2;
            else if (filter == 4) {
                const int q = a + b - c, pa = std::abs(q - a), pb = std::abs(q - b), pc = std::abs(q - c);
                pred = pa <= pb && pa <= pc ? a : (pb <= pc ? b : c);
            }
            cur[static_cast<std::size_t>(x)] = static_cast<std::uint8_t>(src[1 + x] + pred);
        }
        for (int x = 0; x < w; ++x)
            for (int k = 0; k < 3; ++k)
                if (x0 + x < kLcdWidth && y0 + y < kLcdHeight)
                    screen[static_cast<std::size_t>(((y0 + y) * kLcdWidth + x0 + x) * 3 + k)] = cur[static_cast<std::size_t>(x * 3 + k)];
        prev = cur;
    }
}

void writeWav(const fs::path& path, const std::vector<float>& mono) {
    std::ofstream f(path, std::ios::binary);
    auto u32 = [&](std::uint32_t v) {
        for (int i = 0; i < 4; ++i) f.put(static_cast<char>((v >> (8 * i)) & 0xFF));
    };
    auto u16 = [&](std::uint32_t v) {
        for (int i = 0; i < 2; ++i) f.put(static_cast<char>((v >> (8 * i)) & 0xFF));
    };
    const std::uint32_t data = static_cast<std::uint32_t>(mono.size() * 2);
    f.write("RIFF", 4);
    u32(36 + data);
    f.write("WAVEfmt ", 8);
    u32(16);
    u16(1);
    u16(1);
    u32(kRate);
    u32(kRate * 2);
    u16(2);
    u16(16);
    f.write("data", 4);
    u32(data);
    for (float v : mono) u16(static_cast<std::uint16_t>(static_cast<std::int16_t>(std::lround(std::max(-1.0f, std::min(1.0f, v)) * 32000.0f))));
}

// Bucle de 1 compas a 90 BPM montado con los golpes del kit sintetizado.
std::vector<float> makeLoop() {
    const auto kit = makeTestKit(kRate);
    const std::size_t step = kRate * 60 / 90 / 4;  // semicorchea
    std::vector<float> out(step * 16, 0.0f);
    auto add = [&](int sound, int at, float gain) {
        const auto& s = kit[static_cast<std::size_t>(sound)]->data;
        const std::size_t o = static_cast<std::size_t>(at) * step;
        for (std::size_t i = 0; i < s.size() && o + i < out.size(); ++i) out[o + i] += s[i] * gain;
    };
    for (int i : {0, 7, 10}) add(0, i, 0.8f);
    for (int i : {4, 12}) add(1, i, 0.7f);
    for (int i = 0; i < 16; i += 2) add(4, i, 0.35f);
    return out;
}

struct Rig {
    std::atomic<std::int64_t> samples{0};
    std::vector<float> buf = std::vector<float>(kBlock * 2);
    CaptureTransport t;
    std::unique_ptr<Groovebox> gb;
    std::vector<std::uint8_t> screen = std::vector<std::uint8_t>(kLcdWidth * kLcdHeight * 3, 0);
    std::size_t done = 0;
    fs::path out;
    int count = 0;

    std::int64_t clk() const { return 10000000000LL + samples.load() * 1000000000LL / kRate; }
    // Avanza `ms` milisegundos: audio, interfaz y trabajador.
    void run(int ms) {
        for (int t0 = 0; t0 < ms; t0 += 50) {
            for (int i = 0; i < kRate / 20 / kBlock + 1; ++i) {
                gb->renderAudio(buf.data(), kBlock);
                samples += kBlock;
            }
            gb->waitIdle(5000);
            gb->pumpUi();
        }
    }
    void shot(const char* name, int settleMs = 3000) {
        run(settleMs);
        for (; done < t.sysex.size(); ++done) {
            const auto& m = t.sysex[done];
            if (m.size() < 8 || m[0] != 0xF0 || m[1] != 0x47 || m[2] != 0x7F || m[3] != 0x4A || m[4] != 0x04) continue;
            const std::size_t len = (static_cast<std::size_t>(m[5]) << 7) | m[6];
            const Bytes pl = unpack7(m.data() + 7, len);
            if (pl.size() < 7) continue;
            const std::size_t png = pl[5] | (static_cast<std::size_t>(pl[6]) << 8);
            if (7 + png > pl.size()) throw std::runtime_error("trozo del LCD incompleto");
            blitPng(pl.data() + 7, png, pl[1], pl[3], screen);
        }
        const int w = kLcdWidth * kScale, h = kLcdHeight * kScale;
        std::vector<std::uint8_t> big(static_cast<std::size_t>(w * h * 3));
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                for (int k = 0; k < 3; ++k)
                    big[static_cast<std::size_t>((y * w + x) * 3 + k)] =
                        screen[static_cast<std::size_t>((y / kScale * kLcdWidth + x / kScale) * 3 + k)];
        const auto png = encodePngRgb(w, h, big.data(), w * 3);
        const fs::path p = out / (std::string("lcd_") + name + ".png");
        std::ofstream f(p, std::ios::binary);
        f.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
        if (!f) throw std::runtime_error("no se pudo escribir " + p.string());
        std::printf("%s (%zu B)\n", p.filename().string().c_str(), png.size());
        ++count;
    }
    void focus(const char* id) {
        const auto pg = gb->page();
        for (std::size_t i = 0; i < pg.fields.size(); ++i)
            if (pg.fields[i].id == id) {
                gb->focusField(static_cast<int>(i));
                return;
            }
        throw std::runtime_error(std::string("campo inexistente: ") + id);
    }
    void button(Button b, bool down) { t.send(down ? 0x90 : 0x80, static_cast<std::uint8_t>(b), down ? 127 : 0); }
    void page(Mode m) {
        gb->setMode(m);
        run(200);
    }
};

}  // namespace

int main(int argc, char** argv) {
    if (argc != 3) {
        std::fprintf(stderr, "uso: mk2_lcd_shots <carpeta_png> <carpeta_de_trabajo_vacia>\n");
        return 2;
    }
    try {
        Rig r;
        r.out = fs::u8path(argv[1]);
        const fs::path work = fs::u8path(argv[2]);
        const fs::path lib = work / "samples";
        fs::create_directories(r.out);
        fs::create_directories(lib / "bateria");
        fs::create_directories(work / "projects");
        const std::vector<float> loop = makeLoop();
        writeWav(lib / "bucle_90.wav", loop);
        writeWav(lib / "golpes_01.wav", loop);
        writeWav(lib / "textura_01.wav", loop);

        app::GrooveboxOptions opt;
        opt.clock = [&r] { return r.clk(); };
        r.gb = std::make_unique<Groovebox>(opt);
        Groovebox& gb = *r.gb;
        gb.prepareAudio(kRate, kBlock, 10.0);
        gb.loadTestKit(0);
        gb.setMediaLibrary(std::make_shared<app::FsMediaLibrary>(std::vector<std::string>{lib.u8string()},
                                                                 (work / "projects").u8string()));
        gb.setRecPermission(true);
        if (!gb.attachController(r.t, false)) throw std::runtime_error("no se pudo conectar el transporte falso");
        r.shot("arranque", 1300);
        r.run(3000);

        // Contenido de ejemplo: un patron de 2 compases en la secuencia 1 y otras dos secuencias.
        const int q = 960, s = 240;
        for (int bar = 0; bar < 2; ++bar) {
            const int b = bar * 4 * q;
            for (int i : {0, 7, 10}) gb.eventAdd(0, b + i * s, 110, s);
            for (int i : {4, 12}) gb.eventAdd(1, b + i * s, 100, s);
            for (int i = 0; i < 16; i += 2) gb.eventAdd(4, b + i * s, i % 4 ? 70 : 110, s);
            gb.eventAdd(12, b, 100, q);
            gb.eventAdd(14, b + 10 * s, 90, q);
            r.run(100);
        }
        gb.selectSlot(0);

        r.page(Mode::Main);
        r.focus("tempo");
        r.shot("main");
        r.button(Button::MODE, true);
        r.shot("mode", 500);
        r.button(Button::MODE, false);
        r.run(200);

        gb.hostToggleLevels16();
        gb.hostSetLevels16Type("tune");
        gb.hostSetScale("minor");
        r.focus("scale");
        r.shot("16levels");
        gb.hostToggleLevels16();

        r.page(Mode::Browse);
        gb.browseSelect(1);
        r.shot("browse");

        gb.loadSampleToSlot(16, [&] {
            auto smp = std::make_shared<Sample>();
            smp->name = "bucle_90";
            smp->sampleRate = kRate;
            smp->channels = 1;
            smp->data = loop;
            return std::shared_ptr<const Sample>(smp);
        }(), "bucle_90");
        gb.setBank(1);
        gb.selectSlot(16);
        r.page(Mode::SampleEdit);
        gb.sampleChop("equal", 8, 50, 1);
        r.focus("chop");
        r.shot("sample");
        gb.sampleChop("live", 8, 50, 1);
        r.focus("chop");
        r.shot("sample_live");
        gb.sampleChop("equal", 8, 50, 1);
        r.run(200);
        gb.sampleApply(32, "pads");
        r.run(500);
        gb.setBank(2);
        gb.selectSlot(34);
        r.page(Mode::SampleEdit);
        gb.padSetStretch(34, "beats");
        r.focus("stretch");
        r.shot("trim");

        r.page(Mode::Program);
        r.focus("tune");
        r.shot("program");
        r.focus("stretch");
        r.shot("program_stretch");

        gb.setBank(0);
        gb.selectSlot(0);
        r.page(Mode::RecIn);
        r.focus("src");
        r.shot("recin");

        r.page(Mode::SeqEdit);
        r.focus("seq");
        r.shot("seq");
        r.page(Mode::StepSeq);
        r.focus("stepPad");
        r.shot("step");

        for (int n = 1; n <= 2; ++n) {  // dos secuencias mas, para NEXT SEQ y SONG
            gb.seqSelect(n);
            r.run(200);
            for (int i = 0; i < 16; i += 4) gb.eventAdd(0, i * s, 110, s);
            r.run(200);
        }
        gb.seqSelect(0);
        r.run(300);
        r.page(Mode::NextSeq);
        r.shot("nextseq");

        gb.songInsert(0, 0, 4);
        gb.songInsert(1, 1, 2);
        gb.songInsert(2, 2, 4);
        gb.songInsert(3, 0, 1);
        r.page(Mode::Song);
        r.focus("step");
        r.shot("song");

        const float vols[16] = {0, -3, -6, -9, -4, -8, -5, -7, -10, -12, -14, -6, -2, -4, -5, -3};
        for (int i = 0; i < 16; ++i) gb.mixSetVol(i, vols[i]);
        gb.mixSetPan(4, -0.4f);
        gb.mixSetPan(5, 0.4f);
        gb.mixSetSend(1, 0, 0.45f);
        gb.mixSetSend(4, 1, 0.3f);
        gb.selectSlot(1);
        r.page(Mode::Mixer);
        r.focus("vol");
        r.shot("mixer");
        gb.mixSetEq(1, 0, 4, 1.0f);
        gb.mixSetEq(1, 1, 2, 5.0f);
        gb.mixSetEq(1, 2, 2, -4.0f);
        r.focus("eqfrq");
        r.shot("mixer_eq");

        gb.toggleSlotMute(5);
        gb.toggleSlotMute(10);
        r.page(Mode::PadMute);
        r.shot("padmute");
        gb.toggleSlotMute(5);
        gb.toggleSlotMute(10);

        r.page(Mode::Fx);
        gb.fxSelect(136, 0);  // AUX A, slot 1
        r.focus("p1");
        r.shot("fx");

        r.page(Mode::BeatFx);
        gb.play();
        gb.beatFxPad(3, true);
        r.shot("beatfx", 3500);
        gb.beatFxPad(3, false);
        gb.stop();
        r.run(500);

        r.page(Mode::Machine);
        r.focus("mach");
        r.shot("machine");
        r.page(Mode::Settings);
        r.shot("ajustes");

        gb.detachController();
        std::printf("%d capturas\n", r.count);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "lcd_shots: %s\n", e.what());
        return 1;
    }
    return 0;
}
