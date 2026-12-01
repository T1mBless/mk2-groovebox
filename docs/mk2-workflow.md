# Flujo de trabajo MK2-first

Objetivo: que el MPC Studio MK2 maneje la groovebox casi sin tocar la tablet, como una MPC One o Live. La tablet queda como **la pantalla grande y el panel de edición profunda** que le faltan al controlador.

Estado: **aprobado por el usuario** (2026-11-30). **M1 validado en hardware** (2026-11-30). **M1.1 validado en hardware** (2026-11-30): undo/redo de 16 niveles (SHIFT+UNDO = REDO, SHIFT+ERASE = borrar secuencia), filtro por pad, 16 LEVELS con tipos VEL/TUNE/FILTER/DECAY y strip con modos FILTER y PITCH.

## 1. Principio: modos, campos, cursor y jog (como en una MPC)

- Cada **modo** (MAIN, SAMPLE EDIT, BROWSE, PROGRAM, SEQ, MIXER, REC IN…) es una **página con campos**: Tempo, Start, End, Tune, Grid, etc.
- Hay siempre un **campo con foco**, que aparece en vídeo inverso en el LCD del MK2 y en la tablet.
  - **`<` `>`** (NUDGE): mueven el foco entre campos.
  - **Jog**: cambia el valor del campo con foco.
  - **SHIFT + jog**: ajuste fino (o grueso, según el campo).
  - **`+` / `−`**: suben o bajan un paso.
  - **Pulsar el jog**: entrar o confirmar (el "DO IT" / ENTER).
  - **Touch strip**: controla el campo con foco de forma continua, como un Q-Link.
- **La página vive en el núcleo C++ (`Groovebox`)** y no en la UI. Por eso el MK2 y la tablet siempre están sincronizados: el LCD del MK2 la dibuja en compacto (estilo C, 160×80) y la tablet la amplía. Tocar un campo en la tablet le da el foco, igual que con `<` `>`.

## 2. Mapa de botones del MK2

| Botón | Función |
|---|---|
| **MAIN** | Ir a MAIN (tocar y secuencia) |
| **MODE** (mantener) + pad | Menú de modos: cada pad abre un modo, como en la MPC. 1 MAIN · 2 SAMPLE EDIT · 3 REC IN (samplear) · 4 BROWSE · 5 PROGRAM (pad edit) · 6 SEQ EDIT (rejilla) · 7 STEP SEQ · 8 SONG · 9 MIXER · 10 PAD MUTE · 11 TRACK MUTE · 12 NEXT SEQ · 13 MACHINE · 14 FX · **15 BEAT FX** · 16 AJUSTES. El LCD muestra el mapa mientras MODE esté pulsado |
| **MIXER** (MODE + 9) | Campos `ch` (sigue al pad seleccionado; el jog recorre 0..127), `vol` (-60..+6 dB), `pan` (el foco al entrar es `pan`: el strip AUTO ya mueve el vol), `snda`, `sndb`, `sndc`, `sndd` (los 4 envíos a los AUX A..D, 0..100 %), `eqlo`, `eqmid`, `eqfrq`, `eqhi` (EQ de 3 bandas del canal: ±15 dB en pasos de 0,5 dB, SHIFT + jog = 0,1 dB; `eqfrq` es la frecuencia del MID, 200 Hz a 8 kHz en escala logarítmica), `mute`, `solo`, `spring` (OFF/ON, SPRING del strip FX) y `throw` (A..D, AUX del THROW; por defecto B). Los pads suenan y seleccionan el canal. El LCD muestra los 16 faders del banco (barra = vol, 4 líneas finas = envíos A..D, marca de pan, M/S) y el campo con foco; con el foco en una banda del EQ, esa línea muestra las cuatro (`L`, `M`, frecuencia y `H`) con la que tiene el foco en inverso. **SOLO**: mute efectivo = mute del usuario o (hay algún solo y el pad no lo tiene); no se guarda en el proyecto |
| **FX** (MODE + 14) | Campos `loc` (destino: PAD, PGM, AUX o MST), `idx` (el pad, que sigue al seleccionado; el banco A–H; o el AUX A–D; se oculta con MST), `slot` (1..N: 2 en pad y programa, 3 en AUX, 4 en MASTER), `type` (OFF, EQ, GEQ10, GEQ31, COMP, LIMIT, FILTER, DRIVE, CHORUS, DELAY, REVERB, VINYL: el orden de los chips de la tablet), `page` (solo con más de 4 parámetros, p. ej. COMP: `1/2`), `p1`..`p4` (los de la página activa; los GEQ los sustituyen por `band` y `out`, ver «Mezcla pro»), `mix` y `ret` (AUX: retorno; PGM: vol del programa; MST: vol master; PAD: vol del pad). Con `loc` = PAD, golpear un pad lo elige como destino. **SHIFT + jog en `slot`** intercambia el slot con su vecino en ese sentido (el efecto y sus ajustes viajan juntos, con un fundido de 4 ms) y el foco lo sigue. Los parámetros escalonados avanzan de paso en paso con el jog; el strip actúa sobre el foco. El LCD dibuja el título (`AUX A 2/3 REVERB`, `PAD A01 1/2 EQ`), la cadena como 2 a 4 cajitas (la activa en inverso, `-` si está vacía), los 4 parámetros con su barra, `MIX` y `RET`/`VOL`, y el contador de efectos ocupados (`7/24`) en la esquina. **FX FULL 24/24**: como mucho hay 24 efectos ocupados en todo el sistema; el 25.º no se instala y el LCD avisa (apagar uno libera sitio). Elegir un tipo carga sus valores de arranque y conserva el `mix` si el slot ya tenía un efecto |
| **BEAT FX** (MODE + 15) | Los 16 pads son efectos rítmicos sobre toda la mezcla (1 OFF · 2..6 RPT 1/4, 1/8, 1/16, 1/32, 16T · 7 REVERSE · 8 TAPE STOP · 9 HALF · 10 SCRATCH · 11 GATE 8 · 12 GATE 16 · 13 CHOP · 14 DJ FILTER · 15 ECHO OUT · 16 LO-FI). Campos `quant` (OFF, 1/16, 1/8, 1/4, BAR: el efecto empieza en el siguiente límite de esa rejilla), `latch` (OFF = suena mientras se mantiene el pad, con varios manda el último y al soltarlo vuelve al anterior; ON = golpear engancha, otro pad cambia, el mismo o el pad 1 suelta) y `wet`. El strip va siempre al control del efecto (y al wet en los efectos cuyo strip es el wet). El LCD muestra la rejilla 4×4 (activo en inverso, pendiente parpadeando) y los LEDs de los pads usan un color por familia. Al salir del modo, lo enganchado sigue sonando y lo mantenido se para. No se graba |
| **SHIFT + MODE + pad 1** | **Proyecto nuevo en blanco** (`NEW`): vacía pads, secuencias, song, mixer y BEAT FX, pone un nombre libre `PROJ_00N`, vacía el undo y autoguarda. Con cambios sin guardar pide `NEW: DISCARD CHANGES?` (jog = OK; girar o cualquier tecla cancela). El kit de prueba solo se carga en el primer arranque (sin proyectos ni autoguardado). Tablet: botón NUEVO (F5 de BROWSE y menú de pulsación larga del LCD) |
| **SHIFT + BROWSE** | En BROWSE: carpeta anterior (como en la MPC del usuario). En cualquier otra página: GUARDAR con confirmación |
| **SHIFT + MAIN** | GUARDAR con confirmación, desde cualquier página (también BROWSE) |
| **BROWSE** | Browser. El jog navega con preescucha automática, pulsar el jog abre la carpeta o carga en el pad seleccionado, y golpear un pad carga el archivo en ese pad |
| **SAMPLE START / SAMPLE END** | Abre la página SAMPLE (editar y trocear) del pad seleccionado con el foco en Start o End. El jog ajusta (el paso depende del zoom) y el strip en FOCO recorre el cursor. En SAMPLE, los pads tocan los slices sin grabarlos; campos chop (EQUAL/TRANS/BPM/MANUAL/LIVE), count, sens, bars, slice, dest, amode (PADS no destructivo / NEW), apply, crop y undo. **LIVE CHOP** (chop = LIVE; la tablet tiene el mismo selector con un PLAY/STOP grande): **PLAY** lanza la region start-end por el canal de preescucha (no el transporte; PLAY otra vez o **STOP** la paran) y, mientras suena, **cada pad (1..16 del banco)** pone un marcador en el cabezal y se queda con esa region, que dura hasta el siguiente marcador en el tiempo (o end); los pads van en cualquier orden y volver a golpear un pad MUEVE su marcador. Con el campo `snap` (ON por defecto, solo visible en LIVE) cada golpe se ajusta al ataque mas fuerte de [-40 ms, +5 ms] si lo hay claro (y se retrasa al cruce por cero anterior) o, si no, al cruce por cero mas cercano (+-3 ms). Parado, el pad audiciona su region (sin marcador: NO SLICE). **UNDO** quita el ultimo marcador colocado (si fue un reemplazo, devuelve el marcador a su sitio anterior); sin marcadores pendientes el campo `undo` deshace el apply / crop. **apply** manda cada marcador a SU pad del banco de destino (pad P -> pad P del banco de `dest`; PADS y NEW, con el undo de siempre). LEDs: pads con marcador con el color del sample (la region que suena, mas brillante), libres muy tenues. LCD: marcadores con el numero de pad, linea del cabezal, `SN ON/OFF` y `M<n>` (marcadores). En la tablet, tocar la onda mientras suena marca el cabezal en el siguiente pad libre |
| **SAMPLE SELECT** | Elegir qué sample del proyecto suena en el pad seleccionado |
| **PROGRAM SELECT / TRACK SELECT** | Elegir programa (kit) o pista con el jog |
| **ZOOM** | Zoom de la onda en SAMPLE EDIT y vista por compás en SEQ |
| **TUNE** (mantener) + jog | Afinar el pad seleccionado. Con el strip, en continuo |
| **COPY** (mantener) + pad A + pad B | Copiar el pad A (sample y parámetros) al B. En SEQ, copiar un compás |
| **BANK A/E..D/H** (+SHIFT = E..H) | Cambia de banco. SEQ EDIT de la tablet tiene pestañas de banco A–H (16 filas por banco, como Koala) y una vista USADOS. En STEP, cambiar de banco lleva el pad en edición al mismo pad del banco nuevo |
| **ERASE** (mantener) + pad | Borrar ese pad de la secuencia mientras suena. En parado, borra todos sus eventos |
| **PAD MUTE** | Modo mute: los pads se silencian o activan y el LED lo refleja |
| **16 LEVELS** | El último pad se reparte en los 16 pads. SHIFT+16 LEVELS recorre los tipos VEL / TUNE / FILTER / DECAY. En TUNE, los pads siguen una **escala** (15: cromática, mayor, menores, modos, pentatónicas, blues, hirajoshi, tonos enteros) con **root** y **octava** (campos `scale`, `root` y `oct` de MAIN); la tónica se ilumina en blanco |
| **FULL LEVEL** | Velocity 127 (ya funciona) |
| **NOTE REPEAT** (+ strip = rejilla) | Ya funciona |
| **QUANTIZE** | Página TC: rejilla, swing e intensidad. **TC ON/OFF** lo activa o desactiva |
| **TAP TEMPO** | Ya funciona; SHIFT+TAP cambia el click |
| **LOCATE · << · >>** | Ir al inicio, retroceder o avanzar un compás |
| **REC · OVERDUB · STOP · PLAY · PLAY START** | Ya funcionan. En REC IN, REC arma la grabación de audio |
| **UNDO** | Ya funciona; SHIFT+UNDO borra la secuencia |
| **Botón del touch strip** | Recorre `AUTO → TUNE → VOL → FILTER → PITCH → FX → THROW → AUTO`. **AUTO** (por defecto) es contextual: en MIXER el strip mueve el `vol` del canal seleccionado en **relativo** (sin salto al tocar; el strip entero = 36 dB; los LEDs muestran el nivel) mientras el jog mueve el campo con foco (`pan`); en FX, el `mix` del slot activo (relativo; con un GEQ de destino, la ganancia de la banda seleccionada); en BEAT FX, el control del efecto; en SAMPLE, el cursor; en el resto, como TUNE. **FX**: strip asignable ("learn"): en MIXER o FX, con el foco en un campo numérico (vol/pan/envío/EQ de pad, p1..p4, mix o ret de una cadena), **SHIFT + tocar el strip** lo asigna (el LCD dice `STRIP: AUX B TIME` y el strip pasa a FX); desde ese momento controla ese destino en cualquier página, y los LEDs muestran su valor. Sin destino: `STRIP: SHIFT+TOUCH = ASIGNAR`. Con `spring` ON, al soltar el destino vuelve en ~150 ms al valor de antes. **THROW**: mientras se toca, el envío del pad seleccionado al AUX `throw` sube a la posición del strip y al soltar vuelve en ~100 ms; con SHIFT mantenido afecta a los 16 pads del banco (en THROW, SHIFT + tocar no asigna). En BEAT FX el strip siempre va al efecto |
| **AUTOMATION R/W** | Más adelante (automatizar el strip) |
| **Bancos A–H** (+ SHIFT) | Ya funcionan. El LED de cada botón de banco solo se enciende en el banco actual: blanco pleno en A–D (valor 3) y rojo pleno en E–H (valor 4), fijos y sin parpadeo (valores confirmados en hardware: 0 apagado, 1 blanco tenue, 2 rojo tenue, 3 blanco pleno, 4 rojo pleno; constantes `kBankLedLow` / `kBankLedHigh` en `groovebox.cpp`) |

### Mezcla pro (M8)

- **FX con páginas**: un tipo con más de 4 parámetros reparte los de la página activa en `p1`..`p4`. COMP tiene 2 páginas: la 1 es THR, RATIO, **ATK** (0,1 a 100 ms, por defecto 5 ms) y REL, así ataque y release quedan juntos; la 2, GAIN y **KNEE** (se suma a la rodilla de 6 dB de siempre, de 0 a 12 dB). El campo `page` solo existe si hay más de una página; el jog lo cambia y **SHIFT + `<` `>`** también (con tope en la primera y la última, `PAGE 2/2`). Cambiar de tipo vuelve a la página 1. La tablet usa `fxSetPage` y comparte la página con el MK2. El orden mostrado sale de `fxParamAt(tipo, posición)` (identidad salvo en COMP); lo guardado en el proyecto y `fxSetParam` siguen con el orden de siempre (0 THR, 1 RATIO, 2 REL, 3 GAIN, 4 ATK, 5 KNEE), y `statusJson` añade `map` (posición -> índice) a cada slot. `fxSetParam` acepta los índices 0..31; el **mix** es el **32** (antes el 4).
- **GEQ en el MK2** (GEQ10 de 10 bandas, GEQ31 de 31, ±12 dB; el destino es el slot activo de la página FX): el campo `band` muestra `1k +3.5dB` (frecuencia y ganancia de la banda seleccionada) y `out` es la ganancia de salida. **Mientras el destino sea un GEQ, los pads eligen la banda y no suenan ni graban**: en GEQ10 los pads 1..10; en GEQ31 los pads 1..16 son las bandas 1..16 y **SHIFT + pad** las 17..31 (las bandas que no existen no hacen nada). El foco pasa a `band`. Con el foco en `band`: el **jog** cambia la ganancia (pasos de 0,5 dB; con el jog pulsado, de 3 dB; tope ±12 dB; llegar a 0 deja la banda exactamente plana y sin procesar) y **SHIFT + jog** recorre las bandas. El **strip AUTO** mueve la ganancia de la banda seleccionada en relativo (sin salto al tocar; el strip entero = 24 dB). Para volver a cambiar de tipo, `<` lleva el foco a `type`. La banda seleccionada se comparte con la tablet (`geqSelectBand`). Un GEQ nuevo empieza en la banda 1.
- **LCD de un GEQ**: las barras de todas las bandas (31 × 4 px o 10 × 12 px) sobre una línea de 0 dB, la seleccionada en inverso, una barra más a la derecha para OUT, la línea `1k +3.5dB` debajo y `MIX` / `RET` en la última línea.
- **LIMIT**: GAIN (0 a +18 dB), CEIL (−12 a 0 dBFS) y REL (10 ms a 1 s). Una sola página; el LCD pinta la reducción de ganancia (**GR**) como una barra (24 dB a fondo de escala) con su valor `-3.2dB` en la fila libre. En COMP la barra de GR aparece en la página 2 (en la 1 no queda fila libre; la tablet la muestra siempre). Introduce 1,5 ms de latencia.
- **Prueba de estrés** (DIAG en la tablet, botón PRUEBA DE ESTRÉS, `stressTest(10)`): durante N segundos dispara los 16 pads del banco visible a 1/16 con velocity 100 **sin grabar** (van directos al sampler, no al motor de la secuencia) con los efectos que haya puestos, así que puede llegar a 32 voces con samples largos. Al terminar, el informe: pico de CPU, overloads, xruns (los de la prueba), `voiceCap` mínimo y bajadas del guard. Lo avanza el trabajador o `pumpUi()`; `stressTest(0)` la cancela.
- **CPU HIGH**: si el pico de CPU pasa de 0,9 o el guard de voces ha bajado el límite (16 o 24 voces), el LCD dice `CPU HIGH` como mucho una vez cada 5 s.
- **Proyecto**: v7 guarda los parámetros completos de cada efecto (`p` con `fxParamCount` valores: 6 en COMP, 11 en GEQ10, 32 en GEQ31, 3 en LIMIT). Una v6 o una v7 de M7.2 (con 4) carga con los valores de fábrica del tipo en los índices ≥ 4. La página elegida y la banda del GEQ no se guardan.

### LEDs de los botones

El LED de un botón es un CC en el canal 1 con el número de nota del botón: 0 apagado, 1 tenue, 2 pleno (los de banco son bicolor: 1 blanco tenue, 2 rojo tenue, 3 blanco pleno, 4 o más rojo pleno). Esquema como en una consola MPC:

- **Tenue (1)** = el botón hace algo en el contexto actual; **pleno (2)** = está pulsado (se sigue con una tabla por botón en el manejador) o su función / modo está activo (MAIN, BROWSE, PROGRAM, PAD MUTE, MODE, 16 LEVELS, FULL LEVEL, TUNE, COPY, QUANTIZE, NOTE REPEAT, SHIFT, ERASE).
- **PLAY**: tenue parado, pleno sonando. **STOP** y **PLAY START**: tenues, plenos al mantenerlos. **RECORD** y **OVERDUB** mantienen su lógica (parpadeo en cuenta previa / armado de REC IN, pleno grabando) pero en reposo van tenues; RECORD armado va a pleno.
- **TAP TEMPO**: tenue y destello pleno de ~80 ms en cada tiempo mientras el transporte corre (posición del secuenciador). **ZOOM / SAMPLE START / SAMPLE END**: tenues; plenos cuando el foco de la página SAMPLE está en su campo. **UNDO**: apagado sin nada que deshacer, tenue si hay, pleno al pulsarlo.
- **Sin función** (TRACK SELECT, SAMPLE SELECT, AUTOMATION R/W, TC ON/OFF): apagados. Los **bancos** conservan su lógica (solo el actual, blanco o rojo pleno).
- **Reposo (salvapantallas)**: todo apagado salvo el botón del banco actual (tenue, blanco); al despertar vuelve el esquema normal.
- **LEDs de reposo** (DIAG en la tablet, `ledIdleDim`, `Groovebox::setIdleLedsDim`): TENUE (por defecto) o APAGADO; con APAGADO el nivel tenue pasa a 0 (comportamiento antiguo: solo se ilumina lo activo; UNDO disponible sigue en 1). Se guarda en SharedPreferences y se manda al motor al arrancar.
- **Probador de LEDs** (DIAG): destino BANCOS (los 4 botones de banco, con ESCALERA) o cualquier otro botón de la lista (`ledProbe(valor, escalera, nota)`; el resto sigue con su lógica), para probar los niveles 0..8 en ZOOM, PLAY, etc.

### Arranque, reposo y créditos (M7.1)

- **Arranque**: al conectar el MK2 el LCD dibuja el logo TIMBLESS pixel a pixel en ~1,5 s (centrado, con "MK2 GROOVEBOX" debajo a partir del 70 %) y después pasa a la página actual. Cualquier entrada durante la animación la salta (y se procesa con normalidad).
- **Reposo**: tras **5 min** sin entrada (ningún pad, botón, jog ni strip del MK2, ni toque en la tablet) el LCD muestra el logo rebotando: 1 px por frame a la tasa normal de refresco del LCD (cada 100 ms; se envía el frame completo, como en el resto de páginas, porque el LCD no tiene redibujado parcial en el núcleo), alterna normal / invertido en cada rebote y parpadea al tocar una esquina. Los **LEDs de los pads quedan tenues** (6 % de su brillo, no apagados, para ver que sigue vivo) y se restauran al despertar. El audio, el transporte y los LEDs de botones no se tocan.
- **Despertar**: la **primera entrada solo despierta**: ese pad o botón no suena ni hace nada (su "soltar" pasa sin efecto); la siguiente ya actúa. Los toques en la tablet también reinician la cuenta (la app llama a `userActivity()` como mucho 1 vez por segundo) y quitan el salvapantallas del LCD.
- **Estado para la tablet**: `statusJson` publica `inputSeq` (contador de entradas del MK2; si cambia, la tablet reinicia su reposo y cierra su salvapantallas), `idleMs` (ms sin actividad de MK2 ni tablet) y `saverActive`.
- **Créditos**: **AJUSTES** (MODE + 16) tiene el campo `about` ("Acerca"); **pulsar el jog** abre la pantalla de créditos (logo, "@timbless98", "github T1mBless"). Cualquier botón o pad vuelve (esa pulsación no hace nada más).
- **Tablet**: ventana **ACERCA DE** (desde DIAG y desde el menú de pulsación larga del LCD) y salvapantallas estilo DVD a los 5 min (logo rebotando a ~120 dp/s, cambia entre las paletas verde / ámbar / azul en cada rebote, destello en las esquinas); cualquier toque lo cierra y se consume.

## 3. Qué aporta la tablet (lo que el MK2 no puede)

- **Ver en grande** la misma página: onda completa, rejilla de varios compases, lista larga del browser, mezclador.
- **Edición táctil**: arrastrar Start/End y los trozos, pintar pasos en la rejilla, mover faders.
- **Escribir texto**: nombres de proyectos, kits y samples, y buscar en el browser.
- **Cosas sin equivalente en el MK2**: importar desde vídeo, ajustes, diagnóstico, exportar o compartir.
- Siempre **sigue al modo del MK2**. Y al revés: si cambias de modo en la tablet, el MK2 cambia de página.

## 4. Orden de implementación propuesto

1. **M1 · Motor de páginas y navegación**: `Groovebox` con modos, campos y foco; MODE+pad, MAIN, `<` `>`, jog, `+`/`−` y strip sobre el foco; LCD del MK2 en estilo C (página MAIN y menú de modos); la tablet sigue el modo. Además PAD MUTE, TUNE, COPY pad, ERASE en parado y 16 LEVELS.
2. **M2 · Browser desde el MK2**: carpetas con el jog, preescucha, carga en pad, guardar y cargar kits. En la tablet, la lista grande.
3. **M3 · SAMPLE EDIT desde el MK2**: Start/End/Tune/ADSR/modo en campos, zoom y trocear en N partes o por transitorios asignando a pads. En la tablet, la onda grande y el arrastre.
4. **M4 · REC IN (samplear)**: entrada, umbral y duración en compases, desde el MK2.
5. **M5 · Proyecto y secuencias**: varias secuencias, NEXT SEQ en vivo, guardar y cargar proyecto y exportar WAV.
6. **M6 · Mixer y FX**: volumen, paneo y envíos por pad, y 2 buses de FX (filtro, delay) más el master.
   **M6.1 · Mixer tipo MPC**: EQ de 3 bandas por canal, 4 AUX con 4 envíos por pad e inserts en pad, programa, AUX y master (reserva de 24 efectos); proyecto v5.
7. Importar desde vídeo (tablet) y modo vídeo-performance (F7).
