// JniMediaLibrary: mk2::app::MediaLibrary sobre dev.mk2.groovebox.library.LibraryBridge (Kotlin).
//
// Hilos: Groovebox llama a la biblioteca desde su hilo trabajador (un std::thread nativo, sin JNIEnv) y
// roots() desde el hilo que llama a setMediaLibrary (un hilo Java). Por eso:
//   * JNI_OnLoad (que corre en un hilo con el classloader de la app) guarda el JavaVM, busca la clase
//     LibraryBridge, la fija con NewGlobalRef y cachea los jmethodID: un hilo nativo recien adjuntado solo
//     ve el classloader del sistema y FindClass fallaria alli.
//   * Cada llamada obtiene el JNIEnv del hilo: si ya esta adjunto (hilo Java) lo usa tal cual; si no,
//     AttachCurrentThread y se deja una clave pthread cuyo destructor hace DetachCurrentThread al terminar
//     el hilo.
//   * Cada llamada va en un PushLocalFrame/PopLocalFrame, y los bucles sobre arrays liberan cada referencia
//     local; las excepciones Java se limpian (ExceptionCheck + ExceptionClear) y pasan a ser un error.
// Nunca se llama desde el hilo de audio (el nucleo lo garantiza).
#include "jni_library.hpp"

#include <android/log.h>
#include <jni.h>
#include <pthread.h>

#include <cstdlib>
#include <new>
#include <utility>
#include <vector>

#include "jni_text.hpp"

namespace {

using mk2::app::LibEntry;
using mk2::app::LibRoot;

constexpr const char* kTag = "MK2";
constexpr const char* kBridgeClass = "dev/mk2/groovebox/library/LibraryBridge";
constexpr char kSep = '\x1F';

JavaVM* gVm = nullptr;
jclass gBridge = nullptr;  // referencia global
jmethodID gRoots = nullptr;
jmethodID gList = nullptr;
jmethodID gParent = nullptr;
jmethodID gRead = nullptr;
jmethodID gDecode = nullptr;
jmethodID gLastError = nullptr;
pthread_key_t gDetachKey;
bool gDetachKeyOk = false;

void logW(const char* m) { __android_log_print(ANDROID_LOG_WARN, kTag, "%s", m); }

void detachAtThreadExit(void*) {
    if (gVm) gVm->DetachCurrentThread();
}

// JNIEnv del hilo actual; adjunta el hilo si es nativo. nullptr si no se pudo.
JNIEnv* currentEnv() {
    if (!gVm) return nullptr;
    JNIEnv* env = nullptr;
    const jint r = gVm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
    if (r == JNI_OK) return env;
    if (r != JNI_EDETACHED) return nullptr;
    JavaVMAttachArgs args;
    args.version = JNI_VERSION_1_6;
    args.name = const_cast<char*>("mk2-library");
    args.group = nullptr;
    if (gVm->AttachCurrentThread(&env, &args) != JNI_OK) return nullptr;
    if (gDetachKeyOk) pthread_setspecific(gDetachKey, env);  // valor no nulo -> se llama al destructor
    return env;
}

// Entorno + marco de referencias locales de una llamada.
class Scope {
public:
    Scope() : env_(currentEnv()) {
        if (env_ && gBridge) framed_ = env_->PushLocalFrame(32) == 0;
    }
    ~Scope() {
        if (framed_) env_->PopLocalFrame(nullptr);
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
    bool ok() const { return framed_; }
    JNIEnv* env() const { return env_; }

    // true si habia una excepcion Java pendiente (se describe en logcat y se limpia).
    bool takeException() const {
        if (!env_->ExceptionCheck()) return false;
        env_->ExceptionDescribe();
        env_->ExceptionClear();
        return true;
    }

    // Mensaje que dejo LibraryBridge.lastError() (o `fallback` si no hay).
    std::string bridgeError(const char* fallback) const {
        auto s = static_cast<jstring>(env_->CallStaticObjectMethod(gBridge, gLastError));
        if (takeException() || !s) return fallback;
        std::string e = mk2jni::fromJava(env_, s);
        env_->DeleteLocalRef(s);
        return e.empty() ? std::string(fallback) : e;
    }

    // Convierte un String[] de Java a vector; libera cada referencia local. false si hubo excepcion.
    bool strings(jobjectArray arr, std::vector<std::string>& out) const {
        const jsize n = env_->GetArrayLength(arr);
        out.reserve(static_cast<size_t>(n));
        for (jsize i = 0; i < n; ++i) {
            auto s = static_cast<jstring>(env_->GetObjectArrayElement(arr, i));
            if (takeException()) return false;
            if (!s) continue;
            out.push_back(mk2jni::fromJava(env_, s));
            env_->DeleteLocalRef(s);
        }
        return true;
    }

    // jstring de Java para un id; nullptr si fallo.
    jstring str(const std::string& s) const { return mk2jni::toJava(env_, s); }

    // byte[] -> vector.
    bool bytes(jbyteArray arr, std::vector<uint8_t>& out) const {
        const jsize n = env_->GetArrayLength(arr);
        out.resize(static_cast<size_t>(n));
        if (n > 0) env_->GetByteArrayRegion(arr, 0, n, reinterpret_cast<jbyte*>(out.data()));
        return !takeException();
    }

private:
    JNIEnv* env_;
    bool framed_ = false;
};

std::vector<std::string> split(const std::string& s) {
    std::vector<std::string> p;
    size_t a = 0;
    for (;;) {
        const size_t b = s.find(kSep, a);
        if (b == std::string::npos) {
            p.push_back(s.substr(a));
            return p;
        }
        p.push_back(s.substr(a, b - a));
        a = b + 1;
    }
}

class JniMediaLibrary final : public mk2::app::MediaLibrary {
public:
    explicit JniMediaLibrary(std::string projectsDir) : projectsDir_(std::move(projectsDir)) {}

    std::vector<LibRoot> roots() override {
        std::vector<LibRoot> out;
        Scope sc;
        if (!sc.ok()) {
            logW("JniMediaLibrary.roots: sin JNI");
            return out;
        }
        JNIEnv* env = sc.env();
        auto arr = static_cast<jobjectArray>(env->CallStaticObjectMethod(gBridge, gRoots));
        if (sc.takeException() || !arr) return out;
        std::vector<std::string> items;
        if (!sc.strings(arr, items)) return out;
        for (const std::string& it : items) {
            const std::vector<std::string> p = split(it);
            if (p.size() < 2 || p[0].empty()) continue;
            out.push_back({p[0], p[1]});
        }
        return out;
    }

    bool list(const std::string& dirId, std::vector<LibEntry>& out, std::string& err) override {
        out.clear();
        Scope sc;
        if (!sc.ok()) return fail(err, "BIBLIOTECA NO DISPONIBLE");
        JNIEnv* env = sc.env();
        jstring id = sc.str(dirId);
        if (!id) {
            sc.takeException();
            return fail(err, "NOMBRE NO VALIDO");
        }
        auto arr = static_cast<jobjectArray>(env->CallStaticObjectMethod(gBridge, gList, id));
        if (sc.takeException()) return fail(err, "ERROR AL LISTAR");
        if (!arr) return fail(err, sc.bridgeError("ERROR AL LISTAR"));
        std::vector<std::string> items;
        if (!sc.strings(arr, items)) return fail(err, "ERROR AL LISTAR");
        out.reserve(items.size());
        for (const std::string& it : items) {
            const std::vector<std::string> p = split(it);
            if (p.size() < 4 || p[0].empty()) continue;
            LibEntry e;
            e.id = p[0];
            e.name = p[1];
            e.isDir = p[2] == "1";
            e.size = std::strtoull(p[3].c_str(), nullptr, 10);
            out.push_back(std::move(e));
        }
        return true;
    }

    std::string parent(const std::string& dirId) override {
        Scope sc;
        if (!sc.ok()) return {};
        JNIEnv* env = sc.env();
        jstring id = sc.str(dirId);
        if (!id) {
            sc.takeException();
            return {};
        }
        auto s = static_cast<jstring>(env->CallStaticObjectMethod(gBridge, gParent, id));
        if (sc.takeException() || !s) return {};
        return mk2jni::fromJava(env, s);
    }

    bool read(const std::string& fileId, std::vector<uint8_t>& out, std::string& err) override {
        return bytesCall(gRead, fileId, out, err, "ERROR DE LECTURA");
    }

    bool decodeToWav(const std::string& fileId, std::vector<uint8_t>& wavOut, std::string& err) override {
        return bytesCall(gDecode, fileId, wavOut, err, "FORMATO NO SOPORTADO");
    }

    std::string projectsDir() override { return projectsDir_; }

private:
    static bool fail(std::string& err, std::string msg) {
        err = std::move(msg);
        return false;
    }

    bool bytesCall(jmethodID m, const std::string& fileId, std::vector<uint8_t>& out, std::string& err,
                   const char* fallback) {
        out.clear();
        Scope sc;
        if (!sc.ok()) return fail(err, "BIBLIOTECA NO DISPONIBLE");
        JNIEnv* env = sc.env();
        jstring id = sc.str(fileId);
        if (!id) {
            sc.takeException();
            return fail(err, "NOMBRE NO VALIDO");
        }
        auto arr = static_cast<jbyteArray>(env->CallStaticObjectMethod(gBridge, m, id));
        if (sc.takeException()) return fail(err, fallback);
        if (!arr) return fail(err, sc.bridgeError(fallback));
        try {
            if (!sc.bytes(arr, out)) return fail(err, fallback);
        } catch (const std::bad_alloc&) {
            out.clear();
            out.shrink_to_fit();
            return fail(err, "SIN MEMORIA");
        }
        return true;
    }

    std::string projectsDir_;
};

}  // namespace

std::shared_ptr<mk2::app::MediaLibrary> makeJniMediaLibrary(const std::string& projectsDir) {
    return std::make_shared<JniMediaLibrary>(projectsDir);
}

extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
    gVm = vm;
    JNIEnv* env = nullptr;
    if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK || !env) return JNI_ERR;
    gDetachKeyOk = pthread_key_create(&gDetachKey, detachAtThreadExit) == 0;

    jclass local = env->FindClass(kBridgeClass);
    if (!local) {
        env->ExceptionClear();
        logW("JNI_OnLoad: no se encontro LibraryBridge; la biblioteca no estara disponible");
        return JNI_VERSION_1_6;
    }
    gBridge = static_cast<jclass>(env->NewGlobalRef(local));
    env->DeleteLocalRef(local);
    gRoots = env->GetStaticMethodID(gBridge, "roots", "()[Ljava/lang/String;");
    gList = env->GetStaticMethodID(gBridge, "list", "(Ljava/lang/String;)[Ljava/lang/String;");
    gParent = env->GetStaticMethodID(gBridge, "parent", "(Ljava/lang/String;)Ljava/lang/String;");
    gRead = env->GetStaticMethodID(gBridge, "read", "(Ljava/lang/String;)[B");
    gDecode = env->GetStaticMethodID(gBridge, "decodeToWav", "(Ljava/lang/String;)[B");
    gLastError = env->GetStaticMethodID(gBridge, "lastError", "()Ljava/lang/String;");
    if (!gRoots || !gList || !gParent || !gRead || !gDecode || !gLastError) {
        env->ExceptionClear();
        logW("JNI_OnLoad: faltan metodos de LibraryBridge");
        env->DeleteGlobalRef(gBridge);
        gBridge = nullptr;
    }
    return JNI_VERSION_1_6;
}
