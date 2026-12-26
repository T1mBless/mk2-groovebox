# mk2probe: validación de hardware del Akai MPC Studio MK2 (fase 0)

Herramienta de línea de comandos para confirmar, con el MK2 real, el protocolo
que hoy es solo ingeniería inversa de terceros (ver `../PLAN.md`, secciones 2 y 4-F0).

## Instalación

Necesita Python 3.12 con `mido`, `python-rtmidi`, `pillow` y `pytest` en un venv `tools\.venv` (no se incluye en el
repositorio; ver el quick start del [README](../README.md#quick-start-herramientas-python)). Desde la carpeta `tools`:

```powershell
.venv\Scripts\python.exe mk2probe.py --help
.venv\Scripts\python.exe -m pytest tests -q      # pruebas offline
```

**Antes de usar el MK2:** conéctalo por USB y **cierra MPC 2** (el software MPC acapara el
dispositivo). La herramienta usa el puerto que contiene "MPC Studio" y "Public"
(p.ej. `MPC Studio mk2 Public 1`) y nunca el Private. Con `--port <subcadena>` se fuerza otro.

## Subcomandos

| Comando | Qué hace |
|---|---|
| `ports` | Lista entradas/salidas y marca `[PUBLIC]` / `[PRIVATE]`. Funciona sin MK2 y avisa. |
| `monitor [--log logs\monitor.jsonl] [--raw]` | Imprime cada mensaje decodificado. Lo no reconocido sale como `!!! UNKNOWN !!!`. Ctrl+C muestra una tabla (tipo, canal, número) con cuenta y rango de valores. |
| `pad <idx> <r> <g> <b>` | Color de un pad (idx 0-15, RGB 0-127). |
| `pads-off` | Apaga los 16 pads. |
| `pads [--mode single\|bulk] [--delay 0.05] [--seconds 5]` | Arcoíris animado; al terminar apaga. |
| `leds [--delay 0.3] [--step] [--bicolor]` | Recorre los LEDs de botones (valores 1, 2 y con `--bicolor` 3, 4) y los del touch strip / note repeat. Al final apaga todo. |
| `echo` | Pad tocado = se ilumina según velocity y se apaga al soltar; botón pulsado = su LED encendido. |
| `lcd [--text T] [--image f.png] [--pattern grid\|ramp\|chunks] [--variant clean\|bcrowe] [--dump out.syx] [--delay 0]` | Genera 160x80, 6 SysEx; con `--dump` escribe el `.syx` sin necesitar puerto. |
| `send-syx <f.syx> [--delay 0.01]` | Envía cada mensaje F0..F7 del archivo. |
| `syx-inspect <f.syx>` | Decodifica LCD (longitud, meta, PNG, variante clean/bcrowe) y RGB de pads. |

Ejemplos:

```powershell
.venv\Scripts\python.exe mk2probe.py ports
.venv\Scripts\python.exe mk2probe.py monitor --raw --log logs\monitor.jsonl
.venv\Scripts\python.exe mk2probe.py pad 0 127 0 0
.venv\Scripts\python.exe mk2probe.py pads --mode single
.venv\Scripts\python.exe mk2probe.py leds --step --bicolor
.venv\Scripts\python.exe mk2probe.py lcd --pattern chunks
.venv\Scripts\python.exe mk2probe.py lcd --text "HOLA MK2" --dump logs\hola.syx
.venv\Scripts\python.exe mk2probe.py syx-inspect logs\hola.syx
```

Los canales se muestran 1-16 (pads = canal 10, botones = canal 1).
Para comparar con capturas reales de bcrowe306 (`.syx`): `syx-inspect captura.syx`, y luego `send-syx captura.syx`.

## Checklist de validación (MK2 conectado, MPC 2 cerrado)

Marca cada punto y anota lo que veas (CONFIRMED / UNCONFIRMED / distinto).

### Puertos
- [ ] `ports` muestra `MPC Studio mk2 Public` (anota el nombre exacto: ______________) y `Private`.
- [x] `monitor` abre el puerto Public sin error (autodetección sin `--port`, 2026-11-29).

### Entrada (`monitor --raw --log logs\monitor.jsonl`)
- [ ] Botones: note_on vel 127 al pulsar, note_off / vel 0 al soltar, canal 1. Anota botones cuyo nombre no coincida: ______
- [x] Pads: note_on en canal 10 (confirmado en hardware).
- [ ] Pads: rango de velocity observado: ____ a ____
- [ ] Presión de pads llega como: [ ] polytouch  [ ] aftertouch de canal  [ ] ninguno. Rango: ____
- [x] Jog: CC 100, horario = 1 (+1), antihorario = 127 (-1) (confirmado). ¿Valores mayores si gira rápido? ____
- [ ] Jog pulsado = nota 111 (aún no visto en ningún log).
- [x] Touch strip (confirmado): posición de 14 bits, CC 33 (MSB) y justo después CC 34 (LSB), canal 1; pos = (msb<<7)|lsb, rango 0-16383. Tocar = nota 78 (127), soltar = note_off 78. `monitor` y `echo` imprimen la posición completa y normalizada 0.0-1.0.
- [ ] Touch strip: ¿nota 0 (TOUCH_STRIP_BTN) en algún caso?: ____
- [ ] Cualquier otro `UNKNOWN` visto (copiar de la tabla resumen): ______________

### Pads (RGB)
- [ ] `pad 0 127 0 0` enciende en rojo UN pad. ¿Cuál (posición física)? ______
- [ ] `pads --mode single` hace el arcoíris.
- [ ] `pads --mode bulk` hace el arcoíris (mensaje masivo).
- [ ] `pads-off` los apaga.
- [x] `echo`: tocar un pad ilumina ese mismo pad (confirmado 2026-11-29; mapeo nota↔índice↔SysEx correcto).
- [ ] Disposición física exacta `[12 13 14 15 / 8 9 10 11 / 4 5 6 7 / 0 1 2 3]` (0 = abajo-izquierda). Diferencias: ______
- [ ] Color según velocity en `echo` correcto; se apaga al soltar.

### LEDs
- [ ] `leds --step --bicolor`: cada botón enciende su LED con CC = número de nota. Botones sin LED: ______
- [ ] Valores 1 = tenue, 2 = encendido confirmados. Botones bicolor y sus valores 3/4: ______
- [ ] LEDs del touch strip (CC 57-65): 9 LEDs en orden: ____
- [ ] LEDs note repeat (CC 103-110): orden 1/4, 1/4T, 1/8, 1/8T, 1/16, 1/16T, 1/32, 1/32T: ____
- [ ] Al final todo queda apagado.

### LCD
- [x] `lcd --pattern chunks` (variante clean): imagen correcta (confirmado 2026-11-29).
- [x] Los 6 rectángulos numerados 1..6 caen en su sitio (1 arriba-izq, 2 abajo-izq, 3 y 4 centro, 5 y 6 derecha).
- [x] `lcd --text "..."` correcto, sin cortes entre trozos. (`--pattern grid` sin probar.)
- [ ] Si clean falla: `lcd --pattern chunks --variant bcrowe`. Resultado: ______
- [ ] ¿Se pierde algún trozo con ciertos contenidos (longitud con E%128 en 120-127)? Probar `lcd --image` con varias imágenes: ______
- [ ] Reenviar capturas de bcrowe306 con `send-syx` y compararlas con `syx-inspect`: variante que cuadra: ______
- [ ] `--delay` mínimo entre trozos que funciona: ______

### Android (opcional)
- [x] Conectar el MK2 por OTG y abrir una app monitor MIDI: aparece en la tablet Lenovo (confirmado por el usuario 2026-11-29).

## Experimentos del LCD

Contexto: el MK2 descarta los SysEx de LCD grandes (4231 B y 2860 B se ven; 8391 B y 12506 B no).
Estos comandos miden el límite y comprueban si acepta rectángulos arbitrarios.

### `lcd-limit [--start 4000] [--stop 12000] [--step 500] [--pause 2.5] [--dump-dir DIR]`

Para cada tamaño objetivo T genera un PNG de 60x60 para el trozo (0,0): arriba una franja de 22 px
con el número T en grande y debajo ruido pseudoaleatorio, de modo que el SysEx completo (variante clean)
mida T ±60 B. Primero ajusta el ruido con `compress_level=9`; si el ruido no basta para llegar
(un PNG de 60x60 con ruido ronda los 7 KB), amplía guardando parte de las scanlines sin comprimir
(PNG válido; en el extremo equivale a `compress_level=0`). Antes de cada paso borra el trozo con un PNG negro pequeño.
Con `--dump-dir` escribe `limit_<T>.syx` sin enviar y sin necesitar puerto.

```powershell
.venv\Scripts\python.exe mk2probe.py lcd-limit --start 4000 --stop 12000 --step 500
.venv\Scripts\python.exe mk2probe.py lcd-limit --dump-dir logs\limit
```

- [ ] Último número visto en pantalla: ______  (límite de SysEx aceptado: entre ______ y ______ B)
- [ ] Repetido con `--pause` mayor / menor: resultado ______
- [ ] Refinado con `--step 100` entre los dos últimos valores: límite ______ B

### `lcd-tile --x X --y Y --w W --h H [--color r,g,b] [--label TEXTO] [--dump out.syx]`

Envía UN SysEx de LCD con un PNG WxH (color sólido, borde blanco de 1 px, etiqueta opcional) en la posición X,Y
(meta `[0x20, X, 0, Y, 0, P_lo, P_hi]`). Valida 0≤X<160 y 0≤Y<80; avisa (sin bloquear) si X+W>160 o Y+H>80.

```powershell
.venv\Scripts\python.exe mk2probe.py lcd-tile --x 70 --y 30 --w 20 --h 20 --color 0,255,0 --label V
```

### `lcd-tiles-demo [--pause 1.5] [--dump-dir DIR]`

Limpia con los 6 trozos negros y envía 5 rectángulos numerados, imprimiendo qué debería verse:
1 rojo (10,10,20,20); 2 verde (70,30,20,20); 3 azul (50,50,20,20) cruzando la frontera de trozos;
4 amarillo (0,0,160,10) a todo el ancho; 5 cian (100,65,30,10).

- [ ] Rojo (10,10) aparece en su sitio:  [ ] sí  [ ] no  [ ] en otro sitio: ______
- [ ] Verde (70,30), dentro de un trozo pero fuera de su origen:  [ ] sí  [ ] no  [ ] otro: ______
- [ ] Azul (50,50) cruzando fronteras:  [ ] sí  [ ] no  [ ] recortado: ______
- [ ] Amarillo a todo el ancho:  [ ] sí  [ ] no  [ ] otro: ______
- [ ] Cian (100,65):  [ ] sí  [ ] no  [ ] otro: ______
- [ ] Conclusión: el MK2 [ ] acepta tiles arbitrarios  [ ] solo los 6 trozos fijos  [ ] otro: ______
- [ ] Un tile que se sale de pantalla (`lcd-tile --x 150 --y 75 --w 20 --h 20`): [ ] recortado  [ ] ignorado  [ ] corrompe: ______
