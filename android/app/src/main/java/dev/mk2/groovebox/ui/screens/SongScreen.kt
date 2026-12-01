package dev.mk2.groovebox.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.detectDragGesturesAfterLongPress
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.zIndex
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
import kotlinx.coroutines.delay
import java.util.Locale
import kotlin.math.roundToInt

/** Repeticiones máximas por paso: `kMaxSongReps` del núcleo (el Engine las acota a 16). */
private const val MAX_REPS = 16

/** Duración estimada de la song en segundos: suma de (compases de la secuencia x 4 tiempos x reps) al [bpm]. */
internal fun songSeconds(seq: SeqInfo, bpm: Double): Double {
    if (bpm <= 0.0) return 0.0
    val bars = seq.song.sumOf { seq.lengthOf(it.seq).toLong() * it.reps }
    return bars * 4 * 60.0 / bpm
}

/**
 * Pantalla SONG (modo "song"): lista de pasos (secuencia x repeticiones) con el paso que suena resaltado (`songPos`,
 * con `songRep`), edición del paso elegido (seq y reps), SONG MODE y LOOP, EXPORTAR SONG y la duración total estimada (suma de
 * longitudes x reps al BPM actual).
 *
 * M7.2 §6: rejilla de 4×4 para AÑADIR (pad N = secuencia N, con su nombre; las vacías atenuadas pero también se añaden): tocar un
 * pad inserta un paso de 1 repetición DESPUÉS del cursor (en una lista vacía, el primero; con el cursor al final, al final) con
 * `songInsert` y el cursor pasa al paso nuevo, igual que en el MK2. El paso elegido es el cursor del núcleo (`seq.songCursor`):
 * tocar un paso llama a `songSetCursor` y el MK2 lo ve; si el MK2 mueve el cursor, la lista lo sigue. Pulsación larga y arrastre
 * sobre un paso lo reordenan (`songMove`). DESHACER / REHACER usan la pila de la canción del núcleo (16 niveles).
 */
@Composable
fun SongScreen(ui: Mk2Ui, modifier: Modifier = Modifier) {
    val seq = rememberSeq(ui).value
    val bpm by remember(ui) { derivedStateOf { ui.core.bpm } }
    // El cursor es el del núcleo (compartido con el MK2); lo tocado en la tablet manda hasta que el núcleo lo confirma (tope 800 ms).
    var localSel by remember { mutableStateOf<Int?>(null) }
    LaunchedEffect(seq?.songCursor) { localSel = null }
    LaunchedEffect(localSel) { if (localSel != null) { delay(800); localSel = null } }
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
                val selIdx = if (n == 0) -1 else (localSel ?: seq.songCursor).coerceIn(0, n - 1)
                val select: (Int) -> Unit = { i -> localSel = i; ui.cmd { songSetCursor(i) } }
                val move: (Int, Int) -> Unit = { a, b -> localSel = b; ui.cmd { songMove(a, b) } }
                Column(Modifier.fillMaxSize()) {
                    SeqTitleBar(ui, "== SONG ==", seq, extra = if (seq.songMode) "SONG ON" else "SONG OFF")
                    Row(
                        Modifier.weight(1f).fillMaxWidth().padding(start = 10.dp, top = 8.dp, end = 10.dp, bottom = 8.dp),
                        horizontalArrangement = Arrangement.spacedBy(14.dp),
                    ) {
                        StepList(seq, selIdx, select, move, Modifier.weight(1f).fillMaxHeight())
                        SongControls(ui, seq, selIdx, bpm, select, { exportOpen = true }, Modifier.width(400.dp).fillMaxHeight())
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
private fun StepList(seq: SeqInfo, selIdx: Int, onSelect: (Int) -> Unit, onMove: (Int, Int) -> Unit, modifier: Modifier) {
    val p = LocalLcdPalette.current
    val state = rememberLazyListState()
    val rowPx = with(LocalDensity.current) { (RowH + 4.dp).toPx() }
    var dragIdx by remember { mutableIntStateOf(-1) }
    val dragDy = remember { mutableFloatStateOf(0f) }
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
                    val dragging = i == dragIdx
                    val count = seq.song.size
                    Row(
                        Modifier
                            .fillMaxWidth()
                            .height(RowH)
                            .then(if (dragging) Modifier.zIndex(1f).offset { IntOffset(0, dragDy.floatValue.roundToInt()) }.alpha(0.85f) else Modifier)
                            .then(if (on) Modifier.background(p.ink) else if (dragging) Modifier.background(p.ink.copy(alpha = 0.2f)) else Modifier)
                            .then(if (i == selIdx) Modifier.border(3.dp, p.ink) else Modifier.border(1.dp, p.ink.copy(alpha = 0.35f)))
                            .pointerInput(i) { detectTapGestures(onPress = { onSelect(i) }) }
                            .pointerInput(i, count) {
                                detectDragGesturesAfterLongPress(
                                    onDragStart = { dragIdx = i; dragDy.floatValue = 0f; onSelect(i) },
                                    onDrag = { ch, d -> ch.consume(); dragDy.floatValue += d.y },
                                    onDragEnd = {
                                        val to = (i + (dragDy.floatValue / rowPx).roundToInt()).coerceIn(0, count - 1)
                                        dragIdx = -1
                                        dragDy.floatValue = 0f
                                        if (to != i) onMove(i, to)
                                    },
                                    onDragCancel = { dragIdx = -1; dragDy.floatValue = 0f },
                                )
                            }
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
            LcdChoice("DUPLICAR", false, {
                if (step != null) {
                    val at = selIdx + 1
                    ui.cmd { songInsert(at, step.seq, step.reps); songSetCursor(at) }
                    onSelect(at)
                }
            }, Modifier.weight(1f), size = 22.sp)
            LcdChoice("BORRAR", false, {
                if (step != null) {
                    ui.cmd { songRemove(selIdx) }
                    onSelect((selIdx - 1).coerceAtLeast(0).coerceAtMost((n - 2).coerceAtLeast(0)))
                }
            }, Modifier.weight(1f), size = 22.sp)
        }
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            LcdChoice("DESHACER", false, { ui.cmd { songUndo() } }, Modifier.weight(1f), size = 22.sp)
            LcdChoice("REHACER", false, { ui.cmd { songRedo() } }, Modifier.weight(1f), size = 22.sp)
        }
        LcdText("AÑADIR: TOCA UNA SECUENCIA", size = 20.sp)
        AddGrid(seq, step?.seq ?: -1, { s ->
            // Misma regla que el MK2: después del cursor (lista vacía: el primero); el cursor pasa al paso nuevo.
            val at = if (n == 0) 0 else selIdx + 1
            ui.cmd { songInsert(at, s, 1); songSetCursor(at) }
            onSelect(at)
        }, Modifier.fillMaxWidth().weight(1f))
        LcdText("DURACIÓN ${fmtDuration(songSeconds(seq, bpm))}  @ ${String.format(Locale.US, "%.1f", bpm)} BPM", size = 24.sp)
        LcdChoice(if (seq.exporting) "EXPORTANDO ${(seq.exportProgress * 100).toInt()}%" else "EXPORTAR SONG", seq.exporting, onExport, Modifier.fillMaxWidth(), size = 22.sp)
    }
}

/**
 * Rejilla 4×4 de secuencias para AÑADIR (el pad 1 abajo a la izquierda, como PADS): número y nombre; las vacías atenuadas pero
 * también se pueden añadir; la secuencia del paso del cursor ([cursorSeq]) con fondo.
 */
@Composable
private fun AddGrid(seq: SeqInfo, cursorSeq: Int, onAdd: (Int) -> Unit, modifier: Modifier) {
    val p = LocalLcdPalette.current
    Column(modifier, verticalArrangement = Arrangement.spacedBy(4.dp)) {
        for (r in 0 until 4) {
            Row(Modifier.weight(1f).fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                for (c in 0 until 4) {
                    val s = (3 - r) * 4 + c
                    val used = seq.used.getOrElse(s) { false }
                    Box(
                        Modifier
                            .weight(1f)
                            .fillMaxHeight()
                            .then(if (s == cursorSeq) Modifier.background(p.ink.copy(alpha = 0.22f)) else Modifier)
                            .border(2.dp, p.ink.copy(alpha = if (used) 1f else 0.4f))
                            .pointerInput(s) { detectTapGestures(onPress = { onAdd(s) }) },
                        contentAlignment = Alignment.Center,
                    ) {
                        Column(horizontalAlignment = Alignment.CenterHorizontally, modifier = Modifier.alpha(if (used) 1f else 0.5f)) {
                            LcdText(String.format(Locale.US, "%02d", s + 1), size = 24.sp)
                            LcdText(seq.label(s).take(7), size = 16.sp)
                        }
                    }
                }
            }
        }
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
