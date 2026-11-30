package dev.mk2.groovebox.ui.components

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.theme.LocalLcdPalette

/**
 * Menú de 16 LEVELS (pulsación larga de F4): tipo (VEL / TUNE / FILTER / DECAY), escala, tónica y octava.
 * Cada elemento se aplica al tocarlo y el menú sigue abierto para probar los pads; el toque fuera lo cierra.
 * Lo elegido llega del núcleo (statusJson), igual que en el MK2.
 */
@Composable
fun BoxScope.Levels16Menu(ui: Mk2Ui, onClose: () -> Unit) {
    val p = LocalLcdPalette.current
    val s = ui.core
    Box(
        Modifier.fillMaxSize().pointerInput(Unit) { detectTapGestures { onClose() } },
        contentAlignment = Alignment.Center,
    ) {
        Column(
            Modifier
                .background(p.bgTop)
                .border(2.dp, p.ink)
                .pointerInput(Unit) { detectTapGestures { } }
                .padding(10.dp),
            verticalArrangement = Arrangement.spacedBy(4.dp),
        ) {
            LcdText("- 16 LEVELS -", size = 26.sp)
            Row(horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                Mk2Ui.LEVELS16_TYPES.forEach { t ->
                    Chip(t.uppercase(), 118.dp, s.levels16Type == t) { ui.setLevels16Type(t) }
                }
            }
            LcdText("ESCALA", size = 22.sp)
            Mk2Ui.SCALES.chunked(5).forEach { rowItems ->
                Row(horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                    rowItems.forEach { (id, name) -> Chip(name, 118.dp, s.scale == id) { ui.setScale(id) } }
                }
            }
            LcdText("TONICA", size = 22.sp)
            Row(horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                Mk2Ui.ROOT_NAMES.forEachIndexed { i, n -> Chip(n, 46.dp, s.root == i) { ui.setRoot(i) } }
            }
            LcdText("OCTAVA", size = 22.sp)
            Row(horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                (-2..2).forEach { o ->
                    Chip(if (o == 0) "0" else String.format(java.util.Locale.US, "%+d", o), 70.dp, s.oct == o) { ui.setOct(o) }
                }
            }
        }
    }
}

@Composable
private fun Chip(text: String, width: Dp, selected: Boolean, onTap: () -> Unit) {
    Box(
        Modifier
            .width(width)
            .height(32.dp)
            .pointerInput(text, selected) { detectTapGestures { onTap() } },
        contentAlignment = Alignment.Center,
    ) {
        LcdText(text, inverse = selected, size = 24.sp)
    }
}
