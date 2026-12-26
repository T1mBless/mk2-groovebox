# Protocolo del MPC Studio MK2: estado de validación

Cada mensaje lleva una de estas marcas:

- **CONFIRMED**: probado en el equipo del usuario.
- **UNCONFIRMED**: viene de ingeniería inversa de terceros y aún no se ha probado.

Nota: la app se usa ya en el hardware con botones y pads ([mk2-workflow.md](mk2-workflow.md) da M1 por validado), pero las
filas de abajo no se han revisado botón a botón con `monitor`; por eso conservan su marca.

Herramienta de prueba: `tools/mk2probe.py`.

| Elemento | Mensaje | Estado | Notas |
|---|---|---|---|
| Pads: notas | note on/off, canal 10 | **CONFIRMED** 2026-11-29 | Probado con `echo` |
| Pads: índice ↔ pad físico | notas 37,36,42,82,40,38,46,44,48,47,45,43,49,55,51,53 → 0..15 | **CONFIRMED** 2026-11-29 | Con `echo` se ilumina el pad que se toca |
| Pads: RGB individual | `F0 47 47 4A 65 00 04 pad R G B F7` | **CONFIRMED** 2026-11-29 | Lo usa `echo` |
| Pads: velocity | velocity del note on | UNCONFIRMED | Falta comprobar el rango y si cambia el color en `echo` |
| Pads: presión | polytouch / aftertouch | UNCONFIRMED | Falta comprobar con `monitor` |
| Pads: RGB masivo | `F0 47 47 4A 65 00 40` + 16×[pad R G B] + F7 | **CONFIRMED** 2026-11-29 | Con `pads` (modo bulk por defecto) se ve el arcoíris animado |
| Q-Links | — | **No existen en el MK2** | El MK2 solo tiene el jog y el touch strip; en MPC 2 el touch strip hace de Q-Link |
| Botones | note on/off, canal 1 | UNCONFIRMED | Falta verlos en `monitor` (la tabla de notas viene de los LEDs, que sí funcionan) |
| LEDs de botón | CC canal 1 = nº de la nota; 0/1/2 (bicolor hasta 4) | **CONFIRMED** 2026-11-29 | Con `leds` se encienden todos los botones. Falta detallar los valores 3/4 de los bicolor |
| Jog: giro | CC 100 canal 1, relativo: 1 = +1, 127 = −1 | **CONFIRMED** 2026-11-29 | En 34 eventos solo llegaron ±1; falta ver si un giro rápido manda valores mayores |
| Jog: pulsar | nota 111 | UNCONFIRMED | |
| Touch strip: posición | **14 bits**: CC 33 (MSB) y justo después CC 34 (LSB), canal 1. pos = (MSB<<7)\|LSB, rango 0–16383 | **CONFIRMED** 2026-11-29 | 207 pares. Arriba = 127/127; al deslizar hacia abajo el MSB baja de forma continua |
| Touch strip: tocar/soltar | nota 78: on 127 / off 0 | **CONFIRMED** 2026-11-29 | |
| LEDs del touch strip | CC 57–65 y 103–110 | UNCONFIRMED | |
| LCD 160x80 | `F0 47 7F 4A 04` + len7(n) + pack7([20, X, 00, Y, 00, P_lo, P_hi] + PNG) + F7, en 6 trozos (0,0)(0,60)(60,0)(60,60)(120,0)(120,60) | **CONFIRMED** 2026-11-29 | Variante "clean" (la longitud son 2 bytes de 7 bits). El patrón `chunks` sale con las posiciones y colores correctos y un texto de prueba se ve sin cortes entre trozos. PNG RGB de 8 bits generado con Pillow |
| LCD: límite de tamaño por mensaje | SysEx de LCD de ≤4231 B se muestran; de ≥8391 B se **descartan en silencio**, haya o no pausas entre mensajes | **CONFIRMED** 2026-11-29 | Con `lcd-limit` (pasos de 500 B), el último que se ve es **T=5000** y el de 5500 ya no: el límite está entre ~5000 y ~5500 B de SysEx (sin afinar). El driver usa 4200 B como margen seguro y comprime con deflate (frames de UI de ~1–2 KB en total) |
| LCD: rectángulos libres | Un SysEx de LCD puede llevar un PNG de **cualquier tamaño** en **cualquier X,Y**, aunque cruce las fronteras de los 6 trozos o abarque todo el ancho | **CONFIRMED** 2026-11-29 | `lcd-tiles-demo`: se ven los 5 tiles (franja de 160x10 arriba, cuadrados de 20x20 dentro de un trozo y cruzando la frontera, franja de 30x10 abajo). Los 6 trozos fijos son una convención del software MPC, no una restricción. Permite redibujar solo lo que cambia. X≥128 es válido porque meta va dentro de pack7 |
| Nombre del puerto | contiene "MPC Studio" y "Public" | **CONFIRMED** 2026-11-29 | La autodetección funcionó sin `--port`; falta anotar el nombre exacto que da `ports` |
