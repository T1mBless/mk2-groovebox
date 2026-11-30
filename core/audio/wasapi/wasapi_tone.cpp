// wasapi_tone: reproduce un seno (-12 dBFS, fade 10 ms) por el dispositivo de salida por defecto.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

#include "wasapi_device.hpp"

namespace {

void usage() {
    std::printf(
        "Uso: wasapi_tone [--seconds 2] [--freq 440] [--buffer N] [--exclusive] [--silent]\n"
        "  --seconds S   duracion en segundos (def. 2)\n"
        "  --freq F      frecuencia del seno en Hz (def. 440)\n"
        "  --buffer N    periodo pedido en frames (def. el minimo del sistema)\n"
        "  --exclusive   intenta modo exclusivo (si falla, usa compartido)\n"
        "  --silent      reproduce ceros (prueba el ciclo de vida sin ruido)\n");
}

}  // namespace

int main(int argc, char** argv) {
    double seconds = 2.0;
    double freq = 440.0;
    mk2::audio::AudioConfig cfg;
    bool silent = false;

    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&](double& out) {
            if (i + 1 >= argc) return false;
            out = std::atof(argv[++i]);
            return true;
        };
        double v = 0;
        if (a == "--help" || a == "-h") {
            usage();
            return 0;
        } else if (a == "--seconds" && next(v)) {
            seconds = v;
        } else if (a == "--freq" && next(v)) {
            freq = v;
        } else if (a == "--buffer" && next(v)) {
            cfg.bufferFrames = static_cast<int>(v);
        } else if (a == "--exclusive") {
            cfg.exclusive = true;
        } else if (a == "--silent") {
            silent = true;
        } else {
            std::fprintf(stderr, "Argumento no valido: %s\n", a.c_str());
            usage();
            return 2;
        }
    }
    if (seconds <= 0.0 || seconds > 600.0 || freq <= 0.0) {
        std::fprintf(stderr, "Valores fuera de rango\n");
        return 2;
    }

    mk2::audio::WasapiDevice dev;

    constexpr double kPi = 3.14159265358979323846;
    constexpr double kAmp = 0.251188643150958;  // -12 dBFS
    double phase = 0.0;
    long long pos = 0;
    double cbSumMs = 0.0;
    long long cbCount = 0;
    LARGE_INTEGER qpf;
    QueryPerformanceFrequency(&qpf);

    auto render = [&](float* out, int frames) {
        LARGE_INTEGER t0, t1;
        QueryPerformanceCounter(&t0);
        const int rate = dev.sampleRate();
        if (silent || rate <= 0) {
            std::memset(out, 0, static_cast<size_t>(frames) * 2 * sizeof(float));
        } else {
            const long long tot = static_cast<long long>(seconds * rate);
            const long long fade = std::max(1LL, static_cast<long long>(0.010 * rate));
            const double inc = 2.0 * kPi * freq / rate;
            for (int i = 0; i < frames; ++i, ++pos) {
                double g = 1.0;
                if (pos < fade) g = static_cast<double>(pos) / static_cast<double>(fade);
                if (pos >= tot) g = 0.0;
                else if (tot - pos < fade) g = std::min(g, static_cast<double>(tot - pos) / static_cast<double>(fade));
                const float s = static_cast<float>(kAmp * g * std::sin(phase));
                phase += inc;
                if (phase > 2.0 * kPi) phase -= 2.0 * kPi;
                out[2 * i] = s;
                out[2 * i + 1] = s;
            }
        }
        QueryPerformanceCounter(&t1);
        cbSumMs += 1000.0 * static_cast<double>(t1.QuadPart - t0.QuadPart) / static_cast<double>(qpf.QuadPart);
        ++cbCount;
    };

    if (!dev.start(cfg, render)) {
        std::fprintf(stderr, "Error: no se pudo abrir la salida de audio: %s\n", dev.lastError().c_str());
        return 1;
    }

    std::printf("Dispositivo : %s\n", dev.deviceName().c_str());
    std::printf("Modo        : %s%s\n", dev.isExclusive() ? "exclusivo" : "compartido",
                dev.usedClient3() ? " (IAudioClient3)" : "");
    std::printf("Sample rate : %d Hz\n", dev.sampleRate());
    std::printf("Periodo     : %d frames (%.2f ms)\n", dev.bufferFrames(),
                1000.0 * dev.bufferFrames() / dev.sampleRate());
    std::printf("Latencia est.: %.2f ms\n", dev.outputLatencyMs());
    if (!dev.lastError().empty()) std::printf("Aviso       : %s\n", dev.lastError().c_str());
    std::fflush(stdout);

    const auto end = std::chrono::steady_clock::now() +
                     std::chrono::milliseconds(static_cast<long long>(seconds * 1000.0) + 50);
    while (std::chrono::steady_clock::now() < end && dev.running())
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    const bool wasRunning = dev.running();
    dev.stop();

    std::printf("Underruns   : %llu\n", static_cast<unsigned long long>(dev.underruns()));
    std::printf("Callback    : %.4f ms de media (%lld llamadas)\n",
                cbCount ? cbSumMs / static_cast<double>(cbCount) : 0.0, cbCount);
    if (!wasRunning) {
        std::fprintf(stderr, "El dispositivo se detuvo antes de tiempo: %s\n", dev.lastError().c_str());
        return 1;
    }
    return 0;
}
