# M7 · BEAT FX (contrato común)

Estado: en desarrollo (2026-12-01); partes A y B implementadas (ver §7). Es un modo de actuación, inspirado en la idea de "Flex Beat" pero con un nombre genérico: los 16 pads disparan efectos rítmicos sobre **toda la mezcla que suena**.

Partes:
- **A**: DSP en `core/engine`.
- **B**: `Groovebox`, LCD, LEDs, proyecto y JNI.
- **C**: tablet.

Si hay que cambiar el contrato, se anota aquí y se avisa al líder.

## 1. Dónde va en la señal

```
… programas + AUX ─► suma ─► [BEAT FX] ─► FX MASTER 1..4 ─► (+ metrónomo) ─► vol master ─► soft-clip
```

- El BEAT FX recibe la suma de programas y AUX, antes de la cadena del master. Así el COMP y el VINYL del master colorean el resultado.
- El metrónomo y la preescucha no pasan por él.
- **Historial**: un búfer circular estéreo de **8 s** con la entrada del BEAT FX. Se escribe siempre (es solo una copia de memoria, muy barato) y se reserva en `prepare()`.
- **Sin efecto activo, el coste es cero**, aparte de esa copia.
- El BEAT FX **no se graba** en la secuencia ni sale en el export WAV. Es actuación; la automatización vendrá más adelante.

## 2. Efectos (pad → efecto; el pad 1 es el de abajo a la izquierda, como en el resto de la app)

| Pad | id | Nombre (LCD, ≤ 7 caracteres) | Qué hace | Qué controla el strip |
|---|---|---|---|---|
| 1 | `off` | OFF | Suelta el efecto activo (también lo hace soltar el pad si no está enganchado) | — |
| 2 | `rep4` | RPT 1/4 | Captura 1/4 en el instante de inicio y lo repite en bucle | wet |
| 3 | `rep8` | RPT 1/8 | Ídem con 1/8 | wet |
| 4 | `rep16` | RPT 1/16 | Ídem con 1/16 | wet |
| 5 | `rep32` | RPT 1/32 | Ídem con 1/32 | wet |
| 6 | `rep16t` | RPT 16T | Ídem con 1/16 de tresillo | wet |
| 7 | `rev` | REVERSE | Lee el historial hacia atrás desde el instante de inicio | wet |
| 8 | `tstop` | TAPESTP | La velocidad baja de 1 a 0 (el pitch cae) y se queda en silencio | duración: de 1/8 a 2 compases (por defecto 1 pulso) |
| 9 | `half` | HALF | Media velocidad (una octava abajo); se resincroniza cada compás con un crossfade de 10 ms | wet |
| 10 | `scr` | SCRATCH | Scratch automático (baby scratch de 1/8); con el strip tocado, la posición del strip manda (lectura ±1/4 alrededor del inicio) | posición |
| 11 | `gate8` | GATE 8 | Trance gate a 1/8, con bordes suaves de 2 ms | profundidad |
| 12 | `gate16` | GATE16 | Trance gate a 1/16 | profundidad |
| 13 | `chop` | CHOP | Cada 1/8 suena una corchea al azar del último compás (semilla fija por activación) | wet |
| 14 | `djflt` | DJ FILT | Filtro DJ: strip a la izquierda = LP, a la derecha = HP, centro = abierto (SVF de 12 dB, Q 0,9, sin "ring") | corte |
| 15 | `echo` | ECHOOUT | La señal seca se apaga en 1 pulso mientras un delay de 1/8D con feedback 0,6 sigue con la cola; al soltar, el seco vuelve en 50 ms | feedback |
| 16 | `crush` | LO-FI | Bitcrush de 6 bits y bajada de frecuencia de muestreo a 8 kHz | cantidad |

Reglas comunes:
- **Wet** (0..1, por defecto 1) es la mezcla dry/wet global. El strip controla wet, salvo en los efectos donde la tabla dice otra cosa.
- **Transiciones**: entrar, salir o cambiar de efecto hace un crossfade de 5 ms. Nunca hay clics.
- **Arranque cuantizado** (`quant`: OFF, 1/16, 1/8, 1/4 o BAR; por defecto 1/16). Con el transporte en marcha, el efecto empieza en el siguiente límite de esa rejilla, con precisión de muestra. Con el transporte parado, o con OFF, empieza al instante. Soltar es siempre inmediato.
- **Modo** (`latch`):
  - OFF, por defecto: el efecto suena mientras se mantiene el pad. Con varios pads pulsados manda el último; al soltarlo se vuelve al anterior que siga pulsado.
  - ON: golpear un pad engancha su efecto, golpear otro lo cambia y golpear el mismo o el pad 1 lo suelta.
- **Velocidades de lectura variables** (tape stop, half, scratch): interpolación Hermite sobre el historial y nunca más allá de lo escrito. Si la lectura se queda más de 8 s atrás, se resincroniza con crossfade.
- **Tempo**: todas las rejillas siguen el tempo en vivo y la posición del transporte. Con el transporte parado, usan un reloj interno al tempo actual.
- Cero reservas, locks y excepciones en el hilo de audio, y la salida no depende del troceo de los bloques (igual que M6).

## 3. API del Engine (parte A)

```cpp
enum class BeatFxId : uint8_t { Off, Rep4, Rep8, Rep16, Rep32, Rep16T, Rev, TapeStop, Half, Scratch, Gate8, Gate16, Chop, DjFilter, EchoOut, Crush };
const char* beatFxId(BeatFxId);   const char* beatFxName(BeatFxId);   // "rep8", "RPT 1/8"
BeatFxId beatFxForPad(int pad);   // 0..15 → tabla de §2
void  beatFxStart(BeatFxId fx, int quantGrid);  // quantGrid: 0 = OFF, si no, ticks de la rejilla (960 PPQ); por la cola de comandos
void  beatFxStop();                              // vuelve a dry (inmediato, crossfade)
void  setBeatFxWet(float wet);                   // 0..1
void  setBeatFxCtl(float x, bool touching);      // 0..1 posición del strip; touching para SCRATCH
BeatFxId beatFxActive() const;   // lo que suena ahora (Off si nada)
bool  beatFxPending() const;     // hay un arranque esperando su límite de rejilla
```

### Notas de implementación (parte A) y desviaciones

- `beatFxActive()` y `beatFxPending()` los publica el hilo de audio al final de cada `process()` (atómicos relaxed), no una copia del lado de control: reflejan lo que suena de verdad. Un `beatFxStart` se ve en el siguiente callback.
- Cuantización: el límite de rejilla es un corte más del bloque (`nextSourceOffset`), igual que los eventos de la secuencia, así que el efecto empieza en la muestra exacta sin trocear dentro del BeatFx. Si el cabezal ya está en el límite (tolerancia 2e-3 muestras) empieza ya. Un `beatFxStart` nuevo sustituye a otro pendiente; `beatFxStop` lo cancela; si el transporte se para (o está en cuenta previa) el pendiente empieza al instante.
- `ctl`: cada efecto parte de su valor por defecto (TAPESTP 1 pulso, GATE profundidad 1, ECHOOUT feedback 0,6, LO-FI máximo, DJ FILT centro) hasta que el strip se toca durante esa activación; a partir de ahí usa el último `x` (suavizado 5 ms). TAPESTP: duración = 0,5 · 16^x pulsos (1/8 a 2 compases). ECHOOUT: feedback = 0,85 · x. LO-FI: x = 1 es 6 bits / 8 kHz; x = 0 casi transparente. DJ FILT: LP de 20 kHz a 80 Hz hacia la izquierda, HP de 20 Hz a 6 kHz hacia la derecha.
- GATE: periodo = la rejilla (1/8 = 480 ticks, 1/16 = 240), 50 % abierto al inicio de cada periodo; la profundidad es la atenuación del tramo cerrado.
- SCRATCH: con el strip tocado la lectura es `inicio + (2x-1)·1 pulso`, acotada a lo escrito; con el dedo quieto el disco está parado (silencio). Reancla al presente (crossfade 10 ms) si el ancla sale del historial.
- RPT: la longitud se fija al empezar (con el tempo de ese instante); el bucle no lleva fundido en la costura (repite exactamente el bloque).
- HALF y REVERSE se resincronizan (crossfade 10 ms) al cambiar de compás (HALF) o al agotarse el historial (todas).
- Hasta 4 efectos conviven mientras se desvanecen; si la suma de sus ganancias supera 1 se normaliza.

## 4. Groovebox y MK2 (parte B)

- **Modo `Mode::BeatFx`** (id `"beatfx"`, título `"BEAT FX"`), con **MODE + pad 15**. Se añade al final del enum.
- **En este modo los pads no tocan samples**: disparan efectos según §2. La lógica de "mantener" la gestiona Groovebox con una pila de pads pulsados (el Engine solo recibe start y stop).
- **Campos**: `quant` (OFF, 1/16, 1/8, 1/4, BAR), `latch` (OFF/ON) y `wet` (0–100 %). El strip va siempre a `setBeatFxCtl`; los efectos cuyo strip es wet lo usan como wet.
- **LCD 160×80**: título `BEAT FX` más el efecto activo (o `-`), una rejilla 4×4 con los nombres cortos (el activo invertido y el que espera parpadeando), y una línea con quant, latch y wet.
- **LEDs de los pads**: un color por familia (REPEAT, tiempo con REV/TAPE/HALF/SCR, GATE, CHOP, FILTER/ECHO/LO-FI). El activo brilla al máximo, el pendiente parpadea y el resto queda tenue. El pad 1 en blanco tenue.
- **Ajustes**: `quant`, `latch` y `wet` se guardan en el proyecto (v6). El efecto activo no se guarda.
- Al salir del modo con un efecto **enganchado**, sigue sonando (y puedes volver a soltarlo). Si **no estaba enganchado**, se para.
- **JNI**:

```kotlin
external fun beatFxPad(pad: Int, down: Boolean)   // la tablet manda pulsar y soltar, igual que un pad del MK2 en modo BEAT FX
external fun beatFxSetQuant(index: Int)           // 0 OFF, 1 1/16, 2 1/8, 3 1/4, 4 BAR
external fun beatFxSetLatch(on: Boolean)
external fun beatFxSetWet(wet: Float)
external fun beatFxSetCtl(x: Float, touching: Boolean)
```

Bloque `"beatfx"` de statusJson:

```json
"beatfx": {"active": 7, "pending": -1, "held": [7], "quant": 1, "latch": false, "wet": 1.0,
           "pads": [ {"id":"off","name":"OFF","fam":0}, … 16 ], "ctlLabel": "WET"}
```

Precisiones tras la parte C:
- `active`, `pending` y `held` usan índices de pad **0..15**, los mismos que `beatFxPad` (6 = REVERSE); `-1` es ninguno.
- `wet` va de 0 a 1.
- En la barra de modos de la tablet no hay botón BEAT FX, porque no cabe a 1280 dp. Se llega desde MODOS o desde el MK2.

`fam` es la familia del color: 0 OFF, 1 REPEAT, 2 TIEMPO, 3 GATE, 4 CHOP, 5 FILTRO, 6 ECHO, 7 LO-FI. `ctlLabel` dice qué controla el strip con el efecto activo.

## 4b. Touch strip con más provecho (pedido del usuario; parte B)

Hoy el botón del strip recorre TUNE, VOL, FOCUS, FILTER y PITCH. Se añaden tres modos (AUTO, FX y THROW) y el ciclo queda así:
**AUTO** → TUNE → VOL → FILTER → PITCH → **FX** → **THROW** → AUTO. FOCUS sale del ciclo (AUTO lo hace en SAMPLE).

### AUTO (contextual; por defecto)
- MIXER: el strip mueve el `vol` del canal seleccionado en **relativo** (sin salto al tocar; el strip entero = 36 dB; los LEDs del strip = nivel actual). Cada toque, y cada cambio de canal durante el toque, toma su propia referencia. El jog sigue moviendo el campo con foco, y el foco por defecto de MIXER pasa a `pan`.
- FX: `mix` del slot activo, relativo (el strip entero = 0..100 %); en un slot vacío no hace nada.
- BEAT FX: el ctl del efecto (§4). SAMPLE: el cursor. Resto de páginas: como TUNE.
- FX (learn) y THROW, si están elegidos, mandan en todas las páginas. El modo no se guarda en el proyecto (siempre se arranca en AUTO).

### FX (strip asignable, "learn")
- **Asignar**: en la página MIXER o FX, con el foco en un campo numérico, **SHIFT + tocar el strip** asigna ese campo al strip. El LCD lo confirma con `STRIP: AUX B TIME`.
- **Qué se puede asignar**: cualquier `p1`..`p4` o `mix` de cualquier cadena o slot, el retorno de un AUX, el vol de un programa, el vol master, el vol o el pan de un pad, un envío de un pad o una banda del EQ.
- **Uso**: en modo FX, el strip controla ese destino **desde cualquier página**, sin tener que estar en MIXER o FX.
- **Destino**: `ctl.stripTarget`, con tipo y dirección (cadena, slot, índice, pad o banda). Se guarda en el proyecto (v6).
- **SPRING** (campo `spring` en AJUSTES o en MIXER, OFF/ON, por defecto OFF): con ON, al soltar el strip el destino vuelve en ~150 ms al valor que tenía antes de tocarlo. Sirve para barridos momentáneos.
- **LEDs del strip**: muestran el valor actual del destino.
- **Sin destino asignado**: el LCD dice `STRIP: SHIFT+TOUCH = ASIGNAR` y el strip no hace nada.

### THROW (envío momentáneo, estilo dub)
- Mientras se toca el strip, el **envío del pad seleccionado** al AUX elegido sube a la posición del strip. Al soltar, vuelve a su valor anterior en ~100 ms.
- **AUX destino**: campo `throw` (A–D, por defecto B, que es el DELAY por defecto).
- Con **SHIFT mantenido**, el throw se aplica a **todos los pads del banco** a la vez.

### En BEAT FX
En modo BEAT FX el strip va siempre a `setBeatFxCtl`, como dice §4, sea cual sea el modo del strip.

### JSON
- `"strip"`: el id del modo actual, como ahora, con los ids nuevos `"fx"` y `"throw"`.
- `"stripTarget"`: el texto del destino, p. ej. `"AUX B TIME"`, o `""` si no hay.
- `"spring"`: bool.
- `"throwAux"`: 0..3.

La tablet muestra `STRIP: FX · AUX B TIME` en la cabecera, donde ya pone `STRIP: TUNE`.

## 5. Tablet (parte C)

- **BeatFxScreen** (modo `beatfx`, estilo C):
  - Rejilla 4×4 grande (el pad 1 abajo a la izquierda, como `PadsScreen`) con nombre y color de familia. Pulsar y soltar llaman a `beatFxPad`, multitáctil: se pueden mantener varios. El activo va invertido y el pendiente parpadea.
  - Al lado: QUANT (chips), LATCH (conmutador), WET (fader vertical) y una **tira táctil grande** (XY de un eje) que llama a `beatFxSetCtl(x, touching)` con su etiqueta `ctlLabel`.
- `ModeEntry(15, "beatfx", "BEAT FX")` en el mapa de modos y un botón BEAT FX en la barra si cabe (si no, se llega desde MODOS).
- Latencia: los toques se mandan al instante, no por la cola de órdenes limitada.

## 6. Proyecto nuevo en blanco (pedido del usuario; parte B, va junto con M7)

- **Qué hace**: `Groovebox::newProject()` deja un proyecto vacío:
  - los 128 pads sin sample y con sus `PadParams` por defecto (EQ plano, sin envíos ni inserts);
  - las 16 secuencias vacías, con la longitud y el tempo por defecto;
  - la canción vacía;
  - el mixer por defecto: AUX A con REVERB, AUX B con DELAY y el resto vacío;
  - mutes y solos quitados, y el BEAT FX parado;
  - un nombre nuevo libre (`PROJ_00N`) y el proyecto sin cambios pendientes ("dirty").
- **No toca**: las carpetas de la biblioteca, la paleta del LCD ni los ajustes del equipo.
- **Undo**: se vacía.
- **Autoguardado**: se escribe enseguida, así que al reiniciar la app se abre el proyecto en blanco.
- **Confirmación**: si el proyecto actual tiene cambios sin guardar, se pide con el mecanismo que ya existe (`JOG = OK`, como en "GUARDAR"), con el texto `NEW: DISCARD CHANGES?`.
- **Desde el MK2**: **SHIFT + MODE + pad 1** (MAIN) abre el NEW con confirmación. Si eso choca con algo que ya existe, otra combinación libre (se documenta en `docs/mk2-workflow.md`).
- **Desde la tablet**: botón **NUEVO** en el menú de proyecto, al lado de GUARDAR y CARGAR. Pide confirmación si hay cambios sin guardar.
- **JNI**: `external fun newProject()`. Se puede tocar el Kotlin mínimo necesario: `NativeBridge`, `Mk2Backend` y el menú o pantalla de proyecto.
- **El kit de prueba sintetizado**: solo se carga en el primer arranque, cuando no hay ningún proyecto ni autoguardado. Ya no se carga en cada arranque.
- **Pruebas**: tras `newProject()` no queda ningún sample, ninguna secuencia ni canción tiene eventos y el mixer está en los valores por defecto. Con cambios sin guardar pide confirmación. Además, guardar y cargar un proyecto en blanco funciona.

## 7. Parte B: implementado (2026-12-01) y desviaciones

§4, §4b y §6 están implementados en `core/app/groovebox.cpp`, `core/include/mk2/app/{groovebox,lcd_c}.hpp`, `core/app/project_io.*`, `android/app/src/main/cpp/jni_bridge.cpp` y el Kotlin mínimo de NUEVO. Pruebas: `m7_*` en `core/tests/test_groovebox.cpp`.

- **Proyecto v6**: bloques `"beatfx"` (`quant`, `latch`, `wet`) y `"strip"` (`spring`, `throwAux`, `target {kind,a,b,c}`). Una v5 carga con los valores por defecto. `kProjectVersion = 6` (se actualizó `test_library.cpp`, que comprobaba la versión). El efecto activo y el modo del strip no se guardan.
- **JSON**: la clave del modo del strip sigue siendo `"stripMode"` (la que ya parsea la tablet), con los ids nuevos `"auto"`, `"fx"` y `"throw"`; más `"stripTarget"`, `"spring"`, `"throwAux"` y el bloque `"beatfx"` tal como lo parsea `parseBeatFx` (`active`/`pending`/`held` = pads 0..15, wet 0..1; `ctlLabel`: WET, DURATION, POSITION, DEPTH, CUTOFF, FEEDBACK, AMOUNT). Las rejillas `name` salen de `beatFxName` (el contrato decía ≤ 7 caracteres pero "RPT 1/16" y "RPT 1/32" tienen 8): el LCD usa etiquetas propias de ≤ 6 caracteres (`R 1/16`, `TAPE`, `SCRTCH`...).
- **BEAT FX**: pila de pads mantenidos y latch en Groovebox (el Engine solo recibe start/stop); el pad 1 (OFF) suelta todo; cambiar `latch` suelta lo que suene; el strip va al ctl y, con REPEAT/REVERSE/HALF/CHOP activos, también al wet (que queda en el campo `wet`). `pending` = último pad pedido mientras el Engine publica un arranque en espera.
- **Strip FX**: SHIFT + tocar en MIXER/FX asigna y pasa el strip a FX (no se asigna en modo THROW, donde SHIFT = todo el banco; con un campo no numérico avisa `STRIP: NO ASIGNABLE`). El destino se controla por los mismos setters que los campos. SPRING y THROW vuelven con una rampa (150 / 100 ms) que avanza el hilo de UI o, sin controlador, el trabajador. `STRIP: SHIFT+TOUCH = ASIGNAR` mide 28 caracteres: el LCD del MK2 lo recorta con "..." (la franja de aviso cabe 25); la tablet lo muestra entero.
- **Proyecto nuevo**: `Groovebox::newProject()` (sin confirmación, asíncrono, por el trabajador) y `askNewProject()` (con confirmación `NEW: DISCARD CHANGES? JOG=OK` si hay cambios). Atajo MK2: **SHIFT + MODE + pad 1** (libre: antes SHIFT+MODE no hacía nada). Para dejar el undo del Engine vacío se carga el banco pasando primero por la secuencia 2 si la activa es la 1 (el Engine deja un nivel de undo al recargar sobre la activa). `Groovebox::isFirstRun()` (sin proyectos ni autoguardado) decide el kit de prueba: `jni_bridge` y `mk2play` lo cargan solo si `restoreAutosave()` falló y es el primer arranque (mk2play también con `--no-restore`).
- **Tablet**: `NativeBridge.newProject()`, `Mk2Backend.newProject()` (real y falso), botón NUEVO en F5 de BROWSE (sustituye a "+ CARPETA", que sigue en el panel de carpetas) y en el menú de pulsación larga del LCD; con `project.dirty` abre un diálogo de confirmación. La cabecera muestra `STRIP: AUTO · VOL`, `STRIP: FX · AUX B TIME`, etc.
- **LEDs de banco**: solo el del banco actual. (Revisado en M8: A–D valor 2 fijo y E–H valor 2 parpadeando a ~1 Hz, provisional hasta confirmar los colores con el probador de DIAG; ver la sección 8 y `docs/hardware-reference.md`.)

## 8. Página 2 de BEAT FX y DJFX LOOPER (M8)

Inspirado en el DJFX Looper de la línea SP (nombre genérico).

- **Página 2**: con **SHIFT mantenido** los 16 pads disparan la página 2 (misma pila de mantenidos, latch y quant que la página 1). Un pad se suelta en la página en que se pulsó, aunque SHIFT cambie mientras tanto (un pad de la página 2 mantenido sigue sonando al soltar SHIFT). Pad 1 = OFF, pad 2 = **LOOPER** (`id "looper"`, LCD `LOOPER`, familia 8 "LOOP", color lima), pads 3–16 = los 14 efectos de actuación de la sección 9. Códigos de pad en `held`: 0..15 página 1, 16..31 página 2 (pad + 16). `active` y `pending` del estado son **ids de efecto** (0..30; en la página 1 id = pad; en la página 2 id = 15 + pad, LOOPER = 16).
- **Motor** (`BeatFxId::Looper`, `kBeatFxCount` = 17): al empezar (cuantizado como los demás) copia a un banco propio las L últimas muestras del historial (más una pre-roll de 3 ms para la costura), y las reproduce en bucle con velocidad continua v en [−2, +2] (negativa = reversa), interpolación Hermite de 4 puntos. v sigue al strip con un suavizado de ~20 ms (la fase integra v: sin saltos de fase). Con |v| < 0,125 el nivel baja linealmente (parado = silencio, sin continua).
- **Costura**: en los últimos 3 ms de la fase del bucle se mezcla, con potencia constante (cos/sin), con las muestras que precedían al bucle (`q − L`); así el final enlaza con el principio en cualquier dirección y a cualquier velocidad, sin clic. (La ley √ se descartó: su pendiente infinita en los extremos daba un escalón.)
- **Strip → velocidad** (`looperSpeed(x)`, continua y monótona, lineal a trozos): `x ≤ 0,24`: `−2 + 2·x/0,24`; `0,24 < x < 0,26`: `0` (zona muerta, parado; 0 en x = 0,25); `0,26 ≤ x ≤ 0,5`: `(x − 0,26)/0,24` (1× en el centro); `x > 0,5`: `1 + 2·(x − 0,5)` (+2 en x = 1). Al soltar el strip se queda la última v (el MK2 y la tablet reenvían la última x con `touching = false`); un LOOPER nuevo arranca en 1× si el strip no se está tocando. `ctlLabel` = `SPEED`.
- **Longitud**: `setBeatFxLen(index)`, 0..4 = 1/16, 1/8, 1/4 (por defecto), 1/2, BAR (240/480/960/1920/3840 ticks al tempo de ese momento; acotada al historial: ~8 s). Con el LOOPER sonando **recaptura en vivo**: lanza un bucle nuevo con las últimas L muestras de la entrada hasta ese instante y retira el viejo con el crossfade de voz de 5 ms; conserva v y el estado del strip. Sin el LOOPER, vale para el siguiente arranque. Decisión: se recaptura de la entrada en vivo (no del punto del bucle viejo) porque el historial solo guarda 8 s y el bucle puede llevar más tiempo sonando. No se guarda en el proyecto.
- **Memoria**: dos bancos de bucle de 8 s estéreo (~6 MB a 48 kHz) reservados en `prepare()`; en el hilo de audio solo se copia (hasta ~1,5 MB con BAR a tempos lentos) y no hay reservas.
- **Groovebox**: campo `len` (4.º campo, `Len`). Con el LOOPER activo o pendiente (mantenido o enganchado) el **jog cambia la longitud** (±1 por giro, con tope) tenga el foco que tenga; sin el LOOPER el jog sigue ajustando el campo con foco. LCD: título `BEAT FX P1|P2` + efecto activo; con SHIFT se dibuja la rejilla de la página 2; con el LOOPER activo la línea inferior es compacta (`Q1/16 LT OFF W100% L1/4`). LEDs de pads de la página 2: OFF blanco tenue, LOOPER en familia 8 (activo al máximo, pendiente parpadeando), el resto apagados.
- **JSON `beatfx`**: se añaden `page` (1|2 = la que se muestra; 2 con SHIFT en el MK2), `pads2` (16 entradas como `pads`; los vacíos `{"id":"none","name":"-","fam":0}`), `len` (índice) y `lenLabels`. JNI: `beatFxPad2(pad, down)`, `beatFxSetLen(index)`; `beatFxPad` sigue siendo la página 1. La tablet tiene chips P1/P2 (sigue a SHIFT si el MK2 lo mantiene), la familia 8, chips de longitud y la tira `SPEED` con marcas −2 / 0 / 1× / +2 cuando el activo es el LOOPER.
- **Probador de LEDs** (DIAG): `Groovebox::setLedProbe(value, staircase)` / `clearLedProbe()` y JNI `ledProbe` / `ledProbeOff`; ver `docs/hardware-reference.md`.

## 9. Página 2, pads 3–16: efectos de "pulsar y sonar" (M9)

Cada uno tiene un movimiento automático propio, sincronizado al tempo y a la posición del transporte (con el transporte parado, al reloj interno), y **no necesita el strip**. El strip (`setBeatFxCtl`) es un ajuste opcional: sin tocarlo durante la activación suena el valor por defecto (el "sonido de referencia"); en cuanto se toca, manda el último `x` (suavizado 5 ms), igual que en la página 1. Mismas reglas que §2: crossfade de 5 ms al entrar y salir, arranque cuantizado, latch/mantener (lo gestiona Groovebox), cero reservas en el hilo de audio, salida acotada. Los ids de efecto son `15 + pad` (pad 1..16): LOOPER = 16, los nuevos 17..30; `kBeatFxCount` = 31. `beatFxForPad2(i)` (i = 0..15) devuelve el efecto y `beatFxPad2Used(i)` es `true` para los 16 pads.

| Pad | id (efecto) | id texto | LCD | Fam. | Qué hace (sin tocar el strip) | Strip |
|---|---|---|---|---|---|---|
| 3 | 17 | `pstup` | PSTUT+ | 11 PITCH | Captura 1/16 al inicio y lo repite; cada repetición sube +1 semitono (re-muestreo: se lee la captura a velocidad 2^(n/12)) hasta +12 y se queda. El periodo es la rejilla; con velocidad > 1 la captura se acaba antes y el resto del periodo queda en silencio (efecto de "ráfaga") | rejilla: 1/8, **1/16**, 1/32 |
| 4 | 18 | `pstdn` | PSTUT- | 11 PITCH | Igual bajando −1 semitono por repetición hasta −12 (con velocidad < 1 se oye solo el principio de la captura) | rejilla: 1/8, **1/16**, 1/32 |
| 5 | 19 | `talk` | TALKBOX | 9 MOD | 3 filtros paso banda resonantes en paralelo (SVF, Q 5/6/6, pesos 1/0,8/0,5) con los formantes de las vocales a-e-i-o-u (730/1090/2440, 530/1840/2480, 270/2290/3010, 570/840/2410, 300/870/2240 Hz). Una vocal por 1/8, con deslizamiento de ~30 ms. Normalización de nivel: la ganancia sigue la relación de energías entrada/salida (acotada a 24x, suavizada 20 ms) y la salida pasa por un limitador suave | posición de vocal 0..1 = a-e-i-o-u (si se toca, deja de ser automático) |
| 6 | 20 | `flang` | FLANGER | 9 MOD | Barrido de 1 compás (retardo de 0,2 a 8 ms, senoidal, mínimo en el inicio de cada compás del transporte), feedback 0,7, salida `0,55·(x + retardo)` con limitador suave. El delay arranca lleno con el historial (sin escalón de entrada) | feedback 0..0,85 (por defecto 0,7) |
| 7 | 21 | `phase` | PHASER | 9 MOD | 8 etapas all-pass de primer orden, barrido exponencial de 200 Hz a 4 kHz con periodo de medio compás, feedback fijo 0,5 | profundidad 0..1 (por defecto 0,8; 0 = sin muescas) |
| 8 | 22 | `apan` | AUTOPAN | 9 MOD | Paneo de potencia constante (balance `√2·cos/sin`) con LFO senoidal: izquierda y derecha se alternan cada 1/8 (ciclo completo = 1/4) | rejilla: 1/4, **1/8**, 1/16, 1/32 |
| 9 | 23 | `riser` | RISER | 10 BUILD | Durante 2 compases: HP (SVF, Q 0,9) de 20 Hz a 2 kHz (exponencial), pitch +0 → +7 semitonos (lectura variable del historial; al acercarse al presente vuelve un pulso atrás con crossfade de 10 ms) y ruido blanco de −40 a −12 dB (pasa por el mismo HP). Al terminar se mantiene el final | duración: 1, **2**, 4 compases |
| 10 | 24 | `down` | DOWNLFT | 10 BUILD | Durante 1 compás: pitch 0 → −12 semitonos y LP de 20 kHz a 200 Hz (exponencial); se mantiene el final | duración: 1/2, **1**, 2 compases |
| 11 | 25 | `bspin` | BACKSPN | 2 TIEMPO | Spinback: velocidad de lectura +1 → −3 en la 1.ª mitad y −3 → 0 en la 2.ª (por defecto 1/8 + 1/2 pulso = 1 pulso en total); acaba en silencio. Ganancia `min(1, 10·\|v\|)` para no hacer clic al pasar por 0 | duración total: `960·2^(3,2·(x−0,25))` ticks (≈0,57 a 5,3 pulsos; por defecto 1 pulso) |
| 12 | 26 | `sgate` | STGATE | 3 GATE | Gate de 16 pasos de 1/16 (1 compás) con bordes de 2 ms. Patrón 1 (referencia): `1011 0110 1101 0101` | selecciona 1 de 4 patrones (x < 0,25 / 0,5 / 0,75 / resto): `1011011011010101`, `1001001010010100`, `1110101111101101`, `1100110011101010` |
| 13 | 27 | `oct` | OCT UP | 11 PITCH | Pitch shift +12 sin cambiar el tempo: 2 granos de 40 ms en el historial con ventana smoothstep-de-triángulo (suman 1) y desfase de medio grano; cada grano lee con velocidad 2 desde un retardo que baja de 1923 a 3 muestras | intervalo: x < 1/3 = −12, < 2/3 = +7, resto = **+12** (selección, sin mezcla) |
| 14 | 28 | `ring` | RINGMOD | 9 MOD | Modulación en anillo con portadora senoidal a `2^7` veces la frecuencia de negra (256 Hz a 120 bpm) y vibrato lento de ±2 % con periodo de 2 pulsos. Salida = entrada × portadora (sin seco) | frecuencia: `2^(5 + 4x)` veces la negra (64 Hz a 1 kHz a 120 bpm) |
| 15 | 29 | `frz` | FREEZE | 6 ECHO | Congela el instante: copia 0,4 s del historial hasta el inicio y suena con 4 granos solapados de ~80 ms (ventana smoothstep-de-triángulo, suman 2, ×0,5) con base aleatoria (hasta un 30 % del grano atrás; semilla fija por activación). Sostenido indefinido, sin dependencia de la entrada nueva | tamaño del grano: 25 ms a 250 ms (exponencial; por defecto 80 ms) |
| 16 | 30 | `roll` | BEATRL | 1 REPEAT | Redoble que acelera: repite el último audio antes del inicio y la longitud pasa por pasos 1/4 → 1/8 → 1/16 → 1/32, cada etapa un cuarto de la duración (1 compás por defecto: 1, 2, 4 y 8 repeticiones). Se mantiene 1/32 al terminar. Fundido de 1 ms en cada costura | duración: 1/2, **1**, 2 compases |

### Notas de implementación y decisiones

- **Familias nuevas** (color): 9 MOD (azul `#4F8CFF`; LED `20,60,127`), 10 BUILD (rosa `#FF7FA8`; LED `127,60,100`), 11 PITCH (aguamarina `#2FE0B4`; LED `0,127,100`). PSTUT+/−, OCT UP = 11; TALKBOX, FLANGER, PHASER, AUTOPAN, RINGMOD = 9; RISER, DOWNLFT = 10; BACKSPN = 2 (TIEMPO), STGATE = 3 (GATE), FREEZE = 6 (ECHO), BEATRL = 1 (REPEAT). `beatFxFamily2`, el color de los LEDs de la página 2 (`padColor`) y `BeatFxFamilyColors` (Kotlin) cubren 0..11. Cualquier pantalla que clasifique el `fam` debe aceptar hasta 11.
- **ctlLabel** (`beatFxCtlLabelId`): GRID (PSTUT, AUTOPAN), VOWEL, FEEDBACK (FLANGER), DEPTH (PHASER), DURATION (RISER, DOWNLFT, BACKSPN, BEATRL), PATTERN, INTERVAL, FREQ, GRAIN. Ningún efecto de la página 2 usa el strip como wet.
- **Selecciones por pasos** (rejilla, duración, patrón, intervalo) leen el `x` crudo (sin suavizar) para no pasar por los pasos intermedios; el progreso de RISER/DOWN/ROLL es un acumulador, así que cambiar la duración con el efecto sonando cambia la pendiente, no la posición.
- **Memoria** (todo reservado en `prepare()`): delay del flanger 4 × 2048 frames, instantánea del freeze 4 × 0,4 s, tabla de seno de 1025 puntos. OCT UP, RISER, DOWN y BACKSPN leen del historial de 8 s (sin buffers propios); PSTUT y ROLL también.
- **Límites conocidos**: OCT UP −12 con un seno puro se desvía hasta ~9 % (el salto de retardo de cada grano no es un número entero de ciclos); con +12 y +7 está dentro del ±3 %. BACKSPN con la duración máxima a tempos lentos (< ~60 bpm) puede pedir más de 8 s atrás: se acota al más antiguo disponible.
- **Pruebas** (`core/tests/test_beatfx.cpp`): una por efecto (frecuencias por cruces por cero interpolados o Goertzel, centroide espectral, autocorrelación del flanger, muescas del phaser con tonos cada 50 Hz, patrones del gate, etc.), más las generales ya existentes (finito y acotado con cambios rápidos, sin clics al entrar y salir, troceo idéntico, sin reservas en `process`) que ahora recorren los 30 efectos. El `Dut` de las pruebas calcula el tick como `muestras · tps` (sin acumular) para que los LFO ligados al transporte sean idénticos con cualquier tamaño de bloque.

## 10. M7.2: varios efectos a la vez, páginas con los bancos y cadena (resumen)

`docs/m7.2-beatfx-multi.md` sustituye a las reglas de "un solo efecto" de §2 y §4 cuando MULTI está activo (por defecto): 1 efecto de TIEMPO + 3 PROC en cadena de orden fijo, `beatFxStop(id)` / `beatFxStopAll()`, páginas con BANK A / B, `activeList` / `pendingList` / `multi` / `ctl` / `ctlTouching` en el JSON `beatfx` y proyecto v7. Con MULTI apagado se conserva el comportamiento de §2 (pila de pads y último gana).
