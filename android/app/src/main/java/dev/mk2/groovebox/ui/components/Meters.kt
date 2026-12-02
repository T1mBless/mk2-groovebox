package dev.mk2.groovebox.ui.components

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.width
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.tooling.preview.Preview
import androidx.compose.ui.unit.dp
import dev.mk2.groovebox.ui.theme.LocalLcdPalette
import kotlinx.coroutines.delay
import kotlin.math.abs
import kotlin.math.exp
import kotlin.math.log10
import kotlin.math.sin

/**
 * Medidores LED segmentados con balística de hardware (estilo C, LCD monocromo).
 *
 * - Balística en la UI, por fotograma ([withFrameNanos][androidx.compose.runtime.withFrameNanos]): ataque rápido
 *   ([ATTACK_TAU_S]) y caída lenta tipo PPM ([RELEASE_DB_S]: 20 dB en ~300 ms).
 * - Retención de pico: un segmento que aguanta [PEAK_HOLD_S] y luego cae a [PEAK_FALL_DB_S].
 * - Clip: lámpara roja arriba que se mantiene [CLIP_HOLD_S] tras tocar 0 dBFS.
 * - "Dither" 1 bit: el segmento de la punta se enciende parcialmente con una matriz Bayer 4x4 proporcional a la parte
 *   fraccionaria, y una cola fantasma (decae más lenta que el nivel) se dibuja con un patrón disperso.
 *
 * Coste: un estado [MeterState] por medidor (sin asignaciones por fotograma), solo se pide redibujar mientras algo se
 * mueve, y en reposo el bucle duerme 50 ms en vez de esperar fotogramas.
 */
const val ATTACK_TAU_S = 0.008f
const val RELEASE_DB_S = 20f / 0.3f
const val GHOST_DB_S = 22f
const val GHOST_MAX_DB = 10f
const val PEAK_HOLD_S = 1.5f
const val PEAK_FALL_DB_S = 12f
const val CLIP_HOLD_S = 2f

/** Tipo de medidor: nivel (crece desde abajo, pico lineal -> dB) o GR (crece desde arriba, ya en dB). */
enum class MeterKind(val rest: Float, val fromTop: Boolean) {
    LEVEL(-60f, false),
    GR(0f, true),
    ;

    /** Valor crudo (pico lineal o dB de GR) a las unidades internas (dB; GR en dB positivos). */
    fun toUnits(raw: Float): Float = when (this) {
        LEVEL -> if (raw <= 0.001f) rest else (20f * log10(raw)).coerceIn(rest, 12f)
        GR -> raw.coerceIn(0f, GR_RANGE_DB)
    }

    /** Unidades internas a posición 0..1 en la escala del medidor (nivel: la del fader, 0 dB al 75 %). */
    fun toPos(units: Float): Float = when (this) {
        LEVEL -> FaderCurve.dbToPos(units)
        GR -> (units / GR_RANGE_DB).coerceIn(0f, 1f)
    }
}

/** Escala del medidor de GR en dB (el LIMIT puede recortar hasta ~18 dB con GAIN al máximo). */
const val GR_RANGE_DB = 18f

/** Estado de la balística de un medidor. Todo en unidades internas de [MeterKind] (dB). */
class MeterState(private val rest: Float) {
    var value = rest; private set
    var ghost = rest; private set
    var peak = rest; private set
    var clip = 0f; private set
    private var hold = 0f

    /** Avanza [dt] segundos con la entrada [input]; devuelve true si algo sigue en movimiento (hay que redibujar). */
    fun update(dt: Float, input: Float, clipAt: Float): Boolean {
        val inp = if (input < rest) rest else input
        value = if (inp > value) value + (inp - value) * (1f - exp(-dt / ATTACK_TAU_S))
        else maxOf(inp, value - RELEASE_DB_S * dt)
        ghost = minOf(maxOf(value, ghost - GHOST_DB_S * dt), value + GHOST_MAX_DB)
        if (inp >= peak) { peak = inp; hold = PEAK_HOLD_S }
        else if (hold > 0f) hold -= dt
        else peak = maxOf(value, peak - PEAK_FALL_DB_S * dt)
        if (inp >= clipAt) clip = CLIP_HOLD_S else if (clip > 0f) clip = maxOf(0f, clip - dt)
        val eps = rest + 0.05f
        return inp > eps || value > eps || ghost > eps || peak > eps || clip > 0f
    }
}

/** Matriz Bayer 4x4 (umbrales 0..15) para el dither ordenado. */
private val Bayer4 = intArrayOf(0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5)
private val ClipColor = Color(0xFFE5322D)

/**
 * Medidor LED con balística ([MeterKind.LEVEL]: [source] da el pico lineal; [MeterKind.GR]: dB de reducción).
 * [source] se lee cada fotograma desde el bucle de animación, no desde la composición (no recompone).
 */
@Composable
fun LedMeter(kind: MeterKind, source: () -> Float, modifier: Modifier = Modifier) {
    val p = LocalLcdPalette.current
    val st = remember(kind) { MeterState(kind.rest) }
    val src by rememberUpdatedState(source)
    val frame = remember { mutableIntStateOf(0) }
    LaunchedEffect(st) {
        var last = 0L
        var wasActive = true
        while (true) {
            val now = androidx.compose.runtime.withFrameNanos { it }
            val dt = if (last == 0L) 0.016f else ((now - last) / 1e9f).coerceIn(0f, 0.1f)
            last = now
            val clipAt = if (kind == MeterKind.LEVEL) -0.01f else Float.MAX_VALUE
            val active = st.update(dt, kind.toUnits(src()), clipAt)
            if (active || wasActive) frame.intValue++
            wasActive = active
            if (!active) {
                // En reposo no hace falta un fotograma por vuelta: se sondea la entrada cada 50 ms.
                while (!st.update(0f, kind.toUnits(src()), clipAt)) delay(50)
                last = 0L
            }
        }
    }
    Canvas(modifier) {
        if (frame.intValue < 0) return@Canvas // leído al dibujar: invalida solo este lienzo
        drawLedMeter(st, kind, p.ink)
    }
}

private fun DrawScope.drawLedMeter(st: MeterState, kind: MeterKind, ink: Color) {
    val pitch = 6.dp.toPx()
    val segH = 5.dp.toPx()
    val w = size.width
    val level = kind == MeterKind.LEVEL
    // Los medidores de nivel reservan arriba una lámpara de clip del alto de un segmento.
    val areaTop = if (level) pitch + 2.dp.toPx() else 0f
    val areaH = size.height - areaTop
    val n = (areaH / pitch).toInt()
    drawRect(ink.copy(alpha = 0.12f), Offset(0f, areaTop), Size(w, areaH))
    if (level) {
        if (st.clip > 0f) drawRect(ClipColor, Offset.Zero, Size(w, segH))
        else drawRect(ink.copy(alpha = 0.12f), Offset.Zero, Size(w, segH))
    }
    if (n <= 0) return
    val vSeg = kind.toPos(st.value) * n
    val gSeg = kind.toPos(st.ghost) * n
    val pSeg = kind.toPos(st.peak) * n
    val px = w / 4f
    val py = segH / 4f
    val ghostSpan = (gSeg - vSeg).coerceAtLeast(1f)
    for (i in 0 until n) {
        val y = if (kind.fromTop) areaTop + i * pitch else areaTop + areaH - (i + 1) * pitch
        val f = vSeg - i
        if (f >= 1f) {
            drawRect(ink, Offset(0f, y), Size(w, segH))
        } else {
            // Densidad 0..1 en 16 niveles: punta = parte fraccionaria; cola = patrón disperso que se apaga con la distancia.
            val density = when {
                f > 0f -> f
                i + 0.5f < gSeg -> 0.375f * (1f - (i + 0.5f - vSeg) / ghostSpan) + 0.0625f
                else -> 0f
            }
            if (density > 0f) {
                val thr = density * 16f
                for (cy in 0 until 4) {
                    // En medidores desde abajo el relleno parcial crece hacia arriba (fila 0 del patrón = arriba).
                    for (cx in 0 until 4) {
                        if (thr > Bayer4[cy * 4 + cx]) drawRect(ink, Offset(cx * px, y + cy * py), Size(px, py))
                    }
                }
            }
        }
    }
    // Retención de pico: un segmento encendido.
    if (pSeg > 0.2f) {
        val ip = (pSeg.toInt()).coerceIn(0, n - 1)
        val y = if (kind.fromTop) areaTop + ip * pitch else areaTop + areaH - (ip + 1) * pitch
        drawRect(ink, Offset(0f, y), Size(w, segH))
    }
    if (level) {
        val y0 = areaTop + areaH * (1f - FaderCurve.ZERO_POS)
        drawLine(ink.copy(alpha = 0.9f), Offset(0f, y0), Offset(w, y0), strokeWidth = 1.dp.toPx())
    }
}

@Preview(widthDp = 160, heightDp = 300)
@Composable
private fun LedMeterPreview() {
    // Fuente sintética: barrido senoidal que roza 0 dB, para ver la punta con dither, la cola y el clip.
    androidx.compose.foundation.layout.Row(Modifier.fillMaxSize()) {
        for (k in 0 until 3) {
            LedMeter(MeterKind.LEVEL, { 0.05f + 0.95f * abs(sin(System.nanoTime() / 6e8f + k)) }, Modifier.width(14.dp).fillMaxHeight())
        }
        LedMeter(MeterKind.GR, { 9f * (1f + sin(System.nanoTime() / 5e8f)) }, Modifier.width(24.dp).fillMaxHeight())
    }
}
