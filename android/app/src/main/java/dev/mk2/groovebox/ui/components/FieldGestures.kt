package dev.mk2.groovebox.ui.components

import android.os.SystemClock
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.ui.Modifier
import androidx.compose.ui.input.pointer.positionChange
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.unit.dp
import dev.mk2.groovebox.ui.state.Mk2Ui
import kotlin.math.abs
import kotlin.math.sign

/** Distancia vertical (dp) de arrastre por cada paso de un campo. */
private val StepDp = 14.dp

/** Dos toques seguidos en menos de esto (ms) = doble toque. */
private const val DOUBLE_TAP_MS = 350L

/**
 * Gestos de un campo de página: tocar lo enfoca ([onFocus], al bajar el dedo), arrastrar en vertical lo ajusta
 * ([onAdjust]: un paso por cada 14 dp, arriba = más; con dos dedos es fino) y el doble toque llama a [onDefault].
 */
@Composable
fun Modifier.fieldGestures(
    enabled: Boolean = true,
    onFocus: () -> Unit,
    onAdjust: (delta: Int, fine: Boolean) -> Unit,
    onDefault: () -> Unit,
): Modifier {
    val focus by rememberUpdatedState(onFocus)
    val adjust by rememberUpdatedState(onAdjust)
    val default by rememberUpdatedState(onDefault)
    return pointerInput(enabled) {
        if (!enabled) return@pointerInput
        awaitPointerEventScope {
            val step = StepDp.toPx()
            val slop = viewConfiguration.touchSlop
            var lastTapAt = 0L
            while (true) {
                val down = awaitFirstDown(requireUnconsumed = false)
                down.consume()
                focus()
                var acc = 0f
                var moved = 0f
                var dragged = false
                while (true) {
                    val ev = awaitPointerEvent()
                    val pressed = ev.changes.filter { it.pressed }
                    if (pressed.isEmpty()) break
                    val dy = pressed.first().positionChange().y
                    moved += abs(dy)
                    if (moved > slop) dragged = true
                    acc += dy
                    pressed.forEach { it.consume() }
                    val fine = pressed.size >= 2
                    while (abs(acc) >= step) {
                        adjust(if (acc < 0) 1 else -1, fine) // arriba = más
                        acc -= sign(acc) * step
                    }
                }
                if (!dragged) {
                    val now = SystemClock.uptimeMillis()
                    if (now - lastTapAt <= DOUBLE_TAP_MS) {
                        lastTapAt = 0L
                        default()
                    } else {
                        lastTapAt = now
                    }
                } else {
                    lastTapAt = 0L
                }
            }
        }
    }
}

/** Gestos de un campo de la página del núcleo: enfocar, ajustar (también enfoca) y valor por defecto. */
@Composable
fun Modifier.pageField(ui: Mk2Ui, index: Int, editable: Boolean = true): Modifier = fieldGestures(
    onFocus = { ui.cmd { focusField(index) } },
    onAdjust = { d, fine -> if (editable) ui.cmd { adjustField(index, d, fine) } },
    onDefault = { if (editable) ui.cmd { fieldDefault(index) } },
)
