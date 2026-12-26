# MK2 Groovebox

<img src="docs/img/icono.svg" width="112" alt="Icono de MK2 Groovebox: 16 pads con una T en rojo">

Sampler y secuenciador para **tablet Android** que se maneja desde el **Akai MPC Studio MK2** (pads RGB, botones, LEDs,
pantalla LCD, touch strip y jog), sin ordenador ni software MPC.

El MK2 no enciende nada por sí solo: todo (colores, LEDs, pantalla) lo manda el host. Este proyecto documenta cómo
hablarle directamente y construye encima un instrumento propio: un núcleo en C++17 portable y una app Android
(Kotlin + Jetpack Compose).

**Proyecto no oficial**, sin relación con Akai Professional ni inMusic (ver [Aviso legal](#aviso-legal)).

## Descargar

- **APK**: [última versión en Releases](../../releases/latest)
- **Manual de usuario** (español): [docs/manual/MK2-Groovebox-Manual.pdf](docs/manual/MK2-Groovebox-Manual.pdf)

## Qué hace

- 128 pads (8 bancos de 16), 32 voces, envolvente, filtro, choke, afinación y "máquinas" de muestreo de carácter lo-fi.
- Samplear desde micrófono o entrada USB, resamplear la propia salida, cargar archivos, sacar el audio de un video y
  recibir audio o video con **Compartir** desde otra app.
- Editar y trocear (partes iguales, transitorios, BPM, manual, en vivo, recorte), STRETCH por pad y BAKE.
- 16 secuencias con grabación, quantize, swing, note repeat, 16 LEVELS, STEP, rejilla de edición, bifurcar, doblar y
  modo canción.
- Mezclador con EQ paramétrico, efectos de inserción y 4 envíos AUX, BEAT FX de actuación y touch strip asignable.
- Proyectos con autoguardado y exportación a WAV.

## Requisitos

- Android 10 (API 29) o posterior, procesador `arm64-v8a`, USB host (OTG).
- Akai MPC Studio MK2 por USB. La app usa su puerto MIDI **Public**.
- No necesita Internet ni pide permiso de red. Pide micrófono (samplear), notificaciones y servicio en primer plano
  (seguir sonando en segundo plano).

## Instalación

1. Descarga el `.apk` de [Releases](../../releases/latest) en la tablet.
2. Ábrelo y permite instalar desde ese origen.
3. Conecta el MK2 por USB y abre la app. La primera vez carga un kit de prueba en el banco A.

El APK está firmado con una clave de desarrollo. **Desinstalar la app borra los proyectos**: se guardan en su carpeta
privada. Más detalle en el manual.

## Estado real

- Probado en una sola combinación: **Lenovo Tab M11** (TB330FU, Android 15) con el MPC Studio MK2. Otros
  dispositivos no están probados.
- **STRETCH, bifurcar, doblar y Compartir son recientes** y no están validados en el hardware.
- TRACK MUTE, SAMPLE SELECT, TRACK SELECT, TC ON/OFF y AUTOMATION R/W no tienen función todavía.
- El estado de cada mensaje del protocolo está en [docs/protocol.md](docs/protocol.md) (CONFIRMED = probado en
  hardware).

## Compilar

### Núcleo C++ (Windows, con CMake y Visual Studio)

```powershell
cmake -S core -B core/build
cmake --build core/build --config Release
ctest --test-dir core/build -C Release
```

Genera la librería `mk2`, las pruebas y las demos de escritorio (`mk2demo`, `mk2play`). Ver
[core/README.md](core/README.md). Las capturas del LCD del manual se generan con
`-DMK2_BUILD_LCD_SHOTS=ON` (ver `core/demo/lcd_shots.cpp`).

### App Android

Necesita Android SDK, NDK, CMake y JDK 17 o superior; las versiones exactas están en
[android/README.md](android/README.md).

```powershell
cd android
.\gradlew.bat assembleDebug      # depuración
.\gradlew.bat assembleRelease    # release (firmado con la clave de depuración local)
```

### Manual

Con [Tectonic](https://tectonic-typesetting.github.io/), desde `docs/manual`: `tectonic manual.tex`. El resultado
(`manual.pdf`) se publica como `MK2-Groovebox-Manual.pdf`.

## Quick start: herramientas Python

[tools/](tools/) contiene `mk2probe`, la herramienta con la que se validó el protocolo en el MK2. No hace falta para
usar la app. Detalle en [tools/README.md](tools/README.md).

```powershell
cd tools
# Con uv:
uv venv
uv pip install python-rtmidi mido pillow pytest
# o con venv estándar:
python -m venv .venv
.venv\Scripts\python.exe -m pip install python-rtmidi mido pillow pytest
```

Con el MK2 conectado al PC y el software MPC cerrado:

```powershell
.venv\Scripts\python.exe mk2probe.py ports            # lista puertos, marca [PUBLIC] / [PRIVATE]
.venv\Scripts\python.exe mk2probe.py monitor          # vuelca lo que manda el MK2, decodificado
.venv\Scripts\python.exe mk2probe.py pads             # arcoíris animado en los 16 pads
.venv\Scripts\python.exe mk2probe.py lcd --text "HOLA MK2"
.venv\Scripts\python.exe -m pytest tests -q           # pruebas sin hardware
```

## Estructura del repositorio

```
├─ README.md, CONTRIBUTING.md
├─ PLAN.md        plan de fases, arquitectura y riesgos
├─ docs/          protocolo, especificaciones y manual (docs/manual)
├─ tools/         mk2probe (Python)
├─ core/          núcleo C++17: driver del MK2, motor de audio, secuenciador y lógica de la app
└─ android/       app Kotlin + Compose, audio AAudio y MIDI AMidi
```

## Créditos y agradecimientos

Proyecto de **Timbless** (Yimer Sanabria): GitHub [T1mBless](https://github.com/T1mBless), Instagram
[@timbless98](https://www.instagram.com/timbless98/).

Este proyecto no existiría sin el trabajo previo de la comunidad:

- [bcrowe306/MPC-Studio-Mk2-Midi-Sysex-Charts](https://github.com/bcrowe306/MPC-Studio-Mk2-Midi-Sysex-Charts): mapa MIDI/SysEx del MK2 y la prueba de concepto del LCD.
- [gstepniewski/MPC-Studio-Mk2-Ableton-Midi-Remote-Script](https://github.com/gstepniewski/MPC-Studio-Mk2-Ableton-Midi-Remote-Script): canales reales y el SysEx masivo de pads.
- [MiguelDuval/mpc-mk2-groovebox](https://github.com/MiguelDuval/mpc-mk2-groovebox): inspiración de arquitectura.
- [vubeatz VPC](http://www.vubeatz.com/vpc.html): prueba de concepto de que una MPC independiente sobre USB directo es posible (MK1 y Renaissance).

Este proyecto es una **reimplementación propia** a partir de la observación del hardware y de documentación pública. **No incluye código de esos repositorios ni firmware de Akai.**

## Aviso legal

Proyecto no oficial, sin relación con Akai Professional ni inMusic. MPC y MPC Studio son marcas de sus respectivos dueños. Úsalo bajo tu propia responsabilidad.

## Licencia

El código es software libre bajo la licencia **GPL-3.0**: ver [LICENSE](LICENSE).

### Fuentes incluidas

La app y el manual usan **VT323** (The VT323 Project Authors) e **IBM Plex Sans Condensed** (IBM Corp.), bajo la
[SIL Open Font License 1.1](https://openfontlicense.org/). Los textos completos están en
[android/app/src/main/assets/licenses/](android/app/src/main/assets/licenses/).

Ver también [CONTRIBUTING.md](CONTRIBUTING.md) para ayudar al proyecto.
