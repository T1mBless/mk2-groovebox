// Transporte MIDI sobre WinMM (solo Windows).
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "mk2/transport.hpp"

namespace mk2 {

class WinMmTransport : public MidiTransport {
public:
    struct PortList {
        std::vector<std::string> inputs;   // UTF-8, índice = id WinMM
        std::vector<std::string> outputs;
    };
    static PortList listPorts();

    WinMmTransport();
    ~WinMmTransport() override;
    WinMmTransport(const WinMmTransport&) = delete;
    WinMmTransport& operator=(const WinMmTransport&) = delete;

    bool open(std::string_view nameFilter) override;
    void close() override;
    bool isOpen() const override;
    bool sendShort(std::uint8_t status, std::uint8_t d1, std::uint8_t d2) override;
    bool sendSysex(const std::vector<std::uint8_t>& msg) override;
    void setReceiver(Receiver r) override;
    std::string lastError() const override;

    // Nombres de los puertos abiertos (vacío si está cerrado).
    std::string openedInputName() const;
    std::string openedOutputName() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace mk2
