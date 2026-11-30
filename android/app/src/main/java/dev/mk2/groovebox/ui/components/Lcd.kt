package dev.mk2.groovebox.ui.components

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.draw.drawWithCache
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.boundsInWindow
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.text.PlatformTextStyle
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.style.LineHeightStyle
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.TextUnit
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.ui.theme.LcdPalette
import dev.mk2.groovebox.ui.theme.LocalLcdPalette
import dev.mk2.groovebox.ui.theme.Mk2Colors
import dev.mk2.groovebox.ui.theme.Vt323

/**
 * LCD monocromo: marco negro, fondo retroiluminado con degradado, brillo interior, retícula de píxeles
 * sutil encima del contenido y tinta de la paleta. El tamaño lo da [modifier] (incluye el marco de 14 dp).
 */
@Composable
fun Lcd(
    palette: LcdPalette,
    modifier: Modifier = Modifier,
    onLongPress: (() -> Unit)? = null,
    onBounds: ((Rect) -> Unit)? = null,
    content: @Composable BoxScope.() -> Unit,
) {
    CompositionLocalProvider(LocalLcdPalette provides palette) {
        Box(
            modifier
                .then(if (onBounds != null) Modifier.onGloballyPositioned { onBounds(it.boundsInWindow()) } else Modifier)
                .drawBehind {
                    val corner = CornerRadius(8.dp.toPx())
                    drawRoundRect(Mk2Colors.LcdFrameLight, Offset(0f, 1.dp.toPx()), size, corner)
                    drawRoundRect(Mk2Colors.LcdFrame, Offset.Zero, size, corner)
                    drawLine(
                        Mk2Colors.Divider,
                        Offset(8.dp.toPx(), 0.5.dp.toPx()),
                        Offset(size.width - 8.dp.toPx(), 0.5.dp.toPx()),
                        strokeWidth = 1.dp.toPx(),
                    )
                }
                .padding(14.dp),
        ) {
            Box(
                Modifier
                    .fillMaxSize()
                    .clip(RoundedCornerShape(3.dp))
                    .drawBehind {
                        drawRect(Brush.verticalGradient(listOf(palette.bgTop, palette.bgBottom)))
                        // Brillo interior (sombra "inset" de 22 dp) en los cuatro bordes.
                        val g = 22.dp.toPx()
                        val c0 = palette.glow.copy(alpha = 0.6f)
                        val c1 = Color.Transparent
                        drawRect(Brush.verticalGradient(listOf(c0, c1), 0f, g), size = Size(size.width, g))
                        drawRect(
                            Brush.verticalGradient(listOf(c1, c0), size.height - g, size.height),
                            topLeft = Offset(0f, size.height - g), size = Size(size.width, g),
                        )
                        drawRect(Brush.horizontalGradient(listOf(c0, c1), 0f, g), size = Size(g, size.height))
                        drawRect(
                            Brush.horizontalGradient(listOf(c1, c0), size.width - g, size.width),
                            topLeft = Offset(size.width - g, 0f), size = Size(g, size.height),
                        )
                    }
                    .then(
                        if (onLongPress != null) {
                            Modifier.pointerInput(onLongPress) { detectTapGestures(onLongPress = { onLongPress() }) }
                        } else Modifier,
                    )
                    .drawWithCache {
                        // Retícula de píxeles de 4 dp (líneas de 1 dp al 6 %), cacheada como Path.
                        val step = 4.dp.toPx()
                        val line = 1.dp.toPx()
                        val path = Path()
                        var y = step - line
                        while (y < size.height) {
                            path.addRect(Rect(0f, y, size.width, y + line)); y += step
                        }
                        var x = step - line
                        while (x < size.width) {
                            path.addRect(Rect(x, 0f, x + line, size.height)); x += step
                        }
                        val gridColor = palette.ink.copy(alpha = 16f / 255f)
                        onDrawWithContent {
                            drawContent()
                            drawPath(path, gridColor)
                        }
                    },
                content = content,
            )
        }
    }
}

private val LcdLineStyle = LineHeightStyle(LineHeightStyle.Alignment.Center, LineHeightStyle.Trim.None)

/** Texto del LCD (VT323). [inverse] = vídeo inverso: tinta de fondo y texto claro. */
@Composable
fun LcdText(
    text: String,
    modifier: Modifier = Modifier,
    inverse: Boolean = false,
    size: TextUnit = 30.sp,
    lineHeight: TextUnit = size * 1.12f,
    textAlign: TextAlign = TextAlign.Start,
    overflow: TextOverflow = TextOverflow.Clip,
) {
    val p = LocalLcdPalette.current
    Text(
        text,
        overflow = overflow,
        modifier = if (inverse) modifier.background(p.ink).padding(horizontal = 6.dp) else modifier,
        color = if (inverse) p.lit else p.ink,
        maxLines = 1,
        softWrap = false,
        textAlign = textAlign,
        style = TextStyle(
            fontFamily = Vt323,
            fontSize = size,
            lineHeight = lineHeight,
            lineHeightStyle = LcdLineStyle,
            platformStyle = PlatformTextStyle(includeFontPadding = false),
        ),
    )
}

/** Barra de título del LCD (34 dp, tinta de fondo). */
@Composable
fun LcdTitleBar(left: String, right: String, modifier: Modifier = Modifier) {
    val p = LocalLcdPalette.current
    Row(
        modifier.fillMaxWidth().height(34.dp).background(p.ink).padding(horizontal = 12.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.SpaceBetween,
    ) {
        Text(
            left, color = p.lit, maxLines = 1, softWrap = false,
            style = TextStyle(fontFamily = Vt323, fontSize = 28.sp, lineHeight = 30.sp, lineHeightStyle = LcdLineStyle),
        )
        Text(
            right, color = p.lit, maxLines = 1, softWrap = false,
            style = TextStyle(fontFamily = Vt323, fontSize = 28.sp, lineHeight = 30.sp, lineHeightStyle = LcdLineStyle),
        )
    }
}

/** Barra de título con una parte central que se recorta con "…" si no cabe (p. ej. la ruta del browser). */
@Composable
fun LcdTitleBarPath(left: String, middle: String, right: String, modifier: Modifier = Modifier) {
    val p = LocalLcdPalette.current
    val style = TextStyle(fontFamily = Vt323, fontSize = 28.sp, lineHeight = 30.sp, lineHeightStyle = LcdLineStyle)
    Row(
        modifier.fillMaxWidth().height(34.dp).background(p.ink).padding(horizontal = 12.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(18.dp),
    ) {
        Text(left, color = p.lit, maxLines = 1, softWrap = false, style = style)
        Text(
            middle, color = p.lit, maxLines = 1, softWrap = false, overflow = TextOverflow.Ellipsis,
            style = style, modifier = Modifier.weight(1f),
        )
        Text(right, color = p.lit, maxLines = 1, softWrap = false, style = style)
    }
}

/** Etiqueta de tecla F en la fila inferior del LCD. */
data class SoftLabel(val text: String, val active: Boolean = false, val disabled: Boolean = false)

/** Fila inferior de etiquetas de teclas F (6 celdas; borde de tinta, rellena si está activa). */
@Composable
fun LcdSoftRow(labels: List<SoftLabel>, modifier: Modifier = Modifier) {
    val p = LocalLcdPalette.current
    Row(
        modifier.fillMaxWidth().height(40.dp).padding(start = 6.dp, end = 6.dp, bottom = 6.dp),
        horizontalArrangement = Arrangement.spacedBy(4.dp),
    ) {
        labels.forEach { l ->
            Box(
                Modifier
                    .weight(1f)
                    .fillMaxHeight()
                    .alpha(if (l.disabled) 0.4f else 1f)
                    .then(if (l.active) Modifier.background(p.ink) else Modifier.border(2.dp, p.ink)),
                contentAlignment = Alignment.Center,
            ) {
                Text(
                    l.text, color = if (l.active) p.lit else p.ink, maxLines = 1, softWrap = false,
                    style = TextStyle(fontFamily = Vt323, fontSize = 24.sp, lineHeight = 26.sp, lineHeightStyle = LcdLineStyle),
                )
            }
        }
    }
}

/** Forma de onda en barras (peaks 0..1) dentro de un recuadro de tinta de 2 dp. Vacío = línea plana. */
@Composable
fun LcdWaveform(peaks: FloatArray, modifier: Modifier = Modifier) {
    val p = LocalLcdPalette.current
    Canvas(modifier) {
        val bw = 2.dp.toPx()
        drawRect(p.ink, Offset(bw / 2, bw / 2), Size(size.width - bw, size.height - bw), style = Stroke(bw))
        val padX = 6.dp.toPx() + bw
        val innerW = size.width - 2 * padX
        val midY = size.height / 2f
        val n = peaks.size
        if (n == 0) {
            drawRect(p.ink, Offset(padX, midY - 1.dp.toPx()), Size(innerW, 2.dp.toPx()))
            return@Canvas
        }
        val slot = innerW / n
        val barW = maxOf(1f, slot - if (slot >= 3.dp.toPx()) 1.5.dp.toPx() else 0.5.dp.toPx())
        val maxH = size.height * 62f / 76f
        val minH = 4.dp.toPx()
        for (i in 0 until n) {
            val h = maxOf(minH, peaks[i].coerceIn(0f, 1f) * maxH)
            drawRect(p.ink, Offset(padX + i * slot, midY - h / 2), Size(barW, h))
        }
    }
}

/** Barra de progreso (12 dp). [progress] se lee en la fase de dibujo: actualizarlo no recompone. */
@Composable
fun LcdProgress(progress: () -> Float, modifier: Modifier = Modifier) {
    val p = LocalLcdPalette.current
    Canvas(modifier) {
        val bw = 2.dp.toPx()
        drawRect(p.ink, Offset(bw / 2, bw / 2), Size(size.width - bw, size.height - bw), style = Stroke(bw))
        val f = progress().coerceIn(0f, 1f)
        drawRect(p.ink, Offset(bw, bw), Size((size.width - 2 * bw) * f, size.height - 2 * bw))
    }
}

@Suppress("unused")
private val keepDp: Dp = 0.dp
