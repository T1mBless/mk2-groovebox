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
#include "mk2/app/logo_timbless.hpp"
#include "mk2/app/mk2play_ui.hpp"
#include "mk2/framebuffer.hpp"

namespace mk2::app::lcdc {

constexpr int kWaveBuckets = 52;  // x 3 px = 156
constexpr int kSeCols = 156;      // columnas de la onda de la pagina SAMPLE (1 px cada una)
constexpr int kRiCols = 156;      // columnas de la onda de REC IN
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
    // Pagina SAMPLE (onda de la vista con zoom): columnas 0..kSeCols-1; -1 = fuera de la vista
    bool seValid = false;                  // hay sample en el pad
    std::vector<std::uint8_t> seWave;      // 0..255 por columna
    int seStartPx = -1, seEndPx = -1, seCursorPx = -1;
    bool seStartLeft = false, seEndRight = false;  // start/end quedan fuera de la vista (por la izquierda / derecha)
    std::vector<int> seMarkPx, seMarkNo;   // cortes visibles: columna y numero de slice (1-based)
    int seSelA = -1, seSelB = -1;          // columnas [A, B) del slice seleccionado (inverso)
    std::string seCursorTxt;               // posicion del cursor en segundos ("1.250")
    // LIVE CHOP: en seMarkNo va el numero de PAD (1..16); sePlayPx = cabezal (-1 = parada o fuera de la vista)
    bool seLive = false;
    int seLiveCount = 0, sePlayPx = -1;
    // TRIM: la onda es el sample entero; seNbPx/seNbNo = columna e identificador (n.º de pad 1..16 si es del banco actual,
    // 0 = de otro banco, solo marca) de los otros pads que comparten el sample
    bool seTrim = false;
    std::vector<int> seNbPx, seNbNo;
    // Pagina REC IN
    std::string riState, riTime;           // "REC", "00:03.4"
    int riL = 0, riR = 0, riThr = 0;       // medidores y linea del umbral, 0..100 (-60..0 dBFS)
    int riDev = 1;                         // dispositivo (1-based)
    std::vector<std::uint8_t> riWave;      // 0..255 por columna (onda de lo grabado)
    // Paginas SEQ / STEP / NEXT SEQ / SONG (M5-A)
    std::array<std::array<std::uint8_t, 16>, 6> sqGrid{};  // SEQ: 6 pistas x 16 pasos (0 vacio, 1 evento, 2 acento)
    std::array<std::string, 6> sqNames{};                  // etiqueta de cada pista ("A06")
    int sqHead = -1;                                       // celda del cabezal (SEQ y STEP), -1 = ninguna
    int sqHeadPx = -1;                                     // SEQ: columna 0..127 (x = 28 + px) de la linea de reproduccion, -1 = ninguna
    std::array<std::uint8_t, 16> stSteps{};                // STEP: los 16 pasos del pad en edicion (0, 1, 2)
    int nsCur = -1, nsNext = -1;                           // NEXT SEQ: actual y en cola (0..15)
    std::array<bool, 16> nsUsed{};                         // NEXT SEQ: secuencias con eventos
    int nsPx = 0;                                          // posicion en el loop, 0..154
    std::string nsCurName, nsNextName;
    std::vector<std::string> sgLines;                      // SONG: hasta 5 lineas
    int sgSel = -1, sgPlay = -1;                           // fila del paso en edicion (inverso, con ">") y del que suena ("*")
    std::array<bool, 16> sgUsed{};                         // SONG (pads): secuencias con eventos
    int sgCurSeq = -1, sgPlaySeq = -1;                     // SONG (pads): secuencia del paso del cursor y la que suena
    // Paginas MIXER y FX (M6-B, M6.1-B)
    std::array<std::uint8_t, 16> mxVol{};                  // MIXER: vol (-60..+6 dB -> 0..100)
    std::array<std::array<std::uint8_t, 4>, 16> mxSnd{};   // envios A..D (0..100)
    std::array<std::int8_t, 16> mxPan{};                   // pan -100..100
    std::array<std::uint8_t, 16> mxFlag{};                 // bit 0 = mute, bit 1 = solo
    int mxSel = -1;                                        // canal seleccionado del banco (0..15), -1 = otro banco
    // EQ parametrico del canal seleccionado (vista de curva cuando el foco esta en un campo "eq*"): banda seleccionada (0..3; -1 = sin
    // datos), curva de respuesta (kEqCols columnas, 1 px por dB, -18..+18), columna y desplazamiento (dB) de cada nodo, si la banda
    // suena (EQ y banda en ON) y el texto de la banda seleccionada ("B2 BELL 400Hz +3.5dB Q1.0").
    static constexpr int kEqCols = 156;
    int mxEqBand = -1;
    std::array<std::int8_t, 156> mxEqCurve{};
    std::array<std::int16_t, 4> mxEqX{}, mxEqY{};
    std::array<std::uint8_t, 4> mxEqOn{};
    std::string mxEqInfo;
    std::array<std::uint8_t, 4> fxBar{};                   // FX: los 4 parametros normalizados, 0..100
    std::vector<std::string> fxChain;                      // FX: la cadena (2 a 4 cajitas); "-" = vacio
    int fxAct = 0;                                         // FX: slot activo (0-based)
    int fxUsed = 0, fxMax = 24;                            // FX: slots ocupados / reserva ("7/24")
    // M8: GEQ (vista de barras): n bandas (10 o 31; 0 = no es un GEQ), p normalizado de cada una (0..100, 50 = 0 dB), la
    // seleccionada, y p de OUT; la linea de la banda ("1k +3.5dB") sale del campo `band`.
    int fxGeqN = 0, fxGeqSel = 0;
    std::array<std::uint8_t, 31> fxGeqBar{};
    std::uint8_t fxGeqOut = 50;
    // M8: reduccion de ganancia de un LIMIT / COMP (0..100 = 0..24 dB; -1 = sin medidor) y su texto ("-3.2dB")
    int fxGr = -1;
    std::string fxGrTxt;
    // Pagina BEAT FX (M7): id de efecto (0..16; 16 = LOOPER) que suena / espera (-1 = ninguno), pagina mostrada (1 / 2 con SHIFT)
    // y fase del parpadeo del pendiente
    int bfActive = -1, bfPending = -1;
    int bfPage = 1;
    bool bfBlink = false;
    // M7.2: todos los efectos activos / pendientes (bit = id de efecto) y la cadena escrita ("RPT16>FILT>GATE8")
    std::uint32_t bfActMask = 0, bfPendMask = 0;
    std::string bfChain;
    // Pantalla de creditos (AJUSTES > ACERCA DE): logo + redes; sustituye a la pagina mientras este abierta
    bool about = false;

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
               bSel == o.bSel && bFooter == o.bFooter && seValid == o.seValid && seWave == o.seWave &&
               seStartPx == o.seStartPx && seEndPx == o.seEndPx && seCursorPx == o.seCursorPx &&
               seStartLeft == o.seStartLeft && seEndRight == o.seEndRight && seMarkPx == o.seMarkPx &&
               seMarkNo == o.seMarkNo && seSelA == o.seSelA && seSelB == o.seSelB && seCursorTxt == o.seCursorTxt &&
               seLive == o.seLive && seLiveCount == o.seLiveCount && sePlayPx == o.sePlayPx && seTrim == o.seTrim &&
               seNbPx == o.seNbPx && seNbNo == o.seNbNo &&
               riState == o.riState && riTime == o.riTime && riL == o.riL && riR == o.riR && riThr == o.riThr &&
               riDev == o.riDev && riWave == o.riWave && sqGrid == o.sqGrid && sqNames == o.sqNames && sqHead == o.sqHead && sqHeadPx == o.sqHeadPx &&
               stSteps == o.stSteps && nsCur == o.nsCur && nsNext == o.nsNext && nsUsed == o.nsUsed && nsPx == o.nsPx &&
               nsCurName == o.nsCurName && nsNextName == o.nsNextName && sgLines == o.sgLines && sgSel == o.sgSel &&
               sgPlay == o.sgPlay && sgUsed == o.sgUsed && sgCurSeq == o.sgCurSeq && sgPlaySeq == o.sgPlaySeq && mxVol == o.mxVol && mxSnd == o.mxSnd && mxPan == o.mxPan && mxFlag == o.mxFlag &&
               mxSel == o.mxSel && mxEqBand == o.mxEqBand && mxEqCurve == o.mxEqCurve && mxEqX == o.mxEqX &&
               mxEqY == o.mxEqY && mxEqOn == o.mxEqOn && mxEqInfo == o.mxEqInfo && fxBar == o.fxBar && fxChain == o.fxChain && fxAct == o.fxAct &&
               fxUsed == o.fxUsed && fxMax == o.fxMax && fxGeqN == o.fxGeqN && fxGeqSel == o.fxGeqSel && fxGeqBar == o.fxGeqBar &&
               fxGeqOut == o.fxGeqOut && fxGr == o.fxGr && fxGrTxt == o.fxGrTxt && bfActive == o.bfActive && bfPending == o.bfPending &&
               bfPage == o.bfPage && bfBlink == o.bfBlink && bfActMask == o.bfActMask && bfPendMask == o.bfPendMask &&
               bfChain == o.bfChain && about == o.about;
    }
    bool operator!=(const Model& o) const { return !(*this == o); }
};

// Abreviaturas del mapa de modos por pad (indice 0..15); "" = sin uso.
inline const char* modeAbbrev(int pad) {
    static const char* const a[16] = {"MAIN", "SMPL", "REC",  "BRWS", "PGM", "SEQ", "STEP", "SONG",
                                      "MIX",  "PMUT", "TMUT", "NEXT", "MACH", "FX",  "BEAT", "SET"};
    return pad >= 0 && pad < 16 ? a[pad] : "";
}
// Modo del pad (0..15) del mapa MODE; false si el pad no tiene modo.
inline bool modeFromPad(int pad, Mode& out) {
    static const int map[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 14, 15, 12};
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
        if (find(m, "seq")) seg(c, 50, 62, "S" + val(m, "seq"), focused(m, "seq"));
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

// Pagina SAMPLE (maqueta "Editar sample"): onda de la vista con start/end, cortes numerados, el slice seleccionado en
// inverso y el cursor; debajo tres filas de campos (el que tiene el foco, en inverso).
inline void drawSample(Ctx& c, const Model& m) {
    bar(c, m.titleLeft, m.titleRight);
    if (focused(m, "pad"))  // foco en el campo Pad: caja alrededor del titulo
        c.fb.drawRect(0, 0, Framebuffer::textWidth(mk2playui::fitText(m.titleLeft, 1, 100), 1) + 4, 11, c.bg);
    constexpr int x0 = 2, yTop = 12, hgt = 30, mid = 27;
    if (!m.seValid) {
        const char* t = "SIN SAMPLE";
        c.fb.drawText((160 - Framebuffer::textWidth(t, 1)) / 2, 24, t, c.ink, 1);
        c.fb.drawText((160 - Framebuffer::textWidth("BROWSE>PAD", 1)) / 2, 34, "BROWSE>PAD", c.ink, 1);
    } else {
        const bool sel = m.seSelA >= 0 && m.seSelB > m.seSelA;
        if (sel) c.fb.fillRect(x0 + m.seSelA, yTop, m.seSelB - m.seSelA, hgt, c.ink);
        for (size_t i = 0; i < m.seWave.size() && i < static_cast<size_t>(kSeCols); ++i) {
            const int h = std::max(1, (static_cast<int>(m.seWave[i]) * (hgt - 2) + 127) / 255);
            const bool inSel = sel && static_cast<int>(i) >= m.seSelA && static_cast<int>(i) < m.seSelB;
            c.fb.fillRect(x0 + static_cast<int>(i), mid - h / 2, 1, h, inSel ? c.bg : c.ink);
        }
        // start / end (corchetes)
        auto bracket = [&](int px, bool left) {
            c.fb.fillRect(x0 + px - (left ? 0 : 1), yTop, 2, hgt, c.ink);
            const int sx = left ? x0 + px + 2 : x0 + px - 4;
            c.fb.hline(sx, yTop, 3, c.ink);
            c.fb.hline(sx, yTop + hgt - 1, 3, c.ink);
        };
        if (m.seStartPx >= 0) bracket(m.seStartPx, true);
        else if (m.seStartLeft) c.fb.fillRect(x0, yTop, 1, hgt, c.ink);
        if (m.seEndPx >= 0) bracket(std::min(m.seEndPx, kSeCols - 1), false);
        else if (m.seEndRight) c.fb.fillRect(x0 + kSeCols - 1, yTop, 1, hgt, c.ink);
        // cortes: linea vertical y numero (en una caja del fondo; el del slice seleccionado, en inverso sobre su relleno)
        for (size_t i = 0; i < m.seMarkPx.size(); ++i) {
            const int px = m.seMarkPx[i];
            if (px < 0 || px >= kSeCols) continue;
            if (!(sel && px == m.seSelA)) c.fb.vline(x0 + px, yTop, hgt, c.ink);
        }
        for (size_t i = 0; i < m.seMarkPx.size(); ++i) {
            const int px = m.seMarkPx[i];
            if (px < 0 || px >= kSeCols) continue;
            const std::string t = std::to_string(m.seMarkNo[i]);
            const int tw = Framebuffer::textWidth(t, 1);
            const int nextPx = i + 1 < m.seMarkPx.size() ? m.seMarkPx[i + 1] : kSeCols + 100;
            if (nextPx - px < tw + 3) continue;  // no cabe sin pisar al siguiente
            const bool isSel = sel && px == m.seSelA;
            if (isSel) {
                c.fb.drawText(x0 + px + 2, yTop + 1, t, c.bg, 1);
            } else {
                c.fb.fillRect(x0 + px + 1, yTop, tw + 2, 9, c.bg);
                c.fb.drawText(x0 + px + 2, yTop + 1, t, c.ink, 1);
            }
        }
        // TRIM: marcas tenues (punteadas, 1 de cada 4 pixeles) en el inicio de los pads vecinos, con su n.º de pad abajo
        for (size_t i = 0; i < m.seNbPx.size(); ++i) {
            const int px = m.seNbPx[i];
            if (px < 0 || px >= kSeCols) continue;
            for (int y = yTop; y < yTop + hgt; y += 4) c.fb.setPixel(x0 + px, y, c.ink);
        }
        for (size_t i = 0; i < m.seNbPx.size(); ++i) {
            const int px = m.seNbPx[i];
            if (px < 0 || px >= kSeCols || m.seNbNo[i] <= 0) continue;
            const std::string t = std::to_string(m.seNbNo[i]);
            const int tw = Framebuffer::textWidth(t, 1);
            bool crowded = false;  // no se pisa con otro numero de la derecha
            for (size_t k = 0; k < m.seNbPx.size(); ++k)
                if (k != i && m.seNbNo[k] > 0 && m.seNbPx[k] > px && m.seNbPx[k] - px < tw + 3) crowded = true;
            if (crowded) continue;
            c.fb.fillRect(x0 + px + 1, yTop + hgt - 9, tw + 2, 9, c.bg);
            c.fb.drawText(x0 + px + 2, yTop + hgt - 8, t, c.ink, 1);
        }
        if (m.seCursorPx >= 0 && m.seCursorPx < kSeCols)
            for (int y = yTop; y < yTop + hgt; y += 2) c.fb.setPixel(x0 + m.seCursorPx, y, c.ink);
        if (m.sePlayPx >= 0 && m.sePlayPx < kSeCols) {  // cabezal de LIVE: linea continua y puntas
            c.fb.vline(x0 + m.sePlayPx, yTop - 2, hgt + 4, c.ink);
            c.fb.hline(x0 + m.sePlayPx - 1, yTop - 2, 3, c.ink);
        }
    }
    // Fila 1: S0.000 E2.530 C1.250 Z4X
    {
        int x = 2;
        x += seg(c, x, 44, "S" + val(m, "start"), focused(m, "start"));
        x += seg(c, x, 44, "E" + val(m, "end"), focused(m, "end"));
        x += seg(c, x, 44, "C" + m.seCursorTxt, false);
        std::string z = val(m, "zoom");
        for (char& ch : z)
            if (ch == 'x') ch = 'X';
        seg(c, x, 44, "Z" + z, focused(m, "zoom"));
    }
    // Fila 2: chop + sus parametros y el slice
    {
        int x = 2;
        const std::string chop = val(m, "chop");
        x += seg(c, x, 53, chop, focused(m, "chop"));
        if (chop == "TRIM") {  // sin troceo: solo el enlace con los vecinos (el campo Slice no existe)
            seg(c, x, 53, "LINK " + val(m, "link"), focused(m, "link"));
        } else if (chop == "LIVE") {
            x += seg(c, x, 53, "SN " + val(m, "snap"), focused(m, "snap"));
            x += seg(c, x, 53, "M" + std::to_string(m.seLiveCount), false);
            x += seg(c, x, 53, val(m, "pads") == "THRU" ? "THRU" : "SLC", focused(m, "pads"));
        } else if (chop == "MANUAL") {
            x += seg(c, x, 53, "SN " + val(m, "snap"), focused(m, "snap"));
            x += seg(c, x, 53, val(m, "pads") == "THRU" ? "THRU" : "SLC", focused(m, "pads"));
        } else {
            x += seg(c, x, 53, "N" + val(m, "count"), focused(m, "count"));
        }
        if (chop == "TRANS") x += seg(c, x, 53, "S" + val(m, "sens"), focused(m, "sens"));
        if (chop == "BPM") x += seg(c, x, 53, "B" + val(m, "bars"), focused(m, "bars"));
        if (chop != "TRIM") {
            const std::string sl = "SL" + val(m, "slice");
            seg(c, 158 - Framebuffer::textWidth(sl, 1), 53, sl, focused(m, "slice"));
        }
    }
    // Fila 3: destino, modo y acciones (en TRIM solo CROP y UNDO)
    {
        int x = 2;
        if (val(m, "chop") != "TRIM") {
            x += seg(c, x, 62, ">" + val(m, "dest"), focused(m, "dest"));
            x += seg(c, x, 62, val(m, "amode"), focused(m, "amode"));
            x += seg(c, x, 62, "APPLY", focused(m, "apply"));
        }
        x += seg(c, x, 62, "CROP", focused(m, "crop"));
        x += seg(c, x, 62, "UNDO", focused(m, "undo"));
        if (val(m, "chop") == "TRIM" && find(m, "stretch")) {  // STRETCH del pad: modo y largo (con razon o estado)
            const std::string md = val(m, "stretch");
            x += seg(c, x, 62, md == "OFF" ? std::string("STR OFF") : md, focused(m, "stretch"));
            if (md != "OFF") {
                std::string len = val(m, "slen");  // "2BAR x1.08" -> "2B x1.08" para que quepa en la fila
                const size_t k = len.find("BAR");
                if (k != std::string::npos) len.erase(k + 1, 2);
                seg(c, x, 62, mk2playui::fitText(len, 1, std::max(8, 158 - x)), focused(m, "slen"));
            }
        }
    }
}

// Pagina REC IN: medidores L/R con la linea del umbral, la onda de la toma y tres filas de campos.
inline void drawRecIn(Ctx& c, const Model& m) {
    bar(c, m.titleLeft, m.titleRight);
    // Medidores (-60..0 dBFS) con la linea del umbral
    constexpr int mx = 12, mw = 144;
    const int pcts[2] = {m.riL, m.riR};
    for (int ch = 0; ch < 2; ++ch) {
        const int y = 13 + ch * 7;
        c.fb.drawText(2, y - 1, ch == 0 ? "L" : "R", c.ink, 1);
        c.fb.drawRect(mx, y, mw + 2, 6, c.ink);
        const int w = std::min(std::max(pcts[ch], 0), 100) * mw / 100;
        if (w > 0) c.fb.fillRect(mx + 1, y + 1, w, 4, c.ink);
    }
    const int tx = mx + 1 + std::min(std::max(m.riThr, 0), 100) * mw / 100;
    c.fb.vline(tx, 11, 17, c.ink);
    // Onda
    constexpr int wTop = 29, wH = 16, wMid = 37;
    c.fb.hline(2, wMid, kRiCols, c.ink);
    for (size_t i = 0; i < m.riWave.size() && i < static_cast<size_t>(kRiCols); ++i) {
        const int h = std::max(1, (static_cast<int>(m.riWave[i]) * (wH - 1) + 127) / 255);
        c.fb.fillRect(2 + static_cast<int>(i), wMid - h / 2, 1, h, c.ink);
    }
    (void)wTop;
    // Fila 1: src, dispositivo, ganancia, canales, modo
    {
        int x = 2;
        x += seg(c, x, 47, val(m, "src") == "INPUT" ? "IN" : "RS", focused(m, "src"));
        x += seg(c, x, 47, "D" + std::to_string(m.riDev), focused(m, "dev"));
        x += seg(c, x, 47, val(m, "gain"), focused(m, "gain"));
        x += seg(c, x, 47, val(m, "ch") == "MONO" ? "MO" : "ST", focused(m, "ch"));
        const std::string md = val(m, "mode");
        seg(c, x, 47, md == "THRESH" ? "THR" : (md == "SYNC" ? "SYN" : "NOW"), focused(m, "mode"));
    }
    // Fila 2: umbral, duracion, cuenta previa, monitor
    {
        int x = 2;
        std::string th = val(m, "thresh");
        if (th.size() > 2 && th.compare(th.size() - 2, 2, "dB") == 0) th.resize(th.size() - 2);
        x += seg(c, x, 56, "T" + th, focused(m, "thresh"));
        std::string ln = val(m, "len");
        if (ln == "FREE") ln = "FREE";
        else if (ln == "1/2 BAR") ln = "1/2B";
        else if (!ln.empty()) ln = ln.substr(0, ln.find(' ')) + "B";
        x += seg(c, x, 56, ln, focused(m, "len"));
        x += seg(c, x, 56, val(m, "cin") == "ON" ? "CI+" : "CI-", focused(m, "cin"));
        x += seg(c, x, 56, val(m, "mon") == "ON" ? "MON+" : "MON-", focused(m, "mon"));
        seg(c, x, 56, "V" + val(m, "monvol"), focused(m, "monvol"));
    }
    // Fila 3: destino, trim, norm, rec, undo
    {
        int x = 2;
        x += seg(c, x, 65, ">" + val(m, "dest"), focused(m, "dest"));
        x += seg(c, x, 65, val(m, "trim") == "ON" ? "TR+" : "TR-", focused(m, "trim"));
        x += seg(c, x, 65, val(m, "norm") == "ON" ? "NM+" : "NM-", focused(m, "norm"));
        x += seg(c, x, 65, "REC", focused(m, "rec"));
        seg(c, x, 65, "UNDO", focused(m, "undo"));
    }
}

// Pagina SEQ: minirejilla de 6 pistas x 16 pasos con el cabezal y dos filas de campos.
inline void drawSeq(Ctx& c, const Model& m) {
    bar(c, m.titleLeft, m.titleRight);
    for (int row = 0; row < 6; ++row) {
        const int y = 12 + row * 7;
        c.fb.drawText(2, y, mk2playui::fitText(m.sqNames[static_cast<size_t>(row)], 1, 24), c.ink, 1);
        for (int k = 0; k < 16; ++k) {
            const int x = 28 + k * 8;
            const std::uint8_t v = m.sqGrid[static_cast<size_t>(row)][static_cast<size_t>(k)];
            if (v) c.fb.fillRect(x, y, 6, 5, c.ink);
            else c.fb.hline(x + 2, y + 2, 2, c.ink);
            if (v == 2) c.fb.setPixel(x + 3, y + 2, c.bg);
        }
    }
    if (m.sqHead >= 0 && m.sqHead < 16) c.fb.fillRect(28 + m.sqHead * 8, 54, 6, 2, c.ink);
    // Linea de reproduccion: vertical sobre toda la rejilla, en la posicion exacta del tick dentro del compas visible.
    // Sobre las celdas llenas se dibuja en el color del fondo (inversa) para que se vea; el resto en tinta.
    if (m.sqHeadPx >= 0 && m.sqHeadPx < 128) {
        const int x = 28 + m.sqHeadPx;
        const std::uint8_t* d = c.fb.data();
        for (int y = 11; y <= 53; ++y) {
            const std::uint8_t* q = d + (static_cast<size_t>(y) * Framebuffer::kWidth + static_cast<size_t>(x)) * 3;
            const bool isInk = q[0] == c.ink.r && q[1] == c.ink.g && q[2] == c.ink.b;
            c.fb.setPixel(x, y, isInk ? c.bg : c.ink);
        }
    }
    {
        int x = 2;
        x += seg(c, x, 58, "S" + val(m, "seq"), focused(m, "seq"));
        x += seg(c, x, 58, "L" + val(m, "len"), focused(m, "len"));
        x += seg(c, x, 58, "B" + val(m, "bar"), focused(m, "bar"));
        seg(c, x, 58, "G" + val(m, "grid"), focused(m, "grid"));
    }
    {
        int x = 2;
        x += seg(c, x, 64, "CP" + val(m, "copy"), focused(m, "copy"));
        x += seg(c, x, 64, "CLR", focused(m, "clear"));
        x += seg(c, x, 64, "EXP", focused(m, "export"));
        x += seg(c, x, 64, "X" + val(m, "exloops"), focused(m, "exloops"));
        seg(c, x, 64, "x2", focused(m, "double"));
    }
}

// Pagina STEP: la fila de 16 pasos del pad en edicion (alto = acento, bajo = paso, linea = vacio) con el cabezal.
inline void drawStep(Ctx& c, const Model& m) {
    bar(c, m.titleLeft, m.titleRight);
    for (int k = 0; k < 16; ++k) {
        const int x = 8 + k * 9;
        const std::uint8_t v = m.stSteps[static_cast<size_t>(k)];
        if (v == 2) c.fb.fillRect(x, 14, 8, 16, c.ink);
        else if (v == 1) c.fb.fillRect(x, 20, 8, 10, c.ink);
        else c.fb.hline(x, 29, 8, c.ink);
        if (k % 4 == 0) c.fb.drawText(x, 33, std::to_string(k + 1), c.ink, 1);
    }
    if (m.sqHead >= 0 && m.sqHead < 16) c.fb.fillRect(8 + m.sqHead * 9, 42, 8, 2, c.ink);
    {
        int x = 2;
        x += seg(c, x, 49, "PAD " + val(m, "stepPad"), focused(m, "stepPad"));
        x += seg(c, x, 49, "B" + val(m, "bar"), focused(m, "bar"));
        seg(c, x, 49, "G" + val(m, "grid"), focused(m, "grid"));
    }
    {
        int x = 2;
        x += seg(c, x, 59, "V" + val(m, "svel"), focused(m, "svel"));
        x += seg(c, x, 59, val(m, "svelmode"), focused(m, "svelmode"));
        seg(c, x, 59, "LEN" + val(m, "len"), focused(m, "len"));
    }
}

// Pagina NEXT SEQ: actual, siguiente, posicion en el loop y las 16 secuencias.
inline void drawNextSeq(Ctx& c, const Model& m) {
    bar(c, m.titleLeft, m.titleRight);
    char b[48];
    std::snprintf(b, sizeof b, "NOW %02d %s", m.nsCur + 1, m.nsCurName.c_str());
    c.fb.drawText(2, 14, mk2playui::fitText(b, 1, 154), c.ink, 1);
    if (m.nsNext >= 0) std::snprintf(b, sizeof b, "NEXT %02d %s", m.nsNext + 1, m.nsNextName.c_str());
    else std::snprintf(b, sizeof b, "NEXT --");
    c.fb.drawText(2, 24, mk2playui::fitText(b, 1, 154), c.ink, 1);
    c.fb.drawRect(2, 34, 156, 6, c.ink);
    if (m.nsPx > 0) c.fb.fillRect(3, 35, std::min(m.nsPx, 154), 4, c.ink);
    for (int i = 0; i < 16; ++i) {
        const int x = 2 + (i % 8) * 19, y = 45 + (i / 8) * 13;
        const bool cur = i == m.nsCur, nxt = i == m.nsNext;
        std::snprintf(b, sizeof b, "%02d", i + 1);
        if (cur) c.fb.fillRect(x, y, 18, 11, c.ink);
        else if (m.nsUsed[static_cast<size_t>(i)] || nxt) c.fb.drawRect(x, y, 18, 11, c.ink);
        if (nxt && !cur) c.fb.drawRect(x + 1, y + 1, 16, 9, c.ink);
        c.fb.drawText(x + 3, y + 2, b, cur ? c.bg : c.ink, 1);
    }
}

// Pagina SONG: lista de pasos (5 lineas), el paso en edicion en inverso y el que suena con ">".
inline void drawSong(Ctx& c, const Model& m) {
    bar(c, m.titleLeft, m.titleRight);
    for (int i = 0; i < 5 && i < static_cast<int>(m.sgLines.size()); ++i) {
        const int y = 12 + i * 8;
        const bool sel = i == m.sgSel;
        if (sel) c.fb.fillRect(0, y - 1, 160, 9, c.ink);
        const Rgb col = sel ? c.bg : c.ink;
        if (sel) c.fb.drawText(2, y, ">", col, 1);                    // cursor
        if (i == m.sgPlay) c.fb.drawText(152, y, "*", col, 1);        // el paso que suena
        c.fb.drawText(10, y, mk2playui::fitText(m.sgLines[static_cast<size_t>(i)], 1, 140), col, 1);
    }
    {
        int x = 2;
        x += seg(c, x, 54, "ST" + val(m, "step"), focused(m, "step"));
        x += seg(c, x, 54, "SQ" + val(m, "sseq"), focused(m, "sseq"));
        seg(c, x, 54, "R" + val(m, "reps"), focused(m, "reps"));
    }
    {
        int x = 2;
        x += seg(c, x, 63, "INS", focused(m, "insert"));
        x += seg(c, x, 63, "DEL", focused(m, "delete"));
        x += seg(c, x, 63, val(m, "songmode") == "ON" ? "SNG+" : "SNG-", focused(m, "songmode"));
        x += seg(c, x, 63, val(m, "songloop") == "ON" ? "LP+" : "LP-", focused(m, "songloop"));
        seg(c, x, 63, "EXP", focused(m, "export"));
    }
}

// Pagina MIXER: 16 faders mini del banco visible (barra = vol; a su derecha cuatro lineas finas = envios A..D; debajo una
// marca de pan y la M / S), el canal seleccionado en video inverso y una linea con el campo con foco. Con el foco en un campo del
// EQ (id "eq*") los faders dejan su sitio a la vista del EQ: curva de respuesta de las 4 bandas (+-18 dB, eje log 20 Hz..20 kHz) con
// un nodo por banda (hueco = apagada, con marco = la seleccionada), el texto de la banda seleccionada y el campo con foco.
inline void drawMixerEq(Ctx& c, const Model& m) {
    constexpr int kX0 = 2, kZero = 31;
    // marcas de 100 Hz, 1 kHz y 10 kHz (columna = 155 * log(f / 20) / log(1000)) y linea de 0 dB punteada
    for (int t = 0; t < 3; ++t) {
        static const int tx[3] = {36, 88, 140};
        c.fb.vline(kX0 + tx[t], 48, 2, c.ink);
    }
    for (int x = 0; x < Model::kEqCols; x += 3) c.fb.setPixel(kX0 + x, kZero, c.ink);
    int prev = 0;
    for (int i = 0; i < Model::kEqCols; ++i) {
        const int y = kZero - std::min(std::max<int>(m.mxEqCurve[static_cast<size_t>(i)], -18), 18);
        if (i == 0) {
            c.fb.setPixel(kX0, y, c.ink);
        } else {
            const int lo = std::min(prev, y), hi = std::max(prev, y);
            c.fb.vline(kX0 + i, lo, hi - lo + 1, c.ink);
        }
        prev = y;
    }
    for (int b = 0; b < 4; ++b) {
        const auto k = static_cast<size_t>(b);
        const int x = kX0 + std::min(std::max<int>(m.mxEqX[k], 0), Model::kEqCols - 1);
        const int y = kZero - std::min(std::max<int>(m.mxEqY[k], -18), 18);
        if (m.mxEqOn[k]) c.fb.fillRect(x - 1, y - 1, 3, 3, c.ink);
        else c.fb.drawRect(x - 1, y - 1, 3, 3, c.ink);
        if (b == m.mxEqBand) c.fb.drawRect(x - 3, y - 3, 7, 7, c.ink);
    }
    if (!m.mxEqInfo.empty()) c.fb.drawText(2, 52, mk2playui::fitText(m.mxEqInfo, 1, 156), c.ink, 1);
}

inline void drawMixer(Ctx& c, const Model& m) {
    bar(c, m.titleLeft, m.titleRight);
    const PageField* ff = m.focus >= 0 && m.focus < static_cast<int>(m.fields.size()) ? &m.fields[static_cast<size_t>(m.focus)] : nullptr;
    const bool eqView = ff && m.mxEqBand >= 0 && ff->id.compare(0, 2, "eq") == 0;
    constexpr int kTop = 12, kBot = 61, kFaderBottom = 45, kFaderH = 32;
    if (eqView) {
        drawMixerEq(c, m);
    } else {
        for (int i = 0; i < 16; ++i) {
            const auto k = static_cast<size_t>(i);
            const int x0 = i * 10;
            const bool sel = i == m.mxSel;
            const Rgb ink = sel ? c.bg : c.ink;
            if (sel) c.fb.fillRect(x0, kTop, 10, kBot - kTop + 1, c.ink);
            const int h = 1 + std::min<int>(m.mxVol[k], 100) * (kFaderH - 1) / 100;
            c.fb.fillRect(x0 + 1, kFaderBottom + 1 - h, 3, h, ink);
            for (int s = 0; s < 4; ++s) {
                const int hs = std::min<int>(m.mxSnd[k][static_cast<size_t>(s)], 100) * kFaderH / 100;
                if (hs > 0) c.fb.fillRect(x0 + 5 + s, kFaderBottom + 1 - hs, 1, hs, ink);
            }
            // pan: linea de 8 px con una marca de 2 px (izquierda ... derecha)
            c.fb.hline(x0 + 1, 49, 8, ink);
            const int px = x0 + 1 + (std::min(std::max<int>(m.mxPan[k], -100), 100) + 100) * 6 / 200;
            c.fb.fillRect(px, 47, 2, 5, ink);
            const bool mu = (m.mxFlag[k] & 1) != 0, so = (m.mxFlag[k] & 2) != 0;
            if (mu || so) {
                c.fb.drawText(x0 + 2, 53, mu ? "M" : "S", ink, 1);
                if (mu && so) c.fb.hline(x0 + 1, 60, 8, ink);  // silenciado Y en solo
            }
        }
    }
    if (ff) inv(c, 2, 64, mk2playui::fitText(ff->label + " " + ff->value, 1, 150));
}

// Pagina FX: titulo "AUX A 2/3 REVERB" / "PAD A01 1/2 EQ" (destino, slot y tipo; el que tiene el foco, en inverso) con el
// contador de slots ocupados ("7/24") a la derecha; debajo la cadena como 2 a 4 cajitas (la activa en inverso, "-" si esta
// vacia), los 4 parametros con nombre, barra y valor, y al final MIX y RET (vol en PAD, PGM y MST).
inline void drawFx(Ctx& c, const Model& m) {
    c.fb.fillRect(0, 0, 160, 11, c.ink);
    char cnt[16];
    std::snprintf(cnt, sizeof cnt, "%d/%d", std::min(std::max(m.fxUsed, 0), 99), std::min(std::max(m.fxMax, 1), 99));
    const int cw = Framebuffer::textWidth(cnt, 1);
    c.fb.drawText(160 - 2 - cw, 2, cnt, c.bg, 1);
    {
        int x = 2;
        auto piece = [&](const std::string& t, bool foc) {
            const int w = Framebuffer::textWidth(t, 1);
            if (foc) {
                c.fb.fillRect(x - 1, 1, w + 2, 9, c.bg);
                c.fb.drawText(x, 2, t, c.ink, 1);
            } else {
                c.fb.drawText(x, 2, t, c.bg, 1);
            }
            x += w;
        };
        piece(mk2playui::fitText(val(m, "loc"), 1, 20), focused(m, "loc"));
        if (find(m, "idx")) piece(" " + mk2playui::fitText(val(m, "idx"), 1, 24), focused(m, "idx"));
        piece(" " + mk2playui::fitText(val(m, "slot"), 1, 24), focused(m, "slot"));
        piece(" " + mk2playui::fitText(val(m, "type"), 1, 40), focused(m, "type"));
    }
    {
        const int n = std::min(std::max(static_cast<int>(m.fxChain.size()), 1), 4);
        const int w = (156 - 2 * (n - 1)) / n;
        for (int i = 0; i < n && i < static_cast<int>(m.fxChain.size()); ++i) {
            const int x = 2 + i * (w + 2);
            const bool act = i == m.fxAct;
            if (act) c.fb.fillRect(x, 13, w, 9, c.ink);
            else c.fb.drawRect(x, 13, w, 9, c.ink);
            const std::string t = mk2playui::fitText(m.fxChain[static_cast<size_t>(i)], 1, w - 2);
            c.fb.drawText(x + (w - Framebuffer::textWidth(t, 1)) / 2, 14, t, act ? c.bg : c.ink, 1);
        }
    }
    static const char* const ids[4] = {"p1", "p2", "p3", "p4"};
    int row2 = 58;  // y de la ultima linea (MIX / RET)
    if (val(m, "type") == "OFF") {
        const int w = Framebuffer::textWidth("OFF", 2);
        c.fb.drawText((160 - w) / 2, 33, "OFF", c.ink, 2);
    } else if (m.fxGeqN > 0) {
        // GEQ (M8): una barra por banda (31 x 4 px o 10 x 12 px) a partir de la linea de 0 dB; la seleccionada, en inverso; OUT
        // a la derecha. Debajo, la linea de la banda ("1k +3.5dB") y OUT; MIX y RET bajan a la ultima linea.
        constexpr int kTop = 24, kBot = 56, kMid = 40, kHalf = 14;
        const int n = std::min(m.fxGeqN, 31);
        const int cell = n > 16 ? 4 : 12;
        const int bw = n > 16 ? 3 : 10;
        auto drawBar = [&](int x, int w, int v, bool sel) {
            const Rgb ink = sel ? c.bg : c.ink;
            if (sel) c.fb.fillRect(x - (cell - bw) / 2, kTop, cell, kBot - kTop + 1, c.ink);
            const int h = std::min(std::abs(v - 50), 50) * kHalf * 2 / 100;
            c.fb.hline(x, kMid, w, ink);
            if (h > 0 && v > 50) c.fb.fillRect(x, kMid - h, w, h, ink);
            else if (h > 0) c.fb.fillRect(x, kMid + 1, w, h, ink);
        };
        for (int i = 0; i < n; ++i) drawBar(3 + i * cell, bw, std::min<int>(m.fxGeqBar[static_cast<size_t>(i)], 100), i == m.fxGeqSel);
        drawBar(142, 10, std::min<int>(m.fxGeqOut, 100), false);
        {
            int x = 2;
            x += seg(c, x, 58, val(m, "band"), focused(m, "band"));
            seg(c, x, 58, "OUT " + val(m, "out"), focused(m, "out"));
        }
        row2 = 64;
    } else {
        int rows = 0;
        for (int i = 0; i < 4; ++i) {
            const PageField* f = find(m, ids[i]);
            if (!f || !f->editable) continue;  // M8: un tipo con menos de 4 parametros (o una pagina corta) deja la fila libre
            rows = i + 1;
            const int y = 25 + i * 8;
            const bool foc = focused(m, ids[i]);
            const Rgb col = foc ? c.bg : c.ink;
            if (foc) c.fb.fillRect(0, y - 1, 160, 9, c.ink);
            c.fb.drawText(2, y, mk2playui::fitText(f->label, 1, 32), col, 1);
            c.fb.drawRect(36, y, 64, 7, col);
            const int w = std::min<int>(m.fxBar[static_cast<size_t>(i)], 100) * 62 / 100;
            if (w > 0) c.fb.fillRect(37, y + 1, w, 5, col);
            const std::string v = mk2playui::fitText(f->value, 1, 56);
            c.fb.drawText(158 - Framebuffer::textWidth(v, 1), y, v, col, 1);
        }
        if (m.fxGr >= 0 && rows < 4) {  // medidor de reduccion de ganancia (LIMIT; COMP pagina 2) en la ultima fila de parametros
            const int y = 49;
            c.fb.drawText(2, y, "GR", c.ink, 1);
            c.fb.drawRect(36, y, 64, 7, c.ink);
            const int w = std::min(m.fxGr, 100) * 62 / 100;
            if (w > 0) c.fb.fillRect(37, y + 1, w, 5, c.ink);
            const std::string v = mk2playui::fitText(m.fxGrTxt, 1, 56);
            c.fb.drawText(158 - Framebuffer::textWidth(v, 1), y, v, c.ink, 1);
        }
    }
    {
        int x = 2;
        if (find(m, "page")) x += seg(c, x, row2, "P" + val(m, "page"), focused(m, "page"));
        x += seg(c, x, row2, "MIX " + val(m, "mix"), focused(m, "mix"));
        std::string lab = "RET";
        if (const PageField* r = find(m, "ret")) {
            lab = r->label;
            for (char& ch : lab)
                if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
        }
        seg(c, x, row2, lab + " " + val(m, "ret"), focused(m, "ret"));
    }
}

// Etiquetas de los 16 pads de BEAT FX en el LCD: cada celda mide 40 px, asi que como mucho 6 caracteres (35 px).
inline const char* beatFxLcdName(int pad) {
    static const char* const n[16] = {"OFF",    "R 1/4",  "R 1/8",  "R 1/16", "R 1/32", "R 16T", "REV",   "TAPE",
                                      "HALF",   "SCRTCH", "GATE 8", "GATE16", "CHOP",   "DJ FLT", "ECHO", "LO-FI"};
    return pad >= 0 && pad < 16 ? n[pad] : "";
}

// Pagina 2 de BEAT FX: pad 1 = OFF, pad 2 = LOOPER y los 14 efectos de actuacion (como mucho 6 caracteres por celda).
inline const char* beatFxLcdName2(int pad) {
    static const char* const n[16] = {"OFF",    "LOOPER", "PSTUT+", "PSTUT-", "TALK",  "FLANG", "PHASER", "APAN",
                                      "RISER",  "DOWN",   "BSPIN",  "STGATE", "OCT+",  "RING",  "FREEZE", "BROLL"};
    return pad >= 0 && pad < 16 ? n[pad] : "";
}

// Nombre corto de un efecto (id 0..30) para la cadena de la linea inferior: "RPT16>FILT>GATE8".
inline const char* beatFxChainLabel(int id) {
    static const char* const n[31] = {"OFF",   "RPT4",   "RPT8",   "RPT16", "RPT32",  "RP16T",  "REV",    "TAPE",
                                      "HALF",  "SCR",    "GATE8",  "GATE16", "CHOP",  "FILT",   "ECHO",   "LOFI",
                                      "LOOPER", "PSTUT+", "PSTUT-", "TALK",  "FLANG",  "PHASER", "APAN",   "RISER",
                                      "DOWN",  "BSPIN",  "STGATE", "OCT+",  "RING",   "FREEZE", "BROLL"};
    return id >= 0 && id < 31 ? n[id] : "";
}

// Pagina BEAT FX (M7 §4, M7.2): titulo "BEAT FX P1|P2" con el ultimo efecto pulsado (o "-"), rejilla 4x4 con el pad 1 abajo a la
// izquierda (TODOS los activos en inverso y los pendientes alternando con el parpadeo; la pagina mostrada es la activa, o la
// otra con SHIFT), una linea con quant, latch y wet (el campo con foco, en inverso) y, debajo, la cadena activa. Con el LOOPER
// activo o pendiente la linea de campos pasa a ser compacta y anade la longitud (L...).
inline void drawBeatFx(Ctx& c, const Model& m) {
    const bool p2 = m.bfPage == 2;
    bar(c, p2 ? "BEAT FX P2" : "BEAT FX P1", m.titleRight.empty() ? std::string("-") : m.titleRight);
    constexpr int kLooperId = 16;
    for (int r = 0; r < 4; ++r)
        for (int col = 0; col < 4; ++col) {
            const int pad = (3 - r) * 4 + col;
            const int x = col * 40, y = 12 + r * 12;
            // En la pagina 1 el id de efecto es el pad; en la 2 es 15 + pad (pad 1 = OFF, que nunca esta activo).
            const int id = p2 ? (pad == 0 ? 0 : 15 + pad) : pad;
            const bool on = id > 0 && (m.bfActMask >> id & 1u) != 0;
            const bool pend = id > 0 && (m.bfPendMask >> id & 1u) != 0;
            const bool filled = on || (pend && m.bfBlink);
            c.fb.drawRect(x, y, 41, 13, c.ink);
            if (filled) c.fb.fillRect(x, y, 41, 13, c.ink);
            const std::string t = p2 ? beatFxLcdName2(pad) : beatFxLcdName(pad);
            c.fb.drawText(x + (41 - Framebuffer::textWidth(t, 1)) / 2, y + 3, t, filled ? c.bg : c.ink, 1);
        }
    int x = 2;
    const bool looper = (m.bfActMask | m.bfPendMask) >> kLooperId & 1u;
    x += seg(c, x, 63, "Q" + val(m, "quant"), focused(m, "quant"));  // la caja inversa ocupa las filas 62..70
    x += seg(c, x, 63, (looper ? "LT " : "LATCH ") + val(m, "latch"), focused(m, "latch"));
    x += seg(c, x, 63, "W" + val(m, "wet"), focused(m, "wet"));
    if (looper) seg(c, x, 63, "L" + val(m, "len"), focused(m, "len"));
    if (!m.bfChain.empty()) c.fb.drawText(2, 72, mk2playui::fitText(m.bfChain, 1, 156), c.ink, 1);
}

// Logo TIMBLESS con su esquina superior izquierda en (x0, y0). `limit` = pixeles visibles segun el orden de aparicion
// (logo::revealRank); < 0 = todos.
inline void drawLogo(Framebuffer& fb, int x0, int y0, Rgb col, int limit = -1) {
    const std::vector<int>& rank = logo::revealRank();
    for (int y = 0; y < logo::kH; ++y)
        for (int x = 0; x < logo::kW; ++x) {
            if (!logo::on(x, y)) continue;
            if (limit >= 0 && rank[static_cast<size_t>(y * logo::kW + x)] >= limit) continue;
            fb.setPixel(x0 + x, y0 + y, col);
        }
}

inline void centerText(Ctx& c, int y, const std::string& t) {
    c.fb.drawText((160 - Framebuffer::textWidth(t, 1)) / 2, y, t, c.ink, 1);
}

// Creditos: logo centrado, "@timbless98" y "github T1mBless". Cualquier boton vuelve.
inline void drawAbout(Ctx& c) {
    c.fb.drawRect(0, 0, 160, 80, c.ink);
    drawLogo(c.fb, (160 - logo::kW) / 2, 8, c.ink);
    centerText(c, 30, "POR YIMER SANABRIA");
    centerText(c, 42, "@timbless98");
    centerText(c, 52, "github T1mBless");
    centerText(c, 66, "CUALQUIER BOTON = VOLVER");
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
    if (m.about) {
        detail::drawAbout(c);
        return;
    }
    if (m.modeMenu) detail::drawMenu(c, m);
    else if (m.mode == Mode::Main) detail::drawMain(c, m);
    else if (m.mode == Mode::PadMute) detail::drawPadMute(c, m);
    else if (m.mode == Mode::Browse) detail::drawBrowse(c, m);
    else if (m.mode == Mode::SampleEdit && !m.fields.empty()) detail::drawSample(c, m);
    else if (m.mode == Mode::RecIn && !m.fields.empty()) detail::drawRecIn(c, m);
    else if (m.mode == Mode::SeqEdit && !m.fields.empty()) detail::drawSeq(c, m);
    else if (m.mode == Mode::StepSeq && !m.fields.empty()) detail::drawStep(c, m);
    else if (m.mode == Mode::NextSeq && !m.fields.empty()) detail::drawNextSeq(c, m);
    else if (m.mode == Mode::Song && !m.fields.empty()) detail::drawSong(c, m);
    else if (m.mode == Mode::Mixer && !m.fields.empty()) detail::drawMixer(c, m);
    else if (m.mode == Mode::Fx && !m.fields.empty()) detail::drawFx(c, m);
    else if (m.mode == Mode::BeatFx) detail::drawBeatFx(c, m);
    else if (!m.fields.empty()) detail::drawList(c, m);
    else detail::drawStub(c, m);
    detail::message(c, m.message);
}

// Arranque (al conectar el MK2): el logo se enciende pixel a pixel con progreso 0..1000 (permille), centrado, y a partir del 70 %
// aparece "MK2 GROOVEBOX" debajo.
inline void drawIntro(Framebuffer& fb, int pal, int permille) {
    const Palette p = palette(pal);
    fb.clear(p.bg);
    const int lit = logo::litCount();
    const int shown = std::min(std::max(permille, 0), 1000) * lit / 1000;
    detail::drawLogo(fb, (160 - logo::kW) / 2, 26, p.ink, shown);
    if (permille >= 700) {
        const char* t = "MK2 GROOVEBOX";
        fb.drawText((160 - Framebuffer::textWidth(t, 1)) / 2, 44, t, p.ink, 1);
    }
}

// Salvapantallas del LCD: el logo rebota 1 px por paso (DVD). Cada rebote alterna normal / invertido; en una esquina parpadea
// (`blink` pasos restantes, alternando el inverso en cada paso). `step` es puro y determinista (se prueba sin dispositivo).
struct SaverState {
    static constexpr int kMaxX = 160 - logo::kW;
    static constexpr int kMaxY = 80 - logo::kH;
    int x = 20, y = 10, dx = 1, dy = 1;
    bool inverted = false;
    int blink = 0;  // pasos de parpadeo que quedan
    void step() {
        x += dx;
        y += dy;
        bool bx = false, by = false;
        if (x <= 0) { x = 0; dx = 1; bx = true; }
        if (x >= kMaxX) { x = kMaxX; dx = -1; bx = true; }
        if (y <= 0) { y = 0; dy = 1; by = true; }
        if (y >= kMaxY) { y = kMaxY; dy = -1; by = true; }
        if (bx || by) inverted = !inverted;
        if (bx && by) blink = 16;
        else if (blink > 0) --blink;
        if (blink > 0 && !(bx && by)) inverted = !inverted;  // durante el parpadeo alterna en cada paso
    }
};

inline void drawSaver(Framebuffer& fb, int pal, const SaverState& s) {
    const Palette p = palette(pal);
    const Rgb bg = s.inverted ? p.ink : p.bg;
    const Rgb ink = s.inverted ? p.bg : p.ink;
    fb.clear(bg);
    detail::drawLogo(fb, s.x, s.y, ink);
}

inline void drawSplash(Framebuffer& fb, int pal) {
    const Palette p = palette(pal);
    fb.clear(p.bg);
    const char* t = "MK2 PLAY";
    fb.drawText((160 - Framebuffer::textWidth(t, 3)) / 2, 28, t, p.ink, 3);
    fb.drawRect(0, 0, 160, 80, p.ink);
}

}  // namespace mk2::app::lcdc
