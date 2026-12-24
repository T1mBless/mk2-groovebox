package dev.mk2.groovebox.ui.screens

import android.os.SystemClock
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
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
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.Stable
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.PathEffect
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.clipRect
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.AwaitPointerEventScope
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.drawText
import androidx.compose.ui.text.rememberTextMeasurer
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.tooling.preview.Preview
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.ui.components.FKey
import dev.mk2.groovebox.ui.components.FKeyRow
import dev.mk2.groovebox.ui.components.HardKey
import dev.mk2.groovebox.ui.components.Lcd
import dev.mk2.groovebox.ui.components.LcdButton
import dev.mk2.groovebox.ui.components.LcdChoice
import dev.mk2.groovebox.ui.components.LcdConfirmBand
import dev.mk2.groovebox.ui.components.LcdText
import dev.mk2.groovebox.ui.components.LcdTitleBar
import dev.mk2.groovebox.ui.components.VideoImportPanel
import dev.mk2.groovebox.ui.components.slotLabel
import dev.mk2.groovebox.ui.state.FakeData
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.state.SampleEditInfo
import dev.mk2.groovebox.ui.state.UiMenu
import dev.mk2.groovebox.ui.theme.LocalLcdPalette
import dev.mk2.groovebox.ui.theme.Vt323
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.collectLatest
import java.util.Locale
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

/**
 * Pantalla SAMPLE EDIT (modo "sample"): onda grande con asas de Start/End, slices numerados, cursor y minionda; barra de
 * troceo (EQUAL/TRANS/BPM/MANUAL), teclas F de acciones, minirejilla 4x4 para escuchar los slices e información.
 * El núcleo manda: todo lo que se ve sale de `statusJson.sampleEdit` ([SampleEditInfo]); la vista (zoom y
 * desplazamiento) es solo de la tablet.
 *
 * Gestos de la onda: pellizco o arrastre con dos dedos = zoom y desplazamiento; arrastrar un asa/marcador = moverlo
 * (Start/End se envían cada ~120 ms y al soltar; los slices al soltar); tocar dentro de un slice = seleccionarlo y
 * escucharlo; doble toque = nuevo slice ahí; pulsación larga sobre un marcador = quitarlo; arrastrar con un dedo en
 * vacío = mover el cursor. La minionda: tocar o arrastrar centra la vista.
 */
@Composable
fun SampleEditScreen(ui: Mk2Ui, modifier: Modifier = Modifier) {
    // derivedStateOf con igualdad estructural: el sondeo (33 ms) solo recompone si cambia el bloque sampleEdit.
    val info by remember(ui) { derivedStateOf { ui.core.sampleEdit } }
    var auditioning by remember { mutableStateOf(false) }
    val i = info
    LaunchedEffect(auditioning, i?.frames, i?.start, i?.end) {
        if (auditioning && i != null) {
            delay((((i.end - i.start).coerceAtLeast(0).toDouble() / i.rate) * 1000).toLong() + 150L)
            auditioning = false
        }
    }
    Column(modifier, verticalArrangement = Arrangement.spacedBy(12.dp)) {
        Row(Modifier.weight(1f).fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(24.dp)) {
            Column(Modifier.weight(1f).fillMaxHeight(), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                Lcd(
                    ui.lcdTheme.palette, Modifier.fillMaxWidth().weight(1f),
                    onLongPress = { ui.openMenu(UiMenu.PALETTE) }, onBounds = ui::reportLcdBounds,
                ) {
                    SampleLcd(ui, i)
                    LcdConfirmBand(ui)
                }
                SampleFKeys(ui, i, auditioning) { auditioning = it }
            }
            SampleSide(ui, i, Modifier.width(330.dp).fillMaxHeight())
        }
        TransportRow(ui)
    }
}

// ---------------------------------------------------------------------------------------------
// LCD
// ---------------------------------------------------------------------------------------------

private fun fmtRate(rate: Int) = if (rate % 1000 == 0) "${rate / 1000}k" else String.format(Locale.US, "%.1fk", rate / 1000.0)

private fun fmtCh(ch: Int) = if (ch == 2) "ST" else if (ch == 1) "MONO" else "${ch}CH"

@Composable
private fun SampleLcd(ui: Mk2Ui, info: SampleEditInfo?) {
    Column(Modifier.fillMaxSize()) {
        val has = info != null && info.hasSample
        LcdTitleBar(
            if (has) "== SAMPLE EDIT ==  ${info!!.name}" else "== SAMPLE EDIT ==",
            when {
                !has -> ""
                info!!.busy -> "ANALIZANDO…"
                else -> String.format(Locale.US, "%.3fs %s %s", info.durationSec, fmtRate(info.rate), fmtCh(info.channels))
            },
        )
        if (!has) {
            NoSamplePanel(ui, info)
        } else {
            val inf = info!!
            ChopBar(ui, inf)
            StretchBar(ui, inf)
            // La vista (zoom y desplazamiento) vive mientras no cambie el sample (slot o nº de frames).
            val view = remember(inf.slot, inf.frames) { WaveView() }
            val stamp = "${inf.slot}|${inf.name}|${inf.frames}|${inf.cropUndo}|${inf.applyUndo}|${ui.waveVersion}"
            WaveEditor(ui, inf, view, stamp, Modifier.weight(1f).fillMaxWidth().padding(horizontal = 8.dp, vertical = 2.dp))
            Ruler(inf, view, Modifier.padding(horizontal = 8.dp))
            MiniMap(ui, inf, view, stamp, Modifier.fillMaxWidth().padding(horizontal = 8.dp, vertical = 4.dp).height(48.dp))
        }
    }
}

@Composable
private fun NoSamplePanel(ui: Mk2Ui, info: SampleEditInfo?) {
    Column(
        Modifier.fillMaxSize().padding(24.dp),
        verticalArrangement = Arrangement.spacedBy(14.dp, Alignment.CenterVertically),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        LcdText("Carga un sample en el pad", size = 40.sp)
        val slot = info?.slot?.takeIf { it >= 0 } ?: ui.effectiveSlot
        if (slot >= 0) LcdText("PAD ${slotLabel(slot)} VACÍO", size = 26.sp)
        LcdButton("BROWSE", { ui.cmd { setMode("browse") } }, Modifier.width(220.dp))
    }
}

// ---------------------------------------------------------------------------------------------
// Barra de troceo
// ---------------------------------------------------------------------------------------------

private val ChopModes = listOf("equal" to "EQUAL", "trans" to "TRANS", "bpm" to "BPM", "manual" to "MANUAL", "live" to "LIVE")
// TRIM solo se ofrece en un pad que ya es un corte (sampleEdit.trimAvail); va primero, como en el campo `chop` del MK2
private val ChopModesTrim = listOf("trim" to "TRIM") + ChopModes

@Composable
private fun ChopBar(ui: Mk2Ui, info: SampleEditInfo) {
    fun chop(mode: String = info.chop, count: Int = info.count, sens: Float = info.sens, bars: Int = info.bars) {
        ui.cmd { sampleChop(mode, count, sens, bars) }
    }
    Column(Modifier.fillMaxWidth().padding(horizontal = 8.dp, vertical = 4.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(4.dp), verticalAlignment = Alignment.CenterVertically) {
            (if (info.trimAvail) ChopModesTrim else ChopModes).forEach { (id, label) ->
                LcdChoice(label, info.chop == id, { chop(mode = id) }, Modifier.weight(1f))
            }
        }
        Row(Modifier.fillMaxWidth().height(if (info.isLive || info.isManual) 52.dp else 44.dp), horizontalArrangement = Arrangement.spacedBy(6.dp), verticalAlignment = Alignment.CenterVertically) {
            if (info.trim) {
                // TRIM: el pad ya es un corte (no se vuelve a trocear). START/END = región del pad; con LINK, mover un
                // borde arrastra el borde adyacente del pad vecino que comparte el sample.
                LcdChoice(if (info.link) "LINK ON" else "LINK OFF", info.link, { ui.cmd { sampleSetLink(!info.link) } }, Modifier.width(170.dp))
                LcdText(
                    "AJUSTA START/END · ${info.neighbors.size} VECINOS",
                    Modifier.padding(start = 6.dp), size = 22.sp,
                )
            } else if (info.isLive) {
                // LIVE CHOP: PLAY lanza la región start..end por la preescucha; tocar la onda (o los pads) mientras suena
                // pone un marcador en el cabezal. El núcleo asigna el siguiente pad libre al tocar la onda.
                LcdButton(
                    if (info.livePlaying) "■ STOP" else "PLAY", { ui.cmd { sampleLiveToggle() } },
                    Modifier.width(190.dp), inverse = info.livePlaying, size = 34.sp,
                )
                LcdChoice(if (info.snap) "SNAP ON" else "SNAP OFF", info.snap, { ui.cmd { sampleSetSnap(!info.snap) } }, Modifier.width(150.dp))
                LcdChoice(if (info.thru) "THRU" else "SLICE", info.thru, { ui.cmd { sampleSetThru(!info.thru) } }, Modifier.width(100.dp))
                LcdButton("DESHACER", { ui.cmd { sampleLiveUndo() } }, Modifier.width(150.dp), enabled = info.liveUndo, size = 24.sp)
                LcdText("MARC ${info.liveCount}/16  TOCA LA ONDA", Modifier.padding(start = 6.dp), size = 22.sp)
            } else if (info.isManual) {
                // MANUAL secuencial (MPC): con PLAY sonando, cada CHOP (o toque en la onda, o pad) añade un corte en el cabezal
                LcdButton(
                    if (info.livePlaying) "■ STOP" else "PLAY", { ui.cmd { sampleLiveToggle() } },
                    Modifier.width(150.dp), inverse = info.livePlaying, size = 34.sp,
                )
                LcdButton("CHOP", { ui.cmd { sampleLiveHit(-1) } }, Modifier.width(150.dp), enabled = info.livePlaying, size = 34.sp)
                LcdChoice(if (info.snap) "SNAP ON" else "SNAP OFF", info.snap, { ui.cmd { sampleSetSnap(!info.snap) } }, Modifier.width(140.dp))
                LcdChoice(if (info.thru) "THRU" else "SLICE", info.thru, { ui.cmd { sampleSetThru(!info.thru) } }, Modifier.width(100.dp))
                LcdButton("DESHACER", { ui.cmd { sampleLiveUndo() } }, Modifier.width(140.dp), enabled = info.liveUndo, size = 24.sp)
                LcdText("CORTES ${info.slices.size}", Modifier.padding(start = 6.dp), size = 22.sp)
            } else {
                LcdChoice("−", false, { chop(count = (info.count - 1).coerceAtLeast(1)) }, Modifier.width(48.dp), size = 28.sp)
                Box(Modifier.width(52.dp), contentAlignment = Alignment.Center) { LcdText("${info.count}", size = 30.sp) }
                LcdChoice("+", false, { chop(count = (info.count + 1).coerceAtMost(64)) }, Modifier.width(48.dp), size = 28.sp)
                listOf(4, 8, 16, 32).forEach { n ->
                    LcdChoice("$n", info.count == n, { chop(count = n) }, Modifier.width(48.dp))
                }
                when (info.chop) {
                    "trans" -> LcdSlider(
                        info.sens, { chop(sens = it) }, Modifier.weight(1f).padding(start = 6.dp),
                        label = { "SENS ${(it * 100).roundToInt()}" },
                    )
                    "bpm" -> {
                        LcdText("COMP:", Modifier.padding(start = 6.dp), size = 22.sp)
                        listOf(1, 2, 4, 8).forEach { b ->
                            LcdChoice("$b", info.bars == b, { chop(bars = b) }, Modifier.width(44.dp))
                        }
                        if (info.bpm > 0) LcdText(String.format(Locale.US, "~%.1f", info.bpm), Modifier.padding(start = 4.dp), size = 22.sp)
                    }
                }
            }
        }
    }
}

private val StretchModes = listOf("off" to "OFF", "tape" to "TAPE", "beats" to "BEATS", "smooth" to "SMOOTH")
private val StretchLens = listOf(0.25f to "1/4", 0.5f to "1/2", 1f to "1", 2f to "2", 3f to "3", 4f to "4", 6f to "6", 8f to "8", 16f to "16")

/** STRETCH del pad: modo y largo en compases por toques, con la razón resultante o el estado del render. */
@Composable
private fun StretchBar(ui: Mk2Ui, info: SampleEditInfo) {
    val on = info.stretch != "off"
    Row(
        Modifier.fillMaxWidth().padding(horizontal = 8.dp).height(40.dp),
        horizontalArrangement = Arrangement.spacedBy(4.dp), verticalAlignment = Alignment.CenterVertically,
    ) {
        LcdText("STRETCH", size = 22.sp)
        StretchModes.forEach { (id, label) ->
            LcdChoice(label, info.stretch == id, { ui.cmd { padSetStretch(info.slot, id) } }, Modifier.weight(1.6f))
        }
        if (on) {
            StretchLens.forEach { (bars, label) ->
                LcdChoice(label, info.stretchBars == bars, { ui.cmd { padSetStretchBars(info.slot, bars) } }, Modifier.weight(1f))
            }
            val ratio = String.format(Locale.US, "x%.2f", info.stretchRatio)
            val state = when (info.stretchState) {
                "ready", "tape" -> "COMP $ratio"
                "rendering" -> "CALCULANDO…"
                "range" -> "FUERA $ratio"
                "toolong" -> "MÁX 90 s"
                "mem" -> "SIN MEMORIA"
                else -> ""
            }
            Box(Modifier.width(150.dp), contentAlignment = Alignment.CenterEnd) { LcdText(state, size = 22.sp) }
        } else {
            LcdText("AJUSTA LA REGIÓN A COMPASES DEL TEMPO", Modifier.weight(9f).padding(start = 6.dp), size = 22.sp)
        }
    }
}

/** Deslizador 0..1 en estilo LCD; [onFinish] se llama al soltar (el análisis de TRANS tarda). */
@Composable
private fun LcdSlider(value: Float, onFinish: (Float) -> Unit, modifier: Modifier = Modifier, label: (Float) -> String) {
    val p = LocalLcdPalette.current
    var v by remember(value) { mutableFloatStateOf(value) }
    val finish by rememberUpdatedState(onFinish)
    Row(modifier.fillMaxHeight(), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        LcdText(label(v), size = 22.sp)
        Canvas(
            Modifier
                .weight(1f)
                .height(44.dp)
                .pointerInput(Unit) {
                    awaitEachGesture {
                        val d = awaitFirstDown(requireUnconsumed = false)
                        d.consume()
                        v = (d.position.x / size.width).coerceIn(0f, 1f)
                        while (true) {
                            val c = awaitPointerEvent().changes.firstOrNull()
                            if (c == null || !c.pressed) break
                            v = (c.position.x / size.width).coerceIn(0f, 1f)
                            c.consume()
                        }
                        finish(v)
                    }
                },
        ) {
            val bw = 2.dp.toPx()
            val top = size.height / 2 - 9.dp.toPx()
            drawRect(p.ink, Offset(bw / 2, top), Size(size.width - bw, 18.dp.toPx()), style = Stroke(bw))
            drawRect(p.ink, Offset(bw, top + bw), Size((size.width - 2 * bw) * v, 18.dp.toPx() - 2 * bw))
            val hx = (size.width * v).coerceIn(6.dp.toPx(), size.width - 6.dp.toPx())
            drawRect(p.ink, Offset(hx - 5.dp.toPx(), 4.dp.toPx()), Size(10.dp.toPx(), size.height - 8.dp.toPx()))
            drawRect(p.lit, Offset(hx - 1.dp.toPx(), 10.dp.toPx()), Size(2.dp.toPx(), size.height - 20.dp.toPx()))
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Vista (zoom y desplazamiento) y picos
// ---------------------------------------------------------------------------------------------

/** Vista de la onda en fracciones 0..1 del sample completo. Independiente del zoom del MK2. */
@Stable
private class WaveView {
    var vs by mutableFloatStateOf(0f)
    var span by mutableFloatStateOf(1f)

    fun set(start: Float, newSpan: Float, minSpan: Float) {
        val s = newSpan.coerceIn(minSpan, 1f)
        span = s
        vs = start.coerceIn(0f, 1f - s)
    }

    fun centerOn(frac: Float) {
        vs = (frac - span / 2).coerceIn(0f, 1f - span)
    }
}

/** Picos [peaks] del tramo [from, to) del sample, ya calculados por el núcleo. */
private class PeaksTile(val from: Int, val to: Int, val peaks: FloatArray)

private class DragState(val kind: Int, val index: Int, val frame: Int)

private const val DRAG_START = 0
private const val DRAG_END = 1
private const val DRAG_SLICE = 2
private const val DRAG_CURSOR = 3
private const val MIN_SPAN_FRAMES = 64f

/** Trozos de [AwaitPointerEventScope]: pellizco con dos dedos (zoom) y su centro (desplazamiento). */
private suspend fun AwaitPointerEventScope.pinchLoop(onPinch: (prevCx: Float, cx: Float, factor: Float) -> Unit) {
    while (true) {
        val ev = awaitPointerEvent()
        val pr = ev.changes.filter { it.pressed }
        if (pr.isEmpty()) break
        if (pr.size >= 2) {
            val a = pr[0]
            val b = pr[1]
            val dist = (a.position - b.position).getDistance()
            val prev = (a.previousPosition - b.previousPosition).getDistance()
            val factor = if (prev > 8f) dist / prev else 1f
            onPinch((a.previousPosition.x + b.previousPosition.x) / 2f, (a.position.x + b.position.x) / 2f, factor)
        }
        pr.forEach { it.consume() }
    }
}

@Composable
private fun WaveEditor(ui: Mk2Ui, info: SampleEditInfo, view: WaveView, stamp: String, modifier: Modifier) {
    val p = LocalLcdPalette.current
    val haptic = LocalHapticFeedback.current
    val measurer = rememberTextMeasurer()
    val infoState by rememberUpdatedState(info)
    var widthPx by remember { mutableIntStateOf(0) }
    var tile by remember(stamp) { mutableStateOf<PeaksTile?>(null) }
    var drag by remember { mutableStateOf<DragState?>(null) }
    var dragActive by remember { mutableStateOf(false) }
    var releaseTick by remember { mutableIntStateOf(0) }
    // Al soltar, la vista previa del arrastre se mantiene un instante hasta que el sondeo trae el valor del núcleo.
    LaunchedEffect(releaseTick) {
        if (releaseTick > 0) {
            delay(150)
            if (!dragActive) drag = null
        }
    }
    val frames = info.frames
    val minSpan = (MIN_SPAN_FRAMES / frames).coerceIn(1e-6f, 1f)

    // Picos de la vista actual: se piden con 90 ms de calma (debounce) y con caché LRU en Mk2Ui; mientras llegan
    // se sigue dibujando el último tramo, reescalado a la vista actual.
    LaunchedEffect(stamp, widthPx) {
        if (widthPx <= 0) return@LaunchedEffect
        val buckets = widthPx.coerceIn(64, 4096)
        snapshotFlow {
            val from = (view.vs * frames).roundToInt().coerceIn(0, frames - 1)
            val to = ((view.vs + view.span) * frames).roundToInt().coerceIn(from + 1, frames)
            from to to
        }.collectLatest { (from, to) ->
            if (ui.cachedPeaksRange(stamp, info.slot, from, to, buckets) == null) delay(90)
            val pk = ui.loadPeaksRange(stamp, info.slot, from, to, buckets)
            if (pk.isNotEmpty()) tile = PeaksTile(from, to, pk)
        }
    }
    // Si el MK2 mueve el cursor fuera de la vista, la vista lo sigue.
    LaunchedEffect(info.cursor, frames) {
        val c = info.cursor.toFloat() / frames
        if (c < view.vs || c > view.vs + view.span) view.centerOn(c)
    }

    // LIVE sonando con zoom: la vista sigue al cabezal (se recoloca al acercarse a un borde)
    LaunchedEffect(info.playhead, info.livePlaying) {
        if (info.livePlaying && info.playhead >= 0 && view.span < 1f) {
            val c = info.playhead.toFloat() / frames
            if (c < view.vs + view.span * 0.1f || c > view.vs + view.span * 0.8f) view.centerOn((c + view.span * 0.3f).coerceAtMost(1f))
        }
    }
    Canvas(
        modifier
            .onSizeChanged { widthPx = it.width }
            .pointerInput(frames) {
                val handleR = 24.dp.toPx() // área táctil de 48 dp
                val tagTop = 0.5f
                var lastTapAt = 0L // doble toque: instante y posición del toque anterior
                var lastTapX = 0f
                awaitEachGesture {
                    val w = size.width.toFloat()
                    val h = size.height.toFloat()
                    val inf0 = infoState
                    fun xOf(f: Int) = ((f.toFloat() / frames - view.vs) / view.span) * w
                    fun frameOf(x: Float) = ((view.vs + x / w * view.span) * frames).roundToInt().coerceIn(0, frames)

                    // Qué hay bajo el dedo: abajo manda Start/End, arriba los slices.
                    fun hit(x: Float, y: Float): DragState? {
                        val inf = infoState
                        val end = if (inf.end > 0) inf.end else frames
                        var bestSE: DragState? = null
                        var dSE = handleR
                        for ((k, f) in listOf(DRAG_START to inf.start, DRAG_END to end)) {
                            val d = abs(xOf(f) - x)
                            if (d <= dSE) { dSE = d; bestSE = DragState(k, 0, f) }
                        }
                        var bestSl: DragState? = null
                        var dSl = handleR
                        if (!inf.trim) inf.slices.forEachIndexed { i, f ->
                            val d = abs(xOf(f) - x)
                            if (d <= dSl) { dSl = d; bestSl = DragState(DRAG_SLICE, i, f) }
                        }
                        return if (y > h * tagTop) bestSE ?: bestSl else bestSl ?: bestSE
                    }

                    fun applyPinch(prevCx: Float, cx: Float, factor: Float) {
                        val newSpan = (view.span / factor).coerceIn(minSpan, 1f)
                        val anchor = view.vs + prevCx / w * view.span
                        view.set(anchor - cx / w * newSpan, newSpan, minSpan)
                    }

                    val down = awaitFirstDown(requireUnconsumed = false)
                    down.consume()
                    val target = hit(down.position.x, down.position.y)
                    val slop = viewConfiguration.touchSlop
                    var outcome = -1 // 0 = soltó, 1 = se movió, 2 = segundo dedo
                    val inTime = withTimeoutOrNull(viewConfiguration.longPressTimeoutMillis) {
                        while (outcome < 0) {
                            val ev = awaitPointerEvent()
                            if (ev.changes.count { it.pressed } >= 2) {
                                outcome = 2
                            } else {
                                val c = ev.changes.firstOrNull { it.id == down.id }
                                if (c == null || !c.pressed) outcome = 0
                                else if ((c.position - down.position).getDistance() > slop) outcome = 1
                            }
                        }
                        true
                    }
                    when {
                        inTime == null -> {
                            // Pulsación larga: quitar el slice bajo el dedo.
                            if (target != null && target.kind == DRAG_SLICE) {
                                haptic.performHapticFeedback(HapticFeedbackType.LongPress)
                                val idx = target.index
                                ui.cmd { sliceRemove(idx) }
                            }
                            while (true) {
                                if (awaitPointerEvent().changes.none { it.pressed }) break
                            }
                        }
                        outcome == 2 -> pinchLoop(::applyPinch)
                        outcome == 1 -> {
                            var last = 0L
                            var pinched = false
                            dragActive = true
                            var cur = target
                            while (true) {
                                val ev = awaitPointerEvent()
                                val pr = ev.changes.filter { it.pressed }
                                if (pr.size >= 2) { pinched = true; break }
                                val c = ev.changes.firstOrNull { it.id == down.id }
                                if (c == null || !c.pressed) break
                                c.consume()
                                val f0 = frameOf(c.position.x)
                                if (cur != null) {
                                    val inf = infoState
                                    val end = if (inf.end > 0) inf.end else frames
                                    val f = when (cur.kind) {
                                        DRAG_START -> f0.coerceIn(0, (end - 1).coerceAtLeast(0))
                                        DRAG_END -> f0.coerceIn(min(inf.start + 1, frames), frames)
                                        else -> f0.coerceIn(
                                            if (cur.index > 0) inf.slices[cur.index - 1] + 1 else 0,
                                            if (cur.index + 1 < inf.slices.size) inf.slices[cur.index + 1] - 1 else frames,
                                        )
                                    }
                                    cur = DragState(cur.kind, cur.index, f)
                                    drag = cur
                                    val now = SystemClock.uptimeMillis()
                                    if (now - last >= 120 && cur.kind != DRAG_SLICE) {
                                        last = now
                                        if (cur.kind == DRAG_START) ui.cmd { sampleSetStart(f) } else ui.cmd { sampleSetEnd(f) }
                                    }
                                } else {
                                    // Un dedo en vacío: mover el cursor.
                                    cur = null
                                    drag = DragState(DRAG_CURSOR, 0, f0)
                                    val now = SystemClock.uptimeMillis()
                                    if (now - last >= 80) { last = now; ui.cmd { sampleSetCursor(f0) } }
                                }
                            }
                            val d = drag
                            if (pinched) {
                                drag = null
                                pinchLoop(::applyPinch)
                            } else if (d != null) {
                                val f = d.frame
                                when (d.kind) {
                                    DRAG_START -> ui.cmd { sampleSetStart(f) }
                                    DRAG_END -> ui.cmd { sampleSetEnd(f) }
                                    DRAG_SLICE -> { val i = d.index; ui.cmd { sliceMove(i, f) } }
                                    else -> ui.cmd { sampleSetCursor(f) }
                                }
                            }
                            // El estado del núcleo llega con el siguiente sondeo; se suelta la vista previa tras él.
                            dragActive = false
                            releaseTick++
                        }
                        else -> {
                            // Toque: sobre un marcador no hace nada; si no, selecciona y escucha el slice o (doble toque) añade uno.
                            if ((inf0.isLive || inf0.isManual) && inf0.livePlaying) {
                                // LIVE / MANUAL sonando: cualquier toque marca el cabezal (LIVE: siguiente pad libre; MANUAL: nuevo corte)
                                haptic.performHapticFeedback(HapticFeedbackType.LongPress)
                                ui.cmd { sampleLiveHit(-1) }
                            } else if (target == null) {
                                val f = frameOf(down.position.x)
                                val now = SystemClock.uptimeMillis()
                                if (!inf0.trim && now - lastTapAt <= 350 && abs(down.position.x - lastTapX) < 40.dp.toPx()) {
                                    lastTapAt = 0L
                                    ui.cmd { sliceAdd(f) }
                                } else {
                                    lastTapAt = now
                                    lastTapX = down.position.x
                                    val inf = inf0
                                    val idx = inf.slices.indices.lastOrNull { inf.slices[it] <= f }
                                    if (idx != null && f < inf.sliceEnd(idx)) {
                                        // En LIVE el slice 0 es start (sin pad) y la audición se pide por pad
                                        val a = if (inf.isLive) inf.slicePad.getOrElse(idx) { -1 } else idx
                                        // TRIM: tocar la región golpea el pad seleccionado (sampleAudition(a) sería el pad 1 del banco)
                                        if (a >= 0) ui.cmd { sampleSelectSlice(idx); if (inf.trim) sampleAuditionSlice(a) else sampleAudition(a) }
                                    }
                                }
                            }
                        }
                    }
                }
            },
    ) {
        val w = size.width
        val h = size.height
        val bw = 2.dp.toPx()
        fun xOf(f: Int) = ((f.toFloat() / frames - view.vs) / view.span) * w
        val d = drag
        val endBase = if (info.end > 0) info.end else frames
        val startF = if (d?.kind == DRAG_START) d.frame else info.start
        val endF = if (d?.kind == DRAG_END) d.frame else endBase
        val slices = if (d?.kind == DRAG_SLICE) info.slices.mapIndexed { i, f -> if (i == d.index) d.frame else f } else info.slices
        val cursorF = if (d?.kind == DRAG_CURSOR) d.frame else info.cursor
        fun sliceEndF(i: Int) = if (i + 1 < slices.size) slices[i + 1] else endF

        val t = tile
        fun drawBars(color: androidx.compose.ui.graphics.Color) {
            if (t == null) {
                drawRect(color, Offset(0f, h / 2 - 1.dp.toPx()), Size(w, 2.dp.toPx()))
                return
            }
            val n = t.peaks.size
            val step = (t.to - t.from).toFloat() / n
            val maxH = h * 0.88f
            val minH = 3.dp.toPx()
            for (i in 0 until n) {
                val x0 = xOf((t.from + i * step).roundToInt())
                val x1 = xOf((t.from + (i + 1) * step).roundToInt())
                if (x1 < 0f || x0 > w) continue
                val bh = max(minH, t.peaks[i].coerceIn(0f, 1f) * maxH)
                drawRect(color, Offset(x0, h / 2 - bh / 2), Size(max(1f, (x1 - x0) * 0.85f), bh))
            }
        }

        // Fondo, onda y slice seleccionado en vídeo inverso.
        drawBars(p.ink)
        val sel = info.sel
        var selL = 0f
        var selR = 0f
        if (sel in slices.indices) {
            selL = xOf(slices[sel]).coerceIn(0f, w)
            selR = xOf(sliceEndF(sel)).coerceIn(0f, w)
            if (selR > selL) {
                drawRect(p.ink, Offset(selL, 0f), Size(selR - selL, h))
                clipRect(selL, 0f, selR, h) { drawBars(p.lit) }
            }
        }
        // Lo que queda fuera de Start..End se atenúa.
        val sx = xOf(startF).coerceIn(0f, w)
        val ex = xOf(endF).coerceIn(0f, w)
        if (sx > 0f) drawRect(p.bgBottom.copy(alpha = 0.7f), Offset.Zero, Size(sx, h))
        if (ex < w) drawRect(p.bgBottom.copy(alpha = 0.7f), Offset(ex, 0f), Size(w - ex, h))
        drawRect(p.ink, Offset(bw / 2, bw / 2), Size(w - bw, h - bw), style = Stroke(bw))

        // Slices numerados (arriba).
        val tagStyle = TextStyle(fontFamily = Vt323, fontSize = 20.sp, color = p.lit)
        val tagStyleInk = TextStyle(fontFamily = Vt323, fontSize = 20.sp, color = p.ink)
        slices.forEachIndexed { i, f ->
            if (info.trim) return@forEachIndexed  // TRIM: el único "corte" es Start (ya tiene su asa)
            val x = xOf(f)
            if (x < -2f || x > w + 2f) return@forEachIndexed
            // LIVE: el corte 0 es start (lo dibuja su asa) y cada marcador lleva el número de su pad
            if (info.isLive && info.slicePad.getOrElse(i) { -1 } < 0) return@forEachIndexed
            val onSel = sel in slices.indices && (i == sel || i == sel + 1)
            val lineColor = if (onSel) p.lit else p.ink
            drawLine(lineColor, Offset(x, 0f), Offset(x, h), strokeWidth = 2.dp.toPx())
            val label = if (info.isLive) "${info.slicePad[i] + 1}" else "${i + 1}"
            val tw = (8 + 9 * label.length).dp.toPx()
            val th = 22.dp.toPx()
            val tx = x + 1.dp.toPx()
            val tagOnInk = !(i == sel)
            drawRect(if (tagOnInk) p.ink else p.lit, Offset(tx, bw), Size(tw, th))
            drawText(measurer, label, Offset(tx + 4.dp.toPx(), bw + 1.dp.toPx()), if (tagOnInk) tagStyle else tagStyleInk)
        }

        // TRIM: inicio de los otros pads que comparten el sample, tenue y punteado, con su número de pad (el del banco
        // actual; de otro banco, su etiqueta "B03"). Con LINK, durante el arrastre de End el vecino adyacente lo sigue.
        if (info.trim) {
            val nbStyle = TextStyle(fontFamily = Vt323, fontSize = 18.sp, color = p.ink)
            info.neighbors.forEach { nb ->
                val fr = if (info.link && d?.kind == DRAG_END && abs(nb.frame - endBase) <= 1) d.frame else nb.frame
                val x = xOf(fr)
                if (x < -2f || x > w + 2f) return@forEach
                drawLine(
                    p.ink.copy(alpha = 0.55f), Offset(x, 0f), Offset(x, h), strokeWidth = 2.dp.toPx(),
                    pathEffect = PathEffect.dashPathEffect(floatArrayOf(4.dp.toPx(), 8.dp.toPx())),
                )
                val label = if (nb.pad / 16 == info.slot / 16) "${nb.pad % 16 + 1}" else slotLabel(nb.pad)
                val tw = (6 + 8 * label.length).dp.toPx()
                val ty = h * 0.42f
                drawRect(p.ink.copy(alpha = 0.55f), Offset(x + 1.dp.toPx(), ty), Size(tw, 20.dp.toPx()))
                drawText(measurer, label, Offset(x + 4.dp.toPx(), ty), tagStyle.copy(fontSize = nbStyle.fontSize))
            }
        }

        // Asas de Start (bandera a la derecha) y End (a la izquierda), abajo.
        fun handle(x: Float, right: Boolean, label: String) {
            if (x < -2f || x > w + 2f) return
            drawLine(p.ink, Offset(x, 0f), Offset(x, h), strokeWidth = 3.dp.toPx())
            val fw = 22.dp.toPx()
            val fh = 22.dp.toPx()
            val left = if (right) x else x - fw
            drawRect(p.ink, Offset(left, h - fh - bw), Size(fw, fh))
            drawText(measurer, label, Offset(left + 5.dp.toPx(), h - fh - bw + 1.dp.toPx()), tagStyle)
        }
        handle(xOf(startF), true, "S")
        handle(xOf(endF), false, "E")

        // Cabezal de LIVE: línea gruesa con triángulo arriba, se mueve con cada sondeo.
        if (info.livePlaying && info.playhead >= 0) {
            val px = xOf(info.playhead)
            if (px in 0f..w) {
                drawLine(p.lit, Offset(px, 0f), Offset(px, h), strokeWidth = 6.dp.toPx())
                drawLine(p.ink, Offset(px, 0f), Offset(px, h), strokeWidth = 3.dp.toPx())
                drawRect(p.ink, Offset(px - 6.dp.toPx(), 0f), Size(12.dp.toPx(), 8.dp.toPx()))
            }
        }

        // Cursor: línea clara bajo una oscura para que se vea sobre el vídeo inverso.
        val cx = xOf(cursorF)
        if (cx in 0f..w) {
            drawLine(p.lit, Offset(cx, 0f), Offset(cx, h), strokeWidth = 4.dp.toPx())
            drawLine(
                p.ink, Offset(cx, 0f), Offset(cx, h), strokeWidth = 2.dp.toPx(),
                pathEffect = PathEffect.dashPathEffect(floatArrayOf(8.dp.toPx(), 5.dp.toPx())),
            )
        }
    }
}

/** Regla de tiempo bajo la onda: 5 marcas de la vista actual (lee `view`, así solo recompone la regla). */
@Composable
private fun Ruler(info: SampleEditInfo, view: WaveView, modifier: Modifier) {
    val dur = info.durationSec
    Row(modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
        for (k in 0..4) {
            val t = (view.vs + view.span * k / 4f) * dur
            LcdText(String.format(Locale.US, "%.3f", t), size = 20.sp)
        }
    }
}

/** Minionda de todo el sample con el rectángulo de la vista: tocar o arrastrar lo centra donde esté el dedo. */
@Composable
private fun MiniMap(ui: Mk2Ui, info: SampleEditInfo, view: WaveView, stamp: String, modifier: Modifier) {
    val p = LocalLcdPalette.current
    var widthPx by remember { mutableIntStateOf(0) }
    var peaks by remember(stamp) { mutableStateOf(FloatArray(0)) }
    LaunchedEffect(stamp, widthPx) {
        if (widthPx > 0) peaks = ui.loadPeaksRange(stamp, info.slot, 0, info.frames, (widthPx / 2).coerceIn(32, 1024))
    }
    val frames = info.frames
    val start = info.start
    val end = if (info.end > 0) info.end else frames
    val slices = info.slices
    Canvas(
        modifier
            .onSizeChanged { widthPx = it.width }
            .pointerInput(Unit) {
                awaitEachGesture {
                    val d = awaitFirstDown(requireUnconsumed = false)
                    d.consume()
                    view.centerOn((d.position.x / size.width).coerceIn(0f, 1f))
                    while (true) {
                        val c = awaitPointerEvent().changes.firstOrNull { it.id == d.id }
                        if (c == null || !c.pressed) break
                        view.centerOn((c.position.x / size.width).coerceIn(0f, 1f))
                        c.consume()
                    }
                }
            },
    ) {
        val w = size.width
        val h = size.height
        val bw = 2.dp.toPx()
        drawRect(p.ink, Offset(bw / 2, bw / 2), Size(w - bw, h - bw), style = Stroke(bw))
        val n = peaks.size
        if (n > 0) {
            val slot = w / n
            for (i in 0 until n) {
                val bh = max(2.dp.toPx(), peaks[i].coerceIn(0f, 1f) * (h - 8.dp.toPx()))
                drawRect(p.ink, Offset(i * slot, h / 2 - bh / 2), Size(max(1f, slot * 0.8f), bh))
            }
        }
        val sx = start.toFloat() / frames * w
        val ex = end.toFloat() / frames * w
        drawRect(p.bgBottom.copy(alpha = 0.7f), Offset.Zero, Size(sx.coerceAtLeast(0f), h))
        drawRect(p.bgBottom.copy(alpha = 0.7f), Offset(ex, 0f), Size((w - ex).coerceAtLeast(0f), h))
        slices.forEach { f ->
            val x = f.toFloat() / frames * w
            drawLine(p.ink, Offset(x, h * 0.55f), Offset(x, h), strokeWidth = 1.5.dp.toPx())
        }
        val vx = view.vs * w
        val vw = max(view.span * w, 6.dp.toPx())
        drawRect(p.ink.copy(alpha = 0.18f), Offset(vx, 0f), Size(vw, h))
        drawRect(p.ink, Offset(vx + bw / 2, bw / 2), Size(vw - bw, h - bw), style = Stroke(3.dp.toPx()))
    }
}

// ---------------------------------------------------------------------------------------------
// Teclas F
// ---------------------------------------------------------------------------------------------

@Composable
private fun SampleFKeys(ui: Mk2Ui, info: SampleEditInfo?, auditioning: Boolean, setAuditioning: (Boolean) -> Unit) {
    val has = info != null && info.hasSample
    val n = info?.slices?.size ?: 0
    val sel = info?.sel ?: -1
    val trim = info?.trim == true
    fun go(delta: Int) {
        if (n <= 0) return
        val idx = if (sel !in 0 until n) (if (delta > 0) 0 else n - 1) else (sel + delta + n) % n
        // En LIVE el slice 0 es start (sin pad) y la audición se pide por pad
        val a = if (info != null && info.isLive) info.slicePad.getOrElse(idx) { -1 } else idx
        ui.cmd { sampleSelectSlice(idx); if (a >= 0) sampleAuditionSlice(a) }
    }
    FKeyRow(
        listOf(
            FKey("◄ SLICE", enabled = has && n > 0 && !trim, onPress = { go(-1) }),
            FKey("SLICE ►", enabled = has && n > 0 && !trim, onPress = { go(1) }),
            // PLAY de la página: región start..end por la preescucha con el cabezal (cualquier troceo; no toca el transporte)
            FKey(if (info?.livePlaying == true) "■ PARAR" else "PLAY", enabled = has, active = info?.livePlaying == true, onPress = {
                ui.cmd { sampleLiveToggle() }
            }),
            FKey("APLICAR → PADS", enabled = has && n > 0 && !trim, onPress = { ui.openMenu(UiMenu.SAMPLE_APPLY) }),
            if (info?.cropUndo == true) {
                FKey("DESHACER", enabled = has, onPress = {
                    // Deshacer el recorte = la acción "undo" de la página del núcleo; sin ella, sampleCrop() alterna.
                    val idx = ui.core.page?.indexOf("undo") ?: -1
                    if (idx >= 0) ui.cmd { focusField(idx); pressEnter() } else ui.cmd { sampleCrop() }
                })
            } else {
                FKey("RECORTAR", enabled = has, onPress = { ui.openMenu(UiMenu.SAMPLE_CROP) })
            },
            FKey("LIMPIAR SLICES", enabled = has && n > 0 && !trim, onPress = { ui.cmd { sliceClear() } }),
        ),
    )
}

// ---------------------------------------------------------------------------------------------
// Panel derecho: minirejilla 4x4 e información
// ---------------------------------------------------------------------------------------------

@Composable
private fun SampleSide(ui: Mk2Ui, info: SampleEditInfo?, modifier: Modifier) {
    Column(modifier, verticalArrangement = Arrangement.spacedBy(12.dp)) {
        SliceGrid(ui, info)
        VideoImportPanel(ui)
        Lcd(ui.lcdTheme.palette, Modifier.fillMaxWidth().weight(1f)) {
            InfoPanel(info)
        }
    }
}

/** Minirejilla 4x4: cada pad hace sonar un slice (1..16) y lleva su número (en TRIM, el pad del banco). */
@Composable
private fun SliceGrid(ui: Mk2Ui, info: SampleEditInfo?) {
    val n = info?.slices?.size ?: 0
    val sel = info?.sel ?: -1
    Column(Modifier.fillMaxWidth(), verticalArrangement = Arrangement.spacedBy(6.dp)) {
        PadRows.forEach { row ->
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                row.forEach { k ->
                    val idx = k - 1
                    val live = info?.isLive == true
                    // LIVE: el pad k marca el cabezal si suena la preescucha y, parado, escucha su región
                    HardKey(
                        label = String.format(Locale.US, "%02d", k),
                        onClick = { if (live) ui.cmd { sampleLiveHit(idx) } else ui.cmd { sampleAudition(idx) } },
                        modifier = Modifier.weight(1f),
                        height = 52.dp,
                        shadow = 2.dp,
                        // TRIM: la rejilla son los 16 pads del banco (cada uno su corte), no los slices
                        enabled = if (live || info?.trim == true) info?.hasSample == true else idx < n,
                        active = when {
                            live -> (info?.markerOfPad(idx) ?: -1).let { it >= 0 && it == sel }
                            info?.trim == true -> info.slot >= 0 && info.slot % 16 == idx
                            else -> idx == sel
                        },
                    )
                }
            }
        }
    }
}

@Composable
private fun InfoPanel(info: SampleEditInfo?) {
    Column(Modifier.fillMaxSize().padding(12.dp), verticalArrangement = Arrangement.spacedBy(2.dp)) {
        if (info == null || !info.hasSample) {
            LcdText("SIN SAMPLE", size = 28.sp)
            return@Column
        }
        LcdText(info.name.ifEmpty { "--" }, size = 30.sp, overflow = TextOverflow.Ellipsis, inverse = true)
        LcdText(String.format(Locale.US, "DUR   %.3f s", info.durationSec), size = 26.sp)
        LcdText(String.format(Locale.US, "RATE  %.1f kHz", info.rate / 1000.0), size = 26.sp)
        LcdText("CANAL ${info.channels} (${fmtCh(info.channels)})", size = 26.sp)
        LcdText(if (info.bpm > 0) String.format(Locale.US, "BPM   ~%.1f", info.bpm) else "BPM   --", size = 26.sp)
        LcdText(if (info.isLive) "MARCADORES ${info.liveCount}" else if (info.trim) "TRIM  LINK ${if (info.link) "ON" else "OFF"}" else "SLICES ${info.slices.size}", size = 26.sp)
        if (info.trim) {
            LcdText(String.format(Locale.US, "REGIÓN: %.3f s", info.sliceDurationSec(0)), size = 26.sp)
        } else if (info.isLive) {
            val pad = info.slicePad.getOrElse(info.sel) { -1 }
            if (pad >= 0) LcdText(String.format(Locale.US, "PAD %d: %.3f s", pad + 1, info.sliceDurationSec(info.sel)), size = 26.sp)
            else LcdText("SEL --", size = 26.sp)
        } else if (info.sel in info.slices.indices) {
            LcdText(String.format(Locale.US, "SEL %d: %.3f s", info.sel + 1, info.sliceDurationSec(info.sel)), size = 26.sp)
        } else {
            LcdText("SEL --", size = 26.sp)
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Previews
// ---------------------------------------------------------------------------------------------

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun SampleEditPreview() {
    val ui = remember { previewPageUi(FakeData.sampleStatusJson) }
    PreviewChassis { SampleEditScreen(ui, Modifier.fillMaxSize()) }
}

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun SampleEditEmptyPreview() {
    val ui = remember { previewPageUi(FakeData.sampleEmptyStatusJson) }
    PreviewChassis { SampleEditScreen(ui, Modifier.fillMaxSize()) }
}
