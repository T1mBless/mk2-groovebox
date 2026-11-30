// Transporte MIDI Android nativo con AMidi (NDK, API 29+).
//
// En Android el dispositivo se abre desde Java (MidiManager.openDevice -> MidiDevice);
// este transporte recibe ese objeto vía JNI con openFromJava(). open(nameFilter) de la
// interfaz no puede enumerar dispositivos desde C++ y devuelve false.
//
// Direcciones (perspectiva del dispositivo MIDI, como en android.media.midi):
//  - devOutPortIndex: puerto de SALIDA del dispositivo (MK2 -> app). Se abre con
//    AMidiOutputPort_open y alimenta al receptor.
//  - devInPortIndex: puerto de ENTRADA del dispositivo (app -> MK2). Se abre con
//    AMidiInputPort_open y lo usan sendShort/sendSysex.
//
// No llamar a close()/setReceiver() desde dentro del receptor (interbloqueo).
#pragma once

#include <jni.h>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "mk2/transport.hpp"

namespace mk2 {

class AMidiTransport final : public MidiTransport {
public:
    AMidiTransport();
    ~AMidiTransport() override;
    AMidiTransport(const AMidiTransport&) = delete;
    AMidiTransport& operator=(const AMidiTransport&) = delete;

    // midiDevice: android.media.midi.MidiDevice (ya abierto). Solo se usa durante la
    // llamada para crear el AMidiDevice nativo, que mantiene su propia referencia.
    bool openFromJava(JNIEnv* env, jobject midiDevice, int devOutPortIndex, int devInPortIndex);

    // Siempre false: usa openFromJava().
    bool open(std::string_view nameFilter) override;
    void close() override;
    bool isOpen() const override;

    bool sendShort(std::uint8_t status, std::uint8_t d1, std::uint8_t d2) override;
    bool sendSysex(const std::vector<std::uint8_t>& msg) override;

    void setReceiver(Receiver r) override;
    std::string lastError() const override;

    // Marca el transporte como muerto (dispositivo ausente, servidor MIDI caído): isOpen() pasa a false
    // y sendShort/sendSysex fallan al instante, sin reintentos. Seguro desde cualquier hilo. También
    // se activa solo si un envío falla, agota su plazo (~100 ms) o la recepción da error.
    void markDead(const std::string& why);

    // Pausa opcional (ms) entre trozos de un SysEx largo. Por defecto 0 (ver amidi_transport.cpp).
    void setSysexChunkDelayMs(int ms);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace mk2
