// aaudio_input_selftest [--run] [--seconds N] [--mono]
// ATENCION: --run ABRE EL MICROFONO (requiere el permiso RECORD_AUDIO concedido al proceso) e
// imprime SOLO metricas (frames, pico, overruns), nunca guarda audio. Sin --run no abre nada.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#include "aaudio_input.hpp"

int main(int argc, char** argv) {
    using mk2::audio::AAudioInput;
    using mk2::audio::InputConfig;
    bool run = false;
    double seconds = 2.0;
    InputConfig cfg;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--run")) run = true;
        else if (!std::strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = std::atof(argv[++i]);
        else if (!std::strcmp(argv[i], "--mono")) cfg.channels = 1;
        else {
            std::printf("uso: aaudio_input_selftest [--run] [--seconds N] [--mono]\n");
            return 2;
        }
    }
    if (!run) {
        std::printf("Sin --run no se abre el microfono. Nada que hacer.\n");
        return 0;
    }

    std::atomic<long long> frames{0};
    std::atomic<float> peak{0.0f};
    AAudioInput in;
    in.stop();  // idempotente sin start
    if (!in.start(cfg, [&](const float* d, int n, int ch) {
            float p = peak.load(std::memory_order_relaxed);
            for (int i = 0; i < n * ch; ++i) p = std::max(p, std::fabs(d[i]));
            peak.store(p, std::memory_order_relaxed);
            frames.fetch_add(n, std::memory_order_relaxed);
        })) {
        std::printf("[FAIL] start: %s\n", in.lastError().c_str());
        return 1;
    }
    std::printf("rate=%d ch=%d preset=%d burst=%d dev=%s aviso='%s'\n", in.sampleRate(), in.channels(),
                in.inputPreset(), in.framesPerBurst(), in.deviceName().c_str(), in.lastError().c_str());
    std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
    in.stop();
    in.stop();
    std::printf("frames=%lld pico=%.4f overruns=%llu running=%d\n", frames.load(), static_cast<double>(peak.load()),
                static_cast<unsigned long long>(in.overruns()), in.running() ? 1 : 0);
    const bool ok = frames.load() > 0 && !in.running();
    std::printf("[%s] captura\n", ok ? " OK " : "FAIL");
    return ok ? 0 : 1;
}
