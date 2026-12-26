# Cómo contribuir

Gracias por el interés. Lo más valioso ahora mismo es **probar con otro MK2** y contarnos qué pasa.

## Probar con tu MK2

1. Conecta el MK2 por USB y **cierra MPC 2**.
2. Prepara las herramientas siguiendo el [quick start del README](README.md#quick-start-herramientas-python).
3. Recorre la checklist de [tools/README.md](tools/README.md#checklist-de-validación-mk2-conectado-mpc-2-cerrado) y anota lo que veas. Los puntos más útiles son los que siguen en UNCONFIRMED en [docs/protocol.md](docs/protocol.md): velocity y presión de pads, botones, jog pulsado, LEDs del touch strip y valores 3/4 de los LEDs bicolor.
4. Abre un **issue** con:
   - Tu modelo y versión de sistema operativo (y firmware si lo conoces).
   - El resumen de `mk2probe.py monitor` (la tabla que sale al pulsar Ctrl+C) o el resultado de `mk2probe.py lcd` (qué se vio en la pantalla, qué variante usaste).
   - Qué esperabas y qué ocurrió. Si algo salió como `UNKNOWN`, pégalo tal cual.

## Normas

- El proyecto es software libre bajo [GPL-3.0](LICENSE): **las aportaciones se aceptan bajo GPL-3.0**. Al enviar la tuya
  declaras que puedes publicarla con esa licencia.
- **No aportes código copiado** de repositorios sin licencia (incluidos los de referencia citados en el README) ni de proyectos con licencia incompatible. Si algo se aprendió de ellos, reescríbelo con tus palabras y a partir de lo observado en el hardware.
- **No aportes material de firmware de Akai** (volcados, análisis de Ghidra, binarios, etc.).
- Documenta los hallazgos con su estado: CONFIRMED solo si lo probaste en hardware; si no, UNCONFIRMED.
- Escribe nombres, comentarios y documentación en español, como el resto del repo.
- Añade o actualiza las pruebas de lo que cambies.

## Commits

Estilo sencillo: una línea en imperativo o en infinitivo que diga qué cambia, por ejemplo `Añadir decodificación del jog` o `Corregir longitud del SysEx del LCD`. Un cambio lógico por commit.
