// aaudio_selftest [--seconds N] [--silent] [--exclusive]
// Abre el stream AAudio, renderiza (ceros con --silent; si no, un seno suave de 440 Hz),
// imprime métricas y hace 5 ciclos start/stop.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#include "aaudio_device.hpp"

namespace {
int g_fail = 0;
void check(bool c, const char* what) {
    std::printf("[%s] %s\n", c ? " OK " : "FAIL", what);
    if (!c) ++g_fail;
}
}  // namespace

int main(int argc, char** argv) {
    using mk2::audio::AAudioDevice;
    double seconds = 2.0;
    bool silent = false, exclusive = false;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = std::atof(argv[++i]);
        else if (!std::strcmp(argv[i], "--silent")) silent = true;
        else if (!std::strcmp(argv[i], "--exclusive")) exclusive = true;
        else {
            std::printf("uso: aaudio_selftest [--seconds N] [--silent] [--exclusive]\n");
            return 2;
        }
    }

    float phase = 0.f;
    mk2::audio::RenderFn render = [&](float* o, int n) {
        if (silent) {
            std::memset(o, 0, static_cast<std::size_t>(n) * 2 * sizeof(float));
            return;
        }
        for (int i = 0; i < n; ++i) {
            const float v = 0.05f * std::sin(phase);
            phase += 6.2831853f * 440.f / 48000.f;
            if (phase > 6.2831853f) phase -= 6.2831853f;
            o[2 * i] = o[2 * i + 1] = v;
        }
    };

    mk2::audio::AudioConfig cfg;
    cfg.exclusive = exclusive;

    {
        AAudioDevice d;
        d.stop();
        d.stop();
        check(!d.running(), "stop() sin start() no rompe");
    }

    AAudioDevice d;
    if (!d.start(cfg, render)) {
        std::printf("[FAIL] start: %s\n", d.lastError().c_str());
        return 1;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<long>(seconds * 1000)));
    std::printf("dispositivo      : %s\n", d.deviceName().c_str());
    std::printf("sample rate      : %d Hz\n", d.sampleRate());
    std::printf("framesPerBurst   : %d\n", d.framesPerBurst());
    std::printf("callback frames  : %d\n", d.bufferFrames());
    std::printf("bufferSize final : %d frames\n", d.bufferSizeFrames());
    std::printf("latencia         : %.2f ms\n", d.outputLatencyMs());
    std::printf("xruns            : %llu\n", static_cast<unsigned long long>(d.underruns()));
    std::printf("sharing          : %s%s\n", d.isExclusive() ? "EXCLUSIVE" : "SHARED",
                (exclusive && !d.isExclusive()) ? " (se pidio exclusivo)" : "");
    std::printf("callback medio   : %.2f us\n", d.avgCallbackMicros());
    std::printf("lastError        : \"%s\"\n", d.lastError().c_str());
    check(d.running(), "running tras start");
    d.stop();
    check(!d.running(), "stop() detiene");

    for (int i = 0; i < 5; ++i) {
        char msg[64];
        const bool ok = d.start(cfg, render);
        std::snprintf(msg, sizeof msg, "ciclo %d: start", i + 1);
        check(ok && d.running(), msg);
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        d.stop();
        std::snprintf(msg, sizeof msg, "ciclo %d: stop", i + 1);
        check(!d.running(), msg);
    }
    {
        AAudioDevice e;
        check(e.start(cfg, render), "start para destructor");
    }
    check(true, "destructor con dispositivo en marcha");

    std::printf(g_fail ? "FALLOS: %d\n" : "Todo OK\n", g_fail);
    return g_fail ? 1 : 0;
}
