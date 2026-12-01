package dev.mk2.groovebox.ui.components

import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.theme.LcdTheme

/**
 * Menú pequeño (mantener pulsado el LCD) para elegir la paleta (también la cambia en el LCD del MK2) y los
 * ajustes de velocity; lo cierra MenuLayer (scrim, CERRAR, Atrás). Solo el contenido.
 */
@Composable
fun PaletteMenu(ui: Mk2Ui) {
    val onClose = ui::closeMenus
    var confirmClear by remember { mutableStateOf(false) }
    run {
        Column(Modifier.padding(4.dp)) {
            LcdText("- PALETA -", size = 26.sp)
            LcdTheme.entries.forEach { t ->
                Box(
                    Modifier
                        .width(180.dp)
                        .height(34.dp)
                        .pointerInput(t) { detectTapGestures { ui.chooseLcdTheme(t); onClose() } },
                    contentAlignment = Alignment.CenterStart,
                ) {
                    LcdText((if (t == ui.lcdTheme) "> " else "  ") + t.label, inverse = t == ui.lcdTheme)
                }
            }
            Box(
                Modifier
                    .width(260.dp)
                    .height(44.dp)
                    .pointerInput(Unit) { detectTapGestures { ui.cycleVelocityMode() } },
                contentAlignment = Alignment.CenterStart,
            ) { LcdText("VELOCITY: ${ui.velocityMode.label}") }
            Box(
                Modifier
                    .width(260.dp)
                    .height(40.dp)
                    .pointerInput(Unit) { detectTapGestures { ui.cyclePeakWindow() } },
                contentAlignment = Alignment.CenterStart,
            ) { LcdText("VENTANA: ${ui.peakWindowMs} ms") }
            Box(
                Modifier
                    .width(260.dp)
                    .height(40.dp)
                    .pointerInput(Unit) { detectTapGestures { ui.toggleLogTouches() } },
                contentAlignment = Alignment.CenterStart,
            ) { LcdText("LOG TOQUES: ${if (ui.logTouches) "ON" else "OFF"}") }
            Box(
                Modifier
                    .width(300.dp)
                    .height(44.dp)
                    .pointerInput(Unit) { detectTapGestures { ui.openSaveDialog() } },
                contentAlignment = Alignment.CenterStart,
            ) { LcdText("GUARDAR PROYECTO…") }
            Box(
                Modifier
                    .width(300.dp)
                    .height(44.dp)
                    .pointerInput(Unit) { detectTapGestures { ui.requestNewProject() } },
                contentAlignment = Alignment.CenterStart,
            ) { LcdText("NUEVO PROYECTO…") }
            Box(
                Modifier
                    .width(300.dp)
                    .height(44.dp)
                    .pointerInput(Unit) { detectTapGestures { ui.openAbout() } },
                contentAlignment = Alignment.CenterStart,
            ) { LcdText("ACERCA DE…") }
            Box(
                Modifier
                    .width(300.dp)
                    .height(40.dp)
                    .pointerInput(Unit) {
                        detectTapGestures {
                            if (confirmClear) { ui.clearSequence(); onClose() } else confirmClear = true
                        }
                    },
                contentAlignment = Alignment.CenterStart,
            ) { LcdText(if (confirmClear) "¿SEGURO? TOCA OTRA VEZ" else "BORRAR SECUENCIA", inverse = confirmClear) }
        }
    }
}
