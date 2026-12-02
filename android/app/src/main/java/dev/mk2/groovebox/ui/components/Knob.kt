package dev.mk2.groovebox.ui.components

import android.os.SystemClock
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.width
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.tooling.preview.Preview
import androidx.compose.ui.unit.TextUnit
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.ui.theme.LocalLcdPalette
import kotlinx.coroutines.delay
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt
import kotlin.math.sin

/**
 * Potenciómetro circular (estilo C, tinta del LCD) para parámetros de procesador. Cuerpo oscuro con puntero, arco de
 * valor de [min..valor] (o desde el centro si [bipolar]), nombre arriba y texto de valor abajo.
 *
 * Interacción: arrastre vertical (arriba = más). Recorrido completo = [TRAVEL_DP] dp de arrastre. Mantener el dedo
 * quieto una pulsación larga y arrastrar = ajuste fino (x[FINE_FACTOR]); el anillo del cuerpo se ve mientras es fino.
 * Doble toque = [defaultFrac] (si no es null). Con [steps] > 1 el valor se ajusta a los pasos (s / (steps - 1)).
 *
 * Misma semántica que [DragControl]: [value] viene del núcleo; mientras se toca (y hasta 800 ms después, o hasta que el
 * núcleo lo confirma) se muestra el valor local, y un control que no se toca refleja siempre el del núcleo. [onSend] se
 * llama como mucho cada ~30 ms durante el arrastre y una vez más al soltar con el valor final. [onTouchChange] avisa de
 * dedo puesto/quitado (para quien necesite sincronizar un "touching" con el núcleo).
 * El texto de valor es [textFor] (a partir del valor local, p. ej. pasos o MIX) o, si es null, [valueText] (el del núcleo).
 */
@Composable
fun Knob(
    label: String,
    value: Float,
    onSend: (Float) -> Unit,
    modifier: Modifier = Modifier,
    valueText: String = "",
    textFor: ((Float) -> String)? = null,
    bipolar: Boolean = false,
    steps: Int = 0,
    defaultFrac: Float? = null,
    onTouchChange: ((Boolean) -> Unit)? = null,
    labelSize: TextUnit = 26.sp,
    valueSize: TextUnit = 30.sp,
) {
    val p = LocalLcdPalette.current
    var local by remember { mutableStateOf<Float?>(null) }
    var dragging by remember { mutableStateOf(false) }
    var fine by remember { mutableStateOf(false) }
    var settle by remember { mutableIntStateOf(0) }
    val send by rememberUpdatedState(onSend)
    val touch by rememberUpdatedState(onTouchChange)
    val stepped = steps > 1
    fun snap(v: Float): Float {
        val c = v.coerceIn(0f, 1f)
        return if (stepped) (c * (steps - 1)).roundToInt() / (steps - 1).toFloat() else c
    }
    val shown = local ?: value
    val shownNow by rememberUpdatedState(shown)
    LaunchedEffect(settle) {
        if (settle > 0) {
            delay(SETTLE_MS_KNOB)
            if (!dragging) local = null
        }
    }
    LaunchedEffect(value) {
        val l = local
        if (!dragging && l != null && abs(l - value) < 0.01f) local = null
    }
    Column(
        modifier
            .pointerInput(defaultFrac, steps) {
                if (defaultFrac != null) {
                    detectTapGestures(onDoubleTap = { val v = snap(defaultFrac); local = v; send(v); settle++ })
                }
            }
            .pointerInput(steps) {
                val slop = viewConfiguration.touchSlop
                val longPress = viewConfiguration.longPressTimeoutMillis
                val travel = TRAVEL_DP.dp.toPx()
                awaitEachGesture {
                    val down = awaitFirstDown(requireUnconsumed = false)
                    var acc = shownNow // valor continuo (sin ajustar a pasos) que sigue al dedo
                    var lastY = down.position.y
                    var active = false
                    var latest = acc
                    var lastSent = Float.NaN
                    var lastAt = 0L
                    try {
                        while (true) {
                            val ev = awaitPointerEvent()
                            val ch = ev.changes.firstOrNull { it.id == down.id } ?: break
                            if (!ch.pressed) break
                            if (!active && abs(ch.position.y - down.position.y) > slop) {
                                active = true
                                dragging = true
                                touch?.invoke(true)
                                // Fino si el dedo estuvo quieto una pulsación larga antes de empezar a moverse.
                                fine = ch.uptimeMillis - down.uptimeMillis >= longPress
                                lastY = down.position.y
                            }
                            if (active) {
                                val dy = ch.position.y - lastY
                                lastY = ch.position.y
                                acc = (acc - dy / travel * (if (fine) FINE_FACTOR else 1f)).coerceIn(0f, 1f)
                                val v = snap(acc)
                                if (v != latest || lastSent.isNaN()) {
                                    latest = v
                                    local = v
                                    val now = SystemClock.uptimeMillis()
                                    if (now - lastAt >= SEND_MS_KNOB) { send(v); lastSent = v; lastAt = now }
                                }
                                ch.consume()
                            }
                        }
                    } finally {
                        if (active) {
                            if (latest != lastSent) send(latest)
                            dragging = false
                            fine = false
                            settle++
                            touch?.invoke(false)
                        }
                    }
                }
            },
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(2.dp),
    ) {
        LcdTextCentered(label, labelSize)
        Canvas(Modifier.weight(1f).fillMaxWidth()) {
            val diam = min(size.width, size.height)
            val r = diam / 2f
            if (r <= 4.dp.toPx()) return@Canvas
            val c = Offset(size.width / 2f, size.height / 2f)
            val stroke = max(4.dp.toPx(), r * 0.13f)
            val arcR = r - stroke / 2f
            val arcTL = Offset(c.x - arcR, c.y - arcR)
            val arcSize = Size(arcR * 2f, arcR * 2f)
            // Pista del arco (270 grados, abierta por abajo) y arco del valor.
            drawArc(p.ink.copy(alpha = 0.22f), START_DEG, SWEEP_DEG, false, arcTL, arcSize, style = Stroke(stroke, cap = StrokeCap.Butt))
            if (bipolar) {
                val sw = SWEEP_DEG * (shown - 0.5f)
                if (abs(sw) > 0.5f) drawArc(p.ink, START_DEG + SWEEP_DEG / 2f, sw, false, arcTL, arcSize, style = Stroke(stroke, cap = StrokeCap.Butt))
            } else if (shown > 0.002f) {
                drawArc(p.ink, START_DEG, SWEEP_DEG * shown, false, arcTL, arcSize, style = Stroke(stroke, cap = StrokeCap.Butt))
            }
            val bodyR = arcR - stroke / 2f - 3.dp.toPx()
            // Marcas de los pasos (si hay pocos) entre el arco y el cuerpo.
            if (stepped && steps <= 16) {
                for (s in 0 until steps) {
                    val a = Math.toRadians((START_DEG + SWEEP_DEG * s / (steps - 1)).toDouble())
                    val ca = cos(a).toFloat(); val sa = sin(a).toFloat()
                    drawLine(p.ink, Offset(c.x + ca * (bodyR + 1.dp.toPx()), c.y + sa * (bodyR + 1.dp.toPx())),
                        Offset(c.x + ca * (bodyR + 3.dp.toPx()), c.y + sa * (bodyR + 3.dp.toPx())), strokeWidth = 1.5.dp.toPx())
                }
            }
            if (bodyR > 2.dp.toPx()) {
                drawCircle(p.ink, bodyR, c)
                if (fine) drawCircle(p.lit, bodyR - 3.dp.toPx(), c, style = Stroke(1.dp.toPx()))
                val a = Math.toRadians((START_DEG + SWEEP_DEG * shown).toDouble())
                val ca = cos(a).toFloat(); val sa = sin(a).toFloat()
                drawLine(p.lit, Offset(c.x + ca * bodyR * 0.25f, c.y + sa * bodyR * 0.25f),
                    Offset(c.x + ca * bodyR * 0.88f, c.y + sa * bodyR * 0.88f), strokeWidth = max(2.dp.toPx(), bodyR * 0.08f), cap = StrokeCap.Round)
            }
        }
        LcdTextCentered(textFor?.invoke(shown) ?: valueText, valueSize)
    }
}

@Composable
private fun LcdTextCentered(text: String, size: TextUnit) {
    LcdText(text, Modifier.fillMaxWidth(), size = size, textAlign = TextAlign.Center)
}

private const val START_DEG = 135f
private const val SWEEP_DEG = 270f
private const val TRAVEL_DP = 220f
private const val FINE_FACTOR = 0.2f
private const val SEND_MS_KNOB = 30L
private const val SETTLE_MS_KNOB = 800L

@Preview(widthDp = 700, heightDp = 220)
@Composable
private fun KnobPreview() {
    androidx.compose.foundation.layout.Row(Modifier.fillMaxSize()) {
        Knob("THR", 0.6f, {}, Modifier.width(140.dp).height(200.dp), valueText = "-12dB")
        Knob("PAN", 0.8f, {}, Modifier.width(140.dp).height(200.dp), valueText = "R60", bipolar = true, defaultFrac = 0.5f)
        Knob("TIME", 0.5f, {}, Modifier.width(140.dp).height(200.dp), steps = 10, textFor = { "1/8" })
        Knob("MIX", 1f, {}, Modifier.width(140.dp).height(200.dp), textFor = { "${(it * 100).roundToInt()}%" })
    }
}
