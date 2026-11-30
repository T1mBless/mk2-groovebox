"""Protocolo del Akai MPC Studio MK2 (ingeniería inversa, SIN CONFIRMAR).

Módulo puro: no hace I/O MIDI. Todas las funciones de mensaje devuelven el
SysEx completo (F0 ... F7) como ``bytes``. Para enviarlo con mido hay que
quitar el marco: ``mido.Message('sysex', data=msg[1:-1])``.
"""
from __future__ import annotations

from dataclasses import dataclass
from typing import Iterable, Optional

# ---------------------------------------------------------------------------
# Constantes
# ---------------------------------------------------------------------------
SYSEX_START = 0xF0
SYSEX_END = 0xF7

CH_BUTTONS = 0  # canal 1 (mido channel 0)
CH_PADS = 9     # canal 10 (mido channel 9)

# Cabeceras SysEx
HDR_PAD_RGB = bytes([0xF0, 0x47, 0x47, 0x4A, 0x65])
HDR_LCD = bytes([0xF0, 0x47, 0x7F, 0x4A, 0x04])

# Botones: nota (canal 1) -> nombre. El LED usa el CC con el mismo número.
BUTTONS: dict[int, str] = {
    0: "TOUCH_STRIP_BTN", 4: "PAD_MUTE", 9: "ERASE", 11: "NOTE_REPEAT",
    12: "QUANTIZE", 13: "TRACK_SELECT", 14: "PROGRAM_SELECT", 15: "TC_ON_OFF",
    33: "SAMPLE_START", 34: "SAMPLE_END", 35: "BANK_AE", 36: "BANK_BF",
    37: "BANK_CG", 38: "BANK_DH", 39: "FULL_LEVEL", 40: "LEVEL_16",
    42: "SAMPLE_SELECT", 49: "SHIFT", 50: "BROWSE", 52: "MAIN",
    53: "TAP_TEMPO", 54: "PLUS", 55: "MINUS", 66: "ZOOM", 67: "UNDO",
    68: "NUDGE_LEFT", 69: "NUDGE_RIGHT", 70: "LOCATE", 71: "SEEK_BACK",
    72: "SEEK_FWD", 73: "RECORD", 75: "AUTOMATION_RW", 78: "TOUCH_STRIP_TOUCH",
    79: "TUNE", 80: "OVERDUB", 81: "STOP", 82: "PLAY", 83: "PLAY_START",
    111: "JOG_PRESS", 114: "MODE", 122: "COPY",
}

CC_JOG = 100
CC_STRIP = 33       # MSB (0-127) de la posición del strip
CC_STRIP_LSB = 34   # LSB (0-127), llega justo después del MSB
STRIP_MAX = 16383   # posición de 14 bits: (msb << 7) | lsb
# LEDs del touch strip
STRIP_LED_CCS: tuple[int, ...] = tuple(range(57, 66))          # 9 LEDs
NOTE_REPEAT_LED_CCS: tuple[int, ...] = tuple(range(103, 111))  # 1/4 ... 1/32T
NOTE_REPEAT_LED_NAMES = ("1/4", "1/4T", "1/8", "1/8T", "1/16", "1/16T", "1/32", "1/32T")

# Pads: nota (canal 10) -> índice 0..15
PAD_NOTES: tuple[int, ...] = (37, 36, 42, 82, 40, 38, 46, 44, 48, 47, 45, 43, 49, 55, 51, 53)
PAD_NOTE_TO_INDEX: dict[int, int] = {n: i for i, n in enumerate(PAD_NOTES)}
# Disposición física (arriba -> abajo); índice 0 = abajo-izquierda (sin confirmar)
PAD_LAYOUT: tuple[tuple[int, ...], ...] = ((12, 13, 14, 15), (8, 9, 10, 11), (4, 5, 6, 7), (0, 1, 2, 3))

# LCD
LCD_WIDTH, LCD_HEIGHT = 160, 80
# (x1, y1, x2, y2), en el orden de envío (hipótesis "clean")
LCD_CHUNKS: tuple[tuple[int, int, int, int], ...] = (
    (0, 0, 60, 60), (0, 60, 60, 80),
    (60, 0, 120, 60), (60, 60, 120, 80),
    (120, 0, 160, 60), (120, 60, 160, 80),
)
LCD_META_CMD = 0x20


# ---------------------------------------------------------------------------
# Utilidades de bajo nivel
# ---------------------------------------------------------------------------
def len7(n: int) -> bytes:
    """Campo de longitud Akai: 2 bytes de 7 bits big-endian."""
    if not 0 <= n < 1 << 14:
        raise ValueError(f"longitud fuera de rango: {n}")
    return bytes([(n >> 7) & 0x7F, n & 0x7F])


def pack7(data: bytes) -> bytes:
    """Empaqueta en 7 bits: por cada grupo de 7 bytes, byte de control + grupo.

    Bit j del control = 1 si el byte j del grupo era >= 128 (se guarda & 0x7F).
    Longitud resultante = P + ceil(P/7).
    """
    out = bytearray()
    for i in range(0, len(data), 7):
        group = data[i:i + 7]
        ctrl = 0
        for j, b in enumerate(group):
            if b & 0x80:
                ctrl |= 1 << j
        out.append(ctrl)
        out.extend(b & 0x7F for b in group)
    return bytes(out)


def unpack7(data: bytes) -> bytes:
    """Inverso de :func:`pack7`."""
    out = bytearray()
    for i in range(0, len(data), 8):
        ctrl = data[i]
        for j, b in enumerate(data[i + 1:i + 8]):
            out.append(b | (0x80 if ctrl & (1 << j) else 0))
    return bytes(out)


def check_7bit(msg: bytes) -> bytes:
    """Verifica el marco F0..F7 y que todo lo de en medio sea < 0x80."""
    if len(msg) < 2 or msg[0] != SYSEX_START or msg[-1] != SYSEX_END:
        raise ValueError("el mensaje debe empezar en F0 y acabar en F7")
    bad = [i for i, b in enumerate(msg[1:-1], 1) if b >= 0x80]
    if bad:
        raise ValueError(f"bytes >= 0x80 dentro del SysEx en posiciones {bad[:5]}")
    return msg


# ---------------------------------------------------------------------------
# RGB de pads
# ---------------------------------------------------------------------------
def _check_pad_rgb(pad: int, r: int, g: int, b: int) -> None:
    if not 0 <= pad <= 15:
        raise ValueError(f"pad fuera de rango 0..15: {pad}")
    for c in (r, g, b):
        if not 0 <= c <= 127:
            raise ValueError(f"componente RGB fuera de rango 0..127: {c}")


def pad_color_msg(pad: int, r: int, g: int, b: int) -> bytes:
    """F0 47 47 4A 65 00 04 <pad> R G B F7."""
    _check_pad_rgb(pad, r, g, b)
    return check_7bit(HDR_PAD_RGB + len7(4) + bytes([pad, r, g, b]) + bytes([SYSEX_END]))


def pad_colors_msg(colors: Iterable[tuple[int, int, int, int]]) -> bytes:
    """RGB masivo: cabecera + len7(4*k) + k bloques [pad R G B] + F7."""
    items = list(colors)
    body = bytearray()
    for pad, r, g, b in items:
        _check_pad_rgb(pad, r, g, b)
        body += bytes([pad, r, g, b])
    return check_7bit(HDR_PAD_RGB + len7(4 * len(items)) + bytes(body) + bytes([SYSEX_END]))


# ---------------------------------------------------------------------------
# LCD
# ---------------------------------------------------------------------------
def lcd_meta(x1: int, y1: int, png_len: int) -> bytes:
    """Meta de 7 bytes: [0x20, x1, 0, y1, 0, P&0xFF, P>>8]."""
    return bytes([LCD_META_CMD, x1, 0x00, y1, 0x00, png_len & 0xFF, (png_len >> 8) & 0xFF])


def bcrowe_len_bytes(png: bytes) -> bytes:
    """Bytes de longitud de la variante 'bcrowe' (POC original).

    E = len(pack7(png)); M = floor(E/128)*128 - 8; v = E + 16 + M; [v>>8, v&0xFF].
    Coincide con 'clean' salvo si E % 128 está en [120, 127] (ahí el byte bajo
    sale >= 0x80, es decir, un SysEx inválido).
    """
    e = len(pack7(png))
    return bcrowe_len_from_e(e)


def bcrowe_len_from_e(e: int) -> bytes:
    m = (e // 128) * 128 - 8
    v = e + 16 + m
    return bytes([(v >> 8) & 0xFF, v & 0xFF])


def lcd_chunk_msg(x1: int, y1: int, png: bytes, variant: str = "clean") -> bytes:
    """SysEx de un trozo del LCD: F0 47 7F 4A 04 + len + pack7(meta+png) + F7."""
    if variant not in ("clean", "bcrowe"):
        raise ValueError(f"variante desconocida: {variant}")
    body = pack7(lcd_meta(x1, y1, len(png)) + png)
    if variant == "clean":
        length = len7(len(body))
    else:
        length = bcrowe_len_from_e(len(pack7(png)))
    msg = HDR_LCD + length + body + bytes([SYSEX_END])
    if variant == "clean":
        check_7bit(msg)  # bcrowe puede producir bytes >=0x80: se deja pasar para compararlo
    return msg


@dataclass
class LcdInfo:
    declared_clean: int       # longitud leída como 2x7 bits
    declared_bcrowe: int      # longitud leída como [v>>8, v&0xFF]
    actual: int               # bytes reales entre la longitud y F7
    unpacked: bytes
    x: int
    y: int
    png_len_meta: int
    png: bytes
    png_signature_ok: bool
    png_len_matches: bool
    variants: list[str]       # variantes cuya longitud cuadra


PNG_SIGNATURE = bytes([0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A])


def is_lcd_msg(msg: bytes) -> bool:
    return msg[:5] == HDR_LCD


def parse_lcd_msg(msg: bytes) -> LcdInfo:
    """Decodifica un SysEx de LCD (para validar capturas reales)."""
    if not is_lcd_msg(msg) or len(msg) < 8 or msg[-1] != SYSEX_END:
        raise ValueError("no es un SysEx de LCD válido")
    b1, b2 = msg[5], msg[6]
    body = msg[7:-1]
    un = unpack7(body)
    if len(un) < 7:
        raise ValueError("cuerpo demasiado corto para contener el meta")
    p = un[5] | (un[6] << 8)
    png = un[7:]
    variants = []
    if ((b1 << 7) | b2) == len(body):
        variants.append("clean")
    if bytes([b1, b2]) == bcrowe_len_from_e(len(pack7(png))):
        variants.append("bcrowe")
    return LcdInfo(
        declared_clean=(b1 << 7) | b2, declared_bcrowe=(b1 << 8) | b2, actual=len(body),
        unpacked=un, x=un[1], y=un[3], png_len_meta=p, png=png,
        png_signature_ok=png[:8] == PNG_SIGNATURE, png_len_matches=(p == len(png)),
        variants=variants,
    )


def parse_pad_rgb_msg(msg: bytes) -> Optional[list[tuple[int, int, int, int]]]:
    """Decodifica RGB de pads (individual o masivo); None si no lo es."""
    if msg[:5] != HDR_PAD_RGB or msg[-1:] != bytes([SYSEX_END]) or len(msg) < 8:
        return None
    n = (msg[5] << 7) | msg[6]
    data = msg[7:-1]
    if n != len(data) or n % 4:
        return None
    return [tuple(data[i:i + 4]) for i in range(0, n, 4)]  # type: ignore[misc]


def split_syx(blob: bytes) -> list[bytes]:
    """Divide un volcado .syx en mensajes F0..F7."""
    msgs, start = [], None
    for i, b in enumerate(blob):
        if b == SYSEX_START:
            start = i
        elif b == SYSEX_END and start is not None:
            msgs.append(blob[start:i + 1])
            start = None
    return msgs


# ---------------------------------------------------------------------------
# Salida de LEDs (mensajes MIDI cortos, devueltos como bytes)
# ---------------------------------------------------------------------------
def button_led_msg(button_note: int, value: int) -> bytes:
    """CC canal 1, control = nota del botón; 0 apagado, 1 tenue, 2 encendido (bicolor hasta 4)."""
    return bytes([0xB0 | CH_BUTTONS, button_note & 0x7F, value & 0x7F])


# ---------------------------------------------------------------------------
# Decodificador de entrada
# ---------------------------------------------------------------------------
@dataclass
class Event:
    kind: str                  # BUTTON, PAD, PAD_PRESSURE, CHANNEL_PRESSURE, JOG, STRIP, SYSEX, UNKNOWN
    type: str                  # tipo MIDI (note_on, note_off, control_change, polytouch, aftertouch, ...)
    channel: Optional[int]     # 1..16 (None si no aplica)
    number: Optional[int]      # nota / CC
    value: Optional[int]       # velocity / valor / presión
    name: str = ""             # nombre del botón, "PAD 3", "JOG", ...
    pressed: Optional[bool] = None   # botones y pads: pulsado / soltado
    pad: Optional[int] = None        # índice de pad 0..15
    delta: Optional[int] = None      # jog: +1 / -1 (relativo)


def jog_delta(v: int) -> int:
    """Relativo en complemento a dos de 7 bits: v<64 -> +v, si no v-128."""
    return v if v < 64 else v - 128


class StripTracker:
    """Une MSB (CC 33) y LSB (CC 34) del touch strip en una posición de 14 bits."""

    def __init__(self) -> None:
        self._msb = 0

    def feed(self, ev: Event) -> Optional[int]:
        """Devuelve (msb<<7)|lsb al llegar el LSB; None en otro caso."""
        if ev.kind == "STRIP" and ev.value is not None:
            self._msb = ev.value
        elif ev.kind == "STRIP_LSB" and ev.value is not None:
            return (self._msb << 7) | ev.value
        return None


def decode_bytes(data: bytes) -> Event:
    """Decodifica un mensaje MIDI crudo. Lo no reconocido sale como UNKNOWN."""
    if not data:
        return Event("UNKNOWN", "empty", None, None, None, "UNKNOWN")
    st = data[0]
    if st == SYSEX_START:
        return Event("SYSEX", "sysex", None, None, len(data), "SYSEX")
    if st < 0x80 or st >= 0xF0:
        return Event("UNKNOWN", f"system_0x{st:02X}", None, data[1] if len(data) > 1 else None,
                     data[2] if len(data) > 2 else None, "UNKNOWN")
    kind_nibble, ch = st & 0xF0, st & 0x0F
    d1 = data[1] if len(data) > 1 else 0
    d2 = data[2] if len(data) > 2 else 0
    chn = ch + 1

    def unknown(t: str, number: Optional[int], value: Optional[int]) -> Event:
        return Event("UNKNOWN", t, chn, number, value, "UNKNOWN")

    if kind_nibble in (0x80, 0x90):
        t = "note_off" if kind_nibble == 0x80 else "note_on"
        pressed = kind_nibble == 0x90 and d2 > 0
        if ch == CH_BUTTONS and d1 in BUTTONS:
            return Event("BUTTON", t, chn, d1, d2, BUTTONS[d1], pressed=pressed)
        if ch == CH_PADS and d1 in PAD_NOTE_TO_INDEX:
            idx = PAD_NOTE_TO_INDEX[d1]
            return Event("PAD", t, chn, d1, d2, f"PAD {idx}", pressed=pressed, pad=idx)
        return unknown(t, d1, d2)
    if kind_nibble == 0xB0:
        if ch == CH_BUTTONS and d1 == CC_JOG:
            return Event("JOG", "control_change", chn, d1, d2, "JOG", delta=jog_delta(d2))
        if ch == CH_BUTTONS and d1 == CC_STRIP:
            return Event("STRIP", "control_change", chn, d1, d2, "TOUCH_STRIP")
        if ch == CH_BUTTONS and d1 == CC_STRIP_LSB:
            return Event("STRIP_LSB", "control_change", chn, d1, d2, "TOUCH_STRIP_LSB")
        return unknown("control_change", d1, d2)
    if kind_nibble == 0xA0:  # aftertouch polifónico
        if ch == CH_PADS and d1 in PAD_NOTE_TO_INDEX:
            idx = PAD_NOTE_TO_INDEX[d1]
            return Event("PAD_PRESSURE", "polytouch", chn, d1, d2, f"PAD {idx}", pad=idx)
        return unknown("polytouch", d1, d2)
    if kind_nibble == 0xD0:  # aftertouch de canal
        if ch == CH_PADS:
            return Event("CHANNEL_PRESSURE", "aftertouch", chn, None, d1, "CHANNEL_PRESSURE")
        return unknown("aftertouch", None, d1)
    if kind_nibble == 0xE0:
        return unknown("pitchwheel", None, (d2 << 7) | d1)
    if kind_nibble == 0xC0:
        return unknown("program_change", d1, None)
    return unknown(f"status_0x{st:02X}", d1, d2)
