// Protocolo del Akai MPC Studio MK2 (confirmado en hardware, ver docs/protocol.md).
// Módulo puro y portable: no hace I/O ni usa APIs de plataforma.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace mk2 {

using Bytes = std::vector<std::uint8_t>;

constexpr std::uint8_t kSysexStart = 0xF0;
constexpr std::uint8_t kSysexEnd = 0xF7;

constexpr int kChannelButtons = 0;  // canal 1 (nibble 0)
constexpr int kChannelPads = 9;     // canal 10 (nibble 9)

constexpr int kCcJog = 100;
constexpr int kCcStripMsb = 33;
constexpr int kCcStripLsb = 34;
constexpr int kStripMax = 16383;
constexpr int kStripLedFirstCc = 57;  // CC 57..65
constexpr int kStripLedCount = 9;
constexpr int kNoteRepeatLedFirstCc = 103;  // CC 103..110
constexpr int kNoteRepeatLedCount = 8;

constexpr int kLcdWidth = 160;
constexpr int kLcdHeight = 80;

// Tamaño máximo (bytes de SysEx completo, F0..F7) que enviamos por trozo del LCD.
// Confirmado en hardware: <= 4231 B funciona y >= 8391 B el MK2 lo descarta. El valor
// exacto del límite está por medir (y no se sabe si cuenta el SysEx o el PNG).
constexpr std::size_t kLcdMaxSysexSafe = 4200;

struct LcdRect {
    int x1, y1, x2, y2;  // x2/y2 exclusivos
};
constexpr std::array<LcdRect, 6> kLcdChunks = {{
    {0, 0, 60, 60},
    {0, 60, 60, 80},
    {60, 0, 120, 60},
    {60, 60, 120, 80},
    {120, 0, 160, 60},
    {120, 60, 160, 80},
}};

// Nota (canal 10) -> índice de pad = posición en este array.
constexpr std::array<std::uint8_t, 16> kPadNotes = {
    37, 36, 42, 82, 40, 38, 46, 44, 48, 47, 45, 43, 49, 55, 51, 53};

// Botones: valor = nota (canal 1). El LED usa el CC con el mismo número.
enum class Button : std::uint8_t {
    TOUCH_STRIP_BTN = 0,
    PAD_MUTE = 4,
    ERASE = 9,
    NOTE_REPEAT = 11,
    QUANTIZE = 12,
    TRACK_SELECT = 13,
    PROGRAM_SELECT = 14,
    TC_ON_OFF = 15,
    SAMPLE_START = 33,
    SAMPLE_END = 34,
    BANK_AE = 35,
    BANK_BF = 36,
    BANK_CG = 37,
    BANK_DH = 38,
    FULL_LEVEL = 39,
    LEVEL_16 = 40,
    SAMPLE_SELECT = 42,
    SHIFT = 49,
    BROWSE = 50,
    MAIN = 52,
    TAP_TEMPO = 53,
    PLUS = 54,
    MINUS = 55,
    ZOOM = 66,
    UNDO = 67,
    NUDGE_LEFT = 68,
    NUDGE_RIGHT = 69,
    LOCATE = 70,
    SEEK_BACK = 71,
    SEEK_FWD = 72,
    RECORD = 73,
    AUTOMATION_RW = 75,
    TOUCH_STRIP_TOUCH = 78,
    TUNE = 79,
    OVERDUB = 80,
    STOP = 81,
    PLAY = 82,
    PLAY_START = 83,
    JOG_PRESS = 111,  // sin confirmar
    MODE = 114,
    COPY = 122,
};

const std::vector<Button>& allButtons();
const char* buttonName(Button b);
std::optional<Button> buttonFromNote(std::uint8_t note);
// Índice 0..15 o -1 si la nota no es de un pad.
int padIndexFromNote(std::uint8_t note);

// Color RGB. Para pads el rango es 0..127; para el framebuffer 0..255.
struct Rgb {
    std::uint8_t r = 0, g = 0, b = 0;
};

struct PadRgb {
    std::uint8_t pad;
    std::uint8_t r, g, b;
};

// ---- Utilidades de bajo nivel ----
// Campo de longitud Akai: 2 bytes de 7 bits big-endian (n se limita a 0..16383).
Bytes len7(std::size_t n);
Bytes pack7(const std::uint8_t* data, std::size_t n);
inline Bytes pack7(const Bytes& d) { return pack7(d.data(), d.size()); }
Bytes unpack7(const std::uint8_t* data, std::size_t n);
inline Bytes unpack7(const Bytes& d) { return unpack7(d.data(), d.size()); }

// ---- Constructores de mensajes ----
// Los componentes RGB se limitan a 127 y el pad a 0..15 (se recortan, no lanzan).
Bytes padColorMsg(int pad, int r, int g, int b);
Bytes padColorsMsg(const std::vector<PadRgb>& colors);
// CC en canal 0..15 (nibble), 3 bytes.
Bytes ccMsg(int channel, int control, int value);
// CC canal 1, control = nota del botón; 0 apagado, 1 tenue, 2 encendido.
Bytes buttonLedMsg(Button b, std::uint8_t value);
// Un trozo del LCD. Devuelve vacío si el cuerpo no cabe (len(body) >= 16384).
Bytes lcdChunkMsg(int x1, int y1, const std::uint8_t* png, std::size_t pngLen);
inline Bytes lcdChunkMsg(int x1, int y1, const Bytes& png) {
    return lcdChunkMsg(x1, y1, png.data(), png.size());
}

// ---- Decodificación de entrada ----
enum class EventKind {
    Unknown,
    Button,           // button, pressed, value (velocity)
    Pad,              // pad, pressed, value (velocity)
    PadPressure,      // pad, value (polytouch canal 10)
    ChannelPressure,  // value (aftertouch de canal, canal 10)
    Jog,              // delta (+n / -n)
    StripMsb,         // value; normalmente consumido por StripTracker
    StripLsb,         // value
    Strip,            // pos14 (sintetizado por Device / StripTracker)
    Sysex,            // value = longitud
};

struct Event {
    EventKind kind = EventKind::Unknown;
    std::uint8_t status = 0;
    int channel = 0;  // 1..16 (0 si no aplica)
    int number = -1;  // nota / CC
    int value = -1;   // velocity / valor / presión
    Button button = Button::TOUCH_STRIP_BTN;  // válido si kind == Button
    bool pressed = false;
    int pad = -1;
    int delta = 0;
    int pos14 = -1;
};

Event decode(const std::uint8_t* data, std::size_t n);

// Une MSB (CC 33) y LSB (CC 34) en una posición de 14 bits.
class StripTracker {
public:
    // Devuelve la posición al llegar el LSB; nullopt en otro caso.
    std::optional<int> feed(const Event& ev);

private:
    int msb_ = 0;
};

}  // namespace mk2
