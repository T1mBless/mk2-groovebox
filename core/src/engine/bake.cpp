#include "mk2/engine/bake.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <vector>

namespace mk2 {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr float kBakeMasterDb = -12.0f;  // margen para que el soft-clip del master no toque el render
constexpr float kBakePeak = 0.8912509f;  // -1 dBFS
constexpr int kBlock = 512;
constexpr int kTail = 600;  // los ultimos frames se renderizan de uno en uno para fijar el final exacto

}  // namespace

const char* bakeQualityName(int q) {
    static const char* const n[kBakeQualityCount] = {"HI-FI", "STD", "LONG", "LO-FI"};
    return n[q < 0 ? 0 : (q >= kBakeQualityCount ? kBakeQualityCount - 1 : q)];
}

int bakeQualityMachine(int q, MachineParams& global) {
    switch (q) {
        case 0: return 4;  // lofi32
        case 1: return 5;  // lofi16
        case 2: {          // LONG: 11025 Hz, 12 bits, LIN, AA, OutLP 4800
            MachineParams m;
            m.preset = kMachineCustom;
            m.rate = 11025.0f;
            m.bits = 12;
            m.interp = MachineInterp::Lin;
            m.aa = true;
            m.outLpHz = 4800.0f;
            m.drive = 0.0f;
            m.dither = false;
            m.res = global.res;
            global = machineClamp(m);
            return kMachineCustom;
        }
        default: return 6;  // lofi8
    }
}

bool bakeStretches(const PadParams& pad, size_t frames, int sampleRate, double bpm) {
    std::uint32_t s = 0, e = 0;
    return pad.stretchMode != StretchMode::Off && bpm > 0.0 && stretchRegion(pad.sampleStart, pad.sampleEnd, frames, s, e) &&
           stretchCheck(pad.stretchMode, e - s, sampleRate, pad.stretchBars, bpm) == StretchFit::Ok;
}

std::shared_ptr<Sample> bakeRender(const std::shared_ptr<const Sample>& src, const PadParams& pad,
                                   const MachineParams& global, int engineRate, const BakeOptions& o, std::string& err,
                                   bool* truncated) {
    err.clear();
    if (truncated) *truncated = false;
    if (!src || src->frames() == 0 || src->channels < 1 || src->channels > 2 || engineRate <= 0) {
        err = "EMPTY";
        return nullptr;
    }
    const size_t frames = src->frames();
    const int ch = src->channels;

    // Parametros del pad "neutros" salvo lo marcado.
    PadParams t = pad;
    t.gainDb = 0.0f;
    t.pan = 0.0f;
    t.velSens = 0.0f;
    t.poly = true;
    t.chokeGroup = 0;
    if (!o.tune) t.tuneSemis = 0.0f;
    if (!o.trim) t.sampleStart = t.sampleEnd = 0;
    if (!o.filt) t.filterType = FilterType::Off;
    if (!o.mach) t.machine = kMachineClean;
    if (!o.env) {
        t.attackMs = 0.0f;
        t.decayMs = 0.0f;
        t.sustain = 1.0f;
    }
    MachineParams gm = o.mach ? global : MachineParams();
    // STRETCH: se hornea lo que se oye (la region estirada), asi que la region del pad manda aunque no se marque el trim.
    const bool stretched = bakeStretches(pad, frames, src->sampleRate, o.bpm);
    std::shared_ptr<const StretchRender> sr;
    double tape = 1.0;
    if (stretched) {
        t.sampleStart = pad.sampleStart;
        t.sampleEnd = pad.sampleEnd;
        std::uint32_t a = 0, b = 0;
        stretchRegion(pad.sampleStart, pad.sampleEnd, frames, a, b);
        const double ratio = stretchRatio(b - a, src->sampleRate, pad.stretchBars, o.bpm);
        if (pad.stretchMode == StretchMode::Tape) {
            tape = 1.0 / ratio;
        } else {
            sr = stretchRender(src, a, b, pad.stretchMode, ratio * static_cast<double>(b - a));
            if (!sr) {
                err = "STRETCH";
                return nullptr;
            }
        }
    } else {
        t.stretchMode = StretchMode::Off;
    }

    auto sm = std::make_unique<Sampler>();
    sm->prepare(engineRate, kBlock);
    sm->setMasterGainDb(kBakeMasterDb);
    sm->setTempoBpm(o.bpm);
    if (!sm->setSample(0, src) || !sm->setPadParams(0, t) || !sm->setMachine(gm) || (sr && !sm->setStretch(0, sr))) {
        err = "QUEUE";
        return nullptr;
    }
    sm->beginBlock();  // aplica los comandos
    std::vector<float> blk(static_cast<size_t>(2 * kBlock), 0.0f);
    for (int i = 0; i < 2; ++i) sm->renderPart(blk.data(), kBlock);  // el master llega a su ganancia

    // Frames esperados (misma cuenta que startVoice).
    const double tuneSt = std::min(24.0, std::max(-24.0, static_cast<double>(t.tuneSemis)));
    const double step = (static_cast<double>(src->sampleRate) / static_cast<double>(engineRate)) * std::pow(2.0, tuneSt / 12.0);
    const size_t end = t.sampleEnd > 0 ? std::min<size_t>(t.sampleEnd, frames) : frames;
    const size_t start = t.sampleStart;
    if (start >= end) {
        err = "NOTHING TO BAKE";
        return nullptr;
    }
    const double regionLen = sr ? sr->length : static_cast<double>(end - start);
    const size_t est = static_cast<size_t>(std::ceil(regionLen / (step * tape) - 1e-9));
    const size_t limit = static_cast<size_t>(static_cast<double>(engineRate) * kBakeMaxSeconds);

    // Compensacion exacta de lo que hace startVoice con vel 127, velSens 0, 0 dB y pan central.
    const float pl = static_cast<float>(std::cos((0.0 + 1.0) * kPi / 4.0));
    const float gainC = ch >= 2 ? std::min(1.0f, pl * 1.41421356f) : pl;
    const float master = std::pow(10.0f, kBakeMasterDb / 20.0f);
    const float scale = static_cast<float>(1.0 / (static_cast<double>(gainC) * static_cast<double>(master)));

    // Con ENV y modo NoteOn el golpe se suelta para que quepa su release al final del sample.
    const bool needOff = o.env && t.mode == PadParams::NoteOn;
    const size_t relFrames = static_cast<size_t>(std::max(1, static_cast<int>(t.releaseMs * 0.001 * engineRate)));
    const size_t offFrame = est > relFrames ? est - relFrames : 0;
    bool offDone = !needOff;

    auto out = std::make_shared<Sample>();
    out->sampleRate = engineRate;
    out->channels = ch;
    out->data.reserve(std::min(est, limit) * static_cast<size_t>(ch) + 64);

    sm->noteOnNow(0, 127);
    size_t total = 0;
    bool done = false;
    while (total < limit && !done) {
        const size_t rem = est > total ? est - total : 0;
        size_t chunk = rem > static_cast<size_t>(kTail) ? static_cast<size_t>(kBlock) : 1;
        if (!offDone) {
            if (total >= offFrame) {
                sm->noteOffNow(0);
                offDone = true;
            } else {
                chunk = std::min(chunk, offFrame - total);
            }
        }
        chunk = std::min(chunk, limit - total);
        sm->renderPart(blk.data(), static_cast<int>(chunk));
        done = sm->activeVoices() == 0;
        size_t keep = chunk;
        if (done) {
            if (chunk == 1) {
                keep = 0;  // la voz se desactiva al INICIO de la muestra siguiente: ese frame no se escribio
            } else {
                while (keep > 0 && blk[2 * (keep - 1)] == 0.0f && blk[2 * (keep - 1) + 1] == 0.0f) --keep;
            }
        }
        for (size_t i = 0; i < keep; ++i) {
            out->data.push_back(blk[2 * i] * scale);
            if (ch >= 2) out->data.push_back(blk[2 * i + 1] * scale);
        }
        total += keep;
    }
    sm->collectGarbage();
    if (truncated) *truncated = !done && total >= limit;
    if (out->data.empty()) {
        err = "NOTHING TO BAKE";
        return nullptr;
    }
    if (o.normalize) {
        float pk = 0.0f;
        for (float v : out->data) pk = std::max(pk, std::fabs(v));
        if (pk > 0.0f) {
            const float k = kBakePeak / pk;
            for (float& v : out->data) v *= k;
        }
    }
    return out;
}

void bakeResetParams(PadParams& p, const BakeOptions& o, size_t oldFrames, size_t newFrames) {
    if (o.tune) p.tuneSemis = 0.0f;
    if (o.mach) p.machine = kMachineClean;
    if (o.filt) p.filterType = FilterType::Off;
    p.stretchMode = StretchMode::Off;  // lo estirado ya esta en el sample (y BAKE deja el pad sin stretch)
    if (o.env) {
        const PadParams d;
        p.attackMs = 0.0f;
        p.decayMs = 0.0f;
        p.sustain = 1.0f;
        p.releaseMs = d.releaseMs;
    }
    if (o.trim) {
        p.sampleStart = 0;
        p.sampleEnd = 0;
    } else if (oldFrames > 0 && newFrames != oldFrames) {
        const double k = static_cast<double>(newFrames) / static_cast<double>(oldFrames);
        const size_t nf = std::max<size_t>(newFrames, 1);
        if (p.sampleStart > 0)
            p.sampleStart = static_cast<uint32_t>(std::min<size_t>(static_cast<size_t>(std::llround(p.sampleStart * k)), nf - 1));
        if (p.sampleEnd > 0) {
            const size_t e = static_cast<size_t>(std::llround(p.sampleEnd * k));
            p.sampleEnd = e >= nf ? 0u : static_cast<uint32_t>(std::max<size_t>(e, static_cast<size_t>(p.sampleStart) + 1));
        }
    }
}

std::string bakeNextName(const std::string& name) {
    size_t tilde = name.find_last_of('~');
    int n = 0;
    std::string base = name;
    if (tilde != std::string::npos && tilde + 1 < name.size() && name.size() - tilde - 1 <= 6) {
        bool digits = true;
        for (size_t i = tilde + 1; i < name.size(); ++i)
            if (name[i] < '0' || name[i] > '9') digits = false;
        if (digits) {
            n = std::atoi(name.c_str() + tilde + 1);
            base = name.substr(0, tilde);
        }
    }
    return base + "~" + std::to_string(n + 1);
}

}  // namespace mk2
