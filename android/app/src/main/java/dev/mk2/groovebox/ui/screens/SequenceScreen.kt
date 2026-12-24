package dev.mk2.groovebox.ui.screens

import android.os.SystemClock
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.Composable
import androidx.compose.runtime.Immutable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.State
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshots.SnapshotStateMap
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.hapticfeedback.HapticFeedback
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.drawText
import androidx.compose.ui.text.rememberTextMeasurer
import androidx.compose.ui.tooling.preview.Preview
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.ui.components.Lcd
import dev.mk2.groovebox.ui.components.LcdChoice
import dev.mk2.groovebox.ui.components.LcdConfirmBand
import dev.mk2.groovebox.ui.components.LcdModal
import dev.mk2.groovebox.ui.components.LcdText
import dev.mk2.groovebox.ui.components.SeqChip
import dev.mk2.groovebox.ui.components.SeqClearDialog
import dev.mk2.groovebox.ui.components.SeqCopyDialog
import dev.mk2.groovebox.ui.components.SeqEventsEffect
import dev.mk2.groovebox.ui.components.SeqExportDialog
import dev.mk2.groovebox.ui.components.SeqTitleBar
import dev.mk2.groovebox.ui.components.padFamilyColor
import dev.mk2.groovebox.ui.components.rememberSeq
import dev.mk2.groovebox.ui.components.slotLabel
import dev.mk2.groovebox.ui.state.FakeData
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.state.SeqInfo
import dev.mk2.groovebox.ui.state.gridLabel
import dev.mk2.groovebox.ui.theme.LocalLcdPalette
import dev.mk2.groovebox.ui.theme.Vt323
import kotlinx.coroutines.delay
import kotlinx.coroutines.withTimeoutOrNull
import java.util.Locale
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

/**
 * Pantalla SEQ EDIT (modo "seq"), estilo C: rejilla grande de pads x pasos en el LCD.
 *
 * Vista tipo Koala: pestañas de banco A–H en la barra (tocar = cambiar de banco en el núcleo y el MK2; "A*" = ese banco
 * tiene eventos en la secuencia). Vista BANCO (por defecto): filas = los 16 pads de `ui.bank` en orden 01..16 (sin sample
 * = atenuado y "--"). Vista USADOS: pads con eventos de cualquier banco + el seleccionado + los añadidos con "+ PISTA"
 * (su diálogo tiene pestañas A–H propias, sin cambiar el banco del núcleo). Columnas = pasos
 * del compás visible (o del loop entero con LOOP) según la rejilla. Con el transporte en marcha el selector de compás sigue
 * al compás que suena (SEGUIR; elegir un compás a mano lo apaga hasta el siguiente PLAY) y una línea vertical recorre la rejilla. La rejilla y el cabezal son dos Canvas
 * superpuestos: el de celdas solo se redibuja si cambian los eventos, los pendientes o la vista previa de un gesto, y
 * el cabezal (`ui.seqTick`) solo invalida su propio dibujo, así que el sondeo de 33 ms no recompone nada.
 * Los eventos se piden al núcleo una vez por `seq.revision` ([SeqEventsEffect]) y se guardan en `ui.seqEvents`.
 *
 * Gestos de las celdas (ver [gridGestures]): tocar vacía = añadir (vel 100, dur 1 paso); tocar llena = quitar;
 * arrastrar en vertical una llena = velocity en vivo (cada 80 ms); pulsación larga + arrastre horizontal = mover
 * (al soltar); arrastrar en horizontal sobre vacías = pintar varias. Arrastrar en vertical sobre vacías desplaza la
 * lista de pistas si no caben.
 */
@Composable
fun SequenceScreen(ui: Mk2Ui, modifier: Modifier = Modifier) {
    val seq = rememberSeq(ui).value
    SeqEventsEffect(ui, seq)
    var dialog by remember { mutableStateOf(SeqDialog.NONE) }
    var gridIdx by rememberSaveable { mutableIntStateOf(4) }
    var bar by rememberSaveable { mutableIntStateOf(0) }
    var showAll by rememberSaveable { mutableStateOf(false) }
    var extra by remember { mutableStateOf<List<Int>>(emptyList()) }
    var usedView by rememberSaveable { mutableStateOf(false) }
    LaunchedEffect(Unit) { ui.refreshAllNames() }

    // Seguir la reproducción: con el transporte en marcha el selector de compás va al compás que suena. Elegir un compás a mano
    // sonando lo apaga (el botón SEGUIR lo reactiva); al parar o volver a dar PLAY se rearma solo.
    var follow by rememberSaveable { mutableStateOf(true) }
    val running = ui.core.transport == "playing" || ui.core.transport == "recording"
    LaunchedEffect(running) { follow = true }
    val barTicks = seq?.barTicks ?: 0
    // Solo cambia al cruzar un compás: no recompone con cada lectura del cabezal.
    val playBar by remember(barTicks) { derivedStateOf { if (barTicks > 0) ui.seqTick.intValue / barTicks else 0 } }
    LaunchedEffect(playBar, running, follow, showAll, seq?.bars) {
        val n = seq?.bars ?: return@LaunchedEffect
        if (running && follow && !showAll) bar = playBar.coerceIn(0, n - 1)
    }

    Column(modifier, verticalArrangement = Arrangement.spacedBy(12.dp)) {
        // Sin onLongPress en el LCD: la pulsación larga de las celdas (mover) no debe abrir el menú de paleta.
        Lcd(ui.lcdTheme.palette, Modifier.fillMaxWidth().weight(1f), onBounds = ui::reportLcdBounds) {
            if (seq == null) {
                Column(Modifier.fillMaxSize()) {
                    SeqTitleBar(ui, "== SEQ EDIT ==", null)
                    Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
                        LcdText("SECUENCIADOR NO DISPONIBLE", size = 36.sp)
                    }
                }
            } else {
                val bars = seq.bars
                val barIdx = bar.coerceIn(0, bars - 1)
                val stepTicks = seq.stepTicks(gridIdx)
                val from = if (showAll) 0 else barIdx * seq.barTicks
                val to = if (showAll) bars * seq.barTicks else from + seq.barTicks
                val cols = ((to - from) / stepTicks).coerceAtLeast(1)
                Column(Modifier.fillMaxSize()) {
                    SeqTitleBar(
                        ui,
                        String.format(Locale.US, "== SEQ EDIT ==  Seq:%02d %s", seq.current + 1, seq.label(seq.current)),
                        seq,
                        extra = "Tc:${gridLabel(gridIdx)}",
                    )
                    SeqToolbar(
                        ui, seq, gridIdx, { gridIdx = it }, barIdx, { bar = it; if (running) follow = false }, showAll, { showAll = it },
                        onDialog = { dialog = it },
                        usedView = usedView, onUsedView = { usedView = it },
                        follow = follow, onFollow = { follow = it },
                    )
                    SeqGrid(
                        ui, seq, usedView, extra, from, to, stepTicks, cols, showAll,
                        Modifier.weight(1f).fillMaxWidth().padding(horizontal = 8.dp, vertical = 2.dp),
                    )
                }
                when (dialog) {
                    SeqDialog.COPY -> SeqCopyDialog(ui, seq) { dialog = SeqDialog.NONE }
                    SeqDialog.CLEAR -> SeqClearDialog(ui, seq) { dialog = SeqDialog.NONE }
                    SeqDialog.EXPORT -> SeqExportDialog(ui, seq, { dialog = SeqDialog.NONE })
                    SeqDialog.ADD_LANE -> AddLaneDialog(ui, extra, { extra = (extra + it).distinct() }) { dialog = SeqDialog.NONE }
                    SeqDialog.NONE -> {}
                }
            }
            LcdConfirmBand(ui)
        }
        TransportRow(ui)
    }
}

private enum class SeqDialog { NONE, COPY, CLEAR, EXPORT, ADD_LANE }

// ---------------------------------------------------------------------------------------------
// Barra superior
// ---------------------------------------------------------------------------------------------

@Composable
private fun SeqToolbar(
    ui: Mk2Ui,
    seq: SeqInfo,
    gridIdx: Int,
    onGrid: (Int) -> Unit,
    bar: Int,
    onBar: (Int) -> Unit,
    showAll: Boolean,
    onAll: (Boolean) -> Unit,
    onDialog: (SeqDialog) -> Unit,
    usedView: Boolean,
    onUsedView: (Boolean) -> Unit,
    follow: Boolean,
    onFollow: (Boolean) -> Unit,
) {
    // Bancos con eventos en la secuencia actual (bloques de 7: el índice 1 es el slot).
    val events = ui.seqEvents
    val bankHasEvents = remember(events) {
        val a = BooleanArray(8)
        var k = 1
        while (k < events.size) { val b = events[k] / 16; if (b in 0..7) a[b] = true; k += 7 }
        a
    }
    Column(Modifier.fillMaxWidth().padding(horizontal = 8.dp, vertical = 4.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
        // Seq 01..16: la actual marcada, la siguiente parpadeando.
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(4.dp)) {
            for (i in 0 until 16) SeqChip(i, seq, { ui.cmd { seqSelect(it) } }, Modifier.weight(1f))
        }
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(4.dp), verticalAlignment = Alignment.CenterVertically) {
            LcdText("LEN", Modifier.padding(end = 2.dp), size = 22.sp)
            LcdChoice("-", false, { val b = LENGTHS.lastOrNull { it < seq.bars } ?: LENGTHS.first(); ui.cmd { seqSetLength(b) } }, Modifier.width(44.dp), size = 28.sp)
            Box(Modifier.width(34.dp), contentAlignment = Alignment.Center) { LcdText("${seq.bars}", size = 28.sp) }
            LcdChoice("+", false, { val b = LENGTHS.firstOrNull { it > seq.bars } ?: LENGTHS.last(); ui.cmd { seqSetLength(b) } }, Modifier.width(44.dp), size = 28.sp)
            LcdText("GRID", Modifier.padding(start = 8.dp, end = 2.dp), size = 22.sp)
            LcdChoice("<", false, { onGrid((gridIdx + 7) % 8) }, Modifier.width(44.dp), size = 28.sp)
            Box(Modifier.width(60.dp), contentAlignment = Alignment.Center) { LcdText(gridLabel(gridIdx), size = 26.sp) }
            LcdChoice(">", false, { onGrid((gridIdx + 1) % 8) }, Modifier.width(44.dp), size = 28.sp)
            Spacer(Modifier.width(4.dp))
            if (usedView) LcdChoice("+ PISTA", false, { onDialog(SeqDialog.ADD_LANE) }, Modifier.weight(1f), size = 22.sp)
            LcdChoice("BIFURCAR", false, { ui.cmd { seqFork() } }, Modifier.weight(1f), size = 22.sp)
            LcdChoice("DOBLAR", false, { ui.cmd { seqDouble() } }, Modifier.weight(1f), size = 22.sp)
            LcdChoice("COPIAR A…", false, { onDialog(SeqDialog.COPY) }, Modifier.weight(1f), size = 22.sp)
            LcdChoice("LIMPIAR", false, { onDialog(SeqDialog.CLEAR) }, Modifier.weight(1f), size = 22.sp)
            LcdChoice("EXPORTAR", false, { onDialog(SeqDialog.EXPORT) }, Modifier.weight(1f), size = 22.sp)
        }
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(4.dp), verticalAlignment = Alignment.CenterVertically) {
            LcdText("BANCO", Modifier.padding(end = 2.dp), size = 22.sp)
            for (b in 0 until 8) {
                LcdChoice(
                    "${'A' + b}", !usedView && ui.bank == b,
                    { onUsedView(false); ui.cmd { setBank(b) } },
                    Modifier.width(52.dp), size = 22.sp, marked = bankHasEvents[b],
                )
            }
            LcdChoice("USADOS", usedView, { onUsedView(true) }, Modifier.width(104.dp), size = 22.sp)
            LcdText("COMPÁS", Modifier.padding(start = 8.dp, end = 4.dp), size = 22.sp)
            // Con hasta 32 compases no caben todos: el elegido (tambien con SEGUIR) se mantiene a la vista.
            val barScroll = rememberScrollState()
            val density = LocalDensity.current
            LaunchedEffect(bar, seq.bars, showAll, barScroll.viewportSize) {
                if (showAll) return@LaunchedEffect
                val item = with(density) { 56.dp.roundToPx() } // tecla de 52 + separacion de 4
                val target = bar * item - (barScroll.viewportSize - item) / 2
                barScroll.animateScrollTo(target.coerceIn(0, barScroll.maxValue))
            }
            Row(Modifier.weight(1f).horizontalScroll(barScroll), horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                for (b in 0 until seq.bars) {
                    LcdChoice("${b + 1}", !showAll && b == bar, { onAll(false); onBar(b) }, Modifier.width(52.dp))
                }
            }
            LcdChoice("SEGUIR", follow, { onFollow(!follow) }, Modifier.width(120.dp), size = 22.sp)
            LcdChoice("LOOP", showAll, { onAll(!showAll) }, Modifier.width(96.dp), size = 22.sp)
        }
    }
}

/** Largos de secuencia que acepta el nucleo (compases). */
private val LENGTHS = intArrayOf(1, 2, 4, 8, 16, 32)

/** Elegir un pad de cualquier banco para añadir como pista (pestañas A–H locales; no cambia el banco del núcleo). */
@Composable
private fun AddLaneDialog(ui: Mk2Ui, extra: List<Int>, onAdd: (Int) -> Unit, onClose: () -> Unit) {
    var tab by remember { mutableIntStateOf(ui.bank) }
    LcdModal(onClose) {
        LcdText("+ PISTA: ELIGE UN PAD", size = 26.sp)
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            for (b in 0 until 8) LcdChoice("${'A' + b}", tab == b, { tab = b }, Modifier.weight(1f), size = 22.sp)
        }
        for (r in 0 until 4) {
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                for (c in 0 until 4) {
                    val n = r * 4 + c
                    val slot = tab * 16 + n
                    val name = ui.nameOf(slot)
                    LcdChoice(
                        String.format(Locale.US, "%02d %s", n + 1, name.take(7)), slot in extra,
                        { onAdd(slot); ui.selectSlotSilently(slot); onClose() },
                        Modifier.weight(1f), size = 20.sp,
                    )
                }
            }
        }
        LcdChoice("CANCELAR", false, onClose, Modifier.fillMaxWidth())
    }
}

// ---------------------------------------------------------------------------------------------
// Rejilla
// ---------------------------------------------------------------------------------------------

private val LabelW = 190.dp
private val RulerH = 26.dp
internal const val DEFAULT_VEL = 100

/** Velocidad máxima por celda y pista ([vel] = pista x columna, 0 = vacía) de los eventos del tramo visible. */
@Immutable
private class GridModel(val vel: IntArray, val cols: Int)

private fun buildModel(events: IntArray, slotIndex: Map<Int, Int>, from: Int, to: Int, stepTicks: Int, cols: Int, lanes: Int): GridModel {
    val vel = IntArray(lanes * cols)
    var k = 0
    while (k + 6 < events.size) {
        val tick = events[k]
        if (tick in from until to) {
            val li = slotIndex[events[k + 1]]
            if (li != null) {
                val col = ((tick - from) / stepTicks).coerceIn(0, cols - 1)
                val i = li * cols + col
                vel[i] = max(vel[i], events[k + 2].coerceIn(1, 127))
            }
        }
        k += 7
    }
    return GridModel(vel, cols)
}

/** Ticks de los eventos de [slot] cuyo tick está en [start, start + len). */
internal fun cellTicks(events: IntArray, slot: Int, start: Int, len: Int): IntArray {
    val out = ArrayList<Int>(2)
    var k = 0
    while (k + 6 < events.size) {
        val t = events[k]
        if (events[k + 1] == slot && t >= start && t < start + len) out += t
        k += 7
    }
    return out.toIntArray()
}

/** Vista previa de un gesto en curso: [kind] 2 = velocity (en [vel]), 3 = mover (de [col] a [target]). */
@Immutable
private class CellPreview(val kind: Int, val lane: Int, val col: Int, val vel: Int, val target: Int)

private class GridCtx(
    val lanes: List<Int>,
    val events: IntArray,
    val model: GridModel,
    val from: Int,
    val stepTicks: Int,
    val cols: Int,
)

private fun pendingKey(slot: Int, absCol: Int): Long = (slot.toLong() shl 32) or absCol.toLong()

@Composable
private fun SeqGrid(
    ui: Mk2Ui,
    seq: SeqInfo,
    usedView: Boolean,
    extra: List<Int>,
    from: Int,
    to: Int,
    stepTicks: Int,
    cols: Int,
    showAll: Boolean,
    modifier: Modifier,
) {
    val events = ui.seqEvents
    val selected = ui.effectiveSlot
    // Filas: pads con eventos (en todo el loop, para que no salten al cambiar de compás) + el seleccionado + los añadidos.
    val withEvents = remember(events) {
        val s = HashSet<Int>()
        var k = 1
        while (k < events.size) { s += events[k]; k += 7 }
        s
    }
    val lanes = remember(withEvents, selected, extra, usedView, ui.bank) {
        if (!usedView) {
            List(16) { ui.bank * 16 + it }
        } else {
            val s = HashSet<Int>(withEvents)
            if (selected >= 0) s += selected
            s.addAll(extra)
            s.sorted()
        }
    }
    val model = remember(events, lanes, from, to, stepTicks, cols) {
        buildModel(events, lanes.withIndex().associate { it.value to it.index }, from, to, stepTicks, cols, lanes.size)
    }
    val laneColors = remember(lanes, ui.names, ui.allNames, ui.bank) { lanes.map { padFamilyColor(ui.nameOf(it)) } }
    val pending = remember { mutableStateMapOf<Long, Int>() }
    var preview by remember { mutableStateOf<CellPreview?>(null) }
    // Lo pendiente (pintado antes de que el núcleo confirme) se descarta al llegar los eventos nuevos o a los 1,2 s.
    LaunchedEffect(events) { pending.clear() }
    LaunchedEffect(pending.size) { if (pending.isNotEmpty()) { delay(1200); pending.clear() } }
    LaunchedEffect(from, stepTicks) { pending.clear() }

    val ctx = rememberUpdatedState(GridCtx(lanes, events, model, from, stepTicks, cols))
    val haptic = LocalHapticFeedback.current
    val barSteps = (seq.barTicks / stepTicks).coerceAtLeast(1)
    val beatSteps = (seq.ppq / stepTicks).coerceAtLeast(1)

    Column(modifier) {
        Ruler(ui, from, to, stepTicks, cols, beatSteps, barSteps, showAll)
        BoxWithConstraints(Modifier.weight(1f).fillMaxWidth()) {
            val laneH: Dp = (maxHeight / lanes.size).coerceIn(if (usedView) 34.dp else 40.dp, 60.dp)
            val vScroll = rememberScrollState()
            val density = LocalDensity.current
            val viewportPx = with(density) { maxHeight.roundToPx() }
            // Al cambiar de banco/vista el scroll vuelve arriba; si el pad seleccionado está en el banco, se deja visible.
            LaunchedEffect(ui.bank, usedView) {
                vScroll.scrollTo(0)
                val row = selected - ui.bank * 16
                if (!usedView && row in 0 until 16) {
                    val bottom = with(density) { (laneH * (row + 1)).toPx() }.roundToInt()
                    val target = bottom - viewportPx
                    if (target > 0) vScroll.animateScrollTo(target)
                }
            }
            Row(Modifier.fillMaxWidth().verticalScroll(vScroll)) {
                LaneLabels(ui, lanes, withEvents, !usedView, laneH, Modifier.width(LabelW))
                Box(Modifier.weight(1f).height(laneH * lanes.size)) {
                    CellsCanvas(
                        lanes, laneColors, ui::isSlotMuted, model, pending, { preview }, from, stepTicks, cols, beatSteps,
                        Modifier.fillMaxSize().gridGestures(ctx, ui, pending, { preview = it }, haptic),
                    )
                    PlayheadCanvas(ui, from, to, stepTicks, cols, Modifier.fillMaxSize())
                }
            }
        }
    }
}

/** Regla de pasos: números de pulso (o de compás con LOOP) y el paso del cabezal en vídeo inverso. */
@Composable
private fun Ruler(ui: Mk2Ui, from: Int, to: Int, stepTicks: Int, cols: Int, beatSteps: Int, barSteps: Int, showAll: Boolean) {
    val p = LocalLcdPalette.current
    val measurer = rememberTextMeasurer()
    val style = remember(p) { TextStyle(fontFamily = Vt323, fontSize = 20.sp, color = p.ink) }
    val labels = remember(cols, beatSteps, barSteps, showAll, style) {
        List(cols) { col ->
            val text = when {
                showAll -> if (col % barSteps == 0) "${col / barSteps + 1}" else ""
                col % beatSteps == 0 -> "${col / beatSteps + 1}"
                cols <= 48 -> "·"
                else -> ""
            }
            if (text.isEmpty()) null else measurer.measure(text, style)
        }
    }
    Row(Modifier.fillMaxWidth().height(RulerH), verticalAlignment = Alignment.CenterVertically) {
        LcdText("PAD", Modifier.width(LabelW).padding(start = 8.dp), size = 22.sp)
        Canvas(Modifier.weight(1f).fillMaxHeight()) {
            val cw = size.width / cols
            val tick = ui.seqTick.intValue // leído al dibujar: no recompone
            val head = if (tick in from until to) (tick - from) / stepTicks else -1
            for (col in 0 until cols) {
                val on = col == head
                if (on) drawRect(p.ink, Offset(col * cw + 1f, 0f), Size(cw - 2f, size.height))
                val l = labels[col] ?: continue
                drawText(
                    l, if (on) p.lit else p.ink,
                    Offset(col * cw + (cw - l.size.width) / 2f, (size.height - l.size.height) / 2f),
                )
            }
        }
    }
}

/** Nombre del pad de cada pista (tocar = seleccionarlo) y su mute (M). */
@Composable
private fun LaneLabels(ui: Mk2Ui, lanes: List<Int>, withEvents: Set<Int>, bankView: Boolean, laneH: Dp, modifier: Modifier) {
    val p = LocalLcdPalette.current
    val selected = ui.effectiveSlot
    Column(modifier) {
        lanes.forEach { slot ->
            val on = slot == selected
            val muted = ui.isSlotMuted(slot)
            val name = ui.nameOf(slot)
            val dim = bankView && name.isEmpty() && slot !in withEvents
            Row(Modifier.fillMaxWidth().height(laneH), verticalAlignment = Alignment.CenterVertically) {
                Row(
                    Modifier
                        .weight(1f)
                        .fillMaxHeight()
                        .padding(vertical = 1.dp)
                        .pointerInput(slot) { detectTapGestures(onPress = { ui.selectSlotSilently(slot) }) }
                        .padding(horizontal = 4.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    LcdText(
                        slotLabel(slot) + " " + (if (bankView && name.isEmpty()) "--" else name),
                        Modifier.alpha(if (dim) 0.45f else 1f), inverse = on, size = 22.sp,
                    )
                }
                Box(
                    Modifier
                        .width(40.dp)
                        .fillMaxHeight()
                        .padding(vertical = 1.dp)
                        .border(2.dp, p.ink)
                        .then(if (muted) Modifier.background(p.ink) else Modifier)
                        .pointerInput(slot) { detectTapGestures(onPress = { ui.cmd { toggleSlotMute(slot) } }) },
                    contentAlignment = Alignment.Center,
                ) { LcdText("M", inverse = muted, size = 22.sp) }
            }
        }
    }
}

/** Celdas: borde por paso (más tenue en los pulsos pares) y el golpe en el color de la familia con la velocity como altura. */
@Composable
private fun CellsCanvas(
    lanes: List<Int>,
    laneColors: List<Color>,
    isMuted: (Int) -> Boolean,
    model: GridModel,
    pending: SnapshotStateMap<Long, Int>,
    preview: () -> CellPreview?,
    from: Int,
    stepTicks: Int,
    cols: Int,
    beatSteps: Int,
    modifier: Modifier,
) {
    val p = LocalLcdPalette.current
    Canvas(modifier) {
        val cw = size.width / cols
        val lh = size.height / lanes.size
        val gap = minOf(1.5.dp.toPx(), cw * 0.25f)
        val stroke = minOf(if (cw >= 10.dp.toPx()) 1.5.dp.toPx() else 0.8.dp.toPx(), cw * 0.2f)
        val absBase = from / stepTicks
        val pv = preview()
        val hasPending = pending.isNotEmpty()
        for (li in lanes.indices) {
            val slot = lanes[li]
            val muted = isMuted(slot)
            val y = li * lh
            for (col in 0 until cols) {
                val x = col * cw
                val topLeft = Offset(x + gap / 2, y + gap / 2)
                val cell = Size(cw - gap, lh - gap)
                val alpha = if ((col / beatSteps) % 2 == 1) 0.33f else 0.6f
                var v = model.vel[li * cols + col]
                if (hasPending) pending[pendingKey(slot, absBase + col)]?.let { v = it }
                if (pv != null && pv.lane == li) {
                    if (pv.kind == 2 && pv.col == col) v = pv.vel
                    if (pv.kind == 3 && pv.col == col) v = 0
                }
                drawRect(p.ink.copy(alpha = alpha), topLeft, cell, style = Stroke(stroke))
                if (v > 0) {
                    val inner = Size(cell.width - 2 * stroke, cell.height - 2 * stroke)
                    val h = (v / 127f).coerceIn(0.12f, 1f) * inner.height
                    val tl = Offset(topLeft.x + stroke, topLeft.y + stroke + inner.height - h)
                    drawRect(laneColors[li].copy(alpha = if (muted) 0.45f else 1f), tl, Size(inner.width, h))
                    drawRect(p.ink.copy(alpha = if (muted) 0.5f else 1f), tl, Size(inner.width, h), style = Stroke(1.dp.toPx()))
                }
                if (pv != null && pv.kind == 3 && pv.lane == li && pv.target == col) {
                    val inner = Size(cell.width - 2 * stroke, cell.height - 2 * stroke)
                    val h = (pv.vel / 127f).coerceIn(0.12f, 1f) * inner.height
                    val tl = Offset(topLeft.x + stroke, topLeft.y + stroke + inner.height - h)
                    drawRect(laneColors[li], tl, Size(inner.width, h))
                    drawRect(p.ink, topLeft, cell, style = Stroke(3.dp.toPx()))
                }
            }
        }
    }
}

/** Cabezal en vivo: columna del paso actual y línea fina en la posición exacta del tick. */
@Composable
private fun PlayheadCanvas(ui: Mk2Ui, from: Int, to: Int, stepTicks: Int, cols: Int, modifier: Modifier) {
    val p = LocalLcdPalette.current
    Canvas(modifier) {
        val tick = ui.seqTick.intValue // leído al dibujar: solo se redibuja este lienzo
        if (tick < from || tick >= to) return@Canvas
        val cw = size.width / cols
        val col = (tick - from) / stepTicks
        drawRect(p.ink.copy(alpha = 0.16f), Offset(col * cw, 0f), Size(cw, size.height))
        val x = size.width * (tick - from) / (to - from).toFloat()
        drawLine(p.ink, Offset(x, 0f), Offset(x, size.height), strokeWidth = 2.dp.toPx())
    }
}

// ---------------------------------------------------------------------------------------------
// Gestos
// ---------------------------------------------------------------------------------------------

/**
 * Gestos de la rejilla. Modos de un gesto: 0 sin decidir, 1 pintar, 2 velocity, 3 mover, 4 ignorar.
 *  - sin mover y soltando: vacía -> eventAdd(vel 100, dur 1 paso); llena -> eventRemove de sus eventos;
 *  - vacía + arrastre horizontal: pinta las celdas vacías por las que pasa (cada una un eventAdd);
 *  - llena + arrastre vertical: velocity (la altura del dedo, 127 por 2,5 alturas de fila), eventSetVel cada 80 ms y al soltar;
 *  - llena + mantener 'longPressTimeout' + arrastre horizontal: la celda fantasma sigue al dedo y al soltar eventMove;
 *  - vacía + arrastre vertical: no se consume, para que la lista de pistas se desplace.
 * Lo pintado se muestra al instante con `pending` hasta que llegan los eventos nuevos del núcleo.
 */
private fun Modifier.gridGestures(
    ctxState: State<GridCtx>,
    ui: Mk2Ui,
    pending: SnapshotStateMap<Long, Int>,
    setPreview: (CellPreview?) -> Unit,
    haptic: HapticFeedback,
): Modifier = pointerInput(Unit) {
    val slop = viewConfiguration.touchSlop
    val longMs = viewConfiguration.longPressTimeoutMillis
    awaitEachGesture {
        val down = awaitFirstDown(requireUnconsumed = false)
        val c = ctxState.value
        if (c.cols <= 0 || c.lanes.isEmpty() || c.stepTicks <= 0) return@awaitEachGesture
        val cw = size.width.toFloat() / c.cols
        val lh = size.height.toFloat() / c.lanes.size
        val lane = (down.position.y / lh).toInt()
        val col0 = (down.position.x / cw).toInt()
        if (lane !in c.lanes.indices || col0 !in 0 until c.cols) return@awaitEachGesture
        val slot = c.lanes[lane]
        val step = c.stepTicks
        val absBase = c.from / step
        fun key(col: Int) = pendingKey(slot, absBase + col)
        fun cellTick(col: Int) = c.from + col * step
        fun velAt(col: Int): Int = pending[key(col)] ?: c.model.vel[lane * c.cols + col]

        val startVel = velAt(col0)
        val filled = startVel > 0
        val ticks: IntArray = if (!filled) IntArray(0) else cellTicks(c.events, slot, cellTick(col0), step).let {
            if (it.isEmpty()) intArrayOf(cellTick(col0)) else it
        }
        var mode = 0
        var lastCol = col0
        val painted = HashSet<Int>()
        var lastSentVel = startVel
        var lastSendAt = 0L
        var curVel = startVel
        var target = col0
        val t0 = down.uptimeMillis

        fun addAt(col: Int) {
            if (!painted.add(col) || velAt(col) > 0) return
            val t = cellTick(col)
            ui.cmd { eventAdd(slot, t, DEFAULT_VEL, step) }
            pending[key(col)] = DEFAULT_VEL
        }

        fun sendVel(v: Int) {
            ui.cmd { for (t in ticks) eventSetVel(slot, t, v) }
        }

        try {
            while (true) {
                val ev = if (mode == 0 && filled) {
                    val remain = longMs - (SystemClock.uptimeMillis() - t0)
                    if (remain <= 0L) null else withTimeoutOrNull(remain) { awaitPointerEvent() }
                } else {
                    awaitPointerEvent()
                }
                if (ev == null) { // pulsación larga sobre una celda llena: modo mover
                    mode = 3
                    haptic.performHapticFeedback(HapticFeedbackType.LongPress)
                    setPreview(CellPreview(3, lane, col0, startVel, col0))
                    continue
                }
                val ch = ev.changes.firstOrNull { it.id == down.id } ?: break
                if (!ch.pressed) {
                    when (mode) {
                        0 -> if (filled) {
                            ui.cmd { for (t in ticks) eventRemove(slot, t) }
                            pending[key(col0)] = 0
                        } else {
                            addAt(col0)
                        }
                        2 -> {
                            if (curVel != lastSentVel) sendVel(curVel)
                            pending[key(col0)] = curVel
                        }
                        3 -> if (target != col0) {
                            val delta = (target - col0) * step
                            ui.cmd { for (t in ticks) eventMove(slot, t, t + delta) }
                            pending[key(col0)] = 0
                            pending[key(target)] = startVel
                        }
                    }
                    break
                }
                if (mode == 0 && ch.isConsumed) break // otro (el desplazamiento de la lista) se quedó con el gesto
                val dx = ch.position.x - down.position.x
                val dy = ch.position.y - down.position.y
                if (mode == 0 && (abs(dx) > slop || abs(dy) > slop)) {
                    mode = if (!filled) {
                        if (abs(dx) >= abs(dy)) 1 else 4
                    } else {
                        if (abs(dy) > abs(dx)) 2 else 4
                    }
                    if (mode == 1) addAt(col0)
                }
                when (mode) {
                    1 -> {
                        val col = (ch.position.x / cw).toInt().coerceIn(0, c.cols - 1)
                        if (col != lastCol) {
                            for (cc in min(lastCol, col)..max(lastCol, col)) addAt(cc)
                            lastCol = col
                        }
                        ch.consume()
                    }
                    2 -> {
                        curVel = (startVel - dy * 127f / (lh * 2.5f)).roundToInt().coerceIn(1, 127)
                        setPreview(CellPreview(2, lane, col0, curVel, col0))
                        val now = SystemClock.uptimeMillis()
                        if (curVel != lastSentVel && now - lastSendAt >= 80L) {
                            sendVel(curVel)
                            lastSentVel = curVel
                            lastSendAt = now
                        }
                        ch.consume()
                    }
                    3 -> {
                        target = (ch.position.x / cw).toInt().coerceIn(0, c.cols - 1)
                        setPreview(CellPreview(3, lane, col0, startVel, target))
                        ch.consume()
                    }
                }
            }
        } finally {
            setPreview(null)
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Previews
// ---------------------------------------------------------------------------------------------

/** UI de preview con el statusJson del secuenciador de [FakeData] y sus eventos ya cargados. */
internal fun previewSeqUi(json: String = FakeData.seqStatusJson("seq")): Mk2Ui = previewPageUi(json).also {
    it.seqEvents = FakeData.seqEvents
    it.seqEventsKey = "0|7|15360"
    it.seqTick.intValue = it.core.seq?.let { s -> 5760 + s.current } ?: 0
}

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun SequenceScreenPreview() {
    val ui = remember { previewSeqUi() }
    PreviewChassis { SequenceScreen(ui, Modifier.fillMaxSize()) }
}
