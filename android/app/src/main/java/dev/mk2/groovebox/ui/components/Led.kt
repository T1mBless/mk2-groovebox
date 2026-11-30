package dev.mk2.groovebox.ui.components

import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.layout.size
import androidx.compose.runtime.Composable
import androidx.compose.runtime.State
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import dev.mk2.groovebox.ui.theme.Mk2Colors

/**
 * LED del chasis: encendido con resplandor, apagado hundido. [dim] = tenue (p. ej. REC armado);
 * [blink] parpadea a 2 Hz. El parpadeo se lee solo en la fase de dibujo (no recompone).
 */
@Composable
fun Led(
    on: Boolean,
    color: Color,
    modifier: Modifier = Modifier,
    size: Dp = 9.dp,
    dim: Boolean = false,
    blink: Boolean = false,
) {
    val phase: State<Float>? = if (blink && on) {
        rememberInfiniteTransition(label = "led").animateFloat(
            initialValue = 0f,
            targetValue = 1f,
            animationSpec = infiniteRepeatable(tween(500, easing = LinearEasing), RepeatMode.Restart),
            label = "ledPhase",
        )
    } else null
    Canvas(modifier.size(size)) {
        val r = this.size.minDimension / 2f
        val c = Offset(r, r)
        val lit = on && !dim && (phase == null || phase.value < 0.5f)
        when {
            lit -> {
                drawCircle(
                    Brush.radialGradient(listOf(color.copy(alpha = 0.6f), Color.Transparent), center = c, radius = r * 2.6f),
                    radius = r * 2.6f,
                    center = c,
                )
                drawCircle(color, r, c)
                drawCircle(Color.White.copy(alpha = 0.35f), r * 0.35f, Offset(r * 0.8f, r * 0.75f))
            }
            dim && on -> drawCircle(color.copy(alpha = 0.35f), r, c)
            else -> {
                drawCircle(Mk2Colors.LedOff, r, c)
                // Hundido: sombra interior arriba.
                drawCircle(
                    Mk2Colors.KeyBorder.copy(alpha = 0.75f),
                    r - 0.6.dp.toPx(),
                    Offset(r, r + 0.8.dp.toPx()),
                    style = Stroke(1.2.dp.toPx()),
                )
            }
        }
    }
}
