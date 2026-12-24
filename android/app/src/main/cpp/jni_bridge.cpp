// Puente JNI entre Kotlin (dev.mk2.groovebox.NativeBridge) y el núcleo C++ (mk2::app::Groovebox).
//
// Replica el orden de arranque y apagado de mk2play (core/demo/mk2play.cpp):
//   init:     prepareAudio(48000) -> start -> (si la frecuencia real difiere) stop -> prepareAudio(real)
//             -> start -> setOutputLatencyMs -> biblioteca + restoreAutosave (kit de prueba solo en el primer arranque)
//   shutdown: silence -> ~100 ms -> audio.stop -> detachController -> cerrar AMidi -> destruir
//
// Hilos: todas las funciones JNI las llama Kotlin desde hilos de aplicación (nunca desde el hilo de
// audio) y se serializan con g.mu. El hilo de audio solo ejecuta Groovebox::renderAudio, sin JNI.
#include <android/log.h>
#include <jni.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "aaudio_device.hpp"
#include "aaudio_input.hpp"
#include "amidi_transport.hpp"
#include "jni_library.hpp"
#include "jni_text.hpp"
#include "mk2/app/groovebox.hpp"

namespace {

constexpr const char* kTag = "MK2";

void logI(const std::string& m) { __android_log_print(ANDROID_LOG_INFO, kTag, "%s", m.c_str()); }
void logW(const std::string& m) { __android_log_print(ANDROID_LOG_WARN, kTag, "%s", m.c_str()); }
void logE(const std::string& m) { __android_log_print(ANDROID_LOG_ERROR, kTag, "%s", m.c_str()); }

// Estado global del lado C++, protegido por mu.
struct Globals {
    std::mutex mu;
    std::unique_ptr<mk2::app::Groovebox> gb;
    std::unique_ptr<mk2::audio::AAudioDevice> audio;
    std::unique_ptr<mk2::AMidiTransport> midi;
    bool midiAttached = false;
    std::string midiName;
    std::string initError;
    std::string projectsDir;
    // REC IN: lo que Kotlin envia (puede llegar antes del init) y se aplica al crear el motor.
    std::vector<mk2::app::InputDevice> inputDevices;
    bool permission = true;
};

Globals g;

// UTF-8 estandar <-> UTF-16 de Java (jni_text.hpp): nombres con emoji o acentos viajan intactos.
std::string toStd(JNIEnv* env, jstring s) { return mk2jni::fromJava(env, s); }

jstring toJava(JNIEnv* env, const std::string& s) { return mk2jni::toJava(env, s); }

// ---- JSON mínimo (se parsea con org.json en Kotlin) ----
std::string jsonStr(const std::string& s) {
    std::string o = "\"";
    for (const unsigned char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default:
                if (c < 0x20) {
                    char b[8];
                    std::snprintf(b, sizeof b, "\\u%04x", c);
                    o += b;
                } else {
                    o += static_cast<char>(c);
                }
        }
    }
    return o + "\"";
}

std::string jsonNum(double v) {
    if (!std::isfinite(v)) return "0";
    char b[48];
    std::snprintf(b, sizeof b, "%.4f", v);
    return b;
}

// Con g.mu tomado. Vacío = sin problema. Cualquier error de envío o recepción tras el attach
// (el transporte limpia lastError al abrir) o isOpen()==false cuenta como fallo del MIDI.
std::string midiErrorLocked() {
    if (!g.midiAttached || !g.midi) return {};
    std::string e = g.midi->lastError();
    if (e.empty() && !g.midi->isOpen()) e = "transporte MIDI cerrado";
    return e;
}

const char* jsonBool(bool b) { return b ? "true" : "false"; }

const char* transportName(mk2::Transport t) {
    switch (t) {
        case mk2::Transport::Stopped: return "stopped";
        case mk2::Transport::CountIn: return "countin";
        case mk2::Transport::Playing: return "playing";
        case mk2::Transport::Recording: return "recording";
    }
    return "stopped";
}

const char* clickName(mk2::ClickMode m) {
    switch (m) {
        case mk2::ClickMode::Off: return "off";
        case mk2::ClickMode::RecOnly: return "rec";
        case mk2::ClickMode::Always: return "on";
    }
    return "off";
}

mk2::Grid toGrid(jint g) { return static_cast<mk2::Grid>(std::min(std::max(static_cast<int>(g), 0), mk2::kGridCount - 1)); }

// Con g.mu tomado. Para y destruye todo en el orden de mk2play.
void shutdownLocked() {
    if (!g.gb && !g.audio && !g.midi) return;
    logI("shutdown: autosave, silence, parar audio, soltar controlador, cerrar MIDI");
    // El autosave necesita el audio en marcha para leer la secuencia: va antes de pararlo.
    if (g.gb) g.gb->flushAutosave();
    if (g.gb) g.gb->silence();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    if (g.gb) g.gb->setXrunSource({});  // el audio se destruye antes que el Groovebox: que su trabajador ya no lo lea
    if (g.audio) g.audio->stop();
    if (g.gb) g.gb->detachController();
    if (g.midi) g.midi->close();
    if (g.gb) g.gb->engine().sampler().collectGarbage();
    g.midiAttached = false;
    g.midiName.clear();
    g.midi.reset();
    g.audio.reset();
    g.gb.reset();
    logI("shutdown completado");
}

bool initLocked(const std::string& filesDir, const std::string& projectsDir) {
    if (g.gb && g.audio) return true;  // idempotente
    shutdownLocked();                  // restos de un init fallido
    g.initError.clear();

    mk2::app::GrooveboxOptions gopt;
    gopt.log = [](const std::string& m) { logI(m); };
    gopt.warn = [](const std::string& m) { logW(m); };
    g.gb = std::make_unique<mk2::app::Groovebox>(gopt);
    g.audio = std::make_unique<mk2::audio::AAudioDevice>();
    mk2::app::Groovebox* gb = g.gb.get();
    mk2::audio::AAudioDevice* audio = g.audio.get();
    auto render = [gb](float* out, int frames) { gb->renderAudio(out, frames); };

    auto fail = [&](const std::string& why) {
        g.initError = why;
        logE("init falló: " + why);
        if (g.gb) g.gb->setXrunSource({});
        if (g.audio) g.audio->stop();
        g.audio.reset();
        g.gb.reset();
        return false;
    };

    mk2::audio::AudioConfig cfg;  // sampleRate 0 = el del dispositivo
    gb->prepareAudio(48000, 1024, 0.0);
    constexpr int kPreparedRate = 48000;
    if (!audio->start(cfg, render)) return fail("no se pudo abrir el audio: " + audio->lastError());
    if (audio->sampleRate() != kPreparedRate) {
        const int realRate = audio->sampleRate();
        const int realBuf = audio->bufferFrames();
        logI("frecuencia real " + std::to_string(realRate) + " Hz != " + std::to_string(kPreparedRate) +
             ": reabriendo");
        audio->stop();
        gb->prepareAudio(realRate, std::max(realBuf, 1024), 0.0);
        cfg.sampleRate = realRate;
        if (!audio->start(cfg, render) || audio->sampleRate() != realRate)
            return fail("no se pudo reabrir el audio a " + std::to_string(realRate) +
                        " Hz: " + audio->lastError());
    }
    gb->setOutputLatencyMs(audio->outputLatencyMs());
    gb->setPreviewLatencyMs(audio->outputLatencyMs());
    gb->setXrunSource([audio] { return audio->xruns(); });  // M8: xruns reales de AAudio (cpu.xruns y la prueba de estres)
    // REC IN: la entrada (AAudio) solo se abre al entrar en la pagina REC IN o al armar con fuente INPUT.
    gb->setAudioInput(std::make_shared<mk2::audio::AAudioInput>());
    gb->setInputDevices(g.inputDevices);
    gb->setRecPermission(g.permission);
    // Biblioteca y proyectos; si hay autosave se restaura. El kit de prueba solo entra en el primer arranque (sin ningun
    // proyecto ni autoguardado): despues de "nuevo proyecto" o de guardar algo, la app abre lo ultimo y no lo vuelve a poner.
    gb->setMediaLibrary(makeJniMediaLibrary(projectsDir));
    if (gb->restoreAutosave()) {
        logI("autosave restaurado");
    } else if (gb->isFirstRun()) {
        gb->loadTestKit(0);
        logI("primer arranque: kit de prueba");
    }

    char line[256];
    std::snprintf(line, sizeof line,
                  "Audio: %d Hz, burst %d frames, buffer %d frames, latencia %.2f ms, %s",
                  audio->sampleRate(), audio->framesPerBurst(), audio->bufferSizeFrames(),
                  audio->outputLatencyMs(), audio->isExclusive() ? "EXCLUSIVE" : "SHARED");
    logI(line);
    if (!audio->lastError().empty()) logW("Aviso audio: " + audio->lastError());
    logI("init completado (filesDir=" + filesDir + ")");
    return true;
}

}  // namespace

extern "C" {

JNIEXPORT jboolean JNICALL Java_dev_mk2_groovebox_NativeBridge_init(JNIEnv* env, jobject, jstring filesDir,
                                                                    jstring projectsDir) {
    const std::string dir = toStd(env, filesDir);
    std::string proj = toStd(env, projectsDir);
    if (proj.empty()) proj = dir + "/projects";
    std::lock_guard<std::mutex> lk(g.mu);
    g.projectsDir = proj;
    return initLocked(dir, proj) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_shutdown(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    shutdownLocked();
}

JNIEXPORT jboolean JNICALL Java_dev_mk2_groovebox_NativeBridge_attachMidi(JNIEnv* env, jobject, jobject device,
                                                                          jint devOutPort, jint devInPort) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (!g.gb) {
        logW("attachMidi sin init");
        return JNI_FALSE;
    }
    if (g.midiAttached) {  // sustituye al anterior
        g.gb->detachController();
        if (g.midi) g.midi->close();
        g.midiAttached = false;
    }
    auto t = std::make_unique<mk2::AMidiTransport>();
    if (!t->openFromJava(env, device, devOutPort, devInPort)) {
        logE("attachMidi: openFromJava falló: " + t->lastError());
        return JNI_FALSE;
    }
    if (!g.gb->attachController(*t)) {
        logE("attachMidi: attachController falló");
        t->close();
        return JNI_FALSE;
    }
    g.midi = std::move(t);
    g.midiAttached = true;
    logI("MIDI conectado (puerto MK2->app " + std::to_string(devOutPort) + ", app->MK2 " +
         std::to_string(devInPort) + ")");
    return JNI_TRUE;
}

// deviceGone = true: el MK2 ya no está (USB ausente, error nativo...). Se marca el transporte como
// muerto ANTES de soltar el controlador para que ningún envío pendiente reintente, y no se intenta
// la limpieza visual (pads, LEDs, LCD).
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_detachMidi(JNIEnv*, jobject, jboolean deviceGone) {
    std::lock_guard<std::mutex> lk(g.mu);
    const bool gone = deviceGone == JNI_TRUE;
    if (gone && g.midi) g.midi->markDead("dispositivo ausente");
    if (g.gb) g.gb->detachController(gone);
    if (g.midi) g.midi->close();
    if (g.midiAttached) logI(gone ? "MIDI desconectado (dispositivo ausente)" : "MIDI desconectado");
    g.midi.reset();
    g.midiAttached = false;
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_setMidiName(JNIEnv* env, jobject, jstring name) {
    std::lock_guard<std::mutex> lk(g.mu);
    g.midiName = toStd(env, name);
}

JNIEXPORT jstring JNICALL Java_dev_mk2_groovebox_NativeBridge_midiError(JNIEnv* env, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    return toJava(env, midiErrorLocked());
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_play(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->play();
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_stop(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->stop();
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_toggleRecord(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->toggleRecord();
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_setBpm(JNIEnv*, jobject, jdouble bpm) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->setBpm(bpm);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_setBank(JNIEnv*, jobject, jint bank) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->setBank(bank);
}

JNIEXPORT jstring JNICALL Java_dev_mk2_groovebox_NativeBridge_loadKitFolder(JNIEnv* env, jobject, jstring path) {
    const std::string dir = toStd(env, path);
    std::lock_guard<std::mutex> lk(g.mu);
    if (!g.gb) return toJava(env, "el motor no está iniciado");
    std::vector<std::string> errors;
    int loaded = 0;
    if (!g.gb->loadKitFolder(dir, 0, errors, &loaded)) {
        const std::string e = errors.empty() ? "error desconocido" : errors[0];
        logW("kit \"" + dir + "\": " + e);
        return toJava(env, e);
    }
    g.gb->loadTestKit(1);  // como mk2play --kit: el kit sintetizado pasa al banco B
    logI("kit \"" + dir + "\": " + std::to_string(loaded) + "/16 samples");
    std::string msg;
    for (const std::string& e : errors) {
        logW("kit: " + e);
        if (!msg.empty()) msg += "\n";
        msg += e;
    }
    if (!msg.empty()) msg = "Cargados " + std::to_string(loaded) + "/16. " + msg;
    return toJava(env, msg);
}

// ---- Acciones de la UI Compose (todas seguras sin motor iniciado) ----
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_padDown(JNIEnv*, jobject, jint slot, jint velocity) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->hostPadDown(slot, velocity);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_padUp(JNIEnv*, jobject, jint slot) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->hostPadUp(slot);
}

// Golpe con modificadores explicitos (tune -48..48, cutoff 0..255, length 0..255); el nucleo los recorta.
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_padDownMod(JNIEnv*, jobject, jint slot, jint velocity,
                                                                      jint tune, jint cutoff, jint length) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->hostPadDownMod(slot, velocity, tune, cutoff, length);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_toggleLevels16(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->hostToggleLevels16();
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_setLevels16Type(JNIEnv* env, jobject, jstring type) {
    const std::string id = toStd(env, type);
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb && !g.gb->hostSetLevels16Type(id)) logW("setLevels16Type: tipo desconocido \"" + id + "\"");
}

// Escala de 16 LEVELS TUNE por id (statusJson().scale); raiz y octava se editan con los campos de MAIN.
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_setScale(JNIEnv* env, jobject, jstring id) {
    const std::string s = toStd(env, id);
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb && !g.gb->hostSetScale(s)) logW("setScale: escala desconocida \"" + s + "\"");
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_setRoot(JNIEnv*, jobject, jint root) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->hostSetRoot(root);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_setOct(JNIEnv*, jobject, jint oct) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->hostSetOct(oct);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_playFromStart(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->hostPlayFromStart();
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_toggleFullLevel(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->hostToggleFullLevel();
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_setNoteRepeat(JNIEnv*, jobject, jboolean active,
                                                                         jint grid) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->hostSetNoteRepeat(active == JNI_TRUE, toGrid(grid));
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_tapTempo(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->hostTapTempo();
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_setQuantize(JNIEnv*, jobject, jboolean on, jint grid) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->hostSetQuantize(on == JNI_TRUE, toGrid(grid));
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_setLengthBars(JNIEnv*, jobject, jint bars) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->hostSetLengthBars(bars);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_setSwing(JNIEnv*, jobject, jfloat percent) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->hostSetSwing(percent);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_setClickMode(JNIEnv*, jobject, jint mode) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->hostSetClickMode(mode);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_undo(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->hostUndo();
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_redo(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->hostRedo();
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_setErase(JNIEnv*, jobject, jboolean held) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->hostSetErase(held == JNI_TRUE);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_clearSequence(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->hostClearSequence();
}

// ---- Paginas y campos (M1): todas seguras sin motor iniciado ----
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_setMode(JNIEnv* env, jobject, jstring mode) {
    const std::string id = toStd(env, mode);
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb && !g.gb->setModeById(id)) logW("setMode: modo desconocido \"" + id + "\"");
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_focusField(JNIEnv*, jobject, jint index) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->focusField(index);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_adjustField(JNIEnv*, jobject, jint index, jint delta,
                                                                       jboolean fine) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->adjustField(index, delta, fine == JNI_TRUE);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_fieldDefault(JNIEnv*, jobject, jint index) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->fieldDefault(index);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_pressEnter(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->pressEnter();
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_toggleSlotMute(JNIEnv*, jobject, jint slot) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->toggleSlotMute(slot);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_setLcdPalette(JNIEnv*, jobject, jint palette) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->setLcdPalette(palette);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_selectSlot(JNIEnv*, jobject, jint slot) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->selectSlot(slot);
}

// 16 nombres del banco (orden de slot). Sin motor o banco invalido: 16 cadenas vacias.
JNIEXPORT jobjectArray JNICALL Java_dev_mk2_groovebox_NativeBridge_bankNames(JNIEnv* env, jobject, jint bank) {
    constexpr jsize kN = mk2::kPadsPerBank;
    std::string names[kN];
    {
        std::lock_guard<std::mutex> lk(g.mu);
        if (g.gb && bank >= 0 && bank < mk2::kBanks)
            for (jsize i = 0; i < kN; ++i) names[i] = g.gb->slotName(bank * mk2::kPadsPerBank + i);
    }
    jclass strCls = env->FindClass("java/lang/String");
    if (!strCls) return nullptr;
    jstring empty = env->NewStringUTF("");
    jobjectArray arr = empty ? env->NewObjectArray(kN, strCls, empty) : nullptr;
    if (empty) env->DeleteLocalRef(empty);
    env->DeleteLocalRef(strCls);
    if (!arr) return nullptr;
    for (jsize i = 0; i < kN; ++i) {
        if (names[i].empty()) continue;
        jstring js = toJava(env, names[i]);
        if (!js) {
            env->ExceptionClear();  // UTF-8 modificado invalido: se deja vacio
            continue;
        }
        env->SetObjectArrayElement(arr, i, js);
        env->DeleteLocalRef(js);
    }
    return arr;
}

// Picos 0..1 por bloque; array vacio si no hay sample o el motor no esta iniciado.
JNIEXPORT jfloatArray JNICALL Java_dev_mk2_groovebox_NativeBridge_slotPeaks(JNIEnv* env, jobject, jint slot,
                                                                            jint buckets) {
    std::vector<float> pk;
    {
        std::lock_guard<std::mutex> lk(g.mu);
        if (g.gb) g.gb->slotPeaks(slot, buckets, pk);
    }
    jfloatArray arr = env->NewFloatArray(static_cast<jsize>(pk.size()));
    if (!arr) return nullptr;
    if (!pk.empty()) env->SetFloatArrayRegion(arr, 0, static_cast<jsize>(pk.size()), pk.data());
    return arr;
}

// ---- Edicion y troceo de samples (M3-A, pagina "sample"): seguras sin motor iniciado. Operan sobre el pad
//      seleccionado (selectSlot); el analisis, apply y crop corren en el trabajador del nucleo. ----
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_sampleSetStart(JNIEnv*, jobject, jint frame) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->sampleSetStart(frame);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_sampleSetEnd(JNIEnv*, jobject, jint frame) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->sampleSetEnd(frame);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_sliceAdd(JNIEnv*, jobject, jint frame) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->sliceAdd(frame);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_sliceRemove(JNIEnv*, jobject, jint index) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->sliceRemove(index);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_sliceMove(JNIEnv*, jobject, jint index, jint frame) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->sliceMove(index, frame);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_sliceClear(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->sliceClear();
}

// mode: "equal" | "trans" | "bpm" | "manual" | "live" | "trim"; sens 0..100.
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_sampleChop(JNIEnv* env, jobject, jstring mode, jint count,
                                                                      jfloat sens, jint bars) {
    const std::string m = toStd(env, mode);
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb && !g.gb->sampleChop(m, count, sens, bars)) logW("sampleChop: modo desconocido \"" + m + "\"");
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_sampleSelectSlice(JNIEnv*, jobject, jint index) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->sampleSelectSlice(index);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_sampleSetCursor(JNIEnv*, jobject, jint frame) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->sampleSetCursor(frame);
}

// mode: "pads" | "new"; destSlot < 0 = el de statusJson().sampleEdit.dest. Sin confirmacion.
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_sampleApply(JNIEnv* env, jobject, jint destSlot, jstring mode) {
    const std::string m = toStd(env, mode);
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb && !g.gb->sampleApply(destSlot, m)) logW("sampleApply: modo desconocido \"" + m + "\"");
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_sampleCrop(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->sampleCrop();
}

// index >= 0 = ese slice, -1 = region completa, -2 = parar.
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_sampleAudition(JNIEnv*, jobject, jint index) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->sampleAudition(index);
}

// LIVE CHOP (ver Groovebox::sampleLiveToggle / sampleLiveHit / sampleLiveUndo / sampleSetSnap).
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_sampleLiveToggle(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->sampleLiveToggle();
}

// pad 0..15 del banco; -1 = el primer pad sin marcador.
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_sampleLiveHit(JNIEnv*, jobject, jint pad) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->sampleLiveHit(pad);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_sampleLiveUndo(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->sampleLiveUndo();
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_sampleSetThru(JNIEnv*, jobject, jboolean on) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->sampleSetThru(on != JNI_FALSE);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_sampleSetChoke(JNIEnv*, jobject, jboolean on) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->sampleSetChoke(on != JNI_FALSE);
}

// STRETCH del pad (slot absoluto). mode: "off" | "tape" | "beats" | "smooth"; bars 0.25..16 (ver Groovebox::padSetStretch).
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_padSetStretch(JNIEnv* env, jobject, jint slot, jstring mode) {
    const std::string m = toStd(env, mode);
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb && !g.gb->padSetStretch(slot, m)) logW("padSetStretch: slot o modo no valido \"" + m + "\"");
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_padSetStretchBars(JNIEnv*, jobject, jint slot, jfloat bars) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->padSetStretchBars(slot, bars);
}

// Como sampleAudition pero SOLO la region (sin play-through); en LIVE index = pad 0..15.
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_sampleAuditionSlice(JNIEnv*, jobject, jint index) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->sampleAuditionSlice(index);
}

// TRIM: con LINK mover start/end del pad arrastra el borde adyacente de los pads vecinos que comparten su Sample.
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_sampleSetLink(JNIEnv*, jobject, jboolean on) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->sampleSetLink(on != JNI_FALSE);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_sampleSetSnap(JNIEnv*, jobject, jboolean on) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->sampleSetSnap(on != JNI_FALSE);
}

// Picos 0..1 por bloque de [fromFrame, toFrame); array vacio si no hay sample o el rango es nulo.
JNIEXPORT jfloatArray JNICALL Java_dev_mk2_groovebox_NativeBridge_slotPeaksRange(JNIEnv* env, jobject, jint slot,
                                                                                 jint fromFrame, jint toFrame,
                                                                                 jint buckets) {
    std::vector<float> pk;
    {
        std::lock_guard<std::mutex> lk(g.mu);
        if (g.gb) g.gb->slotPeaksRange(slot, fromFrame, toFrame, buckets, pk);
    }
    jfloatArray arr = env->NewFloatArray(static_cast<jsize>(pk.size()));
    if (!arr) return nullptr;
    if (!pk.empty()) env->SetFloatArrayRegion(arr, 0, static_cast<jsize>(pk.size()), pk.data());
    return arr;
}

// 16 contadores de disparos del banco (ceros si no hay motor).
JNIEXPORT jintArray JNICALL Java_dev_mk2_groovebox_NativeBridge_triggerCounts(JNIEnv* env, jobject, jint bank) {
    constexpr jsize kN = mk2::kPadsPerBank;
    jint v[kN] = {};
    {
        std::lock_guard<std::mutex> lk(g.mu);
        if (g.gb && bank >= 0 && bank < mk2::kBanks)
            for (jsize i = 0; i < kN; ++i)
                v[i] = static_cast<jint>(g.gb->triggerCount(bank * mk2::kPadsPerBank + i));
    }
    jintArray arr = env->NewIntArray(kN);
    if (!arr) return nullptr;
    env->SetIntArrayRegion(arr, 0, kN, v);
    return arr;
}

// ---- REC IN (M4): seguras sin motor iniciado ----
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_recArm(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->recArm();
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_recStop(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->recStop();
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_recCancel(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->recCancel();
}

// Picos 0..1 de lo grabado hasta ahora repartidos en `buckets`; array vacio si no hay toma.
JNIEXPORT jfloatArray JNICALL Java_dev_mk2_groovebox_NativeBridge_recPeaks(JNIEnv* env, jobject, jint buckets) {
    std::vector<float> pk;
    {
        std::lock_guard<std::mutex> lk(g.mu);
        if (g.gb) g.gb->recPeaks(buckets, pk);
    }
    jfloatArray arr = env->NewFloatArray(static_cast<jsize>(pk.size()));
    if (!arr) return nullptr;
    if (!pk.empty()) env->SetFloatArrayRegion(arr, 0, static_cast<jsize>(pk.size()), pk.data());
    return arr;
}

// Un elemento "id\u001Fname\u001Ftype" por entrada (id 0 = por defecto).
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_setInputDevices(JNIEnv* env, jobject, jobjectArray devices) {
    std::vector<mk2::app::InputDevice> list;
    const jsize n = devices ? env->GetArrayLength(devices) : 0;
    for (jsize i = 0; i < n; ++i) {
        jstring js = static_cast<jstring>(env->GetObjectArrayElement(devices, i));
        if (!js) continue;
        const std::string item = toStd(env, js);
        env->DeleteLocalRef(js);
        const size_t a = item.find('\x1F');
        const size_t b = a == std::string::npos ? a : item.find('\x1F', a + 1);
        mk2::app::InputDevice d;
        d.id = std::atoi(item.substr(0, a).c_str());
        if (a != std::string::npos) d.name = item.substr(a + 1, b == std::string::npos ? std::string::npos : b - a - 1);
        if (b != std::string::npos) d.type = item.substr(b + 1);
        list.push_back(std::move(d));
    }
    std::lock_guard<std::mutex> lk(g.mu);
    g.inputDevices = list;
    if (g.gb) g.gb->setInputDevices(std::move(list));
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_recPermission(JNIEnv*, jobject, jboolean granted) {
    std::lock_guard<std::mutex> lk(g.mu);
    g.permission = granted == JNI_TRUE;
    if (g.gb) g.gb->setRecPermission(g.permission);
}

// Extra (no esta en el contrato): Kotlin avisa de que no pudo poner el servicio en primer plano con el tipo
// microphone; si hay una toma INPUT armada o grabando se cancela con ese mensaje.
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_recFail(JNIEnv* env, jobject, jstring message) {
    const std::string m = toStd(env, message);
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->recFail(m);
}

// Extra: true si hay una toma INPUT armada o grabando (el servicio sube/baja el tipo microphone). Barata.
JNIEXPORT jboolean JNICALL Java_dev_mk2_groovebox_NativeBridge_recInputActive(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    return g.gb && g.gb->recInputActive() ? JNI_TRUE : JNI_FALSE;
}

// ---- Browser, proyectos y autosave (M2): seguras sin motor iniciado. saveProject/loadProject/listProjects/
//      flushAutosave esperan al trabajador del nucleo o leen disco: llamarlas desde un hilo de fondo. ----
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_browseSetRoot(JNIEnv*, jobject, jint index) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->browseSetRoot(index);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_browseOpen(JNIEnv*, jobject, jint index) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->browseOpen(index);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_browseUp(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->browseUp();
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_browseSelect(JNIEnv*, jobject, jint index) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->browseSelect(index);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_browseLoadToSlot(JNIEnv*, jobject, jint index,
                                                                            jint slot) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->browseLoadToSlot(index, slot);
}

// Carga un archivo por id de biblioteca en un pad (p. ej. el WAV extraido de un video); true si se encolo.
JNIEXPORT jboolean JNICALL Java_dev_mk2_groovebox_NativeBridge_loadFileToSlot(JNIEnv* env, jobject, jstring id,
                                                                              jstring name, jint slot,
                                                                              jboolean openSample) {
    const std::string i = toStd(env, id);
    const std::string n = toStd(env, name);
    std::lock_guard<std::mutex> lk(g.mu);
    return (g.gb && g.gb->loadFileToSlot(i, n, slot, openSample != JNI_FALSE)) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jint JNICALL Java_dev_mk2_groovebox_NativeBridge_loadFileTracked(JNIEnv* env, jobject, jstring id,
                                                                           jstring name, jint slot) {
    const std::string i = toStd(env, id);
    const std::string n = toStd(env, name);
    std::lock_guard<std::mutex> lk(g.mu);
    return g.gb ? g.gb->loadFileTracked(i, n, slot) : -1;
}

JNIEXPORT jstring JNICALL Java_dev_mk2_groovebox_NativeBridge_loadResult(JNIEnv* env, jobject, jint ticket) {
    std::lock_guard<std::mutex> lk(g.mu);
    return toJava(env, g.gb ? g.gb->loadResult(ticket) : std::string("MOTOR NO DISPONIBLE"));
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_browseSetFilter(JNIEnv* env, jobject, jstring text) {
    const std::string t = toStd(env, text);
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->browseSetFilter(t);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_browsePreviewEnabled(JNIEnv*, jobject,
                                                                                jboolean enabled) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->browsePreviewEnabled(enabled == JNI_TRUE);
}

// Devuelve el nombre usado ("" sin motor o sin biblioteca).
JNIEXPORT jstring JNICALL Java_dev_mk2_groovebox_NativeBridge_saveProject(JNIEnv* env, jobject, jstring name) {
    const std::string n = toStd(env, name);
    std::lock_guard<std::mutex> lk(g.mu);
    return toJava(env, g.gb ? g.gb->saveProject(n) : std::string());
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_loadProject(JNIEnv* env, jobject, jstring id) {
    const std::string i = toStd(env, id);
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->loadProject(i);
}

// Un elemento "id\u001Fname" por proyecto.
JNIEXPORT jobjectArray JNICALL Java_dev_mk2_groovebox_NativeBridge_listProjects(JNIEnv* env, jobject) {
    std::vector<std::string> items;
    {
        std::lock_guard<std::mutex> lk(g.mu);
        if (g.gb)
            for (const mk2::app::ProjectInfo& p : g.gb->listProjects()) items.push_back(p.id + "\x1F" + p.name);
    }
    jclass strCls = env->FindClass("java/lang/String");
    if (!strCls) return nullptr;
    jobjectArray arr = env->NewObjectArray(static_cast<jsize>(items.size()), strCls, nullptr);
    env->DeleteLocalRef(strCls);
    if (!arr) return nullptr;
    for (size_t i = 0; i < items.size(); ++i) {
        jstring js = toJava(env, items[i]);
        if (!js) {
            env->ExceptionClear();
            continue;
        }
        env->SetObjectArrayElement(arr, static_cast<jsize>(i), js);
        env->DeleteLocalRef(js);
    }
    return arr;
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_flushAutosave(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->flushAutosave();
}

// Vuelve a crear la biblioteca y a llamar a setMediaLibrary (raices nuevas o quitadas). Reinicia el browser.
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_libraryRefresh(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->setMediaLibrary(makeJniMediaLibrary(g.projectsDir));
}

// ---- Varias secuencias, edicion de eventos, song y exportar WAV (M5-A): seguras sin motor iniciado ----
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_seqSelect(JNIEnv*, jobject, jint index) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->seqSelect(index);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_seqCopy(JNIEnv*, jobject, jint src, jint dst) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->seqCopy(src, dst);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_seqClear(JNIEnv*, jobject, jint index) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->seqClear(index);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_seqFork(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->seqFork();
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_seqDouble(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->seqDouble();
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_seqSetLength(JNIEnv*, jobject, jint bars) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->seqSetLength(bars);
}

// Extra (no esta en el contrato): nombre de la secuencia.
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_seqRename(JNIEnv* env, jobject, jint index, jstring name) {
    const std::string n = toStd(env, name);
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->seqSetName(index, n);
}

// [tick, slot, vel, durTicks, tune, cutoff, length] x N de la secuencia activa en [fromTick, toTick); vacio si no hay.
JNIEXPORT jintArray JNICALL Java_dev_mk2_groovebox_NativeBridge_seqEvents(JNIEnv* env, jobject, jint fromTick,
                                                                         jint toTick) {
    std::vector<mk2::SeqEvent> ev;
    {
        std::lock_guard<std::mutex> lk(g.mu);
        if (g.gb) g.gb->seqEvents(fromTick, toTick, ev);
    }
    std::vector<jint> flat;
    flat.reserve(ev.size() * 7);
    for (const mk2::SeqEvent& e : ev) {
        flat.push_back(static_cast<jint>(e.tick));
        flat.push_back(static_cast<jint>(e.slot));
        flat.push_back(static_cast<jint>(e.vel));
        flat.push_back(static_cast<jint>(e.durTicks));
        flat.push_back(static_cast<jint>(e.tune));
        flat.push_back(static_cast<jint>(e.cutoff));
        flat.push_back(static_cast<jint>(e.length));
    }
    jintArray arr = env->NewIntArray(static_cast<jsize>(flat.size()));
    if (!arr) return nullptr;
    if (!flat.empty()) env->SetIntArrayRegion(arr, 0, static_cast<jsize>(flat.size()), flat.data());
    return arr;
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_eventAdd(JNIEnv*, jobject, jint slot, jint tick, jint vel,
                                                                    jint durTicks) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->eventAdd(slot, tick, vel, durTicks);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_eventRemove(JNIEnv*, jobject, jint slot, jint tick) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->eventRemove(slot, tick);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_eventSetVel(JNIEnv*, jobject, jint slot, jint tick, jint vel) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->eventSetVel(slot, tick, vel);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_eventMove(JNIEnv*, jobject, jint slot, jint tick, jint newTick) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->eventMove(slot, tick, newTick);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_songSetMode(JNIEnv*, jobject, jboolean on) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->songSetMode(on == JNI_TRUE);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_songSetLoop(JNIEnv*, jobject, jboolean on) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->songSetLoop(on == JNI_TRUE);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_songInsert(JNIEnv*, jobject, jint pos, jint seq, jint reps) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->songInsert(pos, seq, reps);
}

// M7.2: cursor y undo / redo de la cancion
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_songSetCursor(JNIEnv*, jobject, jint pos) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->songSetCursor(pos);
}
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_songMove(JNIEnv*, jobject, jint from, jint to) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->songMove(from, to);
}
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_songUndo(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->songUndo();
}
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_songRedo(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->songRedo();
}
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_songRemove(JNIEnv*, jobject, jint pos) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->songRemove(pos);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_songSet(JNIEnv*, jobject, jint pos, jint seq, jint reps) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->songSet(pos, seq, reps);
}

// what = "seq" | "song"; el render va en el trabajador del nucleo (progreso en statusJson().seq).
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_exportWav(JNIEnv* env, jobject, jstring what, jint loops) {
    const std::string w = toStd(env, what);
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->exportWav(w, loops);
}

// ---- M6.1 Mixer y FX (docs/m6.1-mixer-pro.md §3). Todas son de bloqueo corto (ctlMu del nucleo, sin esperas). ----
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_mixSetVol(JNIEnv*, jobject, jint slot, jfloat db) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->mixSetVol(slot, db);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_mixSetPan(JNIEnv*, jobject, jint slot, jfloat pan) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->mixSetPan(slot, pan);
}

// aux 0..3 = A..D; amount 0..1.
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_mixSetSend(JNIEnv*, jobject, jint slot, jint aux,
                                                                      jfloat amount) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->mixSetSend(slot, aux, amount);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_mixSetSolo(JNIEnv*, jobject, jint slot, jboolean on) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->mixSetSolo(slot, on == JNI_TRUE);
}

// EQ parametrico del canal. band 0..3: param 0 TYPE (0 LOW CUT, 1 LOW SHELF, 2 BELL, 3 HIGH SHELF, 4 HIGH CUT, 5 NOTCH), 1 FREQ Hz,
// 2 GAIN dB, 3 Q, 4 ON (0/1). band -1: param 4 = EQ ON / bypass, param 5 = valores por defecto.
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_mixSetEq(JNIEnv*, jobject, jint slot, jint band, jint param,
                                                                    jfloat value) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->mixSetEq(slot, band, param, value);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_pgmSetVol(JNIEnv*, jobject, jint bank, jfloat db) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->pgmSetVol(bank, db);
}

// type: "off" | "eq" | "filter" | "comp" | "drive" | "chorus" | "delay" | "reverb" | "vinyl" (otro id: se ignora).
// Si la reserva de 24 efectos esta llena no cambia nada y el aviso "FX FULL 24/24" sale por "message".
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_fxSetType(JNIEnv* env, jobject, jint chain, jint slot,
                                                                     jstring type) {
    const std::string t = toStd(env, type);
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->fxSetTypeById(chain, slot, t);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_fxSetParam(JNIEnv*, jobject, jint chain, jint slot,
                                                                      jint index, jfloat value) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->fxSetParam(chain, slot, index, value);
}

// M8: pagina de parametros (1..N), banda seleccionada del GEQ (0..N-1) y prueba de estres (segundos).
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_fxSetPage(JNIEnv*, jobject, jint chain, jint slot, jint page) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->fxSetPage(chain, slot, page);
}
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_geqSelectBand(JNIEnv*, jobject, jint band) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->geqSelectBand(band);
}
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_stressTest(JNIEnv*, jobject, jint seconds) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->stressTest(seconds);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_fxSwap(JNIEnv*, jobject, jint chain, jint a, jint b) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->fxSwap(chain, a, b);
}

// aux 0..3 = retorno del AUX; 4 = vol master.
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_fxSetReturn(JNIEnv*, jobject, jint aux, jfloat db) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->fxSetReturn(aux, db);
}

JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_fxSelect(JNIEnv*, jobject, jint chain, jint slot) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->fxSelect(chain, slot);
}

// BEAT FX (M7 §4): la tablet manda pulsar / soltar el pad 0..15 como un pad del MK2 en modo BEAT FX.
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_beatFxPad(JNIEnv*, jobject, jint pad, jboolean down) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->beatFxPad(pad, down == JNI_TRUE);
}
// Pagina 2 de BEAT FX: pad 0 = OFF, pad 1 = LOOPER, el resto vacios (no hacen nada).
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_beatFxPad2(JNIEnv*, jobject, jint pad, jboolean down) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->beatFxPad2(pad, down == JNI_TRUE);
}
// M7.2: pagina activa de BEAT FX (1 | 2) y MULTI (varios efectos a la vez)
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_beatFxSetPage(JNIEnv*, jobject, jint page) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->beatFxSetPage(page);
}
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_beatFxSetMulti(JNIEnv*, jobject, jboolean on) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->beatFxSetMulti(on == JNI_TRUE);
}
// Longitud del LOOPER: 0 1/16, 1 1/8, 2 1/4, 3 1/2, 4 BAR
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_beatFxSetLen(JNIEnv*, jobject, jint index) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->beatFxSetLen(index);
}
// Probador de LEDs (DIAG): con target < 0 los 4 botones de banco muestran `value` (0..127; con staircase, value + i); con
// target >= 0 solo el boton de esa nota (Button) muestra `value` y los bancos siguen con su logica normal.
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_ledProbe(JNIEnv*, jobject, jint value, jboolean staircase, jint target) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->setLedProbe(value, staircase == JNI_TRUE, target);
}
// LEDs de reposo: true = TENUE (botones con funcion en nivel 1), false = APAGADO (nivel 0, como antes).
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_ledIdleDim(JNIEnv*, jobject, jboolean dim) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->setIdleLedsDim(dim == JNI_TRUE);
}
// Toque en la tablet (reposo, M7.1): reinicia la cuenta de 5 min del MK2 y quita su salvapantallas.
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_userActivity(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->userActivity();
}
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_ledProbeOff(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->clearLedProbe();
}
// 0 OFF, 1 1/16, 2 1/8, 3 1/4, 4 BAR
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_beatFxSetQuant(JNIEnv*, jobject, jint index) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->beatFxSetQuant(index);
}
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_beatFxSetLatch(JNIEnv*, jobject, jboolean on) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->beatFxSetLatch(on == JNI_TRUE);
}
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_beatFxSetWet(JNIEnv*, jobject, jfloat wet) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->beatFxSetWet(wet);
}
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_beatFxSetCtl(JNIEnv*, jobject, jfloat x, jboolean touching) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->beatFxSetCtl(x, touching == JNI_TRUE);
}

// Proyecto nuevo en blanco (M7 §6). Sin confirmacion: la pide la tablet si project.dirty. Asincrono (trabajador).
JNIEXPORT void JNICALL Java_dev_mk2_groovebox_NativeBridge_newProject(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    if (g.gb) g.gb->newProject();
}

// 30 valores: 16 pads del banco, AUX A..D L/R (8), PGM del banco L/R (2), MASTER L/R (2), cpu (0..1), fxUsed. Sin motor: 0.
JNIEXPORT jfloatArray JNICALL Java_dev_mk2_groovebox_NativeBridge_mixerMeters(JNIEnv* env, jobject, jint bank) {
    float m[30] = {};
    {
        std::lock_guard<std::mutex> lk(g.mu);
        if (g.gb) g.gb->mixerMeters(bank, m);
    }
    jfloatArray arr = env->NewFloatArray(30);
    if (!arr) return nullptr;
    env->SetFloatArrayRegion(arr, 0, 30, m);
    return arr;
}

JNIEXPORT jstring JNICALL Java_dev_mk2_groovebox_NativeBridge_statusJson(JNIEnv* env, jobject) {
    std::lock_guard<std::mutex> lk(g.mu);
    std::string j = "{";
    if (!g.gb || !g.audio) {
        j += "\"initialized\":false,\"initError\":" + jsonStr(g.initError) + "}";
        return toJava(env, j);
    }
    // Como mk2play: si el audio se cae, AUDIO OFF en el LCD y el estado.
    g.gb->setAudioOk(g.audio->running());
    const mk2::app::GrooveboxStatus s = g.gb->status();
    const mk2::audio::AAudioDevice& a = *g.audio;

    j += "\"initialized\":true,\"initError\":\"\"";
    j += ",\"transport\":" + jsonStr(transportName(s.transport));
    j += ",\"bpm\":" + jsonNum(s.bpm);
    j += ",\"bar\":" + std::to_string(s.bar);
    j += ",\"beat\":" + std::to_string(s.beat);
    j += ",\"countInBeat\":" + std::to_string(s.countInBeat);
    j += ",\"lengthBars\":" + std::to_string(s.lengthBars);
    j += ",\"loopBars\":" + std::to_string(s.lengthBars);
    j += ",\"loopPos\":" + jsonNum(s.loopPos);
    j += std::string(",\"recordArmed\":") + jsonBool(s.recordArmed);
    j += std::string(",\"quantize\":") + jsonBool(s.quantize);
    j += ",\"quantizeGrid\":" + std::to_string(static_cast<int>(s.quantizeGrid));
    j += std::string(",\"repeat\":") + jsonBool(s.repeat);
    j += ",\"repeatGrid\":" + std::to_string(static_cast<int>(s.repeatGrid));
    j += ",\"swing\":" + jsonNum(s.swing);
    j += std::string(",\"erase\":") + jsonBool(s.erase);
    j += std::string(",\"undoAvailable\":") + jsonBool(s.undoAvailable);
    j += ",\"undoDepth\":" + std::to_string(s.undoDepth);
    j += ",\"redoDepth\":" + std::to_string(s.redoDepth);
    j += std::string(",\"redoAvailable\":") + jsonBool(s.redoAvailable);
    j += ",\"clickMode\":" + jsonStr(clickName(s.clickMode));
    j += ",\"bank\":" + std::to_string(s.bank);
    j += std::string(",\"fullLevel\":") + jsonBool(s.fullLevel);
    j += std::string(",\"shift\":") + jsonBool(s.shift);
    j += ",\"lastPad\":" + std::to_string(s.lastPad);
    j += ",\"lastBank\":" + std::to_string(s.lastBank);
    j += ",\"lastVelocity\":" + std::to_string(s.lastVelocity);
    j += ",\"lastPadName\":" + jsonStr(s.lastPadName);
    j += ",\"lastName\":" + jsonStr(s.lastPadName);
    j += ",\"lastVel\":" + std::to_string(s.lastVelocity);
    j += ",\"voices\":" + std::to_string(s.voices);
    j += ",\"cpuPercent\":" + std::to_string(s.cpuPercent);
    // M8: "cpu" es un objeto (la tablet tambien acepta el entero antiguo) y "stress" va en el primer nivel
    j += ",\"cpu\":{\"load\":" + jsonNum(s.cpu.load) + ",\"peak\":" + jsonNum(s.cpu.peak) +
         ",\"overloads\":" + std::to_string(s.cpu.overloads) + ",\"xruns\":" + std::to_string(s.cpu.xruns) +
         ",\"voiceCap\":" + std::to_string(s.cpu.voiceCap) + ",\"guardEvents\":" + std::to_string(s.cpu.guardEvents) + "}";
    {
        const mk2::app::StressStatus& st = s.stress;
        j += std::string(",\"stress\":{\"running\":") + jsonBool(st.running) + ",\"left\":" + jsonNum(st.left);
        if (!st.running && st.hasReport)  // el informe (parseStressInfo: hasReport = existe "cpuPeak") solo de una prueba terminada
            j += ",\"cpuPeak\":" + jsonNum(st.cpuPeak) + ",\"overloads\":" + std::to_string(st.overloads) +
                 ",\"xruns\":" + std::to_string(st.xruns) + ",\"minVoiceCap\":" + std::to_string(st.minVoiceCap) +
                 ",\"guardEvents\":" + std::to_string(st.guardEvents);
        j += "}";
    }
    j += ",\"volumeDb\":" + std::to_string(s.volumeDb);
    j += ",\"meterL\":" + jsonNum(s.meterL);
    j += ",\"meterR\":" + jsonNum(s.meterR);
    j += std::string(",\"clip\":") + jsonBool(s.clip);
    j += std::string(",\"audioOk\":") + jsonBool(s.audioOk);
    j += std::string(",\"controllerConnected\":") + jsonBool(s.controllerConnected);
    j += ",\"inputSeq\":" + std::to_string(s.inputSeq);
    j += ",\"idleMs\":" + std::to_string(s.idleMs);
    j += std::string(",\"saverActive\":") + jsonBool(s.saverActive);
    j += ",\"message\":" + jsonStr(s.message);

    const mk2::app::PageView pg = g.gb->page();
    j += ",\"page\":{\"mode\":" + jsonStr(mk2::app::modeId(pg.mode));
    j += ",\"title\":" + jsonStr(pg.title);
    j += ",\"focus\":" + std::to_string(pg.focus);
    j += std::string(",\"modeMenu\":") + jsonBool(pg.modeMenu);
    j += ",\"fields\":[";
    for (size_t i = 0; i < pg.fields.size(); ++i) {
        const mk2::app::PageField& f = pg.fields[i];
        if (i) j += ",";
        j += "{\"id\":" + jsonStr(f.id) + ",\"label\":" + jsonStr(f.label) + ",\"value\":" + jsonStr(f.value) +
             std::string(",\"editable\":") + jsonBool(f.editable) + "}";
    }
    j += "]}";
    j += ",\"selectedSlot\":" + std::to_string(s.selectedSlot);
    j += std::string(",\"baking\":") + jsonBool(s.baking);
    j += std::string(",\"bakeTruncated\":") + jsonBool(s.bakeTruncated);
    j += std::string(",\"unbakeAvailable\":") + jsonBool(s.unbakeAvailable);
    j += ",\"padMutes\":[";
    for (size_t i = 0; i < s.padMutes.size(); ++i) j += std::string(i ? "," : "") + jsonBool(s.padMutes[i]);
    j += "]";
    j += ",\"mutedSlots\":[";
    {
        bool first = true;
        for (size_t i = 0; i < s.slotMutes.size(); ++i) {
            if (!s.slotMutes[i]) continue;
            j += (first ? "" : ",") + std::to_string(i);
            first = false;
        }
    }
    j += "]";
    j += ",\"stripMode\":" + jsonStr(mk2::app::stripModeId(s.stripMode));
    j += std::string(",\"levels16\":") + jsonBool(s.levels16);
    j += ",\"levels16Type\":" + jsonStr(mk2::app::levels16TypeId(s.levels16Type));
    j += ",\"scale\":" + jsonStr(mk2::app::scaleId(s.scale));
    j += ",\"root\":" + std::to_string(s.root);
    j += ",\"oct\":" + std::to_string(s.oct);
    j += ",\"levels16Labels\":[";
    for (size_t i = 0; i < s.levels16Labels.size(); ++i) j += (i ? "," : "") + jsonStr(s.levels16Labels[i]);
    j += "]";
    j += ",\"lcdPalette\":" + std::to_string(s.lcdPalette);
    // Touch strip FX / THROW (M7 §4b): destino asignado ("" = ninguno), SPRING y AUX del THROW (0..3)
    j += ",\"stripTarget\":" + jsonStr(s.stripTarget);
    j += std::string(",\"spring\":") + jsonBool(s.stripSpring);
    j += ",\"throwAux\":" + std::to_string(s.throwAux);
    {
        // BEAT FX (M7 §4): active / pending = id de efecto (0..30, -1 = ninguno); held = pads 0..15 (pagina 1) o 16..31 (pagina 2);
        // page = pagina mostrada (1 | 2); len = longitud del LOOPER (indice en lenLabels); wet 0..1
        const mk2::app::BeatFxStatus& b = s.beatFx;
        j += ",\"beatfx\":{\"active\":" + std::to_string(b.active);
        j += ",\"pending\":" + std::to_string(b.pending);
        // M7.2: activeList / pendingList = ids en el orden de la cadena; multi; ctl 0..1 (posicion del strip) y ctlTouching
        j += ",\"activeList\":[";
        for (size_t i = 0; i < b.activeList.size(); ++i) j += (i ? "," : "") + std::to_string(b.activeList[i]);
        j += "],\"pendingList\":[";
        for (size_t i = 0; i < b.pendingList.size(); ++i) j += (i ? "," : "") + std::to_string(b.pendingList[i]);
        j += std::string("],\"multi\":") + jsonBool(b.multi);
        j += ",\"ctl\":" + jsonNum(b.ctl);
        j += std::string(",\"ctlTouching\":") + jsonBool(b.ctlTouching);
        j += ",\"held\":[";
        for (size_t i = 0; i < b.held.size(); ++i) j += (i ? "," : "") + std::to_string(b.held[i]);
        j += "]";
        j += ",\"quant\":" + std::to_string(b.quant);
        j += std::string(",\"latch\":") + jsonBool(b.latch);
        j += ",\"wet\":" + jsonNum(b.wet);
        j += ",\"pads\":[";
        for (int i = 0; i < 16; ++i) {
            const mk2::BeatFxId id = mk2::beatFxForPad(i);
            j += std::string(i ? "," : "") + "{\"id\":" + jsonStr(mk2::beatFxId(id)) +
                 ",\"name\":" + jsonStr(mk2::beatFxName(id)) + ",\"fam\":" + std::to_string(mk2::app::beatFxFamily(i)) + "}";
        }
        j += "],\"pads2\":[";  // pagina 2: OFF, LOOPER y 14 vacios ("none", "-")
        for (int i = 0; i < 16; ++i) {
            const mk2::BeatFxId id = mk2::beatFxForPad2(i);
            if (i) j += ",";
            if (mk2::beatFxPad2Used(i))
                j += "{\"id\":" + jsonStr(mk2::beatFxId(id)) + ",\"name\":" + jsonStr(mk2::beatFxName(id)) +
                     ",\"fam\":" + std::to_string(mk2::app::beatFxFamily2(i)) + "}";
            else
                j += "{\"id\":\"none\",\"name\":\"-\",\"fam\":0}";
        }
        j += "],\"page\":" + std::to_string(b.page);
        j += ",\"len\":" + std::to_string(b.len);
        j += ",\"lenLabels\":[";
        for (int i = 0; i < mk2::kLooperLenCount; ++i) j += std::string(i ? "," : "") + jsonStr(mk2::beatFxLenName(i));
        j += "],\"ctlLabel\":" + jsonStr(b.ctlLabel) + "}";
    }
    {
        // Maquina de muestreo GLOBAL (pagina "machine"; los campos editables van por page.fields).
        const mk2::app::MachineStatus& m = s.machine;
        j += ",\"machine\":{\"preset\":" + jsonStr(m.preset);
        j += ",\"name\":" + jsonStr(m.name);
        j += ",\"rate\":" + std::to_string(std::lround(m.rate));
        j += ",\"bits\":" + std::to_string(m.bits);
        j += ",\"interp\":" + jsonStr(m.interp);
        j += std::string(",\"aa\":") + jsonBool(m.aa);
        j += ",\"outlp\":" + std::to_string(std::lround(m.outlp));
        j += ",\"drive\":" + std::to_string(std::lround(m.drive));
        j += ",\"res\":" + std::to_string(m.res);
        j += std::string(",\"dither\":") + jsonBool(m.dither) + "}";
    }

    {
        // Varias secuencias, song, STEP y exportar (M5-A)
        const mk2::app::SeqStatus& q = s.seq;
        j += ",\"seq\":{\"current\":" + std::to_string(q.current);
        j += ",\"next\":" + std::to_string(q.next);
        j += ",\"used\":[";
        for (size_t i = 0; i < q.used.size(); ++i) j += std::string(i ? "," : "") + jsonBool(q.used[i]);
        j += "],\"lengths\":[";
        for (size_t i = 0; i < q.lengths.size(); ++i) j += (i ? "," : "") + std::to_string(q.lengths[i]);
        j += "],\"names\":[";
        for (size_t i = 0; i < q.names.size(); ++i) j += (i ? "," : "") + jsonStr(q.names[i]);
        j += "],\"ppq\":" + std::to_string(q.ppq);
        j += ",\"loopTicks\":" + std::to_string(q.loopTicks);
        j += ",\"tick\":" + std::to_string(q.tick);
        j += ",\"revision\":" + std::to_string(q.revision);
        j += std::string(",\"songMode\":") + jsonBool(q.songMode);
        j += std::string(",\"songLoop\":") + jsonBool(q.songLoop);
        j += ",\"song\":[";
        for (size_t i = 0; i < q.song.size(); ++i)
            j += std::string(i ? "," : "") + "{\"seq\":" + std::to_string(q.song[i].seq) +
                 ",\"reps\":" + std::to_string(q.song[i].reps) + "}";
        j += "],\"songPos\":" + std::to_string(q.songPos);
        j += ",\"songRep\":" + std::to_string(q.songRep);
        j += ",\"songStep\":" + std::to_string(q.songStep);
        j += ",\"songCursor\":" + std::to_string(q.songStep);  // M7.2: el cursor de SONG (MK2 y tablet comparten)
        j += ",\"stepPad\":" + std::to_string(q.stepPad);
        j += ",\"stepBar\":" + std::to_string(q.stepBar);
        j += ",\"stepGrid\":" + std::to_string(q.stepGrid);
        j += std::string(",\"exporting\":") + jsonBool(q.exporting);
        j += ",\"exportProgress\":" + jsonNum(q.exportProgress);
        j += ",\"exportPath\":" + jsonStr(q.exportPath) + "}";
    }

    {
        // Edicion de samples (pagina "sample"): sobre el pad seleccionado. Sin sample solo van slot y frames = 0.
        const mk2::app::SampleEditStatus& e = s.sampleEdit;
        j += ",\"sampleEdit\":{\"slot\":" + std::to_string(e.slot);
        if (e.frames <= 0) {
            j += ",\"frames\":0}";
        } else {
            j += ",\"name\":" + jsonStr(e.name);
            j += ",\"frames\":" + std::to_string(e.frames);
            j += ",\"rate\":" + std::to_string(e.rate);
            j += ",\"channels\":" + std::to_string(e.channels);
            j += ",\"start\":" + std::to_string(e.start);
            j += ",\"end\":" + std::to_string(e.end);
            j += ",\"slices\":[";
            for (size_t i = 0; i < e.slices.size(); ++i) j += (i ? "," : "") + std::to_string(e.slices[i]);
            j += "],\"sel\":" + std::to_string(e.sel);
            j += ",\"cursor\":" + std::to_string(e.cursor);
            j += ",\"chop\":" + jsonStr(e.chop);
            j += ",\"count\":" + std::to_string(e.count);
            j += ",\"sens\":" + std::to_string(e.sens);
            j += ",\"bars\":" + std::to_string(e.bars);
            j += ",\"bpm\":" + jsonNum(e.bpm);
            j += ",\"zoom\":" + std::to_string(e.zoom);
            j += ",\"dest\":" + std::to_string(e.dest);
            j += ",\"amode\":" + jsonStr(e.amode);
            j += std::string(",\"busy\":") + jsonBool(e.busy);
            j += std::string(",\"cropUndo\":") + jsonBool(e.cropUndo);
            j += std::string(",\"applyUndo\":") + jsonBool(e.applyUndo);
            j += std::string(",\"snap\":") + jsonBool(e.snap);
            j += std::string(",\"thru\":") + jsonBool(e.thru);
            j += std::string(",\"choke\":") + jsonBool(e.choke);
            j += ",\"stretch\":" + jsonStr(e.stretch);
            j += ",\"stretchBars\":" + jsonNum(e.stretchBars);
            j += ",\"stretchState\":" + jsonStr(e.stretchState);
            j += ",\"stretchRatio\":" + jsonNum(e.stretchRatio);
            j += ",\"slicePad\":[";
            for (size_t i = 0; i < e.slicePad.size(); ++i) j += (i ? "," : "") + std::to_string(e.slicePad[i]);
            j += "],\"liveCount\":" + std::to_string(e.liveCount);
            j += std::string(",\"livePlaying\":") + jsonBool(e.livePlaying);
            j += ",\"playhead\":" + std::to_string(e.playhead);
            j += std::string(",\"liveUndo\":") + jsonBool(e.liveUndo);
            // TRIM: el pad es un corte; vecinos = otros pads con el mismo Sample (slot absoluto y frame de inicio)
            j += std::string(",\"trim\":") + jsonBool(e.trim);
            j += std::string(",\"trimAvail\":") + jsonBool(e.trimAvail);
            j += std::string(",\"link\":") + jsonBool(e.link);
            j += ",\"neighbors\":[";
            for (size_t i = 0; i < e.neighbors.size(); ++i)
                j += std::string(i ? "," : "") + "{\"pad\":" + std::to_string(e.neighbors[i].slot) +
                     ",\"frame\":" + std::to_string(e.neighbors[i].frame) + "}";
            j += "]}";
        }
    }

    {
        // REC IN (pagina "recin"; los campos editables van por page.fields)
        const mk2::app::RecInStatus& r = s.recIn;
        j += ",\"recIn\":{\"state\":" + jsonStr(r.state);
        j += ",\"src\":" + jsonStr(r.src);
        j += ",\"devices\":[";
        for (size_t i = 0; i < r.devices.size(); ++i) {
            const mk2::app::InputDevice& d = r.devices[i];
            if (i) j += ",";
            j += "{\"id\":" + std::to_string(d.id) + ",\"name\":" + jsonStr(d.name) + ",\"type\":" + jsonStr(d.type) + "}";
        }
        j += "],\"dev\":" + std::to_string(r.dev);
        j += ",\"gain\":" + std::to_string(r.gain);
        j += ",\"ch\":" + jsonStr(r.ch);
        j += ",\"mode\":" + jsonStr(r.mode);
        j += ",\"thresh\":" + std::to_string(r.thresh);
        j += ",\"len\":" + jsonStr(r.len);
        j += std::string(",\"cin\":") + jsonBool(r.cin);
        j += std::string(",\"mon\":") + jsonBool(r.mon);
        j += ",\"monvol\":" + std::to_string(r.monvol);
        j += ",\"dest\":" + std::to_string(r.dest);
        j += std::string(",\"trim\":") + jsonBool(r.trim);
        j += std::string(",\"norm\":") + jsonBool(r.norm);
        j += ",\"peakL\":" + jsonNum(r.peakL);
        j += ",\"peakR\":" + jsonNum(r.peakR);
        j += ",\"seconds\":" + jsonNum(r.seconds);
        j += ",\"maxSeconds\":" + jsonNum(r.maxSeconds);
        j += std::string(",\"permission\":") + jsonBool(r.permission);
        j += ",\"error\":" + jsonStr(r.error);
        j += ",\"note\":" + jsonStr(r.note);
        j += ",\"lastSlot\":" + std::to_string(r.lastSlot);
        j += std::string(",\"undoAvailable\":") + jsonBool(r.undoAvailable) + "}";
    }

    {
        const mk2::app::BrowseStatus& b = s.browse;
        j += std::string(",\"browse\":{\"available\":") + jsonBool(b.available);
        j += ",\"root\":" + std::to_string(b.root);
        j += ",\"rootName\":" + jsonStr(b.rootName);
        j += ",\"roots\":[";
        for (size_t i = 0; i < b.roots.size(); ++i) j += (i ? "," : "") + jsonStr(b.roots[i]);
        j += "],\"path\":[";
        for (size_t i = 0; i < b.path.size(); ++i) j += (i ? "," : "") + jsonStr(b.path[i]);
        j += "],\"entries\":[";
        for (size_t i = 0; i < b.entries.size(); ++i) {
            const mk2::app::BrowseEntryView& e = b.entries[i];
            if (i) j += ",";
            j += "{\"name\":" + jsonStr(e.name) + std::string(",\"isDir\":") + jsonBool(e.isDir) +
                 std::string(",\"isProject\":") + jsonBool(e.isProject) + ",\"size\":" + std::to_string(e.size) + "}";
        }
        j += "],\"offset\":" + std::to_string(b.offset);
        j += ",\"sel\":" + std::to_string(b.sel);
        j += ",\"total\":" + std::to_string(b.total);
        j += ",\"filter\":" + jsonStr(b.filter);
        j += std::string(",\"busy\":") + jsonBool(b.busy);
        j += std::string(",\"preview\":") + jsonBool(b.preview);
        j += ",\"error\":" + jsonStr(b.error) + "}";
        j += ",\"project\":{\"name\":" + jsonStr(s.project.name) + std::string(",\"dirty\":") +
             jsonBool(s.project.dirty) + "}";
    }


    {
        // Mezclador y FX (M6.1, contrato §3): los 16 canales del banco visible, el programa de ese banco, los 4 AUX, el
        // master y el destino con foco de la pagina FX con TODOS los slots de su cadena. Los textos de los parametros y
        // las etiquetas de los pasos salen del nucleo (fxParamName / fxParamText / fxParamSteps).
        const mk2::app::MixerStatus& x = s.mixer;
        auto typeList = [](const mk2::FxType* t, int n) {
            std::string o = "[";
            for (int i = 0; i < n; ++i) o += (i ? "," : "") + jsonStr(mk2::fxTypeId(t[i]));
            return o + "]";
        };
        j += std::string(",\"mixer\":{\"anySolo\":") + jsonBool(x.anySolo);
        j += ",\"fxUsed\":" + std::to_string(x.fxUsed) + ",\"fxMax\":" + std::to_string(x.fxMax);
        j += ",\"ch\":[";
        for (size_t i = 0; i < x.ch.size(); ++i) {
            const mk2::app::MixerChStatus& c = x.ch[i];
            j += std::string(i ? "," : "") + "{\"vol\":" + jsonNum(c.vol) + ",\"pan\":" + jsonNum(c.pan) + ",\"s\":[";
            for (int a = 0; a < mk2::kAux; ++a) j += (a ? "," : "") + jsonNum(c.send[a]);
            // EQ parametrico: {on, b:[{on, t = indice de EqType, f Hz, g dB, q} x4]}
            j += std::string("],\"eq\":{\"on\":") + jsonBool(c.eq.on) + ",\"b\":[";
            for (int b = 0; b < mk2::kEqBands; ++b) {
                const mk2::EqBand& e = c.eq.band[b];
                j += std::string(b ? "," : "") + "{\"on\":" + jsonBool(e.on) + ",\"t\":" + std::to_string(static_cast<int>(e.type)) +
                     ",\"f\":" + jsonNum(e.freq) + ",\"g\":" + jsonNum(e.gainDb) + ",\"q\":" + jsonNum(e.q) + "}";
            }
            j += std::string("]},\"solo\":") + jsonBool(c.solo) + ",\"ins\":" + typeList(c.ins, 2) + "}";
        }
        j += "],\"pgm\":{\"bank\":" + std::to_string(x.pgmBank) + ",\"vol\":" + jsonNum(x.pgmVol) +
             ",\"ins\":" + typeList(x.pgmIns, 2) + "},\"aux\":[";
        for (size_t a = 0; a < x.aux.size(); ++a)
            j += std::string(a ? "," : "") + "{\"ret\":" + jsonNum(x.aux[a].ret) + ",\"chain\":" + typeList(x.aux[a].chain, 3) + "}";
        j += "],\"master\":{\"vol\":" + jsonNum(x.masterVol) + ",\"chain\":" + typeList(x.masterChain, 4) + "}";
        j += ",\"sel\":{\"chain\":" + std::to_string(x.selChain) + ",\"slot\":" + std::to_string(x.selSlot) +
             ",\"label\":" + jsonStr(x.selLabel) + ",\"vol\":" + jsonNum(x.selVol) + ",\"slots\":[";
        for (size_t u = 0; u < x.selSlots.size(); ++u) {
            const mk2::FxParams& f = x.selSlots[u];
            const mk2::FxType t = f.type;
            j += std::string(u ? "," : "") + "{\"type\":" + jsonStr(mk2::fxTypeId(t)) + ",\"name\":" + jsonStr(mk2::fxTypeName(t)) +
                 ",\"p\":[";
            // M8: `count` entradas (fxParamCount; OFF = 0, LIMIT = 3, COMP = 6, GEQ10 = 11, GEQ31 = 32)
            const int cnt = mk2::fxParamCount(t);
            for (int i = 0; i < cnt; ++i) j += (i ? "," : "") + jsonNum(f.p[i]);
            j += "],\"pn\":[";
            for (int i = 0; i < cnt; ++i) j += (i ? "," : "") + jsonStr(mk2::fxParamName(t, i));
            j += "],\"pv\":[";
            for (int i = 0; i < cnt; ++i) j += (i ? "," : "") + jsonStr(mk2::fxParamText(t, i, f.p[i], s.bpm));
            j += "],\"steps\":[";
            for (int i = 0; i < cnt; ++i) j += (i ? "," : "") + std::to_string(mk2::fxParamSteps(t, i));
            j += "],\"pl\":[";
            for (int i = 0; i < cnt; ++i) {
                j += i ? ",[" : "[";
                const int n = mk2::fxParamSteps(t, i);
                for (int k = 0; k < n; ++k)  // etiqueta de cada paso (el valor normalizado del paso k es k / (n - 1))
                    j += (k ? "," : "") +
                         jsonStr(mk2::fxParamText(t, i, n > 1 ? static_cast<float>(k) / static_cast<float>(n - 1) : 0.0f, s.bpm));
                j += "]";
            }
            // `map`: posicion de presentacion -> indice almacenado (COMP: THR RATIO ATK REL | GAIN KNEE); p/pn/pv/steps/pl siguen
            // en orden almacenado y fxSetParam recibe siempre el indice almacenado.
            j += "],\"map\":[";
            for (int i = 0; i < cnt; ++i) j += (i ? "," : "") + std::to_string(mk2::fxParamAt(t, i));
            j += "],\"count\":" + std::to_string(cnt);
            j += ",\"page\":" + std::to_string(u < x.selPage.size() ? x.selPage[u] : 1);
            j += ",\"pages\":" + std::to_string(std::max(1, mk2::fxPageCount(t)));
            j += ",\"gr\":" + jsonNum(u < x.selGr.size() ? std::max(0.0f, x.selGr[u]) : 0.0f);
            if (const int nb = mk2::fxGeqBands(t); nb > 0) {  // GEQ: frecuencias, banda seleccionada y curva compuesta (64 puntos, 20 Hz..20 kHz log)
                float fr[64], db[64];
                for (int k = 0; k < 64; ++k) fr[k] = 20.0f * std::pow(1000.0f, static_cast<float>(k) / 63.0f);
                mk2::fxGeqResponse(t, f.p, fr, db, 64, s.sampleRate > 0 ? s.sampleRate : 48000);
                j += ",\"geq\":{\"freqs\":[";
                for (int b = 0; b < nb; ++b) j += (b ? "," : "") + jsonNum(mk2::fxGeqBandHz(t, b));
                j += "],\"band\":" + std::to_string(std::min(std::max(x.geqBand, 0), nb - 1)) + ",\"curve\":[";
                for (int k = 0; k < 64; ++k) j += (k ? "," : "") + jsonNum(db[k]);
                j += "]}";
            }
            j += ",\"mix\":" + jsonNum(f.mix) + "}";
        }
        j += "]}}";
    }

    j += ",\"audio\":{";
    j += std::string("\"running\":") + jsonBool(a.running());
    j += ",\"sampleRate\":" + std::to_string(a.sampleRate());
    j += ",\"framesPerBurst\":" + std::to_string(a.framesPerBurst());
    j += ",\"bufferSizeFrames\":" + std::to_string(a.bufferSizeFrames());
    j += ",\"callbackFrames\":" + std::to_string(a.bufferFrames());
    const double outLat = a.outputLatencyMs();
    g.gb->setPreviewLatencyMs(outLat);  // refresco periodico (hilo de control, sin tocar el audio) para LIVE CHOP
    j += ",\"latencyMs\":" + jsonNum(outLat);
    j += ",\"underruns\":" + std::to_string(a.underruns());
    j += ",\"sharing\":" + jsonStr(a.isExclusive() ? "EXCLUSIVE" : "SHARED");
    j += ",\"lastError\":" + jsonStr(a.lastError());
    j += ",\"deviceName\":" + jsonStr(a.deviceName());
    j += "}";

    j += ",\"midi\":{";
    j += std::string("\"connected\":") + jsonBool(g.midiAttached);
    j += ",\"name\":" + jsonStr(g.midiName);
    j += ",\"midiError\":" + jsonStr(midiErrorLocked());
    j += ",\"lastError\":" + jsonStr(g.midi ? g.midi->lastError() : std::string());
    j += "}}";
    return toJava(env, j);
}

}  // extern "C"
