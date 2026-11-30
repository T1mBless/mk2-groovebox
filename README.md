# MK2 Groovebox

Una app tipo MPC para Android que controla al 100 % el **Akai MPC Studio MK2** (pads RGB, LEDs, pantalla LCD, touch strip y jog) sin necesitar el software MPC.

## Estado actual

- **Fase 0 (validar el hardware): completada y validada en el MK2 real el 2026-11-29.** Pads, RGB (individual y masivo), LEDs de botones, jog, touch strip y la **pantalla LCD** funcionan desde nuestras herramientas Python.
- **Fase 1 (driver C++ del MK2): en progreso.**
- La app Android todavía no existe.

## Por qué existe

El MPC Studio MK2 es un controlador "tonto": no enciende ningún LED, no pinta ningún pad y no muestra nada en su pantalla por sí solo. Todo eso lo manda el host, y Akai solo lo ha pensado para funcionar con **MPC 2** en un PC. Fuera de ese software se pierden la pantalla, los colores y el feedback visual, justo lo que hace especial al aparato.

Este proyecto documenta cómo hablarle directamente al MK2 y construye, encima, un sampler y un secuenciador propios que corren en una tablet Android. Es la misma idea que vubeatz VPC ya demostró con el MK1 y la Renaissance.

## Qué funciona hoy

Resumen del estado de [docs/protocol.md](docs/protocol.md) (CONFIRMED = probado en hardware; UNCONFIRMED = viene de documentación de terceros y falta probarlo). Los detalles por mensaje están en [docs/hardware-reference.md](docs/hardware-reference.md).

| Elemento | Estado |
|---|---|
| Notas de los pads (canal 10) y su mapeo a índice 0..15 | CONFIRMED |
| Color RGB de un pad (SysEx individual) | CONFIRMED |
| Color RGB de los 16 pads en un solo mensaje (SysEx masivo) | CONFIRMED |
| LEDs de botones (CC = número de nota) | CONFIRMED |
| Jog: giro (CC 100, relativo) | CONFIRMED |
| Touch strip: posición de 14 bits (CC 33 + CC 34) | CONFIRMED |
| Touch strip: tocar/soltar (nota 78) | CONFIRMED |
| Pantalla LCD 160x80 (6 trozos PNG por SysEx) | CONFIRMED, ver [docs/lcd-protocol.md](docs/lcd-protocol.md) |
| Velocity y presión (aftertouch) de los pads | UNCONFIRMED |
| Botones: entrada (notas, canal 1) | UNCONFIRMED |
| Jog: pulsar (nota 111) | UNCONFIRMED |
| LEDs del touch strip y de note repeat | UNCONFIRMED |
| Q-Links | No existen en el MK2 (el touch strip hace de Q-Link en MPC 2) |

## Hardware y requisitos

- **Akai MPC Studio MK2** conectado por USB. El proyecto usa el puerto MIDI **Public** (`MPC Studio mk2 Public`); el Private es exclusivo del software MPC.
- **Cierra MPC 2** antes de usar el MK2: el software MPC acapara el dispositivo y no pueden usarlo los dos a la vez.
- **Windows** para las herramientas de la fase 0 (Python 3.12 con `python-rtmidi`, `mido`, `pillow`, `pytest`).
- **Android/tablet** más adelante. La tablet Lenovo del autor reconoce el MK2 como dispositivo MIDI sin drivers (2026-11-29), así que se usará `android.media.midi` / AMidi. Puede hacer falta un adaptador OTG o un hub alimentado.

## Quick start: herramientas Python

Las herramientas viven en [tools/](tools/). Detalle completo en [tools/README.md](tools/README.md).

```powershell
cd tools
# Con uv:
uv venv
uv pip install python-rtmidi mido pillow pytest
# o con venv estándar:
python -m venv .venv
.venv\Scripts\python.exe -m pip install python-rtmidi mido pillow pytest
```

Con el MK2 conectado y MPC 2 cerrado:

```powershell
.venv\Scripts\python.exe mk2probe.py ports            # lista puertos, marca [PUBLIC] / [PRIVATE]
.venv\Scripts\python.exe mk2probe.py monitor          # vuelca lo que manda el MK2, decodificado
.venv\Scripts\python.exe mk2probe.py pads             # arcoíris animado en los 16 pads
.venv\Scripts\python.exe mk2probe.py leds --step      # recorre los LEDs de botones
.venv\Scripts\python.exe mk2probe.py echo             # el pad que tocas se ilumina
.venv\Scripts\python.exe mk2probe.py lcd --text "HOLA MK2"
.venv\Scripts\python.exe mk2probe.py lcd --pattern chunks
.venv\Scripts\python.exe -m pytest tests -q           # pruebas sin hardware
```

Qué se ve:

- `pads`: los 16 pads recorren un arcoíris.
- `lcd --pattern chunks`: la pantalla muestra seis rectángulos de colores numerados del 1 al 6, cada uno en su sitio.
- `lcd --text "HOLA MK2"`: el texto centrado, sin cortes entre trozos.
- `monitor`: una línea por mensaje, por ejemplo un pad (`PAD 3`, velocity), el jog (`JOG +1`) o la posición del touch strip. Lo que no reconoce sale como `!!! UNKNOWN !!!`; con Ctrl+C se imprime una tabla resumen.

## Estructura del repositorio

```
Midi/
├─ README.md
├─ CONTRIBUTING.md
├─ PLAN.md                    plan de fases, arquitectura y riesgos
├─ docs/
│  ├─ protocol.md             estado de validación de cada mensaje
│  ├─ hardware-reference.md   mapa MIDI/SysEx completo en tablas
│  └─ lcd-protocol.md         protocolo del LCD explicado
├─ tools/                     mk2probe: herramientas Python de la fase 0
├─ core/                      núcleo C++17 (driver, dominio, motor): en desarrollo
└─ android/                   app Kotlin + Compose (futuro)
```

## Roadmap

Resumen de [PLAN.md](PLAN.md).

- [x] **F0**: validar el hardware con herramientas Python (completada 2026-11-29)
- [ ] **F1**: `mk2-driver` en C++ (decodificar entrada; codificar RGB, LEDs y LCD) con pruebas unitarias y demo de escritorio (en progreso)
- [ ] **F2**: motor de audio (sampler de 16 pads x 8 bancos, Oboe en Android, miniaudio en Windows)
- [ ] **F3**: secuenciador estilo MPC (grabación, overdub, quantize, note repeat, swing)
- [ ] **F4**: app Android (Kotlin + Compose, permisos USB, foreground service)
- [ ] **F5**: feedback completo en el hardware (UI propia en el LCD, LEDs y pads con el estado)
- [ ] **F6**: extras (proyectos, exportar WAV, Ableton Link, importar kits de MPC)

## Créditos y agradecimientos

Este proyecto no existiría sin el trabajo previo de la comunidad:

- [bcrowe306/MPC-Studio-Mk2-Midi-Sysex-Charts](https://github.com/bcrowe306/MPC-Studio-Mk2-Midi-Sysex-Charts): mapa MIDI/SysEx del MK2 y la prueba de concepto del LCD.
- [gstepniewski/MPC-Studio-Mk2-Ableton-Midi-Remote-Script](https://github.com/gstepniewski/MPC-Studio-Mk2-Ableton-Midi-Remote-Script): canales reales y el SysEx masivo de pads.
- [MiguelDuval/mpc-mk2-groovebox](https://github.com/MiguelDuval/mpc-mk2-groovebox): inspiración de arquitectura.
- [vubeatz VPC](http://www.vubeatz.com/vpc.html): prueba de concepto de que una MPC independiente sobre USB directo es posible (MK1 y Renaissance).

Este proyecto es una **reimplementación propia** a partir de la observación del hardware y de documentación pública. **No incluye código de esos repositorios ni firmware de Akai.**

## Aviso legal

Proyecto no oficial, sin relación con Akai Professional ni inMusic. MPC y MPC Studio son marcas de sus respectivos dueños. Úsalo bajo tu propia responsabilidad.

## Licencia

Pendiente de decidir.

Ver también [CONTRIBUTING.md](CONTRIBUTING.md) para ayudar al proyecto.
