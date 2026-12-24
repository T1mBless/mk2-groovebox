#include "project_io.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <new>

#include "json_mini.hpp"

namespace mk2::app {
namespace {

namespace fs = std::filesystem;
using json::Value;

constexpr size_t kMaxJsonBytes = 16u * 1024u * 1024u;
constexpr uintmax_t kMaxWavBytes = 512ull * 1024 * 1024;

fs::path P(const std::string& s) { return fs::u8path(s); }

bool writeBytes(const fs::path& p, const void* data, size_t n) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(static_cast<const char*>(data), static_cast<std::streamsize>(n));
    f.flush();
    return static_cast<bool>(f);
}

bool readBytes(const fs::path& p, uintmax_t maxBytes, std::vector<uint8_t>& out, std::string& err) {
    out.clear();
    std::ifstream f(p, std::ios::binary);
    if (!f) {
        err = "no se pudo abrir " + p.filename().u8string();
        return false;
    }
    f.seekg(0, std::ios::end);
    const std::streamoff len = f.tellg();
    f.seekg(0, std::ios::beg);
    if (len < 0 || static_cast<uintmax_t>(len) > maxBytes) {
        err = "archivo demasiado grande: " + p.filename().u8string();
        return false;
    }
    try {
        out.resize(static_cast<size_t>(len));
    } catch (const std::bad_alloc&) {
        err = "memoria insuficiente";
        return false;
    }
    if (len > 0 && !f.read(reinterpret_cast<char*>(out.data()), len)) {
        err = "error de lectura: " + p.filename().u8string();
        return false;
    }
    return true;
}

std::string lowerAscii(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

std::string safeStem(const std::string& in) {
    std::string o;
    for (unsigned char c : in) {
        if (std::isalnum(c) || c == '-' || c == '_') o += static_cast<char>(c);
        else if (c == ' ' || c == '.') o += '_';
        else if (c >= 0x80) continue;  // sin UTF-8 en nombres de archivo de samples
        else o += '_';
        if (o.size() >= 40) break;
    }
    return o.empty() ? std::string("sample") : o;
}

bool safeRelativeSamplePath(const std::string& f) {
    if (f.size() < 9 || f.size() > 200) return false;
    if (f.compare(0, 8, "samples/") != 0) return false;
    if (f.find('\\') != std::string::npos || f.find(':') != std::string::npos) return false;
    size_t i = 0;
    while (i <= f.size()) {
        size_t j = f.find('/', i);
        if (j == std::string::npos) j = f.size();
        const std::string part = f.substr(i, j - i);
        if (part.empty() || part == "." || part == "..") return false;
        i = j + 1;
    }
    for (unsigned char c : f)
        if (c < 0x20) return false;
    return true;
}

// ---- Lectura con validacion ----
struct Reader {
    std::string err;
    bool ok() const { return err.empty(); }
    void fail(const std::string& m) {
        if (err.empty()) err = m;
    }
    // Numero opcional: si existe debe ser un numero; se recorta a [lo, hi].
    double num(const Value& o, const char* key, double def, double lo, double hi) {
        const Value* v = o.get(key);
        if (!v) return def;
        if (!v->isNumber()) {
            fail(std::string("campo no numerico: ") + key);
            return def;
        }
        return std::min(std::max(v->n, lo), hi);
    }
    // Entero obligatorio y exacto dentro del rango.
    long long intReq(const Value& o, const char* key, long long lo, long long hi) {
        const Value* v = o.get(key);
        if (!v || !v->isNumber() || v->n != std::floor(v->n) || v->n < static_cast<double>(lo) ||
            v->n > static_cast<double>(hi)) {
            fail(std::string("campo no valido: ") + key);
            return lo;
        }
        return static_cast<long long>(v->n);
    }
    bool boolean(const Value& o, const char* key, bool def) {
        const Value* v = o.get(key);
        if (!v) return def;
        if (!v->isBool()) {
            fail(std::string("campo no booleano: ") + key);
            return def;
        }
        return v->b;
    }
    std::string str(const Value& o, const char* key, size_t maxLen) {
        const Value* v = o.get(key);
        if (!v) return {};
        if (!v->isString()) {
            fail(std::string("campo no texto: ") + key);
            return {};
        }
        return v->s.size() > maxLen ? v->s.substr(0, maxLen) : v->s;
    }
};

// Un efecto: {"type", "p":[fxParamCount(type)], "mix"} (M8: los p[] completos; en v6 y anteriores eran 4).
void writeFx(json::Writer& w, const FxParams& u) {
    w.beginObject();
    w.kv("type", fxTypeId(u.type));
    w.key("p").beginArray();
    for (int i = 0; i < fxParamCount(u.type); ++i) w.numF(u.p[i]);
    w.endArray();
    w.kvF("mix", u.mix);
    w.endObject();
}

void writeFxArray(json::Writer& w, const char* key, const FxParams* a, int n) {
    w.key(key).beginArray();
    for (int i = 0; i < n; ++i) writeFx(w, a[i]);
    w.endArray();
}

bool readFx(Reader& r, const Value& e, FxParams& u) {
    if (!e.isObject()) {
        r.fail("fx no es un objeto");
        return false;
    }
    FxParams x;
    const Value* tv = e.get("type");
    if (!tv || !tv->isString() || !fxTypeFromId(tv->s, x.type)) {
        r.fail("fx.type no valido");
        return false;
    }
    if (const Value* pv = e.get("p")) {
        // Un tipo nuevo parte de sus valores de fabrica; el array (v6: 4 valores; v7: fxParamCount) pisa los primeros.
        x = fxDefaults(x.type);
        if (!pv->isArray() || pv->items.size() > static_cast<size_t>(kFxParams)) {
            r.fail("fx.p no valido");
            return false;
        }
        for (size_t k = 0; k < pv->items.size(); ++k) {
            const Value& n = pv->items[k];
            if (!n.isNumber()) {
                r.fail("fx.p no valido");
                return false;
            }
            x.p[k] = static_cast<float>(std::min(std::max(n.n, 0.0), 1.0));
        }
    } else if (x.type != FxType::Off) {
        x = fxDefaults(x.type);
    }
    x.mix = static_cast<float>(r.num(e, "mix", 1.0, 0, 1));
    u = x;
    return r.ok();
}

// Lista de efectos de longitud <= max (los que falten se quedan como estan).
bool readFxArray(Reader& r, const Value* arr, FxParams* out, int max) {
    if (!arr) return true;
    if (!arr->isArray() || arr->items.size() > static_cast<size_t>(max)) {
        r.fail("lista de fx no valida");
        return false;
    }
    for (size_t i = 0; i < arr->items.size(); ++i)
        if (!readFx(r, arr->items[i], out[i])) return false;
    return true;
}

void writeParams(json::Writer& w, const PadParams& p) {
    w.key("params").beginObject();
    w.kvF("gainDb", p.gainDb).kvF("pan", p.pan).kvF("tuneSemis", p.tuneSemis);
    w.kv("mode", p.mode == PadParams::NoteOn ? "noteon" : "oneshot");
    w.kvBool("poly", p.poly).kvInt("chokeGroup", p.chokeGroup);
    w.kvF("attackMs", p.attackMs).kvF("decayMs", p.decayMs).kvF("sustain", p.sustain).kvF("releaseMs", p.releaseMs);
    w.kvF("velSens", p.velSens).kvInt("sampleStart", p.sampleStart).kvInt("sampleEnd", p.sampleEnd);
    w.kvInt("filterType", static_cast<int>(p.filterType)).kvF("cutoffHz", p.cutoffHz).kvF("reso", p.reso);
    // Campos opcionales (no suben la version: ausentes = OFF)
    static const char* const kStretch[4] = {"off", "tape", "beats", "smooth"};
    w.kv("stretch", kStretch[static_cast<int>(p.stretchMode) & 3]).kvF("stretchBars", p.stretchBars);
    w.kvF("filterEnvAmt", p.filterEnvAmt).kvF("filterEnvDecayMs", p.filterEnvDecayMs);
    w.key("send").beginArray();
    for (float v : p.send) w.numF(v);
    w.endArray();
    // v8: EQ parametrico {on, bands[4]: {on, type, freq, gain, q}}
    w.key("eq").beginObject().kvBool("on", p.eq.on);
    w.key("bands").beginArray();
    for (const EqBand& b : p.eq.band) {
        w.beginObject().kvBool("on", b.on).kv("type", eqTypeId(b.type)).kvF("freq", b.freq).kvF("gain", b.gainDb).kvF("q", b.q).endObject();
    }
    w.endArray().endObject();
    w.kv("machine", p.machine < 0 ? "global" : machinePreset(p.machine).id);
    w.endObject();
}

PadParams readParams(Reader& r, const Value& o) {
    PadParams p;
    if (!o.isObject()) {
        r.fail("params no es un objeto");
        return p;
    }
    p.gainDb = static_cast<float>(r.num(o, "gainDb", p.gainDb, -96, 24));
    p.pan = static_cast<float>(r.num(o, "pan", p.pan, -1, 1));
    p.tuneSemis = static_cast<float>(r.num(o, "tuneSemis", p.tuneSemis, -24, 24));
    const Value* m = o.get("mode");
    if (m) {
        if (!m->isString() || (m->s != "oneshot" && m->s != "noteon")) r.fail("params.mode no valido");
        else p.mode = m->s == "noteon" ? PadParams::NoteOn : PadParams::OneShot;
    }
    p.poly = r.boolean(o, "poly", p.poly);
    p.chokeGroup = static_cast<int>(std::lround(r.num(o, "chokeGroup", p.chokeGroup, 0, 64)));
    p.attackMs = static_cast<float>(r.num(o, "attackMs", p.attackMs, 0, 60000));
    p.decayMs = static_cast<float>(r.num(o, "decayMs", p.decayMs, 0, 60000));
    p.sustain = static_cast<float>(r.num(o, "sustain", p.sustain, 0, 1));
    p.releaseMs = static_cast<float>(r.num(o, "releaseMs", p.releaseMs, 0, 60000));
    p.velSens = static_cast<float>(r.num(o, "velSens", p.velSens, 0, 1));
    p.sampleStart = static_cast<uint32_t>(std::llround(r.num(o, "sampleStart", 0, 0, 4294967295.0)));
    p.sampleEnd = static_cast<uint32_t>(std::llround(r.num(o, "sampleEnd", 0, 0, 4294967295.0)));
    p.filterType = static_cast<FilterType>(static_cast<int>(std::lround(r.num(o, "filterType", 0, 0, 3))));
    p.cutoffHz = static_cast<float>(r.num(o, "cutoffHz", p.cutoffHz, 20, 20000));
    p.reso = static_cast<float>(r.num(o, "reso", p.reso, 0, 1));
    if (const Value* sm = o.get("stretch")) {
        if (!sm->isString() || (sm->s != "off" && sm->s != "tape" && sm->s != "beats" && sm->s != "smooth"))
            r.fail("params.stretch no valido");
        else
            p.stretchMode = sm->s == "tape" ? StretchMode::Tape
                            : sm->s == "beats" ? StretchMode::Beats
                            : sm->s == "smooth" ? StretchMode::Smooth
                                                : StretchMode::Off;
    }
    p.stretchBars = stretchSnapBars(static_cast<float>(r.num(o, "stretchBars", p.stretchBars, 0.25, 16)));
    p.filterEnvAmt = static_cast<float>(r.num(o, "filterEnvAmt", p.filterEnvAmt, -4, 4));
    p.filterEnvDecayMs = static_cast<float>(r.num(o, "filterEnvDecayMs", p.filterEnvDecayMs, 1, 60000));
    p.send[0] = static_cast<float>(r.num(o, "sendA", 0.0, 0, 1));  // v4: A y B (ausente, v3 = 0)
    p.send[1] = static_cast<float>(r.num(o, "sendB", 0.0, 0, 1));
    if (const Value* sv = o.get("send")) {                         // v5: 4 envios
        if (!sv->isArray() || sv->items.size() != static_cast<size_t>(kAux)) {
            r.fail("params.send no valido");
        } else {
            for (int k = 0; k < kAux; ++k) {
                const Value& n = sv->items[static_cast<size_t>(k)];
                if (!n.isNumber()) r.fail("params.send no valido");
                else p.send[k] = static_cast<float>(std::min(std::max(n.n, 0.0), 1.0));
            }
        }
    }
    if (const Value* ev = o.get("eq")) {
        if (ev->isArray()) {  // v5..v7: LOW dB, MID dB, MID Hz, HIGH dB -> B1 LOW SHELF 100 Hz, B2 BELL (Q 0,9), B3 plana, B4 HIGH SHELF 8 kHz
            if (ev->items.size() != 4 || !ev->items[0].isNumber() || !ev->items[1].isNumber() || !ev->items[2].isNumber() ||
                !ev->items[3].isNumber()) {
                r.fail("params.eq no valido");
            } else {
                auto db = [](double v) { return static_cast<float>(std::min(std::max(v, -15.0), 15.0)); };
                p.eq.setDefaults();
                p.eq.band[0].gainDb = db(ev->items[0].n);
                p.eq.band[1].gainDb = db(ev->items[1].n);
                p.eq.band[1].freq = static_cast<float>(std::min(std::max(ev->items[2].n, 200.0), 8000.0));
                p.eq.band[1].q = 0.9f;
                p.eq.band[3].gainDb = db(ev->items[3].n);
            }
        } else if (ev->isObject()) {  // v8
            p.eq.on = r.boolean(*ev, "on", true);
            const Value* bv = ev->get("bands");
            if (!bv || !bv->isArray() || bv->items.size() != static_cast<size_t>(kEqBands)) {
                r.fail("params.eq.bands no valido");
            } else {
                for (int k = 0; k < kEqBands; ++k) {
                    const Value& e = bv->items[static_cast<size_t>(k)];
                    if (!e.isObject()) {
                        r.fail("params.eq.bands no valido");
                        break;
                    }
                    EqBand& b = p.eq.band[k];
                    b.on = r.boolean(e, "on", true);
                    const Value* tv = e.get("type");
                    if (!tv || !tv->isString() || !eqTypeFromId(tv->s, b.type)) r.fail("params.eq type no valido");
                    b.freq = static_cast<float>(r.num(e, "freq", b.freq, kEqMinHz, kEqMaxHz));
                    b.gainDb = static_cast<float>(r.num(e, "gain", 0.0, -kEqMaxDb, kEqMaxDb));
                    b.q = static_cast<float>(r.num(e, "q", b.q, kEqMinQ, kEqMaxQ));
                }
            }
        } else {
            r.fail("params.eq no valido");
        }
    }
    if (const Value* mv = o.get("machine")) {  // ausente (version 1) = GLOBAL
        int idx = kMachineGlobal;
        if (!mv->isString() || (mv->s != "global" && !machinePresetFromId(mv->s.c_str(), idx)))
            r.fail("params.machine no valido");
        p.machine = idx;
    }
    return p;
}

}  // namespace

std::string sanitizeProjectName(const std::string& in) {
    std::string o;
    for (unsigned char c : in) {
        if (c < 0x20 || c == 0x7F || c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' || c == '"' ||
            c == '<' || c == '>' || c == '|')
            o += '_';
        else
            o += static_cast<char>(c);
    }
    size_t a = 0;
    while (a < o.size() && (o[a] == ' ' || o[a] == '.' || o[a] == '_')) ++a;
    size_t b = o.size();
    while (b > a && (o[b - 1] == ' ' || o[b - 1] == '.')) --b;
    o = o.substr(a, b - a);
    if (o.size() > 48) {
        size_t cut = 48;
        while (cut > 0 && (static_cast<unsigned char>(o[cut]) & 0xC0) == 0x80) --cut;  // no partir un UTF-8
        o.resize(cut);
        while (!o.empty() && (o.back() == ' ' || o.back() == '.')) o.pop_back();
    }
    const std::string l = lowerAscii(o);
    static const char* const kReserved[] = {"con", "prn", "aux", "nul"};
    bool reserved = false;
    for (const char* r : kReserved)
        if (l == r) reserved = true;
    if (l.size() == 4 && (l.compare(0, 3, "com") == 0 || l.compare(0, 3, "lpt") == 0) && l[3] >= '0' && l[3] <= '9')
        reserved = true;
    if (reserved) o = "P_" + o;
    return o;
}

std::string nextAutoProjectName(const std::string& projectsDir) {
    std::error_code ec;
    for (int i = 1; i < 100000; ++i) {
        char b[24];
        std::snprintf(b, sizeof b, "PROJ_%03d", i);
        if (!fs::exists(P(projectsDir) / P(b), ec)) return b;
    }
    return "PROJ_X";
}

// ---------------------------------------------------------------------------
std::string projectToJson(const ProjectData& d) {
    json::Writer w(true);
    w.beginObject();
    w.kvInt("version", kProjectVersion).kv("name", d.name);
    w.kvInt("savedAt", d.savedAt);
    w.kvNum("bpm", d.bpm).kvF("swing", d.swing);
    w.key("quantize").beginObject().kvBool("on", d.quantOn).kvInt("grid", d.quantGrid).endObject();
    w.kvInt("clickMode", d.clickMode);
    w.kvInt("scale", d.scale).kvInt("root", d.root).kvInt("oct", d.oct);
    w.kvInt("levels16Type", d.levels16Type).kvInt("volumeDb", d.volumeDb);
    {
        const MachineParams m = machineClamp(d.machine);
        w.key("machine").beginObject();
        w.kv("preset", machinePreset(m.preset).id).kvF("rate", m.rate).kvInt("bits", m.bits);
        w.kv("interp", machineInterpId(m.interp)).kvBool("aa", m.aa).kvF("outlp", m.outLpHz).kvF("drive", m.drive);
        w.kvInt("res", m.res).kvBool("dither", m.dither).kvF("outq", m.outQ);
        w.endObject();
    }
    {
        w.key("programs").beginArray();
        for (const ProjectProgram& g : d.programs) {
            w.beginObject();
            w.kvF("vol", g.vol);
            writeFxArray(w, "ins", g.ins, 2);
            w.endObject();
        }
        w.endArray();
        w.key("aux").beginArray();
        for (const ProjectAux& a : d.aux) {
            w.beginObject();
            w.kvF("ret", a.ret);
            writeFxArray(w, "chain", a.chain, 3);
            w.endObject();
        }
        w.endArray();
        w.key("master").beginObject();
        writeFxArray(w, "chain", d.master, 4);
        w.endObject();
    }
    w.key("slots").beginArray();
    for (const ProjectSlot& s : d.slots) {
        w.beginObject();
        w.kvInt("slot", s.slot).kv("file", s.file).kv("name", s.name).kv("source", s.source);
        writeParams(w, s.params);
        writeFxArray(w, "ins", s.ins, 2);
        w.endObject();
    }
    w.endArray();
    w.key("mutes").beginArray();
    for (int m : d.mutes) w.integer(m);
    w.endArray();
    w.kvInt("currentSeq", d.currentSeq);
    w.key("sequences").beginArray();
    for (const ProjectSeq& q : d.seqs) {
        w.beginObject();
        w.kv("name", q.name).kvInt("bars", q.bars);
        w.key("events").beginArray();
        for (const SeqEvent& e : q.events) {
            w.beginObject();
            w.kvInt("tick", e.tick).kvInt("slot", e.slot).kvInt("vel", e.vel).kvInt("durTicks", e.durTicks);
            w.kvInt("tune", e.tune).kvInt("cutoff", e.cutoff).kvInt("length", e.length);
            w.endObject();
        }
        w.endArray();
        w.endObject();
    }
    w.endArray();
    w.key("beatfx").beginObject().kvInt("quant", d.beatQuant).kvBool("latch", d.beatLatch).kvF("wet", d.beatWet).kvBool("multi", d.beatMulti).kvInt("page", d.beatPage).endObject();
    w.key("strip").beginObject().kvBool("spring", d.stripSpring).kvInt("throwAux", d.throwAux);
    w.key("target").beginObject().kvInt("kind", d.stripTarget.kind).kvInt("a", d.stripTarget.a).kvInt("b", d.stripTarget.b);
    w.kvInt("c", d.stripTarget.c).endObject().endObject();
    w.key("song").beginObject().kvBool("mode", d.songMode).kvBool("loop", d.songLoop);
    w.key("steps").beginArray();
    for (const auto& st : d.song) {
        w.beginObject();
        w.kvInt("seq", st.first).kvInt("reps", st.second);
        w.endObject();
    }
    w.endArray();
    w.endObject();
    w.endObject();
    return w.take() + "\n";
}

bool projectFromJson(const std::string& text, ProjectData& out, std::string& err) {
    err.clear();
    Value root;
    json::Limits lim;
    lim.maxBytes = kMaxJsonBytes;
    lim.maxNodes = 1u << 18;
    if (!json::parse(text, root, err, lim)) {
        err = "JSON no valido: " + err;
        return false;
    }
    if (!root.isObject()) {
        err = "project.json no es un objeto";
        return false;
    }
    Reader r;
    ProjectData d;
    d.version = static_cast<int>(r.intReq(root, "version", 1, 1000000));
    if (r.ok() && d.version > kProjectVersion) r.fail("version de proyecto no soportada: " + std::to_string(d.version));
    d.name = r.str(root, "name", 200);
    d.savedAt = static_cast<long long>(r.num(root, "savedAt", 0, 0, 1e15));
    d.bpm = std::round(r.num(root, "bpm", kDefaultTempo, kMinTempo, kMaxTempo) * 10.0) / 10.0;
    d.swing = static_cast<float>(r.num(root, "swing", 50.0, 50.0, 75.0));
    if (const Value* q = root.get("quantize")) {
        if (!q->isObject()) r.fail("quantize no es un objeto");
        else {
            d.quantOn = r.boolean(*q, "on", false);
            d.quantGrid = static_cast<int>(std::lround(r.num(*q, "grid", 4, 0, kGridCount - 1)));
        }
    }
    auto validBars = [](int b) { return b == 1 || b == 2 || b == 4 || b == 8 || b == 16 || b == 32; };
    if (d.version < 3) {  // version 1 y 2: una sola secuencia (la 1)
        d.seqs[0].bars = static_cast<int>(std::lround(r.num(root, "loopBars", kDefaultLengthBars, 1, 8)));
        if (!validBars(d.seqs[0].bars) || d.seqs[0].bars > 8) r.fail("loopBars debe ser 1, 2, 4 u 8");
    }
    d.clickMode = static_cast<int>(std::lround(r.num(root, "clickMode", 1, 0, 2)));
    d.scale = static_cast<int>(std::lround(r.num(root, "scale", 0, 0, 14)));
    d.root = static_cast<int>(std::lround(r.num(root, "root", 0, 0, 11)));
    d.oct = static_cast<int>(std::lround(r.num(root, "oct", 0, -2, 2)));
    d.levels16Type = static_cast<int>(std::lround(r.num(root, "levels16Type", 0, 0, 3)));
    d.volumeDb = static_cast<int>(std::lround(r.num(root, "volumeDb", 0, -40, 6)));
    if (const Value* mo = root.get("machine")) {  // ausente (version 1) = CLEAN
        if (!mo->isObject()) {
            r.fail("machine no es un objeto");
        } else {
            MachineParams m;
            const Value* pv = mo->get("preset");
            if (pv) {
                if (!pv->isString() || !machinePresetFromId(pv->s.c_str(), m.preset)) r.fail("machine.preset no valido");
            }
            m.rate = static_cast<float>(r.num(*mo, "rate", m.rate, kMachineMinRate, kMachineMaxRate));
            m.bits = static_cast<int>(std::lround(r.num(*mo, "bits", 0, 0, 16)));
            if (const Value* iv = mo->get("interp")) {
                if (!iv->isString()) r.fail("machine.interp no valido");
                else if (iv->s == "drop") m.interp = MachineInterp::Drop;
                else if (iv->s == "lin") m.interp = MachineInterp::Lin;
                else if (iv->s == "herm") m.interp = MachineInterp::Herm;
                else r.fail("machine.interp no valido");
            }
            m.aa = r.boolean(*mo, "aa", false);
            m.outLpHz = static_cast<float>(r.num(*mo, "outlp", 0, 0, kMachineMaxOutLp));
            m.drive = static_cast<float>(r.num(*mo, "drive", 0, 0, 100));
            m.res = static_cast<int>(std::lround(r.num(*mo, "res", 960, 96, 960)));
            m.dither = r.boolean(*mo, "dither", false);
            m.outQ = static_cast<float>(r.num(*mo, "outq", kMachineDefaultOutQ, kMachineMinOutQ, kMachineMaxOutQ));  // falta = defecto
            d.machine = machineClamp(m);
        }
    }
    if (d.version < 5) {  // v4: bloque "fx" de 3 unidades -> AUX A/B slot 1 y MASTER slot 1 (ausente, v3 = defaults)
        if (const Value* fo = root.get("fx")) {
            if (!fo->isObject()) {
                r.fail("fx no es un objeto");
            } else {
                if (const Value* un = fo->get("units")) {
                    if (!un->isArray() || un->items.size() > 3) {
                        r.fail("fx.units no valido");
                    } else {
                        for (size_t i = 0; i < un->items.size() && r.ok(); ++i) {
                            FxParams* dst = i == 2 ? &d.master[0] : &d.aux[i].chain[0];
                            readFx(r, un->items[i], *dst);
                        }
                    }
                }
                if (const Value* rv = fo->get("ret")) {
                    if (!rv->isArray() || rv->items.size() != 2 || !rv->items[0].isNumber() || !rv->items[1].isNumber())
                        r.fail("fx.ret no valido");
                    else
                        for (size_t k = 0; k < 2; ++k)
                            d.aux[k].ret = static_cast<float>(std::min(std::max(rv->items[k].n, -60.0), 6.0));
                }
            }
        }
    } else {
        if (const Value* pg = root.get("programs")) {
            if (!pg->isArray() || pg->items.size() > static_cast<size_t>(kBanks)) {
                r.fail("programs no valido");
            } else {
                for (size_t i = 0; i < pg->items.size() && r.ok(); ++i) {
                    const Value& e = pg->items[i];
                    if (!e.isObject()) {
                        r.fail("programs no valido");
                        break;
                    }
                    d.programs[i].vol = static_cast<float>(r.num(e, "vol", 0.0, -60, 6));
                    readFxArray(r, e.get("ins"), d.programs[i].ins, 2);
                }
            }
        }
        if (const Value* ax = root.get("aux")) {
            if (!ax->isArray() || ax->items.size() > static_cast<size_t>(kAux)) {
                r.fail("aux no valido");
            } else {
                for (size_t i = 0; i < ax->items.size() && r.ok(); ++i) {
                    const Value& e = ax->items[i];
                    if (!e.isObject()) {
                        r.fail("aux no valido");
                        break;
                    }
                    d.aux[i].ret = static_cast<float>(r.num(e, "ret", 0.0, -60, 6));
                    if (const Value* ch = e.get("chain")) {  // lo guardado manda sobre los defaults: se parte de OFF
                        for (FxParams& f : d.aux[i].chain) f = FxParams();
                        readFxArray(r, ch, d.aux[i].chain, 3);
                    }
                }
            }
        }
        if (const Value* ms = root.get("master")) {
            if (!ms->isObject()) r.fail("master no es un objeto");
            else readFxArray(r, ms->get("chain"), d.master, 4);
        }
    }

    if (const Value* sl = root.get("slots")) {
        if (!sl->isArray() || sl->items.size() > static_cast<size_t>(kSlots)) r.fail("slots no valido");
        else {
            std::vector<bool> seen(kSlots, false);
            for (const Value& e : sl->items) {
                if (!r.ok()) break;
                if (!e.isObject()) {
                    r.fail("slot no es un objeto");
                    break;
                }
                ProjectSlot ps;
                ps.slot = static_cast<int>(r.intReq(e, "slot", 0, kSlots - 1));
                if (r.ok() && seen[static_cast<size_t>(ps.slot)]) r.fail("slot repetido: " + std::to_string(ps.slot));
                if (r.ok()) seen[static_cast<size_t>(ps.slot)] = true;
                ps.file = r.str(e, "file", 300);
                if (r.ok() && !safeRelativeSamplePath(ps.file)) r.fail("ruta de sample no valida: " + ps.file);
                ps.name = r.str(e, "name", 200);
                ps.source = r.str(e, "source", 1000);
                if (const Value* pv = e.get("params")) ps.params = readParams(r, *pv);
                readFxArray(r, e.get("ins"), ps.ins, 2);
                d.slots.push_back(std::move(ps));
            }
        }
    }
    if (const Value* mu = root.get("mutes")) {
        if (!mu->isArray() || mu->items.size() > static_cast<size_t>(kSlots)) r.fail("mutes no valido");
        else
            for (const Value& e : mu->items) {
                if (!e.isNumber() || e.n != std::floor(e.n) || e.n < 0 || e.n >= kSlots) {
                    r.fail("mute no valido");
                    break;
                }
                d.mutes.push_back(static_cast<int>(e.n));
            }
    }
    auto readEvents = [&](const Value& arr, std::vector<SeqEvent>& out) {
        if (!arr.isArray() || arr.items.size() > kMaxSeqEvents) {
            r.fail("sequence no valido o demasiado larga");
            return;
        }
        for (const Value& e : arr.items) {
            if (!e.isObject()) {
                r.fail("evento no es un objeto");
                return;
            }
            SeqEvent ev;
            ev.tick = static_cast<uint32_t>(r.intReq(e, "tick", 0, static_cast<long long>(kMaxLengthBars) * kTicksPerBar - 1));
            ev.slot = static_cast<uint16_t>(r.intReq(e, "slot", 0, kSlots - 1));
            ev.vel = static_cast<uint8_t>(r.intReq(e, "vel", 1, 127));
            ev.durTicks = static_cast<uint32_t>(r.intReq(e, "durTicks", 0, 1LL << 30));
            ev.tune = static_cast<int8_t>(r.intReq(e, "tune", -kMaxHitTune, kMaxHitTune));
            ev.cutoff = static_cast<uint8_t>(r.intReq(e, "cutoff", 0, 255));
            ev.length = static_cast<uint8_t>(r.intReq(e, "length", 0, 255));
            if (!r.ok()) return;
            out.push_back(ev);
        }
    };
    if (d.version < 3) {
        if (const Value* sq = root.get("sequence")) readEvents(*sq, d.seqs[0].events);
    } else {
        d.currentSeq = static_cast<int>(std::lround(r.num(root, "currentSeq", 0, 0, kSequenceCount - 1)));
        if (const Value* sqs = root.get("sequences")) {
            if (!sqs->isArray() || sqs->items.size() > static_cast<size_t>(kSequenceCount)) r.fail("sequences no valido");
            else
                for (size_t i = 0; i < sqs->items.size() && r.ok(); ++i) {
                    const Value& q = sqs->items[i];
                    if (!q.isObject()) {
                        r.fail("secuencia no es un objeto");
                        break;
                    }
                    ProjectSeq& ps = d.seqs[i];
                    ps.name = r.str(q, "name", 48);
                    ps.bars = static_cast<int>(std::lround(r.num(q, "bars", kDefaultLengthBars, 1, kMaxLengthBars)));
                    if (!validBars(ps.bars)) r.fail("bars de la secuencia no valido");
                    if (const Value* ev = q.get("events")) readEvents(*ev, ps.events);
                }
        }
        if (const Value* so = root.get("song")) {
            if (!so->isObject()) {
                r.fail("song no es un objeto");
            } else {
                d.songMode = r.boolean(*so, "mode", false);
                d.songLoop = r.boolean(*so, "loop", false);
                if (const Value* st = so->get("steps")) {
                    if (!st->isArray() || st->items.size() > static_cast<size_t>(kMaxSongSteps)) {
                        r.fail("song.steps no valido");
                    } else {
                        for (const Value& e : st->items) {
                            if (!e.isObject()) {
                                r.fail("paso de song no valido");
                                break;
                            }
                            const int sq = static_cast<int>(r.intReq(e, "seq", 0, kSequenceCount - 1));
                            const int rp = static_cast<int>(r.intReq(e, "reps", 1, kMaxSongReps));
                            if (!r.ok()) break;
                            d.song.emplace_back(sq, rp);
                        }
                    }
                }
            }
        }
    }
    if (const Value* bf = root.get("beatfx")) {  // v6; ausente (v5 o anterior) = defaults
        if (!bf->isObject()) {
            r.fail("beatfx no es un objeto");
        } else {
            d.beatQuant = static_cast<int>(std::lround(r.num(*bf, "quant", 1, 0, 4)));
            d.beatLatch = r.boolean(*bf, "latch", false);
            d.beatWet = static_cast<float>(r.num(*bf, "wet", 1.0, 0.0, 1.0));
            d.beatMulti = r.boolean(*bf, "multi", true);                                    // v7; ausente = ON
            d.beatPage = static_cast<int>(std::lround(r.num(*bf, "page", 1, 1, 2)));       // v7; ausente = pagina 1
        }
    }
    if (const Value* sp = root.get("strip")) {
        if (!sp->isObject()) {
            r.fail("strip no es un objeto");
        } else {
            d.stripSpring = r.boolean(*sp, "spring", false);
            d.throwAux = static_cast<int>(std::lround(r.num(*sp, "throwAux", 1, 0, kAux - 1)));
            if (const Value* tg = sp->get("target")) {
                if (!tg->isObject()) {
                    r.fail("strip.target no es un objeto");
                } else {
                    d.stripTarget.kind = static_cast<int>(std::lround(r.num(*tg, "kind", 0, 0, 100)));
                    d.stripTarget.a = static_cast<int>(std::lround(r.num(*tg, "a", 0, 0, 100000)));
                    d.stripTarget.b = static_cast<int>(std::lround(r.num(*tg, "b", 0, 0, 100000)));
                    d.stripTarget.c = static_cast<int>(std::lround(r.num(*tg, "c", 0, 0, 100000)));
                }
            }
        }
    }
    if (!r.ok()) {
        err = r.err;
        return false;
    }
    out = std::move(d);
    return true;
}

// ---------------------------------------------------------------------------
bool saveProjectDir(const std::string& projectsDir, const std::string& id, const ProjectData& d, std::string& err) {
    err.clear();
    if (projectsDir.empty() || id.empty()) {
        err = "sin carpeta de proyectos";
        return false;
    }
    std::error_code ec;
    const fs::path base = P(projectsDir);
    fs::create_directories(base, ec);
    if (ec) {
        err = "no se pudo crear la carpeta de proyectos: " + ec.message();
        return false;
    }
    const fs::path target = base / P(id);
    const fs::path tmp = base / P("_tmp_" + id);
    const fs::path old = base / P("_old_" + id);
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp / "samples", ec);
    if (ec) {
        err = "no se pudo crear la carpeta temporal: " + ec.message();
        return false;
    }
    auto bail = [&](const std::string& m) {
        std::error_code e2;
        fs::remove_all(tmp, e2);
        err = m;
        return false;
    };
    ProjectData pd = d;
    // Varios slots pueden compartir el MISMO Sample (troceo en modo PADS): se escribe un solo WAV y todos lo referencian.
    std::map<const Sample*, std::string> written;
    for (ProjectSlot& s : pd.slots) {
        if (!s.sample) return bail("slot " + std::to_string(s.slot) + " sin sample");
        const auto dup = written.find(s.sample.get());
        if (dup != written.end()) {
            s.file = dup->second;
            continue;
        }
        char nn[16];
        std::snprintf(nn, sizeof nn, "%03d_", s.slot);
        s.file = std::string("samples/") + nn + safeStem(s.name.empty() ? s.sample->name : s.name) + ".wav";
        if (!writeWavFloat32((tmp / P(s.file)).u8string(), *s.sample)) return bail("no se pudo escribir " + s.file);
        written[s.sample.get()] = s.file;
    }
    const std::string js = projectToJson(pd);
    if (!writeBytes(tmp / "project.json", js.data(), js.size())) return bail("no se pudo escribir project.json");

    fs::remove_all(old, ec);
    bool hadOld = false;
    if (fs::exists(target, ec)) {
        fs::rename(target, old, ec);
        if (ec) return bail("no se pudo reemplazar el proyecto anterior: " + ec.message());
        hadOld = true;
    }
    fs::rename(tmp, target, ec);
    if (ec) {
        const std::string m = "no se pudo mover el proyecto: " + ec.message();
        std::error_code e2;
        if (hadOld) fs::rename(old, target, e2);  // deshacer
        return bail(m);
    }
    fs::remove_all(old, ec);
    return true;
}

bool projectExists(const std::string& projectsDir, const std::string& id) {
    if (projectsDir.empty() || id.empty()) return false;
    std::error_code ec;
    return fs::is_regular_file(P(projectsDir) / P(id) / "project.json", ec);
}

bool projectStamp(const std::string& projectsDir, const std::string& id, std::string& name, long long& savedAtMs) {
    name.clear();
    savedAtMs = 0;
    if (!projectExists(projectsDir, id)) return false;
    const fs::path pj = P(projectsDir) / P(id) / "project.json";
    std::vector<uint8_t> bytes;
    std::string err;
    ProjectData d;
    if (!readBytes(pj, kMaxJsonBytes, bytes, err)) return false;
    if (!projectFromJson(std::string(bytes.begin(), bytes.end()), d, err)) return false;
    name = d.name;
    savedAtMs = d.savedAt;
    if (savedAtMs <= 0) {  // respaldo: mtime del archivo, pasado al reloj de pared (C++17: sin clock_cast)
        std::error_code ec;
        const fs::file_time_type ft = fs::last_write_time(pj, ec);
        if (ec) return false;
        const auto sysNow = std::chrono::system_clock::now();
        const auto fileNow = fs::file_time_type::clock::now();
        const auto at = sysNow + std::chrono::duration_cast<std::chrono::system_clock::duration>(ft - fileNow);
        savedAtMs = std::chrono::duration_cast<std::chrono::milliseconds>(at.time_since_epoch()).count();
    }
    return true;
}

bool loadProjectDir(const std::string& projectsDir, const std::string& id, ProjectData& out, std::string& err) {
    err.clear();
    if (projectsDir.empty() || id.empty() || id.find_first_of("/\\") != std::string::npos || id == "." || id == "..") {
        err = "proyecto no valido";
        return false;
    }
    const fs::path dir = P(projectsDir) / P(id);
    std::vector<uint8_t> bytes;
    if (!readBytes(dir / "project.json", kMaxJsonBytes, bytes, err)) return false;
    ProjectData d;
    if (!projectFromJson(std::string(bytes.begin(), bytes.end()), d, err)) return false;
    std::map<std::string, std::shared_ptr<const Sample>> loaded;  // slots que comparten archivo comparten Sample
    for (ProjectSlot& s : d.slots) {
        std::string e2;
        const auto shared = loaded.find(s.file);
        if (shared != loaded.end()) {
            const uint32_t fr = static_cast<uint32_t>(std::min<size_t>(shared->second->frames(), 0xFFFFFFFFu));
            if (s.params.sampleEnd > fr) s.params.sampleEnd = 0;
            if (s.params.sampleStart >= fr) s.params.sampleStart = 0;
            s.sample = shared->second;
            continue;
        }
        if (!readBytes(dir / P(s.file), kMaxWavBytes, bytes, e2)) {
            err = "falta " + s.file;
            return false;
        }
        std::string name = s.name.empty() ? fs::path(P(s.file)).stem().u8string() : s.name;
        auto smp = loadWavFromMemory(bytes.data(), bytes.size(), name, e2);
        if (!smp) {
            err = s.file + ": " + e2;
            return false;
        }
        const uint32_t frames = static_cast<uint32_t>(std::min<size_t>(smp->frames(), 0xFFFFFFFFu));
        if (s.params.sampleEnd > frames) s.params.sampleEnd = 0;
        if (s.params.sampleStart >= frames) s.params.sampleStart = 0;
        loaded[s.file] = smp;
        s.sample = std::move(smp);
    }
    out = std::move(d);
    return true;
}

std::vector<ProjectListing> listProjectDirs(const std::string& projectsDir) {
    std::vector<ProjectListing> out;
    if (projectsDir.empty()) return out;
    std::error_code ec;
    fs::directory_iterator it(P(projectsDir), fs::directory_options::skip_permission_denied, ec);
    if (ec) return out;
    ProjectListing autosave;
    bool haveAuto = false;
    for (const fs::directory_iterator end; it != end; it.increment(ec)) {
        if (ec) break;
        std::error_code e2;
        if (!it->is_directory(e2)) continue;
        const std::string name = it->path().filename().u8string();
        if (name == kAutosaveId) {
            if (fs::is_regular_file(it->path() / "project.json", e2)) {
                autosave.id = name;
                autosave.name = "SESION ANTERIOR";
                autosave.autosave = true;
                haveAuto = true;
            }
            continue;
        }
        if (name.empty() || name[0] == '_' || name[0] == '.') continue;
        if (!fs::is_regular_file(it->path() / "project.json", e2)) continue;
        ProjectListing l;
        l.id = l.name = name;
        out.push_back(std::move(l));
    }
    std::sort(out.begin(), out.end(), [](const ProjectListing& a, const ProjectListing& b) {
        const std::string la = lowerAscii(a.name), lb = lowerAscii(b.name);
        return la != lb ? la < lb : a.name < b.name;
    });
    if (haveAuto) out.insert(out.begin(), autosave);
    return out;
}

}  // namespace mk2::app
