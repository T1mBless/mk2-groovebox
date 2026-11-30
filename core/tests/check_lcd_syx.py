"""Validación cruzada: reconstruye el LCD 160x80 desde un .syx (6 trozos) con Pillow y lo
compara byte a byte con el framebuffer crudo (.rgb) escrito por las pruebas de C++.

Uso: python -I check_lcd_syx.py lcd_test.syx lcd_test.rgb
"""
import io
import sys
from pathlib import Path

TOOLS = Path(__file__).resolve().parents[2] / "tools"
sys.path.insert(0, str(TOOLS))

from PIL import Image  # noqa: E402

from mk2.protocol import LCD_HEIGHT, LCD_WIDTH, parse_lcd_msg, split_syx  # noqa: E402


def main() -> int:
    if len(sys.argv) != 3:
        print("uso: check_lcd_syx.py <archivo.syx> <archivo.rgb>")
        return 2
    syx = Path(sys.argv[1]).read_bytes()
    expected = Path(sys.argv[2]).read_bytes()
    if len(expected) != LCD_WIDTH * LCD_HEIGHT * 3:
        print(f"FALLO: el .rgb mide {len(expected)} bytes, se esperaban {LCD_WIDTH * LCD_HEIGHT * 3}")
        return 1
    msgs = split_syx(syx)
    if len(msgs) != 6:
        print(f"FALLO: {len(msgs)} mensajes en el .syx, se esperaban 6")
        return 1
    canvas = Image.new("RGB", (LCD_WIDTH, LCD_HEIGHT))
    for i, msg in enumerate(msgs):
        info = parse_lcd_msg(msg)
        if not (info.png_signature_ok and info.png_len_matches and "clean" in info.variants):
            print(f"FALLO: trozo {i + 1}: firma/longitud/variante incorrectas ({info.variants})")
            return 1
        img = Image.open(io.BytesIO(info.png))
        img.load()  # decodifica de verdad (valida CRC y zlib)
        canvas.paste(img.convert("RGB"), (info.x, info.y))
        print(f"trozo {i + 1}: {len(msg)} B, PNG {len(info.png)} B, {img.size[0]}x{img.size[1]} en ({info.x},{info.y})")
    got = canvas.tobytes()
    if got == expected:
        print("OK: imagen reconstruida identica pixel a pixel")
        return 0
    for idx in range(0, len(got), 3):
        if got[idx:idx + 3] != expected[idx:idx + 3]:
            p = idx // 3
            print(f"FALLO: primer pixel distinto en x={p % LCD_WIDTH} y={p // LCD_WIDTH}: "
                  f"python={tuple(got[idx:idx + 3])} esperado={tuple(expected[idx:idx + 3])}")
            return 1
    return 1


if __name__ == "__main__":
    sys.exit(main())
