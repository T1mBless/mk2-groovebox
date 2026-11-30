// Demo Windows para el Akai MPC Studio MK2: pads, botones, jog, strip y LCD.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>

#include "mk2/device.hpp"
#include "mk2/framebuffer.hpp"
#include "mk2ui.hpp"
#include "winmm_transport.hpp"

using namespace mk2;
using mk2ui::UiState;
using mk2ui::drawSplash;
using mk2ui::drawUi;
using Clock = std::chrono::steady_clock;

namespace {

std::atomic<bool> g_running{true};
std::atomic<bool> g_done{false};

BOOL WINAPI ctrlHandler(DWORD type) {
    switch (type) {
        case CTRL_C_EVENT:
        case CTRL_BREAK_EVENT:
        case CTRL_CLOSE_EVENT:
        case CTRL_SHUTDOWN_EVENT:
            g_running = false;
            for (int i = 0; i < 300 && !g_done; ++i) Sleep(10);  // esperar a la limpieza
            return TRUE;
        default:
            return FALSE;
    }
}

// Cola de eventos: el callback MIDI solo encola; el hilo principal procesa.
std::mutex g_qMutex;
std::condition_variable g_qCv;
std::deque<Event> g_queue;

double sendFrameMs(Device& dev, const Framebuffer& fb) {
    const auto t0 = Clock::now();
    dev.showFrame(fb);
    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    const LcdFrameStats st = dev.lastFrameStats();
    if (st.skipped > 0)
        std::fprintf(stderr, "AVISO: %d trozo(s) del LCD omitidos por superar %zu B de SysEx\n", st.skipped,
                     kLcdMaxSysexSafe);
    return ms;
}

void printPorts(const WinMmTransport::PortList& p) {
    std::printf("Entradas MIDI (%zu):\n", p.inputs.size());
    for (std::size_t i = 0; i < p.inputs.size(); ++i) std::printf("  [%zu] %s\n", i, p.inputs[i].c_str());
    std::printf("Salidas MIDI (%zu):\n", p.outputs.size());
    for (std::size_t i = 0; i < p.outputs.size(); ++i) std::printf("  [%zu] %s\n", i, p.outputs[i].c_str());
}

void printEvent(const Event& e) {
    switch (e.kind) {
        case EventKind::Button:
            std::printf("BUTTON %-18s %s (vel %d)\n", buttonName(e.button), e.pressed ? "down" : "up", e.value);
            break;
        case EventKind::Pad:
            std::printf("PAD %2d %s (vel %d)\n", e.pad, e.pressed ? "down" : "up", e.value);
            break;
        case EventKind::Jog:
            std::printf("JOG %+d\n", e.delta);
            break;
        case EventKind::Strip:
            std::printf("STRIP %d\n", e.pos14);
            break;
        case EventKind::PadPressure:
        case EventKind::ChannelPressure:
            break;  // demasiado frecuente para imprimirlo
        default:
            std::printf("OTRO status=0x%02X d1=%d d2=%d\n", e.status, e.number, e.value);
            break;
    }
}

}  // namespace

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    std::setvbuf(stdout, nullptr, _IONBF, 0);  // salida inmediata aunque se redirija
    std::string filter = "MPC Studio Public";
    bool list = false;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--list")) {
            list = true;
        } else if (!std::strcmp(argv[i], "--port") && i + 1 < argc) {
            filter = argv[++i];
        } else {
            std::fprintf(stderr, "Uso: mk2demo [--list] [--port <subcadena>]\n");
            return 2;
        }
    }

    if (list) {
        printPorts(WinMmTransport::listPorts());
        std::printf("\nFiltro por defecto: \"%s\" (nunca se abre un puerto \"Private\")\n", filter.c_str());
        return 0;
    }

    WinMmTransport transport;
    if (!transport.open(filter)) {
        std::fprintf(stderr, "Error: %s\n", transport.lastError().c_str());
        return 1;
    }
    std::printf("Abierto: entrada \"%s\", salida \"%s\"\n", transport.openedInputName().c_str(),
                transport.openedOutputName().c_str());

    SetConsoleCtrlHandler(ctrlHandler, TRUE);

    Device dev(transport);
    dev.onEvent([](const Event& e) {
        std::lock_guard<std::mutex> lk(g_qMutex);
        if (g_queue.size() >= 4096) g_queue.pop_front();
        g_queue.push_back(e);
        g_qCv.notify_one();
    });

    dev.allPadsOff();
    dev.allLedsOff();

    Framebuffer fb;
    drawSplash(fb);
    double sumMs = 0, maxMs = 0;
    int frames = 0;
    auto account = [&](double ms) {
        sumMs += ms;
        maxMs = std::max(maxMs, ms);
        ++frames;
    };
    const double first = sendFrameMs(dev, fb);
    account(first);
    {
        const LcdFrameStats st = dev.lastFrameStats();
        std::printf("Splash LCD: SysEx por trozo =");
        for (std::size_t b : st.sysexBytes) std::printf(" %zu", b);
        std::printf(" B; envio %.1f ms (codificacion %.1f ms)\n", first, st.encodeMs);
        if (st.skipped > 0) std::printf("AVISO: %d trozo(s) omitidos (superan %zu B)\n", st.skipped, kLcdMaxSysexSafe);
    }
    std::printf("Pulsa pads/botones, gira el jog, toca el strip. Ctrl+C para salir.\n");

    UiState ui;
    bool dirty = true;  // tras el splash se dibuja la UI
    int stripLit = 0;
    auto lastDraw = Clock::now();
    const auto splashEnd = lastDraw + std::chrono::milliseconds(1500);

    while (g_running) {
        std::deque<Event> batch;
        {
            std::unique_lock<std::mutex> lk(g_qMutex);
            g_qCv.wait_for(lk, std::chrono::milliseconds(20), [] { return !g_queue.empty() || !g_running; });
            batch.swap(g_queue);
        }
        for (const Event& e : batch) {
            printEvent(e);
            switch (e.kind) {
                case EventKind::Pad:
                    if (e.pressed) {
                        const int v = std::min(std::max(e.value, 0), 127);  // azul -> rojo
                        dev.setPad(e.pad, static_cast<std::uint8_t>(v), 0, static_cast<std::uint8_t>(127 - v));
                        ui.lastPad = e.pad;
                        ui.lastVel = e.value;
                        dirty = true;
                    } else {
                        dev.setPad(e.pad, 0, 0, 0);
                    }
                    break;
                case EventKind::Button:
                    dev.setButtonLed(e.button, e.pressed ? 2 : 0);
                    break;
                case EventKind::Jog:
                    ui.jog = std::min(std::max(ui.jog + e.delta, 0), 127);
                    dirty = true;
                    break;
                case EventKind::Strip: {
                    ui.strip = e.pos14;
                    const int lit = (e.pos14 * kStripLedCount + 8192) / 16384;
                    if (lit != stripLit) {
                        stripLit = lit;
                        dev.setStripBar(lit);
                    }
                    dirty = true;
                    break;
                }
                default:
                    break;
            }
        }
        const auto now = Clock::now();
        if (dirty && now >= splashEnd && now - lastDraw >= std::chrono::milliseconds(100)) {
            drawUi(fb, ui);
            account(sendFrameMs(dev, fb));
            lastDraw = Clock::now();
            dirty = false;
        }
    }

    std::printf("\nSaliendo...\n");
    if (frames > 0)
        std::printf("Frames LCD enviados: %d, media %.1f ms, max %.1f ms\n", frames, sumMs / frames, maxMs);
    dev.allPadsOff();
    dev.allLedsOff();
    fb.clear({0, 0, 0});
    dev.showFrame(fb);
    transport.close();
    g_done = true;
    return 0;
}
