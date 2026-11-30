"""mk2probe: herramienta de validación de hardware para el Akai MPC Studio MK2 (fase 0)."""
from __future__ import annotations

import argparse
import colorsys
import json
import os
import sys
import time
from typing import Any, Optional

from mk2 import lcd as lcdmod
from mk2 import protocol as P

NO_PORT_MSG = (
    "No se pudo usar el MPC Studio MK2.\n"
    "  - Conecta el MK2 por USB.\n"
    "  - CIERRA MPC 2: el software MPC acapara el dispositivo y no deja abrir el puerto.\n"
    "  - Usa `ports` para ver los puertos, o --port <subcadena> para forzar uno."
)


def get_mido() -> Any:
    import mido
    mido.set_backend("mido.backends.rtmidi")
    return mido


# ---------------------------------------------------------------------------
# Puertos
# ---------------------------------------------------------------------------
def classify(name: str) -> str:
    n = name.lower()
    if "mpc studio" in n and "public" in n:
        return "PUBLIC"
    if "mpc studio" in n and "private" in n:
        return "PRIVATE"
    return ""


def pick_port(names: list[str], forced: Optional[str]) -> Optional[str]:
    if forced:
        for n in names:
            if forced.lower() in n.lower():
                return n
        return None
    for n in names:
        if classify(n) == "PUBLIC":
            return n
    return None


def open_in(args: argparse.Namespace) -> Any:
    mido = get_mido()
    try:
        name = pick_port(mido.get_input_names(), args.port)
        if name is None:
            raise OSError("puerto de entrada no encontrado")
        print(f"Entrada: {name}")
        return mido.open_input(name)
    except Exception as e:  # noqa: BLE001
        sys.exit(f"{NO_PORT_MSG}\n  Detalle: {e}")


def open_out(args: argparse.Namespace) -> Any:
    mido = get_mido()
    try:
        name = pick_port(mido.get_output_names(), args.port)
        if name is None:
            raise OSError("puerto de salida no encontrado")
        print(f"Salida: {name}")
        return mido.open_output(name)
    except Exception as e:  # noqa: BLE001
        sys.exit(f"{NO_PORT_MSG}\n  Detalle: {e}")


def send_sysex(out: Any, msg: bytes) -> None:
    mido = get_mido()
    out.send(mido.Message("sysex", data=list(msg[1:-1])))  # mido no lleva F0/F7


def send_raw(out: Any, data: bytes) -> None:
    mido = get_mido()
    out.send(mido.Message.from_bytes(list(data)))


# ---------------------------------------------------------------------------
# ports
# ---------------------------------------------------------------------------
def cmd_ports(args: argparse.Namespace) -> None:
    mido = get_mido()
    found = False
    for title, names in (("Entradas", mido.get_input_names()), ("Salidas", mido.get_output_names())):
        print(f"{title}:")
        if not names:
            print("  (ninguna)")
        for n in names:
            c = classify(n)
            found |= bool(c)
            print(f"  {n}" + (f"  [{c}]" if c else ""))
    if not found:
        print("\nAVISO: no se ve ningún puerto del MPC Studio MK2.\n" + NO_PORT_MSG)


# ---------------------------------------------------------------------------
# monitor
# ---------------------------------------------------------------------------
def strip_suffix(pos: Optional[int]) -> str:
    return "" if pos is None else f"  STRIP pos={pos} ({pos / P.STRIP_MAX:.3f})"


def format_event(ev: P.Event, t: float, raw: Optional[bytes]) -> str:
    num = "-" if ev.number is None else ev.number
    val = "-" if ev.value is None else ev.value
    extra = ""
    if ev.kind == "JOG":
        extra = f" delta={ev.delta:+d}"
    elif ev.pressed is not None:
        extra = " DOWN" if ev.pressed else " UP"
    if ev.kind == "UNKNOWN":
        s = f"{t:9.3f}  !!! UNKNOWN !!! {ev.type} ch={ev.channel} num={num} val={val}"
    else:
        s = f"{t:9.3f}  {ev.type:<15} ch={ev.channel} num={num} val={val}  {ev.name}{extra}"
    if raw is not None:
        s += "  | " + " ".join(f"{b:02X}" for b in raw[:32]) + (" ..." if len(raw) > 32 else "")
    return s


def print_summary(stats: dict[tuple, list[int]]) -> None:
    print("\nResumen de mensajes vistos:")
    if not stats:
        print("  (nada)")
        return
    print(f"  {'tipo':<16}{'canal':>6}{'num':>6}{'cuenta':>8}  rango valores")
    for (t, ch, num), (cnt, lo, hi) in sorted(stats.items(), key=lambda kv: (str(kv[0][0]), kv[0][1] or 0, kv[0][2] or 0)):
        print(f"  {t:<16}{str(ch):>6}{str(num):>6}{cnt:>8}  {lo}-{hi}")


def cmd_monitor(args: argparse.Namespace) -> None:
    inp = open_in(args)
    log = None
    if args.log:
        os.makedirs(os.path.dirname(os.path.abspath(args.log)), exist_ok=True)
        log = open(args.log, "w", encoding="utf-8")
    stats: dict[tuple, list[int]] = {}
    strip = P.StripTracker()
    t0 = time.monotonic()
    print("Escuchando. Ctrl+C para terminar y ver el resumen.")
    try:
        while True:
            got = False
            for msg in inp.iter_pending():
                got = True
                t = time.monotonic() - t0
                raw = bytes(msg.bytes())
                ev = P.decode_bytes(raw)
                pos = strip.feed(ev)
                print(format_event(ev, t, raw if args.raw else None) + strip_suffix(pos))
                key = (ev.type, ev.channel, ev.number)
                if ev.value is not None:
                    s = stats.setdefault(key, [0, ev.value, ev.value])
                    s[0] += 1
                    s[1], s[2] = min(s[1], ev.value), max(s[2], ev.value)
                else:
                    stats.setdefault(key, [0, 0, 0])[0] += 1
                if log:
                    log.write(json.dumps({"t": round(t, 4), "kind": ev.kind, "type": ev.type,
                                          "channel": ev.channel, "number": ev.number,
                                          "value": ev.value, "name": ev.name, "strip_pos": pos,
                                          "raw": raw.hex(" ")}) + "\n")
                    log.flush()
            if not got:
                time.sleep(0.001)
    except KeyboardInterrupt:
        pass
    finally:
        inp.close()
        if log:
            log.close()
    print_summary(stats)


# ---------------------------------------------------------------------------
# pads
# ---------------------------------------------------------------------------
def hsv127(h: float, s: float = 1.0, v: float = 1.0) -> tuple[int, int, int]:
    r, g, b = colorsys.hsv_to_rgb(h % 1.0, s, v)
    return round(r * 127), round(g * 127), round(b * 127)


def all_off(out: Any) -> None:
    send_sysex(out, P.pad_colors_msg([(i, 0, 0, 0) for i in range(16)]))


def cmd_pad(args: argparse.Namespace) -> None:
    msg = P.pad_color_msg(args.idx, args.r, args.g, args.b)
    out = open_out(args)
    print("Enviando:", msg.hex(" ").upper())
    send_sysex(out, msg)
    out.close()


def cmd_pads_off(args: argparse.Namespace) -> None:
    out = open_out(args)
    all_off(out)
    out.close()


def cmd_pads(args: argparse.Namespace) -> None:
    out = open_out(args)
    t_end = time.monotonic() + args.seconds
    phase = 0.0
    try:
        while time.monotonic() < t_end:
            colors = [(i, *hsv127(phase + i / 16)) for i in range(16)]
            if args.mode == "bulk":
                send_sysex(out, P.pad_colors_msg(colors))
            else:
                for c in colors:
                    send_sysex(out, P.pad_color_msg(*c))
            phase += 0.02
            time.sleep(args.delay)
    except KeyboardInterrupt:
        pass
    finally:
        all_off(out)
        out.close()


# ---------------------------------------------------------------------------
# leds
# ---------------------------------------------------------------------------
def cmd_leds(args: argparse.Namespace) -> None:
    out = open_out(args)
    steps: list[tuple[str, int, int]] = []  # (descripción, cc, valor)
    top = 4 if args.bicolor else 2
    for note, name in sorted(P.BUTTONS.items()):
        for v in range(1, top + 1):
            steps.append((f"Botón {name} (CC {note}) valor {v}", note, v))
    for cc in P.STRIP_LED_CCS:
        steps.append((f"Touch strip LED CC {cc} valor 127", cc, 127))
    for cc, nm in zip(P.NOTE_REPEAT_LED_CCS, P.NOTE_REPEAT_LED_NAMES):
        steps.append((f"Note repeat {nm} LED CC {cc} valor 127", cc, 127))
    try:
        for desc, cc, v in steps:
            print(desc)
            send_raw(out, P.button_led_msg(cc, v))
            if args.step:
                input("  [Enter para seguir] ")
            else:
                time.sleep(args.delay)
            send_raw(out, P.button_led_msg(cc, 0))
    except (KeyboardInterrupt, EOFError):
        pass
    finally:
        for cc in list(P.BUTTONS) + list(P.STRIP_LED_CCS) + list(P.NOTE_REPEAT_LED_CCS):
            send_raw(out, P.button_led_msg(cc, 0))
        out.close()
    print("LEDs apagados.")


# ---------------------------------------------------------------------------
# echo
# ---------------------------------------------------------------------------
def cmd_echo(args: argparse.Namespace) -> None:
    inp = open_in(args)
    out = open_out(args)
    strip = P.StripTracker()
    t0 = time.monotonic()
    print("Echo activo: toca pads/botones. Ctrl+C para salir.")
    try:
        while True:
            got = False
            for msg in inp.iter_pending():
                got = True
                ev = P.decode_bytes(bytes(msg.bytes()))
                print(format_event(ev, time.monotonic() - t0, None) + strip_suffix(strip.feed(ev)))
                if ev.kind == "PAD" and ev.pad is not None:
                    if ev.pressed:
                        # color según velocity: de azul (suave) a rojo (fuerte)
                        rgb = hsv127(0.66 * (1 - (ev.value or 0) / 127))
                    else:
                        rgb = (0, 0, 0)
                    send_sysex(out, P.pad_color_msg(ev.pad, *rgb))
                elif ev.kind == "BUTTON" and ev.number is not None:
                    send_raw(out, P.button_led_msg(ev.number, 2 if ev.pressed else 0))
            if not got:
                time.sleep(0.001)
    except KeyboardInterrupt:
        pass
    finally:
        all_off(out)
        for cc in P.BUTTONS:
            send_raw(out, P.button_led_msg(cc, 0))
        inp.close()
        out.close()


# ---------------------------------------------------------------------------
# lcd / send-syx / syx-inspect
# ---------------------------------------------------------------------------
def cmd_lcd(args: argparse.Namespace) -> None:
    img = lcdmod.render(args.text, args.image, args.pattern)
    chunks = lcdmod.split_chunks(img)
    msgs = [P.lcd_chunk_msg(x, y, png, args.variant) for x, y, png in chunks]
    for i, ((x, y, png), m) in enumerate(zip(chunks, msgs), 1):
        print(f"Trozo {i}: pos=({x},{y}) PNG={len(png)} B  SysEx={len(m)} B  cabecera: "
              + m[:12].hex(" ").upper())
    if args.dump:
        d = os.path.dirname(os.path.abspath(args.dump))
        os.makedirs(d, exist_ok=True)
        with open(args.dump, "wb") as f:
            f.write(b"".join(msgs))
        print(f"Escrito {args.dump} ({sum(map(len, msgs))} bytes, variante {args.variant})")
        return
    out = open_out(args)
    try:
        for m in msgs:
            send_sysex(out, m)
            if args.delay:
                time.sleep(args.delay)
    finally:
        out.close()


def cmd_lcd_limit(args: argparse.Namespace) -> None:
    sizes = list(range(args.start, args.stop + 1, args.step))
    out = None if args.dump_dir else open_out(args)
    if args.dump_dir:
        os.makedirs(args.dump_dir, exist_ok=True)
    clear = P.lcd_chunk_msg(0, 0, lcdmod.black_png())
    try:
        for t in sizes:
            png, _ = lcdmod.make_limit_png(t)
            msg = P.lcd_chunk_msg(0, 0, png)
            note = "" if abs(len(msg) - t) <= 60 else "  (FUERA de +-60 B: no se pudo alcanzar)"
            print(f"T={t}  SysEx={len(msg)} B  PNG={len(png)} B{note}")
            if args.dump_dir:
                with open(os.path.join(args.dump_dir, f"limit_{t}.syx"), "wb") as f:
                    f.write(msg)
                continue
            send_sysex(out, clear)
            time.sleep(0.3)
            send_sysex(out, msg)
            time.sleep(args.pause)
    except KeyboardInterrupt:
        pass
    finally:
        if out is not None:
            out.close()
    if not args.dump_dir:
        print("Anota el ÚLTIMO número que viste en la pantalla.")


def parse_color(s: str) -> tuple[int, int, int]:
    try:
        r, g, b = (int(v) for v in s.split(","))
        if not all(0 <= v <= 255 for v in (r, g, b)):
            raise ValueError
        return r, g, b
    except ValueError:
        sys.exit("--color debe ser r,g,b con valores 0-255")


def cmd_lcd_tile(args: argparse.Namespace) -> None:
    if not (0 <= args.x < 160 and 0 <= args.y < 80):
        sys.exit("X debe estar en 0..159 e Y en 0..79")
    if args.w < 1 or args.h < 1:
        sys.exit("W y H deben ser >= 1")
    for w in lcdmod.tile_warnings(args.x, args.y, args.w, args.h):
        print(w)
    msg = lcdmod.tile_msg(args.x, args.y, args.w, args.h, parse_color(args.color), args.label)
    print(f"Tile ({args.x},{args.y}) {args.w}x{args.h}  SysEx={len(msg)} B  cabecera: "
          + msg[:14].hex(" ").upper())
    if args.dump:
        os.makedirs(os.path.dirname(os.path.abspath(args.dump)), exist_ok=True)
        with open(args.dump, "wb") as f:
            f.write(msg)
        print(f"Escrito {args.dump}")
        return
    out = open_out(args)
    try:
        send_sysex(out, msg)
    finally:
        out.close()


def cmd_lcd_tiles_demo(args: argparse.Namespace) -> None:
    from PIL import Image
    clear = lcdmod.build_lcd_messages(Image.new("RGB", (160, 80), (0, 0, 0)))
    steps = [(f"{i}: ({x},{y},{w},{h}) {desc}", lcdmod.tile_msg(x, y, w, h, c, str(i)))
             for i, (x, y, w, h, c, desc) in enumerate(lcdmod.DEMO_TILES, 1)]
    out = None
    if args.dump_dir:
        os.makedirs(args.dump_dir, exist_ok=True)
        with open(os.path.join(args.dump_dir, "clear.syx"), "wb") as f:
            f.write(b"".join(clear))
    else:
        out = open_out(args)
    try:
        print("Limpiando pantalla (6 trozos negros)...")
        if out is not None:
            for m in clear:
                send_sysex(out, m)
            time.sleep(args.pause)
        for i, (desc, msg) in enumerate(steps, 1):
            print(f"Paso {desc}  [SysEx {len(msg)} B]")
            if args.dump_dir:
                with open(os.path.join(args.dump_dir, f"tile{i}.syx"), "wb") as f:
                    f.write(msg)
            else:
                send_sysex(out, msg)
                time.sleep(args.pause)
    except KeyboardInterrupt:
        pass
    finally:
        if out is not None:
            out.close()
    print("Anota cuáles de los 5 elementos aparecieron y dónde.")


def cmd_send_syx(args: argparse.Namespace) -> None:
    with open(args.file, "rb") as f:
        msgs = P.split_syx(f.read())
    if not msgs:
        sys.exit("El archivo no contiene mensajes F0..F7.")
    out = open_out(args)
    try:
        for i, m in enumerate(msgs, 1):
            print(f"[{i}/{len(msgs)}] {len(m)} bytes")
            send_sysex(out, m)
            time.sleep(args.delay)
    finally:
        out.close()


def cmd_syx_inspect(args: argparse.Namespace) -> None:
    with open(args.file, "rb") as f:
        msgs = P.split_syx(f.read())
    print(f"{len(msgs)} mensaje(s) en {args.file}")
    for i, m in enumerate(msgs, 1):
        print(f"\n#{i}: {len(m)} bytes")
        if P.is_lcd_msg(m):
            try:
                info = P.parse_lcd_msg(m)
            except ValueError as e:
                print(f"  LCD inválido: {e}")
                continue
            print(f"  LCD  longitud declarada: clean={info.declared_clean} bcrowe={info.declared_bcrowe}"
                  f"  real={info.actual}")
            print(f"  meta: cmd=0x{info.unpacked[0]:02X} x={info.x} y={info.y} P={info.png_len_meta}"
                  f"  (PNG real {len(info.png)} B, {'OK' if info.png_len_matches else 'NO COINCIDE'})")
            print(f"  firma PNG: {'OK' if info.png_signature_ok else 'INVÁLIDA'}")
            try:
                from io import BytesIO
                from PIL import Image
                im = Image.open(BytesIO(info.png))
                im.load()
                print(f"  PNG: {im.size[0]}x{im.size[1]} px modo {im.mode}")
            except Exception as e:  # noqa: BLE001
                print(f"  PNG no abre con Pillow: {e}")
            print(f"  variante de longitud que cuadra: {', '.join(info.variants) or 'ninguna'}")
            print("  bytes bajos >=0x80 en el SysEx: "
                  + ("sí" if any(b >= 0x80 for b in m[1:-1]) else "no"))
            continue
        pads = P.parse_pad_rgb_msg(m)
        if pads is not None:
            print("  RGB de pads:", ", ".join(f"pad{p}=({r},{g},{b})" for p, r, g, b in pads))
            continue
        print("  hex:", m.hex(" ").upper())


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------
def build_parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(prog="mk2probe", description=__doc__)
    sub = ap.add_subparsers(dest="cmd", required=True)

    def add(name: str, fn: Any, help_: str, port: bool = True) -> argparse.ArgumentParser:
        sp = sub.add_parser(name, help=help_, description=help_)
        sp.set_defaults(fn=fn)
        if port:
            sp.add_argument("--port", help="forzar puerto por subcadena (por defecto: MPC Studio ... Public)")
        return sp

    add("ports", cmd_ports, "lista puertos MIDI y marca los del MK2", port=False)

    sp = add("monitor", cmd_monitor, "vuelca los mensajes recibidos y resume al salir")
    sp.add_argument("--log", default=None, help="archivo JSONL (p.ej. logs/monitor.jsonl)")
    sp.add_argument("--raw", action="store_true", help="muestra también los bytes hex")

    sp = add("pad", cmd_pad, "color RGB (0-127) de un pad")
    sp.add_argument("idx", type=int)
    sp.add_argument("r", type=int)
    sp.add_argument("g", type=int)
    sp.add_argument("b", type=int)

    add("pads-off", cmd_pads_off, "apaga los 16 pads")

    sp = add("pads", cmd_pads, "arcoíris animado en los pads")
    sp.add_argument("--mode", choices=("single", "bulk"), default="bulk")
    sp.add_argument("--delay", type=float, default=0.05)
    sp.add_argument("--seconds", type=float, default=5.0)

    sp = add("leds", cmd_leds, "recorre los LEDs de botones y touch strip")
    sp.add_argument("--delay", type=float, default=0.3)
    sp.add_argument("--step", action="store_true", help="esperar Enter entre cada LED")
    sp.add_argument("--bicolor", action="store_true", help="probar también los valores 3 y 4")

    add("echo", cmd_echo, "feedback: ilumina pads/botones al tocarlos")

    sp = add("lcd", cmd_lcd, "renderiza 160x80 y lo envía (o vuelca a .syx)")
    sp.add_argument("--text", default="HOLA MK2")
    sp.add_argument("--image", help="PNG/JPG de entrada (se ajusta a 160x80)")
    sp.add_argument("--pattern", choices=("grid", "ramp", "chunks"))
    sp.add_argument("--variant", choices=("clean", "bcrowe"), default="clean")
    sp.add_argument("--dump", metavar="OUT.syx", help="escribe el .syx en vez de enviar (no necesita puerto)")
    sp.add_argument("--delay", type=float, default=0.0, help="pausa entre trozos")

    sp = add("lcd-limit", cmd_lcd_limit, "mide el tamaño máximo de SysEx de LCD que acepta el MK2")
    sp.add_argument("--start", type=int, default=4000)
    sp.add_argument("--stop", type=int, default=12000)
    sp.add_argument("--step", type=int, default=500)
    sp.add_argument("--pause", type=float, default=2.5)
    sp.add_argument("--dump-dir", help="escribe un .syx por tamaño en vez de enviar (no necesita puerto)")

    sp = add("lcd-tile", cmd_lcd_tile, "envía UN SysEx de LCD con un rectángulo en X,Y de tamaño WxH")
    for n in ("x", "y", "w", "h"):
        sp.add_argument(f"--{n}", type=int, required=True)
    sp.add_argument("--color", default="255,0,0", help="r,g,b 0-255 (por defecto 255,0,0)")
    sp.add_argument("--label", help="texto centrado opcional")
    sp.add_argument("--dump", metavar="OUT.syx", help="escribe el .syx en vez de enviar")

    sp = add("lcd-tiles-demo", cmd_lcd_tiles_demo, "limpia y envía 5 rectángulos de prueba")
    sp.add_argument("--pause", type=float, default=1.5)
    sp.add_argument("--dump-dir", help="escribe los .syx en vez de enviar")

    sp = add("send-syx", cmd_send_syx, "envía los mensajes de un .syx")
    sp.add_argument("file")
    sp.add_argument("--delay", type=float, default=0.01)

    sp = add("syx-inspect", cmd_syx_inspect, "decodifica un .syx (LCD / RGB de pads)", port=False)
    sp.add_argument("file")
    return ap


def main(argv: Optional[list[str]] = None) -> None:
    args = build_parser().parse_args(argv)
    args.fn(args)


if __name__ == "__main__":
    main()
