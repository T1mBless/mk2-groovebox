import io
import os
import sys

from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from mk2 import lcd, protocol as P  # noqa: E402

SIZES = [(60, 60), (60, 20), (60, 60), (60, 20), (40, 60), (40, 20)]


def test_render_produces_six_valid_chunks():
    for img in (lcd.render_text("HOLA MK2"), lcd.render_pattern("chunks"),
                lcd.render_pattern("grid"), lcd.render_pattern("ramp")):
        assert img.size == (160, 80)
        msgs = lcd.build_lcd_messages(img)
        assert len(msgs) == 6
        for m, size, (x1, y1, _, _) in zip(msgs, SIZES, P.LCD_CHUNKS):
            assert m[:5] == P.HDR_LCD and m[-1] == 0xF7
            assert all(b < 0x80 for b in m[1:-1])
            info = P.parse_lcd_msg(m)
            assert info.variants[0] == "clean"
            assert (info.x, info.y) == (x1, y1)
            assert info.png_signature_ok and info.png_len_matches
            im = Image.open(io.BytesIO(info.png))
            assert im.size == size and im.mode == "RGB"


def test_chunks_reassemble():
    img = lcd.render_pattern("chunks")
    out = Image.new("RGB", (160, 80))
    for m in lcd.build_lcd_messages(img):
        info = P.parse_lcd_msg(m)
        out.paste(Image.open(io.BytesIO(info.png)), (info.x, info.y))
    assert out.tobytes() == img.tobytes()


def test_limit_png_sizes_and_validity():
    for t in (4000, 5500, 8000, 9500, 12000):
        png, s = lcd.make_limit_png(t)
        assert abs(s - t) <= 60
        m = P.lcd_chunk_msg(0, 0, png)
        assert len(m) == s and all(b < 0x80 for b in m[1:-1])
        info = P.parse_lcd_msg(m)
        im = Image.open(io.BytesIO(info.png))
        im.load()
        assert im.size == (60, 60) and info.png_len_matches


def test_tile_msg_parse():
    m = lcd.tile_msg(70, 30, 20, 20, (0, 255, 0), "2")
    info = P.parse_lcd_msg(m)
    assert (info.x, info.y) == (70, 30)
    assert info.png_signature_ok and info.png_len_matches and "clean" in info.variants
    im = Image.open(io.BytesIO(info.png))
    assert im.size == (20, 20)
    assert im.getpixel((0, 0)) == (255, 255, 255)  # borde blanco
    assert im.getpixel((2, 2)) == (0, 255, 0)
    assert lcd.tile_warnings(50, 50, 20, 20) == [] and len(lcd.tile_warnings(150, 75, 20, 20)) == 2
