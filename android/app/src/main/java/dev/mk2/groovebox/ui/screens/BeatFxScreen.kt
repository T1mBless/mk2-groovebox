package dev.mk2.groovebox.ui.screens

import android.os.SystemClock
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.State
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.PointerId
import androidx.compose.ui.input.pointer.changedToDown
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.tooling.preview.Preview
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.ui.components.DragControl
import dev.mk2.groovebox.ui.components.Lcd
import dev.mk2.groovebox.ui.components.LcdChoice
import dev.mk2.groovebox.ui.components.LcdConfirmBand
import dev.mk2.groovebox.ui.components.LcdText
import dev.mk2.groovebox.ui.components.LcdTitleBar
import dev.mk2.groovebox.ui.state.BeatFxDefaults
import dev.mk2.groovebox.ui.state.BeatFxInfo
import dev.mk2.groovebox.ui.state.FakeData
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.state.parseUiStatus
import dev.mk2.groovebox.ui.theme.LocalLcdPalette
import dev.mk2.groovebox.ui.theme.Mk2Colors
import dev.mk2.groovebox.ui.theme.chassisStyle
import kotlinx.coroutines.delay
import java.util.Locale
import kotlin.math.roundToInt

/**
 * Pantalla BEAT FX (modo "beatfx", M7 §5), estilo C: rejilla 4x4 grande de pads de efecto (el pad 1 abajo a la izquierda,
 * como PADS) y, a la derecha, un LCD con QUANT, LATCH, el fader WET y la tira táctil (ctlLabel).
 *
 * Gestos: la rejilla es un único `pointerInput` multitáctil; cada dedo manda `beatFxPad(pad, true)` al bajar y
 * `beatFxPad(pad, false)` al subir (con cuenta por pad: dos dedos en el mismo pad solo mandan un down y un up). Al salir de la
 * pantalla o cancelarse el gesto se sueltan los pads que queden pulsados. La tira manda `beatFxSetCtl(x, true)` cada
 * ~15 ms mientras se toca y `beatFxSetCtl(x, false)` al soltar. Los índices de `active`, `pending` y `held` son de pad (0..15).
 */
@Composable
fun BeatFxScreen(ui: Mk2Ui, modifier: Modifier = Modifier) {
    val fx = ui.core.beatFx
    Row(modifier, horizontalArrangement = Arrangement.spacedBy(20.dp)) {
        BeatPadGrid(ui, fx, Modifier.weight(1f).fillMaxHeight())
        SidePanel(ui, fx, Modifier.width(400.dp).fillMaxHeight())
    }
}

/** Color de cada familia (`fam` 0..7): OFF, REPEAT, TIEMPO, GATE, CHOP, FILTRO, ECHO, LO-FI. Saturados, sobre pad oscuro. */
internal val BeatFxFamilyColors = listOf(
    Color(0xFFC9CDD2), // 0 OFF: gris claro
    Color(0xFFFF6B4A), // 1 REPEAT: coral
    Color(0xFF3FC7E0), // 2 TIEMPO: cian
    Color(0xFF5FD06A), // 3 GATE: verde
    Color(0xFFF5C542), // 4 CHOP: amarillo
    Color(0xFF9B8CFF), // 5 FILTRO: violeta
    Color(0xFFE873C4), // 6 ECHO: magenta
    Color(0xFFF08A3A), // 7 LO-FI: naranja
)

fun beatFxFamilyColor(fam: Int): Color = BeatFxFamilyColors[fam.coerceIn(0, 7)]

// ---------------------------------------------------------------------------------------------
// Rejilla de pads
// ---------------------------------------------------------------------------------------------

private val GridGap = 14.dp

@Composable
private fun BeatPadGrid(ui: Mk2Ui, fx: BeatFxInfo, modifier: Modifier) {
    val pressed = remember { mutableIntStateOf(0) } // máscara de pads con algún dedo (se lee al dibujar)
    val blink = remember { mutableStateOf(false) }
    val hasPending = fx.pending >= 0
    LaunchedEffect(hasPending) {
        blink.value = false
        while (hasPending) {
            delay(125) // ~4 Hz de parpadeo completo
            blink.value = !blink.value
        }
    }
    Box(
        modifier
            .drawBehind {
                val corner = CornerRadius(8.dp.toPx())
                drawRoundRect(Mk2Colors.Recess, Offset.Zero, size, corner)
                drawRoundRect(
                    Brush.verticalGradient(listOf(Mk2Colors.KeyBorder, Color.Transparent), 0f, 8.dp.toPx()),
                    Offset.Zero, Size(size.width, 8.dp.toPx()), corner,
                )
            }
            .padding(16.dp)
            .pointerInput(Unit) {
                val owner = HashMap<PointerId, Int>()
                val counts = IntArray(16)
                fun press(pad: Int) {
                    if (counts[pad]++ == 0) {
                        pressed.intValue = pressed.intValue or (1 shl pad)
                        ui.cmd { beatFxPad(pad, true) }
                    }
                }
                fun release(pad: Int) {
                    if (counts[pad] > 0 && --counts[pad] == 0) {
                        pressed.intValue = pressed.intValue and (1 shl pad).inv()
                        ui.cmd { beatFxPad(pad, false) }
                    }
                }
                try {
                    awaitPointerEventScope {
                        while (true) {
                            val ev = awaitPointerEvent()
                            for (ch in ev.changes) {
                                if (ch.changedToDown() && ch.id !in owner) {
                                    val col = (ch.position.x / size.width * 4f).toInt().coerceIn(0, 3)
                                    val row = (ch.position.y / size.height * 4f).toInt().coerceIn(0, 3)
                                    val pad = (3 - row) * 4 + col // fila de abajo = pads 1..4
                                    owner[ch.id] = pad
                                    ch.consume()
                                    press(pad)
                                } else if (ch.id in owner) {
                                    if (!ch.pressed) release(owner.remove(ch.id)!!) else ch.consume()
                                }
                            }
                        }
                    }
                } finally {
                    // Salir de la pantalla o gesto cancelado: suelta lo que quede pulsado.
                    for (pad in owner.values.toList()) release(pad)
                    owner.clear()
                }
            },
    ) {
        Column(Modifier.fillMaxSize(), verticalArrangement = Arrangement.spacedBy(GridGap)) {
            for (r in 0 until 4) {
                Row(Modifier.weight(1f).fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(GridGap)) {
                    for (c in 0 until 4) {
                        val idx = (3 - r) * 4 + c
                        BeatPadCell(
                            idx, fx, pressed, blink,
                            Modifier.weight(1f).fillMaxHeight(),
                        )
                    }
                }
            }
        }
    }
}

/** Un pad: activo = relleno del color de la familia (invertido), pendiente = parpadea, mantenido = borde ámbar y "HELD". */
@Composable
private fun BeatPadCell(idx: Int, fx: BeatFxInfo, pressed: State<Int>, blink: State<Boolean>, modifier: Modifier) {
    val pad = fx.pad(idx)
    val color = beatFxFamilyColor(pad.fam)
    val isActive = fx.active == idx
    val isPending = fx.pending == idx
    val isHeld = idx in fx.held
    val inverted = isActive || (isPending && blink.value)
    val textColor = if (inverted) Mk2Colors.PadLabelText else color
    val idColor = if (inverted) Mk2Colors.PadLabelText.copy(alpha = 0.7f) else Mk2Colors.PadId
    Box(
        modifier.drawBehind {
            val corner = CornerRadius(6.dp.toPx())
            val hit = (pressed.value shr idx) and 1 == 1
            if (!hit) drawRoundRect(Mk2Colors.KeyBorder, Offset(0f, 3.dp.toPx()), size, corner)
            val brush = when {
                inverted -> Brush.verticalGradient(listOf(color, color.copy(alpha = 0.82f)))
                hit -> Brush.verticalGradient(listOf(Mk2Colors.PadHitTop, Mk2Colors.PadHitBottom))
                else -> Brush.verticalGradient(listOf(Mk2Colors.PadTop, Mk2Colors.PadBottom))
            }
            drawRoundRect(brush, Offset.Zero, size, corner)
            if (hit && inverted) drawRoundRect(Color.Black.copy(alpha = 0.18f), Offset.Zero, size, corner)
            if (hit && !inverted) {
                drawRoundRect(
                    Brush.verticalGradient(listOf(Color.Black.copy(alpha = 0.45f), Color.Transparent), 0f, 12.dp.toPx()),
                    Offset.Zero, Size(size.width, 12.dp.toPx()), corner,
                )
            }
            if (!inverted) {
                // Franja de la familia abajo: identifica el color también con el pad apagado.
                drawRoundRect(color, Offset(10.dp.toPx(), size.height - 9.dp.toPx()), Size(size.width - 20.dp.toPx(), 4.dp.toPx()), CornerRadius(2.dp.toPx()))
            }
            val bw = if (isHeld) 3.dp.toPx() else if (isPending) 2.dp.toPx() else 1.dp.toPx()
            val bc = if (isHeld) Mk2Colors.LedAmber else if (isPending) color else Mk2Colors.KeyBorder
            drawRoundRect(bc, Offset(bw / 2, bw / 2), Size(size.width - bw, size.height - bw), corner, style = Stroke(bw))
        }.padding(12.dp),
    ) {
        Text(
            (idx + 1).toString(), color = idColor, maxLines = 1, modifier = Modifier.align(Alignment.TopStart),
            style = chassisStyle(13.sp, spacing = 1.1.sp),
        )
        if (isHeld) {
            Text(
                "HELD", color = if (inverted) Mk2Colors.PadLabelText else Mk2Colors.LedAmber, maxLines = 1,
                modifier = Modifier.align(Alignment.TopEnd), style = chassisStyle(12.sp, spacing = 1.2.sp),
            )
        }
        Text(
            pad.name, color = textColor, maxLines = 1, overflow = TextOverflow.Ellipsis, textAlign = TextAlign.Center,
            modifier = Modifier.align(Alignment.Center).fillMaxWidth(), style = chassisStyle(24.sp, spacing = 0.6.sp),
        )
    }
}

// ---------------------------------------------------------------------------------------------
// Panel lateral
// ---------------------------------------------------------------------------------------------

@Composable
private fun SidePanel(ui: Mk2Ui, fx: BeatFxInfo, modifier: Modifier) {
    Lcd(ui.lcdTheme.palette, modifier, onBounds = ui::reportLcdBounds) {
        Column(Modifier.fillMaxSize()) {
            LcdTitleBar("== BEAT FX ==", fx.activeName)
            Column(
                Modifier.fillMaxSize().padding(horizontal = 10.dp, vertical = 8.dp),
                verticalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                Row(Modifier.fillMaxWidth().weight(1f), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                    Column(Modifier.weight(1f).fillMaxHeight(), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                        QuantChips(ui, fx)
                        LatchSwitch(ui, fx)
                        StatusLines(fx)
                    }
                    WetFader(ui, fx, Modifier.width(96.dp).fillMaxHeight())
                }
                CtlStrip(ui, fx, Modifier.fillMaxWidth().height(190.dp))
            }
        }
        LcdConfirmBand(ui)
    }
}

@Composable
private fun QuantChips(ui: Mk2Ui, fx: BeatFxInfo) {
    var pending by remember { mutableStateOf<Int?>(null) }
    LaunchedEffect(fx.quant) { pending = null }
    LaunchedEffect(pending) { if (pending != null) { delay(800); pending = null } }
    val shown = pending ?: fx.quant
    LcdText("QUANT", size = 26.sp)
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(4.dp)) {
        BeatFxDefaults.QUANT_LABELS.forEachIndexed { i, label ->
            LcdChoice(label, shown == i, { pending = i; ui.cmd { beatFxSetQuant(i) } }, Modifier.weight(1f), size = 22.sp)
        }
    }
}

@Composable
private fun LatchSwitch(ui: Mk2Ui, fx: BeatFxInfo) {
    var pending by remember { mutableStateOf<Boolean?>(null) }
    LaunchedEffect(fx.latch) { pending = null }
    LaunchedEffect(pending) { if (pending != null) { delay(800); pending = null } }
    val shown = pending ?: fx.latch
    LcdText("LATCH", size = 26.sp)
    LcdChoice(
        if (shown) "ON" else "OFF", shown, { val v = !shown; pending = v; ui.cmd { beatFxSetLatch(v) } },
        Modifier.fillMaxWidth(), size = 26.sp,
    )
}

@Composable
private fun StatusLines(fx: BeatFxInfo) {
    LcdText("FX: ${fx.activeName}", size = 24.sp, overflow = TextOverflow.Ellipsis)
    if (fx.pending >= 0) LcdText("SIGUE: ${fx.pad(fx.pending).name}", size = 24.sp, overflow = TextOverflow.Ellipsis)
}

/** Fader vertical de WET (0..1), absoluto, con el patrón de valor local de [DragControl]. */
@Composable
private fun WetFader(ui: Mk2Ui, fx: BeatFxInfo, modifier: Modifier) {
    val p = LocalLcdPalette.current
    Column(modifier, horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(4.dp)) {
        LcdText("WET", size = 26.sp)
        DragControl(
            value = fx.wet, vertical = true, absolute = true,
            onSend = { v -> ui.cmd { beatFxSetWet(v) } },
            modifier = Modifier.fillMaxWidth().weight(1f),
            defaultFrac = 1f,
        ) { v ->
            Box(
                Modifier.fillMaxSize().drawBehind {
                    val bw = 2.dp.toPx()
                    drawRect(p.ink, Offset(bw / 2, bw / 2), Size(size.width - bw, size.height - bw), style = Stroke(bw))
                    val h = (size.height - 2 * bw) * v.coerceIn(0f, 1f)
                    drawRect(p.ink, Offset(bw, size.height - bw - h), Size(size.width - 2 * bw, h))
                    for (i in 1..3) { // marcas al 25, 50 y 75 %
                        val y = size.height * i / 4f
                        drawLine(p.lit.copy(alpha = 0.55f), Offset(bw, y), Offset(size.width * 0.3f, y), strokeWidth = 1.dp.toPx())
                    }
                },
            )
        }
        LcdText(String.format(Locale.US, "%d%%", (fx.wet * 100f).roundToInt()), size = 26.sp)
    }
}

/**
 * Tira táctil horizontal grande. Manda `beatFxSetCtl(x, true)` al tocar y cada ~15 ms al mover, y `beatFxSetCtl(x, false)`
 * al soltar o al cancelarse el gesto. [BeatFxInfo.ctlLabel] dice qué controla con el efecto activo.
 */
@Composable
private fun CtlStrip(ui: Mk2Ui, fx: BeatFxInfo, modifier: Modifier) {
    val p = LocalLcdPalette.current
    val x = remember { mutableFloatStateOf(0.5f) }
    val touching = remember { mutableStateOf(false) }
    Column(modifier, verticalArrangement = Arrangement.spacedBy(2.dp)) {
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
            LcdText("STRIP: ${fx.ctlLabel}", size = 26.sp, overflow = TextOverflow.Ellipsis)
            LcdText(String.format(Locale.US, "%d%%", (x.floatValue * 100f).roundToInt()), size = 26.sp)
        }
        Box(
            Modifier
                .fillMaxWidth()
                .weight(1f)
                .drawBehind {
                    val bw = 2.dp.toPx()
                    val on = touching.value
                    if (on) drawRect(p.ink.copy(alpha = 0.18f), Offset(bw, bw), Size(size.width - 2 * bw, size.height - 2 * bw))
                    drawRect(p.ink, Offset(bw / 2, bw / 2), Size(size.width - bw, size.height - bw), style = Stroke(bw))
                    for (i in 1..9) { // regla de 10 divisiones
                        val gx = size.width * i / 10f
                        val len = if (i == 5) 18.dp.toPx() else 9.dp.toPx()
                        drawLine(p.ink.copy(alpha = 0.6f), Offset(gx, bw), Offset(gx, bw + len), strokeWidth = 1.dp.toPx())
                        drawLine(p.ink.copy(alpha = 0.6f), Offset(gx, size.height - bw), Offset(gx, size.height - bw - len), strokeWidth = 1.dp.toPx())
                    }
                    val mx = size.width * x.floatValue.coerceIn(0f, 1f)
                    drawLine(p.ink, Offset(mx, bw), Offset(mx, size.height - bw), strokeWidth = if (on) 8.dp.toPx() else 4.dp.toPx())
                }
                .pointerInput(Unit) {
                    awaitEachGesture {
                        val down = awaitFirstDown(requireUnconsumed = false)
                        down.consume()
                        fun fracOf(px: Float) = (px / size.width.coerceAtLeast(1)).coerceIn(0f, 1f)
                        var cur = fracOf(down.position.x)
                        x.floatValue = cur
                        touching.value = true
                        var lastAt = SystemClock.uptimeMillis()
                        val first = cur
                        ui.cmd { beatFxSetCtl(first, true) }
                        try {
                            while (true) {
                                val ev = awaitPointerEvent()
                                val ch = ev.changes.firstOrNull { it.id == down.id } ?: break
                                if (!ch.pressed) break
                                ch.consume()
                                cur = fracOf(ch.position.x)
                                x.floatValue = cur
                                val now = SystemClock.uptimeMillis()
                                if (now - lastAt >= CTL_MS) {
                                    lastAt = now
                                    val v = cur
                                    ui.cmd { beatFxSetCtl(v, true) }
                                }
                            }
                        } finally {
                            touching.value = false
                            val v = cur
                            ui.cmd { beatFxSetCtl(v, false) }
                        }
                    }
                },
        )
    }
}

private const val CTL_MS = 15L

// ---------------------------------------------------------------------------------------------
// Preview
// ---------------------------------------------------------------------------------------------

private fun beatFxPreviewUi(): Mk2Ui = previewUi().also {
    it.core = it.core.copy(beatFx = parseUiStatus(FakeData.beatFxStatusJson()).ui.beatFx)
}

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun BeatFxScreenPreview() {
    val ui = remember { beatFxPreviewUi() }
    PreviewChassis { BeatFxScreen(ui, Modifier.fillMaxSize().padding(16.dp)) }
}
