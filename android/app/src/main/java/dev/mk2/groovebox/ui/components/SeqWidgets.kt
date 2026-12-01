package dev.mk2.groovebox.ui.components

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.State
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.state.SeqInfo
import dev.mk2.groovebox.ui.theme.LocalLcdPalette
import dev.mk2.groovebox.ui.theme.Vt323
import kotlinx.coroutines.delay
import java.util.Locale
import kotlin.math.roundToInt

/**
 * Piezas comunes de las pantallas del secuenciador (SEQ, NEXT SEQ, SONG y la fila STEP): bloque `seq` derivado,
 * carga de eventos por revisión, parpadeo, modal dentro del LCD, chips de secuencia y los diálogos COPIAR, LIMPIAR
 * y EXPORTAR.
 */

/** Bloque `seq` del estado: el sondeo (33 ms) solo recompone si cambia su contenido (el cabezal va aparte). */
@Composable
fun rememberSeq(ui: Mk2Ui): State<SeqInfo?> = remember(ui) { derivedStateOf { ui.core.seq } }

/** Pide los eventos de la secuencia activa solo cuando cambia su revisión (o la secuencia, o su longitud). */
@Composable
fun SeqEventsEffect(ui: Mk2Ui, seq: SeqInfo?) {
    val key = seq?.let { "${it.current}|${it.revision}|${it.loopTicks}" }
    LaunchedEffect(ui, key) { if (seq != null) ui.loadSeqEvents(seq) }
}

/** true/false alternándose cada ~400 ms mientras [enabled]; solo recompone al que lo lee, dos veces por segundo. */
@Composable
fun rememberBlinkFlag(enabled: Boolean): Boolean {
    var on by remember { mutableStateOf(true) }
    LaunchedEffect(enabled) {
        on = true
        while (enabled) {
            delay(400)
            on = !on
        }
    }
    return on
}

/**
 * Barra de título del LCD del secuenciador: [left] a la izquierda; a la derecha [extra] y, con [seq], "BAR n/total Tnnnnn"
 * con el cabezal en vivo. Solo el pequeño [TickReadout] lee `ui.seqTick`, así que solo él se recompone con el sondeo.
 */
@Composable
fun SeqTitleBar(ui: Mk2Ui, left: String, seq: SeqInfo?, extra: String = "") {
    val p = LocalLcdPalette.current
    val style = TextStyle(fontFamily = Vt323, fontSize = 28.sp, lineHeight = 30.sp, color = p.lit)
    Row(
        Modifier.fillMaxWidth().height(34.dp).background(p.ink).padding(horizontal = 12.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.SpaceBetween,
    ) {
        Text(left, maxLines = 1, softWrap = false, style = style)
        Row(horizontalArrangement = Arrangement.spacedBy(20.dp)) {
            if (extra.isNotEmpty()) Text(extra, maxLines = 1, softWrap = false, style = style)
            if (seq != null) TickReadout(ui, seq, style)
        }
    }
}

@Composable
private fun TickReadout(ui: Mk2Ui, seq: SeqInfo, style: TextStyle) {
    val t = ui.seqTick.intValue
    val bar = (t / seq.barTicks + 1).coerceIn(1, seq.bars)
    Text(String.format(Locale.US, "BAR %d/%d  T%05d", bar, seq.bars, t), maxLines = 1, softWrap = false, style = style)
}

/** "m:ss" de una duración en segundos. */
fun fmtDuration(sec: Double): String {
    val s = sec.roundToInt().coerceAtLeast(0)
    return String.format(Locale.US, "%d:%02d", s / 60, s % 60)
}

/**
 * Modal dentro del LCD: velo sobre todo el contenido, panel con borde de tinta centrado. Tocar fuera o Atrás cierra.
 * Va dentro del `BoxScope` del [dev.mk2.groovebox.ui.components.Lcd].
 */
@Composable
fun LcdModal(onClose: () -> Unit, modifier: Modifier = Modifier, content: @Composable ColumnScope.() -> Unit) {
    val p = LocalLcdPalette.current
    val close by rememberUpdatedState(onClose)
    BackHandler { close() }
    Box(
        Modifier
            .fillMaxSize()
            .background(p.ink.copy(alpha = 0.4f))
            .pointerInput(Unit) { detectTapGestures { close() } },
        contentAlignment = Alignment.Center,
    ) {
        Column(
            modifier
                .widthIn(max = 640.dp)
                .fillMaxWidth(0.9f)
                .background(p.bgTop)
                .border(2.dp, p.ink)
                .pointerInput(Unit) { detectTapGestures { } }
                .padding(10.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp),
            content = content,
        )
    }
}

/**
 * Chip de secuencia "01".."16": la actual en vídeo inverso, la siguiente (en cola) parpadeando y "*" si tiene contenido.
 * Actúa al pulsar.
 */
@Composable
fun SeqChip(
    index: Int,
    seq: SeqInfo,
    onPick: (Int) -> Unit,
    modifier: Modifier = Modifier,
) {
    val queued = seq.queued && seq.next == index
    val blink = rememberBlinkFlag(queued)
    val selected = index == seq.current || (queued && blink)
    val pick by rememberUpdatedState(onPick)
    val p = LocalLcdPalette.current
    Box(
        modifier
            .height(44.dp)
            .border(2.dp, p.ink)
            .then(if (selected) Modifier.background(p.ink) else Modifier)
            .pointerInput(index) { detectTapGestures(onPress = { pick(index) }) },
        contentAlignment = Alignment.Center,
    ) {
        LcdText(String.format(Locale.US, "%02d", index + 1) + if (seq.isUsed(index)) "*" else "", inverse = selected, size = 24.sp)
    }
}

// ---------------------------------------------------------------------------------------------
// Diálogos
// ---------------------------------------------------------------------------------------------

/** COPIAR A…: elige la secuencia de destino (4x4) y confirma. Avisa si el destino tiene contenido. */
@Composable
fun SeqCopyDialog(ui: Mk2Ui, seq: SeqInfo, onClose: () -> Unit) {
    var dst by remember { mutableIntStateOf(-1) }
    LcdModal(onClose) {
        LcdText("COPIAR SEQ ${String.format(Locale.US, "%02d", seq.current + 1)} A...", size = 28.sp)
        for (r in 0 until 4) {
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                for (c in 0 until 4) {
                    val i = r * 4 + c
                    LcdChoice(
                        String.format(Locale.US, "%02d", i + 1), dst == i, { if (i != seq.current) dst = i },
                        Modifier.weight(1f), marked = seq.isUsed(i),
                    )
                }
            }
        }
        LcdText(
            when {
                dst < 0 -> "ELIGE EL DESTINO  (* = TIENE CONTENIDO)"
                seq.isUsed(dst) -> "SE SOBRESCRIBE LA SEQ ${String.format(Locale.US, "%02d", dst + 1)}"
                else -> "DESTINO: SEQ ${String.format(Locale.US, "%02d", dst + 1)}"
            },
            size = 22.sp,
        )
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            LcdButton("COPIAR", {
                val s = seq.current
                val d = dst
                ui.cmd { seqCopy(s, d) }
                onClose()
            }, Modifier.weight(1f), enabled = dst >= 0)
            LcdButton("CANCELAR", onClose, Modifier.weight(1f))
        }
    }
}

/** LIMPIAR con confirmación (la secuencia activa). */
@Composable
fun SeqClearDialog(ui: Mk2Ui, seq: SeqInfo, onClose: () -> Unit) {
    LcdModal(onClose) {
        LcdText("¿LIMPIAR LA SEQ ${String.format(Locale.US, "%02d", seq.current + 1)}?", size = 30.sp)
        LcdText("SE BORRAN TODOS SUS EVENTOS", size = 22.sp)
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            LcdButton("LIMPIAR", {
                val s = seq.current
                ui.cmd { seqClear(s) }
                onClose()
            }, Modifier.weight(1f))
            LcdButton("CANCELAR", onClose, Modifier.weight(1f))
        }
    }
}

/**
 * EXPORTAR WAV: la secuencia activa repetida N loops, o la song. Muestra el progreso (`exportProgress`) y, al terminar,
 * la ruta (`exportPath`). [songOnly] fija la song (la pantalla SONG).
 */
@Composable
fun SeqExportDialog(ui: Mk2Ui, seq: SeqInfo, onClose: () -> Unit, songOnly: Boolean = false) {
    var what by remember { mutableStateOf(if (songOnly) "song" else "seq") }
    var loops by remember { mutableIntStateOf(1) }
    val busy = seq.exporting
    LcdModal({ if (!busy) onClose() }) {
        LcdText("- EXPORTAR WAV -", size = 28.sp)
        if (!songOnly) {
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                LcdChoice("SEQ ${String.format(Locale.US, "%02d", seq.current + 1)}", what == "seq", { if (!busy) what = "seq" }, Modifier.weight(1f))
                LcdChoice("SONG", what == "song", { if (!busy) what = "song" }, Modifier.weight(1f))
            }
        }
        if (what == "seq") {
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp), verticalAlignment = Alignment.CenterVertically) {
                LcdText("LOOPS:", Modifier.padding(end = 4.dp), size = 24.sp)
                listOf(1, 2, 4, 8).forEach { n -> LcdChoice("x$n", loops == n, { if (!busy) loops = n }, Modifier.weight(1f)) }
            }
        } else {
            LcdText("TODA LA SONG, UNA VEZ", size = 22.sp)
        }
        if (busy) {
            LcdText("EXPORTANDO ${(seq.exportProgress * 100).roundToInt()}%", size = 26.sp)
            LcdProgress({ seq.exportProgress }, Modifier.fillMaxWidth().height(14.dp))
        } else if (seq.exportPath.isNotEmpty()) {
            LcdText("ÚLTIMO ARCHIVO:", size = 20.sp)
            LcdText(seq.exportPath, Modifier.fillMaxWidth(), size = 20.sp, overflow = TextOverflow.Ellipsis)
        }
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            LcdButton("EXPORTAR", {
                val w = what
                val l = if (w == "song") 1 else loops
                ui.cmd { exportWav(w, l) }
            }, Modifier.weight(1f), enabled = !busy)
            LcdButton("CERRAR", onClose, Modifier.weight(1f), enabled = !busy)
        }
    }
}
