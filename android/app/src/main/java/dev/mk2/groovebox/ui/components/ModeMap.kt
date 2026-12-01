package dev.mk2.groovebox.ui.components

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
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
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.ui.theme.LcdPalette
import dev.mk2.groovebox.ui.theme.LocalLcdPalette

/** Un modo del núcleo: [id] es el que entiende `setMode`; [pad] es su pad (1..16) en el menú MODE del MK2. */
data class ModeEntry(val pad: Int, val id: String, val label: String)

/** Las 16 opciones del mapa de modos (MODE + pad en el MK2). */
val ModeEntries = listOf(
    ModeEntry(13, "machine", "MACHINE"),
    ModeEntry(1, "main", "MAIN"),
    ModeEntry(2, "sample", "SAMPLE EDIT"),
    ModeEntry(3, "recin", "REC IN"),
    ModeEntry(4, "browse", "BROWSE"),
    ModeEntry(5, "program", "PROGRAM"),
    ModeEntry(6, "seq", "SEQ EDIT"),
    ModeEntry(7, "step", "STEP SEQ"),
    ModeEntry(8, "song", "SONG"),
    ModeEntry(9, "mixer", "MIXER"),
    ModeEntry(10, "padmute", "PAD MUTE"),
    ModeEntry(11, "trackmute", "TRACK MUTE"),
    ModeEntry(12, "nextseq", "NEXT SEQ"),
    ModeEntry(14, "fx", "FX"),
    ModeEntry(15, "beatfx", "BEAT FX"),
    ModeEntry(16, "settings", "AJUSTES"),
)

fun modeLabel(id: String): String = ModeEntries.firstOrNull { it.id == id }?.label ?: id.uppercase()

/** Filas del mapa como en la cuadrícula de pads del MK2: la de arriba es 13..16 y la de abajo 1..4. */
private val MapRows = listOf(listOf(13, 14, 15, 16), listOf(9, 10, 11, 12), listOf(5, 6, 7, 8), listOf(1, 2, 3, 4))

/**
 * Mapa de modos 4x4 como superposición sobre el cuerpo. Tocar una opción llama a [onPick]. Con [onClose] != null (abierto desde la tecla MODOS) se cierra
 * con CERRAR, tocando fuera (scrim a pantalla completa) o con Atrás; con null (abierto por `modeMenu` del MK2,
 * que se cierra al soltar MODE) no hay cierre local. Es un modal a pantalla completa: la fila de etiquetas F
 * queda atenuada bajo el scrim, sin interacción.
 * [current] es el id del modo actual (vídeo inverso).
 */
@Composable
fun ModeMapOverlay(
    palette: LcdPalette,
    current: String?,
    onPick: (String) -> Unit,
    onClose: (() -> Unit)?,
    modifier: Modifier = Modifier,
) {
    val pick by rememberUpdatedState(onPick)
    BackHandler(enabled = onClose != null) { onClose?.invoke() }
    Box(
        modifier
            .fillMaxSize()
            .background(Color(0xB3000000))
            .pointerInput(onClose) { detectTapGestures { onClose?.invoke() } },
        contentAlignment = Alignment.Center,
    ) {
        Lcd(
            palette,
            Modifier
                .width(680.dp)
                .height(500.dp)
                .pointerInput(Unit) { detectTapGestures { } },
        ) {
            LcdTitleBar("==== MODOS ====", "MODE + PAD")
            Column(
                Modifier.fillMaxSize().padding(start = 10.dp, end = 10.dp, top = 44.dp, bottom = if (onClose != null) 64.dp else 10.dp),
                verticalArrangement = Arrangement.spacedBy(6.dp),
            ) {
                MapRows.forEach { row ->
                    Row(Modifier.weight(1f).fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                        row.forEach { pad ->
                            val e = ModeEntries.firstOrNull { it.pad == pad }
                            ModeCell(pad, e, e != null && e.id == current, Modifier.weight(1f).fillMaxHeight()) {
                                e?.let { pick(it.id) }
                            }
                        }
                    }
                }
            }
            if (onClose != null) {
                MenuCloseRow(onClose, Modifier.align(Alignment.BottomCenter).padding(start = 10.dp, end = 10.dp, bottom = 8.dp))
            }
        }
    }
}

@Composable
private fun ModeCell(pad: Int, e: ModeEntry?, on: Boolean, modifier: Modifier, onTap: () -> Unit) {
    val p = LocalLcdPalette.current
    Box(
        modifier
            .alpha(if (e == null) 0.35f else 1f)
            .then(if (on) Modifier.background(p.ink) else Modifier.border(2.dp, p.ink))
            .pointerInput(e) { if (e != null) detectTapGestures(onPress = { onTap() }) },
        contentAlignment = Alignment.Center,
    ) {
        Column(horizontalAlignment = Alignment.CenterHorizontally) {
            LcdText(pad.toString(), size = 20.sp, inverse = on)
            if (e != null) LcdText(e.label, size = 24.sp, inverse = on)
        }
    }
}
