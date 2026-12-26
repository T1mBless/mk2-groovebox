# MK2 Groovebox: app tipo MPC para Android con el Akai MPC Studio MK2

Objetivo: usar el MPC Studio MK2 al 100 % (pads RGB, LEDs, jog, touch strip, **pantalla LCD**)
desde una tablet Android, con un sampler y secuenciador propios. Es lo mismo que hace VPC de vubeatz con el
MK1 y la Renaissance: hablar con el controlador directamente, sin el software MPC.

> Fecha del plan: 2026-11-29. Todo lo que sale de "Protocolo conocido" viene de ingeniería inversa de
> terceros. Cuando se escribió el plan, nada estaba verificado en el hardware.

> **Nota de estado (2026-12):** este documento es el plan histórico. La app Android ya existe, la fase 0 está completa y
> se usan AAudio, AMidi, WASAPI y WinMM (no Oboe, miniaudio ni RtMidi). Para el estado actual, ver [README.md](README.md).

---

## 1. Qué hay ya hecho (repos de apoyo)

| Recurso | Qué aporta | Estado / ojo |
|---|---|---|
| [bcrowe306/MPC-Studio-Mk2-Midi-Sysex-Charts](https://github.com/bcrowe306/MPC-Studio-Mk2-Midi-Sysex-Charts) | **La referencia principal.** Notas y CC de cada botón, LEDs, jog, touch strip, SysEx RGB de pads y formato del LCD (160x80, PNG en 6 trozos). Trae POCs del LCD en Python y Go, y capturas `.syx` reales. | Último commit en jul 2024. **Sin licencia**: se puede leer y aprender, no copiar código. No documenta los Q-Links. |
| [gstepniewski/MPC-Studio-Mk2-Ableton-Midi-Remote-Script](https://github.com/gstepniewski/MPC-Studio-Mk2-Ableton-Midi-Remote-Script) ([docs](https://gstepniewski.github.io/MPC-Studio-Mk2-Ableton-Midi-Remote-Script/overview)) | Mapeo práctico completo para Ableton: canales reales (pads en canal 10), SysEx de RGB **de los 16 pads en un solo mensaje**, LEDs del touch strip, LCD con un helper en Node.js. | Último commit en jul 2024. Sin licencia, y parte del código viene del script ATOM de Ableton: **no copiar**. |
| [MiguelDuval/mpc-mk2-groovebox](https://github.com/MiguelDuval/mpc-mk2-groovebox) | Lo más parecido a esta idea: una groovebox Android para el MK2 (JUCE + Tracktion + Oboe). Tiene una buena división por etapas. | Solo documentación, **sin código de app** y nada probado en hardware. Incluye zips de auditoría de firmware/Ghidra: **no usarlos** (riesgo legal). Sirve como inspiración de arquitectura, nada más. |
| [VPC de vubeatz](http://www.vubeatz.com/vpc.html) | Prueba de que el enfoque funciona: una MPC independiente con secuenciador estilo MPC3000 que habla USB directo, sin driver de Akai. | Cerrado (beta para patrons). Solo MK1 y Renaissance, no MK2. |
| [Oboe – DrumThumper](https://android.googlesource.com/platform/external/oboe/+/ba2fb95054ea5cea728f1ec320e882b471e7ba15/samples/drumthumper) | Ejemplo oficial de Google: pads que disparan WAV con baja latencia. | Base para el motor de audio. Licencia Apache 2.0. |
| [PocketTracker (F-Droid)](https://f-droid.org/packages/com.conanizer.pockettracker/) | Sampler y secuenciador Android de código abierto sobre Oboe. | GPL v3: sirve de referencia, pero copiar código obliga a que tu app sea GPL. |
| [kurtjcu/MPC-project-file-definitions](https://github.com/kurtjcu/MPC-project-file-definitions) | Formato de proyectos `.xpj` de MPC. | Para más adelante (importar kits y programas de MPC). |

## 2. Protocolo conocido (por confirmar en la fase 0)

- **Puerto:** usar el puerto USB MIDI **Public**. El Private es exclusivo del software MPC. No se puede usar a la vez que MPC 2: hay que cerrarlo.
- **El aparato es "tonto":** no enciende nada solo. Todos los LEDs y el color de los pads los manda el host. Eso es bueno, porque tu app tiene el control total.
- **Pads:** notas en canal 10 (37, 36, 42, 82, 40, 38, 46, 44, 48, 47, 45, 43, 49, 55, 51, 53) más aftertouch de presión.
- **Botones:** note on 127 / off 0 en canal 1. LED de cada botón = CC con el mismo número (0 apagado, 1 tenue, 2 encendido; los bicolor llegan hasta 4).
- **Jog:** CC 100 (1 = derecha, 127 = izquierda); al pulsarlo manda la nota 111.
- **Touch strip:** posición de 14 bits, CC 33 (MSB) + CC 34 (LSB) (confirmado). Sus LEDs van en CC 57–65, y los de note repeat en CC 103–110.
- **RGB de un pad:** `F0 47 47 4A 65 00 04 <pad 00-0F> <R> <G> <B> F7` (valores 0–127).
- **RGB de los 16 pads de una vez:** `F0 47 47 4A 65 00 40` + 16 × `[pad R G B]` + `F7`.
- **LCD 160x80:** cabecera `F0 47 7F 4A 04`. La imagen se divide en 6 trozos PNG; cada uno se codifica en 7 bits y va en su propio SysEx con X/Y y tamaño. Hay dos bytes de longitud ambiguos (el "magic number"), que se resuelven comparando con las capturas `.syx` del repo de bcrowe306.
- **Hipótesis para el LCD (a validar en F0):** el campo de longitud son 2 bytes de 7 bits con el nº de bytes que siguen, igual que en el SysEx de pads (`00 04`, `00 40`). Los bytes 7–14 más el PNG forman **un solo bloque empaquetado en 7 bits**, cuyos metadatos son `[20, X, 00, Y, 00, P_lo, P_hi]`. Esto explica las fórmulas "mágicas" del POC y por qué las versiones Python, Go y JS no coinciden en algunos tamaños.
- **Nombre del puerto (según los POC):** `MPC Studio mk2 Public`.
- **Q-Links:** el MK2 no tiene; en MPC 2 su función la hace el touch strip.
- **Sin documentar:** curva de velocity y presión de los pads.
- Estado al día de cada mensaje: ver [docs/protocol.md](docs/protocol.md). El LCD ya está **confirmado** con la variante "clean" (ver [docs/lcd-protocol.md](docs/lcd-protocol.md)).
- ✅ **2026-11-29: la tablet Lenovo del usuario reconoce el MK2 como MIDI sin driver.** Se usa AMidi/android.media.midi y el plan B del USB directo queda descartado por ahora.

## 3. Arquitectura propuesta

```
┌────────────── App Android (Kotlin + Jetpack Compose) ──────────────┐
│ UI: pads, programas, browser de samples, secuencias, mezcla        │
│ Permiso USB · Foreground service (audio en segundo plano) · JNI    │
└───────────────▲──────────────────────────────┬─────────────────────┘
                │ comandos/estado (cola)       │
┌───────────────┴──────────── núcleo C++17 portable ─────────────────┐
│  mk2-driver      bytes MIDI ⇄ eventos semánticos                   │
│                  (PadHit, Pressure, Button, Jog, Strip14)          │
│                  + salida: RGB, LEDs, LCD (framebuffer→PNG→SysEx)  │
│  domain          Project → Sequence → Track → Program → Pad → Layer│
│  engine          sampler (voces, velocity, choke, ADSR) + sequencer│
│                  con reloj exacto a nivel de muestra en el hilo audio│
└──────▲────────────────────────────────────────────▲────────────────┘
       │ transporte MIDI (interfaz)                  │ backend de audio (interfaz)
  Android: AMidi (NDK) ← android.media.midi     Android: Oboe
  Windows: RtMidi (para desarrollar en el PC)   Windows: miniaudio
```

**Por qué así:**
1. **Portabilidad real.** Driver, dominio y motor son C++ sin dependencias de Android. El mismo núcleo corre en Windows con el MK2 conectado al PC, así desarrollas y depuras rápido sin pasar por la tablet en cada cambio. Más adelante podría correr en Linux, una Raspberry Pi o como plugin.
2. **Hilos sin bloqueos.** MIDI → cola lock-free SPSC → hilo de audio. La UI nunca toca el hilo de audio. El LCD se dibuja en su propio hilo a unos 10–15 fps, porque los SysEx grandes saturan el USB si se mandan más rápido.
3. **UI semántica.** La UI y el dominio nunca ven bytes MIDI, solo eventos del tipo `PadHit(pad=3, vel=96)`. Si otro día quieres soportar el MK1, la Renaissance o una MPD, solo se escribe otro driver.
4. **Sin JUCE ni Tracktion de entrada.** Son pesados y tienen licencias GPL/AGPL o comerciales. Un sampler con secuenciador de 16 pads es abarcable con Oboe y código propio. Si luego hace falta algo pesado (time-stretch, plugins), se reconsidera.

## 4. Fases de trabajo

Cada fase termina en algo que puedes **tocar con el MK2**.

### F0 – Validar el hardware (en Windows, Python, 1–2 días)
- Herramienta `tools/mk2probe.py` (python-rtmidi):
  - `ports`: lista los puertos MIDI y detecta Public y Private.
  - `monitor`: vuelca todo lo que manda el equipo. Con esto se averiguan la velocity, el aftertouch, los canales y el formato del touch strip.
  - `pads`: arcoíris en los 16 pads (SysEx individual y masivo).
  - `leds`: recorre todos los CC de LEDs.
  - `lcd`: primero reenvía los `.syx` de bcrowe306; después genera una imagen propia de 160x80.
- Prueba en Android: conectar el MK2 a la tablet con un adaptador OTG (si no enciende, con un hub alimentado) y abrir cualquier app de monitor MIDI. ¿Aparece el MK2?
- **Entregable:** `docs/protocol.md`, con cada mensaje marcado CONFIRMED / UNCONFIRMED.
- **Decisión que sale de aquí:** si Android lo reconoce como MIDI, se usa AMidi. Si no, se pasa a USB host directo (`UsbManager` + endpoints bulk), que es como lo hace vubeatz.

### F1 – `mk2-driver` en C++ (núcleo portable) ✅ cerrado 2026-11-29
> Hecho: librería `mk2` (protocolo, PNG con deflate propio, framebuffer con fuente 5x7, Device), transporte WinMM y `mk2demo.exe`, todo validado en el MK2. Sin dependencias externas.

- Decodificar la entrada y codificar la salida: RGB (individual y masivo), LEDs y LCD (PNG → trozos → 7 bits → SysEx).
- Pruebas unitarias con los bytes confirmados en F0. El codificador LCD debe generar exactamente los mismos bytes que las capturas `.syx`.
- Demo de escritorio: los pads se iluminan al tocarlos y el LCD muestra el número del último pad.

### F2 – Motor de audio ✅ cerrado 2026-11-29
> Hecho: sampler portable (8 bancos × 16 pads, 32 voces, ADSR, choke, mono/poli, sin reservas de memoria en el hilo de audio, ~4 % de CPU con 32 voces), lector WAV robusto, kit sintetizado, backend WASAPI (10,7 ms compartido / 5,3 ms exclusivo en el equipo del usuario) y `mk2play.exe` probado en el MK2.

- Sampler de 16 pads × 8 bancos (A–H): polifonía, velocity → volumen y filtro, choke groups, ADSR y one-shot/loop.
- Backend sin dependencias: **WASAPI** en Windows y **AAudio** (NDK, Android 8+) en Android. Oboe/miniaudio solo si hiciera falta más adelante.
- **Criterio:** latencia pad → sonido menor de 15 ms en la tablet. Se mide con la app de pruebas de Oboe.

### F3 – Secuenciador estilo MPC ✅ cerrado 2026-11-30
> Hecho: `mk2::Engine`, secuenciador exacto a nivel de muestra (PPQ 960) con grabación compensada por latencia, quantize/swing, note repeat, cuenta previa, metrónomo (Off/RecOnly/Always), erase, undo/redo, tap tempo y longitud de 1 a 8 compases. Integrado en `mk2play` con los controles del MK2 y probado por el usuario.

- Grabación en tiempo real con overdub y quantize, note repeat desde el touch strip (1/4 a 1/32t), tap tempo y swing.
- Reloj exacto a nivel de muestra en el hilo de audio; play, stop y record desde el hardware.

### F4 – App Android (Kotlin + Compose) — parte 1 ✅ cerrada 2026-11-30
> Hecho: app `dev.mk2.groovebox` en la tablet del usuario (Lenovo TB330FU, Android 15) con el mismo núcleo (`Groovebox`) que en el PC, AAudio (~22 ms, compartido) y AMidi (puertos 0/0). Servicio en primer plano (sigue sonando en segundo plano) y reconexión en caliente probada: desconexión en ~28 ms y reconexión ~0,1 s después de enchufar. Lección: nunca bloquear el hilo MIDI enviando a un transporte muerto.
> Pendiente (parte 2): browser de samples (SAF), sampleo desde micrófono/USB, pantallas Program/Pad edit, Sequence y Mixer.
> **Dirección visual elegida (2026-11-30): estilo C**, chasis y teclas oscuras de consola 90s con LEDs, más el LCD monocromo retroiluminado de sampler (verde por defecto, con ámbar y azul como opciones) y teclas F1–F6 bajo la pantalla. Diseño: https://claude.ai/artifact/KV4jQTHKuVMJPuGLmZRCRE
> **Nueva función: importar audio desde vídeo** (como Koala). Usa APIs del sistema sin dependencias: MediaExtractor + MediaCodec para decodificar la pista de audio a PCM, MediaMetadataRetriever para las miniaturas de la tira, VideoView para la vista previa. Incluye selección IN/OUT (también con el jog del MK2), extracción a un pad y troceo opcional.

- Permisos USB, reconexión en caliente y foreground service.
- Pantallas: Main, Program/Pad edit, browser de samples (SAF), Sequence y Mixer.
- Sampleo desde el micrófono o una interfaz USB.

### F5 – Feedback completo en el hardware
- UI propia en el LCD (dibujada a 160x80 → PNG), siguiendo los modos MPC (Main, Browse, Sample Edit...).
- **LCD del MK2 en estilo C** (pedido del usuario): dos tonos con la misma paleta que la app (verde, ámbar o azul), barra de título en vídeo inverso y una página por modo de la app (PADS, SAMPLE, SEQ, BROWSE), que sigue al modo activo. Al ser monocromo, el PNG ocupa menos de 1 KB por imagen y se puede refrescar más rápido. Maqueta: artboard 7 del lienzo de diseño.
- **Forma de onda en el LCD** (idea del usuario): dibujar la onda del sample del pad seleccionado, con marcadores de inicio/fin y el cursor de reproducción en vivo.
- **Redibujado parcial:** confirmado que el LCD acepta rectángulos libres. Se compara cada frame con el anterior y solo se envían los rectángulos que cambiaron (cada SysEx < ~5 KB). Así los medidores y la barra del strip se mueven con fluidez.
- LEDs y pads reflejan el estado: banco, mute, color por programa y paso actual.

### M1.3 – Hornear / resamplear como proceso creativo (pedido del usuario, estilo SP-202)
- **BAKE por pad**: renderiza el sample del pad a través de su máquina (frecuencia, bits, interpolación, filtros y drive), su afinación y su filtro, y lo sustituye por el resultado. Así el "cambio de resolución" queda grabado en el sample y se puede encadenar: hornear varias veces degrada cada vez más, como al remuestrear en un SP-202.
- **Calidades rápidas al estilo SP-202**: HI-FI, STD, LONG y LO-FI, como atajo de conversión.
- **Deshacer**: el original se guarda hasta guardar el proyecto o hasta un nuevo BAKE.
- **Resample del master** (grabar la mezcla a un pad) entra en M4 · Samplear.

### M6+ – Efecto VINYL (más adelante, pedido del usuario)
- Simulación de vinilo tipo SP-202/SP-404: crackle y polvo, ruido de superficie, wow y flutter, compresión y EQ lo-fi. Va como efecto de bus o de master dentro de M6, y también aplicable al hornear.

### M7 – BEAT FX de actuación (idea del usuario, inspirada en "Flex Beat" de la MPC Sample)
- Un modo de actuación en el que los 16 pads disparan efectos rítmicos sobre la secuencia que suena: repetición o stutter a 1/4…1/32, beat chop, reverse, tape stop, scratch, half-speed y trance gate. El pad 1 es "sin efecto".
- Arranque cuantizado opcional, modos ONE SHOT o LOOP, y mezcla dry/wet con la barra táctil.
- Técnica: un búfer circular de los últimos compases de la salida master, que se manipula en el hilo de audio sin reservas de memoria.
- El nombre de la función será genérico (BEAT FX), no "Flex Beat".

### M7.1 – Créditos y salvapantallas (pedido del usuario, justo después de M7)
- **Logo "TIMBLESS" en pixel art**: un bitmap propio, el mismo en la tablet y en el LCD del MK2.
- **Ventana ACERCA DE en la tablet**, en estilo C:
  - El logo animado: se enciende píxel a píxel y luego le pasa un barrido de brillo.
  - "Hecho por Timbless" (Yimer Sanabria), Instagram @timbless98 (https://www.instagram.com/timbless98/), GitHub T1mBless (https://github.com/T1mBless) y la versión.
  - Los enlaces se abren con un Intent.
- **Salvapantallas estilo DVD** tras 5 minutos sin tocar la tablet ni el MK2:
  - El logo rebota y cambia de paleta en cada rebote. El audio sigue sonando.
  - Cualquier toque o pulsación lo quita sin activar nada.
  - En la mini pantalla del MK2 también rebota: alterna normal e invertido y parpadea en las esquinas.
- **Arranque en el MK2**: al conectarlo, el logo se dibuja en ~1,5 s y luego pasa a MAIN.
- **Página de créditos en el MK2**, dentro de AJUSTES.
- **Estado: implementado (pendiente de validar en la tablet y el MK2).** Detalles en `docs/mk2-workflow.md` (Arranque, reposo y créditos). El logo vive en `core/include/mk2/app/logo_timbless.hpp` y su copia en Kotlin (`TimblessLogo.kt`); deben mantenerse iguales.

### Pulido pedido por el usuario (2026-12-01, después de M7)
La app ya es funcional. Estos son ajustes de flujo que el usuario irá detallando:
- **SONG con los pads**: armar la canción añadiendo secuencias al golpear pads (como en NEXT SEQ, pero escribiendo en la lista de la canción).
- **GRUPOS y stems profesionales (pedido del usuario)**:
  - **8 buses de GRUPO con ruteo libre.** Sustituyen a los "buses de programa", hoy atados al banco.
    - Cada pad elige su grupo (campo `grp` en MIXER). Por defecto es el de su banco, así que suena igual que ahora.
    - Cada grupo tiene nombre editable (DRUMS, BASS, KEYS, LEADS, PERC, VOX, FX, OTHER…), color, vol y 2 inserts (p. ej. la compresión de bus).
  - **Los 4 AUX siguen libres** (4 envíos por pad). Cada AUX tiene además un **destino de retorno** (`out`):
    - **MASTER** (por defecto).
    - **Un GRUPO**: por ejemplo, la room reverb de la batería vuelve a DRUMS, pasa por el COMP de ese grupo y sale en su stem.
    - Sin bucles posibles, porque solo los pads envían a los AUX.
  - **Export de stems por grupo**, alineados y del mismo largo:
    - **CON EFECTOS** (por defecto): una pasada offline por grupo, con solo ese grupo sonando y sus envíos a los AUX. La suma de los stems = la mezcla antes del master.
    - **SECOS**: los grupos sin envíos y los retornos de AUX como stems aparte.
    - Siempre se exporta además `MIX.wav` (con el master) como referencia.
    - Opcional: un stem por pad.
  - **Carpeta**: `exports/<proyecto>_stems_<fecha>/`, con archivos como `01_DRUMS.wav`, `AUX_A_REVERB.wav` y `MIX.wav`.
- **Capturar BEAT FX y la actuación (pedido del usuario)**:
  1. **REC MIX** (rápido): graba la salida master en tiempo real a un WAV en `exports/`, con BEAT FX, el strip, los mutes y todo lo demás. Reutiliza la toma del master de REC IN.
  2. **Resampleo a pad**: ya existe (REC IN → fuente RESAMPLE → SYNC). Falta documentarlo como receta para convertir los efectos en material del beat.
  3. **M10 · Automatización y duraciones en SEQ EDIT** (hito propio):
     - **Carriles FX** en SEQ EDIT, uno por efecto de BEAT FX usado (pueden solaparse, como en el modo en paralelo).
       - Cada evento es un **bloque con inicio y duración**: tocar añade (1 pulso), arrastrar el borde derecho cambia la duración (cuantizada a GRID), pulsación larga + arrastre lo mueve y tocar el bloque lo borra.
       - **Curva de control** (strip/ctl) dibujable dentro del bloque.
     - **Grabación en vivo**:
       - AUTOMATION R/W del MK2 cambia entre OFF, READ y WRITE.
       - En WRITE con REC u OVERDUB, las pulsaciones de BEAT FX se graban como bloques con la duración mantenida, y los movimientos del strip como curva.
       - Precisión de muestra. Se reproduce en vivo y en el export offline y los stems.
     - **Dos capas de automatización**, como MPC (por secuencia) y los DAW (arreglo):
       - **FX de secuencia**: en SEQ EDIT. Se repiten con cada aparición de la secuencia (efectos del groove).
       - **FX de canción**: una línea de tiempo de toda la canción en SONG, con los mismos carriles, bloques con duración y curvas. Para transiciones únicas: riser antes del drop, tape stop final…
       - **Destino de la grabación**: con WRITE, en modo canción va a la capa de canción y con una secuencia suelta va a la secuencia. El campo `auto` (SEQ/SONG) lo puede forzar.
       - Las dos capas suenan juntas (se combinan en la cadena del modo en paralelo) y salen en el export y los stems.
     - **Duración de notas**: arrastrar el borde derecho de una nota en SEQ EDIT cambia su `durTicks`.
       - Se oye en pads en modo NoteOn (o con el corte por duración). En one-shot el sample suena completo, como en la MPC, y la duración se dibuja tenue.
       - En STEP del MK2: mantener un paso + jog cambia su duración.
- **Nombrar secuencias (y proyectos)**:
  - **Tablet**: pulsación larga en el chip de la secuencia (SEQ, SONG, NEXT SEQ) y aparece el teclado.
  - **MK2**: edición de texto estilo MPC (el jog elige la letra, `<` `>` mueve el cursor, pulsar el jog confirma). La misma edición sirve para nombrar proyectos.
- **M9 · Modo táctil completo + MIDI Learn** (requisito para publicar):
  - Todo lo que hoy solo hace el MK2 pasa a la pantalla: SHIFT, ERASE, UNDO, 16 LEVELS, NOTE REPEAT, TC, un jog virtual, las flechas y un strip táctil.
  - En todas las páginas, los campos se tocan y se ajustan arrastrando.
  - MIDI Learn para otros controladores.
- **COMP con ataque**: el ataque es fijo (5 ms). Hay que darle un parámetro propio o un segundo nivel de parámetros.
- **M8 · Mezcla pro (idea del usuario)**: ampliar los efectos a **8 parámetros** (2 páginas de 4; en el MK2 se cambia de página con SHIFT). Así entran el ataque del COMP y los nuevos tipos:
  - **EQ GRÁFICO**: 10 bandas por octava de 31 Hz a 16 kHz, ±12 dB. Se puede poner en cualquier slot y cuesta ~0,2 % por instancia.
  - **LIMIT**: limitador con anticipación de ~1,5 ms. Pensado para el último slot del master. Parámetros:
    - **GAIN**: ganancia de entrada de 0 a +18 dB, para empujar el volumen del master en recintos que lo pidan.
    - **CEIL**: techo de −12 a 0 dBFS.
    - **RELEASE**.
    - Medidor de reducción de ganancia (GR), para ver cuánto está apretando.

  La compresión en paralelo (NY) ya se puede hacer con un AUX (COMP + EQ) y el envío de cada pad: se documentará como receta.
- **Medidores con dither (idea del usuario)**: medidores con tres niveles.
  - **Cuerpo sólido** = nivel RMS.
  - **Trama de dither** al 50 % entre el RMS y el pico.
  - **Línea de pico retenido** durante ~1,5 s, y después cae despacio.
  - **Indicador de clip** arriba, con la trama más densa.

  Va en la tablet (MIXER y FX) y en el LCD del MK2 (los 16 faders mini de MIXER). El motor tiene que publicar el RMS además del pico.
- **Análisis de samples (tipo Serato Sample)**:
  - **BPM**: onsets + periodicidad en 70–180 BPM, corrigiendo el doble o la mitad. Arregla el BPM absurdo de SAMPLE EDIT con samples cortos.
  - **Tonalidad**: cromagrama de las 12 notas comparado con los perfiles de las 24 tonalidades; da la tonalidad y la confianza.
  - **Dónde se ve**: en el browser y en SAMPLE.
  - **MATCH KEY**: afina el pad a la tonalidad de la escala del proyecto.
  - **MATCH BPM**: cambia la velocidad, que también cambia el tono.
  - **Después, como hito aparte**: time-stretch real, que cambia el tempo sin cambiar el tono.
- **PIANO ROLL** (para las notas tocadas con 16 LEVELS en TUNE):
  - **Tablet**: vista ROLL de un pad en SEQ EDIT.
    - Filas = notas (las de la escala elegida o las 12 cromáticas, con la tónica resaltada).
    - Las notas se dibujan con su duración.
    - Tocar añade o borra.
    - Arrastre vertical = tono; horizontal = mover en el tiempo; desde el borde = duración.
    - Carril de velocity y acordes.
  - **Núcleo**: funciones para añadir una nota con tono y para cambiar el tono y la duración de una nota concreta. La nota se identifica por pad, tick y tono, para que los acordes funcionen.
  - **MK2**: en STEP, el nombre de la nota de cada paso, y mantener un paso + jog cambia su tono.
- **STEP como en la SP-404 o el Pocket Operator**:
  - Mantener SAMPLE SELECT (o el botón que se decida) + pad elige el sonido a secuenciar, y el pad suena para oírlo.
  - Al soltar, los pads vuelven a ser los 16 pasos, con el color de ese sonido y el cabezal visible.
  - Extra: mantener un paso + jog ajusta la velocity o el tune de ese paso.
- Otros que el usuario irá pasando.

### F7 – Modo vídeo-performance (idea del usuario, opcional)
- Cada sample importado de un vídeo guarda la referencia a su origen (archivo, pista, IN/OUT).
- Al disparar ese pad (a mano o desde la secuencia), una ventana de vídeo reproduce el fragmento correspondiente, sincronizado con el audio (MediaCodec/SurfaceView, varios decodificadores precargados para que la respuesta sea inmediata).
- Opcional: grabar la sesión en un MP4 (audio de la salida más los fragmentos disparados, compuestos con MediaCodec + MediaMuxer) para crear contenido.
- Requisito previo: importar audio desde vídeo (F4 parte 2).

### F6 – Extras
- Guardar y cargar proyectos, exportar WAV, Ableton Link e importar kits `.xpm`/`.xpj` de MPC.

## 5. Riesgos

| Riesgo | Mitigación |
|---|---|
| Android no reconoce el MK2 como MIDI | Plan B: USB host directo (F0 lo decide). |
| La tablet no da corriente suficiente | Hub USB alimentado o adaptador OTG con carga. |
| El formato del LCD es ambiguo | Comparar byte a byte con los `.syx` reales. El POC Python de bcrowe306 sirve de guía para leer, no para copiar. |
| Controles sin documentar | `mk2probe monitor` en F0 (resuelto: no hay Q-Links y el strip es de 14 bits). |
| Licencias | Los repos de referencia no tienen licencia: se reimplementa desde lo observado (clean-room) y no se toca el firmware ni los zips de Ghidra. El código propio puede ser MIT/Apache. |
| Conflicto con MPC 2 | La app exige que el software MPC esté cerrado; mismo comportamiento que VPC. |

## 6. Estructura del repositorio (propuesta)

```
Midi/
├─ PLAN.md
├─ docs/protocol.md          ← sale de F0
├─ tools/mk2probe.py         ← F0
├─ core/                     ← C++17, CMake
│  ├─ driver/  domain/  engine/
│  ├─ transport/ (rtmidi | amidi)   audio/ (miniaudio | oboe)
│  └─ tests/
│  └─ demo/                  ← demo Windows (mk2demo.exe) para desarrollar con el MK2 en el PC
└─ android/                  ← Gradle, Kotlin + Compose, JNI hacia core/
```
