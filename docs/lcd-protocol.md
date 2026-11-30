# Protocolo del LCD del MPC Studio MK2

Cómo se dibuja una imagen en la pantalla de 160x80 del MK2 desde un host MIDI. **Estado: CONFIRMED en hardware el 2026-11-29** (ver [Estado](#estado-de-validación)).

El mapa general del equipo está en [hardware-reference.md](hardware-reference.md) y el estado de validación de cada mensaje en [protocol.md](protocol.md).

## 1. Contexto

La pantalla es de **160x80 píxeles**. No se manda un framebuffer crudo: la imagen se divide en **6 trozos rectangulares**, cada trozo se codifica como un **PNG independiente** y cada PNG viaja en su **propio mensaje SysEx** por el puerto MIDI Public.

| # | Origen (X, Y) | Tamaño (ancho x alto) | Rectángulo (x1, y1, x2, y2) |
|---|---|---|---|
| 1 | (0, 0) | 60 x 60 | (0, 0, 60, 60) |
| 2 | (0, 60) | 60 x 20 | (0, 60, 60, 80) |
| 3 | (60, 0) | 60 x 60 | (60, 0, 120, 60) |
| 4 | (60, 60) | 60 x 20 | (60, 60, 120, 80) |
| 5 | (120, 0) | 40 x 60 | (120, 0, 160, 60) |
| 6 | (120, 60) | 40 x 20 | (120, 60, 160, 80) |

Los PNG usados en las pruebas son RGB de 8 bits. Se envían en el orden de la tabla.

## 2. Formato del mensaje

```
F0 47 7F 4A 04 <len_hi> <len_lo> <cuerpo> F7
```

- `F0 47 7F 4A 04`: cabecera fija del LCD.
- `<len_hi> <len_lo>`: longitud del cuerpo, 2 bytes de 7 bits (big-endian): `len_hi = n >> 7`, `len_lo = n & 0x7F`.
- `<cuerpo>` = `pack7(meta + png)`, donde `meta` son 7 bytes:

```
meta = [ 20, X, 00, Y, 00, P_lo, P_hi ]
```

  - `20`: código fijo.
  - `X`, `Y`: esquina superior izquierda del trozo (0, 60, 120 en X; 0, 60 en Y).
  - `P_lo`, `P_hi`: tamaño del PNG en bytes (P = `P_hi * 256 + P_lo`), antes de empaquetar.
- `F7`: fin de SysEx.

Todos los bytes entre `F0` y `F7` deben ser menores que `0x80`. Por eso hay que empaquetar.

## 3. Empaquetado de 7 bits

Un PNG tiene bytes de 8 bits, pero SysEx solo admite 7. El esquema es el habitual de Akai:

1. Se parte el dato en grupos de 7 bytes (el último puede ser más corto).
2. Por cada grupo se emite un **byte de control** seguido de los 7 bytes con el bit alto borrado (`& 0x7F`).
3. En el byte de control, el **bit j** vale 1 si el byte j del grupo tenía el bit alto activo.

Longitud resultante: `P + ceil(P / 7)`.

Ejemplo con la firma de un PNG:

```
entrada:  89 50 4E 47 0D 0A 1A 0A
salida:   01 09 50 4E 47 0D 0A 1A  00 0A
          ^^ control del grupo 1 (solo el byte 0 tenía el bit alto)
                                   ^^ control del grupo 2 (0A no tiene bit alto)
```

Como `meta` mide exactamente 7 bytes, ocupa un grupo entero y el cuerpo es simplemente `[8 bytes de meta empaquetada] + pack7(png)`. Si `E = len(pack7(png))`, el cuerpo mide **`E + 8`** bytes.

### Campo de longitud

Es el mismo esquema de 2 bytes de 7 bits que usa el SysEx de pads (`00 04` para un pad, `00 40` para los 16). El valor máximo es 16383. Para el LCD, `n = len(cuerpo) = E + 8`.

## 4. El hallazgo: las fórmulas "mágicas" no son mágicas

La prueba de concepto original del LCD no explica los bytes de longitud: usa fórmulas empíricas que parecen arbitrarias:

- Tamaño: `E + 16 + floor(E/128) * 128 - 8`, partido en `[v >> 8, v & 0xFF]`.
- Bytes 7 y 8 del cuerpo: `00 20` o `20 20`, según el PNG, "restando 128 al tamaño" cuando toca.

Ambas cosas son consecuencias directas del esquema estándar de arriba.

**Bytes `00 20` vs `20 20`.** El primer byte del cuerpo es el control del grupo de `meta`. Su bit 5 corresponde a `P_lo`, que es el sexto byte de `meta`. Si `P_lo >= 128`, el bit está a 1 (control `20`) y `P_lo` se guarda como `P_lo - 128`; si no, el control es `00`. El segundo byte es siempre el `20` del código fijo. De ahí `00 20` o `20 20`, y de ahí el "restar 128".

**Fórmula del tamaño.** Sea `E + 8 = 128*q + r` con `0 <= r < 128`. La longitud correcta es `[q, r]`.

La fórmula del POC calcula `v = (E + 8) + 128 * floor(E/128)` y emite `[v >> 8, v & 0xFF]`:

- Si `E % 128 < 120`, entonces `floor(E/128) = q`, y `v = 256*q + r`, que da `[q, r]`. **Coincide con el esquema estándar.**
- Si `E % 128` está en `[120, 127]`, la suma `E + 8` cruza un múltiplo de 128 y `floor(E/128) = q - 1`. Entonces `v = 256*q + r - 128`, con lo que el byte alto sale `q - 1` y el bajo `r + 128`: **un byte >= 0x80 dentro del SysEx, que es inválido.**

Es decir: la fórmula del POC equivale al esquema de 2 bytes de 7 bits salvo en ese rango, donde falla. La variante "clean" (`len7(E + 8)`) no tiene ese fallo. Nuestras herramientas llaman `bcrowe` a la primera y `clean` a la segunda.

### Ejemplo numérico

PNG de `P = 1000` bytes en el trozo (0, 0). Como `1000 = 0x03E8`, `P_lo = 0xE8` y `P_hi = 0x03`:

```
meta           = 20 00 00 00 00 E8 03
meta empaquetada = 20 20 00 00 00 00 68 03
                   ^^ control: bit 5 activo porque E8 >= 80
                      ^^ el 20 fijo
                                  ^^ E8 con el bit alto borrado
```

Si el cuerpo completo mide 1151 bytes:

```
1151 = 8 * 128 + 127  ->  longitud = 08 7F
```

Ese cuerpo da `E = 1143`, con `E % 128 = 119`, justo debajo del rango problemático, así que la fórmula del POC también daría `08 7F`.

## 5. Pseudocódigo del codificador

```
función pack7(datos):
    salida = []
    para cada grupo de hasta 7 bytes en datos:
        control = 0
        para j, byte en grupo:
            si byte tiene el bit 7: control |= (1 << j)
        salida += [control] + [byte & 0x7F para cada byte del grupo]
    devolver salida

función mensaje_trozo(x, y, png):
    p = longitud(png)
    meta = [0x20, x, 0x00, y, 0x00, p & 0xFF, p >> 8]
    cuerpo = pack7(meta + png)
    n = longitud(cuerpo)           # debe ser < 16384
    devolver [F0 47 7F 4A 04, n >> 7, n & 0x7F] + cuerpo + [F7]

función enviar_imagen(imagen_160x80):
    para cada (x1, y1, x2, y2) en los 6 rectángulos, en orden:
        png = codificar_png(recortar(imagen, x1, y1, x2, y2))
        enviar(mensaje_trozo(x1, y1, png))
```

Conviene validar que ningún byte entre `F0` y `F7` sea `>= 0x80` antes de enviar.

## Estado de validación

- **2026-11-29, validado en el MK2.** El patrón de prueba de 6 trozos aparece con posiciones y colores correctos (rectángulos numerados 1 a 6 en su sitio) y un texto de prueba se ve completo, sin cortes entre trozos. PNG RGB de 8 bits generados con Pillow, variante "clean".
- Aún no se ha probado el rango problemático (`E % 128` en 120-127) con imágenes reales que caigan ahí, así que la afirmación de que el POC falla en ese caso es una deducción matemática, no una observación en el aparato.
- No se ha comparado byte a byte con capturas `.syx` de terceros.

## Preguntas abiertas

- **PNG más pequeños.** ¿Admite el LCD PNG sin compresión, con paleta o en escala de grises? Reduciría el tamaño de cada mensaje y el trabajo de la CPU.
- **Framerate máximo.** El plan asume unos 10-15 fps porque los SysEx grandes pueden saturar el USB; falta medirlo.
- **Retardo mínimo entre trozos.** No se ha determinado el mínimo con el que el LCD no pierde ninguno.
- **Actualización parcial.** ¿Se puede enviar solo un trozo cuando solo cambia esa zona? Es de esperar que sí, pero no está probado.
