// Pruebas de JSON minimo, proyectos en disco (project_io) y FsMediaLibrary. Mini framework copiado de
// test_engine.cpp. Todo offline: usa carpetas temporales bajo MK2_TEST_OUT_DIR.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "fs_media_library.hpp"
#include "json_mini.hpp"
#include "project_io.hpp"

using namespace mk2;
using namespace mk2::app;
namespace fs = std::filesystem;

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
std::string repr(const std::string& v) { return "\"" + v + "\""; }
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

namespace {

std::string tmpDir(const char* name) {
    const fs::path p = fs::path(MK2_TEST_OUT_DIR) / "lib_tests" / name;
    std::error_code ec;
    fs::remove_all(p, ec);
    fs::create_directories(p, ec);
    return p.string();
}

bool samePath(const std::string& a, const std::string& b) {
    return fs::u8path(a).lexically_normal() == fs::u8path(b).lexically_normal();
}

std::shared_ptr<Sample> makeSample(const std::string& name, int frames, int ch, int rate, unsigned seed) {
    auto s = std::make_shared<Sample>();
    s->name = name;
    s->sampleRate = rate;
    s->channels = ch;
    std::mt19937 rng(seed);
    for (int i = 0; i < frames * ch; ++i) s->data.push_back((static_cast<float>(rng() % 2001) - 1000.0f) / 1000.0f);
    return s;
}

}  // namespace

// ---------------------------------------------------------------------------
// JSON
// ---------------------------------------------------------------------------
TEST(json_writer_parser_roundtrip) {
    json::Writer w;
    w.beginObject();
    w.kv("texto", std::string("hola \"mundo\" \\ / \n\t\r\b\f \x01 \xC3\xB1 \xE2\x82\xAC"));
    w.kvNum("pi", 3.14159265358979);
    w.kvF("f", 0.1f);
    w.kvInt("n", -42);
    w.kvBool("t", true).kvBool("f2", false);
    w.key("nulo").null();
    w.key("lista").beginArray().integer(1).num(2.5).str("x").beginObject().endObject().beginArray().endArray().endArray();
    w.endObject();
    json::Value v;
    std::string err;
    CHECK(json::parse(w.text(), v, err));
    CHECK(v.isObject());
    CHECK_EQ(v.get("texto")->s, std::string("hola \"mundo\" \\ / \n\t\r\b\f \x01 \xC3\xB1 \xE2\x82\xAC"));
    CHECK(v.get("pi")->n == 3.14159265358979);
    CHECK(static_cast<float>(v.get("f")->n) == 0.1f);
    CHECK_EQ(w.text().find("0.1,") != std::string::npos || w.text().find("0.1\n") != std::string::npos ||
                 w.text().find("\"f\":0.1") != std::string::npos,
             true);  // la forma mas corta del float
    CHECK(v.get("n")->n == -42.0);
    CHECK(v.get("t")->b && !v.get("f2")->b);
    CHECK(v.get("nulo")->type == json::Value::Type::Null);
    CHECK_EQ(v.get("lista")->items.size(), static_cast<size_t>(5));
    CHECK(v.get("nada") == nullptr);
    // pretty se parsea igual
    json::Writer pw(true);
    pw.beginObject().kvInt("a", 1).key("b").beginArray().integer(1).integer(2).endArray().endObject();
    CHECK(json::parse(pw.text(), v, err));
    CHECK_EQ(v.get("b")->items.size(), static_cast<size_t>(2));
}

TEST(json_float_and_double_roundtrip_exactly) {
    std::mt19937 rng(99);
    for (int i = 0; i < 2000; ++i) {
        uint32_t u = static_cast<uint32_t>(rng());
        float f;
        std::memcpy(&f, &u, 4);
        if (!std::isfinite(f)) continue;
        json::Writer w;
        w.beginArray().numF(f).endArray();
        json::Value v;
        std::string err;
        CHECK(json::parse(w.text(), v, err));
        if (v.items.size() == 1) CHECK(static_cast<float>(v.items[0].n) == f);
        const double d = static_cast<double>(rng()) * 1e-3 + static_cast<double>(f);
        if (!std::isfinite(d)) continue;
        json::Writer w2;
        w2.beginArray().num(d).endArray();
        CHECK(json::parse(w2.text(), v, err));
        if (v.items.size() == 1) CHECK(v.items[0].n == d);
    }
    CHECK_EQ(json::formatDouble(90.0), std::string("90"));
    CHECK_EQ(json::formatDouble(-0.0), std::string("0"));
    CHECK_EQ(json::formatFloat(0.5f), std::string("0.5"));
    CHECK_EQ(json::formatDouble(std::nan("")), std::string("0"));
}

TEST(json_rejects_invalid_inputs) {
    const char* bad[] = {"",           "{",          "[1,]",       "{\"a\":}",     "{\"a\" 1}",  "{a:1}",
                         "[1 2]",      "\"abc",      "\"\\x\"",    "\"\\u12\"",    "01",         "1.",
                         ".5",         "-",          "1e",         "+1",           "tru",        "nul",
                         "[1] x",      "{\"a\":1,}", "\"\x01\"",   "1e999",        "[[[]]",      "{\"a\":1}}",
                         "NaN",        "Infinity",   "'a'",        "[1,2",         "{\"a\":[}"};
    for (const char* t : bad) {
        json::Value v;
        std::string err;
        CHECK(!json::parse(std::string(t), v, err));
        CHECK(!err.empty());
    }
    json::Value v;
    std::string err;
    CHECK(!json::parse(nullptr, 3, v, err));
    CHECK(json::parse("  [ ]  ", v, err));
    CHECK(json::parse("\xEF\xBB\xBF{}", v, err));  // BOM
    CHECK(json::parse("\"\\ud83d\\ude00\"", v, err));  // par sustituto -> U+1F600
    CHECK_EQ(v.s, std::string("\xF0\x9F\x98\x80"));
    CHECK(json::parse("\"\\ud800\"", v, err));  // suelto: U+FFFD, sin fallar
    CHECK_EQ(v.s, std::string("\xEF\xBF\xBD"));
}

TEST(json_limits_depth_size_nodes_string) {
    json::Value v;
    std::string err;
    std::string deep(200, '[');
    deep += std::string(200, ']');
    CHECK(!json::parse(deep, v, err));
    CHECK(err.find("anidamiento") != std::string::npos);
    std::string ok(32, '[');
    ok += std::string(32, ']');
    CHECK(json::parse(ok, v, err));  // exactamente el maximo
    std::string deepObj;
    for (int i = 0; i < 100000; ++i) deepObj += "{\"a\":";  // 100k niveles: sin desbordar la pila
    CHECK(!json::parse(deepObj, v, err));
    json::Limits lim;
    lim.maxBytes = 100;
    CHECK(!json::parse(std::string(101, ' '), v, err, lim));
    lim = json::Limits();
    lim.maxNodes = 10;
    std::string many = "[";
    for (int i = 0; i < 50; ++i) many += "1,";
    many += "1]";
    CHECK(!json::parse(many, v, err, lim));
    lim = json::Limits();
    lim.maxString = 8;
    CHECK(!json::parse("\"123456789\"", v, err, lim));
    CHECK(json::parse("\"12345678\"", v, err, lim));
    CHECK(!json::parse(std::string("1") + std::string(100, '0'), v, err));  // numero larguisimo
}

TEST(json_fuzz_never_crashes) {
    // Documento valido de partida: el proyecto de verdad
    ProjectData d;
    d.name = "fuzz";
    ProjectSlot s;
    s.slot = 3;
    s.file = "samples/003_a.wav";
    s.name = "a";
    d.slots.push_back(s);
    for (int i = 0; i < 40; ++i) {
        SeqEvent e;
        e.tick = static_cast<uint32_t>(i * 100);
        e.slot = 3;
        d.seqs[0].events.push_back(e);
    }
    d.mutes = {1, 2, 3};
    const std::string good = projectToJson(d);
    std::mt19937 rng(2024);
    int accepted = 0;
    const char frag[] = "{}[],:\"\\0123456789.-+eEtrufalsn \n\t";
    for (int it = 0; it < 6000; ++it) {
        std::string m = good;
        const int nm = 1 + static_cast<int>(rng() % 6);
        for (int k = 0; k < nm && !m.empty(); ++k) {
            switch (rng() % 6) {
                case 0: m[rng() % m.size()] = static_cast<char>(rng()); break;
                case 1: m[rng() % m.size()] = frag[rng() % (sizeof frag - 1)]; break;
                case 2: m.erase(rng() % m.size(), 1 + rng() % 8); break;
                case 3: m.insert(rng() % m.size(), 1, frag[rng() % (sizeof frag - 1)]); break;
                case 4: m.resize(rng() % (m.size() + 1)); break;
                default: m.insert(rng() % m.size(), std::string(1 + rng() % 40, "[{\""[rng() % 3])); break;
            }
        }
        // copia exacta para que un desbordamiento de lectura tenga mas opciones de fallar
        std::unique_ptr<char[]> exact(new char[m.size() ? m.size() : 1]);
        if (!m.empty()) std::memcpy(exact.get(), m.data(), m.size());
        json::Value v;
        std::string err;
        const bool ok = json::parse(exact.get(), m.size(), v, err);
        if (ok) ++accepted;
        else CHECK(!err.empty());
        ProjectData out;
        std::string e2;
        if (projectFromJson(m, out, e2)) {  // si el JSON sigue siendo un proyecto, esta dentro de rango
            for (const SeqEvent& e : out.seqs[0].events) CHECK(e.slot < kSlots && e.vel >= 1);
            CHECK(out.bpm >= kMinTempo && out.bpm <= kMaxTempo);
        } else {
            CHECK(!e2.empty());
        }
    }
    // bytes totalmente aleatorios
    for (int it = 0; it < 2000; ++it) {
        std::string m(rng() % 200, '\0');
        for (char& c : m) c = static_cast<char>(rng());
        json::Value v;
        std::string err;
        json::parse(m, v, err);
        ProjectData out;
        projectFromJson(m, out, err);
    }
    std::printf("  fuzz JSON: %d de 6000 mutaciones siguen siendo JSON valido\n", accepted);
}

// ---------------------------------------------------------------------------
// Proyectos en disco
// ---------------------------------------------------------------------------
namespace {
ProjectData sampleProject() {
    ProjectData d;
    d.name = "demo";
    d.bpm = 123.4;
    d.swing = 58.5f;
    d.quantOn = true;
    d.quantGrid = 2;
    d.seqs[0].bars = 4;
    d.seqs[5].bars = 16;
    d.seqs[5].name = "bass";
    { SeqEvent e5; e5.tick = 4000; e5.slot = 9; e5.vel = 90; d.seqs[5].events.push_back(e5); }
    d.currentSeq = 5;
    d.song = {{0, 2}, {5, 1}};
    d.songMode = true;
    d.songLoop = true;
    d.clickMode = 2;
    d.scale = 5;
    d.root = 7;
    d.oct = -1;
    d.levels16Type = 1;
    d.volumeDb = -6;
    d.programs[3].vol = -4.5f;
    d.programs[3].ins[1] = fxDefaults(FxType::Comp);
    d.aux[0].ret = -3.0f;
    d.aux[0].chain[1] = fxDefaults(FxType::Filter);
    d.aux[2].chain[2] = fxDefaults(FxType::Vinyl);
    d.aux[3].ret = 2.5f;
    d.master[0] = fxDefaults(FxType::Comp);
    d.master[3] = fxDefaults(FxType::Drive);
    d.master[3].p[2] = 0.25f;
    d.machine = machinePreset(1).p;  // 12/26 como maquina global
    d.machine.dither = true;
    d.machine.res = 96;
    for (int k = 0; k < 3; ++k) {
        ProjectSlot s;
        s.slot = k * 20 + 1;
        s.name = k == 0 ? "kick ñ/?" : "snare " + std::to_string(k);
        s.source = "C:\\samples\\kick.wav";
        s.sample = makeSample(s.name, 500 + k * 100, 1 + k % 2, 44100 + 4000 * k, 10u + static_cast<unsigned>(k));
        s.params.gainDb = -3.5f + static_cast<float>(k);
        s.params.pan = 0.25f * static_cast<float>(k);
        s.params.tuneSemis = 2.3f;
        s.params.mode = k == 1 ? PadParams::NoteOn : PadParams::OneShot;
        s.params.poly = k != 2;
        s.params.chokeGroup = k;
        s.params.attackMs = 12.5f;
        s.params.decayMs = 250.0f;
        s.params.sustain = 0.6f;
        s.params.releaseMs = 77.0f;
        s.params.velSens = 0.7f;
        s.params.sampleStart = static_cast<uint32_t>(10 * k);
        s.params.sampleEnd = static_cast<uint32_t>(400 + k);
        s.params.filterType = static_cast<FilterType>(k + 1);
        for (int a = 0; a < kAux; ++a) s.params.send[a] = 0.1f * static_cast<float>(a + 1) + 0.01f * static_cast<float>(k);
        s.params.eq.band[0].gainDb = 3.5f + static_cast<float>(k);
        s.params.eq.band[1].gainDb = -4.0f;
        s.params.eq.band[1].freq = 2500.0f;
        s.params.eq.band[3].gainDb = 1.5f;
        // EQ parametrico completo (tipos, Q y ON distintos por pad)
        s.params.eq.on = k != 1;
        s.params.eq.band[0].type = EqType::LowCut;
        s.params.eq.band[0].freq = 75.5f;
        s.params.eq.band[0].q = 0.71f;
        s.params.eq.band[2].type = EqType::Notch;
        s.params.eq.band[2].freq = 3300.0f;
        s.params.eq.band[2].q = 4.25f;
        s.params.eq.band[2].on = k == 0;
        s.params.eq.band[3].type = EqType::HighCut;
        s.params.eq.band[3].gainDb = 0.0f;
        s.params.eq.band[3].freq = 12000.0f;
        s.ins[0] = fxDefaults(FxType::Eq);
        s.ins[0].p[0] = 0.8f;
        s.ins[1] = fxDefaults(k == 1 ? FxType::Chorus : FxType::Drive);
        s.ins[1].mix = 0.4f;
        s.params.cutoffHz = 1234.5f;
        s.params.reso = 0.33f;
        s.params.filterEnvAmt = -1.5f;
        s.params.filterEnvDecayMs = 333.0f;
        s.params.machine = k == 0 ? kMachineGlobal : (k == 1 ? 2 : kMachineCustom);
        d.slots.push_back(s);
    }
    d.mutes = {21, 41};
    for (int i = 0; i < 100; ++i) {
        SeqEvent e;
        e.tick = static_cast<uint32_t>(i * 97 % 15000);
        e.slot = static_cast<uint16_t>(1 + (i % 3) * 20);
        e.vel = static_cast<uint8_t>(1 + i % 127);
        e.durTicks = static_cast<uint32_t>(i * 13);
        e.tune = static_cast<int8_t>((i % 97) - 48);
        e.cutoff = static_cast<uint8_t>(i * 7);
        e.length = static_cast<uint8_t>(i * 5);
        d.seqs[0].events.push_back(e);
    }
    return d;
}
}  // namespace

TEST(project_save_load_roundtrip_exact) {
    const std::string dir = tmpDir("proj_rt");
    const ProjectData d = sampleProject();
    std::string err;
    CHECK(saveProjectDir(dir, "demo", d, err));
    CHECK(err.empty());
    CHECK(fs::is_regular_file(fs::path(dir) / "demo" / "project.json"));
    CHECK(!fs::exists(fs::path(dir) / "_tmp_demo"));
    int wavs = 0;
    for (const auto& e : fs::directory_iterator(fs::path(dir) / "demo" / "samples")) {
        const std::string n = e.path().filename().string();
        CHECK(n.size() > 8 && n[3] == '_' && e.path().extension() == ".wav");
        ++wavs;
    }
    CHECK_EQ(wavs, 3);
    ProjectData o;
    CHECK(loadProjectDir(dir, "demo", o, err));
    CHECK_EQ(o.name, std::string("demo"));
    CHECK(o.bpm == 123.4);
    CHECK(o.swing == 58.5f);
    CHECK(o.quantOn && o.quantGrid == 2 && o.seqs[0].bars == 4 && o.clickMode == 2);
    CHECK(o.scale == 5 && o.root == 7 && o.oct == -1 && o.levels16Type == 1 && o.volumeDb == -6);
    CHECK(o.mutes == d.mutes);
    CHECK_EQ(o.version, kProjectVersion);
    CHECK_EQ(o.version, 8);
    CHECK(o.seqs[5].bars == 16 && o.seqs[5].name == "bass" && o.seqs[5].events.size() == 1 && o.seqs[5].events[0].tick == 4000);
    CHECK(o.currentSeq == 5 && o.songMode && o.songLoop && o.song.size() == 2 && o.song[1].first == 5 && o.song[0].second == 2);
    CHECK(o.machine.preset == 1 && o.machine.rate == 26040.0f && o.machine.bits == 12 &&
          o.machine.interp == MachineInterp::Drop && !o.machine.aa && o.machine.outLpHz == 14500.0f &&
          o.machine.drive == 15.0f && o.machine.res == 96 && o.machine.dither);
    CHECK(o.programs[3].vol == -4.5f && o.programs[3].ins[1].type == FxType::Comp && o.programs[0].ins[0].type == FxType::Off);
    CHECK(o.aux[0].ret == -3.0f && o.aux[0].chain[0].type == FxType::Reverb && o.aux[0].chain[1].type == FxType::Filter);
    CHECK(o.aux[1].chain[0].type == FxType::Delay && o.aux[2].chain[2].type == FxType::Vinyl && o.aux[3].ret == 2.5f);
    CHECK(o.master[0].type == FxType::Comp && o.master[1].type == FxType::Off && o.master[3].type == FxType::Drive &&
          o.master[3].p[2] == 0.25f);
    CHECK_EQ(o.seqs[0].events.size(), d.seqs[0].events.size());
    for (size_t i = 0; i < o.seqs[0].events.size() && i < d.seqs[0].events.size(); ++i) {
        const SeqEvent &a = o.seqs[0].events[i], &b = d.seqs[0].events[i];
        CHECK(a.tick == b.tick && a.slot == b.slot && a.vel == b.vel && a.durTicks == b.durTicks && a.tune == b.tune &&
              a.cutoff == b.cutoff && a.length == b.length);
    }
    CHECK_EQ(o.slots.size(), d.slots.size());
    for (size_t i = 0; i < o.slots.size() && i < d.slots.size(); ++i) {
        const ProjectSlot &a = o.slots[i], &b = d.slots[i];
        CHECK_EQ(a.slot, b.slot);
        CHECK_EQ(a.name, b.name);
        CHECK_EQ(a.source, b.source);
        CHECK(a.params.gainDb == b.params.gainDb && a.params.pan == b.params.pan && a.params.tuneSemis == b.params.tuneSemis);
        CHECK(a.params.mode == b.params.mode && a.params.poly == b.params.poly && a.params.chokeGroup == b.params.chokeGroup);
        CHECK(a.params.attackMs == b.params.attackMs && a.params.decayMs == b.params.decayMs &&
              a.params.sustain == b.params.sustain && a.params.releaseMs == b.params.releaseMs);
        CHECK(a.params.velSens == b.params.velSens && a.params.sampleStart == b.params.sampleStart &&
              a.params.sampleEnd == b.params.sampleEnd && a.params.filterType == b.params.filterType);
        CHECK(a.params.cutoffHz == b.params.cutoffHz && a.params.reso == b.params.reso &&
              a.params.filterEnvAmt == b.params.filterEnvAmt && a.params.filterEnvDecayMs == b.params.filterEnvDecayMs);
        CHECK_EQ(a.params.machine, b.params.machine);
        for (int k = 0; k < kAux; ++k) CHECK(a.params.send[k] == b.params.send[k]);
        CHECK(a.params.eq.on == b.params.eq.on);
        for (int e = 0; e < kEqBands; ++e) {
            const EqBand &x = a.params.eq.band[e], &y = b.params.eq.band[e];
            CHECK(x.on == y.on && x.type == y.type && x.freq == y.freq && x.gainDb == y.gainDb && x.q == y.q);
        }
        CHECK(b.params.eq.band[1].gainDb == -4.0f && b.params.eq.band[1].freq == 2500.0f && b.params.eq.band[0].freq == 75.5f);
        for (int k = 0; k < 2; ++k) {
            CHECK(a.ins[k].type == b.ins[k].type && a.ins[k].mix == b.ins[k].mix);
            for (int q = 0; q < kFxParams; ++q) CHECK(a.ins[k].p[q] == b.ins[k].p[q]);
        }
        CHECK(a.sample != nullptr && b.sample != nullptr);
        if (a.sample && b.sample) {
            CHECK_EQ(a.sample->channels, b.sample->channels);
            CHECK_EQ(a.sample->sampleRate, b.sample->sampleRate);
            CHECK(a.sample->data.size() == b.sample->data.size() &&
                  std::memcmp(a.sample->data.data(), b.sample->data.data(), b.sample->data.size() * sizeof(float)) == 0);
        }
    }
    // Guardar de nuevo sobre el mismo nombre lo sustituye (y no deja temporales)
    ProjectData d2 = d;
    d2.bpm = 99.0;
    d2.slots.pop_back();
    CHECK(saveProjectDir(dir, "demo", d2, err));
    CHECK(loadProjectDir(dir, "demo", o, err));
    CHECK(o.bpm == 99.0 && o.slots.size() == 2);
    for (const auto& e : fs::directory_iterator(dir)) CHECK_EQ(e.path().filename().string(), std::string("demo"));
}

TEST(project_corrupt_inputs_are_rejected_with_a_message) {
    const std::string dir = tmpDir("proj_bad");
    const ProjectData d = sampleProject();
    std::string err;
    ProjectData o;
    CHECK(saveProjectDir(dir, "p", d, err));
    const fs::path pj = fs::path(dir) / "p" / "project.json";
    auto readAll = [&] {
        std::ifstream f(pj, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    };
    auto writeAll = [&](const std::string& t) {
        std::ofstream f(pj, std::ios::binary | std::ios::trunc);
        f << t;
    };
    const std::string good = readAll();
    writeAll(good.substr(0, good.size() / 2));  // JSON roto
    CHECK(!loadProjectDir(dir, "p", o, err));
    CHECK(!err.empty());
    writeAll("[]");
    CHECK(!loadProjectDir(dir, "p", o, err));
    // version futura
    std::string t = good;
    t.replace(t.find("\"version\": 8"), 12, "\"version\": 99");
    writeAll(t);
    CHECK(!loadProjectDir(dir, "p", o, err));
    // ruta con ..
    t = good;
    const size_t at = t.find("samples/");
    t.replace(at, 8, "../../x/");
    writeAll(t);
    CHECK(!loadProjectDir(dir, "p", o, err));
    CHECK(err.find("ruta") != std::string::npos);
    // slot repetido, loopBars invalido, evento con slot fuera de rango
    t = good;
    t.replace(t.find("\"slot\": 21"), 10, "\"slot\": 1 ");
    writeAll(t);
    CHECK(!loadProjectDir(dir, "p", o, err));
    t = good;
    t.replace(t.find("\"bars\": 4"), 9, "\"bars\": 3");
    writeAll(t);
    CHECK(!loadProjectDir(dir, "p", o, err));
    t = good;
    t.replace(t.find("\"vel\": 1,"), 9, "\"vel\": 0,");
    writeAll(t);
    CHECK(!loadProjectDir(dir, "p", o, err));
    // WAV ausente / corrupto
    writeAll(good);
    CHECK(loadProjectDir(dir, "p", o, err));
    const fs::path samples = fs::path(dir) / "p" / "samples";
    fs::path victim = fs::directory_iterator(samples)->path();
    fs::rename(victim, victim.string() + ".bak");
    CHECK(!loadProjectDir(dir, "p", o, err));
    CHECK(err.find("falta") != std::string::npos);
    {
        std::ofstream f(victim, std::ios::binary);
        f << "esto no es un wav";
    }
    CHECK(!loadProjectDir(dir, "p", o, err));
    CHECK(!loadProjectDir(dir, "no_existe", o, err));
    CHECK(!loadProjectDir(dir, "../p", o, err));
    CHECK(!loadProjectDir(dir, "", o, err));
}

TEST(project_machine_v2_roundtrip_all_presets_and_custom_fields) {
    const std::string dir = tmpDir("proj_mach");
    for (int i = 0; i < kMachineCount; ++i) {
        ProjectData d = sampleProject();
        d.slots.resize(1);
        d.machine = machinePreset(i).p;
        if (i == kMachineCustom) {
            d.machine.rate = 31337.0f;
            d.machine.bits = 9;
            d.machine.interp = MachineInterp::Lin;
            d.machine.aa = true;
            d.machine.outLpHz = 5555.0f;
            d.machine.drive = 42.0f;
            d.machine.res = 96;
            d.machine.dither = true;
        }
        std::string err;
        CHECK(saveProjectDir(dir, "m", d, err));
        ProjectData o;
        CHECK(loadProjectDir(dir, "m", o, err));
        CHECK_EQ(o.machine.preset, i);
        CHECK(o.machine.rate == d.machine.rate && o.machine.bits == d.machine.bits && o.machine.interp == d.machine.interp);
        CHECK(o.machine.aa == d.machine.aa && o.machine.outLpHz == d.machine.outLpHz && o.machine.drive == d.machine.drive);
        CHECK(o.machine.res == d.machine.res && o.machine.dither == d.machine.dither);
    }
    // El JSON lleva el bloque y los ids de preset por pad
    ProjectData d = sampleProject();
    const std::string js = projectToJson(d);
    CHECK(js.find("\"version\": 8") != std::string::npos);
    CHECK(js.find("\"machine\": {") != std::string::npos);
    CHECK(js.find("\"preset\": \"v1226\"") != std::string::npos);
    CHECK(js.find("\"machine\": \"global\"") != std::string::npos);
    CHECK(js.find("\"machine\": \"v1240\"") != std::string::npos);
    CHECK(js.find("\"machine\": \"custom\"") != std::string::npos);
}

TEST(project_v1_files_are_still_read_as_clean) {
    // Un project.json de la version 1 (sin bloque machine ni machine por pad)
    const std::string v1 = R"({"version": 1, "name": "viejo", "bpm": 100, "swing": 55, "quantize": {"on": true, "grid": 4},
      "loopBars": 2, "clickMode": 1, "scale": 0, "root": 0, "oct": 0, "levels16Type": 0, "volumeDb": 0,
      "slots": [ {"slot": 3, "file": "samples/003_kick.wav", "name": "kick", "source": "",
                  "params": {"gainDb": -2, "pan": 0, "tuneSemis": 1, "mode": "oneshot", "poly": true, "chokeGroup": 0,
                             "attackMs": 0, "decayMs": 0, "sustain": 1, "releaseMs": 30, "velSens": 1, "sampleStart": 0,
                             "sampleEnd": 0, "filterType": 0, "cutoffHz": 20000, "reso": 0, "filterEnvAmt": 0,
                             "filterEnvDecayMs": 200}} ],
      "mutes": [], "sequence": [ {"tick": 10, "slot": 3, "vel": 100, "durTicks": 0, "tune": 0, "cutoff": 0, "length": 0} ]})";
    ProjectData o;
    std::string err;
    CHECK(projectFromJson(v1, o, err));
    CHECK(err.empty());
    CHECK_EQ(o.version, 1);
    CHECK_EQ(o.machine.preset, kMachineClean);
    CHECK_EQ(o.machine.res, 960);
    CHECK(!o.machine.dither && o.machine.bits == 0);
    CHECK_EQ(o.slots.size(), static_cast<size_t>(1));
    if (o.slots.size() == 1) CHECK_EQ(o.slots[0].params.machine, kMachineGlobal);
    CHECK_EQ(o.seqs[0].events.size(), static_cast<size_t>(1));
    // Campos de maquina invalidos se rechazan; un preset desconocido tambien
    ProjectData d = sampleProject();
    for (ProjectSlot& sl : d.slots) sl.file = "samples/" + std::to_string(sl.slot) + "_x.wav";
    const std::string good = projectToJson(d);
    CHECK(projectFromJson(good, o, err));
    const char* const kBad[][2] = {{"\"preset\": \"v1226\"", "\"preset\": \"zzz\""},
                                   {"\"interp\": \"drop\"", "\"interp\": \"zzz\""},
                                   {"\"machine\": \"v1240\"", "\"machine\": \"zzz\""},
                                   {"\"aa\": false", "\"aa\": 3"}};
    for (const auto& bad : kBad) {
        std::string t = good;
        const size_t at = t.find(bad[0]);
        CHECK(at != std::string::npos);
        if (at == std::string::npos) continue;
        t.replace(at, std::strlen(bad[0]), bad[1]);
        ProjectData x;
        CHECK(!projectFromJson(t, x, err));
        CHECK(err.find("machine") != std::string::npos || err.find("aa") != std::string::npos);
        if (err.find("machine") == std::string::npos && err.find("aa") == std::string::npos) std::fprintf(stderr, "  err: %s\n", err.c_str());
    }
}

TEST(project_v7_eq_array_migrates_to_the_parametric_eq) {
    // Un project.json v7: `eq` = [LOW dB, MID dB, MID Hz, HIGH dB] -> B1 LOW SHELF 100 Hz, B2 BELL en MID Hz (Q 0,9), B3 plana, B4 HIGH SHELF 8 kHz
    const std::string v7 = R"({"version": 7, "name": "viejo", "bpm": 100, "swing": 55, "quantize": {"on": true, "grid": 4},
      "loopBars": 2, "clickMode": 1, "scale": 0, "root": 0, "oct": 0, "levels16Type": 0, "volumeDb": 0,
      "slots": [ {"slot": 3, "file": "samples/003_kick.wav", "name": "kick", "source": "",
                  "params": {"gainDb": -2, "pan": 0, "tuneSemis": 1, "mode": "oneshot", "poly": true, "chokeGroup": 0,
                             "attackMs": 0, "decayMs": 0, "sustain": 1, "releaseMs": 30, "velSens": 1, "sampleStart": 0,
                             "sampleEnd": 0, "filterType": 0, "cutoffHz": 20000, "reso": 0, "filterEnvAmt": 0,
                             "filterEnvDecayMs": 200, "send": [0, 0, 0, 0], "eq": [4.5, -3, 2500, 7.5]}},
                 {"slot": 4, "file": "samples/004_snare.wav", "name": "snare", "source": "",
                  "params": {"gainDb": 0, "pan": 0, "tuneSemis": 0, "mode": "oneshot", "poly": true, "chokeGroup": 0,
                             "send": [0, 0, 0, 0], "eq": [0, 0, 1000, 0]}},
                 {"slot": 5, "file": "samples/005_hat.wav", "name": "hat", "source": "", "params": {"gainDb": 0}} ],
      "mutes": [], "sequence": []})";
    ProjectData o;
    std::string err;
    CHECK(projectFromJson(v7, o, err));
    CHECK(err.empty());
    CHECK_EQ(o.slots.size(), static_cast<size_t>(3));
    if (o.slots.size() != 3) return;
    const PadEq& e = o.slots[0].params.eq;
    CHECK(e.on);
    CHECK(e.band[0].type == EqType::LowShelf && e.band[0].freq == 100.0f && e.band[0].gainDb == 4.5f && e.band[0].on);
    CHECK(e.band[1].type == EqType::Bell && e.band[1].freq == 2500.0f && e.band[1].gainDb == -3.0f && e.band[1].q == 0.9f);
    CHECK(e.band[2].type == EqType::Bell && e.band[2].gainDb == 0.0f);
    CHECK(e.band[3].type == EqType::HighShelf && e.band[3].freq == 8000.0f && e.band[3].gainDb == 7.5f);
    CHECK(!eqIsFlat(e));
    CHECK(eqIsFlat(o.slots[1].params.eq));  // todo a 0 dB = plano
    CHECK(eqIsFlat(o.slots[2].params.eq));  // sin `eq`: por defecto
    // El EQ migrado suena igual que el viejo: Eq3 (LOW 100 Hz S = 1, MID Q 0,9, HIGH 8 kHz) frente a la respuesta del nuevo
    Eq3 old;
    old.prepare(48000);
    old.setTargets(4.5f, -3.0f, 2500.0f, 7.5f, true);
    for (double hz : {60.0, 250.0, 1000.0, 2500.0, 6000.0, 12000.0}) {
        std::vector<float> buf(2 * 48000);
        for (size_t i = 0; i < 48000; ++i) buf[2 * i] = buf[2 * i + 1] = 0.1f * static_cast<float>(std::sin(2.0 * 3.14159265358979 * hz * static_cast<double>(i) / 48000.0));
        old.reset();
        old.process(buf.data(), 48000);
        double acc = 0.0;
        for (size_t i = 2 * 24000; i < buf.size(); i += 2) acc += static_cast<double>(buf[i]) * static_cast<double>(buf[i]);
        const double dbOld = 20.0 * std::log10(std::sqrt(acc / 24000.0) / (0.1 / std::sqrt(2.0)));
        if (std::fabs(eqResponseDb(e, hz, 48000.0) - dbOld) > 0.15) std::fprintf(stderr, "  migracion %g Hz: nuevo %g viejo %g\n", hz, eqResponseDb(e, hz, 48000.0), dbOld);
        CHECK(std::fabs(eqResponseDb(e, hz, 48000.0) - dbOld) <= 0.15);
    }
    // v8 invalido: tipo desconocido y numero de bandas
    ProjectData d = sampleProject();
    for (ProjectSlot& sl : d.slots) sl.file = "samples/" + std::to_string(sl.slot) + "_x.wav";
    const std::string good = projectToJson(d);
    CHECK(good.find("\"type\": \"lowcut\"") != std::string::npos || good.find("\"type\":\"lowcut\"") != std::string::npos);
    std::string t = good;
    const size_t at = t.find("lowcut");
    if (at != std::string::npos) t.replace(at, 6, "zzzzzz");
    ProjectData x;
    CHECK(!projectFromJson(t, x, err));
}

TEST(project_names_and_listing) {
    CHECK_EQ(sanitizeProjectName("Mi:proyecto*?"), std::string("Mi_proyecto__"));
    CHECK_EQ(sanitizeProjectName("  ..a/b\\c  "), std::string("a_b_c"));
    CHECK_EQ(sanitizeProjectName("_autosave"), std::string("autosave"));
    CHECK_EQ(sanitizeProjectName("CON"), std::string("P_CON"));
    CHECK_EQ(sanitizeProjectName("lpt3"), std::string("P_lpt3"));
    CHECK_EQ(sanitizeProjectName("..."), std::string(""));
    CHECK_EQ(sanitizeProjectName("a\x01z"), std::string("a_z"));
    CHECK_EQ(sanitizeProjectName(std::string(100, 'x')).size(), static_cast<size_t>(48));
    const std::string u = sanitizeProjectName(std::string(47, 'a') + "\xC3\xB1\xC3\xB1");  // no parte el UTF-8
    CHECK(u.size() == 47 || u.size() == 49 || u.size() == 48);
    CHECK(u.size() != 48 || (static_cast<unsigned char>(u.back()) < 0x80));

    const std::string dir = tmpDir("proj_list");
    CHECK_EQ(nextAutoProjectName(dir), std::string("PROJ_001"));
    std::string err;
    ProjectData d;
    CHECK(saveProjectDir(dir, "PROJ_001", d, err));
    CHECK(saveProjectDir(dir, "beta", d, err));
    CHECK(saveProjectDir(dir, "Alpha", d, err));
    CHECK(saveProjectDir(dir, kAutosaveId, d, err));
    fs::create_directories(fs::path(dir) / "sin_json");  // no es proyecto
    fs::create_directories(fs::path(dir) / "_tmp_x");
    CHECK_EQ(nextAutoProjectName(dir), std::string("PROJ_002"));
    const auto l = listProjectDirs(dir);
    CHECK_EQ(l.size(), static_cast<size_t>(4));
    if (l.size() == 4) {
        CHECK(l[0].autosave && l[0].name == "SESION ANTERIOR" && l[0].id == kAutosaveId);
        CHECK_EQ(l[1].name, std::string("Alpha"));
        CHECK_EQ(l[2].name, std::string("beta"));
        CHECK_EQ(l[3].name, std::string("PROJ_001"));
    }
    CHECK(projectExists(dir, "beta"));
    CHECK(!projectExists(dir, "gamma"));
}

// ---------------------------------------------------------------------------
// FsMediaLibrary sobre una carpeta real
// ---------------------------------------------------------------------------
TEST(fs_media_library_lists_sorted_reads_and_navigates) {
    const std::string dir = tmpDir("fslib");
    const fs::path root = fs::path(dir) / "Samples";
    fs::create_directories(root / "drums" / "kicks");
    fs::create_directories(root / "Bass");
    fs::create_directories(root / "zeta");
    auto touch = [](const fs::path& p, size_t n = 10) {
        std::ofstream f(p, std::ios::binary);
        f << std::string(n, 'x');
    };
    touch(root / "b.wav", 100);
    touch(root / "A.WAV", 50);
    touch(root / "c.mp3", 20);
    touch(root / "notas.txt");
    touch(root / ".oculto.wav");
    touch(root / "drums" / "kick.wav", 7);
    const std::string projects = (fs::path(dir) / "projects").string();
    FsMediaLibrary lib({root.string(), (fs::path(dir) / "otra").string()}, projects);
    const auto roots = lib.roots();
    CHECK_EQ(roots.size(), static_cast<size_t>(2));
    CHECK_EQ(roots[0].name, std::string("Samples"));
    CHECK_EQ(lib.projectsDir(), projects);
    std::vector<LibEntry> e;
    std::string err;
    CHECK(lib.list(roots[0].id, e, err));
    // carpetas primero (sin distinguir mayusculas), luego archivos de audio; sin .txt ni ocultos
    std::vector<std::string> names;
    for (const auto& x : e) names.push_back(x.name);
    const std::vector<std::string> want = {"Bass", "drums", "zeta", "A.WAV", "b.wav", "c.mp3"};
    CHECK(names == want);
    if (e.size() == 6) {
        CHECK(e[0].isDir && !e[3].isDir);
        CHECK_EQ(e[4].size, static_cast<uint64_t>(100));
        CHECK(samePath(e[1].id, (root / "drums").u8string()));
    }
    // parent: "" en una raiz; la carpeta superior en las demas
    CHECK_EQ(lib.parent(roots[0].id), std::string(""));
    CHECK_EQ(lib.parent(roots[0].id + "/"), std::string(""));
    CHECK(samePath(lib.parent((root / "drums" / "kicks").u8string()), (root / "drums").u8string()));
    CHECK(samePath(lib.parent((root / "drums").u8string()), roots[0].id));
    // listar subcarpeta y leer
    CHECK(lib.list((root / "drums").u8string(), e, err));
    CHECK_EQ(e.size(), static_cast<size_t>(2));
    std::vector<uint8_t> bytes;
    CHECK(lib.read((root / "drums" / "kick.wav").u8string(), bytes, err));
    CHECK_EQ(bytes.size(), static_cast<size_t>(7));
    // errores
    CHECK(!lib.list((root / "no_existe").u8string(), e, err));
    CHECK(!err.empty());
    CHECK(!lib.list((root / "b.wav").u8string(), e, err));
    CHECK(!lib.read((root / "no_existe.wav").u8string(), bytes, err));
    std::vector<uint8_t> wav;
    CHECK(!lib.decodeToWav((root / "c.mp3").u8string(), wav, err));
    CHECK_EQ(err, std::string("FORMATO NO SOPORTADO"));
    CHECK(FsMediaLibrary::isAudioName("x.FLAC") && FsMediaLibrary::isAudioName("a.b.aiff") && !FsMediaLibrary::isAudioName("a.txt") &&
          !FsMediaLibrary::isAudioName("wav"));
}

// ---------------------------------------------------------------------------
int main() {
    for (const auto& t : registry()) {
        const int before = g_failures;
        std::printf("[ RUN  ] %s\n", t.name);
        std::fflush(stdout);
        t.fn();
        std::printf("[ %s ] %s\n", g_failures == before ? " OK " : "FAIL", t.name);
    }
    std::printf("%zu pruebas, %d fallos\n", registry().size(), g_failures);
    return g_failures == 0 ? 0 : 1;
}
