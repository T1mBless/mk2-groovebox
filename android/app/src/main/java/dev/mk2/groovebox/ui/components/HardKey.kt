package dev.mk2.groovebox.ui.components

import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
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
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.TextUnit
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.ui.theme.Mk2Colors
import kotlinx.coroutines.withTimeoutOrNull
import dev.mk2.groovebox.ui.theme.chassisStyle

/** Tamaño táctil mínimo de cualquier tecla. */
val MinTouch = 44.dp

/** Tiempo (ms) para considerar larga una pulsación. */
private const val LONG_PRESS_MS = 400L

/** Cuánto se hunde la tecla al pulsarla. */
private val Sink = 2.dp

/**
 * Tecla física del chasis. Actúa al PULSAR (no al soltar), como un botón de hardware, con háptico corto.
 * La cara visual mide [height]; el área táctil es al menos 44 dp de alto. [shadow] = sombra inferior (0 = sin ella).
 * [ledAbove] dibuja un LED encima de la tecla; [ledInside] un LED dentro, antes de la etiqueta.
 */
@Composable
fun HardKey(
    label: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    height: Dp = 40.dp,
    shadow: Dp = 2.dp,
    enabled: Boolean = true,
    active: Boolean = false,
    textColor: Color = Mk2Colors.Text,
    fontSize: TextUnit = 13.sp,
    spacing: TextUnit = 2.1.sp,
    stretch: Boolean = true,
    cornerRadius: Dp = 4.dp,
    horizontalPadding: Dp = 0.dp,
    ledAbove: (@Composable () -> Unit)? = null,
    ledInside: (@Composable () -> Unit)? = null,
    onRelease: (() -> Unit)? = null,
    onLongPress: (() -> Unit)? = null,
) {
    var pressed by remember { mutableStateOf(false) }
    val haptic = LocalHapticFeedback.current
    val currentClick by rememberUpdatedState(onClick)
    val currentRelease by rememberUpdatedState(onRelease)
    val currentLong by rememberUpdatedState(onLongPress)
    Column(modifier, horizontalAlignment = Alignment.CenterHorizontally) {
        if (ledAbove != null) {
            ledAbove()
            Spacer(Modifier.height(6.dp))
        }
        Box(
            Modifier
                .then(if (stretch) Modifier.fillMaxWidth() else Modifier)
                .heightIn(min = MinTouch)
                .pointerInput(enabled) {
                    if (enabled) {
                        detectTapGestures(onPress = {
                            pressed = true
                            haptic.performHapticFeedback(HapticFeedbackType.VirtualKey)
                            val hasLong = currentLong != null
                            // Con pulsación larga la acción corta se dispara al soltar (si no, undo+redo a la vez).
                            if (!hasLong) currentClick()
                            try {
                                if (hasLong) {
                                    val released = withTimeoutOrNull(LONG_PRESS_MS) { tryAwaitRelease() }
                                    when (released) {
                                        true -> currentClick()
                                        null -> {
                                            haptic.performHapticFeedback(HapticFeedbackType.LongPress)
                                            currentLong?.invoke()
                                            tryAwaitRelease()
                                        }
                                        false -> {}
                                    }
                                } else {
                                    tryAwaitRelease()
                                }
                            } finally {
                                pressed = false
                                currentRelease?.invoke()
                            }
                        })
                    }
                },
            contentAlignment = Alignment.Center,
        ) {
            Box(
                Modifier
                    .then(if (stretch) Modifier.fillMaxWidth() else Modifier)
                    .height(height)
                    .drawBehind {
                        val corner = CornerRadius(cornerRadius.toPx())
                        val sinkPx = if (pressed) Sink.toPx() else 0f
                        if (!pressed && shadow > 0.dp) {
                            drawRoundRect(Mk2Colors.KeyBorder, Offset(0f, shadow.toPx()), size, corner)
                        }
                        val top = if (active) Mk2Colors.KeyActiveTop else Mk2Colors.KeyTop
                        val bottom = if (active) Mk2Colors.KeyActiveBottom else Mk2Colors.KeyBottom
                        val dark = if (pressed) 0.82f else 1f
                        val brush = Brush.verticalGradient(
                            listOf(top.scaled(dark), bottom.scaled(dark)),
                            startY = sinkPx,
                            endY = sinkPx + size.height,
                        )
                        drawRoundRect(brush, Offset(0f, sinkPx), size, corner)
                        drawRoundRect(
                            Mk2Colors.KeyBorder,
                            Offset(0.5.dp.toPx(), sinkPx + 0.5.dp.toPx()),
                            Size(size.width - 1.dp.toPx(), size.height - 1.dp.toPx()),
                            corner,
                            style = Stroke(1.dp.toPx()),
                        )
                    }
                    .graphicsLayer { translationY = if (pressed) Sink.toPx() else 0f }
                    .padding(horizontal = horizontalPadding)
                    .alpha(if (enabled) 1f else 0.45f),
                contentAlignment = Alignment.Center,
            ) {
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.Center) {
                    if (ledInside != null) {
                        ledInside()
                        Spacer(Modifier.width(7.dp))
                    }
                    Text(
                        label,
                        color = textColor,
                        maxLines = 1,
                        softWrap = false,
                        textAlign = TextAlign.Center,
                        style = chassisStyle(fontSize, spacing = spacing),
                    )
                }
            }
        }
    }
}

private fun Color.scaled(f: Float) = Color(red * f, green * f, blue * f, alpha)
