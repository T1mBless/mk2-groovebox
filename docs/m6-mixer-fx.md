# M6 · Mixer y FX (contrato común)

Estado: en desarrollo (2026-12-01). Este documento es el contrato entre las tres partes:
**A** (DSP en `core/engine`), **B** (`Groovebox`, LCD del MK2, proyecto y JNI) y **C** (pantallas de la tablet).
Si una parte necesita cambiar algo de aquí, lo avisa al líder antes de cambiarlo.

## 1. Señal

```
voz ──► vol del pad (gainDb) ──► pan ──┬──► DRY  ───────────────────────────────┐
                                       ├──► × sendA ──► BUS A ──► FX A ──► ret A ┤
                                       └──► × sendB ──► BUS B ──► FX B ──► ret B ┤
                                                                                 ▼
                                                     suma ──► FX MASTER (insert) ──► vol master ──► soft-clip ──► salida
```

- Los envíos son **post-fader y post-pan** (0..1 lineal; 0 = nada). Un pad silenciado (mute/solo) no envía nada.
- **FX A y FX B** se usan como envío: la salida del bus es 100 % efecto, y `mix` controla el nivel húmedo. Por defecto, A = REVERB y B = DELAY, los dos con mix 1 y retorno 0 dB.
- **FX MASTER** es un insert: `mix` hace el dry/wet. Por defecto está en OFF.
- El **metrónomo** no pasa por los FX. Se suma después del FX MASTER y antes del vol master y el soft-clip, igual que ahora.
- La preescucha del browser no pasa por los FX.
- El vol master es el `vol` de MAIN que ya existe, y el soft-clip también ya existe.

## 2. Unidades de FX (`core/include/mk2/engine/fx.hpp`, parte A)

```cpp
enum class FxType : uint8_t { Off, Delay, Reverb, Filter, Vinyl, Comp };   // ids: off delay reverb filter vinyl comp
constexpr int kFxUnits = 3;        // 0 = A, 1 = B, 2 = MASTER
constexpr int kFxParams = 4;
struct FxParams {
    FxType type = FxType::Off;
    float p[kFxParams] = {0.5f, 0.5f, 0.5f, 0.5f};   // normalizados 0..1
    float mix = 1.0f;                                  // 0..1
};
FxParams fxDefaults(FxType t);                   // valores de arranque de cada tipo
const char* fxTypeId(FxType t);                  // "delay"...
bool fxTypeFromId(const std::string&, FxType&);
const char* fxTypeName(FxType t);                // "DELAY"... (LCD y tablet)
const char* fxParamName(FxType t, int i);        // "TIME", "FDBK"... (máx. 5 caracteres)
std::string fxParamText(FxType t, int i, float v, double bpm);   // "1/8D", "45%", "2.4s", "LP"...
int fxParamSteps(FxType t, int i);               // 0 = continuo; N = parámetro escalonado de N valores (jog de 1 en 1)
```

Los cuatro parámetros de cada tipo:

| Tipo | p0 | p1 | p2 | p3 | Notas |
|---|---|---|---|---|---|
| DELAY | TIME: 1/32, 1/16T, 1/16, 1/8T, 1/8, 1/8D, 1/4, 1/4D, 1/2 y 1 BAR (10 pasos, sincronizado al tempo) | FDBK: 0–95 % | TONE: paso bajo de 500 Hz a 20 kHz en el lazo | PING: 0 = mono, 1 = ping-pong completo | El búfer tiene un máximo de 3 s; si el tiempo no cabe, se divide entre 2 hasta que quepa. |
| REVERB | SIZE: decay de 0,3 a 10 s | DAMP: atenuación de agudos | PRE: predelay de 0 a 200 ms | WIDTH: de mono a ancho | FDN propia de 8 líneas (Hadamard) con modulación suave. No se copia código ajeno. |
| FILTER | CUT: 20 Hz–20 kHz log | RES: Q de 0,5 a 6 (acotada a 6, no 12, para evitar ring) | TYPE: LP, BP o HP (3 pasos) | LFO: OFF, 4 BAR, 2 BAR, 1 BAR, 1/2, 1/4, 1/8 y 1/16 (8 pasos), profundidad fija de ±1,5 oct, en fase con el transporte | SVF TPT, reutiliza `svf.hpp`. |
| VINYL | CRACK: densidad y nivel del crackle | NOISE: siseo y rumble de superficie | WOW: profundidad de wow (~0,5 Hz) y flutter (~6 Hz) | AGE: EQ lo-fi (de 30 Hz–18 kHz a 250 Hz–4,5 kHz), más saturación y compresión suave | El ruido usa un xorshift sin reservas de memoria; el wow, una línea de 30 ms con lectura interpolada. |
| COMP | THR: de 0 a −40 dB | RATIO: 1:1 a 20:1 (log) | REL: de 30 ms a 1 s (el ataque es fijo, 5 ms) | GAIN: make-up de 0 a +24 dB | Estéreo enlazado, por picos con suavizado. |

- Todo cambio de parámetro se **suaviza** (5 a 20 ms) para que no haya zipper.
- Un **cambio de tipo** hace fade out de ~8 ms, reinicia el estado del nuevo efecto y luego fade in. No reserva memoria en el hilo de audio: todos los búferes se crean en `prepare()`.
- Modo envío / insert: en A y B (envío) la salida de la unidad es `efecto * mix` (sin parte seca) y con tipo OFF no hay retorno; en MASTER (insert) es `entrada*(1-mix) + efecto*mix` y con OFF es un paso directo. La salida del efecto (antes del mix) está limitada suavemente a ±1,5.
- VINYL con todo a 0 es casi transparente: solo deja el EQ lo-fi en su posición abierta (paso alto de 30 Hz y paso bajo de 18 kHz, Q 0,71). Como generador, un VINYL en un bus A/B nunca se duerme por silencio.
- El TIME del delay sigue el tempo en vivo. Al cambiar el tiempo, la lectura se desliza en ~50 ms; no hay salto.

## 3. API del Engine y del Sampler (parte A)

- `PadParams` gana `float sendA = 0.0f, sendB = 0.0f;` (0..1).
- `Engine::setFx(int unit, const FxParams&)` y `FxParams Engine::fx(int unit) const` (la copia del lado de control). `Engine::setBusReturnDb(int bus, float db)` (bus 0/1, de −60 a +6; −60 = silencio) y `float Engine::busReturnDb(int bus) const`. Son seguros desde cualquier hilo de control, por la cola de comandos.
- Medidores, legibles desde cualquier hilo: `float Engine::slotMeter(int slot) const`, el pico post-fader del pad. Lo mantiene el hilo de audio con caída de ~20 dB/s: un `std::atomic<float>` por slot, actualizado una vez por callback. Y `float Engine::fxMeter(int unit, int ch) const`, la salida de A, B y MASTER (ch 0/1).
- Implementación (parte A): los buses viven en el `Engine`; `Sampler::renderBuses` los rellena y `Sampler::finishMix` aplica vol master + soft-clip al final. Cada trozo de `process()` entre eventos pasa por los FX; todo el estado de los FX avanza por muestra, así que la salida no depende del troceo. `Engine::prepare` restablece los defaults de FX (A = REVERB, B = DELAY, MASTER = OFF, retornos 0 dB), así que B debe volver a aplicar `setFx`/`setBusReturnDb` tras `prepare`.
- Un pad silenciado deja de enviar a A/B al instante (rampa de 5 ms); sus voces ya sonando siguen en dry igual que hoy (el mute no corta one-shots).
- **Coste**: en el hilo de audio, cero reservas, sin locks ni excepciones. Un FX en OFF no cuesta nada, y un bus sin ningún envío activo con su cola apagada (salida < −90 dB durante 2 s) tampoco procesa.
- El **export WAV** usa su propio Engine offline. B copia en él `setFx` y `setBusReturnDb` igual que ya copia los PadParams y la máquina, para que el WAV suene igual que en vivo.

## 4. Groovebox (parte B) — IMPLEMENTADO

Desviaciones: (1) el LCD usa ASCII, el título es `FX A: DELAY` (sin el punto medio). (2) Envíos: paso normal 5 %, fino 1 %, grueso 25 %. (3) `ch` mueve también el banco visible. (4) Cargar un proyecto borra los solos. (5) `prepareAudio` reinicia el estado (FX por defecto) y lo vuelve a aplicar al Engine. (6) `kProjectVersion` = 4 (`fx` y `sendA`/`sendB`).

- **Modo nuevo `Mode::Fx`** (id `"fx"`, título `"FX"`), que se añade **al final** del enum (después de Machine). Se abre con **MODE + pad 14**.
- **MIXER (MODE + pad 9)**:
  - Campos: `ch` (canal = slot; sigue al pad seleccionado), `vol`, `pan`, `snda`, `sndb`, `mute` y `solo`.
  - Los pads suenan y seleccionan el canal, como en la MPC.
  - LCD 160×80: 16 faders mini del banco visible (barra = vol, con una marca de pan), el canal seleccionado en vídeo inverso y M/S indicados, más una línea con el campo con foco.
- **SOLO**: `ctl.solo[128]`. El mute efectivo de un pad es `muted || (hay solo && !solo)` y se envía con `engine.setSlotMute`. El solo no se guarda en el proyecto (el mute sí, como ahora).
- **FX (MODE + pad 14)**:
  - Campos: `unit` (A/B/MST), `type`, `p1`…`p4` (etiquetas con `fxParamName` y valores con `fxParamText`), `mix` y `ret` (en MST, `ret` es el vol master).
  - LCD: título `FX A · DELAY`, 4 barras con nombre y valor, más mix y ret.
  - El jog en un parámetro escalonado va de paso en paso, y el strip controla el campo con foco.
- **Proyecto v4**: guarda `sendA` y `sendB` de cada pad, las 3 unidades de FX y los 2 retornos. Al cargar un v3, se usan los valores por defecto.
- `docs/mk2-workflow.md`: añadir MODE + 14 = FX, la página MIXER y el SOLO.

### JNI (parte B escribe `jni_bridge.cpp` y `NativeBridge.kt`; C usa esto)

```kotlin
external fun mixSetVol(slot: Int, db: Float)          // −60..+6
external fun mixSetPan(slot: Int, pan: Float)         // −1..1
external fun mixSetSend(slot: Int, bus: Int, amount: Float)  // bus 0 = A, 1 = B; 0..1
external fun mixSetSolo(slot: Int, on: Boolean)
// toggleSlotMute(slot) ya existe
external fun fxSetType(unit: Int, type: String)       // unit 0 A, 1 B, 2 MST; "off"|"delay"|"reverb"|"filter"|"vinyl"|"comp"
external fun fxSetParam(unit: Int, index: Int, value: Float) // index 0..3 = p, 4 = mix; value 0..1
external fun fxSetReturn(unit: Int, db: Float)        // unit 0/1 = retorno del bus; 2 = vol master
external fun mixerMeters(bank: Int): FloatArray       // 22 valores lineales: 16 pads del banco, A L/R, B L/R, MST L/R
external fun fxSelectUnit(unit: Int)                  // unidad con foco en la página FX (sincroniza MK2 y tablet)
```

Añadidos tras la parte C:
- `"fxUnit": 0|1|2` en el bloque `mixer`: la unidad que muestra la página FX. La cambian el campo `unit` del MK2 y `fxSelectUnit`.
- `"pl"` en cada unidad: las etiquetas de todos los pasos de cada parámetro escalonado (un array por parámetro; vacío si es continuo). Ejemplo para DELAY: `"pl": [["1/32","1/16T",…,"1 BAR"],[],[],[]]`.

Bloque `"mixer"` de statusJson (siempre presente):

```json
"mixer": {
  "anySolo": false,
  "ch": [ {"vol": -4.0, "pan": 0.0, "sa": 0.0, "sb": 0.25, "solo": false}, ... 16 del banco visible ],
  "fx": [
    {"unit": "A", "type": "reverb", "name": "REVERB", "p": [0.5,0.4,0.1,0.8], "pn": ["SIZE","DAMP","PRE","WIDTH"],
     "pv": ["2.1s","40%","20ms","80%"], "steps": [0,0,0,0], "mix": 1.0, "ret": 0.0},
    {"unit": "B", ...},
    {"unit": "M", ..., "ret": -4.0}
  ]
}
```

## 5. Tablet (parte C)

- Ruta: `mixer` → `MixerScreen`, `fx` → `FxScreen` (las dos en estilo C, en el LCD grande). Añadir `ModeEntry(14, "fx", "FX")` al mapa de modos y un botón FX en la barra de modos si cabe; si no, se llega desde MODOS.
- **MixerScreen**:
  - Pestañas de banco A–H, como en SEQ EDIT (con `setBank`).
  - 16 tiras de canal con nombre, medidor más fader vertical (arrastre; doble toque = 0 dB), pan (arrastre horizontal; doble toque = C), SND A y SND B (mini barras arrastrables), y botones M y S.
  - A la derecha, tres tiras de retorno: FX A, FX B y MASTER, con el nombre del tipo (al tocarlo se va a FX con esa unidad), un fader de retorno o de master y un medidor estéreo.
- **FxScreen**:
  - Pestañas A, B y MASTER, más los chips de tipo OFF, DELAY, REVERB, FILTER, VINYL y COMP.
  - 4 sliders o mandos grandes con el nombre (`pn`) y el valor (`pv`) que da el núcleo, más MIX y RETURN (o MASTER VOL). Los parámetros escalonados se ven como selector de pasos.
- Los medidores se piden con `mixerMeters(bank)` cada ~50 ms **solo** mientras se ve MIXER (o FX para sus 3 medidores), fuera del hilo de UI, y se dibujan en un Canvas que no recompone la pantalla.
- Mk2Backend (interfaz, real y falso), UiStatus (parseo de `mixer`) y FakeData (datos de preview) son de C.
