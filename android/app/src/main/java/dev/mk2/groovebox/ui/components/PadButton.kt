package dev.mk2.groovebox.ui.components

import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.background
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.State
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.drawscope.Stroke
import android.os.SystemClock
import android.view.MotionEvent
import androidx.compose.ui.input.pointer.PointerId
import androidx.compose.ui.input.pointer.PointerInputChange
import androidx.compose.ui.input.pointer.PointerType
import androidx.compose.ui.input.pointer.changedToDown
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.text.style.TextOverflow
import kotlinx.coroutines.withTimeoutOrNull
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.ui.theme.Mk2Colors
import dev.mk2.groovebox.ui.theme.chassisStyle

/** Datos de un toque en un pad: posición vertical (0 arriba, 1 abajo), presión 0..1, tamaño de contacto (px) y tipo. */
data class PadTouch(
    val yFrac: Float,
    /** Presión usada para la velocity: el pico de la ventana. */
    val pressure: Float,
    val touchSize: Float,
    val stylus: Boolean,
    val pressureDown: Float = pressure,
    val msToPeak: Long = 0,
)

private fun touchOf(ch: PointerInputChange, native: Any?, height: Float): PadTouch {
    var size = 0f
    val me = native as? MotionEvent
    if (me != null) {
        val i = me.findPointerIndex(ch.id.value.toInt())
        if (i >= 0) size = me.getTouchMajor(i)
    }
    val stylus = ch.type == PointerType.Stylus || ch.type == PointerType.Eraser
    return PadTouch(ch.position.y / height, ch.pressure, size, stylus)
}

/** Color de la familia del LED del pad, por heurística de nombre. */
fun padFamilyColor(name: String): Color {
    val n = name.lowercase()
    fun has(vararg k: String) = k.any { n.contains(it) }
    return when {
        has("kick", "snare", "clap", "rim") -> Mk2Colors.FamilyDrum
        has("hat", "shaker", "crash", "ride", "cymbal") -> Mk2Colors.FamilyHat
        has("tom") -> Mk2Colors.FamilyTom
        has("cowbell", "perc", "bell") -> Mk2Colors.FamilyPerc
        has("bass", "sub", "808") -> Mk2Colors.FamilyBass
        else -> Mk2Colors.FamilyOther
    }
}

/**
 * Pad de goma. Multitáctil: cada pad sigue sus propios punteros. Al pulsar llama a [onDown] con la
 * posición vertical (0 = arriba, 1 = abajo) y recibe un token (el slot) que devuelve a [onUp] al soltar
 * el último dedo o si el gesto se cancela. Si entra otro dedo en el mismo pad, retriggerea (onDown de nuevo).
 * [flash] se lee solo al dibujar: el destello no recompone.
 */
@Composable
fun PadButton(
    id: String,
    name: String,
    selected: Boolean,
    flash: State<Boolean>,
    onDown: (PadTouch) -> Int,
    onUp: (Int) -> Unit,
    peakWindowMs: () -> Int,
    modifier: Modifier = Modifier,
    /** Pad silenciado: se ve atenuado. */
    muted: Boolean = false,
    /** Texto pequeño junto al id (p. ej. la velocity en 16 LEVELS). */
    subText: String? = null,
    /** 0..1: brillo relativo del pad en 16 LEVELS (degradado sutil); null = normal. */
    levelFrac: Float? = null,
) {
    var pressedCount by remember { mutableIntStateOf(0) }
    val down by rememberUpdatedState(onDown)
    val up by rememberUpdatedState(onUp)
    val windowMs by rememberUpdatedState(peakWindowMs)
    val family = remember(name) { if (name.isEmpty()) Mk2Colors.LedOff else padFamilyColor(name) }
    Column(
        modifier
            .alpha(if (muted) 0.4f else 1f)
            .drawBehind {
                val corner = CornerRadius(6.dp.toPx())
                val hit = pressedCount > 0 || flash.value
                if (!hit) drawRoundRect(Mk2Colors.KeyBorder, Offset(0f, 3.dp.toPx()), size, corner)
                val brush = if (hit) {
                    Brush.verticalGradient(listOf(Mk2Colors.PadHitTop, Mk2Colors.PadHitBottom))
                } else {
                    Brush.verticalGradient(listOf(Mk2Colors.PadTop, Mk2Colors.PadBottom))
                }
                drawRoundRect(brush, Offset.Zero, size, corner)
                if (levelFrac != null && !hit) {
                    drawRoundRect(Color.Black.copy(alpha = (1f - levelFrac.coerceIn(0f, 1f)) * 0.4f), Offset.Zero, size, corner)
                }
                if (hit) {
                    // Sombra interior arriba (pad hundido).
                    drawRoundRect(
                        Brush.verticalGradient(listOf(Color.Black.copy(alpha = 0.45f), Color.Transparent), 0f, 12.dp.toPx()),
                        Offset.Zero, Size(size.width, 12.dp.toPx()), corner,
                    )
                } else {
                    drawLine(
                        Mk2Colors.PadHighlight, Offset(5.dp.toPx(), 1.dp.toPx()), Offset(size.width - 5.dp.toPx(), 1.dp.toPx()),
                        strokeWidth = 1.dp.toPx(),
                    )
                }
                val bw = if (selected) 2.dp.toPx() else 1.dp.toPx()
                drawRoundRect(
                    if (selected) Mk2Colors.LedAmber else Mk2Colors.KeyBorder,
                    Offset(bw / 2, bw / 2), Size(size.width - bw, size.height - bw), corner, style = Stroke(bw),
                )
            }
            .pointerInput(Unit) {
                awaitPointerEventScope {
                    while (true) {
                        val first = awaitFirstDown(requireUnconsumed = false)
                        first.consume()
                        val h = size.height.toFloat()
                        val ids = HashSet<PointerId>()
                        ids.add(first.id)
                        pressedCount = ids.size // respuesta visual inmediata, antes de que acabe la ventana
                        val base = touchOf(first, currentEvent.motionEvent, h)
                        val start = SystemClock.uptimeMillis()
                        var peak = first.pressure
                        var peakAt = 0L
                        var fired = false
                        var token = -1
                        val extras = ArrayList<PadTouch>()
                        try {
                            // Ventana de pico: sigue leyendo eventos y se queda con la presión máxima.
                            val window = windowMs().toLong()
                            while (window > 0) {
                                val remaining = window - (SystemClock.uptimeMillis() - start)
                                if (remaining <= 0 || ids.isEmpty()) break
                                val ev = withTimeoutOrNull(remaining) { awaitPointerEvent() } ?: break
                                for (ch in ev.changes) {
                                    if (ch.id == first.id) {
                                        if (ch.pressed) {
                                            if (ch.pressure > peak) {
                                                peak = ch.pressure
                                                peakAt = SystemClock.uptimeMillis() - start
                                            }
                                            ch.consume()
                                        } else {
                                            ids.remove(ch.id)
                                        }
                                    } else if (ch.changedToDown() && ch.id !in ids) {
                                        ch.consume()
                                        ids.add(ch.id)
                                        extras.add(touchOf(ch, ev.motionEvent, h))
                                    } else if (ch.id in ids && !ch.pressed) {
                                        ids.remove(ch.id)
                                    }
                                }
                            }
                            token = down(base.copy(pressure = peak, pressureDown = first.pressure, msToPeak = peakAt))
                            fired = true
                            for (t in extras) token = down(t)
                            while (ids.isNotEmpty()) {
                                val ev = awaitPointerEvent()
                                for (ch in ev.changes) {
                                    if (ch.changedToDown() && ch.id !in ids) {
                                        ch.consume()
                                        ids.add(ch.id)
                                        token = down(touchOf(ch, ev.motionEvent, h))
                                    } else if (ch.id in ids) {
                                        if (!ch.pressed) ids.remove(ch.id) else ch.consume()
                                    }
                                }
                                pressedCount = ids.size
                            }
                        } finally {
                            // Último dedo fuera, o cancelación (el nodo se quita / el gesto se aborta): un solo padUp.
                            pressedCount = 0
                            if (fired) up(token)
                        }
                    }
                }
            }
            .padding(10.dp),
        verticalArrangement = Arrangement.SpaceBetween,
    ) {
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
            Text(id, color = Mk2Colors.PadId, maxLines = 1, style = chassisStyle(11.sp, spacing = 1.1.sp))
            if (subText != null) Text(subText, color = Mk2Colors.LedAmber, maxLines = 1, style = chassisStyle(11.sp, spacing = 0.5.sp))
            Led(on = name.isNotEmpty(), color = family)
        }
        if (name.isNotEmpty()) {
            Text(
                name,
                color = Mk2Colors.PadLabelText,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
                style = chassisStyle(12.sp, spacing = 0.sp),
                modifier = Modifier
                    .background(Mk2Colors.PadLabelBg, RoundedCornerShape(2.dp))
                    .padding(horizontal = 6.dp, vertical = 1.dp),
            )
        }
    }
}
