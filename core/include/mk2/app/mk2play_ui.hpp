// Composición de la UI del LCD de mk2play. Sin dependencias de Windows (se prueba en tests).
//
// Disposición (160x80):
//   y  1..14  BPM "90.0" (escala 2) a la izquierda; "STOP"/"PLAY"/"REC"/"CNT 3" (escala 2) a la derecha
//   y 17..30  posición "2.3" + "/2" (escala 2); a la derecha "Q 1/16" (y=17) y "RPT CLK" (y=25), escala 1
//   y 33..35  barra fina de progreso del loop (ancho completo)
//   y 39..45  "A7 snare v96" (escala 1); un mensaje temporal la sustituye
//   y 49..55  "VOL -6dB" (o "AUDIO OFF"), "VOX 12", "CPU 5%" (escala 1)
//   y 59..62  medidor L;  y 64..67  medidor R
//   y 72..78  "CLIP" (escala 1, a la derecha)
// La fuente es ASCII: los puntos suspensivos son "..." y los bytes no ASCII del nombre se
// sustituyen por '?'.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include "mk2/engine/engine.hpp"
#include "mk2/framebuffer.hpp"
#include "mk2/protocol.hpp"

namespace mk2playui {

using mk2::Framebuffer;
using mk2::Rgb;

struct UiState {
    // Transporte (de Engine::snapshotStatus)
    mk2::Transport transport = mk2::Transport::Stopped;
    double tempo = mk2::kDefaultTempo;
    int countInBeat = 0;  // 1..4 en la cuenta previa
    int bar = 1, beat = 1;
    int lengthBars = mk2::kDefaultLengthBars;
    int progressPx = 0;  // 0..kBarW
    bool quantize = false;
    mk2::Grid quantGrid = mk2::Grid::Q16;
    bool repeat = false;
    mk2::ClickMode click = mk2::ClickMode::Off;
    // Pads y audio
    int bank = 0;         // 0..7 (A..H) del último golpe
    int voices = 0;       // 0..32
    int cpu = 0;          // 0..100
    int lastPad = -1;     // 0..15 o -1 si aún no se ha golpeado ninguno
    int lastVel = 0;
    std::string name;     // nombre del sample del último pad
    int volDb = 0;        // -40..6
    float meterL = 0.0f;  // pico lineal 0..1 (con caída lenta ya aplicada)
    float meterR = 0.0f;
    bool clip = false;
    bool audioOff = false;
    std::string message;  // mensaje temporal (vacío = ninguno); sustituye a la fila del sample
};

struct Slot {
    std::string text;
    int x, y, scale;
};

struct Rect {
    int x, y, w, h;
};

constexpr int kMargin = 2;
constexpr int kRow1Y = 1, kRow1Scale = 2;
constexpr int kRow2Y = 17, kRow2Scale = 2;
constexpr int kQuantY = 17, kFlagsY = 25;
constexpr int kBarX = kMargin, kBarY = 33, kBarW = mk2::kLcdWidth - 2 * kMargin, kBarH = 3;
constexpr int kInfoY = 39, kInfoScale = 1;
constexpr int kStatY = 49;
constexpr int kVoxX = 64;
constexpr int kMeterX = kMargin, kMeterW = mk2::kLcdWidth - 2 * kMargin, kMeterH = 4;
constexpr int kMeterLY = 59, kMeterRY = 64;
constexpr int kClipY = 72;
constexpr int kInfoMaxW = mk2::kLcdWidth - 2 * kMargin;

inline Rect slotRect(const Slot& s) {
    return {s.x, s.y, Framebuffer::textWidth(s.text, s.scale), 7 * s.scale};
}

inline Slot rightAligned(const std::string& text, int y, int scale) {
    return {text, mk2::kLcdWidth - kMargin - Framebuffer::textWidth(text, scale), y, scale};
}

// Deja solo ASCII imprimible (los bytes UTF-8 de continuación se descartan; cada carácter
// multibyte queda como un único '?').
inline std::string sanitizeAscii(const std::string& in) {
    std::string out;
    for (size_t i = 0; i < in.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(in[i]);
        if (c == 0xC2 && i + 1 < in.size() && static_cast<unsigned char>(in[i + 1]) == 0xB7) {  // punto medio -> '-'
            out += '-';
            ++i;
            continue;
        }
        if (c >= 0x80 && c < 0xC0) continue;
        out += (c >= 32 && c <= 126) ? static_cast<char>(c) : '?';
    }
    return out;
}

// Recorta con "..." para que el texto ocupe como mucho maxW px.
inline std::string fitText(const std::string& raw, int scale, int maxW) {
    std::string t = sanitizeAscii(raw);
    if (Framebuffer::textWidth(t, scale) <= maxW) return t;
    while (!t.empty() && Framebuffer::textWidth(t + "...", scale) > maxW) t.pop_back();
    return t + "...";
}

inline const char* gridName(mk2::Grid g) {
    static const char* const n[mk2::kGridCount] = {"1/4", "1/4T", "1/8", "1/8T", "1/16", "1/16T", "1/32", "1/32T"};
    const int i = static_cast<int>(g);
    return n[i >= 0 && i < mk2::kGridCount ? i : 4];
}

inline Slot bpmSlot(double tempo) {
    char b[16];
    std::snprintf(b, sizeof(b), "%.1f", std::min(std::max(tempo, 0.0), 999.9));
    return {b, kMargin, kRow1Y, kRow1Scale};
}

inline const char* transportText(mk2::Transport t) {
    switch (t) {
        case mk2::Transport::Stopped: return "STOP";
        case mk2::Transport::CountIn: return "CNT";
        case mk2::Transport::Playing: return "PLAY";
        case mk2::Transport::Recording: return "REC";
    }
    return "STOP";
}

inline Slot stateSlot(mk2::Transport t, int countBeat) {
    std::string s = transportText(t);
    if (t == mk2::Transport::CountIn) s += " " + std::to_string(std::min(std::max(countBeat, 1), 4));
    return rightAligned(s, kRow1Y, kRow1Scale);
}

inline Rgb stateColor(mk2::Transport t) {
    switch (t) {
        case mk2::Transport::Stopped: return {170, 170, 170};
        case mk2::Transport::CountIn: return {255, 190, 40};
        case mk2::Transport::Playing: return {80, 230, 110};
        case mk2::Transport::Recording: return {255, 50, 50};
    }
    return {170, 170, 170};
}

inline Slot posSlot(int bar, int beat) {
    char b[16];
    std::snprintf(b, sizeof(b), "%d.%d", std::min(std::max(bar, 1), 8), std::min(std::max(beat, 1), 4));
    return {b, kMargin, kRow2Y, kRow2Scale};
}

inline Slot lenSlot(int bars) {
    const Slot p = posSlot(8, 4);  // el ancho de la posición no cambia (un dígito + un dígito)
    char b[16];
    std::snprintf(b, sizeof(b), "/%d", std::min(std::max(bars, 1), 8));
    return {b, p.x + Framebuffer::textWidth(p.text, p.scale) + 2, kRow2Y, kRow2Scale};
}

inline Slot quantSlot(bool on, mk2::Grid g) {
    const std::string t = on ? std::string("Q ") + gridName(g) : std::string("Q OFF");
    return rightAligned(t, kQuantY, 1);
}

inline Slot flagsSlot(bool repeat, mk2::ClickMode click) {
    std::string t;
    if (repeat) t = "RPT";
    if (click != mk2::ClickMode::Off) {
        if (!t.empty()) t += ' ';
        t += click == mk2::ClickMode::RecOnly ? "CLK R" : "CLK";
    }
    return rightAligned(t, kFlagsY, 1);
}

inline Rect progressRect() { return {kBarX, kBarY, kBarW, kBarH}; }

inline int progressPx(unsigned tick, unsigned loopTicks) {
    if (loopTicks == 0) return 0;
    const unsigned long long px = static_cast<unsigned long long>(tick) * kBarW / loopTicks;
    return static_cast<int>(std::min<unsigned long long>(px, kBarW));
}

// "A7 snare v96": el nombre se recorta para que el banco/pad y la velocity siempre se vean.
inline Slot infoSlot(int bank, int pad, const std::string& name, int vel) {
    const char letter = static_cast<char>('A' + std::min(std::max(bank, 0), 7));
    if (pad < 0) return {std::string(1, letter) + "-", kMargin, kInfoY, kInfoScale};
    char pre[16], suf[16];
    std::snprintf(pre, sizeof(pre), "%c%d ", letter, std::min(std::max(pad, 0), 15) + 1);
    std::snprintf(suf, sizeof(suf), " v%d", std::min(std::max(vel, 0), 127));
    const int room = kInfoMaxW - Framebuffer::textWidth(pre, kInfoScale) - Framebuffer::textWidth(suf, kInfoScale);
    return {std::string(pre) + fitText(name.empty() ? std::string("-") : name, kInfoScale, room) + suf, kMargin,
            kInfoY, kInfoScale};
}

inline Slot messageSlot(const std::string& msg) {
    return {fitText(msg, kInfoScale, kInfoMaxW), kMargin, kInfoY, kInfoScale};
}

inline Slot voxSlot(int voices) {
    char b[16];
    std::snprintf(b, sizeof(b), "VOX %d", std::min(std::max(voices, 0), 99));
    return {b, kVoxX, kStatY, 1};
}

inline Slot cpuSlot(int cpu) {
    char b[16];
    std::snprintf(b, sizeof(b), "CPU %d%%", std::min(std::max(cpu, 0), 100));
    return rightAligned(b, kStatY, 1);
}

inline Slot volSlot(int db) {
    char b[24];
    if (db > 0) std::snprintf(b, sizeof(b), "VOL +%ddB", db);
    else std::snprintf(b, sizeof(b), "VOL %ddB", db);
    return {b, kMargin, kStatY, 1};
}

inline Slot clipSlot() { return rightAligned("CLIP", kClipY, 1); }
inline Slot audioOffSlot() { return {"AUDIO OFF", kMargin, kStatY, 1}; }

inline Rect meterRect(int ch) { return {kMeterX, ch == 0 ? kMeterLY : kMeterRY, kMeterW, kMeterH}; }

inline Slot splashSlot() {
    const char* t = "MK2 PLAY";
    const int scale = 3;
    return {t, (mk2::kLcdWidth - Framebuffer::textWidth(t, scale)) / 2, 28, scale};
}

// Pico lineal -> píxeles de barra (escala dB de -60 a 0).
inline int meterPx(float peak, int width) {
    if (!(peak > 1e-6f)) return 0;
    const float db = 20.0f * std::log10(peak);
    const float f = std::min(std::max((db + 60.0f) / 60.0f, 0.0f), 1.0f);
    return static_cast<int>(std::lround(f * static_cast<float>(width)));
}

// Lo que se ve es igual: sirve para no reenviar un frame idéntico.
inline bool sameView(const UiState& a, const UiState& b) {
    return a.transport == b.transport && std::lround(a.tempo * 10.0) == std::lround(b.tempo * 10.0) &&
           a.countInBeat == b.countInBeat && a.bar == b.bar && a.beat == b.beat &&
           a.lengthBars == b.lengthBars && a.progressPx == b.progressPx && a.quantize == b.quantize &&
           a.quantGrid == b.quantGrid && a.repeat == b.repeat && a.click == b.click && a.bank == b.bank &&
           a.voices == b.voices && a.cpu == b.cpu && a.lastPad == b.lastPad && a.lastVel == b.lastVel &&
           a.name == b.name && a.volDb == b.volDb &&
           meterPx(a.meterL, kMeterW) == meterPx(b.meterL, kMeterW) &&
           meterPx(a.meterR, kMeterW) == meterPx(b.meterR, kMeterW) && a.clip == b.clip &&
           a.audioOff == b.audioOff && a.message == b.message;
}

inline void drawSlot(Framebuffer& fb, const Slot& s, Rgb c) { fb.drawText(s.x, s.y, s.text, c, s.scale); }

inline void drawMeter(Framebuffer& fb, int ch, float peak) {
    const Rect r = meterRect(ch);
    fb.fillRect(r.x, r.y, r.w, r.h, {30, 30, 30});
    const int px = meterPx(peak, r.w);
    const int greenEnd = r.w * 45 / 60;   // hasta -15 dB
    const int yellowEnd = r.w * 54 / 60;  // hasta -6 dB
    if (px > 0) fb.fillRect(r.x, r.y, std::min(px, greenEnd), r.h, {60, 220, 90});
    if (px > greenEnd) fb.fillRect(r.x + greenEnd, r.y, std::min(px, yellowEnd) - greenEnd, r.h, {240, 200, 40});
    if (px > yellowEnd) fb.fillRect(r.x + yellowEnd, r.y, px - yellowEnd, r.h, {240, 50, 40});
}

inline void drawUi(Framebuffer& fb, const UiState& ui) {
    fb.clear({0, 0, 0});
    drawSlot(fb, bpmSlot(ui.tempo), {255, 255, 255});
    drawSlot(fb, stateSlot(ui.transport, ui.countInBeat), stateColor(ui.transport));
    drawSlot(fb, posSlot(ui.bar, ui.beat), {80, 200, 255});
    drawSlot(fb, lenSlot(ui.lengthBars), {110, 150, 180});
    drawSlot(fb, quantSlot(ui.quantize, ui.quantGrid), ui.quantize ? Rgb{255, 220, 60} : Rgb{110, 110, 110});
    drawSlot(fb, flagsSlot(ui.repeat, ui.click), {255, 160, 60});
    const Rect pr = progressRect();
    fb.fillRect(pr.x, pr.y, pr.w, pr.h, {35, 35, 35});
    if (ui.progressPx > 0) fb.fillRect(pr.x, pr.y, std::min(ui.progressPx, pr.w), pr.h, {80, 200, 255});
    if (!ui.message.empty()) drawSlot(fb, messageSlot(ui.message), {255, 230, 80});
    else drawSlot(fb, infoSlot(ui.bank, ui.lastPad, ui.name, ui.lastVel), {255, 160, 60});
    if (ui.audioOff) drawSlot(fb, audioOffSlot(), {255, 40, 40});
    else drawSlot(fb, volSlot(ui.volDb), {255, 220, 60});
    drawSlot(fb, voxSlot(ui.voices), {200, 200, 200});
    drawSlot(fb, cpuSlot(ui.cpu), ui.cpu >= 80 ? Rgb{255, 80, 60} : Rgb{200, 200, 200});
    drawMeter(fb, 0, ui.meterL);
    drawMeter(fb, 1, ui.meterR);
    if (ui.clip) drawSlot(fb, clipSlot(), {255, 40, 40});
}

inline void drawSplash(Framebuffer& fb) {
    fb.clear({0, 0, 0});
    drawSlot(fb, splashSlot(), {80, 200, 255});
    fb.drawRect(0, 0, mk2::kLcdWidth, mk2::kLcdHeight, {80, 80, 80});
}

}  // namespace mk2playui
