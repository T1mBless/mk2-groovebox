# Referencia rápida del MPC Studio MK2

Mapa MIDI/SysEx del MK2 en tablas. Estados coherentes con [protocol.md](protocol.md):

- **CONFIRMED**: probado en hardware (2026-11-29).
- **UNCONFIRMED**: viene de documentación de terceros, sin probar.

Notas generales: se usa el puerto **Public** (`MPC Studio mk2 Public`). Los canales se escriben 1-16. Los valores de color RGB van de 0 a 127. Para el LCD, ver [lcd-protocol.md](lcd-protocol.md).

## Canales

| Elemento | Canal | Estado |
|---|---|---|
| Botones, jog, touch strip | 1 | Jog y strip CONFIRMED; botones (entrada) UNCONFIRMED |
| Pads | 10 | CONFIRMED |

## Pads

Notas en canal 10, del índice 0 al 15:

| Índice | Nota | Índice | Nota |
|---|---|---|---|
| 0 | 37 | 8 | 48 |
| 1 | 36 | 9 | 47 |
| 2 | 42 | 10 | 45 |
| 3 | 82 | 11 | 43 |
| 4 | 40 | 12 | 49 |
| 5 | 38 | 13 | 55 |
| 6 | 46 | 14 | 51 |
| 7 | 44 | 15 | 53 |

Mapeo nota ↔ índice ↔ pad iluminado por SysEx: **CONFIRMED** (con `echo`, el pad que se toca se ilumina).

Disposición física 4x4 (el índice 0 sería el pad abajo-izquierda): **UNCONFIRMED** (propuesta de las herramientas, sin verificar en la checklist).

```
 12  13  14  15     (arriba)
  8   9  10  11
  4   5   6   7
  0   1   2   3     (abajo)
```

| Mensaje | Bytes | Estado |
|---|---|---|
| Note on / off de pad | canal 10, notas de la tabla | CONFIRMED |
| Velocity | velocity del note on | UNCONFIRMED (falta rango observado) |
| Presión | polytouch / aftertouch | UNCONFIRMED |

## SysEx de color de pads

Formato: `F0 47 47 4A 65 <len_hi> <len_lo> <bloques> F7`. La longitud es un campo de 2 bytes de 7 bits.

| Mensaje | Bytes | Estado |
|---|---|---|
| RGB individual | `F0 47 47 4A 65 00 04 <pad> <R> <G> <B> F7` | CONFIRMED |
| RGB masivo (16 pads) | `F0 47 47 4A 65 00 40` + 16 x `<pad> <R> <G> <B>` + `F7` | CONFIRMED |

Ejemplo (pad 0 en rojo):

```
F0 47 47 4A 65 00 04 00 7F 00 00 F7
```

## Botones

Note on (vel 127) al pulsar y note off (vel 0) al soltar, canal 1. El **LED** de cada botón se controla con un CC del mismo número en canal 1: 0 apagado, 1 tenue, 2 encendido (los bicolor llegan hasta 4; ver la tabla de `BANK_*` más abajo).

Estado: los **LEDs** (CC) están CONFIRMED. **Confirmado por el usuario en hardware** (probador de LEDs de DIAG) en los botones de banco `BANK_AE`..`BANK_DH`, que son **bicolor blanco/rojo**:

| Valor CC | Color en `BANK_*` | Estado |
|---|---|---|
| 0 | apagado | CONFIRMED |
| 1 | blanco tenue | CONFIRMED |
| 2 | rojo tenue | CONFIRMED |
| 3 | blanco pleno | CONFIRMED |
| 4 | rojo pleno | CONFIRMED |
| 5 a 8 | igual que 4 (rojo pleno); observado hasta 8, es decir, >= 4 = rojo pleno | CONFIRMED |

Es probable que los demás botones bicolor sigan el mismo esquema (sin confirmar). La app usa blanco pleno (3) en los bancos A-D y rojo pleno (4) en E-H, fijos y sin parpadeo (`kBankLedLow` / `kBankLedHigh` en `core/app/groovebox.cpp`), y solo el botón del banco actual se enciende. El **probador de LEDs de DIAG** de la tablet ("PROBAR LEDS DE BANCO") sigue disponible: pone el mismo valor 0..127 en los 4 botones de banco, o en modo ESCALERA `valor + i`. La **entrada** (notas) y la correspondencia nombre ↔ botón físico están **UNCONFIRMED**: la tabla procede de la documentación de terceros y aún no se ha comprobado botón a botón con `monitor`.

| Nota / CC | Nombre | Nota / CC | Nombre |
|---|---|---|---|
| 0 | TOUCH_STRIP_BTN | 67 | UNDO |
| 4 | PAD_MUTE | 68 | NUDGE_LEFT |
| 9 | ERASE | 69 | NUDGE_RIGHT |
| 11 | NOTE_REPEAT | 70 | LOCATE |
| 12 | QUANTIZE | 71 | SEEK_BACK |
| 13 | TRACK_SELECT | 72 | SEEK_FWD |
| 14 | PROGRAM_SELECT | 73 | RECORD |
| 15 | TC_ON_OFF | 75 | AUTOMATION_RW |
| 33 | SAMPLE_START | 78 | TOUCH_STRIP_TOUCH (ver strip) |
| 34 | SAMPLE_END | 79 | TUNE |
| 35 | BANK_AE | 80 | OVERDUB |
| 36 | BANK_BF | 81 | STOP |
| 37 | BANK_CG | 82 | PLAY |
| 38 | BANK_DH | 83 | PLAY_START |
| 39 | FULL_LEVEL | 111 | JOG_PRESS (ver jog) |
| 40 | LEVEL_16 | 114 | MODE |
| 42 | SAMPLE_SELECT | 122 | COPY |
| 49 | SHIFT | | |
| 50 | BROWSE | | |
| 52 | MAIN | | |
| 53 | TAP_TEMPO | | |
| 54 | PLUS | | |
| 55 | MINUS | | |
| 66 | ZOOM | | |

Mensaje de LED de botón (canal 1 = status `B0`):

```
B0 <nota> <valor>      valor: 00 apagado, 01 tenue, 02 encendido (bicolor hasta 04; en BANK_*: 1 blanco tenue, 2 rojo tenue, 3 blanco pleno, >=4 rojo pleno)
```

| Mensaje | Estado |
|---|---|
| Entrada: note on/off de botones, canal 1 | UNCONFIRMED |
| LED: CC canal 1 = nº de nota, valores 0/1/2 | CONFIRMED |
| LED bicolor: valores 3/4 en BANK_* | CONFIRMED (3 = blanco pleno, 4 y hasta 8 = rojo pleno); en otros botones bicolor UNCONFIRMED (probablemente igual) |

## Jog

| Mensaje | Bytes | Estado |
|---|---|---|
| Giro | CC 100, canal 1, relativo: `01` = +1 (derecha), `7F` = -1 (izquierda) | CONFIRMED (solo se han visto +/-1; falta comprobar un giro rápido) |
| Pulsar | nota 111 | UNCONFIRMED |

Decodificación del relativo: si `v < 64`, delta = `v`; si no, delta = `v - 128`.

## Touch strip

| Mensaje | Bytes | Estado |
|---|---|---|
| Posición (14 bits) | CC 33 (MSB) y justo después CC 34 (LSB), canal 1. `pos = (MSB << 7) \| LSB`, rango 0-16383 | CONFIRMED |
| Tocar / soltar | nota 78: note on 127 / note off 0 | CONFIRMED |

Con el dedo arriba del todo la posición es `127/127` (16383); al deslizar hacia abajo el MSB baja de forma continua.

## LEDs del touch strip

CC en canal 1. Todo el grupo está **UNCONFIRMED**.

| CC | Función | Estado |
|---|---|---|
| 57 a 65 | 9 LEDs del strip (orden por comprobar) | UNCONFIRMED |
| 103 | Note repeat 1/4 | UNCONFIRMED |
| 104 | Note repeat 1/4T | UNCONFIRMED |
| 105 | Note repeat 1/8 | UNCONFIRMED |
| 106 | Note repeat 1/8T | UNCONFIRMED |
| 107 | Note repeat 1/16 | UNCONFIRMED |
| 108 | Note repeat 1/16T | UNCONFIRMED |
| 109 | Note repeat 1/32 | UNCONFIRMED |
| 110 | Note repeat 1/32T | UNCONFIRMED |

El orden de los LEDs de note repeat es el que usan las herramientas; falta comprobarlo en el aparato.

## LCD

| Mensaje | Bytes | Estado |
|---|---|---|
| Trozo de imagen | `F0 47 7F 4A 04 <len_hi> <len_lo> <pack7(meta + PNG)> F7`, 6 trozos | CONFIRMED |

Detalle completo en [lcd-protocol.md](lcd-protocol.md).

## Q-Links

No existen en el MK2. Solo tiene el jog y el touch strip; en MPC 2 el touch strip hace de Q-Link.

## Puertos

| Puerto | Uso | Estado |
|---|---|---|
| `MPC Studio mk2 Public` | El que usa este proyecto | CONFIRMED (autodetección por "MPC Studio" y "Public"; falta anotar el nombre exacto) |
| Private | Exclusivo del software MPC | No se usa |
