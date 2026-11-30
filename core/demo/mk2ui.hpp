// Composición de la UI del LCD de la demo. Sin dependencias de Windows (se prueba en tests).
#pragma once

#include <cstdio>
#include <string>

#include "mk2/framebuffer.hpp"
#include "mk2/protocol.hpp"

namespace mk2ui {

using mk2::Framebuffer;
using mk2::Rgb;

struct UiState {
    int lastPad = -1;
    int lastVel = 0;
    int jog = 64;
    int strip = -1;  // pos14 o -1 si aún no hay dato
};

// Un texto colocado: la x ya está resuelta (alineación incluida).
struct Slot {
    std::string text;
    int x, y, scale;
};

constexpr int kMargin = 2;
constexpr int kTitleY = 2, kTitleScale = 2;
constexpr int kPadY = 20, kPadScale = 2;       // "PAD 15" a la izquierda
constexpr int kVelY = 23, kVelScale = 1;       // "VEL 127" pegado a la derecha
constexpr int kVelBarY = 37, kVelBarH = 4;     // barra fina de velocity
constexpr int kJogY = 46, kJogScale = 2;
constexpr int kStripBarY = 64, kStripBarH = 14;

inline Slot titleSlot() { return {"MK2 DEMO", kMargin, kTitleY, kTitleScale}; }

inline Slot padSlot(int pad) {
    char b[16];
    if (pad >= 0) std::snprintf(b, sizeof(b), "PAD %d", pad);
    else std::snprintf(b, sizeof(b), "PAD -");
    return {b, kMargin, kPadY, kPadScale};
}

inline Slot velSlot(int vel) {
    char b[16];
    std::snprintf(b, sizeof(b), "VEL %d", vel);
    const int w = Framebuffer::textWidth(b, kVelScale);
    return {b, mk2::kLcdWidth - kMargin - w, kVelY, kVelScale};
}

inline Slot jogSlot(int jog) {
    char b[16];
    std::snprintf(b, sizeof(b), "JOG %d", jog);
    return {b, kMargin, kJogY, kJogScale};
}

// Pantalla de inicio: texto centrado.
inline Slot splashSlot() {
    const char* t = "MK2 DEMO";
    const int scale = 3;
    return {t, (mk2::kLcdWidth - Framebuffer::textWidth(t, scale)) / 2, 28, scale};
}

inline void drawSlot(Framebuffer& fb, const Slot& s, Rgb c) { fb.drawText(s.x, s.y, s.text, c, s.scale); }

inline void drawUi(Framebuffer& fb, const UiState& ui) {
    fb.clear({0, 0, 0});
    drawSlot(fb, titleSlot(), {80, 200, 255});
    drawSlot(fb, padSlot(ui.lastPad), {255, 255, 255});
    if (ui.lastPad >= 0) drawSlot(fb, velSlot(ui.lastVel), {200, 200, 200});
    // Barra fina de velocity 0..127
    fb.drawRect(kMargin, kVelBarY, mk2::kLcdWidth - 2 * kMargin, kVelBarH, {120, 120, 120});
    if (ui.lastPad >= 0) {
        const int inner = mk2::kLcdWidth - 2 * kMargin - 2;
        fb.fillRect(kMargin + 1, kVelBarY + 1, ui.lastVel * inner / 127, kVelBarH - 2, {255, 140, 40});
    }
    drawSlot(fb, jogSlot(ui.jog), {255, 220, 60});
    // Barra del strip
    fb.drawRect(kMargin, kStripBarY, mk2::kLcdWidth - 2 * kMargin, kStripBarH, {200, 200, 200});
    if (ui.strip >= 0) {
        const int w = ui.strip * (mk2::kLcdWidth - 2 * kMargin - 4) / mk2::kStripMax;
        fb.fillRect(kMargin + 2, kStripBarY + 2, w, kStripBarH - 4, {60, 220, 90});
    }
}

inline void drawSplash(Framebuffer& fb) {
    fb.clear({0, 0, 0});
    drawSlot(fb, splashSlot(), {80, 200, 255});
    fb.drawRect(0, 0, mk2::kLcdWidth, mk2::kLcdHeight, {80, 80, 80});
}

}  // namespace mk2ui
