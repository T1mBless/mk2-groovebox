# mk2 — librería C++ para el Akai MPC Studio MK2

Librería C++17 portable (sin dependencias externas) para hablar con el MPC Studio MK2 por MIDI:
decodifica botones, pads, jog y touch strip, y controla los LEDs, el color RGB de los pads y la
pantalla LCD de 160x80. El protocolo está descrito en `docs/protocol.md`.

## Estructura

| Ruta | Contenido |
|---|---|
| `include/mk2/protocol.hpp` | Constantes, `Button`, `len7`/`pack7`/`unpack7`, constructores de mensajes, `decode`, `StripTracker` |
| `include/mk2/png.hpp` | `encodePngRgb`: PNG RGB 8 bits propio (zlib con deflate propio de Huffman fijo, o "stored" si no gana) |
| `include/mk2/framebuffer.hpp` | `Framebuffer` 160x80 RGB888, primitivas, fuente 5x7 propia, `toLcdMessages()` |
| `include/mk2/transport.hpp` | Interfaz abstracta `MidiTransport` |
| `include/mk2/device.hpp` | `Device`: API de alto nivel sobre un `MidiTransport` |
| `transport/winmm/` | Transporte WinMM (solo Windows) |
| `demo/mk2demo.cpp` | Demo de consola para Windows |
| `include/mk2/app/groovebox.hpp`, `app/groovebox.cpp` | `mk2::app::Groovebox`: toda la lógica de mk2play (pads, bancos, transporte, LEDs, LCD, volumen/BPM) como clase portable; el anfitrión le presta audio y transporte MIDI (`prepareAudio`/`renderAudio`, `attachController`) y puede leer `status()`. Compartida por mk2play y la app Android |
| `include/mk2/app/lcd_c.hpp` | LCD del MK2 en "estilo C" (dos tonos con paleta, barra de título inverso, páginas MAIN/lista/MODE/PADMUTE/provisional); lo usa `Groovebox` |
| `include/mk2/app/mk2play_ui.hpp` | UI antigua del LCD (ya no la usa `Groovebox`; se conservan sus ayudas de texto y el test de layout) |
| `demo/mk2play.cpp` | Envoltorio fino de Windows (argumentos, WinMM, WASAPI, Ctrl+C) sobre `Groovebox` |
| `tests/test_groovebox.cpp` | Pruebas de `Groovebox` con transporte falso y sin audio real (`mk2_groovebox_tests`) |
| `include/mk2/engine/sampler.hpp` | Sampler de 128 slots y 32 voces (cola SPSC; API de audio `noteOnNow`/`renderPart`) |
| `include/mk2/engine/machine.hpp` | "Máquinas" de muestreo (caracter de samplers vintage): tabla de presets (`machinePreset`), `MachineParams`, `machineClamp`. La cadena la aplica el `Sampler` por voz (ver "Máquinas de muestreo") |
| `include/mk2/engine/sample_edit.hpp`, `src/engine/sample_edit.cpp` | Edición y troceo de samples (M3-A): `chopEqual`, `chopBpm`, detector de transitorios `detectOnsets`/`chopTransients`, `nearestZeroCrossing`, `extractFrames`, `peaksRange` (offline, ver "Edición de samples") |
| `include/mk2/engine/bake.hpp`, `src/engine/bake.cpp` | BAKE (M1.3): render offline de un pad con una instancia temporal de `Sampler` (`bakeRender`), calidades rápidas, reinicio de parámetros y nombres `~n` (ver "Hornear") |
| `include/mk2/engine/svf.hpp` | Filtro de estado variable TPT (Simper/Zavalishin) de 12 dB: LP, HP y BP (lo usa el `Sampler`, una instancia por voz) |
| `include/mk2/engine/sequence.hpp`, `engine.hpp` | Secuenciador estilo MPC exacto a nivel de muestra (`Sequence`, `Grid`, `Engine`) |
| `include/mk2/app/media_library.hpp` | `MediaLibrary`: abstraccion de la biblioteca de audio (raices, listar, leer, decodificar, carpeta de proyectos); la implementa `FsMediaLibrary` en escritorio y Android por JNI |
| `app/fs_media_library.{hpp,cpp}` | `FsMediaLibrary` sobre `std::filesystem` (ids = rutas absolutas UTF-8) |
| `app/json_mini.{hpp,cpp}` | Escritor y parser JSON minimos propios, con limites (sin dependencias) |
| `app/project_io.{hpp,cpp}` | Formato de proyecto en disco (`project.json` + `samples/*.wav` float32), guardar con carpeta temporal y rename, validar al cargar, listar |
| `tests/test_engine.cpp`, `tests/test_sequencer.cpp`, `tests/test_library.cpp` | Pruebas del sampler, del secuenciador (incluida la preescucha) y de JSON / proyectos / `FsMediaLibrary` |
| `tests/test_main.cpp` | Pruebas con mini framework propio |

`protocol`, `png`, `framebuffer` y `device` no usan APIs de Windows (portables, p. ej. a Android NDK);
solo `transport/winmm` y la demo dependen de Windows.

## Ejemplo

```cpp
#include "mk2/device.hpp"
#include "winmm_transport.hpp"

mk2::WinMmTransport transport;
if (!transport.open("MPC Studio Public")) { /* transport.lastError() */ }

mk2::Device dev(transport);
dev.onEvent([](const mk2::Event& e) {      // hilo de entrada: no bloquear
    if (e.kind == mk2::EventKind::Pad && e.pressed) { /* e.pad, e.value */ }
    if (e.kind == mk2::EventKind::Strip)            { /* e.pos14 0..16383 */ }
});

dev.setPad(0, 127, 0, 0);                  // RGB 0..127
dev.setButtonLed(mk2::Button::PLAY, 2);    // 0 off, 1 tenue, 2 on

mk2::Framebuffer fb;
fb.drawText(4, 4, "HOLA MK2", {255, 255, 255}, 2);
dev.showFrame(fb);
```

Notas de la API:

- `open(filter)`: el filtro son tokens separados por espacios que deben aparecer (sin distinguir
  mayúsculas) en el nombre del puerto. Los puertos que contienen "Private" nunca se abren.
- `Device` emite un único `EventKind::Strip` (con `pos14`) al llegar el LSB; `StripMsb`/`StripLsb`
  no se reenvían.
- Los envíos están protegidos con mutex. Nunca envíes desde el callback de entrada si puedes
  evitarlo: un SysEx largo puede tardar decenas de ms. La demo encola los eventos y responde desde
  el hilo principal.
- Los constructores de mensajes recortan los valores fuera de rango (RGB a 127, pad a 0..15).

## Compilar y probar (Windows)

```
cmake -S core -B core/build -G "Visual Studio 18 2026" -A x64
cmake --build core/build --config Release
ctest --test-dir core/build -C Release --output-on-failure
```

Opciones: `-DMK2_BUILD_TESTS=OFF`, `-DMK2_BUILD_DEMO=OFF`. Las pruebas no necesitan el MK2 y
escriben `core/build/lcd_test.syx` y `lcd_test.rgb`, que se validan con
`tools\.venv\Scripts\python.exe tools\mk2probe.py syx-inspect core\build\lcd_test.syx` y
`tools\.venv\Scripts\python.exe -I core\tests\check_lcd_syx.py core\build\lcd_test.syx core\build\lcd_test.rgb`
(reconstruye el LCD con Pillow y lo compara pixel a pixel).

## Demo

```
core\build\Release\mk2demo.exe --list            # lista puertos MIDI
core\build\Release\mk2demo.exe                   # abre "MPC Studio Public"
core\build\Release\mk2demo.exe --port "MIDI Port" # otro filtro
```

Pads iluminados según velocity (azul a rojo), LED de botón mientras se pulsa, jog 0–127 y barra
del strip en el LCD y los LEDs del strip. Ctrl+C apaga todo y cierra. Si el puerto está ocupado
(p. ej. MPC 2 abierto) o no existe, muestra un error claro.

## mk2play (groovebox jugable)

Une el MK2, el `Engine` (sampler + secuenciador, `mk2/engine`) y la salida WASAPI: los pads tocan
samples y se pueden grabar en un loop, con quantize, note repeat, erase, undo y metrónomo.

```
core\build\Release\mk2play.exe [--kit <carpeta>] [--bpm N] [--exclusive] [--buffer N] [--port <filtro>] [--list] [--verbose]
```

| Opción | Efecto |
|---|---|
| `--kit <carpeta>` | Banco A = hasta 16 `.wav` de la carpeta (orden alfabético, un pad por archivo); los errores por archivo se imprimen y el hueco queda vacío. El kit sintetizado pasa al banco B |
| `--bpm N` | Tempo inicial, 30-300 (por defecto 90) |
| `--exclusive` | WASAPI en modo exclusivo (si falla, compartido) |
| `--buffer N` | Periodo de audio pedido en frames (por defecto el mínimo del sistema) |
| `--port <filtro>` | Filtro del puerto MIDI (por defecto `MPC Studio Public`) |
| `--list` | Lista los puertos MIDI y sale |
| `--verbose` | Imprime cada golpe (`PAD A7 vel 96`) |
| `--library <carpeta>` | Raiz del BROWSE (se puede repetir; cada una es una raiz) |
| `--projects <carpeta>` | Carpeta de proyectos y autosave (por defecto `./projects`) |
| `--no-restore` | No restaura la sesion anterior (`_autosave`) al arrancar. Con `--kit` tampoco se restaura |

Sin `--kit`, el banco A es el kit sintetizado (hats 4/5 en choke 1; bajos 12-15 monofónicos,
NoteOn con release 80 ms). Los demás bancos están vacíos.

### Controles

Los LEDs de botón usan 0 apagado, 1 tenue, 2 encendido.

| Control | Función | LED |
|---|---|---|
| Pads | Golpe con la velocity del pad (o 127 con FULL LEVEL). La presión (polytouch/aftertouch) cambia la velocity del note repeat. Parpadean al golpearlos y cuando los dispara la secuencia | |
| BANK A-E / B-F / C-G / D-H | Banco A-D; con SHIFT, E-H | Banco actual 2, el resto 1 |
| FULL LEVEL | Alterna velocity fija 127 | Encendido si activo |
| PLAY | Reproduce desde la posición actual. Con REC armado: cuenta previa (1 compás) y graba | Encendido si el transporte no está parado |
| PLAY START | Reproduce desde el inicio (y graba si REC está armado) | |
| STOP | Para. Un segundo STOP con el transporte parado vuelve al inicio y corta las notas | |
| RECORD | Arma/desarma la grabación | Tenue = armado; encendido = grabando; parpadeo (~4 Hz) = cuenta previa |
| OVERDUB | En reproducción entra o sale de la grabación sin parar (arma y graba al instante, sin cuenta previa; es `setRecordArmed` en marcha). Parado: aviso `PLAY FIRST` | Encendido grabando, tenue reproduciendo |
| ERASE (mantenido) | Mientras se mantiene, los pads que pulses borran sus eventos al pasar el cabezal (no suenan ni se graban) | Encendido mientras se mantiene |
| UNDO | Deshace un nivel (hasta 16). Aviso `UNDO 3/16` (niveles que quedan). SHIFT + UNDO = **rehace** (`REDO`); cualquier cambio nuevo vacía el redo. Con SHIFT + ERASE se borra la secuencia (ver ERASE) | Tenue si hay algo que deshacer |
| TAP TEMPO | Marca el tempo (media de los últimos 4 intervalos). TAP mantenido + jog = BPM ±1; TAP + SHIFT + jog = ±0,1. SHIFT + TAP recorre el metrónomo Off → Rec → On (por defecto Rec: click en la cuenta previa y al grabar; On: también al reproducir). La cuenta previa siempre está activa | |
| QUANTIZE | Un toque alterna el quantize de grabación. Si mientras está pulsado se toca el strip, solo elige el grid y NO alterna | Encendido si activo |
| NOTE REPEAT (mantenido) | Repite los pads mantenidos al grid actual. SHIFT + NOTE REPEAT lo deja fijo o lo libera | Encendido mientras está activo |
| Touch strip | Con QUANTIZE o NOTE REPEAT mantenido: elige el grid (8 zonas: 1/4, 1/4T, 1/8, 1/8T, 1/16, 1/16T, 1/32, 1/32T; vale para quantize y repeat). Sin ellos, según el modo del strip (botón del strip): TUNE afina el pad seleccionado de -12 a +12 semitonos (punto muerto de ±0,3 en el centro), VOL el master o FOCO el campo con foco | LEDs 103-110: el grid actual a 127 si quantize o repeat están activos o se mantienen sus botones. LEDs 57-65: avance del loop al reproducir (uno encendido con estela tenue); 1 s tras tocar el strip, la afinación |
| MODE (mantenido) + pad | Cambia de página: 1 MAIN, 2 SAMPLE, 3 REC IN, 4 BROWSE, 5 PROGRAM, 6 SEQ, 7 STEP, 8 SONG, 9 MIXER, 10 PAD MUTE, 11 TRACK MUTE, 12 NEXT SEQ, 13 MACH (máquina de muestreo), 16 AJUSTES (14-15 sin uso). El LCD muestra el mapa y los pads se iluminan como mapa; mientras tanto los pads no suenan ni graban. Soltar MODE sin pad deja la página como estaba | MODE encendido mientras se mantiene |
| MAIN · BROWSE · PROGRAM SELECT | Van a su página (BROWSE es el browser real, ver abajo) | Encendido en su página |
| BROWSE (página) | **Jog**: mueve la selección (SHIFT o jog pulsado + girar = ±8). **Pulsar el jog** (la acción ocurre al SOLTAR, y solo si no se giró mientras estaba pulsado): carpeta = entra; audio = lo carga en el pad seleccionado; proyecto = pide `LOAD? JOG=OK` y una segunda pulsación lo carga (moverse o cualquier tecla cancela). **SHIFT + pulsar el jog**: preescucha automática on/off (`PREVIEW OFF`). **NUDGE <**: carpeta padre (en una raíz no hace nada); **NUDGE >**: entra si es carpeta. **PLUS / MINUS**: cambian de raíz (las de la biblioteca y `PROYECTOS`, circular). **Golpear un pad**: carga el archivo seleccionado en ESE pad (lo selecciona y suena una vez al terminar; no se graba); con una carpeta o un proyecto seleccionado el pad suena normal. **SHIFT + BROWSE**: carpeta padre (como NUDGE <; aviso `UP`, o `ROOT` si ya estás en una raíz). **SHIFT + MAIN**: guardar proyecto desde cualquier página, también BROWSE (`SAVE PROJ_003? JOG=OK`; pulsar el jog guarda y avisa `SAVED`; cualquier otra tecla cancela); SHIFT + BROWSE fuera de la página BROWSE también guarda. Mensajes: `LOADED A06`, `ERROR: ...` | |
| PAD MUTE | Alterna el modo PAD MUTE (si ya estás, vuelve a la página anterior). En él cada golpe de pad silencia/activa ese slot (no suena ni en vivo ni en la secuencia ni con repeat, ni se graba); el LED del pad se apaga casi del todo si está silenciado | Encendido en PAD MUTE |
| NUDGE < / > | Mueven el foco al campo editable anterior/siguiente de la página (dan la vuelta) | |
| Jog | Ajusta el campo con foco; **SHIFT + jog = fino**; **mantener el jog pulsado (nota 111) + girar = paso grueso**; pulsar el jog = "enter" del campo (si lo tiene); **SHIFT + pulsar el jog = valor por defecto** del campo. La acción de "pulsar" se ejecuta AL SOLTAR el jog (nota off) y solo si no se giró mientras estaba pulsado (si se giró, al soltar no pasa nada); lo mismo vale para el `JOG=OK` de las confirmaciones. **Aceleración**: más de 6 pasos del jog en 100 ms multiplican x4 el paso NORMAL de los campos numéricos continuos (no de las enumeraciones, ni del paso fino/grueso, ni de la navegación del BROWSE, donde basta SHIFT/jog pulsado = ±8). Pasos (normal / fino SHIFT / grueso jog pulsado): tempo 1 / 0,1 / 10; swing 1 / 0,5 / 10; Vol master 1 dB / 1 / 10; tune 1 st / 0,1 / 12 (octava; también con TUNE mantenido); Vol pad 1 dB / 0,1 / 10; pan 2 / 1 / 20; atk, dec, rel, fdecay 10 ms / 1 / 100; sus, velsens, reso 5 % / 1 / 25; start y end ~10 ms / 1 ms / 100 ms; cutoff 1/3 de octava / 1/12 / 1 octava; fenv 0,5 / 0,1 / 2 oct; `rate` 100 Hz / 10 / 500; `outlp` 250 Hz / 25 / 500; `outq` 0,02 / 0,01 / 0,10; drive 5 % / 1 / 25; TAP + jog BPM 1 / 0,1 / 10. Enumeraciones y listas (Loop, Tc, Click, Pad, l16, Scale, Root, Oct, mach, bits, interp, ftype, choke): normal ±1, grueso ±4 opciones (en listas cortas llega al extremo); SHIFT no cambia el paso. MAIN: Tempo (jog ±1, fino ±0,1), Loop, Tc, Swing, Click, Vol (master, dB; sustituye al antiguo jog=volumen), Pad y `l16` (tipo de 16 LEVELS: VEL/TUNE/FILT/DECAY). PROGRAM: Pad, Sample, Len, Tune, Vol, Pan, Mode, Poly, Choke, Atk, Dec, Sus, Rel, Start, End, VelSens y el filtro: `ftype` (OFF/LP/HP/BP), `cutoff` (20 Hz a 20 kHz, un clic = 1/3 de octava, fino 1/12), `reso` (0..100 %), `fenv` (±4,0 octavas, paso 0,5, fino 0,1) y `fdecay` (ms) | |
| PLUS / MINUS | ±1 paso sobre el campo con foco (con el foco en Loop siguen cambiando la longitud 1-2-4-8, solo parado; en marcha avisa `STOP FIRST`) | |
| SAMPLE START / SAMPLE END | Abren la página SAMPLE (editar y trocear, ver "Edición de samples") con el foco en Start / End del pad seleccionado | |
| TUNE (mantenido) + jog o strip | Afina el pad seleccionado (jog ±1 st, SHIFT ±0,1; mensaje `TUNE +3 st`) | Encendido mientras se mantiene |
| COPY (mantenido) + pad A + pad B | Copia el pad A (sample y parámetros) al B (`COPY A06>A09`); los pads no suenan | Encendido mientras se mantiene |
| ERASE (mantenido) + pad, parado | Borra todos los eventos de ese pad de la secuencia (con UNDO). En marcha: como antes | |
| SHIFT + ERASE | Borra TODA la secuencia (`CLEAR`; se recupera con UNDO). No deja ERASE mantenido | |
| 16 LEVELS | Alterna: los 16 pads tocan el último pad seleccionado variando según el **tipo** (pad k = 0..15; todo se graba con sus modificadores): **VEL** velocity (k+1)·8−1 (7 … 127); **TUNE** el pad k toca el grado k de la **escala** (campos `scale`, `root`, `oct` de MAIN): `tune = root + 12·oct + 12·(k / n) + intervalo[k % n]` (n = notas de la escala; recortado a ±48 st); con CHROM, C y oct 0 queda +k st (pad 1 = tono original; el sample se considera afinado en C de la octava 0, así que el Tune del pad sigue sirviendo para afinarlo); velocity del golpe, o 100; **FILTER** corte 80·2^(k/2) Hz (80 Hz … 14,5 kHz; si el pad tiene el filtro en OFF suena como LP); **DECAY** `length` = (k+1)/16 de la duración del sample (+ release de 10 ms). SHIFT + 16 LEVELS recorre el tipo (`16L: TUNE`); también se cambia con el campo `l16` de MAIN. Escalas (`scale`, el jog da la vuelta): CHROM, MAJ, MIN, HARM (menor armónica), MELM (menor melódica), DORI, PHRY, LYDI, MIXO, LOCR, PMAJ, PMIN (pentatónicas), BLUE, HIRA (hirajoshi), WHOL (tonos enteros); `root` C..B (circular, `ROOT: D`), `oct` −2..+2 (`OCT: +1`), mensaje `SCALE: DORIAN`. Los LEDs de los pads muestran un degradado del tipo (en TUNE, la tónica de cada octava en blanco y el resto en arcoíris atenuado) | Encendido si activo |
| LOCATE · SEEK << >> | Al inicio sin parar · un compás atrás / adelante (dentro del loop, sin dar la vuelta) | |
| ZOOM | Abre SAMPLE con el foco en `zoom` (PLUS / MINUS o el jog lo cambian) | |
| REC · STOP · jog (página REC IN) | Ver "REC IN: samplear": REC arma/empieza/para y guarda, STOP cancela, pulsar el jog en `rec` = REC, el jog en DONE abre SAMPLE | REC: parpadeo ARMED, fijo RECORDING |
| TRACK SELECT · SAMPLE SELECT | Pendientes: muestran `M5` y `M3` | |
| Botón del touch strip | Recorre el modo del strip: TUNE (afina el pad seleccionado), VOL (master), FOCO (el campo con foco, de 0 a 1 sobre su rango), FILTER (corte del pad seleccionado, 40 Hz a 18 kHz en escala log; si el filtro estaba en OFF lo pone en LP; aviso `CUT 1.2k`) y PITCH (pitch bend en vivo del pad seleccionado: ±2 st relativos al primer contacto, ±0,5 con SHIFT; al soltar el dedo —nota 78 off— vuelve a 0); mensaje `STRIP: TUNE` | Los LEDs del strip muestran la posición del dedo (en PITCH, también el centro) |

**BROWSE** (LCD): título `BROWSE` + carpeta actual, 5 líneas con la selección en inverso (`[D] ` delante de las carpetas), pie `2.53s 44k ST >A06` (duración, kHz, `ST`/`MO` y pad destino; antes de decodificar muestra el tamaño), `PROJ` o `DIR`, y `LOADING...` mientras el trabajador está ocupado. Sin biblioteca: `SIN BIBLIOTECA`.

El LCD (160x80, "estilo C": dos tonos con paleta verde/ámbar/azul, se redibuja como mucho cada 100 ms y solo si
cambia) sigue a la página activa. **MAIN**: título `MAIN` + posición `B002.3`, TEMPO grande, estado (`REC`, `CNT 3`,
`PLAY`, `STOP`, `ARM`), pad seleccionado con su velocity, `Q1/16 SW56 CK REC RPT`, mini onda del pad con cursor al sonar,
`LOOP`/`VOL` y la barra del loop. Con 16 LEVELS activo (o con el foco en `l16`) la fila del pad muestra `16L <tipo>` en lugar del nombre; con 16L TUNE activo o el foco en `scale`/`root`/`oct` muestra `16L TUNE MIN D` (+ octava si no es 0) con el campo con foco en inverso. El campo con foco va en vídeo inverso. **PROGRAM**: `PAD A06` + nombre del sample y la
lista de campos con desplazamiento. **MODE** (mantenido): rejilla 4x4 con la disposición física de los pads. **PAD MUTE**:
rejilla 4x4 con los nombres (5 letras) y los silenciados en inverso con una `M`. El resto: `EN CONSTRUCCION` y el hito
(`M3`..`M6`; REC IN y SAMPLE ya son reales). Los avisos de ~1,5 s (`LEN 4 BARS`, `UNDO`, `TEMPO 92.0`, `CLICK REC`, `STOP FIRST`, `BANK B`, `GRID 1/8`,
`TUNE +3 st`, `STRIP: VOL`...) van en una línea inversa abajo. Se quitan VOX, CPU y los medidores (siguen en `status()`).
Medido: un frame MAIN/PROGRAM/MODE ocupa ~1,8-2,1 KB de PNG en total (un frame en blanco ya son ~0,87 KB con este
codificador) y cada trozo queda por debajo de 0,5 KB de SysEx.

### Graba tu primer beat en 5 pasos

1. Ejecuta `mk2play --bpm 100` (o marca el tempo con TAP TEMPO) y, si quieres, elige la longitud con
   PLUS/MINUS con el foco en Loop (parado). El click ya suena al grabar (modo Rec); con SHIFT + TAP lo pasas a On (siempre) u Off. Ajusta el tempo con el jog (foco en Tempo; SHIFT = fino) o con TAP mantenido + jog.
2. Pulsa QUANTIZE (un toque) para que lo grabado caiga en la rejilla; para cambiar el grid, mantén
   QUANTIZE y desliza el dedo por el touch strip (1/16 por defecto).
3. Pulsa RECORD (LED tenue) y luego PLAY: sonarán 4 clicks de cuenta previa (parpadeo del LED) y
   empieza a grabar.
4. Toca el kick, la caja y los hats en los pads; el loop se repite y lo grabado suena en la
   siguiente vuelta. Para hats rápidos mantén NOTE REPEAT mientras golpeas el pad.
5. Pulsa RECORD de nuevo para dejar de grabar (sigue sonando) o STOP. Si algo no te gusta: UNDO, o
   mantén ERASE y pulsa el pad que quieres quitar mientras el cabezal pasa por sus golpes. Con
   OVERDUB entras y sales de la grabación sin parar el loop.

Para usar un kit propio: pon los `.wav` en una carpeta (nombres ordenados como quieras que caigan en
los pads 1-16) y ejecuta `mk2play --kit C:\mis\samples`. Los WAV se remuestrean al reproducirse.

Requiere el MK2 conectado y una salida de audio; si falta alguno sale con código 1 y un mensaje.

REC IN (samplear): `mk2play --list-inputs` lista las entradas de audio (solo enumera, no abre ninguna) y `--input N` elige la
entrada por su índice en esa lista (por defecto 0 = la predeterminada de Windows; equivale al campo `dev` de la página). El
micrófono solo se abre al entrar en la página REC IN o al armar una toma.
Ctrl+C: para el transporte, corta las notas, para el audio, apaga pads y LEDs, pone el LCD en negro
y cierra el MIDI. La latencia de salida estimada del audio se compensa al grabar
(`setLatencyCompensationMs`).

### API para una UI anfitriona (`Groovebox`)

Sin necesidad de MK2 conectado (cualquier hilo salvo el de audio; mutex corto): `hostPadDown(slot, vel)` /
`hostPadUp(slot)` (slot absoluto 0..127; mismo camino que un pad del MK2: FULL LEVEL, grabación, repeat,
erase, último pad/nombre/velocity en `status()`), `hostPlayFromStart`, `hostToggleFullLevel`,
`hostSetNoteRepeat(active, Grid)` (latch; activo si lo pide la UI o el NOTE REPEAT del MK2),
`hostTapTempo`, `hostSetQuantize(on, Grid)`, `hostSetLengthBars(1/2/4/8)` (solo parado). Páginas (el MK2 y la tablet llegan al mismo estado): `page()` (`PageView`: modo, título, foco, `modeMenu` y campos id/etiqueta/valor/editable), `setMode`/`setModeById`, `focusField`, `adjustField(index, delta, fine)` (enfoca), `fieldDefault`, `pressEnter`, `toggleSlotMute(slot)`, `selectSlot(slot)` (sin sonar) y `setLcdPalette(0..2)`. `GrooveboxStatus` añade `selectedSlot`, `stripMode` (`tune vol focus filter pitch`), `levels16`, `levels16Type` (`vel tune filter decay`), `scale` (índice), `root`, `oct`, `levels16Labels` (16 etiquetas "D3", "E3"... con 16 LEVELS en TUNE, octava base 3 con el tune 0 = C3; vacío si no aplica), `undoDepth`, `redoDepth`, `redoAvailable`, `lcdPalette` y `padMutes` (banco visible). Con 16 LEVELS activo, `hostPadDown` del pad k aplica en el núcleo el slot y el tipo activo (VEL: velocity (k+1)·8−1; TUNE/FILTER/DECAY: modificadores del golpe con la velocity recibida). `hostUndo` (un nivel), `hostRedo`, `hostClearSequence`, `hostToggleLevels16`, `hostSetLevels16Type(id)`, `hostSetScale(id)` (`scaleId`: `chromatic major minor harmonic_minor melodic_minor dorian phrygian lydian mixolydian locrian penta_major penta_minor blues hirajoshi whole_tone`), `hostSetRoot`, `hostSetOct`, `noteName(k)` (más las funciones libres `scaleTune`, `scaleOffset`, `noteLabel`...) y `hostPadDownMod(slot, vel, tune, cutoff, length)` (modificadores explícitos, recortados al rango; no reinterpreta el pad con 16 LEVELS). Ids de campos: MAIN `tempo loop tc swing click vol pad l16 scale root oct mach`; PROGRAM `pad sample len tune vol pan mode poly choke atk dec sus rel start end velsens ftype cutoff reso fenv fdecay mach` (`sample` y `len` no editables; start/end/len en segundos); MACHINE `mach rate bits interp aa outlp drive res dither` (ver "Máquinas de muestreo"). Los grids de
quantize y repeat son independientes salvo con el strip del MK2, que fija ambos.
Info de samples: `slotName(slot)`, `slotInfo(slot)` (`SlotSampleInfo`: frames, sampleRate, channels,
seconds), `slotPeaks(slot, buckets, out)` (pico 0..1 por bloque; 512 buckets en ~0,02 ms) y
`triggerCount(slot)`. `GrooveboxStatus` añade `loopPos` (0..1) y `swing`; sin controlador, `message`
recoge los avisos del host (`STOP FIRST`, `LEN 4 BARS`...).

### Browser, preescucha y proyectos (`Groovebox`)

**Hilos.** La E/S y la decodificación (listar carpetas, leer y decodificar WAV, preescucha, guardar/cargar proyectos, autosave) ocurren SOLO en un hilo trabajador propio del `Groovebox` (se crea en `setMediaLibrary`). El hilo de audio y el callback MIDI solo encolan trabajos y mueven la selección dentro de la lista ya cargada. Orden de locks: `ctlMu` -> (`smpMu` | `statusMu` | `qMu` | `jobMu`).

**Preescucha.** Al pararse 150 ms (reloj de las opciones) en un archivo de audio con la página BROWSE activa, el trabajador lo decodifica y llama a `Engine::previewPlay(shared_ptr<const Sample>)`: un canal de una voz, independiente de los 128 slots, a -6 dB fijos, remuestreo lineal y fades de 3 ms (entrada) y 15 ms (salida). Al cambiar la selección se llama a `previewStop()` (fade). Tiempo real: `process()` solo mueve `shared_ptr` por colas SPSC preasignadas; el sample soltado vuelve por una cola de basura (`collectPreviewGarbage()`), nunca se destruye en el hilo de audio (comprobado con el contador de reservas). `previewActive()` y `previewStartCount()` son atómicos para pruebas. `EngineStatus::seqRevision` sube con cada cambio de la secuencia (snapshot de undo, undo, redo).

**Cargar en un pad.** WAV (por extensión `.wav`/`.wave`): `read` + `loadWavFromMemory`; el resto: `decodeToWav` + `loadWavFromMemory`. Límite: 5 minutos de audio (`ERROR: MAS DE 5 MIN`). Los `PadParams` del slot se conservan salvo `sampleStart`/`sampleEnd`, que vuelven a 0. Se recuerda la ruta de origen (`source` en el proyecto).

**Lector de WAV (`loadWavFromMemory`).** Tolera WAV de DAWs y grabadoras: chunks extra antes o después de `data` (`bext`, `JUNK`, `PAD `, `LIST/INFO`, `iXML`, `acid`, `smpl`, `cue `, también de tamaño impar con su relleno), `fmt ` de 16, 18 o 40 bytes, 24 bits empaquetado o en contenedor de 32 (EXTENSIBLE), mono/estéreo/multicanal (se toman los 2 primeros) y de 8 kHz a 192 kHz. **Política (cambiada, antes era estricta):** un `data` con tamaño 0, `0xFFFFFFFF` (escritura en streaming) o mayor que lo que queda del archivo (grabadoras cortadas) ya NO se rechaza: se usa hasta el final del archivo (descartando el frame incompleto) y se deja un aviso en `Sample::warning`; hace falta al menos 1 frame. Un chunk previo a `data` que se sale del archivo, o un `fmt` roto, siguen siendo error. `acid` (tempo) y el primer loop de `smpl` se guardan en `Sample::acidBpm` y `Sample::hasLoop/loopStart/loopEnd` para uso futuro.

**Proyectos.** `projectsDir()/<nombre>/project.json` + `samples/NNN_<nombre seguro>.wav` (float32, sin pérdida: `writeWavFloat32`). Guardar escribe en `_tmp_<nombre>` y renombra sobre el anterior (con marcha atrás si falla). Cargar valida TODO (JSON, rangos, rutas, cada WAV) antes de tocar el estado; si falla no cambia nada. Con el audio en marcha y el transporte parado (si estaba en marcha, se para) se aplica todo de una vez bajo `ctlMu`. La carga de la secuencia es deshacible (`loadSequence` guarda un snapshot de undo). Nombres: se sanean (`\ / : * ? " < > |`, controles, puntos/espacios en los extremos, `_` iniciales, nombres reservados de Windows; máx. 48 bytes); sin nombre = el actual o `PROJ_001`, `PROJ_002`... `_autosave` se muestra como `SESION ANTERIOR`.

**Autosave.** Cada 60 s (reloj de las opciones), si hay cambios (`project.dirty`) y el transporte está parado, el trabajador guarda en `projectsDir()/_autosave`. `flushAutosave()` (también en `detachController()` y al destruir) guarda ahora si hay cambios; necesita el audio en marcha para leer la secuencia (si no, usa la última leída o, sin eventos, una secuencia vacía). `restoreAutosave()` carga `_autosave` (`SESION RESTAURADA`; el proyecto sigue marcado como cambiado). "Cambios" = firma del estado (parámetros de pads, mutes, tempo, swing, quantize, loop, click, escala, volumen, samples) + `seqRevision`/`eventCount`; la referencia se fija al construir, tras `prepareAudio`, al guardar y al cargar.

### Edición de samples (página SAMPLE, M3-A)

La página SAMPLE (MODE + pad 2, `sample`) edita el sample del pad seleccionado. El estado vive en `Groovebox` (el MK2 y la tablet comparten el mismo) y se reinicia al cambiar de pad o de sample (los ajustes de troceo se conservan). **Hilos:** el análisis de transitorios, las copias de audio (apply NEW, crop) y apply/crop corren en el trabajador; `process()` no reserva (la audición usa el canal de preescucha del Engine).

- **Región y cortes.** `start`/`end` en frames del sample (al abrir, los de `sampleStart/sampleEnd` del pad). `slices` = frames de INICIO de cada slice, ordenados, el primero siempre `start`; el último slice acaba en `end` (la lista no incluye un frame final). Índices desde 0. `cursor` en frames; `zoom` 1..64× centrado en el cursor.
- **Troceo** (`chop`): `equal` (count partes iguales), `trans` (transitorios), `bpm` (rejilla de `bars` × 16 semicorcheas con el `acidBpm` del sample, o la región entre `bars` compases de 4/4 si no hay; se agrupa según `count`: count 16 con bars 1 = semicorcheas) y `manual`. `count` 2..64 (por defecto 8), `sens` 0..100 %, `bars` 1..16. Cambiar chop/count/sens/bars/start/end recalcula (TRANS en el trabajador: cada cambio cancela el análisis anterior y las peticiones pendientes se sustituyen, así arrastrar start/end cada 120 ms no apila análisis). Editar cortes a mano (`sliceAdd/Remove/Move/Clear`) pasa a `manual` conservando los cortes. El corte 0 (start) no se quita; máximo 64.
- **Detector de transitorios.** Mezcla mono con preénfasis (`y = x − 0.97·x[−1]`), energía en bloques de 1 ms y ventana de 4 ms, nivel en dB relativo al máximo (piso −50 dB). Onset = subida en dB respecto al máximo de los 12 ms anteriores. Umbral adaptativo según `sens`: subida mínima 12 → 4 dB, puerta de nivel −18 → −50 dB re máximo, más 2 → 0,5 veces la subida media local (±200 ms). Máximos locales (±6 ms), refinado en frames al primero que supera el 15 % del pico de los 10 ms siguientes, ajuste al cruce por cero más cercano (±2 ms). Se eligen los más fuertes hasta `count − 1` (máx. 63) respetando 30 ms mínimos entre cortes y con start/end. Con silencio digital no devuelve nada.
- **Audición** (`sampleAudition`, y los pads 1..16 del MK2 en la página): `Engine::previewPlayRegion(sample, start, end)`, el canal de preescucha (una voz, −6 dB, lineal, fades de 3 ms entrada / 15 ms salida y 4 ms al final de la región). No usa slots ni la secuencia: no se graba, no dispara `triggerCount` y no afecta a las voces. Golpear un pad selecciona ese slice (y mueve el cursor a su inicio). Salir de la página la corta. No aplica tune/filtro/vol del pad.
- **apply** (`sampleApply(dest, "pads"|"new")`): asigna los slices a los pads desde `dest` (por defecto pad 1 del banco siguiente al del sample; si no existe, el del banco actual; se recorta a los 128 slots). `pads` = no destructivo: todos al MISMO `Sample` (mismo puntero) con su `sampleStart/sampleEnd`; `new` = cada slice como sample propio recortado (copia en el trabajador). Los pads heredan los `PadParams` del pad origen; nombre `"<nombre> #3"`. Una entrada de deshacer (los pads anteriores) que restaura el campo `undo`.
- **crop** (`sampleCrop`): recorte destructivo a start..end; respaldo de un nivel por pad (se pierde al cambiar el sample del pad por otra vía) que restaura `undo`. El campo `undo` deshace lo más reciente entre apply y crop, sin confirmación.
- **Campos** (`page.fields`): `pad start end chop count sens bars slice zoom dest amode apply crop undo`. `start/end/slice(MANUAL)` mueven con paso dependiente del zoom (normal = 1/200 de la vista, fino 1/4000, grueso x10). `slice`: el jog elige slice (en MANUAL mueve el cursor); pulsar el jog corta en el cursor, SHIFT + pulsar quita el corte más cercano. `apply`/`crop` piden confirmación en el MK2 y en la tablet vía `pressEnter` (segundo ENTER = OK): `APPLY 8>B01? JOG=OK`, `CROP A06? JOG=OK`. El strip en FOCO mueve el cursor por todo el sample. En el LCD del MK2: onda de la vista con start/end (corchetes), cortes numerados, slice seleccionado en inverso, cursor y tres filas de campos; los pads se encienden por slice.
- **API** (`Groovebox`): `sampleSetStart/End`, `sliceAdd/Remove/Move/Clear`, `sampleChop(mode,count,sens,bars)`, `sampleSelectSlice`, `sampleSetCursor`, `sampleApply(dest, mode)`, `sampleCrop`, `sampleAudition(index)` (−1 región, −2 parar), `slotPeaksRange(slot, from, to, buckets, out)`, `slotSample(slot)`, `loadSampleToSlot(slot, sample, name)`; `status().sampleEdit` (`SampleEditStatus`). JNI/`statusJson`:

```json
"sampleEdit": {"slot":5,"name":"amen","frames":121000,"rate":44100,"channels":2,
  "start":0,"end":121000,"slices":[0,15125,30250,45375,60500,75625,90750,105875],"sel":2,"cursor":30250,
  "chop":"equal","count":8,"sens":50,"bars":1,"bpm":95.0,"zoom":1,
  "dest":16,"amode":"pads","busy":false,"cropUndo":false,"applyUndo":false}
```
Con el pad vacío: `"sampleEdit": {"slot":5,"frames":0}`.

**Proyectos.** Los pads de un apply en modo PADS comparten el `Sample`: `saveProjectDir` escribe UN solo WAV por puntero de `Sample` (los slots que lo comparten apuntan al mismo `file`) y `loadProjectDir` lee cada archivo una vez y reparte el mismo puntero. El formato no cambia (versión 2; los proyectos con un archivo por slot siguen cargando igual).

### REC IN: samplear (M4)

Página `recin` (MODE + pad 3). El anfitrión presta la entrada (`setAudioInput(shared_ptr<AudioInput>)`: `WasapiInput` en
mk2play, `AAudioInput` en Android) y la lista de entradas (`setInputDevices`, `id` 0 = la de por defecto; `dev` = su id
real, que va a `InputConfig::deviceId`). La entrada **solo se abre** mientras la página está abierta con fuente INPUT o hay
una toma armada/grabando, y se cierra después (medidores en vivo sin micrófono abierto el resto del tiempo).

Campos (ids de `page.fields`, todos editables; los deltas grandes se quedan en el extremo, no dan la vuelta):

| id | Valores | Por defecto |
|---|---|---|
| `src` | INPUT / RESAMPLE (salida master del Engine) | INPUT |
| `dev` | índice en la lista de dispositivos (statusJson `recIn.dev` = su id) | 0 |
| `gain` | -24..+24 dB (se aplica en el callback de captura; los medidores lo incluyen) | 0 |
| `ch` | MONO / ST | ST |
| `mode` | NOW (al instante) / THRESH (al superar el umbral, con 10 ms previos) / SYNC | NOW |
| `thresh` | -60..0 dBFS | -24 |
| `len` | FREE, 1/2, 1, 2, 4, 8, 16 compases (según el BPM al armar); FREE crece hasta 5 min | FREE |
| `cin` | cuenta previa ON/OFF (solo SYNC con el transporte parado) | OFF |
| `mon` / `monvol` | monitor de la entrada en la salida / -60..0 dB | OFF / -12 |
| `dest` | slot destino (por defecto el primer pad VACÍO del banco actual; si no hay, el seleccionado) | auto |
| `trim` / `norm` | recorta el silencio inicial y final por debajo de thresh-6 dB / normaliza a -1 dBFS | ON / ON |
| `rec` | enter = REC | |
| `undo` | enter = restaura el contenido anterior de `dest` (sin confirmación) | |

En todos los casos se aplica un fade de 2 ms en los bordes. La toma se guarda a la frecuencia de la fuente (la del
dispositivo de entrada, o la del Engine con RESAMPLE).

- **REC** en esta página: arma o empieza (NOW empieza ya; THRESH y SYNC quedan ARMED); armado = cancela; grabando = para y
  guarda. **STOP** = cancelar sin guardar. En las demás páginas REC sigue siendo el del secuenciador. **Pulsar el jog en el
  campo `rec`** = REC. LED de REC: parpadeo en ARMED, fijo en RECORDING.
- Al terminar (**DONE**) el sample va a `dest` con el nombre `REC_001`... (siguiente número libre), `dest` queda seleccionado
  y sale el aviso `REC > B04 · JOG=EDIT`; **pulsar el jog en ese estado** abre la página SAMPLE de ese pad para trocearlo
  (salvo con el foco en `undo`). El respaldo del pad anterior (`undo`) es de un nivel y se descarta si el pad cambió.
- **Estados**: IDLE, ARMED, RECORDING, PROCESSING, DONE, ERROR (`SIN PERMISO DE MICROFONO`, `SIN ENTRADA DE AUDIO`,
  `ENTRADA: ...`, `NADA GRABADO`). Sin permiso (`setRecPermission(false)`) INPUT da error y RESAMPLE sigue funcionando.
- **SYNC**: con el transporte en marcha empieza en el siguiente compás; con el transporte parado y `cin` ON arranca el
  transporte con su cuenta previa (1 compás de click) y empieza al acabar (después se para el transporte y se restaura el REC
  del secuenciador); parado y sin `cin` empieza al instante. Dura exactamente `len` compases. Con RESAMPLE el inicio es
  exacto a la muestra (el Engine marca el frame del compás en el tap del master); con INPUT es el inicio del bloque de captura
  en que el Engine ya había cruzado el compás (±1 burst + latencia de entrada, sin compensar).
- **LCD**: título `REC IN` + estado y tiempo (`REC 00:03.4`), medidores L/R (-60..0 dBFS) con la línea del umbral, la onda
  creciendo y tres filas de campos (`IN D1 +6dB ST NOW` / `T-24 2B CI- MON- V-12` / `>B04 TR+ NM+ REC UNDO`). Medido: 2,4 KB de
  PNG con una onda real, 2,7 KB con ruido denso (presupuesto < 3,4 KB).
- **Hilos y memoria** (`app/sample_recorder.*`): el callback de captura y `Engine::process` solo escriben en anillos SPSC
  preasignados (`mk2/engine/audio_ring.hpp`: captura 131072 frames estéreo ≈ 2,7 s a 48 kHz, tap del master 131072, monitor
  16384): sin reservas ni locks. Un hilo propio del grabador los vacía, reserva el buffer AL ARMAR (bloques de 65536 frames;
  con `len` fija se reserva entera, con FREE crece por bloques hasta 5 min), ejecuta la máquina de estados (umbral, compás,
  duración) y procesa la toma (recorte, normalizado, fades). `recPeaks` sale de una envolvente (un pico por 256 frames)
  que mantiene el hilo del grabador. El monitor (`mon`) mezcla la entrada en `renderAudio` (interpolación lineal si las
  frecuencias difieren); por defecto OFF por la realimentación con el micrófono.
- API: `recArm()` (= REC), `recStop()`, `recCancel()`, `recPeaks(buckets, out)` (solo lo grabado hasta ahora, o la toma
  terminada), `recFail(msg)`, `recInputActive()`, `recWaitIdle()` (pruebas) y `status().recIn` (`RecInStatus`). El Engine
  añade `setMasterTap(bool)`, `masterTap()`, `barCount()` y `barTapPos()`.
- Pruebas: `tests/test_recin.cpp` (`mk2_recin_tests`) con una `AudioInput` FALSA que inyecta señales conocidas (nunca se
  abre un micrófono real).

### Contrato browse/proyectos para JNI

El anfitrión (JNI, tablet) usa solo la API de `Groovebox`; nunca toca el disco por su cuenta salvo la implementación de `MediaLibrary`.

```cpp
// Biblioteca (include/mk2/app/media_library.hpp): ids opacos (ruta, content://...). Solo la llama el trabajador.
gb.setMediaLibrary(std::make_shared<MiBiblioteca>());   // roots() y projectsDir() se llaman aquí, una vez
gb.browseRoots();                  // nombres de las raíces + "PROYECTOS" (última)
gb.browseSetRoot(i);  gb.browseUp();
gb.browseOpen(i);                  // i = posición en la lista FILTRADA: carpeta entra, audio carga en selectedSlot, proyecto carga
gb.browseSelect(i);                // mueve la selección y dispara la preescucha (150 ms)
gb.browseLoadToSlot(i, slot);      // audio -> slot absoluto 0..127 (lo selecciona, no suena)
gb.browseSetFilter("kick");  gb.browsePreviewEnabled(true);
gb.saveProject("");                // "" = el actual o PROJ_001...; devuelve el nombre; aviso "SAVED" por message
gb.loadProject(id);  gb.listProjects();  gb.currentProjectName();
gb.isBusy();  gb.waitIdle();       // todo es asíncrono
gb.flushAutosave();  gb.restoreAutosave();
gb.setModeById("browse");          // la preescucha solo suena con la página BROWSE activa
```

`status()` añade los bloques `browse` y `project` (la UI los consulta periódicamente). JSON que debería generar el anfitrión a partir de `GrooveboxStatus`:

```json
{
  "browse": {
    "available": true,
    "root": 0, "rootName": "Samples",
    "roots": ["Samples", "Other", "PROYECTOS"],
    "path": ["Samples", "drums"],
    "entries": [ { "name": "kick.wav", "isDir": false, "isProject": false, "size": 88244 } ],
    "offset": 0,
    "sel": 3,
    "total": 450,
    "filter": "",
    "busy": false,
    "preview": true,
    "error": ""
  },
  "project": { "name": "PROJ_003", "dirty": false },
  "message": "LOADED A06"
}
```

- `entries` es una ventana de hasta 200 entradas (`kBrowseWindow`) alrededor de `sel`; `offset` es el índice (en la lista filtrada) de `entries[0]`, así que la entrada `i` de la ventana es el índice `offset + i` para `browseOpen/browseSelect/browseLoadToSlot`.
- `isProject = true` solo en la raíz `PROYECTOS` (`id` = nombre de carpeta: `listProjects()[k].id`); `_autosave` aparece como `SESION ANTERIOR`.
- `busy` = `isBusy()`: mientras sea `true` la lista puede estar vacía o desactualizada (listando). Los errores llegan en `browse.error` y como `message` `ERROR: ...` (`FORMATO NO SOPORTADO`, `MAS DE 5 MIN`, `FALTA samples/...`).
- `message` también lleva la confirmación pendiente del MK2 (`SAVE PROJ_003? JOG=OK`, `LOAD? JOG=OK`).
- `browseFooter()` devuelve el pie que muestra el MK2.

Formato de `project.json` (versión 3 desde M5-A: 16 secuencias y song, ver "Secuencias, STEP, NEXT SEQ, SONG y exportar"; el ejemplo siguiente es el de la versión 2, que se sigue leyendo; la versión 1 se sigue leyendo y deja la máquina en CLEAN con Res 960; la escritura es indentada, `swing` y los parámetros son floats exactos):

```json
{
  "version": 1, "name": "PROJ_003",
  "bpm": 123.4, "swing": 58.5,
  "quantize": { "on": true, "grid": 2 },
  "loopBars": 4, "clickMode": 2,
  "scale": 5, "root": 2, "oct": 1, "levels16Type": 1, "volumeDb": -6,
  "machine": { "preset": "v1226", "rate": 26040, "bits": 12, "interp": "drop", "aa": false, "outlp": 14500,
               "drive": 15, "res": 960, "dither": false, "outq": 0.55 },
  "slots": [ { "slot": 5, "file": "samples/005_kick.wav", "name": "kick", "source": "<id de origen>",
               "params": { "gainDb": 0, "pan": 0, "tuneSemis": 3, "mode": "oneshot", "poly": true, "chokeGroup": 0,
                           "attackMs": 0, "decayMs": 0, "sustain": 1, "releaseMs": 30, "velSens": 1,
                           "sampleStart": 0, "sampleEnd": 0, "filterType": 0, "cutoffHz": 20000, "reso": 0,
                           "filterEnvAmt": 0, "filterEnvDecayMs": 200, "machine": "global" } } ],
  "mutes": [3, 7],
  "sequence": [ { "tick": 100, "slot": 5, "vel": 100, "durTicks": 0, "tune": 0, "cutoff": 0, "length": 0 } ]
}
```

`machine` (global): `preset` = id (`clean v1226 v1240 v1644 lofi32 lofi16 lofi8 custom`); con un preset fijo manda la tabla y los campos son el punto de partida de CUSTOM; `params.machine` por pad = `"global"` o un id. `clickMode` 0 off / 1 rec / 2 on; `levels16Type` 0 vel / 1 tune / 2 filter / 3 decay; `grid` es el índice de `Grid` (0 = 1/4 ... 7 = 1/32T). `file` debe empezar por `samples/` y no puede contener `..`, `\` ni `:`. Parser: máx. 16 MB, profundidad 32, 262144 valores; hasta 8192 eventos por secuencia y 128 slots; los números fuera de rango se recortan y los enteros inválidos (slot, vel, tick...) rechazan el proyecto.

## Engine (secuenciador)

`mk2::Engine` (`include/mk2/engine/engine.hpp`) posee un `Sampler` (`engine.sampler()`) y le añade
transporte, grabación, note repeat, erase, undo y metrónomo. Es portable (sin APIs de plataforma).

**Hilos.** `process(out, frames, hostTimeNs)` corre en el hilo de audio: sin reservas, sin locks, sin
E/S, sin excepciones (comprobado con un `operator new` contador). El resto de métodos se llaman
desde cualquier hilo: toman un mutex (productor) y encolan en una cola SPSC; el hilo de audio los
ejecuta en orden, cada uno en su muestra. `hostTimeNs` es un reloj monótono en ns (QPC convertido) y
debe ser el mismo en `process`, `padDown`, `padUp` y `tapTempo`. La UI lee `snapshotStatus()`
(atomics relaxed, sin locks).

**Tiempo.** PPQ 960, compás 4/4 (3840 ticks), loop de 1/2/4/8/16/32 compases por secuencia (2 por defecto; ver "Secuencias, STEP, NEXT SEQ, SONG y exportar"), tempo 30-300
BPM (90). `ticksPerSample = bpm*960/(60*rate)`. Cada evento (secuencia, noteOff, click, repeat, fin
de loop) se dispara en su muestra exacta: `process` parte el bloque en sub-bloques y llama a
`Sampler::renderPart` entre eventos (tolerancia 1e-3 muestras por redondeo de doubles).

```cpp
mk2::Engine eng;
eng.prepare(48000, 512);
eng.sampler().setSample(0, kick);                  // samples/parámetros como antes
eng.setTempo(120); eng.setRecordArmed(true); eng.play();   // cuenta previa y luego graba
// hilo de audio: eng.process(out, frames, qpcNs);
// hilo MIDI:     eng.padDown(slot, vel, qpcNs); eng.padUp(slot, qpcNs); eng.padPressure(slot, v);
const mk2::EngineStatus st = eng.snapshotStatus(); // transporte, bar:beat:tick, tempo, eventos, undo...
```

| API | Notas |
|---|---|
| `prepare(rate, maxBlock)` | Con el audio parado; reinicia todo |
| `padDown/padUp/padPressure` | `padDown` suena en el siguiente `process` (ver abajo) |
| `play()`, `playFromStart()`, `stop()`, `stopAndRewind()`, `setRecordArmed(b)` | Armado + play = cuenta previa (si está activa) y luego overdub. `stopAndRewind`: parado vuelve al inicio y corta las notas. Armar/desarmar en marcha alterna Playing/Recording |
| `setTimingRes(960 \| 96)` | Resolución de timing: con 96 (estilo MPC60) los golpes grabados en vivo se redondean a la rejilla de 10 ticks (960/96) tras la cuantización. Es la resolución interna, no cuantización musical; lo ya grabado no cambia; `prepare` la devuelve a 960 |
| `setTempo`, `tapTempo(ns)`, `setLengthBars(1/2/4/8/16/32)` | Tap: media de los últimos 4 intervalos (4 taps a 500 ms = 120 BPM); se reinicia si pasan más de 2 s. Longitud solo con el transporte parado |
| `setQuantize(on, Grid)`, `setSwing(50..75)` | Redondea a la rejilla más cercana; swing retrasa los pasos impares de 1/8 y 1/16 en `(swing-50)/50*grid` |
| `setNoteRepeat(on, Grid)` | Cada pad mantenido se redispara en cada múltiplo del grid. En marcha: alineado al tick del loop (primer golpe en la siguiente línea de rejilla); parado/cuenta previa: reloj libre que empieza en el primer pad (golpe inmediato). Velocity = última `padPressure` posterior al `padDown`, si no la inicial. Se graban si se graba (no se les aplica swing) |
| `setMetronome(ClickMode, countIn)` | `ClickMode`: `Off`, `RecOnly` (click en la cuenta previa y mientras se graba) o `Always` (también al reproducir). Existe un overload `setMetronome(bool, countIn)` (true = `Always`). Click procedural (seno con caída de 15 ms, 1500 Hz tiempo 1 y 1000 Hz resto, -12 dBFS) mezclado tras el sampler. Cuenta previa: 1 compás (4 clicks) si `countIn`, sea cual sea el modo. `EngineStatus::clickMode` (y `clickOn` = modo != Off) |
| `triggerCount(slot)` | Contador (atómico relaxed) de disparos por slot desde el hilo de audio (secuencia, repeat y pads); la UI lo compara con su última lectura para destellar los pads |
| `setErase(held)`, `clearSequence()`, `undo()`, `redo()`, `setLatencyCompensationMs(ms)` | Erase: con transporte en marcha borra los eventos de los slots mantenidos que pasa el cabezal; esos pads no suenan ni graban. **Undo/redo de 16 niveles** (`kUndoLevels`): snapshots preasignados que copian solo los eventos usados; se guarda uno antes de cada pasada de grabación que añade eventos (uno por pasada), de cada erase (uno por pulsación), de `eraseSlot`, de `clearSequence` (si había eventos) y de `loadSequence`. Con la pila llena se descarta el más antiguo; `undo`/`redo` sin niveles no hacen nada y cualquier cambio nuevo vacía la pila de redo. `EngineStatus::undoDepth`/`redoDepth` (`undoAvailable` = `undoDepth > 0`). Memoria: 32 snapshots + la secuencia ≈ 5,4 MB reservados en el constructor |
| `padDown(slot, vel, HitMods, ns)` | Modificadores por golpe `HitMods {int8 tune, uint8 cutoff, uint8 length}`: `tune` ±48 st (`kMaxHitTune`) sobre el tune del pad (con el tune del pad ±24 y el bend ±24 el paso de lectura llega a 2^8; Hermite lee con índices acotados); `cutoff` 0 = el del pad, 1..255 = corte absoluto log de 40 Hz a 18 kHz (si el pad tiene el filtro en Off suena como LP); `length` 0 = completo, 1..255 = fracción (length/255) de la duración, con release de 10 ms. Suenan, se graban en `SeqEvent` (`tune`, `cutoff`, `length`; el evento sigue midiendo 20 B) y se reproducen con ellos; el note repeat usa los del golpe que lo inició. `setModHook` (test) informa de los `HitMods` de cada NoteOn |
| `setSlotPitchBend(slot, semitones)` | Pitch bend en vivo del slot (±24 st, 0 = sin bend): afecta a las voces activas y a las nuevas mientras siga activo, con suavizado de ~5 ms (la UI lo usa en el modo PITCH del strip y lo suelta a 0) |
| `copySequence(vector&, timeoutMs)` | Exporta la secuencia: sube un ticket atómico y espera a que el hilo de audio copie a un buffer preasignado al inicio de su siguiente `process` (publica el ticket con release). Peticiones serializadas por mutex; con el audio parado devuelve `false` por timeout |
| `setSlotMute(slot, b)`, `slotMuted(slot)` | Mute por slot por la cola (en orden con los golpes): no suena ni en vivo, ni desde la secuencia, ni con repeat, y sus golpes en vivo no se graban |
| `locate(tick)` | Mueve el cabezal (se limita al loop) sin parar ni arrancar; en marcha suelta las notas pendientes y re-sincroniza cursor, click y repeat |
| `eraseSlot(slot)` | Borra todos los eventos del slot (con snapshot de undo) |
| `loadSequence(events, n)` | Importa (no bloquea): buffer preasignado + flag que el audio aplica al inicio del siguiente `process` (con snapshot de undo) |

**Grabación.** Un `padDown` en el instante `t` se graba en
`tick = tickPos + (t - tCursor - latComp)*ticksPerNs` (equivale a anclar `(hostTimeNs, tickPos)` al
inicio del bloque), con wrap en el loop; con cuantización se aplica la rejilla/swing sobre ese tick.
Cada evento lleva `pass` (pasada); uno recién grabado no se redispara hasta la siguiente vuelta. En
slots `NoteOn`, `padUp` fija `durTicks` (diferencia de ticks, sin límite por wrap) y el noteOff se
programa en una lista fija de 256 notas pendientes. La secuencia admite 8192 eventos; el que
excede se descarta y se cuenta en `EngineStatus::droppedEvents`.

**Sonido inmediato de `padDown`.** Independiente de la grabación: suena en el siguiente `process`,
en el offset que da su timestamp si cae dentro del bloque (`t - hostTimeNs`) y en el offset 0 si es
anterior (caso normal). La cuantización solo afecta a lo grabado. Con note repeat activo los golpes
los genera el repeat; con erase mantenido el pad no suena.

**Filtro por pad (Sampler).** `PadParams` añade `filterType` (`FilterType::Off/LP/HP/BP`), `cutoffHz` (20..20000), `reso` (0..1 → Q = 0,5·24^reso, de 0,5 a 12; siempre estable), `filterEnvAmt` (−4..+4 octavas) y `filterEnvDecayMs` (envolvente AD propia: ataque 1 ms, decay lineal). Un SVF TPT de 12 dB por voz (estéreo = dos estados); los coeficientes (`tan`) se recalculan cada 16 muestras con el corte suavizado en el dominio logarítmico (~2 ms), así que mover el corte en vivo no produce clics. Las voces **ya sonando** leen `cutoffHz/reso/filterEnv*/filterType` vivos del pad: cambiar los `PadParams` (`setPadParams`) las afecta también (no hace falta un camino aparte). Con `Off` no cuesta nada. El resultado no depende de cómo se trocea el bloque. Medido: 32 voces con filtro ≈ 5-6 % de tiempo real (sin filtro ≈ 3-4 %), test con tope del 10 %.

**Buses y FX (M6.1-A, mezclador tipo MPC).** Contrato en `docs/m6.1-mixer-pro.md` (sustituye el modelo de 2 buses de `docs/m6-mixer-fx.md`). Señal: voces del pad → **canal del pad** (EQ paramétrico de 4 bandas `PadParams::eq` → 2 inserts pre-fader → vol/pan) → **bus del programa** (8, uno por banco: vol −60..+6 dB + 2 inserts) y × `PadParams::send[4]` (0..1, post-fader y post-insert) → **AUX A..D** (cadena de 3 slots + retorno) → suma → **MASTER** (cadena de 4 slots) → metrónomo → `Sampler::finishMix` (vol master + soft-clip, estadísticas `peakL/peakR/clippedBlocks` de la salida final) → preescucha (no pasa por FX). Todos los slots son inserts con `mix` (dry/wet): AUX A = REVERB y B = DELAY con mix 1 (100 % húmedo), C y D vacíos (un AUX vacío devuelve la señal enviada); `prepare` restablece los defaults.

- **Direcciones** (`fx.hpp`): `chain` 0..127 pad (2 slots), 128..135 programa (2), 136..139 AUX (3), 140 MASTER (4); `kChainPad0/Pgm0/Aux0/Master`, `kChains = 141`, `chainSlots(chain)`. Reserva global `kFxPool = 24` slots ocupados.
- **API del Engine**: `bool setFx(chain, slot, FxParams)` (false si la dirección no vale, la reserva está llena al pasar de OFF a un tipo, o las colas están llenas; no cambia nada), `fx(chain, slot)`, `bool swapFx(chain, a, b)`, `fxUsed()`, `setAuxReturnDb/auxReturnDb`, `setProgramVolDb/programVolDb`, `collectGarbage()`, medidores `slotMeter(slot)`, `auxMeter(aux, ch)`, `programMeter(bank, ch)`, `masterMeter(ch)` (caída 20 dB/s, una vez por callback) y `cpuLoad()` (tiempo de `process()` / duración del bloque, suavizado). Los wrappers de M6 (`setFx(unit, …)`, `fx(unit)`, `setBusReturnDb`, `busReturnDb`, `fxMeter`, `kFxUnits`) se quitaron en M6.1-B: `Groovebox` usa solo la API por cadenas.
- **Efectos** (`FxEffect`, una clase por tipo; `FxUnit` = slot con mix y fundido; `FxChain` = cadena; `Eq3` = EQ de 3 bandas): DELAY, REVERB, FILTER, VINYL y COMP como en M6, más **EQ** (LOW shelf 100 Hz, MID pico Q 0,9 de 200 Hz a 8 kHz, HIGH shelf 8 kHz, ±15 dB; plano = salida idéntica), **CHORUS** (RATE 0,1–5 Hz, DEPTH, FDBK 0–70 %, WIDTH; flanger con FDBK alto; mix por defecto 0,5) y **DRIVE** (0–30 dB de saturación suave, TONE LP 1–20 kHz, BITS OFF/12…4, RATE OFF/22k/16k/11k/8k/6k). Cada efecto procesa por bloque (sin virtuales por muestra) y todo su estado avanza por muestra: la salida no depende del troceo.
**Mezcla pro (M8-A).** Contrato en `docs/m8-mezcla-pro.md` (§1–§3 y las notas de la parte A al final). `kFxParams` pasa a **32** (`FxParams::p[32]`, todos a 0,5 por defecto; `fxDefaults` pone los de cada tipo) y cada tipo declara cuántos usa: `fxParamCount(t)` (4 en los de M6.1, COMP 6, GEQ10 11, GEQ31 32, LIMIT 3) y `fxPageCount(t) = ceil(count / 4)`; `fxParamName/Text/Steps` solo responden dentro de `count`. `kFxPageParams = 4` y `kFxTypesM6 = 9` conservan la vista antigua. **COMP** gana la página 2: ATTACK (0,1–100 ms log; por defecto 5 ms = el valor fijo de antes, exacto) y KNEE (0–12 dB que se **suman** a la rodilla de 6 dB de siempre: con 0 suena igual que antes). Tipos nuevos: **GEQ10** (10 bandas de octava, Q 1,41) y **GEQ31** (31 bandas ISO de 1/3 de octava de 20 Hz a 20 kHz, Q 4,32), ±12 dB por banda más OUT (`p[count-1]`), un pico RBJ por banda en serie; una banda a 0 dB (y asentada) no se procesa, así que con todas planas y OUT a 0 la salida es la entrada bit a bit; las ganancias se suavizan (10 ms, contador propio de 16 muestras, independiente del troceo) y las bandas por encima de 0,45·fs nunca se procesan. `fxGeqResponse(type, params, freqs, outDb, n, sampleRate = 48000)` calcula la respuesta compuesta (suma en dB, función pura) y `fxGeqBands/fxGeqBandHz` dan las frecuencias. **LIMIT**: GAIN 0..+18 dB, CEIL −12..0 dBFS, RELEASE 10–1000 ms (log); anticipación de 1,5 ms (72 muestras a 48 kHz, `latencySamples()`, no se compensa: con mix < 1 el seco no lleva ese retardo), mínimo deslizante + relajación de un polo + media móvil (rampa de ataque lineal) y una red de seguridad en la salida: ningún pico pasa del CEIL (margen de 0,001 dB) a la tasa interna. `FxEffect::grDb()` (COMP y LIMIT) y `Engine::fxGr(chain, slot)` (el hilo de audio lo publica una vez por callback con atómicos; 0 en el resto). **CPU y estrés**: `Engine::cpuPeak()` (pico de `cpuLoad` con retención de 3 s), `overloads()` (callbacks cuyo `process()` duró más que el bloque), protección de voces (`voiceCap()` 32/24/16 y `guardEvents()`: `cpuLoad` > 0,85 durante > 300 ms baja un escalón y corta con fundido de 3 ms las voces más viejas que sobran, vía `Sampler::setVoiceCap`; < 0,6 durante 2 s sube uno; entre medias no hay cambios; nunca toca los efectos) y `setCpuLoadOverrideForTest(v)` para inyectar la carga en las pruebas. El backend expone `AudioDevice::xruns()` (AAudio: `AAudioStream_getXRunCount` acumulado entre reaperturas, el mismo contador que `underruns()`; WASAPI: 0). Coste (PC, 5 s de ruido estéreo, bloques de 256): GEQ10 con 10 bandas 0,36 % del tiempo real y con 4 bandas 0,16 %; GEQ31 con 31 bandas 1,07 % y con 4 bandas 0,20 %; LIMIT limitando 0,21 %; COMP 0,21 %. El peor caso de M6.1 (24 efectos, 32 voces, 32 canales) ronda el 14 % y con el MASTER = GEQ31 + COMP + EQ + LIMIT, el 14,6 % (cpuLoad del Engine ~18 %). `process()` no reserva con los tipos nuevos ni con cambios de parámetros (prueba con contador de `operator new`).

**Mixer en `Groovebox` (M6.1-B).** `Groovebox` guarda en `ctl` el espejo de todo el mezclador (`MixCtl`: las 141 cadenas, los 4 retornos y el vol de los 8 programas), porque `Engine::prepare` lo restablece y el export crea otro Engine; `applyMix()` lo aplica entero (primero los slots que quedan en OFF, para no toparse con la reserva de 24) tras `prepareAudio`, al cargar un proyecto y en el Engine offline del export. Un trabajador (cada 250 ms) y el tick del LCD llaman a `Engine::collectGarbage()`; nunca el hilo de audio. API: `mixSetSend(slot, aux 0..3, v)`, `mixSetEq(slot, band 0..3 | -1, param, valor real)` (EQ paramétrico de 4 bandas: ver `docs/m6.1-mixer-pro.md`, «EQ paramétrico de 4 bandas»), `pgmSetVol`, `fxSetType(chain, slot, tipo)` (false + `FX FULL 24/24` si la reserva esta llena), `fxSetParam`, `fxSwap`, `fxSetReturn(aux 0..3 | 4 = vol master)`, `fxSelect(chain, slot)` y `mixerMeters(bank, float[30])` (16 pads, AUX A..D L/R, PGM L/R, MASTER L/R, cpu, fxUsed). `status().mixer` lleva `fxUsed/fxMax`, los 16 canales (`send[4]`, EQ, inserts), el programa del banco visible, `aux[4]`, el master y el destino `sel*` con todos los slots de su cadena.
**Proyecto v5** (`kProjectVersion` es hoy 8; el `params.eq` de v5–v7 era `[LOW dB, MID dB, MID Hz, HIGH dB]` y se migra al EQ paramétrico de v8): por pad `params.send[4]`, `params.eq` e `ins[2]`; `programs[8]` (`vol`, `ins[2]`), `aux[4]` (`ret`, `chain[3]`) y `master.chain[4]`; cada efecto es `{"type","p":[4],"mix"}`. Una v4 se migra al cargar (`sendA/sendB` -> envios A/B, unidad A/B -> AUX A/B slot 1, MASTER -> slot 1 del master, retornos y vol master se conservan); una v3 o anterior carga los defaults (AUX A = REVERB, AUX B = DELAY). Si el proyecto trae mas de 24 efectos se descartan los sobrantes (prioridad: AUX, MASTER, programas, pads) y `LOADED` se sustituye por `FX FULL 24/24: n DROPPED`. Solo se guardan los inserts de los pads que tienen sample.
- **Memoria bajo demanda**: `setFx` con un tipo nuevo crea el efecto ya preparado en el hilo de CONTROL (solo los búferes de su tipo) y lo pasa por la cola de comandos; el audio lo intercambia con un fundido de ~8 ms (sale el viejo, entra el nuevo) y devuelve el viejo por una cola de basura que vacía `collectGarbage()` (patrón de `Sampler::setSample`; `setFx` también la drena sola al pasar de 256 pendientes). Cambiar solo parámetros o mix no reserva. `process()` no reserva ni libera nunca (test con contador de `operator new` incluso con cambios de tipo; `fxEffectsAlive()` cuenta los efectos vivos). `swapFx` atenúa 4 ms la parte húmeda de los dos slots, los intercambia y la devuelve en 4 ms.
- **Canal del pad y camino rápido**: un pad con EQ no plano o con inserts usa un búfer de canal de una reserva de `kChannels = 32` mientras suena o tiene cola (un canal se libera tras 1 s con la salida de sus inserts < −90 dB y sin voces, o al quedar el pad plano y sin inserts); con la reserva agotada el pad cae al camino rápido y se cuenta `Sampler::chanOverflow()` (un evento por pad y episodio). Un pad plano y sin inserts no usa búfer: vol/pan y envíos por voz. Ambos caminos dan la misma salida (≤ 1e-6, test `fast_path_and_channel_buffer_give_identical_output` con `Sampler::setForceChannelPath`). El vol (`gainDb`) y el pan son ahora **del slot**, se aplican vivos con una pendiente fija de 5 ms por unidad (antes quedaban fijados en el note-on) y la ley no cambia (mono: potencia constante −3 dB al centro; estéreo: balance con centro a ganancia unidad). En el canal la ley mono se consigue con un factor por voz `max(√½, cos/sin)` antes del EQ/inserts y la ley estéreo del canal después.
- **Buses**: un programa sin inserts y a 0 dB suma directo en master (sin bus ni coste; su `programMeter` es entonces el máximo de los `slotMeter` de sus pads). Un AUX o programa con efectos, sin envíos activos y con la salida < −90 dB durante 2 s no procesa (los generadores como VINYL nunca se duermen). Un slot en OFF no cuesta nada.
- **Sampler**: `renderBuses(MixIO&, frames)` (master, AUX, programas, cadenas, contexto temporal; rellena `auxMask`/`pgmMask`) y `finishMix` para el Engine; `render`/`renderPart` siguen siendo el camino suelto (lo usa `bake.cpp`).
- **Rendimiento** (PC, Release, `mk2_fx_tests`): escenario del contrato (16 pads sonando con EQ, 8 inserts, AUX A/B con REVERB y DELAY y 2 efectos en master) ≈ 6 % del tiempo real (objetivo < 15 %); peor caso con los 24 efectos, 32 voces y 32 canales con EQ y 4 envíos por pad ≈ 13 %.

Pruebas en `tests/test_fx.cpp` (`mk2_fx_tests`).

**Sampler y sub-bloques.** Nuevo API de audio sin cola: `beginBlock()` (vacía la cola de comandos),
`renderPart(out, n)`, `noteOnNow`, `noteOffNow`, `allNotesOffNow`, `padMode`. `render()` equivale a
`beginBlock()+renderPart()`. `peakL/peakR` y `clippedBlocks` se acumulan por callback (de un
`beginBlock` al siguiente): el pico es el máximo de todos los trozos y un callback saturado cuenta
un bloque aunque esté troceado. La rampa de ganancia master pasó a pendiente fija por muestra
(~5 ms por unidad) para que la salida no dependa del troceo. Llamar a `render()` varias veces por
callback también es válido, pero cada llamada cuenta como un callback en las estadísticas.

## Máquinas de muestreo (carácter de samplers vintage)

`Sampler::setMachine(MachineParams)` fija la máquina GLOBAL (por defecto CLEAN); `PadParams::machine` elige por pad: `-1` = GLOBAL, `0..7` = preset (0 CLEAN … 7 CUSTOM). Un pad con un preset fijo usa los valores de la tabla; un pad CUSTOM usa los campos de la máquina global. Se recrea el **carácter**, no el circuito: los presets son aproximaciones razonables, no medidas.

Cadena por VOZ, aplicada a la lectura del sample antes de filtro de pad, envolvente y ganancia (con CLEAN no se aplica nada y el coste es cero: es el camino de siempre, bit a bit):

1. **Lectura a la frecuencia virtual R**: una muestra nueva por cada tick de R (acumulador de fase frente a la frecuencia del motor) y sample & hold entre ticks. El avance de fase por tick es `srcRate/R * 2^(tune/12)`. Sin AA la lectura se hace en la posición exacta de cada tick (`pos + step*s`), sin jitter de muestra.
2. **Interpolación**: DROP (el piso, sin interpolar), LIN o HERM.
3. **Anti-alias** (AA ON): LP de 4 polos (2 secciones SVF TPT en cascada, **Q 0,50 y 0,60: casi sin resonancia**; antes Butterworth Q 0,54/1,31) con corte `min(0,45·R, 0,27·motor)` (el tope evita pegar el corte a Nyquist cuando R ≈ motor, que hace sobreimpulsar al filtro discreto) sobre la lectura a la frecuencia del motor; los ticks de R toman la señal filtrada (interpolación lineal entre dos muestras). AA OFF = sin filtro (más sucio).
4. **Bits** 4..16 (0 = sin cuantizar), con dither TPDF opcional (OFF por defecto): `2^bits` códigos `-L..L-1`.
5. **Filtro de salida** (reconstrucción): LP de 2 polos con Q = `outq` (0,50..1,00; por defecto **0,55**, casi críticamente amortiguado; antes 0,707) sobre el valor mantenido (0 = sin filtro). `outq` solo se edita en CUSTOM (los presets usan 0,55).
6. **Drive** 0..100 %: `tanh(k·x)` racional con `k = 5·drive`, compensado por `1/sqrt(k·tanh k)` (ganancia de pequeña señal ~1 con drive → 0, sin pasar de ±1).

Todo el estado y los coeficientes viven en la voz (preasignados). Las voces que ya suenan leen la máquina del pad en vivo cada 16 muestras: corte del filtro de salida y drive suavizados (~2 ms), y al activar/desactivar la máquina en una voz que suena hay un crossfade de ~4 ms; una voz nueva entra ya por la máquina. La preescucha del browser NO pasa por la máquina.

| id | LCD | Inspiración (solo orientativa) | R (Hz) | Bits | Interp | AA | OutLP (Hz) | Drive | Res |
|---|---|---|---|---|---|---|---|---|---|
| clean | CLEAN | — | — | — | HERM | — | — | 0 | 960 |
| v1226 | 12/26 | inspirado en SP-1200 | 26040 | 12 | DROP | OFF | 14500 | 15 | 960 |
| v1240 | 12/40 | inspirado en MPC60 | 40000 | 12 | LIN | ON | 16000 | 10 | 96 |
| v1644 | 16/44W | inspirado en MPC3000 | 44100 | 16 | HERM | ON | 18000 | 20 | 960 |
| lofi32 | LOFI32 | inspirado en SP-202 (Hi-Fi) | 32000 | 16 | LIN | ON | 14000 | 5 | 960 |
| lofi16 | LOFI16 | inspirado en SP-202 (Std) | 16000 | 16 | LIN | ON | 7000 | 5 | 960 |
| lofi8 | LOFI8 | inspirado en SP-202 (Lo-Fi) | 8000 | 12 | DROP | OFF | 4500 | 10 | 960 |
| custom | CUSTOM | — | los campos | | | | | | |

**Res** (resolución de timing del secuenciador, 960 o 96): cada preset trae la suya (96 solo en 12/40) y se puede cambiar a mano sin cambiar de preset (`Engine::setTimingRes`). **Páginas** (`Groovebox`): MODE + pad 13 abre MACHINE (`"machine"`) con los campos `mach` (preset), `rate` (4000..48000 Hz, paso 100, fino 10, grueso 500), `bits` (OFF, 4..16), `interp` (DROP, LIN, HERM), `aa` (ON, OFF), `outlp` (OFF, 1000..20000; paso 250, fino 25, grueso 500), `outq` (0,50..1,00; paso 0,02, fino 0,01, grueso 0,10), `drive` (0..100 %; paso 5, fino 1, grueso 25), `res` (960, 96) y `dither` (ON, OFF). Elegir un preset copia sus valores a los campos; editar `rate`, `bits`, `interp`, `aa`, `outlp`, `outq` o `drive` con un preset fijo pasa a CUSTOM conservando los valores (aviso `MACH: CUSTOM`); `res` y `dither` no cambian el preset (`RES: 96`). MAIN y PROGRAM tienen el campo `mach` (en PROGRAM: GLOBAL, CLEAN, 12/26… CUSTOM). El título del LCD de MAIN muestra la máquina si no es CLEAN (`MAIN 12/26`). `GrooveboxStatus::machine` y el bloque `"machine"` de `statusJson`: `{"preset":"v1226","name":"12/26","rate":26040,"bits":12,"interp":"drop","aa":false,"outlp":14500,"drive":15,"res":960,"dither":false,"outq":0.55}`. `outq` se guarda en el bloque `machine` de `project.json` (si falta se usa 0,55; sin subir la versión del formato).

**Ringing (menos "timbre metálico")**. Test `machine_has_little_ringing_on_step_and_impulse` (motor a 48 kHz, drive 0 y sin cuantizar para aislar los filtros; escalón = sobreimpulso, impulso = tiempo desde el pico hasta quedar por debajo de −40 dB):

| Máquina | Antes (AA Butterworth Q 0,54/1,31 a 0,45·R; OutLP Q 0,707) | Ahora (AA Q 0,50/0,60 con tope 0,27·motor; OutLP Q 0,55) |
|---|---|---|
| 12/40 | 9,9 % / 0,27 ms | 3,5 % / 0,08 ms |
| 16/44W | 10,7 % / 0,44 ms | 2,2 % / 0,08 ms |
| LOFI16 | (analítico) 13 % | 2,0 % / 0,13 ms |

Umbrales del test: sobreimpulso < 5 % y caída a −40 dB en < 0,5 ms. El sobreimpulso que queda en 12/40 y 16/44W es inherente a un filtro discreto con corte de 16-18 kHz a 48 kHz (cerca de Nyquist). **Rechazo del AA** (test `machine_anti_alias_reduces_the_alias_images`: seno de 20 kHz muestreado a 26040 Hz con el motor a 96 kHz, alias en 6040 Hz, AA ON frente a OFF): antes −23,4 dB, ahora −26,6 dB (umbral del test −12 dB sin cambios). El AA nuevo es más oscuro en la banda de paso (con Q 0,5/0,6 el −3 dB queda hacia 0,25·R en vez de 0,4·R): es el precio de no resonar. Test del OutLP de 4 kHz: agudos 10-20 kHz −25,6 dB antes, −26,0 dB ahora (umbral −15 dB). Coste: el AA sigue siendo 2 SVF por canal, sin cambio de rendimiento (12/40 ≈ 15 %).

Medido (PC, Release, 32 voces con filtro de pad, 10 s de audio a 48 kHz): sin máquina ≈ 6 %; con 12/26 ≈ 10 % (global y por pad; test con tope del 15 %); con 12/40 (AA + LIN) ≈ 15,7 % y una CUSTOM completa con AA, HERM y dither ≈ 17,4 % (tope del test 25 %). Sin reservas en `process` con todo activo (tests de cero reservas del Sampler y del Engine).

## Hornear (BAKE), calidades rápidas y UNBAKE (M1.3)

Remuestreo creativo estilo SP-202: graba en el sample del pad lo que hoy hace la máquina, la afinación, el filtro, el trim y (opcional) la envolvente. Se encadena: cada horneado degrada más.

**Cómo se renderiza.** `bakeRender()` (`engine/bake.hpp`) crea un `Sampler` temporal (a la frecuencia del motor, un slot con una copia de los `PadParams`, `noteOn` vel 127, `velSens 0`, ganancia 0 dB y pan central) y lo renderiza hasta que la voz termina, con tope de 5 min (`kBakeMaxSeconds`; si lo supera se corta). Reutiliza el código de la voz, así que el resultado es el mismo que suena en vivo (test sample a sample, error < 2e-6). Se compensa el −3 dB del pan central en mono, y el master temporal va a −12 dB (y se devuelve) para que el soft-clip del master no toque el render. El resultado conserva mono/estéreo y sale a la frecuencia del motor. **Corre siempre en el trabajador del `Groovebox`** (se arranca solo si no hay biblioteca); nunca en el hilo de audio ni en el callback MIDI, y no usa el `Sampler` del motor: el hilo de audio no ve ninguna reserva (test `bake_offline_render_does_not_allocate...`: cero reservas en el Sampler vivo durante y después del BAKE, con el horneado corriendo en otro hilo).

**Qué se hornea** (`BakeOptions`): TUNE (la afinación del pad; cambia la duración), MACH (la máquina efectiva del pad, la suya o la global), FILT (filtro con su envolvente), TRIM (inicio y fin) y ENV (envolvente de amplitud; por defecto OFF). Lo no marcado se renderiza neutro y se conserva en el pad. Con ENV y pad NoteOn, el golpe se suelta para que su release termine justo al final del sample (con OneShot el release nunca suena en vivo, y tampoco al hornear). Por defecto: TUNE, MACH y TRIM. Normalización opcional (`bnorm`): pico a −1 dBFS.

**Parámetros tras el BAKE** (`bakeResetParams`): para que suene IGUAL, lo horneado se reinicia: tune 0, máquina del pad CLEAN, filtro OFF, start/end 0 y ADSR neutro (atk 0, dec 0, sus 100 %, rel 30 ms). Lo no horneado se conserva; si no se hornea el TRIM pero cambia la duración (TUNE), start/end se reescalan. El nombre pasa de `kick` a `kick~1`, `kick~2`...

**Calidades rápidas** (`quality`): HI-FI = LOFI32, STD = LOFI16, LONG = 11025 Hz / 12 bits / LIN / AA ON / OutLP 4800 (CUSTOM), LO-FI = LOFI8. Aplican esa máquina (en lugar de la del pad o la global) y hornean con MACH + lo marcado de TUNE/FILT/TRIM; ENV nunca. Encadenables.

**UNBAKE**: un nivel por pad. El sample y los `PadParams` anteriores quedan en memoria hasta un nuevo BAKE del pad, hasta cargarle otro sample (browser, copia, kit) o hasta cargar otro proyecto. UNBAKE restaura bit a bit. Al guardar el proyecto se guarda el sample horneado (el original, no); `dirty` se activa.

**Página PROGRAM** (campos nuevos AL FINAL, tras `mach`, índices 22..31): `bwhat` (recorre combinaciones típicas con el jog: `TUN+MCH+TRM` (por defecto), `ALL`, `MCH`, `TUN`, `FLT`, `TRM`, `MCH+FLT`, `TUN+MCH+FLT+TRM`, `NONE`; muestra el texto de lo marcado, también si se afinó a medida), `btune`, `bmach`, `bfilt`, `btrim`, `benv` (ON/OFF; afinan bit a bit lo mismo que `bwhat`), `bnorm` (ON/OFF), `bake` (`JOG=BAKE`; `BAKING...` mientras trabaja), `quality` (HI-FI/STD/LONG/LO-FI; el jog cambia la calidad y pulsarlo convierte y hornea) y `unbake` (`JOG=UNDO` si hay respaldo, `-` si no). Pulsar el jog (que actúa al soltar y solo si no se giró) en `bake` o `quality` pide `BAKE A06? JOG=OK` / `LO-FI A06? JOG=OK` (10 s; girar, otro botón o un pad lo cancelan) y la siguiente pulsación hornea. Con la tecla ENTER de la tablet (`pressEnter`): el primer ENTER pide la confirmación y el segundo en el mismo campo hornea. Mensajes: `BAKING...`, `BAKED A06`, `UNBAKED`, `EMPTY PAD`, `NOTHING TO UNBAKE`, `BAKE CANCELLED` (el pad cambió de sample mientras se horneaba), `BAKE FAILED: ...`. El LCD muestra `BAKING...` mientras dura.

**Estado**: `GrooveboxStatus::baking` (BAKE en curso) y `GrooveboxStatus::unbakeAvailable` (el slot seleccionado tiene respaldo). Para la tablet basta añadir a `statusJson` (`jni_bridge.cpp`) `"baking":<bool>` y `"unbakeAvailable":<bool>`; los campos y el mensaje ya viajan por `page`/`message`.

## Secuencias, STEP, NEXT SEQ, SONG y exportar (M5-A)

**Engine.** 16 secuencias con memoria preasignada para todas en el constructor (`Sequence` = 8192 eventos x 20 B = 160 KB cada una; 2,6 MB en total, mas 2,6 MB del banco de importacion `loadBank` y los 32 snapshots de undo/redo: ~13 MB por Engine). La ACTIVA suena, graba y se edita; cada una tiene su longitud (1, 2, 4, 8, 16 o 32 compases; por defecto 2). Todo llega por la cola de comandos y se ejecuta en el hilo de audio sin reservas (probado con el contador de `operator new`).

| API (`Engine`) | Notas |
|---|---|
| `selectSequence(i)` | Parado o en cuenta previa: cambia ya. En marcha: queda como NEXT (`EngineStatus::nextSeq`) y cambia en la MUESTRA en que acaba el loop actual (mismo punto que el fin de loop: sin huecos ni solapes); pedir la activa cancela el NEXT; un STOP aplica el NEXT pendiente. Al cambiar se sueltan los noteOffs pendientes y **se vacian el undo y el redo** (el historial vale solo para la secuencia activa) |
| `copySequence(src, dst)`, `clearSequence(i)` | Copia eventos y longitud. Si `dst`/`i` es la activa deja un snapshot de undo (y, si cambia la longitud en marcha, recoloca el cabezal); si no, sin undo |
| `setSequenceLength(i, bars)` / `setLengthBars(bars)` | La activa solo con el transporte parado; las demas, siempre. Validas: 1, 2, 4, 8, 16, 32 |
| `setSongMode`, `setSongLoop`, `songInsert/Remove/Set(pos, seq, reps)` | Song de hasta 64 pasos `{seq 0..15, reps 1..16}`. Con songMode ON y la lista no vacia, PLAY arranca en el paso actual (PLAY START y el segundo STOP, en el paso 1); cada fin de loop cuenta una repeticion y al completar las del paso se cambia de secuencia en esa misma muestra. Al acabar la lista: songLoop ON da la vuelta; OFF para el transporte, vuelve al paso 1 y al inicio. Activar songMode en marcha reinicia la song en el paso 1 al acabar el loop. `EngineStatus::songPos/songRep/songSteps/song[]` |
| `eventAdd(slot, tick, vel, dur, mods)`, `eventRemove(slot, tick)`, `eventSetVel(slot, tick, vel)`, `eventMove(slot, tick, newTick)` | Edicion de la secuencia ACTIVA. `Remove/SetVel/Move` actuan sobre los eventos de ese slot en `tick` +-1 tick; `tick` fuera del loop se ignora y `Move` recorta `newTick` al loop. **Undo agrupado**: la primera edicion deja un snapshot y las siguientes, separadas menos de 500 ms (reloj de MUESTRAS del Engine, no de pared), lo comparten. El cabezal se re-sincroniza: un evento anadido por delante suena en esta misma pasada |
| `stepToggle(slot, tick, tol, vel)`, `stepAccent(slot, tick, tol, accent, normal)` | Extras para el step sequencer: ventana `[tick - tol, tick + tol)`; alterna (borra si hay, crea si no) o alterna el acento (127 frente a la velocity normal). Atomicos en el hilo de audio |
| `copySequenceRange(seq, from, to, out)` | Lectura fuera del tiempo real con el protocolo de `copySequence` (ticket atomico; el hilo de audio copia solo el tramo `[from, to)` de la secuencia `seq`, -1 = activa). `copySequence(vector&)` es el caso "toda la activa" |
| `loadBank(SequenceBank)` | Carga de golpe las 16 secuencias, longitudes, activa y song (proyectos). Deja un snapshot de undo solo si la activa no cambia |
| `setView(from, cellTicks)`, `viewMask/viewAccent/viewCount(slot)`, `viewGeneration()` | "Vista de pasos": el hilo de audio publica, por slot, las celdas (16 de `cellTicks` desde `from`; la celda c cubre `from + c*cell +- cell/2`) con eventos, con acento (vel 127) y cuantos eventos hay; se recalcula al cambiar la vista o la secuencia. La UI del MK2 la usa para los LEDs y el LCD sin copiar la secuencia |
| `EngineStatus` | `curSeq`, `nextSeq`, `seqEventCount[16]`, `seqBars[16]`, `songMode/songLoop/songPos/songRep/songSteps/song[]`. `seqRevision` cambia con CUALQUIER cambio de contenido (golpes grabados, ediciones, borrados, undo/redo, cambio de secuencia, cargas) |

**Groovebox / MK2.** `seq` (01..16, `*` si tiene eventos; `03*>04` con un NEXT en cola) se anade AL FINAL de los campos de MAIN (el jog cambia de secuencia; el LCD de MAIN lo muestra entre LOOP y VOL; en marcha dice `NEXT 04`). El MK2 llega a las paginas con MODE + pad 6 / 7 / 8 / 12.

| Pagina | Campos (`page.fields`) y controles |
|---|---|
| `seq` (SEQ) | `seq`, `len` (1..32 compases, solo parado: `STOP FIRST`), `bar` (pagina visible, `2/4`), `grid` (1/4..1/32T), `copy` (el jog elige el destino, pulsar pide `COPY 01>02? JOG=OK`, copia tambien nombre y longitud), `clear` (`CLEAR 03? JOG=OK`), `export` (`EXPORT SEQ x1? JOG=OK`), `exloops` (1..16). LCD: minirejilla de 6 pistas x 16 pasos (los 6 slots con mas eventos en la pagina visible; si faltan, los ultimos tocados) con el cabezal |
| `step` (STEP) | `stepPad` (slot en edicion; por defecto el pad seleccionado), `bar`, `grid`, `svel` (1..127, 100), `svelmode` (`FIX`/`HIT`: la velocity del golpe), `len`. Los 16 pads son los 16 pasos de la PAGINA visible (`tick = pagina*16*paso + k*paso`, un paso fuera del loop da `OUT OF LOOP`): golpear alterna el paso (sin sonar ni grabar como golpe), SHIFT + pad alterna el acento (127/svel). LEDs: pasos del pad en edicion en su color (0,4 sin acento, pleno con acento) y el cabezal en blanco. **NUDGE < >** cambian de pagina; **SHIFT + NUDGE** mueve el foco; **PROGRAM SELECT** adopta el pad seleccionado como pad en edicion. Con el paso 1/16 la pagina es el compas |
| `nextseq` (NEXT SEQ) | `seq`. Los pads 1..16 seleccionan (parado) o ponen en cola (en marcha) la secuencia 1..16, sin sonar ni grabar. LEDs: la actual brillante (verde), la de la cola parpadeando (ambar, 4 Hz), las que tienen eventos tenues, las vacias apagadas. LCD: actual, siguiente, posicion en el loop y las 16 |
| `song` (SONG) | `step` (`02/05`), `sseq`, `reps` (1..16), `insert` (inserta DESPUES del paso en edicion una copia del actual, o la secuencia activa si la lista esta vacia), `delete`, `songmode`, `songloop`, `export` (`EXPORT SONG? JOG=OK`). LCD: lista de 5 lineas con el paso en edicion en inverso y el que suena marcado con `>` |

El estado de la song y las longitudes viven tambien en `Groovebox` (espejo inmediato; el Engine los aplica por la cola). Los nombres (`SEQ01`...) viven en `Groovebox` (`seqSetName`, hasta 24 caracteres).

**API de anfitrion (`Groovebox`).** `seqSelect`, `seqCopy`, `seqClear`, `seqSetLength`, `seqSetName`, `seqEvents(from, to, out)` (bloquea hasta que responde el audio, 250 ms max), `eventAdd/Remove/SetVel/Move`, `songSetMode/SetLoop/Insert/Remove/Set`, `exportWav(what, loops)`. JNI (`NativeBridge`): las mismas con los nombres del contrato; `seqEvents` devuelve `[tick, slot, vel, durTicks, tune, cutoff, length]` x N; extra `seqRename(index, name)`. `statusJson` anade:

```json
"seq": {"current":0,"next":-1,"used":[true,false,...],"lengths":[2,2,...],"names":["SEQ01",...],
  "ppq":960,"loopTicks":7680,"tick":1234,"revision":57,"songMode":false,"songLoop":false,
  "song":[{"seq":0,"reps":2}],"songPos":0,"songRep":0,"songStep":0,
  "stepPad":5,"stepBar":0,"stepGrid":4,"exporting":false,"exportProgress":0.0,"exportPath":""}
```

`current`/`next` son 0..15 (`next` = -1 sin cola); `stepPad` es un slot absoluto; `stepBar` es la PAGINA de 16 pasos (empieza en `stepBar*16*paso`); `stepGrid` es el indice de `Grid`; `songStep` es el paso en edicion de la pagina SONG; `revision` cambia con el contenido de la secuencia activa.

**Exportar.** `exportWav("seq", loops)` (la secuencia activa x `loops`, 1..16) o `("song", _)` (la lista completa UNA vez, aunque songLoop este ON) corre en el trabajador, con un `Engine` PROPIO y temporal (nunca el del audio): copia los samples, `PadParams`, mutes, maquina global, volumen y tempo, carga las secuencias leidas con `copySequenceRange` y las renderiza en bloques de 512 hasta el final del ultimo loop; entonces para el transporte (las voces siguen sonando) y anade 2 s de cola. Se escribe en streaming (sin cargar el audio entero en memoria; tope 20 min) un WAV float32 estereo a la frecuencia del motor en `<projectsDir>/../exports/<proyecto>_<seq|song>_<yyyymmdd-hhmmss>.wav` (si no se puede crear esa carpeta, `<projectsDir>/exports`; si el nombre existe se anade `_2`...). Mensajes `EXPORT 45%` (cada 5 %) y `EXPORTED <nombre>`; `status().seq.exporting/exportProgress/exportPath`. Necesita biblioteca (`SIN BIBLIOTECA` si no) y el audio en marcha para leer las secuencias. Prueba `export_seq_renders_...` / `export_song_renders_...`: la duracion es exacta (`loops*loop + 2 s`) y el render coincide con el motor en vivo (mismas notas, mismos bloques parciales) con diferencia maxima 0 (tolerancia del test 1e-5).

**Proyectos v3** (`kProjectVersion = 3`): se sustituyen `loopBars` y `sequence` por `"currentSeq"`, `"sequences"` (16 como maximo: `{"name","bars","events":[...]}`) y `"song": {"mode","loop","steps":[{"seq","reps"}]}`. Las versiones 1 y 2 se leen metiendo su secuencia unica (`loopBars` + `sequence`) en la secuencia 1. `ProjectData` pasa a `seqs[16]`, `currentSeq`, `song`, `songMode`, `songLoop` (ya no tiene `loopBars` ni `events`). Guardar lee cada secuencia con eventos por `copySequenceRange`; cargar usa `Engine::loadBank` (atomico). Cambiar un nombre, una longitud o la song marca el proyecto como modificado.

## BEAT FX (M7-A)

Contrato en `docs/m7-beatfx.md`. Es un modo de actuación: 15 efectos rítmicos (`BeatFxId`, `include/mk2/engine/beatfx.hpp`) sobre la suma de programas y AUX, **antes** de la cadena MASTER (el metrónomo y la preescucha no pasan por él; no se graba ni sale en el export). Un historial circular estéreo de 8 s con la entrada se escribe siempre (se reserva en `prepare`); sin efecto activo solo cuesta esa copia.

- API del `Engine` (por la cola de comandos): `beatFxStart(fx, quantGrid)`, `beatFxStop()`, `setBeatFxWet(w)`, `setBeatFxCtl(x, touching)`, `beatFxActive()`, `beatFxPending()`. `beatFxId/beatFxName/beatFxForPad` dan los textos y la tabla pad → efecto.
- Arranque cuantizado: con el transporte en marcha y `quantGrid > 0` (ticks, 960 PPQ) el efecto empieza en la muestra exacta del siguiente múltiplo de la rejilla (un límite más de los cortes del bloque, como un evento de la secuencia). Parado, en cuenta previa o con 0, al instante. Un `beatFxStart` nuevo sustituye a uno pendiente; `beatFxStop` lo cancela.
- Entrar, salir o cambiar = crossfade de 5 ms (el ECHOOUT sale en 50 ms). Lecturas a velocidad variable con Hermite, siempre dentro de lo escrito; si la lectura queda a más de ~8 s se resincroniza con 10 ms de crossfade. Las rejillas siguen `FxContext::tick` (posición del transporte, o el reloj interno con el transporte parado) y el tempo en vivo.
- Pruebas: `mk2_beatfx_tests` (efectos, cuantización con precisión de muestra, troceo, 0 reservas, metrónomo fuera, coste).

## LCD: compresión y límite de tamaño

El MK2 **descarta los SysEx grandes del LCD**: en hardware, trozos de hasta 4231 B se muestran y
de 8391 B o más se ignoran (el límite exacto está por medir; no se sabe si cuenta el SysEx o el PNG).
Por eso `encodePngRgb` comprime por defecto (`PngCompression::Deflate`: LZ77 con ventana de 32 KB,
Huffman fijo, filtros PNG adaptativos por fila; si no gana a "stored", emite stored).
`PngCompression::Stored` sigue disponible.

`Device::showFrame` aplica `kLcdMaxSysexSafe` (4200 B por SysEx):

1. Si un trozo supera el límite, lo recodifica con color reducido 4-4-4 y luego 3-3-2.
2. Si aun así no cabe, **no se envía** (se omite; el trozo queda como estaba en pantalla).
3. `Device::lastFrameStats()` devuelve `LcdFrameStats`: `sysexBytes` (tamaño final de cada
   trozo), `skipped`, `quantized`, `encodeMs` y `sendMs`.

Una UI típica (texto y rectángulos) ocupa unos cientos de bytes por trozo; el ruido o las fotos
no caben y se omiten.

## Limitaciones

- La compresión es Huffman fijo (sin árboles dinámicos): imágenes muy detalladas pueden no caber.
- Pulsar el jog (nota 111) está sin confirmar. La acción de pulsar se ejecuta al soltar (nota off) y los pasos gruesos / la aceleración se han calibrado sin probar en hardware: los umbrales (6 pasos en 100 ms, x4) son `kJogAccel*` en `app/groovebox.cpp`.
- `parent()` de `MediaLibrary` no lo usa `Groovebox` (la navegación hacia arriba usa su propia pila de carpetas).
- El audio debe estar en marcha para guardar proyectos (la secuencia se lee desde el hilo de audio); cargar espera hasta 1,5 s a que el audio publique la secuencia nueva.
- Solo hay transporte WinMM; no hay hot-plug ni reconexión automática.
