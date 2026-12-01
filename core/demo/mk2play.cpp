// mk2play: groovebox jugable para Windows. Envoltorio fino de mk2::app::Groovebox: argumentos,
// apertura de WinMM (MK2) y WASAPI (audio), Ctrl+C y apagado. Toda la lógica (pads, transporte,
// LEDs, LCD...) vive en core/app/groovebox.cpp y la comparte la app Android.
//
// Hilos: audio (WASAPI) -> Groovebox::renderAudio; MIDI (WinMM) -> callback interno del
// Groovebox; UI (LEDs/LCD) -> hilo interno del Groovebox; principal: espera Ctrl+C y vigila el
// audio.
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
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <memory>

#include "fs_media_library.hpp"
#include "mk2/app/groovebox.hpp"
#include "mk2/audio_device.hpp"
#include "mk2/engine/sequence.hpp"
#include "wasapi_device.hpp"
#include "wasapi_input.hpp"
#include "winmm_transport.hpp"

using namespace mk2;
using std::chrono::milliseconds;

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

struct Options {
    std::string kitDir;
    std::string port = "MPC Studio Public";
    bool exclusive = false;
    int buffer = 0;
    double bpm = 0.0;  // 0 = el del Engine (90)
    bool list = false;
    bool verbose = false;
    bool help = false;
    std::vector<std::string> libraries;  // --library (repetible)
    std::string projects = "./projects";
    bool noRestore = false;
    int input = 0;            // --input N: indice en la lista de entradas (REC IN)
    bool listInputs = false;  // --list-inputs
};

void usage(FILE* f) {
    std::fprintf(f,
        "Uso: mk2play [--kit <carpeta>] [--bpm N] [--exclusive] [--buffer N] [--port <filtro>] [--list] [--verbose]\n"
        "             [--library <carpeta>]... [--projects <carpeta>] [--no-restore]\n"
        "             [--input N] [--list-inputs]\n"
        "  --kit <carpeta>  banco A = hasta 16 .wav de la carpeta (orden alfabetico);\n"
        "                   el kit sintetizado pasa al banco B\n"
        "  --bpm N          tempo inicial (30..300, def. 90)\n"
        "  --exclusive      audio WASAPI en modo exclusivo (si falla, compartido)\n"
        "  --buffer N       periodo de audio pedido en frames (def. el minimo del sistema)\n"
        "  --port <filtro>  filtro del puerto MIDI (def. \"MPC Studio Public\")\n"
        "  --list           lista los puertos MIDI y sale\n"
        "  --verbose        imprime cada golpe de pad\n"
        "  --library <c>    carpeta del BROWSE (se puede repetir; cada una es una raiz)\n"
        "  --projects <c>   carpeta de proyectos y autosave (def. ./projects)\n"
        "  --no-restore     no restaura la sesion anterior (autosave) al arrancar\n"
        "  --input N        entrada de audio de REC IN (indice de --list-inputs, def. 0)\n"
        "  --list-inputs    lista las entradas de audio (sin abrirlas) y sale\n"
        "  --help           esta ayuda\n");
    std::fputs(app::controlsHelp(), f);
    std::fputs("  Ctrl+C sale.\n", f);
}

bool parseArgs(int argc, char** argv, Options& o) {
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--help" || a == "-h") {
            o.help = true;
        } else if (a == "--list") {
            o.list = true;
        } else if (a == "--list-inputs") {
            o.listInputs = true;
        } else if (a == "--input" && i + 1 < argc) {
            char* end = nullptr;
            const long v = std::strtol(argv[++i], &end, 10);
            if (!end || *end != '\0' || v < 0 || v > 255) {
                std::fprintf(stderr, "Error: --input debe ser un indice de --list-inputs (0..255)\n");
                return false;
            }
            o.input = static_cast<int>(v);
        } else if (a == "--exclusive") {
            o.exclusive = true;
        } else if (a == "--verbose") {
            o.verbose = true;
        } else if (a == "--no-restore") {
            o.noRestore = true;
        } else if (a == "--library" && i + 1 < argc) {
            o.libraries.push_back(argv[++i]);
        } else if (a == "--projects" && i + 1 < argc) {
            o.projects = argv[++i];
        } else if (a == "--kit" && i + 1 < argc) {
            o.kitDir = argv[++i];
        } else if (a == "--port" && i + 1 < argc) {
            o.port = argv[++i];
        } else if (a == "--bpm" && i + 1 < argc) {
            char* end = nullptr;
            const double v = std::strtod(argv[++i], &end);
            if (!end || *end != '\0' || !(v >= kMinTempo && v <= kMaxTempo)) {
                std::fprintf(stderr, "Error: --bpm debe estar entre %.0f y %.0f\n", kMinTempo, kMaxTempo);
                return false;
            }
            o.bpm = v;
        } else if (a == "--buffer" && i + 1 < argc) {
            char* end = nullptr;
            const long v = std::strtol(argv[++i], &end, 10);
            if (!end || *end != '\0' || v < 16 || v > 16384) {
                std::fprintf(stderr, "Error: --buffer debe estar entre 16 y 16384 frames\n");
                return false;
            }
            o.buffer = static_cast<int>(v);
        } else {
            std::fprintf(stderr, "Argumento no valido: %s\n", a.c_str());
            return false;
        }
    }
    return true;
}

void printPorts(const WinMmTransport::PortList& p) {
    std::printf("Entradas MIDI (%zu):\n", p.inputs.size());
    for (std::size_t i = 0; i < p.inputs.size(); ++i) std::printf("  [%zu] %s\n", i, p.inputs[i].c_str());
    std::printf("Salidas MIDI (%zu):\n", p.outputs.size());
    for (std::size_t i = 0; i < p.outputs.size(); ++i) std::printf("  [%zu] %s\n", i, p.outputs[i].c_str());
}

// Entradas de audio para REC IN: la predeterminada de Windows primero (indice 0) y despues el resto, en el orden de
// WasapiInput::listDevices. id = el valor de InputConfig::deviceId. No abre ningun stream.
std::vector<audio::InputDeviceInfo> inputList() {
    std::vector<audio::InputDeviceInfo> v = audio::WasapiInput::listDevices();
    std::stable_partition(v.begin(), v.end(), [](const audio::InputDeviceInfo& d) { return d.isDefault; });
    return v;
}

void printInputs() {
    const auto v = inputList();
    std::printf("Entradas de audio (%zu):\n", v.size());
    for (std::size_t i = 0; i < v.size(); ++i)
        std::printf("  [%zu] %s%s  (%d Hz, %d ch)\n", i, v[i].name.c_str(), v[i].isDefault ? "  [predeterminada]" : "",
                    v[i].sampleRate, v[i].channels);
}

}  // namespace

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    std::setvbuf(stdout, nullptr, _IONBF, 0);

    Options opt;
    if (!parseArgs(argc, argv, opt)) {
        usage(stderr);
        return 2;
    }
    if (opt.help) {
        usage(stdout);
        return 0;
    }
    if (opt.listInputs) {
        printInputs();
        return 0;
    }
    if (opt.list) {
        printPorts(WinMmTransport::listPorts());
        std::printf("\nFiltro por defecto: \"%s\" (nunca se abre un puerto \"Private\")\n", opt.port.c_str());
        std::printf("Audio: se usa el dispositivo de salida por defecto de Windows.\n");
        return 0;
    }

    // Declarado antes que el audio y el transporte: se destruye después.
    app::GrooveboxOptions gopt;
    gopt.bpm = opt.bpm > 0.0 ? opt.bpm : kDefaultTempo;
    gopt.verbose = opt.verbose;
    gopt.log = [](const std::string& m) { std::printf("%s\n", m.c_str()); };
    gopt.warn = [](const std::string& m) { std::fprintf(stderr, "AVISO: %s\n", m.c_str()); };
    app::Groovebox gb(gopt);

    // ---- Audio ----
    audio::WasapiDevice audioDev;
    auto render = [&](float* out, int frames) { gb.renderAudio(out, frames); };

    audio::AudioConfig cfg;
    cfg.exclusive = opt.exclusive;
    cfg.bufferFrames = opt.buffer;
    gb.prepareAudio(audioDev.sampleRate(), audioDev.bufferFrames(), 0.0);  // aún 0: usa 48000 por defecto
    int preparedRate = 48000;
    if (!audioDev.start(cfg, render)) {
        std::fprintf(stderr, "Error: no se pudo abrir la salida de audio: %s\n", audioDev.lastError().c_str());
        return 1;
    }
    if (audioDev.sampleRate() != preparedRate) {
        const int realRate = audioDev.sampleRate();
        const int realBuf = audioDev.bufferFrames();
        audioDev.stop();
        gb.prepareAudio(realRate, std::max(realBuf, cfg.bufferFrames > 0 ? cfg.bufferFrames : 1024), 0.0);
        preparedRate = realRate;
        cfg.sampleRate = realRate;
        if (!audioDev.start(cfg, render) || audioDev.sampleRate() != realRate) {
            std::fprintf(stderr, "Error: no se pudo reabrir el audio a %d Hz: %s\n", realRate,
                         audioDev.lastError().c_str());
            audioDev.stop();
            return 1;
        }
    }
    const int rate = audioDev.sampleRate();
    gb.setOutputLatencyMs(audioDev.outputLatencyMs());
    gb.setPreviewLatencyMs(audioDev.outputLatencyMs());
    std::printf("Audio      : %s\n", audioDev.deviceName().c_str());
    std::printf("Modo       : %s%s\n", audioDev.isExclusive() ? "exclusivo" : "compartido",
                audioDev.usedClient3() ? " (IAudioClient3)" : "");
    std::printf("Frecuencia : %d Hz\n", rate);
    std::printf("Periodo    : %d frames (%.2f ms)\n", audioDev.bufferFrames(),
                1000.0 * audioDev.bufferFrames() / rate);
    std::printf("Latencia   : %.2f ms (estimada, compensada al grabar)\n", audioDev.outputLatencyMs());
    if (!audioDev.lastError().empty()) std::printf("Aviso audio: %s\n", audioDev.lastError().c_str());

    // ---- Entrada de audio (REC IN): solo se abre al entrar en la pagina REC IN o al armar una toma ----
    {
        const auto ins = inputList();
        if (opt.input > 0 && opt.input >= static_cast<int>(ins.size())) {
            std::fprintf(stderr, "Error: --input %d no existe (hay %zu entradas; ver --list-inputs)\n", opt.input,
                         ins.size());
            audioDev.stop();
            return 1;
        }
        std::vector<app::InputDevice> devs;
        for (const auto& d : ins) devs.push_back({d.id, d.name, d.isDefault ? "default" : "wasapi"});
        gb.setAudioInput(std::make_shared<audio::WasapiInput>());
        gb.setInputDevices(devs);
        if (opt.input > 0) {  // elige la entrada con el campo `dev` de la pagina REC IN
            gb.setMode(app::Mode::RecIn);
            const auto pg = gb.page();
            for (std::size_t i = 0; i < pg.fields.size(); ++i)
                if (pg.fields[i].id == "dev") gb.adjustField(static_cast<int>(i), opt.input, false);
            gb.setMode(app::Mode::Main);
        }
        std::printf("Entrada    : %s (REC IN)\n",
                    ins.empty() ? "(ninguna)" : ins[static_cast<std::size_t>(opt.input)].name.c_str());
    }

    // ---- Kit ----
    // Con --kit se carga ya; sin el, el kit de prueba solo entra en el primer arranque (M7 §6), mas abajo.
    std::string kitDesc;
    if (opt.kitDir.empty()) {
        kitDesc = "vacio";
    } else {
        std::vector<std::string> errors;
        int loaded = 0;
        if (!gb.loadKitFolder(opt.kitDir, 0, errors, &loaded)) {
            std::fprintf(stderr, "Error: kit \"%s\": %s\n", opt.kitDir.c_str(),
                         errors.empty() ? "?" : errors[0].c_str());
            audioDev.stop();
            return 1;
        }
        for (const std::string& e : errors) std::fprintf(stderr, "Kit: %s\n", e.c_str());
        gb.loadTestKit(1);
        kitDesc = "banco A = " + opt.kitDir + " (" + std::to_string(loaded) + "/16 samples), banco B = kit sintetizado";
    }

    // ---- Biblioteca (BROWSE) y proyectos ----
    bool restored = false;
    gb.setMediaLibrary(std::make_shared<app::FsMediaLibrary>(opt.libraries, opt.projects));
    std::printf("Proyectos  : %s (%zu carpeta(s) de biblioteca)\n", opt.projects.c_str(), opt.libraries.size());
    if (opt.noRestore) {
        std::printf("Sesion     : no se restaura (--no-restore)\n");
    } else if (!opt.kitDir.empty()) {
        std::printf("Sesion     : no se restaura con --kit\n");
    } else if (gb.restoreAutosave()) {
        restored = true;
        std::printf("Sesion     : restaurada (autosave)\n");
    }
    if (opt.kitDir.empty()) {  // kit de prueba: solo en el primer arranque (sin proyectos ni autoguardado) o con --no-restore
        if (!restored && (opt.noRestore || gb.isFirstRun())) {
            gb.loadTestKit(0);
            kitDesc = "banco A = kit de prueba sintetizado (primer arranque)";
        } else {
            kitDesc = restored ? "el de la sesion restaurada" : "vacio (ya hay proyectos: usa BROWSE)";
        }
    }
    std::printf("Kit        : %s\n", kitDesc.c_str());

    // ---- MK2 ----
    WinMmTransport transport;
    if (!transport.open(opt.port)) {
        std::fprintf(stderr, "Error: no se encontro/abrio el MK2: %s\n", transport.lastError().c_str());
        std::fprintf(stderr, "mk2play necesita el MK2 (el teclado del PC no esta soportado).\n");
        audioDev.stop();
        return 1;
    }
    std::printf("MIDI       : entrada \"%s\", salida \"%s\"\n", transport.openedInputName().c_str(),
                transport.openedOutputName().c_str());

    SetConsoleCtrlHandler(ctrlHandler, TRUE);

    if (!gb.attachController(transport)) {
        std::fprintf(stderr, "Error: no se pudo iniciar el controlador MK2\n");
        audioDev.stop();
        transport.close();
        return 1;
    }
    std::printf("Listo. Golpea los pads; PLAY/RECORD para secuenciar. Ctrl+C para salir.\n");

    bool audioOffReported = false;
    while (g_running) {
        std::this_thread::sleep_for(milliseconds(20));
        if (!audioOffReported && !audioDev.running()) {  // audio desconectado
            audioOffReported = true;
            gb.setAudioOk(false);
            std::fprintf(stderr, "AUDIO OFF: %s\n", audioDev.lastError().c_str());
        }
    }

    std::printf("\nSaliendo...\n");
    gb.silence();
    gb.flushAutosave();  // con el audio todavia en marcha (necesita leer la secuencia)
    std::this_thread::sleep_for(milliseconds(100));
    audioDev.stop();
    gb.detachController();
    transport.close();
    gb.engine().sampler().collectGarbage();
    gb.engine().collectGarbage();
    g_done = true;
    return 0;
}
