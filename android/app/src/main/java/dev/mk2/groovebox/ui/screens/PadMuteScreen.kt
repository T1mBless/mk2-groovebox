package dev.mk2.groovebox.ui.screens

import androidx.compose.foundation.background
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
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.getValue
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
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.tooling.preview.Preview
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.ui.components.Lcd
import dev.mk2.groovebox.ui.components.LcdConfirmBand
import dev.mk2.groovebox.ui.components.Led
import dev.mk2.groovebox.ui.components.LcdText
import dev.mk2.groovebox.ui.components.LcdTitleBar
import dev.mk2.groovebox.ui.components.padFamilyColor
import dev.mk2.groovebox.ui.state.FakeData
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.theme.Mk2Colors
import dev.mk2.groovebox.ui.theme.chassisStyle
import java.util.Locale

/**
 * PAD MUTE: rejilla 4x4 grande; tocar un pad lo silencia o lo activa (toggleSlotMute) sin que suene.
 * Los silenciados se ven apagados con una "M" y el LED apagado; los activos, con el LED de su familia.
 */
@Composable
fun PadMuteScreen(ui: Mk2Ui, modifier: Modifier = Modifier) {
    val bank = ui.bank
    val s = ui.core
    val muted = (0 until 16).count { s.isMuted(it) }
    Column(modifier, verticalArrangement = Arrangement.spacedBy(12.dp)) {
        Lcd(ui.lcdTheme.palette, Modifier.fillMaxWidth().height(130.dp)) {
            LcdTitleBar("PAD MUTE · BANCO ${'A' + bank}", String.format(Locale.US, "BAR %03d.%02d.000", s.bar, s.beat))
            Box(Modifier.fillMaxSize().padding(top = 34.dp), contentAlignment = Alignment.Center) {
                LcdText("TOCA UN PAD PARA SILENCIARLO · SILENCIADOS: $muted")
            }
            LcdConfirmBand(ui)
        }
        Column(
            Modifier
                .fillMaxWidth()
                .weight(1f)
                .drawBehind { drawRoundRect(Mk2Colors.Recess, Offset.Zero, size, CornerRadius(8.dp.toPx())) }
                .padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(14.dp),
        ) {
            PadRows.forEach { row ->
                Row(Modifier.weight(1f).fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(14.dp)) {
                    row.forEach { n ->
                        val idx = n - 1
                        val slot = bank * 16 + idx
                        MuteTile(
                            id = "${'A' + bank}${String.format(Locale.US, "%02d", n)}",
                            name = ui.names.getOrElse(idx) { "" },
                            muted = s.isMuted(idx),
                            onToggle = { ui.cmd { toggleSlotMute(slot) } },
                            modifier = Modifier.weight(1f).fillMaxHeight(),
                        )
                    }
                }
            }
        }
        TransportRow(ui)
    }
}

@Composable
private fun MuteTile(id: String, name: String, muted: Boolean, onToggle: () -> Unit, modifier: Modifier) {
    val toggle by rememberUpdatedState(onToggle)
    val family = remember(name) { if (name.isEmpty()) Mk2Colors.LedOff else padFamilyColor(name) }
    Box(
        modifier
            .drawBehind {
                val corner = CornerRadius(6.dp.toPx())
                if (!muted) drawRoundRect(Mk2Colors.KeyBorder, Offset(0f, 3.dp.toPx()), size, corner)
                val brush = if (muted) {
                    Brush.verticalGradient(listOf(Color(0xFF2E3136), Color(0xFF282B30)))
                } else {
                    Brush.verticalGradient(listOf(Mk2Colors.PadTop, Mk2Colors.PadBottom))
                }
                drawRoundRect(brush, Offset.Zero, size, corner)
                drawRoundRect(
                    Mk2Colors.KeyBorder, Offset(0.5.dp.toPx(), 0.5.dp.toPx()),
                    Size(size.width - 1.dp.toPx(), size.height - 1.dp.toPx()), corner, style = Stroke(1.dp.toPx()),
                )
            }
            .pointerInput(Unit) { detectTapGestures(onPress = { toggle() }) }
            .padding(10.dp),
    ) {
        Row(
            Modifier.fillMaxWidth().alpha(if (muted) 0.5f else 1f),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Text(id, color = Mk2Colors.PadId, maxLines = 1, style = chassisStyle(11.sp, spacing = 1.1.sp))
            Led(on = !muted && name.isNotEmpty(), color = family)
        }
        if (muted) {
            Text(
                "M", color = Mk2Colors.LedRed, modifier = Modifier.align(Alignment.Center),
                style = chassisStyle(54.sp, spacing = 0.sp),
            )
        }
        if (name.isNotEmpty()) {
            Text(
                name,
                color = Mk2Colors.PadLabelText,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
                style = chassisStyle(12.sp, spacing = 0.sp),
                modifier = Modifier
                    .align(Alignment.BottomStart)
                    .alpha(if (muted) 0.5f else 1f)
                    .background(Mk2Colors.PadLabelBg, RoundedCornerShape(2.dp))
                    .padding(horizontal = 6.dp, vertical = 1.dp),
            )
        }
    }
}

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun PadMutePreview() {
    val ui = remember { previewPageUi(FakeData.padMuteStatusJson) }
    PreviewChassis { PadMuteScreen(ui, Modifier.fillMaxSize()) }
}
