package dev.mk2.groovebox.ui.screens

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.drawText
import androidx.compose.ui.text.rememberTextMeasurer
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.ui.components.SeqEventsEffect
import dev.mk2.groovebox.ui.components.padFamilyColor
import dev.mk2.groovebox.ui.components.rememberSeq
import dev.mk2.groovebox.ui.components.slotLabel
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.theme.Mk2Colors
import dev.mk2.groovebox.ui.theme.chassisStyle
import kotlinx.coroutines.delay
import java.util.Locale
import kotlin.math.max

/**
 * Fila de 16 pasos de la página STEP (modo "step"), bajo el LCD genérico: son los pasos del pad `stepPad` en la "página"
 * `stepBar` (16 pasos de la rejilla `stepGrid`, es decir, un compás en 1/16), leídos de la caché de eventos por
 * revisión. Tocar un paso hace `eventAdd` (vel 100, dur 1 paso) o `eventRemove` en su tick, como los pads del MK2 en
 * esa página. Lo tocado se ve al instante hasta que llegan los eventos nuevos. El cabezal se dibuja leyendo `ui.seqTick`.
 */
@Composable
fun StepRow(ui: Mk2Ui, modifier: Modifier = Modifier) {
    val seq = rememberSeq(ui).value ?: return
    SeqEventsEffect(ui, seq)
    val events = ui.seqEvents
    val slot = if (seq.stepPad >= 0) seq.stepPad else ui.effectiveSlot
    val stepTicks = seq.stepTicks(seq.stepGrid)
    val base = seq.stepBar * 16 * stepTicks
    val limit = if (seq.loopTicks > 0) seq.loopTicks else seq.barTicks
    val color = padFamilyColor(ui.nameOf(slot))
    val vels = remember(events, slot, base, stepTicks) {
        val v = IntArray(16)
        var k = 0
        while (k + 6 < events.size) {
            val t = events[k]
            if (events[k + 1] == slot && t >= base && t < base + 16 * stepTicks) {
                val i = (t - base) / stepTicks
                v[i] = max(v[i], events[k + 2].coerceIn(1, 127))
            }
            k += 7
        }
        v
    }
    val pending = remember { mutableStateMapOf<Int, Int>() }
    LaunchedEffect(events, slot, base) { pending.clear() }
    LaunchedEffect(pending.size) { if (pending.isNotEmpty()) { delay(1200); pending.clear() } }

    val haptic = LocalHapticFeedback.current
    val measurer = rememberTextMeasurer()
    val numStyle = remember { chassisStyle(13.sp, spacing = 1.sp).copy(color = Mk2Colors.PadId) }
    val numbers = remember(numStyle, seq.stepBar) { List(16) { measurer.measure("${seq.stepBar * 16 + it + 1}", numStyle) } }
    val cur = rememberUpdatedState(Triple(events, vels, Triple(slot, base, stepTicks)))
    val lim = rememberUpdatedState(limit)

    Column(modifier, verticalArrangement = Arrangement.spacedBy(4.dp)) {
        Text(
            String.format(Locale.US, "STEP · %s %s · PASOS %d-%d", slotLabel(slot), ui.nameOf(slot), seq.stepBar * 16 + 1, seq.stepBar * 16 + 16),
            color = Mk2Colors.TextDim, maxLines = 1, style = chassisStyle(11.sp, spacing = 1.5.sp),
        )
        Canvas(
            Modifier
                .fillMaxWidth()
                .height(64.dp)
                .pointerInput(Unit) {
                    detectTapGestures(onPress = { off ->
                        val i = (off.x / (size.width / 16f)).toInt().coerceIn(0, 15)
                        val (ev, v, info) = cur.value
                        val (sl, b, st) = info
                        val t = b + i * st
                        if (t >= lim.value) return@detectTapGestures
                        haptic.performHapticFeedback(HapticFeedbackType.VirtualKey)
                        if ((pending[i] ?: v[i]) > 0) {
                            val ticks = cellTicks(ev, sl, t, st).let { if (it.isEmpty()) intArrayOf(t) else it }
                            ui.cmd { for (x in ticks) eventRemove(sl, x) }
                            pending[i] = 0
                        } else {
                            ui.cmd { eventAdd(sl, t, DEFAULT_VEL, st) }
                            pending[i] = DEFAULT_VEL
                        }
                    })
                },
        ) {
            val gapGroup = 10.dp.toPx()
            val gap = 4.dp.toPx()
            val cw = (size.width - 3 * gapGroup - 12 * gap) / 16f
            val corner = CornerRadius(4.dp.toPx())
            val tick = ui.seqTick.intValue // leído al dibujar: no recompone
            val head = if (tick >= base && tick < base + 16 * stepTicks) (tick - base) / stepTicks else -1
            for (i in 0 until 16) {
                val x = i * (cw + gap) + (i / 4) * (gapGroup - gap)
                val enabled = base + i * stepTicks < limit
                val v = pending[i] ?: vels[i]
                val on = v > 0 && enabled
                val top = if (on) color else Mk2Colors.PadTop
                val bottom = if (on) color.copy(alpha = 0.7f) else Mk2Colors.PadBottom
                drawRoundRect(Mk2Colors.KeyBorder, Offset(x, 3.dp.toPx()), Size(cw, size.height - 3.dp.toPx()), corner)
                drawRoundRect(
                    Brush.verticalGradient(listOf(top, bottom)),
                    Offset(x, 0f), Size(cw, size.height - 3.dp.toPx()), corner,
                    alpha = if (enabled) 1f else 0.4f,
                )
                if (on) {
                    // La velocity como barra inferior de la tecla.
                    val h = (v / 127f).coerceIn(0.08f, 1f) * (size.height - 3.dp.toPx())
                    drawRoundRect(
                        Color.Black.copy(alpha = 0.35f), Offset(x + cw - 5.dp.toPx(), size.height - 3.dp.toPx() - h),
                        Size(3.dp.toPx(), h), CornerRadius(1.5.dp.toPx()),
                    )
                }
                if (i == head) {
                    drawRoundRect(
                        Color.White, Offset(x, 0f), Size(cw, size.height - 3.dp.toPx()), corner, style = Stroke(3.dp.toPx()),
                    )
                }
                val n = numbers[i]
                drawText(n, topLeft = Offset(x + 6.dp.toPx(), 5.dp.toPx()), color = if (on) Color.Black.copy(alpha = 0.7f) else Mk2Colors.PadId)
            }
        }
    }
}
