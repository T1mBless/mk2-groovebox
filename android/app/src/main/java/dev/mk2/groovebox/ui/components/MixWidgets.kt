package dev.mk2.groovebox.ui.components

import android.os.SystemClock
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.width
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.repeatOnLifecycle
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.theme.LocalLcdPalette
import kotlinx.coroutines.delay
import java.util.Locale
import kotlin.math.abs
import kotlin.math.log10
import kotlin.math.max
import kotlin.math.roundToInt
import kotlin.math.sqrt

/** Curva de fader: posición 0..1 <-> dB (-60..+6), con 0 dB al 75 % del recorrido y más resolución cerca de 0 dB. */
object FaderCurve {
    const val DB_MIN = -60f
    const val DB_MAX = 6f
    const val ZERO_POS = 0.75f

    fun posToDb(pos: Float): Float {
        val p = pos.coerceIn(0f, 1f)
        val db = when {
            p < 0.004f -> DB_MIN
            p < ZERO_POS -> { val x = 1f - p / ZERO_POS; DB_MIN * x * x }
            else -> (p - ZERO_POS) / (1f - ZERO_POS) * DB_MAX
        }
        return (db * 10f).roundToInt() / 10f
    }

    fun dbToPos(db: Float): Float = when {
        db <= DB_MIN -> 0f
        db < 0f -> ZERO_POS * (1f - sqrt(db / DB_MIN))
        else -> ZERO_POS + (1f - ZERO_POS) * (db / DB_MAX).coerceAtMost(1f)
    }

    fun dbText(db: Float): String = when {
        db <= -59.5f -> "-INF"
        db > 0.05f -> String.format(Locale.US, "+%.1f", db)
        else -> String.format(Locale.US, "%.1f", db).let { if (it == "-0.0") "0.0" else it }
    }

    /** Posición 0..1 de un pico lineal en la misma escala que el fader (0 dB = 75 %). */
    fun meterPos(linear: Float): Float = if (linear <= 0.001f) 0f else dbToPos(20f * log10(linear))
}

/** Texto del pan (-1..1): "C", "L30", "R55". */
fun panText(pan: Float): String {
    val v = (pan * 100f).roundToInt()
    return when { v == 0 -> "C"; v < 0 -> "L${-v}"; else -> "R$v" }
}

/**
 * Control arrastrable de una dimensión con valor normalizado 0..1 ([value] viene del núcleo). Muestra al instante el
 * valor local mientras se arrastra y un rato después (patrón "pending": hasta 800 ms o hasta que el núcleo confirma). Un control
 * que no se está tocando refleja siempre el valor del núcleo (el MK2 puede cambiarlo con el strip o el jog): el valor local nunca
 * sobrevive al tope, ni siquiera si el núcleo cambia otro valor mientras tanto.
 * [onSend] se llama como mucho cada ~30 ms durante el arrastre y una vez más al soltar con el valor final.
 * [absolute]: el valor sigue la posición del dedo (también al tocar); si no, el arrastre es relativo al valor de partida.
 * [defaultFrac] != null activa el doble toque = ese valor. [content] recibe el valor mostrado.
 */
@Composable
fun DragControl(
    value: Float,
    vertical: Boolean,
    absolute: Boolean,
    onSend: (Float) -> Unit,
    modifier: Modifier = Modifier,
    defaultFrac: Float? = null,
    insetStart: Dp = 0.dp,
    insetEnd: Dp = 0.dp,
    content: @Composable BoxScope.(Float) -> Unit,
) {
    var local by remember { mutableStateOf<Float?>(null) }
    var dragging by remember { mutableStateOf(false) }
    var settle by remember { mutableIntStateOf(0) }
    val send by rememberUpdatedState(onSend)
    val shown = local ?: value
    val shownNow by rememberUpdatedState(shown)
    LaunchedEffect(settle) {
        if (settle > 0) {
            delay(SETTLE_MS)
            if (!dragging) local = null
        }
    }
    LaunchedEffect(value) {
        val l = local
        if (!dragging && l != null && abs(l - value) < 0.01f) local = null
    }
    Box(
        modifier
            .pointerInput(defaultFrac) {
                if (defaultFrac != null) {
                    detectTapGestures(onDoubleTap = { local = defaultFrac; send(defaultFrac); settle++ })
                }
            }
            .pointerInput(vertical, absolute) {
                val slop = viewConfiguration.touchSlop
                awaitEachGesture {
                    val down = awaitFirstDown(requireUnconsumed = false)
                    // Recorrido útil en el eje del gesto: se descuentan los márgenes (texto, mango del fader).
                    val s0 = insetStart.toPx()
                    val ext = ((if (vertical) size.height else size.width) - s0 - insetEnd.toPx()).coerceAtLeast(1f)
                    val base = shownNow
                    fun fracAt(p: Offset): Float =
                        (if (vertical) 1f - (p.y - s0) / ext else (p.x - s0) / ext).coerceIn(0f, 1f)
                    var active = absolute
                    var latest = base
                    var lastSent = Float.NaN
                    var lastAt = 0L
                    fun update(f: Float) {
                        latest = f
                        local = f
                        val now = SystemClock.uptimeMillis()
                        if (now - lastAt >= SEND_MS) {
                            send(f)
                            lastSent = f
                            lastAt = now
                        }
                    }
                    if (absolute) {
                        dragging = true
                        update(fracAt(down.position))
                    }
                    try {
                        while (true) {
                            val ev = awaitPointerEvent()
                            val ch = ev.changes.firstOrNull { it.id == down.id } ?: break
                            if (!ch.pressed) break
                            val dx = ch.position.x - down.position.x
                            val dy = ch.position.y - down.position.y
                            if (!active && max(abs(dx), abs(dy)) > slop) {
                                active = true
                                dragging = true
                            }
                            if (active) {
                                val f = if (absolute) fracAt(ch.position)
                                else (base + (if (vertical) -dy else dx) / ext).coerceIn(0f, 1f)
                                update(f)
                                ch.consume()
                            }
                        }
                    } finally {
                        if (active) {
                            if (latest != lastSent) send(latest)
                            dragging = false
                            settle++
                        }
                    }
                }
            },
    ) { content(shown) }
}

private const val SEND_MS = 30L
private const val SETTLE_MS = 800L

/** Medidor vertical de un canal: lee `ui.meters[index]` al dibujar (no recompone). 0 dB marcado al 75 %. */
@Composable
fun MeterBar(ui: Mk2Ui, index: Int, modifier: Modifier = Modifier) {
    val p = LocalLcdPalette.current
    Canvas(modifier) {
        if (ui.meterTick.intValue < 0) return@Canvas // leído al dibujar: invalida solo este lienzo
        val v = FaderCurve.meterPos(ui.meters.getOrElse(index) { 0f })
        drawRect(p.ink.copy(alpha = 0.14f), Offset.Zero, size)
        val h = size.height * v
        drawRect(p.ink, Offset(0f, size.height - h), Size(size.width, h))
        val y0 = size.height * (1f - FaderCurve.ZERO_POS)
        drawLine(p.ink.copy(alpha = 0.9f), Offset(0f, y0), Offset(size.width, y0), strokeWidth = 1.dp.toPx())
    }
}

/** Dos medidores L/R pegados (índices [index] y [index] + 1 de `ui.meters`). */
@Composable
fun StereoMeter(ui: Mk2Ui, index: Int, barWidth: Dp, modifier: Modifier = Modifier) {
    Row(modifier) {
        MeterBar(ui, index, Modifier.width(barWidth).fillMaxHeight())
        Box(Modifier.width(2.dp))
        MeterBar(ui, index + 1, Modifier.width(barWidth).fillMaxHeight())
    }
}

/** Sondeo de medidores (~50 ms, fuera del hilo de UI) mientras la pantalla que lo incluye está visible. */
@Composable
fun MetersEffect(ui: Mk2Ui) {
    val lifecycle = LocalLifecycleOwner.current.lifecycle
    LaunchedEffect(ui, lifecycle) {
        lifecycle.repeatOnLifecycle(Lifecycle.State.STARTED) { ui.pollMeters() }
    }
}
