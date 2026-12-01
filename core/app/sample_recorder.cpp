#include "sample_recorder.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>

#include "mk2/engine/sample_edit.hpp"

namespace mk2::app {
namespace {

constexpr std::size_t kBlockFrames = 1u << 16;  // frames por bloque del buffer de grabacion
constexpr std::size_t kEnvFrames = 256;          // frames por valor de la envolvente (onda en vivo)
constexpr std::size_t kChunk = 4096;
constexpr std::size_t kRingFrames = 1u << 17;    // anillo de captura: ~2,7 s a 48 kHz
constexpr std::size_t kMonRingFrames = 1u << 14;
constexpr std::size_t kMonScratchFrames = 16384;
constexpr int kMonBlock = 1024;

float dbToLin(double db) { return static_cast<float>(std::pow(10.0, db / 20.0)); }

}  // namespace

double recLenBars(int idx) {
    static const double v[kRecLenCount] = {0.0, 0.5, 1.0, 2.0, 4.0, 8.0, 16.0};
    return idx >= 0 && idx < kRecLenCount ? v[idx] : 0.0;
}

const char* recStateId(RecState s) {
    switch (s) {
        case RecState::Idle: return "idle";
        case RecState::Armed: return "armed";
        case RecState::Recording: return "recording";
        case RecState::Processing: return "processing";
        case RecState::Done: return "done";
        case RecState::Error: return "error";
    }
    return "idle";
}

// ---------------------------------------------------------------------------
// Proceso de la toma (offline)
// ---------------------------------------------------------------------------
std::shared_ptr<Sample> recProcessTake(std::vector<std::vector<float>>& blocks, std::size_t bf, std::size_t frames,
                                       int channels, int rate, bool trim, float trimLin, bool norm, float normLin) {
    if (frames == 0 || channels < 1 || channels > 2 || bf == 0) return nullptr;
    const std::size_t ch = static_cast<std::size_t>(channels);
    auto at = [&](std::size_t f, std::size_t c) { return blocks[f / bf][(f % bf) * ch + c]; };
    std::size_t a = 0, b = frames;
    if (trim) {
        std::size_t first = frames, last = 0;
        for (std::size_t f = 0; f < frames; ++f) {
            float m = std::fabs(at(f, 0));
            if (ch == 2) m = std::max(m, std::fabs(at(f, 1)));
            if (m >= trimLin) {
                if (first == frames) first = f;
                last = f;
            }
        }
        if (first != frames) {
            a = first;
            b = last + 1;
        }
    }
    auto out = std::make_shared<Sample>();
    out->sampleRate = rate;
    out->channels = channels;
    out->data.resize((b - a) * ch);
    for (std::size_t bi = 0; bi < a / bf && bi < blocks.size(); ++bi) std::vector<float>().swap(blocks[bi]);
    float peak = 0.0f;
    std::size_t o = 0;
    for (std::size_t f = a; f < b; ++f) {
        const std::size_t bi = f / bf;
        const float* src = &blocks[bi][(f % bf) * ch];
        for (std::size_t c = 0; c < ch; ++c) {
            const float v = src[c];
            out->data[o++] = v;
            peak = std::max(peak, std::fabs(v));
        }
        if (f % bf == bf - 1) std::vector<float>().swap(blocks[bi]);
    }
    blocks.clear();
    if (norm && peak > 1e-6f) {
        const float g = normLin / peak;
        for (float& v : out->data) v *= g;
    }
    const std::size_t kept = b - a;
    const std::size_t nf = std::min<std::size_t>(static_cast<std::size_t>(rate) * kRecFadeMs / 1000, kept / 2);
    for (std::size_t i = 0; i < nf; ++i) {
        const float g = static_cast<float>(i) / static_cast<float>(nf);
        for (std::size_t c = 0; c < ch; ++c) {
            out->data[i * ch + c] *= g;
            out->data[(kept - 1 - i) * ch + c] *= g;
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
struct SampleRecorder::Take {
    int rate = 48000, ch = 2;
    std::vector<std::vector<float>> blocks;
    std::size_t frames = 0, target = 0, maxFrames = 0;
    std::vector<float> env;
    float envAcc = 0.0f;
    std::size_t envCnt = 0;
};

struct SampleRecorder::Hist {
    std::vector<float> buf;
    std::size_t cap = 0;
    std::uint64_t base = 0, count = 0;
    void init(std::size_t frames, std::uint64_t startPos) {
        cap = std::max<std::size_t>(frames, 64);
        buf.assign(cap * 2, 0.0f);
        base = startPos;
        count = 0;
    }
    void append(const float* st, std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) {
            const std::size_t k = static_cast<std::size_t>((count + i) % cap) * 2;
            buf[k] = st[2 * i];
            buf[k + 1] = st[2 * i + 1];
        }
        count += n;
    }
    std::uint64_t endPos() const { return base + count; }
    std::uint64_t oldest() const { return base + (count > cap ? count - cap : 0); }
};

SampleRecorder::SampleRecorder(Engine& eng) : eng_(eng) {
    ring_.reserve(kRingFrames);
    mon_.reserve(kMonRingFrames);
    monScratch_.assign(kMonScratchFrames * 2, 0.0f);
    scratch_.assign(kChunk * 2, 0.0f);
}

SampleRecorder::~SampleRecorder() { shutdown(); }

void SampleRecorder::shutdown() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        run_ = false;
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
    std::shared_ptr<audio::AudioInput> in;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (inputOpen_) in = input_;
        inputOpen_ = false;
    }
    if (in) in->stop();
    eng_.setMasterTap(false);
}

void SampleRecorder::setAudioInput(std::shared_ptr<audio::AudioInput> in) {
    std::shared_ptr<audio::AudioInput> old;
    {
        std::lock_guard<std::mutex> lk(mu_);
        old = input_;
        input_ = std::move(in);
        openFailSig_.clear();
    }
    cv_.notify_all();
    (void)old;  // si estaba abierta, el hilo la cierra (wantInput cambia) o la sustituye
}

void SampleRecorder::setPermission(bool granted) {
    {
        std::lock_guard<std::mutex> lk(mu_);
        permission_ = granted;
        openFailSig_.clear();
        if (!granted && cfg_.src == RecSrc::Input) {
            const RecState s = state();
            if (s == RecState::Armed || s == RecState::Recording) setErrorLocked("SIN PERMISO DE MICROFONO");
        }
    }
    cv_.notify_all();
}

bool SampleRecorder::permission() const {
    std::lock_guard<std::mutex> lk(mu_);
    return permission_;
}

void SampleRecorder::setCallbacks(Callbacks cb) {
    std::lock_guard<std::mutex> lk(mu_);
    cb_ = std::move(cb);
}

void SampleRecorder::ensureThread() {
    if (thread_.joinable()) return;
    run_ = true;
    thread_ = std::thread([this] { loop(); });
}

void SampleRecorder::setLive(const RecParams& p, bool pageOpen) {
    {
        std::lock_guard<std::mutex> lk(mu_);
        live_ = p;
        pageOpen_ = pageOpen;
        gain_.store(dbToLin(p.gainDb), std::memory_order_relaxed);
        monGain_.store(dbToLin(p.monVolDb), std::memory_order_relaxed);
        monOn_.store(p.monitor && p.src == RecSrc::Input, std::memory_order_relaxed);
        if (!pageOpen) openFailSig_.clear();
        const bool active = state() == RecState::Armed || state() == RecState::Recording;
        if (pageOpen || active || thread_.joinable()) ensureThread();
    }
    cv_.notify_all();
}

bool SampleRecorder::arm(const RecParams& p, int destSlot, bool immediate, double bpm) {
    std::lock_guard<std::mutex> lk(mu_);
    const RecState s = state();
    if (s == RecState::Armed || s == RecState::Recording || s == RecState::Processing) return false;
    error_.clear();
    if (p.src == RecSrc::Input) {
        if (!permission_) {
            error_ = "SIN PERMISO DE MICROFONO";
            setState(RecState::Error);
            return false;
        }
        if (!input_) {
            error_ = "SIN ENTRADA DE AUDIO";
            setState(RecState::Error);
            return false;
        }
    }
    cfg_ = p;
    if (cfg_.mode == RecMode::Sync && immediate) cfg_.mode = RecMode::Now;
    immediate_ = immediate;
    bpm_ = bpm;
    dest_ = destSlot;
    openFailSig_.clear();
    note_.clear();
    cmd_ = Cmd::Arm;
    setState(RecState::Armed);
    ensureThread();
    cv_.notify_all();
    return true;
}

void SampleRecorder::abortLocked(bool) {
    take_.reset();
    hist_.reset();
    syncWait_.store(false, std::memory_order_relaxed);
    needProcess_ = false;
    cmd_ = Cmd::None;
    if (eng_.masterTapOn()) eng_.setMasterTap(false);
}

void SampleRecorder::setErrorLocked(const std::string& m) {
    abortLocked(false);
    error_ = m;
    setState(RecState::Error);
    evEnd_ = true;
    evSaved_ = false;
}

void SampleRecorder::cancel() {
    std::lock_guard<std::mutex> lk(mu_);
    const RecState s = state();
    if (s != RecState::Armed && s != RecState::Recording) return;
    abortLocked(true);
    setState(RecState::Idle);
    cv_.notify_all();
}

void SampleRecorder::stopAndSave() {
    std::unique_lock<std::mutex> lk(mu_);
    const RecState s = state();
    if (s == RecState::Recording) {
        cmd_ = Cmd::Stop;
        cv_.notify_all();
    } else if (s == RecState::Armed) {
        abortLocked(true);
        setState(RecState::Idle);
    }
}

void SampleRecorder::clearResult() {
    std::lock_guard<std::mutex> lk(mu_);
    const RecState s = state();
    if (s == RecState::Done || s == RecState::Error) {
        error_.clear();
        setState(RecState::Idle);
    }
}

void SampleRecorder::fail(const std::string& message) {
    {
        std::lock_guard<std::mutex> lk(mu_);
        const RecState s = state();
        if (s != RecState::Armed && s != RecState::Recording) return;
        setErrorLocked(message);
    }
    cv_.notify_all();
}

bool SampleRecorder::inputTakeActive() const {
    std::lock_guard<std::mutex> lk(mu_);
    const RecState s = state();
    return (s == RecState::Armed || s == RecState::Recording) && cfg_.src == RecSrc::Input;
}

RecStatus SampleRecorder::status() const {
    std::lock_guard<std::mutex> lk(mu_);
    RecStatus st;
    st.state = state();
    st.error = error_;
    st.note = note_;
    st.peakL = peakL_.load(std::memory_order_relaxed);
    st.peakR = peakR_.load(std::memory_order_relaxed);
    st.inputOpen = inputOpen_;
    st.dropped = ring_.dropped() + eng_.masterTap().dropped();
    const bool taking = st.state == RecState::Armed || st.state == RecState::Recording;
    if (taking && take_) {
        st.seconds = static_cast<double>(take_->frames) / take_->rate;
        const std::size_t lim = take_->target ? take_->target : take_->maxFrames;
        st.maxSeconds = static_cast<double>(lim) / take_->rate;
    } else {
        st.seconds = (st.state == RecState::Done) ? doneSeconds_ : 0.0;
        const RecParams& p = taking ? cfg_ : live_;
        const double bars = recLenBars(p.lenIdx);
        const double tempo = (taking && bpm_ > 0.0) ? bpm_ : eng_.snapshotStatus().tempo;
        st.maxSeconds = bars > 0.0 && tempo > 0.0 ? std::min<double>(bars * 4.0 * 60.0 / tempo, kRecMaxSeconds)
                                                  : static_cast<double>(kRecMaxSeconds);
    }
    return st;
}

bool SampleRecorder::peaks(int buckets, std::vector<float>& out) const {
    out.clear();
    if (buckets <= 0) return false;
    buckets = std::min(buckets, 8192);
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<float> src;
    const RecState s = state();
    if ((s == RecState::Armed || s == RecState::Recording) && take_) {
        src = take_->env;
        if (take_->envCnt > 0) src.push_back(take_->envAcc);
    } else if (s == RecState::Done || s == RecState::Processing) {
        src = donePeaks_;
    }
    const std::size_t n = src.size();
    if (n == 0) return false;
    out.assign(static_cast<std::size_t>(buckets), 0.0f);
    for (std::size_t b = 0; b < out.size(); ++b) {
        const std::size_t lo = b * n / out.size();
        const std::size_t hi = std::min(n, std::max(lo + 1, (b + 1) * n / out.size()));
        float m = 0.0f;
        for (std::size_t i = lo; i < hi; ++i) m = std::max(m, src[i]);
        out[b] = std::min(m, 1.0f);
    }
    return true;
}

bool SampleRecorder::waitIdle(int timeoutMs) {
    std::unique_lock<std::mutex> lk(mu_);
    return idleCv_.wait_for(lk, std::chrono::milliseconds(timeoutMs), [this] {
        return !stepping_ && cmd_ == Cmd::None && ring_.available() == 0 &&
               (!eng_.masterTapOn() || eng_.masterTap().available() == 0) && state() != RecState::Processing;
    });
}

// ---------------------------------------------------------------------------
// Tiempo real
// ---------------------------------------------------------------------------
void SampleRecorder::onCapture(const float* in, int frames, int channels) {
    if (!in || frames <= 0) return;
    const float g = gain_.load(std::memory_order_relaxed);
    float pl = 0.0f, pr = 0.0f;
    if (channels >= 2) {
        for (int i = 0; i < frames; ++i) {
            pl = std::max(pl, std::fabs(in[2 * i]));
            pr = std::max(pr, std::fabs(in[2 * i + 1]));
        }
    } else {
        for (int i = 0; i < frames; ++i) pl = std::max(pl, std::fabs(in[i]));
        pr = pl;
    }
    const float dec = std::exp(-decayK_.load(std::memory_order_relaxed) * static_cast<float>(frames));
    peakL_.store(std::max(pl * g, peakL_.load(std::memory_order_relaxed) * dec), std::memory_order_relaxed);
    peakR_.store(std::max(pr * g, peakR_.load(std::memory_order_relaxed) * dec), std::memory_order_relaxed);
    if (syncWait_.load(std::memory_order_relaxed) && eng_.barCount() != armBar_.load(std::memory_order_relaxed)) {
        syncPos_.store(ring_.written(), std::memory_order_relaxed);
        syncSeq_.fetch_add(1, std::memory_order_release);
        syncWait_.store(false, std::memory_order_relaxed);
    }
    ring_.write(in, channels, static_cast<std::size_t>(frames), g);
    if (monOn_.load(std::memory_order_relaxed))
        mon_.write(in, channels, static_cast<std::size_t>(frames), g * monGain_.load(std::memory_order_relaxed));
}

void SampleRecorder::mixMonitor(float* out, int frames, int outRate) {
    if (!out || frames <= 0) return;
    if (!monOn_.load(std::memory_order_relaxed)) {
        if (mon_.available()) mon_.discard();
        monPrimed_ = false;
        return;
    }
    const int inRate = inRate_.load(std::memory_order_relaxed);
    if (inRate <= 0 || outRate <= 0) return;
    const double step = static_cast<double>(inRate) / outRate;
    constexpr std::size_t kCarryMax = sizeof(monCarry_) / sizeof(monCarry_[0]) / 2;
    float* const sc = monScratch_.data();
    int done = 0;
    while (done < frames) {
        const int nOut = std::min(frames - done, kMonBlock);
        if (!monPrimed_) {  // al (re)cebar se empieza de cero: sin restos de otra toma o de otra frecuencia
            monPos_ = 0.0;
            monCarryN_ = 0;
        }
        // Scratch F[0..L): primero los restos del bloque anterior, luego frames nuevos. La salida i usa F[i0] y F[i0 + 1]
        // con i0 = floor(t); hacen falta L >= floor(tLast) + 2 frames y, para dejar t en [0, 1), L >= floor(tEnd).
        const double tLast = monPos_ + static_cast<double>(nOut - 1) * step;
        const double tEnd = monPos_ + static_cast<double>(nOut) * step;
        const std::size_t len = std::max(static_cast<std::size_t>(tLast) + 2, static_cast<std::size_t>(tEnd));
        if (len + 1 > kMonScratchFrames) return;
        const std::size_t toRead = len > monCarryN_ ? len - monCarryN_ : 0;
        std::size_t avail = mon_.available();
        if (!monPrimed_) {
            if (avail < toRead + 256) return;
            monPrimed_ = true;
        } else if (avail < toRead) {  // infraccion: se vuelve a cebar
            monPrimed_ = false;
            return;
        }
        if (avail > toRead * 4 + 4096) {  // el productor va muy por delante: salta lo viejo (corte, no deriva)
            mon_.skip(avail - (toRead + 512));
            avail = mon_.available();
        }
        for (std::size_t k = 0; k < monCarryN_ * 2; ++k) sc[k] = monCarry_[k];
        const std::size_t m = mon_.read(sc + monCarryN_ * 2, toRead);
        const std::size_t L = monCarryN_ + m;
        if (m < toRead) {  // no pasa (un solo consumidor y avail >= toRead), pero nunca se lee fuera de lo leido
            monPrimed_ = false;
            return;
        }
        double t = monPos_;
        for (int i = 0; i < nOut; ++i) {
            const std::size_t i0 = static_cast<std::size_t>(t);
            if (i0 + 1 >= L) break;  // defensa: no ocurre por construccion de `len`
            const float f = static_cast<float>(t - static_cast<double>(i0));
            const float* a = sc + i0 * 2;
            float* o = out + 2 * static_cast<std::size_t>(done + i);
            o[0] += a[0] * (1.0f - f) + a[2] * f;
            o[1] += a[1] * (1.0f - f) + a[3] * f;
            t += step;
        }
        std::size_t d = std::min(static_cast<std::size_t>(t), L);
        if (L - d > kCarryMax) d = L - kCarryMax;
        monCarryN_ = L - d;
        for (std::size_t k = 0; k < monCarryN_ * 2; ++k) monCarry_[k] = sc[d * 2 + k];
        monPos_ = t - static_cast<double>(d);
        done += nOut;
    }
}

// ---------------------------------------------------------------------------
// Hilo del grabador
// ---------------------------------------------------------------------------
void SampleRecorder::loop() {
    std::unique_lock<std::mutex> lk(mu_);
    while (run_) {
        stepping_ = true;
        step(lk);
        stepping_ = false;
        idleCv_.notify_all();
        cv_.wait_for(lk, std::chrono::milliseconds(4));
    }
    stepping_ = false;
    idleCv_.notify_all();
}

bool SampleRecorder::wantInputLocked() const {
    const RecState s = state();
    const bool taking = s == RecState::Armed || s == RecState::Recording;
    const RecSrc src = taking ? cfg_.src : live_.src;
    if (src != RecSrc::Input || !input_ || !permission_) return false;
    return taking || pageOpen_;
}

void SampleRecorder::manageInput(std::unique_lock<std::mutex>& lk) {
    const RecState s = state();
    const bool taking = s == RecState::Armed || s == RecState::Recording;
    const bool want = wantInputLocked();
    const int dev = taking ? cfg_.devId : live_.devId;
    if (inputOpen_) {
        const bool died = want && dev == openDevId_ && !input_->running();
        if (!want || dev != openDevId_ || died) {
            auto in = input_;
            lk.unlock();
            if (in) in->stop();
            lk.lock();
            inputOpen_ = false;
            inRate_.store(0, std::memory_order_relaxed);
            peakL_.store(0.0f, std::memory_order_relaxed);
            peakR_.store(0.0f, std::memory_order_relaxed);
            if (died) {
                openFailSig_ = std::to_string(dev);
                if (state() == RecState::Armed) setErrorLocked("ENTRADA PERDIDA");
                else if (state() == RecState::Recording) {
                    note_ = "ENTRADA PERDIDA";
                    finishTake(false);
                }
            }
        }
    }
    if (!want) {
        openFailSig_.clear();
        return;
    }
    if (!inputOpen_ && wantInputLocked()) {
        const std::string sig = std::to_string(dev);
        if (openFailSig_ == sig) return;
        auto in = input_;
        audio::InputConfig cfg;
        cfg.deviceId = dev;
        cfg.channels = 2;
        cfg.sampleRate = 0;
        lk.unlock();
        const bool ok = in->start(cfg, [this](const float* d, int f, int c) { onCapture(d, f, c); });
        const std::string err = ok ? std::string() : in->lastError();
        const int rate = ok ? in->sampleRate() : 0;
        lk.lock();
        if (ok) {
            inputOpen_ = true;
            openDevId_ = dev;
            srcRate_ = rate > 0 ? rate : 48000;
            inRate_.store(srcRate_, std::memory_order_relaxed);
            decayK_.store(1.0f / (0.3f * static_cast<float>(srcRate_)), std::memory_order_relaxed);
            ring_.discard();
            openFailSig_.clear();
        } else {
            openFailSig_ = sig;
            setErrorLocked("ENTRADA: " + (err.empty() ? std::string("NO SE PUDO ABRIR") : err));
        }
    }
}

void SampleRecorder::handleCmd(std::unique_lock<std::mutex>&) {
    if (cmd_ != Cmd::Arm) return;
    if (state() != RecState::Armed) {
        cmd_ = Cmd::None;
        return;
    }
    if (cfg_.src == RecSrc::Input && !inputOpen_) return;  // espera a que la entrada este abierta (o falle)
    cmd_ = Cmd::None;
    auto t = std::make_unique<Take>();
    t->ch = cfg_.stereo ? 2 : 1;
    t->rate = cfg_.src == RecSrc::Input ? srcRate_ : eng_.sampleRate();
    t->maxFrames = static_cast<std::size_t>(kRecMaxSeconds) * static_cast<std::size_t>(t->rate);
    const double bars = recLenBars(cfg_.lenIdx);
    std::size_t reserve = 1;
    if (bars > 0.0) {
        const double tempo = std::max(1.0, bpm_ > 0.0 ? bpm_ : eng_.snapshotStatus().tempo);
        t->target = std::min<std::size_t>(
            t->maxFrames, static_cast<std::size_t>(std::llround(bars * 4.0 * 60.0 / tempo * t->rate)));
        reserve = t->target / kBlockFrames + 1;
        t->env.reserve(t->target / kEnvFrames + 2);
    } else {
        t->env.reserve(2048);
    }
    for (std::size_t i = 0; i < reserve; ++i)
        t->blocks.emplace_back(kBlockFrames * static_cast<std::size_t>(t->ch));
    take_ = std::move(t);
    // Posicion de partida y marcador de compas
    armBar_.store(eng_.barCount(), std::memory_order_relaxed);
    syncKnown_ = false;
    if (cfg_.src == RecSrc::Input) {
        ring_.discard();
        pos_ = ring_.readCount();
        seqSeen_ = syncSeq_.load(std::memory_order_acquire);
        syncWait_.store(cfg_.mode == RecMode::Sync, std::memory_order_relaxed);
    } else {
        eng_.setMasterTap(true);
        eng_.masterTap().discard();
        pos_ = eng_.masterTap().readCount();
        syncWait_.store(false, std::memory_order_relaxed);
    }
    hist_ = std::make_unique<Hist>();
    hist_->init(static_cast<std::size_t>(take_->rate), pos_);
    if (cfg_.mode == RecMode::Now) beginRecordingAt(pos_, pos_);  // NOW: empieza al instante
}

void SampleRecorder::drain(std::unique_lock<std::mutex>&) {
    const RecState s = state();
    const bool taking = (s == RecState::Armed || s == RecState::Recording) && take_ && cmd_ != Cmd::Arm;
    if (!taking) {
        if (inputOpen_) ring_.discard();
        if (s != RecState::Armed && eng_.masterTapOn()) {
            eng_.setMasterTap(false);
            eng_.masterTap().discard();
        }
        return;
    }
    const bool input = cfg_.src == RecSrc::Input;
    if (input && !inputOpen_) return;
    StereoRing& r = input ? ring_ : eng_.masterTap();
    if (state() == RecState::Armed && cfg_.mode == RecMode::Sync && !syncKnown_) {
        if (input) {
            if (syncSeq_.load(std::memory_order_acquire) != seqSeen_) {
                syncKnown_ = true;
                syncStart_ = syncPos_.load(std::memory_order_relaxed);
            }
        } else if (eng_.barCount() != armBar_.load(std::memory_order_relaxed)) {
            syncKnown_ = true;
            syncStart_ = eng_.barTapPos();
        }
        if (syncKnown_ && syncStart_ < hist_->endPos())
            beginRecordingAt(std::max(syncStart_, hist_->oldest()), hist_->endPos());
    }
    for (;;) {
        const std::uint64_t p0 = r.readCount();
        const std::size_t n = r.read(scratch_.data(), kChunk);
        if (n == 0) break;
        pos_ = p0 + n;
        onChunk(scratch_.data(), n, p0);
        const RecState st = state();
        if (st != RecState::Armed && st != RecState::Recording) break;
    }
}

void SampleRecorder::onChunk(const float* st, std::size_t n, std::uint64_t pos) {
    if (state() == RecState::Recording) {
        appendTake(st, n);
        return;
    }
    if (state() != RecState::Armed || !hist_) return;
    hist_->append(st, n);
    switch (cfg_.mode) {
        case RecMode::Now: beginRecordingAt(pos, pos + n); break;
        case RecMode::Thresh: {
            const float thr = dbToLin(live_.threshDb);
            for (std::size_t i = 0; i < n; ++i) {
                if (std::max(std::fabs(st[2 * i]), std::fabs(st[2 * i + 1])) >= thr) {
                    const std::uint64_t pre = static_cast<std::uint64_t>(take_->rate) * kRecPreRollMs / 1000;
                    const std::uint64_t at = pos + i;
                    const std::uint64_t from = at > pre ? at - pre : 0;
                    beginRecordingAt(std::max(from, hist_->oldest()), pos + n);
                    break;
                }
            }
            break;
        }
        case RecMode::Sync:
            if (syncKnown_ && syncStart_ < pos + n) beginRecordingAt(std::max(syncStart_, hist_->oldest()), pos + n);
            break;
    }
}

void SampleRecorder::beginRecordingAt(std::uint64_t from, std::uint64_t to) {
    if (!take_ || !hist_) return;
    setState(RecState::Recording);
    syncWait_.store(false, std::memory_order_relaxed);
    evStart_ = true;
    std::array<float, 2 * 2048> tmp;
    std::uint64_t a = std::max(from, hist_->oldest());
    const std::uint64_t end = std::min(to, hist_->endPos());
    while (a < end && state() == RecState::Recording) {
        const std::size_t k = static_cast<std::size_t>(std::min<std::uint64_t>(end - a, 2048));
        for (std::size_t i = 0; i < k; ++i) {
            const std::size_t idx = static_cast<std::size_t>((a - hist_->base + i) % hist_->cap) * 2;
            tmp[2 * i] = hist_->buf[idx];
            tmp[2 * i + 1] = hist_->buf[idx + 1];
        }
        appendTake(tmp.data(), k);
        a += k;
    }
    hist_.reset();
}

void SampleRecorder::appendTake(const float* st, std::size_t n) {
    Take& t = *take_;
    const std::size_t limit = t.target ? std::min(t.target, t.maxFrames) : t.maxFrames;
    const std::size_t k = std::min(n, limit - t.frames);
    const std::size_t ch = static_cast<std::size_t>(t.ch);
    for (std::size_t i = 0; i < k; ++i) {
        const std::size_t bi = t.frames / kBlockFrames;
        if (bi >= t.blocks.size()) t.blocks.emplace_back(kBlockFrames * ch);
        float* d = &t.blocks[bi][(t.frames % kBlockFrames) * ch];
        float m;
        if (ch == 2) {
            d[0] = st[2 * i];
            d[1] = st[2 * i + 1];
            m = std::max(std::fabs(d[0]), std::fabs(d[1]));
        } else {
            d[0] = 0.5f * (st[2 * i] + st[2 * i + 1]);
            m = std::fabs(d[0]);
        }
        t.envAcc = std::max(t.envAcc, m);
        if (++t.envCnt >= kEnvFrames) {
            t.env.push_back(t.envAcc);
            t.envAcc = 0.0f;
            t.envCnt = 0;
        }
        ++t.frames;
    }
    if (t.frames >= limit) finishTake(t.target == 0 || t.target > t.maxFrames);
}

void SampleRecorder::finishTake(bool limit) {
    if (state() != RecState::Recording) return;
    limitHit_ = limit;
    needProcess_ = true;
    setState(RecState::Processing);
    if (take_) {
        donePeaks_ = take_->env;
        if (take_->envCnt > 0) donePeaks_.push_back(take_->envAcc);
    }
}

void SampleRecorder::process(std::unique_lock<std::mutex>& lk) {
    needProcess_ = false;
    auto take = std::move(take_);
    hist_.reset();
    syncWait_.store(false, std::memory_order_relaxed);
    if (eng_.masterTapOn()) eng_.setMasterTap(false);
    const bool limit = limitHit_;
    limitHit_ = false;
    const RecParams p = cfg_;
    const int dest = dest_;
    const Callbacks cb = cb_;
    std::string note = note_;
    lk.unlock();
    std::shared_ptr<Sample> s;
    std::vector<float> pk;
    double secs = 0.0;
    if (take && take->frames > 0) {
        secs = static_cast<double>(take->frames) / take->rate;
        s = recProcessTake(take->blocks, kBlockFrames, take->frames, take->ch, take->rate, p.trim,
                           dbToLin(p.threshDb - 6), p.norm, dbToLin(kRecNormDb));
        if (s) {
            secs = static_cast<double>(s->frames()) / s->sampleRate;
            peaksRange(*s, 0, static_cast<std::int64_t>(s->frames()), 1024, pk);
        }
    }
    take.reset();
    bool ok = false;
    std::string err;
    if (!s) err = "NADA GRABADO";
    else if (cb.onFinish) ok = cb.onFinish(s, dest, err);
    else ok = true;
    lk.lock();
    if (ok) {
        donePeaks_ = std::move(pk);
        doneSeconds_ = secs;
        lastSlot_.store(dest, std::memory_order_relaxed);
        note_ = limit ? "LIMITE 5 MIN" : note;
        error_.clear();
        setState(RecState::Done);
    } else {
        error_ = err.empty() ? "ERROR" : err;
        setState(RecState::Error);
    }
    evEnd_ = true;
    evSaved_ = ok;
}

void SampleRecorder::step(std::unique_lock<std::mutex>& lk) {
    manageInput(lk);
    handleCmd(lk);
    drain(lk);
    if (cmd_ == Cmd::Stop) {
        cmd_ = Cmd::None;
        if (state() == RecState::Recording) finishTake(false);
    }
    if (needProcess_) process(lk);
    if (evStart_ || evEnd_) {
        const bool s = evStart_, e = evEnd_, sv = evSaved_;
        evStart_ = evEnd_ = false;
        const Callbacks cb = cb_;
        lk.unlock();
        if (s && cb.onStart) cb.onStart();
        if (e && cb.onEnd) cb.onEnd(sv);
        lk.lock();
    }
}

}  // namespace mk2::app
