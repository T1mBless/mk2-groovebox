// wasapi_input_selftest [--list] [--run [--seconds N] [--device N] [--mono]]
//
//   --list   Enumera los dispositivos de captura activos y su formato. NO abre ningun stream
//            ni captura audio (solo IMMDeviceEnumerator y propiedades del endpoint).
//   --run    ABRE el microfono (dispositivo por defecto o --device N) durante N segundos e
//            imprime solo metricas (frames, pico, overruns); no guarda audio.
// Sin argumentos muestra el uso y no hace nada.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#include "wasapi_input.hpp"

namespace {

int doList() {
    std::string err;
    const auto devs = mk2::audio::WasapiInput::listDevices(&err);
    if (!err.empty()) {
        std::printf("[FAIL] enumeracion: %s\n", err.c_str());
        return 1;
    }
    std::printf("%zu dispositivo(s) de captura activos:\n", devs.size());
    for (const auto& d : devs) {
        std::printf("  id %d%s  %s", d.id, d.isDefault ? " (por defecto)" : "", d.name.c_str());
        if (d.sampleRate > 0)
            std::printf("  [%d Hz, %d canales, %d bits %s]", d.sampleRate, d.channels, d.bits,
                        d.isFloat ? "float" : "PCM");
        std::printf("\n");
    }
    return 0;
}

int doRun(double seconds, int deviceId, int channels) {
    using mk2::audio::InputConfig;
    using mk2::audio::WasapiInput;
    std::atomic<long long> frames{0};
    std::atomic<float> peak{0.0f};
    InputConfig cfg;
    cfg.deviceId = deviceId;
    cfg.channels = channels;
    WasapiInput in;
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
    std::printf("dispositivo='%s' rate=%d ch=%d periodo=%d frames client3=%d aviso='%s'\n", in.deviceName().c_str(),
                in.sampleRate(), in.channels(), in.bufferFrames(), in.usedClient3() ? 1 : 0, in.lastError().c_str());
    std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
    in.stop();
    in.stop();
    std::printf("frames=%lld pico=%.4f overruns=%llu running=%d\n", frames.load(), static_cast<double>(peak.load()),
                static_cast<unsigned long long>(in.overruns()), in.running() ? 1 : 0);
    const bool ok = frames.load() > 0 && !in.running();
    std::printf("[%s] captura\n", ok ? " OK " : "FAIL");
    return ok ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    bool list = false, run = false;
    double seconds = 2.0;
    int deviceId = 0, channels = 2;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--list")) list = true;
        else if (!std::strcmp(argv[i], "--run")) run = true;
        else if (!std::strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = std::atof(argv[++i]);
        else if (!std::strcmp(argv[i], "--device") && i + 1 < argc) deviceId = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--mono")) channels = 1;
        else {
            std::printf("uso: wasapi_input_selftest [--list] [--run [--seconds N] [--device N] [--mono]]\n");
            return 2;
        }
    }
    if (!list && !run) {
        std::printf("uso: wasapi_input_selftest [--list] [--run [--seconds N] [--device N] [--mono]]\n"
                    "  --list  solo enumera dispositivos (no abre streams)\n"
                    "  --run   ABRE el microfono y muestra metricas (sin guardar audio)\n");
        return 0;
    }
    int rc = 0;
    if (list) rc = doList();
    if (run && rc == 0) rc = doRun(seconds, deviceId, channels);
    return rc;
}
