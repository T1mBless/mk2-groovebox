// Interfaz abstracta de transporte MIDI. Las implementaciones viven en transport/.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace mk2 {

class MidiTransport {
public:
    using Receiver = std::function<void(const std::uint8_t*, std::size_t)>;

    virtual ~MidiTransport() = default;

    // nameFilter: tokens separados por espacios; el nombre del puerto debe contenerlos
    // todos (sin distinguir mayúsculas). Los puertos "Private" nunca se abren.
    virtual bool open(std::string_view nameFilter) = 0;
    virtual void close() = 0;
    virtual bool isOpen() const = 0;

    // Mensaje corto completo (status + datos). Los bytes sobrantes se ignoran según el status.
    virtual bool sendShort(std::uint8_t status, std::uint8_t d1, std::uint8_t d2) = 0;
    // SysEx completo F0..F7.
    virtual bool sendSysex(const std::vector<std::uint8_t>& msg) = 0;

    // El receptor se invoca desde un hilo del transporte; no debe bloquear.
    // Tras volver setReceiver, el receptor anterior ya no se está ejecutando.
    virtual void setReceiver(Receiver r) = 0;

    virtual std::string lastError() const = 0;
};

}  // namespace mk2
