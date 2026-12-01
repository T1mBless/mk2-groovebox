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
| **MODE** (mantener) + pad | Menú de modos: cada pad abre un modo, como en la MPC. 1 MAIN · 2 SAMPLE EDIT · 3 REC IN (samplear) · 4 BROWSE · 5 PROGRAM (pad edit) · 6 SEQ EDIT (rejilla) · 7 STEP SEQ · 8 SONG · 9 MIXER · 10 PAD MUTE · 11 TRACK MUTE · 12 NEXT SEQ · 13 MACHINE · 14 FX · 16 AJUSTES. El LCD muestra el mapa mientras MODE esté pulsado |
| **MIXER** (MODE + 9) | Campos `ch` (sigue al pad seleccionado; el jog recorre 0..127), `vol` (-60..+6 dB), `pan`, `snda`, `sndb` (envíos 0..100 %), `mute` y `solo`. Los pads suenan y seleccionan el canal. El LCD muestra los 16 faders del banco (barra = vol, línea fina = envíos, marca de pan, M/S) y el campo con foco. **SOLO**: mute efectivo = mute del usuario o (hay algún solo y el pad no lo tiene); no se guarda en el proyecto |
| **FX** (MODE + 14) | Campos `unit` (A/B/MST), `type` (OFF, DELAY, REVERB, FILTER, VINYL, COMP), `p1`..`p4`, `mix` y `ret` (en MST, el vol master). Los parámetros escalonados avanzan de paso en paso con el jog; el strip actúa sobre el foco |
| **SHIFT + BROWSE** | En BROWSE: carpeta anterior (como en la MPC del usuario). En cualquier otra página: GUARDAR con confirmación |
| **SHIFT + MAIN** | GUARDAR con confirmación, desde cualquier página (también BROWSE) |
| **BROWSE** | Browser. El jog navega con preescucha automática, pulsar el jog abre la carpeta o carga en el pad seleccionado, y golpear un pad carga el archivo en ese pad |
| **SAMPLE START / SAMPLE END** | Abre la página SAMPLE (editar y trocear) del pad seleccionado con el foco en Start o End. El jog ajusta (el paso depende del zoom) y el strip en FOCO recorre el cursor. En SAMPLE, los pads tocan los slices sin grabarlos; campos chop (EQUAL/TRANS/BPM/MANUAL), count, sens, bars, slice, dest, amode (PADS no destructivo / NEW), apply, crop y undo |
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
| **Botón del touch strip** | Cambia qué controla el strip: afinación del pad, filtro, volumen o "campo con foco" |
| **AUTOMATION R/W** | Más adelante (automatizar el strip) |
| **Bancos A–H** (+ SHIFT) | Ya funcionan |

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
7. Importar desde vídeo (tablet) y modo vídeo-performance (F7).
