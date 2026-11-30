"""Render del LCD 160x80 con Pillow, troceado en PNG y construcción de SysEx."""
from __future__ import annotations

import io
from typing import Optional

from PIL import Image, ImageDraw, ImageFont

from .protocol import LCD_CHUNKS, LCD_HEIGHT, LCD_WIDTH, lcd_chunk_msg

SIZE = (LCD_WIDTH, LCD_HEIGHT)


def _font(size: int) -> ImageFont.ImageFont:
    try:
        return ImageFont.load_default(size=size)  # Pillow >= 10.1: fuente escalable
    except TypeError:  # pragma: no cover
        return ImageFont.load_default()


def render_text(text: str) -> Image.Image:
    """Texto grande centrado, ajustando el tamaño para que quepa."""
    img = Image.new("RGB", SIZE, (0, 0, 0))
    d = ImageDraw.Draw(img)
    for size in range(40, 5, -2):
        f = _font(size)
        l, t, r, b = d.textbbox((0, 0), text, font=f)
        if r - l <= LCD_WIDTH - 8 and b - t <= LCD_HEIGHT - 8:
            break
    x = (LCD_WIDTH - (r - l)) // 2 - l
    y = (LCD_HEIGHT - (b - t)) // 2 - t
    d.text((x, y), text, font=f, fill=(255, 255, 255))
    return img


def render_pattern(name: str) -> Image.Image:
    img = Image.new("RGB", SIZE, (0, 0, 0))
    d = ImageDraw.Draw(img)
    if name == "grid":
        for x in range(0, LCD_WIDTH, 10):
            d.line([(x, 0), (x, LCD_HEIGHT - 1)], fill=(90, 90, 90) if x % 20 else (200, 200, 200))
        for y in range(0, LCD_HEIGHT, 10):
            d.line([(0, y), (LCD_WIDTH - 1, y)], fill=(90, 90, 90) if y % 20 else (200, 200, 200))
        d.rectangle([0, 0, LCD_WIDTH - 1, LCD_HEIGHT - 1], outline=(255, 0, 0))
    elif name == "ramp":
        for x in range(LCD_WIDTH):
            v = round(x * 255 / (LCD_WIDTH - 1))
            d.line([(x, 0), (x, 26)], fill=(v, 0, 0))
            d.line([(x, 27), (x, 52)], fill=(0, v, 0))
            d.line([(x, 53), (x, LCD_HEIGHT - 1)], fill=(0, 0, v))
    elif name == "chunks":
        colors = [(220, 40, 40), (40, 200, 40), (50, 80, 230),
                  (230, 200, 30), (200, 50, 200), (40, 200, 200)]
        f = _font(16)
        for i, (x1, y1, x2, y2) in enumerate(LCD_CHUNKS):
            d.rectangle([x1, y1, x2 - 1, y2 - 1], fill=colors[i], outline=(255, 255, 255))
            d.text((x1 + 4, y1 + 2), str(i + 1), font=f, fill=(0, 0, 0))
    else:
        raise ValueError(f"patrón desconocido: {name}")
    return img


def load_image(path: str) -> Image.Image:
    img = Image.open(path).convert("RGB")
    if img.size != SIZE:
        img = img.resize(SIZE, Image.LANCZOS)
    return img


def split_chunks(img: Image.Image) -> list[tuple[int, int, bytes]]:
    """Devuelve [(x1, y1, png_bytes)] en el orden de envío; PNG RGB 8 bits."""
    if img.size != SIZE:
        raise ValueError(f"la imagen debe ser {SIZE}, es {img.size}")
    img = img.convert("RGB")
    out = []
    for x1, y1, x2, y2 in LCD_CHUNKS:
        buf = io.BytesIO()
        img.crop((x1, y1, x2, y2)).save(buf, format="PNG")
        out.append((x1, y1, buf.getvalue()))
    return out


def build_lcd_messages(img: Image.Image, variant: str = "clean") -> list[bytes]:
    return [lcd_chunk_msg(x, y, png, variant) for x, y, png in split_chunks(img)]


def render(text: Optional[str] = None, image: Optional[str] = None,
           pattern: Optional[str] = None) -> Image.Image:
    """Prioridad: imagen > patrón > texto."""
    if image:
        return load_image(image)
    if pattern:
        return render_pattern(pattern)
    return render_text(text or "HOLA MK2")


# ---------------------------------------------------------------------------
# Experimentos: límite de tamaño de SysEx y tiles arbitrarios
# ---------------------------------------------------------------------------
import random  # noqa: E402
import struct  # noqa: E402
import zlib  # noqa: E402

from .protocol import lcd_meta, pack7  # noqa: E402,F401

TILE = (60, 60)
STRIP_H = 22


def png_bytes(img: Image.Image, level: int = 6) -> bytes:
    buf = io.BytesIO()
    img.save(buf, format="PNG", compress_level=level)
    return buf.getvalue()


def sysex_len_for_png(png_len: int) -> int:
    """Tamaño total (F0..F7) del SysEx de LCD clean para un PNG de png_len bytes."""
    n = 7 + png_len
    return 5 + 2 + (n + -(-n // 7)) + 1


def black_png(w: int = 60, h: int = 60) -> bytes:
    return png_bytes(Image.new("RGB", (w, h), (0, 0, 0)), 9)


def _fit_text(d: ImageDraw.ImageDraw, text: str, max_w: int, max_h: int, start: int) -> tuple[ImageFont.ImageFont, tuple[int, int, int, int]]:
    for size in range(start, 5, -1):
        f = _font(size)
        bb = d.textbbox((0, 0), text, font=f)
        if bb[2] - bb[0] <= max_w and bb[3] - bb[1] <= max_h:
            break
    return f, bb


def limit_image(t: int, noise_pixels: int) -> Image.Image:
    """60x60: franja sólida con el número T arriba; ruido pseudoaleatorio debajo."""
    w, h = TILE
    img = Image.new("RGB", TILE, (0, 0, 0))
    d = ImageDraw.Draw(img)
    d.rectangle([0, 0, w - 1, STRIP_H - 1], fill=(0, 0, 160))
    f, bb = _fit_text(d, str(t), w - 2, STRIP_H - 2, 20)
    d.text(((w - (bb[2] - bb[0])) // 2 - bb[0], (STRIP_H - (bb[3] - bb[1])) // 2 - bb[1]),
           str(t), font=f, fill=(255, 255, 255))
    rng = random.Random(t)
    px = img.load()
    total = w * (h - STRIP_H)
    for i in range(min(noise_pixels, total)):
        px[i % w, STRIP_H + i // w] = (rng.randrange(256), rng.randrange(256), rng.randrange(256))
    return img


def _chunk(tag: bytes, data: bytes) -> bytes:
    return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))


def hybrid_png(img: Image.Image, stored: int) -> bytes:
    """PNG válido cuyo deflate guarda sin comprimir los primeros `stored` bytes
    de las scanlines y comprime (nivel 9) el resto. Permite ajustar el tamaño
    de forma continua entre 'comprimido' y 'nivel 0'."""
    w, h = img.size
    rows = img.convert("RGB").tobytes()
    raw = b"".join(b"\x00" + rows[y * w * 3:(y + 1) * w * 3] for y in range(h))
    stored = max(0, min(stored, len(raw)))
    co0 = zlib.compressobj(0, zlib.DEFLATED, -15)
    part = co0.compress(raw[:stored]) + co0.flush(zlib.Z_FULL_FLUSH) if stored else b""
    co9 = zlib.compressobj(9, zlib.DEFLATED, -15)
    part += co9.compress(raw[stored:]) + co9.flush()
    idat = b"\x78\x01" + part + struct.pack(">I", zlib.adler32(raw))
    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    return (b"\x89PNG\r\n\x1a\n" + _chunk(b"IHDR", ihdr) + _chunk(b"IDAT", idat) + _chunk(b"IEND", b""))


def make_limit_png(t: int, tol: int = 60) -> tuple[bytes, int]:
    """PNG 60x60 con franja 'T' cuyo SysEx (clean) mide T +-tol; devuelve (png, sysex_len).
    1) búsqueda binaria de píxeles de ruido con compress_level=9;
    2) si no se alcanza, se amplía con bytes sin comprimir (hybrid_png).
    Si ni así llega, devuelve el más cercano (el llamador ve la diferencia)."""
    total = TILE[0] * (TILE[1] - STRIP_H)
    lo, hi = 0, total
    while lo < hi:
        mid = (lo + hi) // 2
        if sysex_len_for_png(len(png_bytes(limit_image(t, mid), 9))) < t:
            lo = mid + 1
        else:
            hi = mid
    best = None
    for n in (lo - 1, lo):
        if 0 <= n <= total:
            png = png_bytes(limit_image(t, n), 9)
            s = sysex_len_for_png(len(png))
            if best is None or abs(s - t) < abs(best[1] - t):
                best = (png, s)
    assert best is not None
    if abs(best[1] - t) <= tol:
        return best
    # Fallback: ruido completo y parte de las scanlines sin comprimir
    img = limit_image(t, total)
    nraw = TILE[1] * (1 + TILE[0] * 3)
    lo, hi = 0, nraw
    while lo < hi:
        mid = (lo + hi) // 2
        if sysex_len_for_png(len(hybrid_png(img, mid))) < t:
            lo = mid + 1
        else:
            hi = mid
    cands = [hybrid_png(img, n) for n in (max(lo - 1, 0), lo)]
    png = min(cands, key=lambda p: abs(sysex_len_for_png(len(p)) - t))
    return png, sysex_len_for_png(len(png))


def tile_png(w: int, h: int, color: tuple[int, int, int], label: Optional[str] = None) -> bytes:
    """Color sólido con borde blanco de 1 px y etiqueta opcional centrada."""
    img = Image.new("RGB", (w, h), color)
    d = ImageDraw.Draw(img)
    d.rectangle([0, 0, w - 1, h - 1], outline=(255, 255, 255))
    if label:
        f, bb = _fit_text(d, label, max(w - 4, 1), max(h - 4, 1), 20)
        d.text(((w - (bb[2] - bb[0])) // 2 - bb[0], (h - (bb[3] - bb[1])) // 2 - bb[1]),
               label, font=f, fill=(255, 255, 255))
    return png_bytes(img, 9)


def tile_msg(x: int, y: int, w: int, h: int, color: tuple[int, int, int],
             label: Optional[str] = None) -> bytes:
    from .protocol import lcd_chunk_msg
    return lcd_chunk_msg(x, y, tile_png(w, h, color, label))


def tile_warnings(x: int, y: int, w: int, h: int) -> list[str]:
    out = []
    if x + w > LCD_WIDTH:
        out.append(f"AVISO: X+W={x + w} > {LCD_WIDTH} (se sale por la derecha)")
    if y + h > LCD_HEIGHT:
        out.append(f"AVISO: Y+H={y + h} > {LCD_HEIGHT} (se sale por abajo)")
    return out


# (x, y, w, h, color, qué debería verse)
DEMO_TILES: list[tuple[int, int, int, int, tuple[int, int, int], str]] = [
    (10, 10, 20, 20, (255, 0, 0), "cuadrado ROJO 20x20 arriba a la izquierda"),
    (70, 30, 20, 20, (0, 255, 0), "cuadrado VERDE 20x20 hacia el centro (dentro del trozo 3, fuera de su origen)"),
    (50, 50, 20, 20, (0, 0, 255), "cuadrado AZUL 20x20 cruzando la frontera entre trozos (x=60, y=60)"),
    (0, 0, 160, 10, (255, 255, 0), "franja AMARILLA a todo el ancho arriba"),
    (100, 65, 30, 10, (0, 255, 255), "rectángulo CIAN 30x10 abajo, a la derecha del centro"),
]
