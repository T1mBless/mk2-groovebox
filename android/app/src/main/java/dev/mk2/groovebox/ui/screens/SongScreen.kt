package dev.mk2.groovebox.ui.screens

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
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.tooling.preview.Preview
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.ui.components.Lcd
import dev.mk2.groovebox.ui.components.LcdChoice
import dev.mk2.groovebox.ui.components.LcdConfirmBand
import dev.mk2.groovebox.ui.components.LcdText
import dev.mk2.groovebox.ui.components.SeqExportDialog
import dev.mk2.groovebox.ui.components.SeqTitleBar
import dev.mk2.groovebox.ui.components.fmtDuration
import dev.mk2.groovebox.ui.components.rememberSeq
import dev.mk2.groovebox.ui.state.FakeData
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.state.SeqInfo
import dev.mk2.groovebox.ui.theme.LocalLcdPalette
import java.util.Locale

private const val MAX_REPS = 99

/** Duración estimada de la song en segundos: suma de (compases de la secuencia x 4 tiempos x reps) al [bpm]. */
internal fun songSeconds(seq: SeqInfo, bpm: Double): Double {
    if (bpm <= 0.0) return 0.0
    val bars = seq.song.sumOf { seq.lengthOf(it.seq).toLong() * it.reps }
    return bars * 4 * 60.0 / bpm
}

/**
 * Pantalla SONG (modo "song"): lista de pasos (secuencia x repeticiones) con el paso que suena resaltado (`songPos`,
 * con `songRep`), edición del paso elegido (seq y reps), añadir / insertar / borrar, SONG MODE y LOOP, EXPORTAR SONG y la
 * duración total estimada (suma de longitudes x reps al BPM actual).
 */
@Composable
fun SongScreen(ui: Mk2Ui, modifier: Modifier = Modifier) {
    val seq = rememberSeq(ui).value
    val bpm by remember(ui) { derivedStateOf { ui.core.bpm } }
    var sel by rememberSaveable { mutableIntStateOf(0) }
    var exportOpen by remember { mutableStateOf(false) }
    Column(modifier, verticalArrangement = Arrangement.spacedBy(12.dp)) {
        Lcd(ui.lcdTheme.palette, Modifier.fillMaxWidth().weight(1f), onBounds = ui::reportLcdBounds) {
            if (seq == null) {
                Column(Modifier.fillMaxSize()) {
                    SeqTitleBar(ui, "== SONG ==", null)
                    Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
                        LcdText("SECUENCIADOR NO DISPONIBLE", size = 36.sp)
                    }
                }
            } else {
                val n = seq.song.size
                val selIdx = if (n == 0) -1 else sel.coerceIn(0, n - 1)
                Column(Modifier.fillMaxSize()) {
                    SeqTitleBar(ui, "== SONG ==", seq, extra = if (seq.songMode) "SONG ON" else "SONG OFF")
                    Row(
                        Modifier.weight(1f).fillMaxWidth().padding(start = 10.dp, top = 8.dp, end = 10.dp, bottom = 8.dp),
                        horizontalArrangement = Arrangement.spacedBy(14.dp),
                    ) {
                        StepList(seq, selIdx, { sel = it }, Modifier.weight(1f).fillMaxHeight())
                        SongControls(ui, seq, selIdx, bpm, { sel = it }, { exportOpen = true }, Modifier.width(380.dp).fillMaxHeight())
                    }
                }
                if (exportOpen) SeqExportDialog(ui, seq, { exportOpen = false }, songOnly = true)
            }
            LcdConfirmBand(ui)
        }
        TransportRow(ui)
    }
}

private val RowH = 44.dp

/** Lista de pasos: "01  02 Break  x4"; el que suena en vídeo inverso con "REP r/n", el elegido con marco grueso. */
@Composable
private fun StepList(seq: SeqInfo, selIdx: Int, onSelect: (Int) -> Unit, modifier: Modifier) {
    val p = LocalLcdPalette.current
    val state = rememberLazyListState()
    val playing = if (seq.songMode) seq.songPos else -1
    LaunchedEffect(playing) { if (playing in seq.song.indices) state.animateScrollToItem((playing - 2).coerceAtLeast(0)) }
    Column(modifier, verticalArrangement = Arrangement.spacedBy(4.dp)) {
        Row(Modifier.fillMaxWidth().padding(horizontal = 6.dp), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
            LcdText("PASO", Modifier.width(60.dp), size = 22.sp)
            LcdText("SECUENCIA", Modifier.weight(1f), size = 22.sp)
            LcdText("REPS", Modifier.width(150.dp), size = 22.sp)
        }
        if (seq.song.isEmpty()) {
            Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
                LcdText("SONG VACÍA · AÑADE PASOS", size = 32.sp)
            }
        } else {
            LazyColumn(Modifier.fillMaxSize(), state = state, verticalArrangement = Arrangement.spacedBy(4.dp)) {
                itemsIndexed(seq.song) { i, s ->
                    val on = i == playing
                    Row(
                        Modifier
                            .fillMaxWidth()
                            .height(RowH)
                            .then(if (on) Modifier.background(p.ink) else Modifier)
                            .then(if (i == selIdx) Modifier.border(3.dp, p.ink) else Modifier.border(1.dp, p.ink.copy(alpha = 0.35f)))
                            .pointerInput(i) { detectTapGestures(onPress = { onSelect(i) }) }
                            .padding(horizontal = 6.dp),
                        horizontalArrangement = Arrangement.spacedBy(10.dp),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        LcdText(String.format(Locale.US, "%02d", i + 1), Modifier.width(60.dp), inverse = on, size = 28.sp)
                        LcdText(
                            String.format(Locale.US, "%02d %s", s.seq + 1, seq.label(s.seq)) + " (${seq.lengthOf(s.seq)})",
                            Modifier.weight(1f), inverse = on, size = 28.sp,
                        )
                        LcdText(
                            if (on) "REP ${(seq.songRep + 1).coerceIn(1, s.reps)}/${s.reps}" else "x${s.reps}",
                            Modifier.width(150.dp), inverse = on, size = 28.sp,
                        )
                    }
                }
            }
        }
    }
}

/** SONG MODE, LOOP, edición del paso elegido, añadir / insertar / borrar, duración y exportar. */
@Composable
private fun SongControls(
    ui: Mk2Ui,
    seq: SeqInfo,
    selIdx: Int,
    bpm: Double,
    onSelect: (Int) -> Unit,
    onExport: () -> Unit,
    modifier: Modifier,
) {
    val n = seq.song.size
    val step = seq.song.getOrNull(selIdx)
    Column(modifier, verticalArrangement = Arrangement.spacedBy(6.dp)) {
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            val mode = seq.songMode
            val loop = seq.songLoop
            LcdChoice("SONG ${if (mode) "ON" else "OFF"}", mode, { ui.cmd { songSetMode(!mode) } }, Modifier.weight(1f))
            LcdChoice("LOOP ${if (loop) "ON" else "OFF"}", loop, { ui.cmd { songSetLoop(!loop) } }, Modifier.weight(1f))
        }
        LcdText(if (step == null) "PASO: --" else String.format(Locale.US, "PASO %02d DE %02d", selIdx + 1, n), size = 28.sp)
        Stepper("SEQ", step?.let { String.format(Locale.US, "%02d", it.seq + 1) } ?: "--", step != null,
            { step?.let { s -> val v = (s.seq + 15) % 16; ui.cmd { songSet(selIdx, v, s.reps) } } },
            { step?.let { s -> val v = (s.seq + 1) % 16; ui.cmd { songSet(selIdx, v, s.reps) } } })
        Stepper("REPS", step?.reps?.toString() ?: "--", step != null,
            { step?.let { s -> val v = (s.reps - 1).coerceAtLeast(1); ui.cmd { songSet(selIdx, s.seq, v) } } },
            { step?.let { s -> val v = (s.reps + 1).coerceAtMost(MAX_REPS); ui.cmd { songSet(selIdx, s.seq, v) } } })
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            LcdChoice("AÑADIR", false, {
                val s = seq.current
                ui.cmd { songInsert(n, s, 1) }
                onSelect(n)
            }, Modifier.weight(1f), size = 22.sp)
            LcdChoice("INSERTAR", false, {
                if (step == null) {
                    val s = seq.current
                    ui.cmd { songInsert(0, s, 1) }
                    onSelect(0)
                } else {
                    ui.cmd { songInsert(selIdx, step.seq, step.reps) }
                }
            }, Modifier.weight(1f), size = 22.sp)
        }
        LcdChoice("BORRAR PASO", false, {
            if (step != null) {
                ui.cmd { songRemove(selIdx) }
                onSelect((selIdx - 1).coerceAtLeast(0).coerceAtMost((n - 2).coerceAtLeast(0)))
            }
        }, Modifier.fillMaxWidth(), size = 22.sp)
        LcdText("DURACIÓN ${fmtDuration(songSeconds(seq, bpm))}  @ ${String.format(Locale.US, "%.1f", bpm)} BPM", size = 24.sp)
        LcdChoice(if (seq.exporting) "EXPORTANDO ${(seq.exportProgress * 100).toInt()}%" else "EXPORTAR SONG", seq.exporting, onExport, Modifier.fillMaxWidth(), size = 22.sp)
    }
}

/** Fila "ETIQUETA  −  valor  +". */
@Composable
private fun Stepper(label: String, value: String, enabled: Boolean, onMinus: () -> Unit, onPlus: () -> Unit) {
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp), verticalAlignment = Alignment.CenterVertically) {
        LcdText(label, Modifier.width(80.dp), size = 26.sp)
        LcdChoice("-", false, { if (enabled) onMinus() }, Modifier.width(56.dp), size = 28.sp)
        Box(Modifier.weight(1f), contentAlignment = Alignment.Center) { LcdText(value, size = 32.sp) }
        LcdChoice("+", false, { if (enabled) onPlus() }, Modifier.width(56.dp), size = 28.sp)
    }
}

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun SongScreenPreview() {
    val ui = remember { previewSeqUi(FakeData.seqStatusJson("song")) }
    PreviewChassis { SongScreen(ui, Modifier.fillMaxSize()) }
}
