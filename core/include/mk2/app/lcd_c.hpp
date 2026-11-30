// LCD del MK2 en "estilo C": dos tonos (fondo y tinta) con paleta, fuente 5x7 y barra de titulo en
// video inverso. Portable y sin estado: `draw` pinta un `Model` en un Framebuffer. Se prueba en
// tests/test_groovebox.cpp (tamano de los PNG y layout).
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "mk2/app/groovebox.hpp"
#include "mk2/app/mk2play_ui.hpp"
#include "mk2/framebuffer.hpp"

namespace mk2::app::lcdc {

constexpr int kWaveBuckets = 52;  // x 3 px = 156
constexpr int kMsgY = 71;

struct Palette {
    Rgb bg, ink;
};

inline Palette palette(int i) {
    switch (i) {
        case 1: return {{224, 172, 82}, {42, 26, 6}};     // ambar
        case 2: return {{156, 194, 211}, {11, 37, 51}};   // azul
        default: return {{169, 185, 150}, {29, 38, 24}};  // verde
    }
}

struct Model {
    int palette = 0;
    Mode mode = Mode::Main;
    bool modeMenu = false;
    std::string titleLeft, titleRight;
    int focus = 0;
    std::vector<PageField> fields;
    // Transporte
    Transport transport = Transport::Stopped;
    int countInBeat = 0;
    bool armed = false;
    int bar = 1, beat = 1;
    int progressPx = 0;  // 0..154
    bool repeat = false, clip = false, audioOff = false;
    // Pad seleccionado
    std::string slotLabel;  // "A06"
    std::string padName;
    int vel = 0;
    bool levels16 = false;  // 16 LEVELS activo: el campo Pad de MAIN muestra "16L <tipo>"
    std::vector<std::uint8_t> wave;  // 0..255 por columna (vacio = sin sample)
    int cursorPx = -1;
    // Rejilla de pads (PADMUTE)
    std::array<bool, 16> mutes{};
    std::array<std::string, 16> names{};
    std::string message;
    // Pagina BROWSE: 5 lineas (la seleccionada en inverso), carpeta actual y pie
    bool bNoLib = false;     // sin biblioteca configurada
    bool bLoading = false;   // el trabajador esta ocupado
    std::string bFolder;
    std::vector<std::string> bLines;
    int bSel = -1;           // fila 0..4 seleccionada (-1 = ninguna)
    std::string bFooter;     // "2.53s 44k ST >A06", "PROJ" o "DIR"

    bool operator==(const Model& o) const {
        if (fields.size() != o.fields.size()) return false;
        for (size_t i = 0; i < fields.size(); ++i)
            if (fields[i].id != o.fields[i].id || fields[i].label != o.fields[i].label ||
                fields[i].value != o.fields[i].value || fields[i].editable != o.fields[i].editable)
                return false;
        return palette == o.palette && mode == o.mode && modeMenu == o.modeMenu && titleLeft == o.titleLeft &&
               titleRight == o.titleRight && focus == o.focus && transport == o.transport &&
               countInBeat == o.countInBeat && armed == o.armed && bar == o.bar && beat == o.beat &&
               progressPx == o.progressPx && repeat == o.repeat && clip == o.clip && audioOff == o.audioOff &&
               slotLabel == o.slotLabel && padName == o.padName && vel == o.vel && levels16 == o.levels16 && wave == o.wave &&
               cursorPx == o.cursorPx && mutes == o.mutes && names == o.names && message == o.message &&
               bNoLib == o.bNoLib && bLoading == o.bLoading && bFolder == o.bFolder && bLines == o.bLines &&
               bSel == o.bSel && bFooter == o.bFooter;
    }
    bool operator!=(const Model& o) const { return !(*this == o); }
};

// Abreviaturas del mapa de modos por pad (indice 0..15); "" = sin uso.
inline const char* modeAbbrev(int pad) {
    static const char* const a[16] = {"MAIN", "SMPL", "REC",  "BRWS", "PGM", "SEQ", "STEP", "SONG",
                                      "MIX",  "PMUT", "TMUT", "NEXT", "MACH", "",    "",     "SET"};
    return pad >= 0 && pad < 16 ? a[pad] : "";
}
// Modo del pad (0..15) del mapa MODE; false si el pad no tiene modo.
inline bool modeFromPad(int pad, Mode& out) {
    static const int map[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, -1, -1, 12};
    if (pad < 0 || pad > 15 || map[pad] < 0) return false;
    out = static_cast<Mode>(map[pad]);
    return true;
}
inline int padOfMode(Mode m) {
    for (int p = 0; p < 16; ++p) {
        Mode x;
        if (modeFromPad(p, x) && x == m) return p;
    }
    return -1;
}

// Hito en el que se implementa cada pagina provisional (docs/mk2-workflow.md, seccion 4).
inline const char* milestone(Mode m) {
    switch (m) {
        case Mode::Browse: return "M2";
        case Mode::SampleEdit: return "M3";
        case Mode::RecIn: return "M4";
        case Mode::Mixer: return "M6";
        default: return "M5";
    }
}

namespace detail {

struct Ctx {
    Framebuffer& fb;
    Rgb bg, ink;
};

inline void bar(Ctx& c, const std::string& left, const std::string& right) {
    c.fb.fillRect(0, 0, 160, 11, c.ink);
    c.fb.drawText(2, 2, mk2playui::fitText(left, 1, 100), c.bg, 1);
    const std::string r = mk2playui::fitText(right, 1, 74);
    c.fb.drawText(160 - 2 - Framebuffer::textWidth(r, 1), 2, r, c.bg, 1);
}

// Texto en una caja de tinta (video inverso) de 9 px de alto.
inline void inv(Ctx& c, int x, int y, const std::string& t, int scale = 1) {
    c.fb.fillRect(x - 1, y - 1, Framebuffer::textWidth(t, scale) + 2, 7 * scale + 2, c.ink);
    c.fb.drawText(x, y, t, c.bg, scale);
}

inline const PageField* find(const Model& m, const char* id) {
    for (const auto& f : m.fields)
        if (f.id == id) return &f;
    return nullptr;
}
inline bool focused(const Model& m, const char* id) {
    return m.focus >= 0 && m.focus < static_cast<int>(m.fields.size()) && m.fields[static_cast<size_t>(m.focus)].id == id;
}
inline std::string val(const Model& m, const char* id) {
    const PageField* f = find(m, id);
    return f ? f->value : std::string();
}

inline void message(Ctx& c, const std::string& msg) {
    if (msg.empty()) return;
    c.fb.fillRect(0, kMsgY, 160, 9, c.ink);
    c.fb.drawText(3, kMsgY + 1, mk2playui::fitText(msg, 1, 154), c.bg, 1);
}

// Elemento de fila: texto normal o en inverso si tiene el foco. Devuelve el avance en x.
inline int seg(Ctx& c, int x, int y, const std::string& t, bool foc) {
    if (foc) inv(c, x, y, t);
    else c.fb.drawText(x, y, t, c.ink, 1);
    return Framebuffer::textWidth(t, 1) + 6;
}

inline void drawMain(Ctx& c, const Model& m) {
    char pos[24];
    if (m.transport == Transport::CountIn) std::snprintf(pos, sizeof pos, "CNT %d", std::min(std::max(m.countInBeat, 1), 4));
    else std::snprintf(pos, sizeof pos, "B%03d.%d", std::min(std::max(m.bar, 1), 999), std::min(std::max(m.beat, 1), 4));
    // Con una maquina distinta de CLEAN el titulo la muestra: "MAIN 12/26".
    const std::string mach = val(m, "mach");
    bar(c, mach.empty() || mach == "CLEAN" ? std::string("MAIN") : "MAIN " + mach, pos);

    // TEMPO grande
    c.fb.drawText(2, 16, "TEMPO", c.ink, 1);
    const std::string tempo = val(m, "tempo");
    if (focused(m, "tempo")) {
        c.fb.fillRect(34, 12, 64, 15, c.ink);
        c.fb.drawText(37, 13, tempo, c.bg, 2);
    } else {
        c.fb.drawRect(34, 12, 64, 15, c.ink);
        c.fb.drawText(37, 13, tempo, c.ink, 2);
    }
    // Estado
    switch (m.transport) {
        case Transport::Recording:
            c.fb.fillRect(122, 13, 36, 11, c.ink);
            c.fb.fillRect(125, 16, 5, 5, c.bg);
            c.fb.fillRect(126, 15, 3, 7, c.bg);
            c.fb.fillRect(124, 17, 7, 3, c.bg);
            c.fb.drawText(133, 15, "REC", c.bg, 1);
            break;
        case Transport::CountIn:
            c.fb.fillRect(122, 13, 36, 11, c.ink);
            c.fb.drawText(125, 15, "CNT " + std::to_string(std::min(std::max(m.countInBeat, 1), 4)), c.bg, 1);
            break;
        case Transport::Playing: c.fb.drawText(158 - Framebuffer::textWidth("PLAY", 1), 16, "PLAY", c.ink, 1); break;
        case Transport::Stopped:
            if (m.armed) {
                c.fb.drawRect(128, 13, 30, 11, c.ink);
                c.fb.drawText(133, 15, "ARM", c.ink, 1);
            } else {
                c.fb.drawText(158 - Framebuffer::textWidth("STOP", 1), 16, "STOP", c.ink, 1);
            }
            break;
    }
    // Pad
    {
        // Con 16 LEVELS activo (o con el foco en l16) la fila muestra "16L <tipo>" en lugar del nombre.
        // Con la escala (16L TUNE activo, o el foco en scale/root/oct) la fila es "16L TUNE MIN D [+1]" sin el
        // slot, y el campo con foco va en video inverso.
        const bool fs = focused(m, "scale"), fr = focused(m, "root"), fo = focused(m, "oct");
        const bool f = focused(m, "pad") || focused(m, "l16");
        const bool lv = m.levels16 || f || fs || fr || fo;
        const bool tuneScale = (m.levels16 && val(m, "l16") == "TUNE") || fs || fr || fo;
        char v[16];
        std::snprintf(v, sizeof v, "v%03d", std::min(std::max(m.vel, 0), 127));
        if (tuneScale) {
            int x = 2;
            x += seg(c, x, 30, "16L " + val(m, "l16"), f);
            x += seg(c, x, 30, val(m, "scale"), fs);
            x += seg(c, x, 30, val(m, "root"), fr);
            if (val(m, "oct") != "+0" || fo) seg(c, x, 30, val(m, "oct"), fo);
            c.fb.drawText(158 - Framebuffer::textWidth(v, 1), 30, v, c.ink, 1);
        } else {
            // Con 16 LEVELS activo (o con el foco en l16) la fila muestra "16L <tipo>" en lugar del nombre.
            const std::string tag = lv ? "16L " + val(m, "l16") : std::string();
            const std::string left =
                m.slotLabel + " " + (lv ? tag : mk2playui::fitText(m.padName.empty() ? std::string("-") : m.padName, 1, 96));
            if (f) c.fb.fillRect(0, 29, 160, 9, c.ink);
            const Rgb col = f ? c.bg : c.ink;
            c.fb.drawText(2, 30, left, col, 1);
            c.fb.drawText(158 - Framebuffer::textWidth(v, 1), 30, v, col, 1);
        }
    }
    // Q / SW / CK / RPT / CLIP
    {
        int x = 2;
        x += seg(c, x, 40, "Q" + val(m, "tc"), focused(m, "tc"));
        x += seg(c, x, 40, "SW" + val(m, "swing"), focused(m, "swing"));
        x += seg(c, x, 40, "CK " + val(m, "click"), focused(m, "click"));
        if (m.repeat) x += seg(c, x, 40, "RPT", false);
        if (m.clip) seg(c, x, 40, "CLIP", false);
    }
    // Mini onda del pad seleccionado
    if (m.audioOff) {
        c.fb.drawText(2 + (156 - Framebuffer::textWidth("AUDIO OFF", 1)) / 2, 53, "AUDIO OFF", c.ink, 1);
    } else if (m.wave.empty()) {
        for (int x = 2; x < 158; x += 2) c.fb.setPixel(x, 55, c.ink);
    } else {
        for (size_t i = 0; i < m.wave.size() && i < static_cast<size_t>(kWaveBuckets); ++i) {
            const int h = std::max(1, (static_cast<int>(m.wave[i]) * 12 + 127) / 255);
            c.fb.fillRect(2 + static_cast<int>(i) * 3, 55 - h / 2, 3, h, c.ink);
        }
        if (m.cursorPx >= 0 && m.cursorPx < 156) c.fb.vline(2 + m.cursorPx, 49, 12, c.ink);
    }
    // Loop y volumen
    {
        const std::string l = "LOOP " + val(m, "loop");
        const std::string v = "VOL " + val(m, "vol");
        if (focused(m, "loop")) inv(c, 2, 62, l);
        else c.fb.drawText(2, 62, l, c.ink, 1);
        const int vx = 158 - Framebuffer::textWidth(v, 1);
        if (focused(m, "vol")) inv(c, vx, 62, v);
        else c.fb.drawText(vx, 62, v, c.ink, 1);
    }
    // Barra del loop
    c.fb.drawRect(2, 71, 156, 6, c.ink);
    if (m.progressPx > 0) c.fb.fillRect(3, 72, std::min(m.progressPx, 154), 4, c.ink);
}

inline void drawList(Ctx& c, const Model& m) {
    bar(c, m.titleLeft, m.titleRight);
    const int n = static_cast<int>(m.fields.size());
    constexpr int kVisible = 6;
    const int top = std::min(std::max(m.focus - 2, 0), std::max(0, n - kVisible));
    for (int i = 0; i < kVisible && top + i < n; ++i) {
        const PageField& f = m.fields[static_cast<size_t>(top + i)];
        const int y = 14 + i * 10;
        const bool foc = top + i == m.focus;
        if (foc) c.fb.fillRect(0, y - 1, 156, 9, c.ink);
        const Rgb col = foc ? c.bg : c.ink;
        c.fb.drawText(2, y, mk2playui::fitText(f.label, 1, 46), col, 1);
        c.fb.drawText(50, y, mk2playui::fitText(f.value, 1, 104), col, 1);
    }
    if (n > kVisible) {
        c.fb.vline(159, 13, 56, c.ink);
        const int th = std::max(4, 56 * kVisible / n);
        c.fb.fillRect(158, 13 + (56 - th) * top / std::max(1, n - kVisible), 2, th, c.ink);
    }
}

inline void cell(Ctx& c, int col, int row, bool filled) {
    const int x = col * 40, y = 13 + row * 16;
    c.fb.drawRect(x, y, 41, 17, c.ink);
    if (filled) c.fb.fillRect(x, y, 41, 17, c.ink);
}

inline void drawMenu(Ctx& c, const Model& m) {
    bar(c, "MODE", modeTitle(m.mode));
    const int cur = padOfMode(m.mode);
    for (int r = 0; r < 4; ++r)
        for (int col = 0; col < 4; ++col) {
            const int pad = (3 - r) * 4 + col;
            const std::string t = modeAbbrev(pad)[0] ? modeAbbrev(pad) : "---";
            const bool f = pad == cur;
            cell(c, col, r, f);
            const int x = col * 40 + (41 - Framebuffer::textWidth(t, 1)) / 2;
            c.fb.drawText(x, 13 + r * 16 + 5, t, f ? c.bg : c.ink, 1);
        }
}

inline void drawPadMute(Ctx& c, const Model& m) {
    bar(c, "PAD MUTE", m.titleRight);
    for (int r = 0; r < 4; ++r)
        for (int col = 0; col < 4; ++col) {
            const int pad = (3 - r) * 4 + col;
            const bool mu = m.mutes[static_cast<size_t>(pad)];
            cell(c, col, r, mu);
            std::string nm = mk2playui::sanitizeAscii(m.names[static_cast<size_t>(pad)]);
            if (nm.empty()) nm = "-";
            if (nm.size() > 5) nm.resize(5);
            const Rgb col2 = mu ? c.bg : c.ink;
            const int y = 13 + r * 16 + 5;
            c.fb.drawText(col * 40 + 3, y, nm, col2, 1);
            if (mu) c.fb.drawText(col * 40 + 33, y, "M", col2, 1);
        }
}

inline void drawBrowse(Ctx& c, const Model& m) {
    bar(c, "BROWSE", m.bFolder);
    if (m.bNoLib) {
        const char* t = "SIN BIBLIOTECA";
        c.fb.drawText((160 - Framebuffer::textWidth(t, 1)) / 2, 34, t, c.ink, 1);
        return;
    }
    constexpr int kRows = 5;
    for (int i = 0; i < kRows; ++i) {
        const int y = 14 + i * 10;
        const bool foc = i == m.bSel;
        if (foc) c.fb.fillRect(0, y - 1, 160, 9, c.ink);
        if (static_cast<size_t>(i) < m.bLines.size())
            c.fb.drawText(2, y, mk2playui::fitText(m.bLines[static_cast<size_t>(i)], 1, 154), foc ? c.bg : c.ink, 1);
    }
    c.fb.fillRect(0, 63, 160, 1, c.ink);
    const std::string foot = m.bLoading ? std::string("LOADING...") : m.bFooter;
    c.fb.drawText(2, 64, mk2playui::fitText(foot, 1, 154), c.ink, 1);
}

inline void drawStub(Ctx& c, const Model& m) {
    bar(c, m.titleLeft, "");
    const char* t = "EN CONSTRUCCION";
    c.fb.drawText((160 - Framebuffer::textWidth(t, 1)) / 2, 28, t, c.ink, 1);
    const std::string ms = milestone(m.mode);
    c.fb.drawText((160 - Framebuffer::textWidth(ms, 3)) / 2, 42, ms, c.ink, 3);
}

}  // namespace detail

inline void draw(Framebuffer& fb, const Model& m) {
    const Palette p = palette(m.palette);
    fb.clear(p.bg);
    detail::Ctx c{fb, p.bg, p.ink};
    if (m.modeMenu) detail::drawMenu(c, m);
    else if (m.mode == Mode::Main) detail::drawMain(c, m);
    else if (m.mode == Mode::PadMute) detail::drawPadMute(c, m);
    else if (m.mode == Mode::Browse) detail::drawBrowse(c, m);
    else if (!m.fields.empty()) detail::drawList(c, m);
    else detail::drawStub(c, m);
    detail::message(c, m.message);
}

inline void drawSplash(Framebuffer& fb, int pal) {
    const Palette p = palette(pal);
    fb.clear(p.bg);
    const char* t = "MK2 PLAY";
    fb.drawText((160 - Framebuffer::textWidth(t, 3)) / 2, 28, t, p.ink, 3);
    fb.drawRect(0, 0, 160, 80, p.ink);
}

}  // namespace mk2::app::lcdc
