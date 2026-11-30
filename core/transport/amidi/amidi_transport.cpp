#include "amidi_transport.hpp"

#include <amidi/AMidi.h>
#include <android/log.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>

#include "midi_split.hpp"

namespace mk2 {

namespace {

constexpr const char* kTag = "mk2_amidi";

// Límite de datos por paquete del framework de Android: MIDI_PACKET_SIZE (1024) menos la
// cabecera del paquete (opcode + timestamp = 9 bytes) = 1015.
constexpr std::size_t kMaxChunk = 1015;
constexpr std::size_t kRecvBufSize = 1024;
// Si el puerto de entrada no acepta bytes (buffer lleno), reintenta hasta este plazo (por mensaje);
// si se agota o un envío falla, el transporte pasa a "muerto" y los envíos siguientes fallan al instante.
constexpr int kSendStallTimeoutMs = 100;

std::string statusText(long s) { return "estado " + std::to_string(s); }

}  // namespace

struct AMidiTransport::Impl {
    AMidiDevice* device = nullptr;
    AMidiOutputPort* outPort = nullptr;  // dispositivo -> app (recepción)
    AMidiInputPort* inPort = nullptr;    // app -> dispositivo (envío)

    std::thread rx;
    std::atomic<bool> stopRx{false};
    std::atomic<bool> rxFailed{false};
    std::atomic<bool> dead{false};  // servidor MIDI caído / dispositivo ausente: sin más envíos

    std::mutex recvMutex;  // se mantiene durante la llamada al receptor
    Receiver receiver;

    std::mutex outMutex;  // serializa envíos y protege inPort
    std::atomic<int> chunkDelayMs{0};

    mutable std::mutex errMutex;
    std::string error;

    void setError(std::string e) {
        __android_log_print(ANDROID_LOG_WARN, kTag, "%s", e.c_str());
        std::lock_guard<std::mutex> lk(errMutex);
        error = std::move(e);
    }

    void markDead(const std::string& why) {
        if (!dead.exchange(true)) setError("transporte MIDI muerto: " + why);
    }

    void deliver(const std::uint8_t* d, std::size_t n) {
        std::lock_guard<std::mutex> lk(recvMutex);
        if (receiver) receiver(d, n);
    }

    void rxLoop() {
        MidiSplitState st;
        std::uint8_t buf[kRecvBufSize];
        while (!stopRx.load(std::memory_order_acquire)) {
            int32_t opcode = 0;
            size_t got = 0;
            int64_t ts = 0;
            const ssize_t r = AMidiOutputPort_receive(outPort, &opcode, buf, sizeof(buf), &got, &ts);
            if (r < 0) {
                setError("AMidiOutputPort_receive falló (" + statusText(static_cast<long>(r)) +
                         "): ¿dispositivo desconectado?");
                rxFailed = true;
                dead = true;
                return;
            }
            if (r == 0) {  // nada pendiente
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            if (opcode == AMIDI_OPCODE_FLUSH) continue;
            if (opcode != AMIDI_OPCODE_DATA || got == 0) continue;
            splitMidiStream(st, buf, got, [this](const std::uint8_t* m, std::size_t n) { deliver(m, n); });
        }
    }

    // Envía todo 'd' en trozos <= kMaxChunk. Requiere outMutex tomado.
    bool sendAll(const std::uint8_t* d, std::size_t n) {
        if (dead.load()) return false;
        std::size_t off = 0;
        auto stallStart = std::chrono::steady_clock::now();
        bool stalled = false;
        while (off < n) {
            const std::size_t len = std::min(kMaxChunk, n - off);
            const ssize_t sent = AMidiInputPort_send(inPort, d + off, len);
            if (sent < 0) {
                markDead("AMidiInputPort_send falló (" + statusText(static_cast<long>(sent)) + ")");
                return false;
            }
            if (sent == 0) {  // sin espacio: espera y reintenta con plazo
                if (!stalled) {
                    stalled = true;
                    stallStart = std::chrono::steady_clock::now();
                } else if (std::chrono::steady_clock::now() - stallStart >
                           std::chrono::milliseconds(kSendStallTimeoutMs)) {
                    markDead("tiempo agotado enviando MIDI (el puerto no acepta datos)");
                    return false;
                }
                if (dead.load()) return false;  // markDead() desde otro hilo
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            stalled = false;
            off += static_cast<std::size_t>(sent);  // envío parcial: continúa desde donde quedó
            const int delay = chunkDelayMs.load(std::memory_order_relaxed);
            if (delay > 0 && off < n) std::this_thread::sleep_for(std::chrono::milliseconds(delay));
        }
        return true;
    }
};

AMidiTransport::AMidiTransport() : impl_(std::make_unique<Impl>()) {}

AMidiTransport::~AMidiTransport() { close(); }

bool AMidiTransport::openFromJava(JNIEnv* env, jobject midiDevice, int devOutPortIndex, int devInPortIndex) {
    close();
    Impl& s = *impl_;
    s.dead = false;
    if (!env || !midiDevice) {
        s.setError("openFromJava: JNIEnv o MidiDevice nulo");
        return false;
    }
    media_status_t st = AMidiDevice_fromJava(env, midiDevice, &s.device);
    if (st != AMEDIA_OK) {
        s.device = nullptr;
        s.setError("AMidiDevice_fromJava falló (" + statusText(st) + ")");
        return false;
    }
    st = AMidiOutputPort_open(s.device, devOutPortIndex, &s.outPort);
    if (st != AMEDIA_OK) {
        s.outPort = nullptr;
        s.setError("no se pudo abrir el puerto de salida " + std::to_string(devOutPortIndex) + " (" +
                   statusText(st) + "): ¿ocupado o inexistente?");
        close();
        return false;
    }
    st = AMidiInputPort_open(s.device, devInPortIndex, &s.inPort);
    if (st != AMEDIA_OK) {
        s.inPort = nullptr;
        s.setError("no se pudo abrir el puerto de entrada " + std::to_string(devInPortIndex) + " (" +
                   statusText(st) + "): ¿ocupado o inexistente?");
        close();
        return false;
    }
    s.stopRx = false;
    s.rxFailed = false;
    s.rx = std::thread([&s] { s.rxLoop(); });
    {
        std::lock_guard<std::mutex> lk(s.errMutex);
        s.error.clear();
    }
    return true;
}

bool AMidiTransport::open(std::string_view) {
    impl_->setError(
        "AMidi no puede enumerar dispositivos desde C++: obtén el MidiDevice con "
        "MidiManager.openDevice() en Java y llama a openFromJava()");
    return false;
}

void AMidiTransport::close() {
    Impl& s = *impl_;
    // Orden seguro: 1) parar el hilo de recepción (usa outPort), 2) cerrar el puerto de
    // entrada bajo outMutex (sin envíos en curso), 3) cerrar el de salida, 4) liberar el dispositivo.
    s.stopRx = true;
    if (s.rx.joinable()) s.rx.join();
    {
        std::lock_guard<std::mutex> lk(s.outMutex);
        if (s.inPort) {
            AMidiInputPort_close(s.inPort);
            s.inPort = nullptr;
        }
    }
    if (s.outPort) {
        AMidiOutputPort_close(s.outPort);
        s.outPort = nullptr;
    }
    if (s.device) {
        AMidiDevice_release(s.device);
        s.device = nullptr;
    }
}

bool AMidiTransport::isOpen() const {
    const Impl& s = *impl_;
    return s.device && s.outPort && s.inPort && !s.rxFailed.load() && !s.dead.load();
}

bool AMidiTransport::sendShort(std::uint8_t status, std::uint8_t d1, std::uint8_t d2) {
    Impl& s = *impl_;
    std::lock_guard<std::mutex> lk(s.outMutex);
    if (!s.inPort) {
        s.setError("salida MIDI cerrada");
        return false;
    }
    const std::size_t len = midiMessageLength(status);
    if (len == 0) {
        s.setError("sendShort: status no válido");
        return false;
    }
    const std::uint8_t msg[3] = {status, d1, d2};
    return s.sendAll(msg, len);
}

bool AMidiTransport::sendSysex(const std::vector<std::uint8_t>& msg) {
    Impl& s = *impl_;
    std::lock_guard<std::mutex> lk(s.outMutex);
    if (!s.inPort) {
        s.setError("salida MIDI cerrada");
        return false;
    }
    if (msg.empty()) return false;
    return s.sendAll(msg.data(), msg.size());
}

void AMidiTransport::setReceiver(Receiver r) {
    std::lock_guard<std::mutex> lk(impl_->recvMutex);
    impl_->receiver = std::move(r);
}

void AMidiTransport::markDead(const std::string& why) { impl_->markDead(why); }

std::string AMidiTransport::lastError() const {
    std::lock_guard<std::mutex> lk(impl_->errMutex);
    return impl_->error;
}

void AMidiTransport::setSysexChunkDelayMs(int ms) { impl_->chunkDelayMs = std::max(0, ms); }

}  // namespace mk2
