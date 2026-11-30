// wasapi_selftest: ciclo de vida del backend WASAPI (silencioso).
#include <windows.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>

#include "wasapi_device.hpp"

namespace {
int g_fail = 0;
void check(bool c, const char* what) {
    std::printf("[%s] %s\n", c ? " OK " : "FAIL", what);
    if (!c) ++g_fail;
}
DWORD handles() {
    DWORD n = 0;
    GetProcessHandleCount(GetCurrentProcess(), &n);
    return n;
}
}  // namespace

int main() {
    using mk2::audio::WasapiDevice;
    {
        WasapiDevice d;
        d.stop();
        d.stop();
        check(!d.running(), "stop() sin start() no rompe");
    }

    auto silence = [](float* o, int n) { std::memset(o, 0, static_cast<size_t>(n) * 2 * sizeof(float)); };

    DWORD baseline = 0;
    WasapiDevice d;
    for (int i = 0; i < 5; ++i) {
        if (!d.start({}, silence)) {
            std::printf("[FAIL] start #%d: %s\n", i + 1, d.lastError().c_str());
            return 1;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        char msg[64];
        std::snprintf(msg, sizeof msg, "start #%d en marcha", i + 1);
        check(d.running(), msg);
        d.stop();
        check(!d.running(), "stop() detiene");
        d.stop();  // idempotente
        if (i == 0) baseline = handles();  // tras el primer ciclo (cargas de DLL incluidas)
    }
    const DWORD after = handles();
    std::printf("Handles: tras 1er ciclo %lu, al final %lu\n", baseline, after);
    check(after <= baseline + 2, "sin fugas de handles evidentes");

    // El destructor detiene un dispositivo en marcha.
    {
        WasapiDevice e;
        check(e.start({}, silence), "start para destructor");
    }
    check(true, "destructor con dispositivo en marcha");

    std::printf(g_fail ? "FALLOS: %d\n" : "Todo OK\n", g_fail);
    return g_fail ? 1 : 0;
}
