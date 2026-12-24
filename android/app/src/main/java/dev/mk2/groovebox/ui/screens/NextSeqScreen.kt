package dev.mk2.groovebox.ui.screens

import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.detectTapGestures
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
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.tooling.preview.Preview
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.ui.components.Lcd
import dev.mk2.groovebox.ui.components.LcdConfirmBand
import dev.mk2.groovebox.ui.components.LcdProgress
import dev.mk2.groovebox.ui.components.LcdText
import dev.mk2.groovebox.ui.components.SeqTitleBar
import dev.mk2.groovebox.ui.components.LcdChoice
import dev.mk2.groovebox.ui.components.rememberBlinkFlag
import dev.mk2.groovebox.ui.components.rememberSeq
import dev.mk2.groovebox.ui.state.FakeData
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.state.SeqInfo
import dev.mk2.groovebox.ui.theme.Mk2Colors
import dev.mk2.groovebox.ui.theme.chassisStyle
import java.util.Locale

/**
 * Pantalla NEXT SEQ (modo "nextseq"): el LCD muestra "ACTUAL 02 · NEXT 05" y una barra con la posición en el loop;
 * debajo, las 16 secuencias como botones grandes 4x4 (con la misma disposición que los pads del MK2: la 1 abajo a la
 * izquierda). Tocar uno llama a `seqSelect` al pulsar: con el transporte en marcha queda en cola como NEXT (parpadea).
 */
@Composable
fun NextSeqScreen(ui: Mk2Ui, modifier: Modifier = Modifier) {
    val seq = rememberSeq(ui).value
    Column(modifier, verticalArrangement = Arrangement.spacedBy(12.dp)) {
        Lcd(ui.lcdTheme.palette, Modifier.fillMaxWidth().height(176.dp), onBounds = ui::reportLcdBounds) {
            SeqTitleBar(ui, "== NEXT SEQ ==", seq)
            Column(
                Modifier.fillMaxSize().padding(start = 14.dp, top = 46.dp, end = 14.dp, bottom = 12.dp),
                verticalArrangement = Arrangement.spacedBy(10.dp),
            ) {
                if (seq == null) {
                    LcdText("SECUENCIADOR NO DISPONIBLE", size = 36.sp)
                } else {
                    val next = if (seq.queued) String.format(Locale.US, "%02d", seq.next + 1) else "--"
                    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                        LcdText(
                            String.format(Locale.US, "ACTUAL %02d · NEXT %s", seq.current + 1, next),
                            Modifier.weight(1f), size = 48.sp,
                        )
                        LcdChoice("BIFURCAR", false, { ui.cmd { seqFork() } }, Modifier.width(180.dp), size = 28.sp)
                    }
                    // Posición en el loop (se lee al dibujar: no recompone).
                    LcdProgress(
                        { if (seq.loopTicks > 0) ui.seqTick.intValue / seq.loopTicks.toFloat() else 0f },
                        Modifier.fillMaxWidth().height(14.dp),
                    )
                }
            }
            LcdConfirmBand(ui)
        }
        Column(Modifier.weight(1f).fillMaxWidth(), verticalArrangement = Arrangement.spacedBy(10.dp)) {
            PadRows.forEach { row ->
                Row(Modifier.weight(1f).fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                    row.forEach { n ->
                        SeqBigPad(ui, seq, n - 1, Modifier.weight(1f).fillMaxHeight())
                    }
                }
            }
        }
        TransportRow(ui)
    }
}

/** Botón grande de una secuencia: número, nombre y estado (ACTUAL, NEXT parpadeando, con contenido o vacía). */
@Composable
private fun SeqBigPad(ui: Mk2Ui, seq: SeqInfo?, index: Int, modifier: Modifier) {
    val current = seq != null && seq.current == index
    val queued = seq != null && seq.queued && seq.next == index
    val used = seq?.isUsed(index) == true
    val blink = rememberBlinkFlag(queued)
    val haptic = LocalHapticFeedback.current
    val select by rememberUpdatedState { ui.cmd { seqSelect(index) } }
    val ring = when {
        current -> Mk2Colors.LedGreen
        queued && blink -> Mk2Colors.LedAmber
        else -> null
    }
    Box(
        modifier
            .drawBehind {
                val corner = CornerRadius(6.dp.toPx())
                val hit = current || used
                drawRoundRect(Mk2Colors.KeyBorder, Offset(0f, 3.dp.toPx()), size, corner)
                drawRoundRect(
                    Brush.verticalGradient(listOf(if (hit) Mk2Colors.PadHitTop else Mk2Colors.PadTop, if (hit) Mk2Colors.PadHitBottom else Mk2Colors.PadBottom)),
                    Offset.Zero, Size(size.width, size.height - 3.dp.toPx()), corner,
                )
                if (ring != null) {
                    drawRoundRect(
                        ring, Offset(1.5.dp.toPx(), 1.5.dp.toPx()), Size(size.width - 3.dp.toPx(), size.height - 6.dp.toPx()),
                        corner, style = Stroke(3.dp.toPx()),
                    )
                }
            }
            .pointerInput(index) {
                detectTapGestures(onPress = {
                    haptic.performHapticFeedback(HapticFeedbackType.VirtualKey)
                    select()
                })
            }
            .padding(10.dp),
        contentAlignment = Alignment.Center,
    ) {
        Column(horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(2.dp)) {
            Text(
                String.format(Locale.US, "%02d", index + 1),
                color = if (used || current) Mk2Colors.TextBright else Mk2Colors.TextDim,
                style = chassisStyle(34.sp, spacing = 1.sp),
            )
            Text(
                if (used) (seq?.label(index) ?: "") else "VACÍA",
                color = if (used) Mk2Colors.Text else Mk2Colors.TextDim,
                maxLines = 1, overflow = TextOverflow.Ellipsis, textAlign = TextAlign.Center,
                style = chassisStyle(14.sp, spacing = 1.2.sp),
            )
            Text(
                when {
                    current -> "ACTUAL"
                    queued -> "EN COLA"
                    used -> "${seq.lengthOf(index)} COMP"
                    else -> ""
                },
                color = when { current -> Mk2Colors.LedGreen; queued -> Mk2Colors.LedAmber; else -> Mk2Colors.TextDim },
                style = chassisStyle(12.sp, spacing = 1.4.sp),
            )
        }
    }
}

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun NextSeqScreenPreview() {
    val ui = remember { previewSeqUi(FakeData.seqStatusJson("nextseq")) }
    PreviewChassis { NextSeqScreen(ui, Modifier.fillMaxSize()) }
}
