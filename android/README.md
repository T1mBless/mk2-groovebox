# MK2 Groovebox (Android)

App Android que ejecuta en la tablet el mismo núcleo C++ que mk2play en Windows
(`mk2::app::Groovebox`, en `../core`) con el Akai MPC Studio MK2 conectado por USB a la tablet.
Audio con AAudio, MIDI con AMidi (el dispositivo lo abre Kotlin con `MidiManager`), motor dentro de un
foreground service para que siga sonando al cambiar de app.

## Requisitos

- Android SDK en `%LOCALAPPDATA%\Android\Sdk` con plataforma `android-37.0`, NDK `30.0.16248370` y CMake `4.1.2`.
- JDK 17 o superior. Probado con el JBR de Android Studio (OpenJDK 25):
  `set JAVA_HOME=C:\Program Files\Android\Android Studio\jbr`
- `android\local.properties` con `sdk.dir=C\:/Users/<tú>/AppData/Local/Android/Sdk` (barras normales; el archivo no va a git).
- Tablet con Android 10 (API 29) o superior, arm64-v8a. La primera compilación descarga Gradle, AGP, Kotlin y AndroidX.

## Versiones elegidas

| Componente | Versión | Motivo |
|---|---|---|
| Gradle | 9.9.3 (wrapper) | Última estable; se ejecuta con Java 25 |
| Android Gradle Plugin | 9.5.3 | Última estable; soporta hasta API 37; Kotlin integrado (no hay plugin `kotlin-android`) |
| Kotlin | 2.4.21 | Última estable; la fija el plugin del compilador de Compose |
| Compose BOM | 2026.09.00 (Compose 1.12.1) | La 2026.11.01 (Compose 1.13) exige compileSdk 37.1, que no está instalado |
| compileSdk | 37 (android-37.0) | `core-ktx 1.19.1` y Compose 1.12 lo exigen |
| targetSdk / minSdk | 35 / 29 | La tablet es API 35; AMidi requiere 29 |
| ABI | arm64-v8a | Solo la tablet |
| STL | `c++_static` | Un único `libmk2jni.so`, sin `libc++_shared.so` |

Las versiones están en `gradle/libs.versions.toml`.

## Compilar, instalar y depurar

```
cd android
gradlew.bat assembleDebug
```

APK: `app\build\outputs\apk\debug\app-debug.apk`.

Depuración inalámbrica (Opciones de desarrollador > Depuración inalámbrica):

```
adb pair <ip>:<puerto_de_emparejamiento>
adb connect 192.168.10.32:39255
adb -s 192.168.10.32:39255 install -r app\build\outputs\apk\debug\app-debug.apk
adb -s 192.168.10.32:39255 shell pm grant dev.mk2.groovebox android.permission.POST_NOTIFICATIONS
adb -s 192.168.10.32:39255 shell am start -n dev.mk2.groovebox/.MainActivity
adb -s 192.168.10.32:39255 logcat -d -s MK2 AndroidRuntime:E
```

Con el MK2 en la tablet la depuración por Wi-Fi sigue funcionando (el USB queda para el MK2).

## Kit de samples

La app muestra la ruta del kit y carga los `.wav` de esa carpeta en el banco A (hasta 16, orden alfabético;
el kit sintetizado pasa al banco B). Se cargan al arrancar y con "Recargar kit":

```
adb push mi_carpeta\. /sdcard/Android/data/dev.mk2.groovebox/files/kit/
```

(o `adb push carpeta /sdcard/Android/data/dev.mk2.groovebox/files/kit/`, según la versión de adb, comprueba que los
WAV queden directamente dentro de `kit/`).

## Biblioteca de samples, browser y proyectos

La página BROWSE explora samples y proyectos con el núcleo (`core/README.md`, "Contrato browse/proyectos para JNI"); Kotlin solo
aporta la biblioteca de archivos (`library/LibraryBridge.kt`, llamada por JNI desde `jni_library.cpp`).

**Carpetas (raíces del browser, por orden):**

1. **Samples (app)**: `getExternalFilesDir("samples")`, es decir `/sdcard/Android/data/dev.mk2.groovebox/files/samples/`. Se crea al
   arrancar. Copia WAV (o mp3, flac...) ahí por adb o con el gestor de archivos (en Android 11+ el gestor de archivos del sistema
   no siempre muestra `Android/data`; usa adb o una carpeta SAF):
   ```
   adb push mis_samples\. /sdcard/Android/data/dev.mk2.groovebox/files/samples/
   ```
2. **Carpetas autorizadas (SAF)**: `LibraryManager.requestAddFolder()` abre el selector del sistema (`ACTION_OPEN_DOCUMENT_TREE`); el permiso
   de lectura es persistente (`takePersistableUriPermission`, la lista se guarda en SharedPreferences `mk2_library`) y sobrevive a
   reinicios. `removeFolder(id)` lo libera. Sirve cualquier carpeta: Descargas, tarjeta SD, USB, otros proveedores. Al añadir o
   quitar una carpeta se llama a `NativeBridge.libraryRefresh()` y el browser vuelve a la primera raíz.
3. **PROYECTOS** (la añade el núcleo, siempre la última).

**Formatos:** el browser lista carpetas y archivos `wav, wave, aif, aiff, mp3, m4a, aac, ogg, oga, opus, flac` y videos `mp4, m4v, mov, 3gp, mkv, webm` (se carga su primera pista de audio; por el browser, máx. 5 min con corte sin error). Los WAV (`.wav`/`.wave`)
los lee el núcleo directamente (16/24/32 bits, float, mono/estéreo/multicanal, 8 a 192 kHz). El resto se decodifica con
`MediaExtractor` + `MediaCodec` (primera pista de audio) a un WAV en memoria de 16 bits (o float si el decodificador lo da).

**Importar video (`VideoImporter`):** los botones VIDEO · GALERÍA (selector de fotos, solo videos) y VIDEO · ARCHIVOS
(`OpenDocument video/*`) de BROWSE y SAMPLE extraen el audio del video elegido en un hilo propio con
`AudioDecoder.decodeToWavFile` (escribe el WAV a disco con buffer, sin llenar el heap; máx. 10 min, corta sin error) en
`Samples (app)/video/<nombre ASCII>.wav` y llaman a `NativeBridge.loadFileToSlot(id, nombre, pad, true)`: el núcleo lo carga en
el pad seleccionado (límite 10 min por esta vía) y pasa a SAMPLE. El estado ("EXTRAYENDO AUDIO...", "LISTO: ...", errores) sale en `Mk2Ui.videoStatus`.

**Compartir a la app (`ShareInbox`):** `ACTION_SEND` de `audio/*` y `video/*` (una pieza; no se registra `text/plain`, los enlaces no se
descargan). `MainActivity` lo recoge en `onCreate` (solo sin estado guardado y sin venir de recientes) y en `onNewIntent`, y sustituye el
intent para no atenderlo dos veces. El intent no es de fiar: solo `content://` de otra app; el hilo importador comprueba tipo y tamaño
(máx. 2 GB; WAV 200 MB, se copia tal cual con la cabecera RIFF/WAVE verificada; el resto se decodifica, máx. 10 min). El archivo va a
`Samples (app)/compartido/`, espera a que el motor haya restaurado la sesión y llama a `loadFileTracked` (nunca pisa un pad). VIDEO y Compartir esperan el resultado de su propia carga (`loadResult`, máx.
90 s) antes de decir LISTO; un audio sin nombre útil se llama `AUDIO_<fecha>`. El
progreso se ve en un aviso arriba de la pantalla. No se añaden permisos.
Máximo 5 minutos (`MAS DE 5 MIN`). `.aif/.aiff` aparecen en la lista pero Android no los decodifica en la mayoría de equipos:
dará `FORMATO NO SOPORTADO`; conviértelos a WAV. Un archivo que cambia de frecuencia o canales a mitad de la decodificación también
se rechaza. La lectura de archivos completos tiene un tope de 400 MB.

**Proyectos:** `/sdcard/Android/data/dev.mk2.groovebox/files/projects/<nombre>/project.json` + `samples/*.wav` (float32). Se guardan y cargan
desde el browser (`saveProject`, `loadProject`, `listProjects`). Se borran al desinstalar la app; para conservarlos cópialos con adb.

**Autosave:** el núcleo guarda cada 60 s (si hay cambios y el transporte está parado) en `projects/_autosave` (se ve como
`SESION ANTERIOR`). Además se guarda al pasar la app a segundo plano (`MainActivity.onStop` -> `GrooveboxService.flushAutosaveAsync`, en un hilo
de fondo), al pulsar "Detener" y al apagar el motor (`NativeBridge.shutdown` lo hace antes de parar el audio). Al arrancar, tras cargar el
kit de prueba, `restoreAutosave()` lo restaura y sustituye al kit.

**Limitaciones:**
- SAF no da el padre de un documento de forma fiable: "subir" sigue la ruta recorrida en esta sesión (si se desconoce, vuelve a la raíz de esa carpeta).
- Las listas de carpetas SAF muy grandes tardan lo que tarde el proveedor (una sola consulta por carpeta); el LCD muestra `busy`.
- Archivos mayores de 400 MB se rechazan; la decodificación de mp3/m4a/ogg/flac de 5 minutos puede tardar unos segundos.
- Nombres con emoji o acentos viajan intactos entre Kotlin y C++ (UTF-16 <-> UTF-8 en `jni_text.hpp`).
- Los tests de JVM (`app/src/test/.../LibraryPureTest.kt`, cabecera WAV e ids) necesitan `testImplementation("junit:junit:4.13.2")` en `app/build.gradle.kts`
  (no incluido: requiere descargar la dependencia).

**Hilos JNI:** la biblioteca la llama el hilo trabajador del `Groovebox` (nativo). `JNI_OnLoad` guarda el `JavaVM`, fija con `NewGlobalRef`
la clase `LibraryBridge` y cachea los `jmethodID`; cada llamada adjunta el hilo si hace falta (`AttachCurrentThread`; la clave `pthread` hace
`DetachCurrentThread` al terminar el hilo), usa un `PushLocalFrame` por llamada y limpia las excepciones Java. Nunca se llama desde el hilo de audio.

## Puertos MIDI del MK2

Android registra el MK2 como "Akai Professional MPC Studio" con **3 puertos de entrada y 3 de salida sin nombre**
(en Windows hay "Public" y "MIDI Port"). Elección de puertos, por orden:

1. Un puerto cuyo nombre contenga "Public" (por si otra versión de Android los nombra).
2. La elección guardada (selectores 0/1/2 de la tarjeta MK2; se guarda en SharedPreferences y reconecta).
3. Por defecto **0/0** (confirmado en hardware con este MK2: pads, sonido, LEDs, LCD y grabación funcionan).

La autodetección por actividad (la app escucha los 3 puertos de salida y el que reciba una nota del canal 10, 0x99, se
guarda como salida; la entrada usa el mismo índice salvo que la hayas fijado) solo corre con el botón "Detectar puerto
tocando un pad" o si el attach con 0/0 falla. Sin actividad en 10 s se usa la elección guardada o 0/0. En logcat (tag `MK2`)
quedan el `MidiDeviceInfo` completo y cada puerto (tipo, número, nombre).

## Reconexión en caliente

En la Lenovo TB330FU (ZUI, Android 15) ni los callbacks de `MidiManager` ni los broadcasts USB son fiables. El mecanismo
principal es un **watchdog por sondeo cada 1 s** (`MidiController`): mira `UsbManager.getDeviceList()` (VID 0x09E8, PID 74;
el `deviceName` /dev/bus/usb/... cambia en cada enchufe), cierra el `MidiDevice` si el USB desaparece o cambia, y reconecta
cuando el MK2 vuelve a estar listado en `MidiManager`. También reconecta si el núcleo nativo informa error de envío o
recepción (como mucho cada 2 s) y abandona un `openDevice` que no responde en 3 s. Callbacks y broadcasts solo aceleran el
siguiente tick. Líneas de logcat esperables (`adb logcat -s MK2`):

- Desenchufar: `USB: N dispositivos; MK2 (vid 0x09E8): ausente`, `MIDI: desconectando (USB ausente (sondeo))`
  (a veces antes `onDeviceRemoved` o `USB: broadcast ...DETACHED`).
- Enchufar: `USB: ... MK2 ...: /dev/bus/usb/001/NNN`, `MIDI: MidiManager lista 1: id=...` (o `... no lista el MK2: reintentando`
  mientras el servidor no está listo), `MIDI: openDevice ...`, `MIDI: openDevice correcto`,
  `MIDI: conectado, puertos MK2->app=0 app->MK2=0 (...)`.

## Checklist de pruebas con el MK2 en la tablet

Ya confirmado en hardware (puertos 0/0): pads con sonido, LEDs, LCD, grabación y funcionamiento en segundo plano.

- [x] Detección y puertos 0/0 por defecto.
- [x] Pads, sonido, LEDs, LCD y grabación.
- [x] Segundo plano: cambiar de app; el sonido y el MK2 siguen; la notificación "MK2 Groovebox activa" tiene "Detener".
- [ ] Hot-plug: desenchufar el MK2 (la tarjeta pasa a "MK2 no conectado" sin cortar el audio) y volver a enchufar (reconecta
      solo en 1-3 s, sin pulsar nada; los pads, LEDs y LCD vuelven). Repetirlo 3 veces y revisar que `dumpsys midi` no acumule
      "Device Connections" de la app.
- [ ] Botón "Detectar puerto tocando un pad": la tarjeta pide un pad y, al tocarlo, guarda el puerto.
- [ ] Controles: PLAY/STOP/REC, TAP, jog (volumen y SHIFT+jog = BPM), strip, note repeat, undo.
- [ ] Latencia percibida: tocar un pad y comparar; revisar "Latencia" y "Underruns" en la tarjeta de audio.
- [ ] Detener: la acción de la notificación apaga audio y MIDI (el MK2 queda con pads y LCD apagados) y cierra el servicio.
- [ ] Auriculares: conectar y desconectar con la app sonando; el audio se reabre (si no, "Audio parado" en la tarjeta).
- [ ] Pantalla: se mantiene encendida con la app delante.

## Notas técnicas y riesgos

- `src/main/cpp/jni_bridge.cpp`: estado global C++ con mutex; ningún JNI desde el hilo de audio. Orden de arranque y apagado
  como `core/demo/mk2play.cpp` (reintento de frecuencia incluido).
- Troceo de SysEx (LCD) en `core/transport/amidi` (1015 bytes por paquete): no se había probado con el MK2 real en la tablet.
- Reconexión en caliente: ver arriba; la versión por sondeo está pendiente de la prueba física.

## REC IN: entrada de audio, permiso y primer plano (parte no visual)

- **Manifest**: `RECORD_AUDIO`, `FOREGROUND_SERVICE_MICROPHONE` y el servicio con `foregroundServiceType="mediaPlayback|microphone"`.
- **`audio/AudioInputManager`** (object): lista las entradas con `AudioManager.getDevices(GET_DEVICES_INPUTS)` con el **id real** de
  `AudioDeviceInfo`, nombre legible y tipo (`builtin_mic`, `usb_device`, `usb_headset`, `wired_headset`, `bluetooth`), siempre con
  "Predeterminado" (id 0) delante, y la envía con `NativeBridge.setInputDevices` (elementos `idnametype`). Un
  `AudioDeviceCallback` reenvía la lista al enchufar o quitar. `hasPermission()` / `requestPermission()` (la Activity registra el
  `RequestPermission` con `setLauncher`, como el de carpetas) y, tras cada cambio (también `onStart`), `NativeBridge.recPermission(granted)`.
  Sin permiso, armar INPUT da `SIN PERMISO DE MICROFONO` y RESAMPLE sigue funcionando.
- **Primer plano con micrófono**: Android 14 exige el tipo `microphone` para usarlo. `GrooveboxService` consulta cada 200 ms
  `NativeBridge.recInputActive()` (toma INPUT armada o grabando) y llama a `startForeground` con `mediaPlayback|microphone`; al
  terminar lo vuelve a dejar en `mediaPlayback`. Si el sistema no lo permite (p. ej. desde segundo plano) llama a
  `NativeBridge.recFail(msg)` y la toma se cancela con un mensaje claro (`MICROFONO: ABRE LA APP PARA GRABAR`). `recInputActive` y
  `recFail` son extras fuera del contrato de la pantalla.
- **JNI**: crea un `AAudioInput` y se lo pasa a `Groovebox::setAudioInput`; el `deviceId` real sale del campo `dev` elegido. La
  entrada solo se abre con la página REC IN abierta (INPUT) o con una toma en curso.
- **statusJson.recIn**: `state, src, devices[{id,name,type}], dev (= id del dispositivo), gain, ch ("mono"|"st"), mode, thresh, len
  ("free"|"0.5"|"1"|"2"|"4"|"8"|"16"), cin, mon, monvol (dB), dest, trim, norm, peakL, peakR, seconds, maxSeconds, permission,
  error, lastSlot` (+ `note`, `undoAvailable`).

## Interfaz (Jetpack Compose, "estilo C")

Chasis de consola digital de los 90 más LCD monocromo de sampler clásico; diseño a 1280x800 dp horizontal
(`sensorLandscape`, modo inmersivo con gesto desde el borde, pantalla siempre encendida; se ignora la escala de fuente).

- `ui/theme/`: colores (`Colors.kt`), fuentes (`Type.kt`), paletas del LCD (`LcdPalette.kt`: verde, ámbar, azul) y fondo (`Chassis.kt`).
- `ui/components/`: `Led`, `HardKey` (actúa al pulsar, se hunde 2 dp, háptico, táctil >= 44 dp), `ModeBar`, `Lcd` (+ texto,
  título, fila de teclas F, `LcdWaveform`, `LcdProgress`), `FKeyRow`, `PadButton`.
- `ui/screens/`: `RecInScreen` (modo recin), `PadsScreen` (modo main), `PageScreen` (página genérica: program y el resto de modos), `PadMuteScreen`, `PlaceholderScreen` (envoltorio de `PageScreen` sin campos para nativo antiguo), `TransportRow`.
- `ui/components/` también: `ModeMap` (mapa de modos 4x4), `FieldGestures` (gestos de campo), `PaletteMenu`.
- `ui/state/`: `Mk2Ui` (estado y bucle de lectura), `UiStatus` (parseo defensivo de `statusJson`), `Mk2Backend` (real y falso para previews).
- `ui/DiagScreen.kt`: la antigua pantalla de estado (MK2, audio, kit, "Iniciar motor"), con la tecla DIAG de la cabecera.
- Previews `@Preview` a 1280x800 en `PadsScreen.kt`, `PlaceholderScreen.kt` y `Mk2App.kt`, con datos falsos.

Decisiones:
- **Lectura de estado**: cada ~33 ms (solo con la actividad visible, `repeatOnLifecycle(STARTED)`); la lectura y el parseo van en
  `Dispatchers.Default` y los estados de Compose se escriben en el hilo principal. El estado está repartido (`core`, `audio`,
  `loopPos`, `names`, `flash`...) y `loopPos` y el destello se leen al dibujar, de modo que LCD y pads se recomponen por separado.
- **Velocity**: FULL LEVEL = 127. Modo por defecto PRESIÓN (menú del LCD: PRESIÓN / POSICIÓN / FIJA 100, VENTANA 0/5/10/15 ms
  y LOG TOQUES ON/OFF; todo en SharedPreferences). Al tocar el pad se ilumina al instante, pero `padDown` se dispara tras una
  ventana de pico (10 ms por defecto) con la presión máxima vista. Dedo: calibración adaptativa con los últimos 32 picos
  (pLo = percentil 5, mín. 0,03; pHi = percentil 95, mín. pLo+0,08; por defecto 0,07 y 0,30 con menos de 8 toques), curva x^0,7
  hacia 25..127; si la presión es casi constante cae a POSICIÓN (queda en el log). Lápiz: presión x 127. Los primeros 20 toques
  (o todos con LOG TOQUES) se registran en logcat, tag MK2: pressureDown, pressurePeak, msAlPico, pLo, pHi y vel.
- **Teclas rápidas** (entre las teclas F y el transporte): QUANTIZE, SWING (50/54/58/62/66), LENGTH (1/2/4/8, solo en parado),
  CLICK (off/rec/on), UNDO (toque = undo con la profundidad en la tecla, pulsación larga ~400 ms = redo) y ERASE (mantener).
- **Pads**: cada pad gestiona sus punteros (varios a la vez); `padDown/padUp` se llaman directo desde el hilo principal para la
  mínima latencia. El resto de órdenes salen por un único hilo en orden.
- **Destello**: si sube `triggerCounts(bank)`, el pad se ilumina 120 ms (secuencia o MK2).
- **LCD**: arrastrar sobre Tempo cambia los BPM (±1 por 12 dp; con dos dedos ±0,1). Mantener pulsado el LCD abre el menú de paleta
  (se guarda en SharedPreferences `mk2_ui`, clave `lcd_theme`).
- **Sincronía de modo (M1-T)**: el MK2 manda. La pantalla visible es `page.mode` del estado (`statusJson.page`); si el
  nativo es antiguo y no trae `page`, vale el modo local de la ModeBar. Tocar la ModeBar llama a `setMode` (PADS=main,
  SAMPLE=sample, SEQ=seq, BROWSE=browse, MIXER=mixer, REC IN=recin, PGM=program). La tecla MODOS de la cabecera abre el mapa
  de 14 modos (4x4, como MODE+pad en el MK2); se marca cuando el modo no tiene tecla en la barra (padmute, trackmute,
  nextseq, step, song, settings). Con `page.modeMenu` (MODE pulsado en el MK2) el mapa sale solo como superposición.
  La cabecera muestra "STRIP: TUNE/VOL/FOCO/FILTER/PITCH" (`stripMode`). El pad seleccionado sigue a `selectedSlot` y la paleta a
  `lcdPalette` (cuando cambia); elegir paleta en el menú del LCD llama a `setLcdPalette`.
- **Edición de campos por toque**: en `PageScreen` y en el LCD de PADS, tocar un campo lo enfoca (`focusField`), arrastrar en
  vertical lo ajusta (`adjustField`, 1 paso por 14 dp, arriba = más; con dos dedos, fino) y el doble toque llama a
  `fieldDefault`. El campo con foco va en vídeo inverso. Teclas F de página: ◄ CAMPO, CAMPO ►, −, +, DEFAULT, ENTER.
  En PADS se mapean los ids `tempo`, `loop`, `tc`, `swing`, `click`, `vol` y `pad`; sin página, Tempo conserva el arrastre antiguo de BPM.
- **PROGRAM**: onda del pad seleccionado con marcadores Start/End (campos `start` y `end`; la duración sale de un campo
  `length`/`dur`/`duration`; sin él, sin marcadores) y mini rejilla de 16 pads (`selectSlot`, sin sonido).
- **PAD MUTE**: rejilla 4x4; tocar llama a `toggleSlotMute`. En PADS los pads silenciados (`padMutes`) se atenúan y con
  `levels16` cada pad muestra su velocity (n x 8, tope 127; estimación de la UI).
- 16 LV (F4): toque = `toggleLevels16`, pulsación larga = menú de 16 LEVELS en el LCD (`Levels16Menu`): tipo VEL/TUNE/FILTER/DECAY (`setLevels16Type`), 15 escalas (`setScale`), tónica C..B (`setRoot`) y octava −2..+2 (`setOct`); se aplica al tocar y el toque fuera lo cierra. Cada pad muestra el valor de su nivel; en TUNE, las etiquetas de nota que calcula el núcleo (`statusJson.levels16Labels`: "D3", "E3"...). Con 16L TUNE activo (o el foco en `scale`/`root`/`oct`) la fila del LCD pasa a `16L: TUNE DORI D +1` y esos campos se editan por toque/arrastre como el resto de MAIN (ids `scale`, `root`, `oct`; `statusJson` añade `scale` (id), `root`, `oct`, `levels16Labels`). Mantener el LCD abre el menú con BORRAR SECUENCIA (dos toques). En PROGRAM, si los campos no caben, el LCD muestra una ventana de filas que sigue al foco (^/v) y la onda dibuja una curva orientativa del filtro si `ftype` no es OFF.
- **BROWSE, dos vistas**: LISTA (por defecto) y COLUMNAS, con la tecla "VISTA: LISTA/COLUM" a la derecha de las pestañas de raíz (se guarda en SharedPreferences `mk2_ui`, clave `browse_columns`; no quita ninguna tecla F). COLUMNAS = padre | actual | información: la actual es la misma lista virtualizada (ventana, selección, recentrado); la derecha muestra nombre completo (hasta 4 líneas, recortado con "…"), tipo (CARPETA/ARCHIVO/PROYECTO), tamaño y posición. La columna padre sale de `BrowseCache` (lo que la propia UI vio al bajar, por raíz y ruta; solo listas sin filtro; se vacía al cambiar las carpetas SAF). Sin caché (navegado desde el MK2) muestra solo el nombre de la carpeta padre resaltado (tocar = subir); en la raíz muestra las raíces (tocar = `browseSetRoot`). Tocar una entrada de la columna padre hace `browseUp` y luego `browseOpen` (carpeta) o `browseSelect` (archivo) con su índice cacheado; tocar la entrada marcada no hace nada. Búsqueda, preescucha, carga a pad y PROYECTOS funcionan igual en las dos vistas.
- **MACHINE** (pad 13 del mapa de modos, id `machine`): `PageScreen` genérica con `page.fields` del núcleo (mach, rate, bits, interp, aa, outlp, drive, res, dither). Si `statusJson.machine` (`preset` = id de texto, `name`; parseo defensivo) no es CLEAN (`preset == "clean"` o `name == "CLEAN"`), la cabecera muestra "MACH: " + `name` (p. ej. "MACH: 12/26" o "MACH: CUSTOM") junto a "STRIP: …".
- **SAMPLE EDIT** (modo `sample`, `ui/screens/SampleEditScreen.kt`, diálogos en `ui/components/SampleDialogs.kt`): lee `statusJson.sampleEdit`
  (`SampleEditInfo`; con `frames:0` muestra "Carga un sample en el pad" y un acceso a BROWSE). LCD ancho con la onda grande, regla de
  tiempo y minionda con el rectángulo de la vista (tocar/arrastrar la centra). Los picos se piden con `slotPeaksRange` para la vista
  actual (buckets = ancho en px, debounce de 90 ms, caché LRU de 32 tramos en `Mk2Ui`; mientras llegan se reescala el tramo anterior).
  La vista (zoom/desplazamiento) es solo de la tablet y sigue al cursor si el MK2 lo saca de ella. Gestos: pellizco o dos dedos =
  zoom/desplazar; arrastrar asas S/E (Start/End: `sampleSetStart/End` cada ~120 ms y al soltar) y slices (`sliceMove` al soltar;
  área táctil de 48 dp); tocar dentro de un slice = `sampleSelectSlice` + `sampleAudition(i)`; doble toque = `sliceAdd`; pulsación larga
  en un marcador = `sliceRemove`; un dedo en vacío = `sampleSetCursor`. Barra de troceo EQUAL/TRANS/BPM/MANUAL con count (−/+, 4/8/16/32),
  sensibilidad (TRANS) y compases (BPM); cada cambio llama a `sampleChop` y `busy` muestra "ANALIZANDO…". Teclas F: ◄ SLICE, SLICE ►,
  ESCUCHAR/PARAR (`sampleAudition(-1)`/`-2`), APLICAR → PADS (diálogo: bancos A–H + 16 pads, modo PADS/NUEVOS, confirmación),
  RECORTAR (confirmación; DESHACER si `cropUndo`) y LIMPIAR SLICES. La minirejilla 4x4 hace sonar los slices 1..16 (`sampleAudition(k-1)`).
- **REC IN** (modo `recin`, `ui/screens/RecInScreen.kt`): lee `statusJson.recIn` (`RecInInfo`; los medidores `peakL/peakR` y `seconds`
  van aparte en `RecMeter` y en estados de `Mk2Ui` leídos solo al dibujar, para no recomponer cada 33 ms) y los campos de la página
  (`src, dev, gain, ch, mode, thresh, len, cin, mon, monvol, dest, trim, norm, rec, undo`). LCD grande: estado (IDLE, ARMED
  parpadeando, "● REC mm:ss.d", PROCESANDO, "HECHO > B04"), destino, medidores L/R en dB (caída suave `REC_DECAY` en `poll`, línea del
  umbral con modo THRESH) y la onda creciendo (`recPeaks(600)` cada ~100 ms grabando y una vez en HECHO; banda de ERROR). Bajo el LCD:
  chips de fuente (cada dispositivo con su tipo MIC/USB + RESAMPLE; elegir mueve `src` y `dev` con `focusField`+`adjustField` por
  delta), aviso de permiso con PERMITIR (`AudioInputManager.requestPermission`; RESAMPLE no lo necesita) y teclas grandes REC
  (`recArm`, LED parpadeante armado / fijo grabando), PARAR Y GUARDAR (`recStop`), CANCELAR (`recCancel`), EDITAR / TROCEAR
  (`selectSlot(lastSlot)` + `setMode("sample")`) y DESHACER (`pressEnter` sobre `undo`). Panel derecho: perillas GAIN y MONITOR
  (arrastre vertical = `adjustField`, doble toque = defecto), MODE NOW/THRESH/SYNC, umbral −/+, duración FREE/½/1/2/4/8/16, MONO/ST,
  cuenta previa, monitor (con micrófono interno avisa de realimentación y sugiere auriculares), TRIM, NORM y minirejilla de destino
  con bancos A–H (`dest` por delta). Suposiciones: `gain` en dB (-24..+24), `thresh` en dB, `monvol` en dB (-40..+6) y `dest`/`lastSlot` slots
  absolutos; `recPeaks` devuelve solo lo grabado hasta ahora (la onda ocupa `seconds/maxSeconds` del ancho).
- **Secuenciador (M5-B)**: `statusJson.seq` -> `SeqInfo` (current, next, used/lengths/names x16, ppq, loopTicks, revision, song, songPos/songRep,
  stepPad/stepBar/stepGrid, export*; índices de secuencia 0..15, `stepPad` = slot absoluto). El cabezal `seq.tick` va aparte en `Mk2Ui.seqTick`
  (se lee al dibujar). Los eventos (`seqEvents`, bloques de 7) se piden a todo el loop solo cuando cambia `current|revision|loopTicks` y se
  guardan en `Mk2Ui.seqEvents` (`SeqEventsEffect`). Piezas comunes en `ui/components/SeqWidgets.kt` (chips de secuencia, modal dentro del LCD,
  diálogos COPIAR A… / LIMPIAR / EXPORTAR con progreso y ruta).
  - **SEQ EDIT** (`SequenceScreen.kt`, modo `seq`): rejilla de pads x pasos en dos Canvas (celdas + cabezal), regla con el paso actual, barra superior con
    Seq 01..16 (actual inversa, siguiente parpadeando, `*` = con contenido), LEN -/+ (`seqSetLength`), GRID < > (local, 1/4..1/32T), + PISTA, BIFURCAR
    (`seqFork`), DOBLAR (`seqDouble`), COPIAR A…, LIMPIAR, EXPORTAR y selector de compás 1..N + LOOP (zoom). Filas = pads con eventos + el seleccionado + los añadidos; nombre (tocar = seleccionar) y M
    (`toggleSlotMute`). Golpe en el color de la familia, velocity = altura. Gestos: tocar vacía = `eventAdd` (vel 100, dur 1 paso); tocar llena =
    `eventRemove`; arrastre vertical en llena = `eventSetVel` en vivo (cada 80 ms y al soltar); pulsación larga + arrastre horizontal = `eventMove` al soltar;
    arrastre horizontal en vacías = pinta (un `eventAdd` por celda, un solo gesto); arrastre vertical en vacías desplaza las pistas. Lo tocado se ve al instante
    (`pending`) hasta que llegan los eventos nuevos.
  - **NEXT SEQ** (`NextSeqScreen.kt`, modo `nextseq`): LCD "ACTUAL 02 · NEXT 05" + barra de posición; 16 botones 4x4 (disposición de pads del MK2) con número,
    nombre y estado (ACTUAL verde, EN COLA ámbar parpadeando, con contenido, VACÍA); tocar = `seqSelect`. Botón BIFURCAR (`seqFork`).
  - **SONG** (`SongScreen.kt`, modo `song`): lista de pasos con el que suena en vídeo inverso (`songPos`, "REP r/n"), SONG ON/OFF y LOOP ON/OFF
    (`songSetMode/Loop`), SEQ y REPS -/+ (`songSet`), AÑADIR / INSERTAR / BORRAR PASO (`songInsert/songRemove`), duración estimada (sum(compases x 4 x reps) a
    BPM actual) y EXPORTAR SONG (`exportWav("song", 1)`).
  - **STEP** (modo `step`): `PageScreen` genérica + `StepRow.kt` bajo el LCD: 16 pasos del pad `stepPad` en la página `stepBar` (16 pasos de `stepGrid`);
    tocar = `eventAdd`/`eventRemove` en `stepBar*16*paso + i*paso`.
- Pendiente: OVER DUB real (ahora llama a `toggleRecord`), nombre de kit en "Pgm" (se muestra "A kit").

Fuentes (licencia SIL OFL 1.1, textos en `app/src/main/assets/licenses/`): VT323 (The VT323 Project Authors) e
IBM Plex Sans Condensed (IBM Corp.), de https://github.com/google/fonts.
