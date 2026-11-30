import os
import random
import sys

import pytest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from mk2 import protocol as P  # noqa: E402


def test_pack7_vector():
    png = bytes.fromhex("89504E470D0A1A0A")
    assert P.pack7(png) == bytes.fromhex("01 09 50 4E 47 0D 0A 1A 00 0A")


def test_pack7_roundtrip_random():
    rng = random.Random(1234)
    for _ in range(300):
        data = bytes(rng.randrange(256) for _ in range(rng.randrange(0, 200)))
        packed = P.pack7(data)
        assert all(b < 0x80 for b in packed)
        assert len(packed) == len(data) + -(-len(data) // 7)
        assert P.unpack7(packed) == data


def test_len7():
    assert P.len7(0x40) == b"\x00\x40"
    assert P.len7(1151) == b"\x08\x7f"
    assert P.len7(16383) == b"\x7f\x7f"
    with pytest.raises(ValueError):
        P.len7(16384)


def test_pad_msg_exact():
    assert P.pad_color_msg(0, 127, 0, 0) == bytes.fromhex("F0 47 47 4A 65 00 04 00 7F 00 00 F7")
    with pytest.raises(ValueError):
        P.pad_color_msg(16, 0, 0, 0)
    with pytest.raises(ValueError):
        P.pad_color_msg(0, 128, 0, 0)


def test_bulk_msg():
    m = P.pad_colors_msg([(i, i, 2 * i, 127 - i) for i in range(16)])
    assert m[:7] == bytes.fromhex("F0 47 47 4A 65 00 40")
    assert m[-1] == 0xF7
    body = m[7:-1]
    assert len(body) == 64
    blocks = [tuple(body[i:i + 4]) for i in range(0, 64, 4)]
    assert len(blocks) == 16 and blocks[3] == (3, 3, 6, 124)
    assert P.parse_pad_rgb_msg(m) == blocks


def test_lcd_meta_and_length_vectors():
    meta = P.lcd_meta(0, 0, 1000)
    assert len(meta) == 7
    assert P.pack7(meta + bytes(1000))[:8] == bytes.fromhex("20 20 00 00 00 00 68 03")
    assert P.len7(1151) == bytes.fromhex("08 7F")


def _png_of_packed_len(e: int) -> bytes:
    """PNG ficticio (bytes < 0x80) cuyo pack7 mide exactamente e."""
    for p in range(1, 3000):
        if p + -(-p // 7) == e:
            return bytes(p)
    raise AssertionError


def test_clean_vs_bcrowe():
    for e in range(8, 700):
        png = _png_of_packed_len(e) if e % 8 != 1 else None
        if png is None:
            continue
        assert len(P.pack7(png)) == e
        clean = P.len7(len(P.pack7(P.lcd_meta(0, 0, len(png)) + png)))
        bc = P.bcrowe_len_bytes(png)
        if e % 128 < 120:
            assert clean == bc, e
        else:
            assert clean != bc, e


def test_bcrowe_example_1143():
    assert P.bcrowe_len_from_e(1143) == bytes.fromhex("08 7F")


def test_lcd_chunk_all_7bit_and_parse():
    png = bytes(random.Random(5).randrange(256) for _ in range(1000))
    m = P.lcd_chunk_msg(60, 0, png)
    assert all(b < 0x80 for b in m[1:-1])
    info = P.parse_lcd_msg(m)
    assert info.png == png and info.x == 60 and info.y == 0
    assert info.png_len_matches and "clean" in info.variants


def test_check_7bit_rejects():
    with pytest.raises(ValueError):
        P.check_7bit(bytes([0xF0, 0x80, 0xF7]))


def test_decode_button_vs_pad_by_channel():
    b = P.decode_bytes(bytes([0x90, 36, 127]))   # canal 1 -> BANK_BF
    assert (b.kind, b.name, b.pressed) == ("BUTTON", "BANK_BF", True)
    p = P.decode_bytes(bytes([0x99, 36, 100]))   # canal 10 -> pad 1
    assert (p.kind, p.pad, p.pressed, p.value) == ("PAD", 1, True, 100)
    assert P.decode_bytes(bytes([0x80, 82, 0])).pressed is False
    assert P.decode_bytes(bytes([0x99, 82, 0])).pressed is False  # note_on vel 0
    assert P.decode_bytes(bytes([0x99, 82, 64])).pad == 3


def test_decode_jog():
    assert P.decode_bytes(bytes([0xB0, 100, 1])).delta == 1
    assert P.decode_bytes(bytes([0xB0, 100, 127])).delta == -1
    assert P.decode_bytes(bytes([0xB0, 100, 3])).delta == 3
    assert P.decode_bytes(bytes([0xB0, 100, 125])).delta == -3


def test_decode_strip_pressure_unknown():
    s = P.decode_bytes(bytes([0xB0, 33, 77]))
    assert (s.kind, s.value) == ("STRIP", 77)
    pp = P.decode_bytes(bytes([0xA9, 37, 50]))
    assert (pp.kind, pp.pad, pp.type) == ("PAD_PRESSURE", 0, "polytouch")
    cp = P.decode_bytes(bytes([0xD9, 50]))
    assert (cp.kind, cp.type, cp.value) == ("CHANNEL_PRESSURE", "aftertouch", 50)
    u = P.decode_bytes(bytes([0xB0, 20, 64]))    # CC no mapeado
    assert (u.kind, u.channel, u.number, u.value) == ("UNKNOWN", 1, 20, 64)
    assert P.decode_bytes(bytes([0x91, 36, 100])).kind == "UNKNOWN"   # canal 2
    assert P.decode_bytes(bytes([0x90, 1, 100])).kind == "UNKNOWN"    # nota no mapeada
    assert P.decode_bytes(bytes([0x99, 1, 100])).kind == "UNKNOWN"


def test_tables():
    assert len(P.PAD_NOTES) == 16 and len(set(P.PAD_NOTES)) == 16
    assert sorted(i for row in P.PAD_LAYOUT for i in row) == list(range(16))
    assert len(P.BUTTONS) == 41


def test_strip_lsb_and_tracker():
    lsb = P.decode_bytes(bytes([0xB0, 34, 115]))
    assert (lsb.kind, lsb.name, lsb.value) == ("STRIP_LSB", "TOUCH_STRIP_LSB", 115)
    tr = P.StripTracker()
    seq = [(33, 127), (34, 127), (33, 126), (34, 115), (33, 125), (34, 34)]
    got = [tr.feed(P.decode_bytes(bytes([0xB0, c, v]))) for c, v in seq]
    assert got == [None, 16383, None, 16243, None, 16034]
    assert P.StripTracker().feed(lsb) == 115  # LSB sin MSB previo: msb=0
