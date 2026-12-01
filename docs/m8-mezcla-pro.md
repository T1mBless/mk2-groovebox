# M8 · Mezcla pro (contrato común)

Estado: en desarrollo (2026-12-01). Las partes son:

- **A**: DSP en `core/engine`.
- **B**: `Groovebox`, LCD, proyecto y JNI.
- **C**: tablet.

Si hace falta cambiar algo del contrato, se anota aquí y se avisa al líder.

## 1. Parámetros ampliados

- `kFxParams` pasa de 4 a **32**: `FxParams::p[32]`, normalizados de 0 a 1, más `mix`.
  - Cada tipo declara cuántos usa con `int fxParamCount(FxType)`.
  - Los tipos de M6.1 siguen con 4, salvo COMP, que pasa a 6.
- **Páginas genéricas**: cada página tiene 4 parámetros. `fxPageCount(t) = ceil(count / 4)`.
  - Las UIs genéricas muestran la página activa.
  - La excepción son los GEQ: tienen UI propia (ver §4 y §5).
- **COMP**:
  - Página 1 (sin cambios): THR, RATIO, REL, GAIN.
  - Página 2 (nueva): **ATTACK**, de 0,1 a 100 ms en escala log; por defecto 5 ms, el valor fijo de antes. Y **KNEE**, de 0 a 12 dB; por defecto 0.
- `fxParamName`, `fxParamText` y `fxParamSteps` cubren hasta el índice 31.
- La memoria de los efectos sigue reservándose bajo demanda, como en M6.1.
- La reserva global sigue en 24 efectos, y los GEQ cuentan como 1 cada uno.

## 2. Tipos nuevos (parte A)

| Tipo | id | Parámetros | Notas |
|---|---|---|---|
| GEQ 10 | `geq10` | p0..p9 = bandas 31, 63, 125, 250, 500, 1k, 2k, 4k, 8k y 16k Hz, ±12 dB (0,5 = 0 dB); p10 = OUT, ±12 dB | Picos de Q ≈ 1,4. |
| GEQ 31 | `geq31` | p0..p30 = bandas ISO de 1/3 de octava, de 20 Hz a 20 kHz, ±12 dB; p31 = OUT, ±12 dB | Picos de Q ≈ 4,3. Las bandas por encima de 0,45·fs no se procesan (a 48 kHz, la de 20 kHz se queda fuera). |
| LIMIT | `limit` | p0 GAIN, de 0 a +18 dB de ganancia de entrada; p1 CEIL, de −12 a 0 dBFS; p2 RELEASE, de 10 a 1000 ms en escala log; p3 libre o reservado | Anticipación de 1,5 ms, techo de verdad (ningún pico pasa del CEIL a la tasa interna) y ataque suave sobre la anticipación. Expone `grDb()`, la reducción de ganancia. |

- **GEQ: bandas a 0 dB.** Con la ganancia exactamente en 0 dB, la banda **no se procesa**. Si cambia, entra con una rampa sin clics.
- **GEQ: respuesta.** `fxGeqResponse(type, params, float* freqs, float* outDb, int n)` es una función pura que calcula la respuesta compuesta, para dibujar la curva en la tablet.
- **LIMIT: latencia.** Introduce 1,5 ms de latencia. El efecto la declara con `int latencySamples()`; no hace falta compensarla, se documenta.
- **Medidores.** `Engine::fxGr(int chain, int slot)` devuelve la GR, en dB, de un LIMIT o un COMP (0 en el resto). Lo actualiza el hilo de audio con atómicos.

## 3. CPU y estrés (parte A)

### Estadísticas del Engine
- `cpuPeak()`: el pico de `cpuLoad` con retención de 3 s.
- `overloads()`: contador de callbacks en los que `process()` tardó más que el bloque.

### Protección
Si `cpuLoad` pasa de 0,85 durante más de 300 ms, el límite de voces vivas baja de un escalón (32 → 24 → 16), cortando con fundido las voces más viejas que sobren. Si pasa 2 s por debajo de 0,6, sube de un escalón.
- `voiceCap()` devuelve el límite actual.
- `guardEvents()` cuenta cada bajada.
- Los efectos nunca se tocan.

### Xruns reales
- El backend AAudio expone `xruns()` con `AAudioStream_getXRunCount`.
- WASAPI devuelve 0 si no tiene equivalente.

## 4. Groovebox y MK2 (parte B)

**Estado: implementado (2026-12-01).** Desviaciones y precisiones respecto al texto de abajo (salvo la subsección de BEAT FX de M7.2):

- **Orden del campo `type`** (el de los chips de la tablet): OFF, EQ, GEQ10, GEQ31, COMP, LIMIT, FILTER, DRIVE, CHORUS, DELAY, REVERB, VINYL. Los atajos `kFxPageParams` / `kFxTypesM6` de la parte A ya no se usan en `groovebox` ni en `project_io`; `kFxPageParams` (4) sigue siendo la longitud de una página.
- **Páginas**: el campo `page` (`1/2`) sale con más de una página genérica (COMP) y **nunca en un GEQ** (los GEQ tienen la vista `band` + `out`). `p1`..`p4` llevan los parámetros de la página activa; los que no existen (COMP página 2: p3, p4) salen no editables. SHIFT + `<` `>` cambia de página con tope (sin vuelta) y solo si hay más de una; si no, mueve el foco como siempre. `fxSetPage` se recorta al número de páginas y un cambio de tipo vuelve a la 1. La página no se guarda en el proyecto.
- **MIX = índice 32** en `fxSetParam` (`kFxParams`); el 4 ya es un parámetro (ATK de COMP). Los índices fuera de 0..32 se ignoran. El strip asignable (`kTgFxParam`) guarda el índice real del parámetro (con página) o 32.
- **GEQ**: el foco pasa al campo `band` al elegir banda con un pad o con `geqSelectBand`, **no** al cambiar de tipo (así el jog en `type` puede seguir recorriendo tipos). Pasos del jog: 0,5 dB (jog pulsado 3 dB, redondeo a 0,1 dB); SHIFT + jog en `band` recorre las bandas con tope. `out` (OUT = `p[n]`) tiene su propio campo: jog 0,5 dB, SHIFT + jog 0,1 dB. La banda seleccionada es única (compartida por todos los slots GEQ) y se recorta al número de bandas de cada uno; un GEQ nuevo empieza en la banda 1. Los pads que no corresponden a una banda (GEQ10 pads 11..16, GEQ31 SHIFT + pad 16) no suenan ni hacen nada. Los golpes de la tablet (`hostPadDown`) siguen sonando.
- **LCD**: GEQ = barras (31 × 4 px o 10 × 12 px) sobre la línea de 0 dB, la seleccionada en inverso, una barra extra para OUT, la línea del campo `band` (`1k +3.5dB`) y `MIX` / `RET` en la última línea. GR de LIMIT y de COMP en la página 2 como barra de 24 dB a fondo en la fila 4 de parámetros; en la página 1 de COMP no hay fila libre y el MK2 no la muestra (la tablet sí). El indicador de página es el segmento `P1/2` de la última línea.
- **Estrés**: los 16 pads van **directos al Sampler** (`noteOn`), no por `Engine::padDown`, para que no puedan grabarse nunca (ni siquiera con el transporte grabando) ni pasen por el note repeat o los mutes del motor. Se dispara cada 1/16 al tempo actual; 1..60 s (`stressTest(0)` cancela). Lo avanza el trabajador (se arranca con la llamada) o `pumpUi()`; el informe es la diferencia de `overloads`, `xruns` y `guardEvents` entre el inicio y el final, el máximo de `cpuPeak` y el mínimo de `voiceCap` muestreados en cada tick. Hasta que termina, `stress` solo lleva `running` y `left` (la tablet toma `cpuPeak` como «hay informe»); al terminar añade el resto y lo conserva. El anfitrión presta los xruns con `Groovebox::setXrunSource` (la JNI lo conecta a `AAudioDevice::xruns()`; sin fuente valen 0).
- **CPU HIGH**: `cpuPeak > 0,9` o `voiceCap < 32`, un aviso cada 5 s (reloj de las opciones), evaluado en el tick de control (trabajador y UI).
- **Proyecto v7**: `p` guarda `fxParamCount(tipo)` valores (OFF: ninguno). Al leer se parte de `fxDefaults(tipo)` y el array pisa los primeros (hasta 32; más de 32 o un valor no numérico es error). Así una v6 (4 valores) y una v7 de M7.2 cargan con los valores de fábrica en los índices ≥ 4. Sin cambio de versión.
- **JSON**: `cpu` pasa a objeto y `cpuPercent` queda como entero; `stress` va en el primer nivel; en `sel.slots[i]` se añaden `count`, `page`, `pages`, `gr` y (GEQ) `geq` con `freqs`, `band` (recortada a 0..n−1) y `curve` (64 puntos de 20 Hz a 20 kHz calculados con `fxGeqResponse` a la frecuencia de muestreo real). `p`, `pn`, `pv`, `steps` y `pl` llevan `count` entradas (OFF 0, LIMIT 3, COMP 6, GEQ10 11, GEQ31 32). Los GEQ publican `pages` = `fxPageCount` aunque la tablet no los pagina.


### Página FX con varias páginas de parámetros
- El campo **`page`** (1..N) aparece solo si el tipo tiene más de 4 parámetros.
- **SHIFT + `<` `>`** también cambia de página.
- `p1`..`p4` muestran los de la página activa.

### GEQ en el MK2
- **Banda seleccionada** (`band`):
  - En GEQ 10, los pads 1..10 la eligen.
  - En GEQ 31, los pads 1..16 son las bandas 1..16 y SHIFT + pad las 17..31.
  - En este modo de FX, golpear un pad elige la banda y no suena.
- El **jog** cambia la ganancia de la banda seleccionada y **SHIFT + jog** recorre las bandas. El **strip en AUTO** mueve la ganancia en relativo.
- **LCD**: las barras de todas las bandas (31 × 4 px, o 10 × 12 px), la seleccionada invertida, y la línea de abajo con `1k +3.5dB`.

### LIMIT
El LCD muestra la GR como barra.

### Prueba de estrés
- `stressTest(seconds)`: durante N segundos dispara los 16 pads del banco visible a 1/16 con velocity 100, sin grabar en la secuencia. Puede llegar a 32 voces si los samples son largos.
- Al terminar, guarda el informe: pico de CPU, overloads, xruns, `voiceCap` mínimo y guardEvents.
- **Estado**: `"stress": {"running", "left", "cpuPeak", "overloads", "xruns", "minVoiceCap", "guardEvents"}`.

### Aviso en el LCD
Con `cpuPeak > 0,9` o con el guard activo, `say("CPU HIGH")` como mucho una vez cada 5 s.

### Proyecto v7
**Aviso (M7.2, 2026-12-01)**: la v7 **ya existe**: `kProjectVersion = 7` desde M7.2, que añadió `beatfx.multi` y `beatfx.page`. M8-B debe añadir sus campos (parámetros ampliados de los FX, etc.) a esta misma v7 **sin cambiar de versión** (una v6 sigue cargando con los valores por defecto de lo nuevo). Los tests que comprueban `"version": 7` ya están actualizados.

Los parámetros de un efecto se guardan como un array de longitud `fxParamCount`. Al cargar un v6, se rellenan los valores por defecto.

### JNI
```kotlin
external fun fxSetPage(chain: Int, slot: Int, page: Int)
external fun geqSelectBand(band: Int)
external fun stressTest(seconds: Int)
// fxSetParam(chain, slot, index, value) acepta index 0..31 y 32 = mix
```

### JSON
- En `sel.slots[i]` se añaden `count`, `page`, `pages` y `gr`. `p`, `pn`, `pv`, `steps` y `pl` pasan a tener `count` entradas.
- Si el tipo es GEQ, el slot lleva también `"geq": {"freqs":[…], "band": k, "curve": [64 valores en dB de 20 Hz a 20 kHz, log]}`.
- Bloque nuevo `"cpu": {"load", "peak", "overloads", "xruns", "voiceCap", "guardEvents"}`.

### BEAT FX: páginas con los botones de banco — MOVIDO a docs/m7.2-beatfx-multi.md (M8-B no lo hace; ya implementado en M7.2)
- En `Mode::BeatFx`, los botones de banco **no** cambian el banco de pads. Cambian la **página de efectos**:
  - BANK A = página 1.
  - BANK B = página 2.
  - BANK C y D: páginas 3 y 4, todavía vacías. Muestran `say("PAGE EMPTY")` y su LED parpadea un momento.
  - Con SHIFT, los bancos E–H no hacen nada en este modo.
- **LED**: la página activa en blanco pleno (3) y el resto apagadas (0). Al salir del modo vuelve la lógica normal de los LEDs de banco (blanco o rojo, según el banco).
- **Pads**: siempre disparan efectos de la página activa. **SHIFT + pad** dispara la *otra* página de forma momentánea: en la página 1 dispara la 2, y en la página 2 dispara la 1.
- **Al cambiar de página con efectos mantenidos o enganchados**, siguen sonando hasta soltarlos. Cada pad pulsado recuerda en qué página se pulsó, como ya hace con SHIFT.
- **Estado**: la página activa se guarda en el proyecto (v7). El JSON `beatfx.page` refleja la página **activa**; con SHIFT mantenido, refleja la página que se muestra.
- **JNI**: `external fun beatFxSetPage(page: Int)` (1..4). La tablet la usa en sus chips P1/P2 para que el MK2 y la tablet queden sincronizados.

## 5. Tablet (parte C)

### FxScreen
- **Selector de página** (P1..PN) para los tipos genéricos de más de 4 parámetros, como COMP.
- **GEQ: vista de ecualizador gráfico.**
  - 10 o 31 faders verticales con la frecuencia debajo.
  - La curva `curve` dibujada encima.
  - Doble toque deja una banda a 0, y FLAT las deja todas a 0.
  - El fader OUT.
  - Arrastrar en horizontal sobre las bandas es "pintar" la curva (cada banda que se cruza toma la altura del dedo).
  - Se envía cada ~30 ms.
- **LIMIT**: GAIN, CEIL y RELEASE grandes, y el medidor de GR en vivo (de `gr`).

### DIAG
- **Tarjeta CPU**: load, pico, overloads, xruns, `voiceCap` y guardEvents.
- **Botón PRUEBA DE ESTRÉS** (10 s), con progreso e informe final, y la nota "usa los efectos que tengas puestos; el resultado es el límite real de tu tablet".

### Cabecera
CPU muestra el pico si hay guard activo, p. ej. `CPU 62% (16v)`.

## 6. Precisiones tras la parte C (que B debe cumplir)
- **MIX**: `fxSetParam(chain, slot, 32, v)`. El índice 32 es el `mix` y la tablet ya no usa el 4 para eso.
- **CPU en el JSON**:
  - `"cpu"` pasa a ser un objeto: `{"load":0..1,"peak":0..1,"overloads","xruns","voiceCap","guardEvents"}`.
  - Se mantiene `"cpuPercent"` como entero, por compatibilidad.
  - La tablet acepta las dos formas.
- **Prueba de estrés**: va en `"stress"`, en el primer nivel de statusJson, no dentro de `cpu`. `left` son los segundos que quedan.
- **GEQ**:
  - OUT es `p[n]`, con n = 10 o 31.
  - `geq.band` va de 0 a n−1.
  - `geq.curve` tiene 64 puntos en dB, de 20 Hz a 20 kHz en escala log.
- **GR**: `gr` es la reducción en dB, siempre ≥ 0.

## 7. Notas de implementación de la parte A (desviaciones y precisiones)

### §1 Parámetros
- `FxParams::p[32]` arranca con todos los valores a 0,5 (constructor); `fxDefaults(t)` pone los de cada tipo. COMP de fábrica: `p[4]` = 0,5663 (5 ms) y `p[5]` = 0. Un `FxParams` COMP armado a mano sin `fxDefaults` hereda 0,5 en esas dos posiciones (ATTACK ≈ 3,2 ms y KNEE +6 dB): usad siempre `fxDefaults`.
- Nuevas constantes: `kFxPageParams = 4` (parámetros por página) y `kFxTypesM6 = 9` (los tipos antiguos; los de M8 van detrás: `Geq10 = 9`, `Geq31 = 10`, `Limit = 11`, `kFxTypeCount = 12`).
- **Nombre del parámetro ATTACK**: `fxParamName(Comp, 4)` devuelve `"ATK"` (el LCD limita los nombres a 5 caracteres) y `fxParamName(Comp, 5)`, `"KNEE"`.
- **KNEE se suma a la rodilla de 6 dB de M6**. El contrato dice «0–12 dB, por defecto 0 = comportamiento actual», y el comportamiento actual tiene una rodilla de 6 dB; por eso la anchura total es `6 + KNEE` (de 6 a 18 dB). No existe rodilla dura. Con KNEE = 0 el resultado es idéntico al de antes (prueba con la salida de cada tipo capturada antes del cambio, tolerancia 1e-6).
- ATTACK por defecto (5 ms) usa exactamente la constante de antes (sin pasar por la potencia): el comportamiento actual es exacto.
- `fxParamText` de ATTACK: `5.0ms`, `0.1ms`, `100ms`; KNEE: `0dB`..`12dB`.
- `fxParamCount`: OFF 0, los de M6.1 4, COMP 6, GEQ10 11, GEQ31 32, LIMIT **3** (el cuarto parámetro «libre o reservado» no se declara: LIMIT tiene una sola página).

### §2 Tipos nuevos
- **Frecuencias**: GEQ10 = 31,5, 63, 125, 250, 500, 1k, 2k, 4k, 8k y 16k Hz; GEQ31 = las 31 de ISO (20, 25, 31,5, 40, 50, 63, 80, 100, 125, 160, 200, 250, 315, 400, 500, 630, 800, 1k, 1,25k, 1,6k, 2k, 2,5k, 3,15k, 4k, 5k, 6,3k, 8k, 10k, 12,5k, 16k y 20k). `fxGeqBands(t)` y `fxGeqBandHz(t, b)` las exponen. Q = 1,414 (GEQ10) y 4,318 (GEQ31, 1/3 de octava exacto).
- **Corte de 0,45·fs**: la regla es la fórmula (`hz > 0,45·fs` no se procesa). A 48 kHz **la banda de 20 kHz sí se procesa** (20 000 < 21 600); el ejemplo del contrato («a 48 kHz se queda fuera») no es coherente con la fórmula. A 44,1 kHz sí queda fuera. `fxGeqResponse` aplica la misma regla.
- **Banda a 0 dB**: se considera plana si |dB| < 0,001 (un fader a 0,5 exacto, o muy cerca). Con todas planas y OUT a 0 dB la salida es la entrada **bit a bit**. Una banda que se activa arranca con coeficientes de identidad y sube con una rampa (suavizado de 10 ms); al volver a 0 dB y asentarse se desactiva y vuelve a ser transparente.
- **Salida de los GEQ**: lineal (no pasa por el limitador suave de ±1,5 de los otros efectos, como el EQ); solo una salvaguarda contra NaN/explosión (|x| ≥ 1000).
- `fxGeqResponse(type, params, freqs, outDb, n, sampleRate = 48000)`: `freqs` es `const float*`; el 6.º argumento (frecuencia de muestreo) es opcional. Las bandas y OUT se suman en dB. En un tipo que no es GEQ deja 0 dB.
- **LIMIT**: p0 GAIN = `0..18 dB`, p1 CEIL = `−12..0 dBFS` (por defecto 0,975 = −0,3 dB), p2 RELEASE = `10 · 100^p` ms (por defecto 0,5 = 100 ms). Latencia = `round(1,5 ms · fs)` = 72 muestras a 48 kHz. Con mix < 1 la parte seca **no** lleva ese retardo (peine); úsese a mix 1. El techo lleva un margen de 0,001 dB para absorber el redondeo de coma flotante. Un CEIL que baja con muestras ya en la línea de retardo se aplica además como tope duro de la salida (red de seguridad).
- **grDb**: el COMP devuelve la reducción de la última muestra del bloque; el LIMIT, la mínima ganancia de las últimas ≤ 16 muestras. `Engine::fxGr` se publica una vez por callback para todas las cadenas; una cadena que no se procesa (p. ej. un pad sin sonido) conserva el último valor publicado.

### §3 CPU y estrés
- `cpuPeak()` retiene el máximo de la `cpuLoad` suavizada 3 s; pasado ese tiempo sin superarlo, baja al valor actual.
- `overloads()` cuenta los callbacks con carga **instantánea** (sin suavizar) > 1,0.
- La protección usa la `cpuLoad` suavizada (constante de ~10 callbacks). `voiceCap()` y `guardEvents()` son atómicos; `Engine::prepare` los restablece (32 y 0). La bajada se produce cada 300 ms mientras siga > 0,85 (32 → 24 → 16, el contador solo cuenta bajadas reales); la subida, cada 2 s por debajo de 0,6. `Sampler::setVoiceCap(n)` (hilo de audio) corta con el fundido de 3 ms de siempre; `Sampler::voiceCap()` lo lee.
- **Para pruebas**: `Engine::setCpuLoadOverrideForTest(v)` sustituye la medida instantánea de cada callback por `v` (negativo = medir de verdad).
- **Xruns**: `AudioDevice::xruns()` (virtual, 0 por defecto). AAudio devuelve el contador acumulado de `AAudioStream_getXRunCount` (sobrevive a las reaperturas del stream); es el mismo que ya exponía `underruns()` y que el JSON de audio de `jni_bridge.cpp` ya publicaba como `underruns`. WASAPI devuelve 0 (su `underruns()` propio cuenta otra cosa y se conserva). La parte B/JNI debe llamar a `audio->xruns()` desde el hilo de estado.

### Cambios mecánicos fuera de `core/engine` (para que compile sin cambiar comportamiento)
- `app/groovebox.cpp` y `app/project_io.cpp` usaban `kFxParams` como «4 parámetros + mix en el índice 4»: ahora usan `kFxPageParams` (4) y `kFxTypesM6` (el orden de tipos del campo `type` y de `fxSetType` sigue siendo el de 9). El proyecto v5 sigue guardando 4 valores por efecto y, al leerlo, `p[4..]` toman los de fábrica del tipo. La parte B debe pasar al contrato de §4 (`fxSetParam` hasta 31 y 32 = mix, páginas, proyecto v7).
- `tests/test_groovebox.cpp`: un bucle que ponía los 4 primeros parámetros usa `kFxPageParams`.

