// Dispositivo MK2 de alto nivel sobre un MidiTransport.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <mutex>

#include "mk2/framebuffer.hpp"
#include "mk2/protocol.hpp"
#include "mk2/transport.hpp"

namespace mk2 {

struct LcdFrameStats {
    std::array<std::size_t, 6> sysexBytes{};  // tamaño del SysEx final de cada trozo (aunque se omitiera)
    int skipped = 0;                          // trozos no enviados por superar el límite
    double sendMs = 0;                        // tiempo de los envíos
    int quantized = 0;                        // trozos enviados con color reducido
    double encodeMs = 0;                      // tiempo de codificación PNG + SysEx
};

class Device {
public:
    using EventHandler = std::function<void(const Event&)>;

    // Registra su receptor en el transporte; el transporte debe sobrevivir al Device.
    explicit Device(MidiTransport& transport);
    ~Device();
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

    // Pads (RGB 0..127). setPads usa el mensaje masivo.
    bool setPad(int index, std::uint8_t r, std::uint8_t g, std::uint8_t b);
    bool setPads(const std::array<Rgb, 16>& colors);
    bool allPadsOff();

    // LEDs: 0 apagado, 1 tenue, 2 encendido.
    bool setButtonLed(Button b, std::uint8_t value);
    bool setStripLed(int index, std::uint8_t value);  // 0..8 (CC 57..65), valor 0..127
    bool setStripLeds(const std::array<std::uint8_t, kStripLedCount>& values);
    bool setStripBar(int lit);  // enciende los primeros `lit` LEDs (0..9) a 127, el resto a 0
    bool setNoteRepeatLed(int index, std::uint8_t value);  // 0..7 (CC 103..110)
    // Apaga todos los LEDs de botones, strip y note repeat (no los pads).
    bool allLedsOff();

    // Envía los 6 trozos del LCD. Un trozo cuyo SysEx supere kLcdMaxSysexSafe se recomprime
    // con color reducido (4-4-4, luego 3-3-2); si aun así no cabe, NO se envía (se omite).
    // Devuelve false si falló algún envío; los omitidos se reportan en lastFrameStats().
    bool showFrame(const Framebuffer& fb);
    LcdFrameStats lastFrameStats() const;

    // Se invoca desde el hilo de entrada del transporte; no debe bloquear. StripMsb/StripLsb
    // no se reenvían: se emite un único Event Strip (pos14) al llegar el LSB.
    void onEvent(EventHandler handler);

private:
    void onData(const std::uint8_t* data, std::size_t n);
    bool sendLocked(const Bytes& msg);  // requiere sendMutex_ tomado
    bool sendShortLocked(const Bytes& msg3);

    MidiTransport& transport_;
    std::mutex sendMutex_;
    mutable std::mutex statsMutex_;
    LcdFrameStats stats_;
    std::mutex handlerMutex_;
    EventHandler handler_;
    StripTracker strip_;  // solo se toca desde el hilo de entrada
};

}  // namespace mk2
