package dev.mk2.groovebox.ui.screens

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.wrapContentWidth
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.TextUnit
import android.os.SystemClock
import dev.mk2.groovebox.ui.components.LcdButton
import kotlin.math.abs
import kotlin.math.ln
import kotlin.math.pow
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.tooling.preview.Preview
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.ui.components.DragControl
import dev.mk2.groovebox.ui.components.FaderCurve
import dev.mk2.groovebox.ui.components.Lcd
import dev.mk2.groovebox.ui.components.LcdChoice
import dev.mk2.groovebox.ui.components.LcdConfirmBand
import dev.mk2.groovebox.ui.components.LcdText
import dev.mk2.groovebox.ui.components.LcdTitleBar
import dev.mk2.groovebox.ui.components.MeterBar
import dev.mk2.groovebox.ui.components.MetersEffect
import dev.mk2.groovebox.ui.components.StereoMeter
import dev.mk2.groovebox.ui.components.slotLabel
import dev.mk2.groovebox.ui.state.FxSelInfo
import dev.mk2.groovebox.ui.state.FxSlotInfo
import dev.mk2.groovebox.ui.state.MixerInfo
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.theme.LocalLcdPalette
import kotlinx.coroutines.delay
import java.util.Locale
import kotlin.math.roundToInt

/**
 * Pantalla FX (modo "fx"), estilo C, mixer tipo MPC (M6.1): selector de destino (PAD con el pad seleccionado, PGM del
 * banco visible, AUX A–D, MASTER), la cadena del destino como cajas de slot (tocar = `fxSelect`; pulsación larga y
 * arrastre horizontal = reordenar con `fxSwap`, con vista previa), chips de tipo, 4 controles grandes con el nombre
 * (`pn`) y el valor (`pv`) del núcleo (los escalonados, como una fila de pasos), MIX y el fader de vol/retorno según
 * el destino. Los controles muestran el valor local al instante y mandan al núcleo con limitación de ~30 ms; los
 * medidores se dibujan sin recomponer (ver [MetersEffect]).
 *
 * M8 (docs/m8-mezcla-pro.md §5): los tipos con más de 4 parámetros (COMP) llevan selector de página P1..PN (`fxSetPage`);
 * GEQ10/GEQ31 tienen vista de ecualizador gráfico ([GeqView]) y LIMIT sus tres controles grandes con medidor de GR
 * ([LimitView]). MIX va por el índice 32 de `fxSetParam`.
 *
 * Los datos de la cadena (`mixer.sel`) y los comandos van siempre a la cadena y slot que confirma el núcleo; la
 * selección que acaba de tocar el usuario ([Mk2Ui.fxChain]/[Mk2Ui.fxSlot]) solo adelanta el resaltado (máx. 800 ms).
 * El aviso `FX FULL 24/24` llega en `message` y se muestra en la barra de título; con la reserva llena y el slot vacío
 * los chips de tipo se ven atenuados (siguen respondiendo, para que el núcleo avise).
 */
@Composable
fun FxScreen(ui: Mk2Ui, modifier: Modifier = Modifier) {
    MetersEffect(ui)
    val mixer = ui.core.mixer
    val sel = mixer.sel
    val msg = ui.core.message
    Column(modifier, verticalArrangement = Arrangement.spacedBy(12.dp)) {
        Lcd(ui.lcdTheme.palette, Modifier.fillMaxWidth().weight(1f), onBounds = ui::reportLcdBounds) {
            Column(Modifier.fillMaxSize()) {
                LcdTitleBar(
                    "== FX · ${sel.label} ==",
                    if (msg.contains("FX FULL", ignoreCase = true)) msg else "FX ${mixer.fxUsed}/${mixer.fxMax}",
                )
                key(sel.chain) { FxBody(ui, mixer, sel) }
            }
            LcdConfirmBand(ui)
        }
        TransportRow(ui)
    }
}

/** Chips de tipo, agrupados: ecualizadores, dinámica, color/filtro, modulación y espacio (M8 añade GEQ10, GEQ31 y LIMIT). */
private val FxTypes = listOf(
    "off" to "OFF", "eq" to "EQ", "geq10" to "GEQ10", "geq31" to "GEQ31", "comp" to "COMP", "limit" to "LIMIT",
    "filter" to "FILTER", "drive" to "DRIVE", "chorus" to "CHORUS", "delay" to "DELAY", "reverb" to "REVERB", "vinyl" to "VINYL",
)

/** Índice de `fxSetParam` para MIX (M8; antes era 4). */
private const val MIX_INDEX = 32

private fun geqBands(type: String): Int = if (type == "geq10") 10 else 31

/** Destino de una cadena: 0 PAD, 1 PGM, 2 AUX, 3 MASTER. */
private fun destOf(chain: Int): Int = when { chain < 128 -> 0; chain < 136 -> 1; chain < 140 -> 2; else -> 3 }

@Composable
private fun FxBody(ui: Mk2Ui, mixer: MixerInfo, sel: FxSelInfo) {
    val chain = sel.chain
    val dest = destOf(chain)
    val slot = sel.slot.coerceIn(0, (sel.slots.size - 1).coerceAtLeast(0))
    val cur = sel.slots.getOrElse(slot) { FxSlotInfo() }
    val shownDest = destOf(ui.fxChain)

    Column(Modifier.fillMaxSize().padding(horizontal = 10.dp, vertical = 6.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
        // Destino.
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            val padSlot = if (shownDest == 0) ui.fxChain else ui.effectiveSlot
            val pgmBank = if (shownDest == 1) ui.fxChain - 128 else ui.bank
            LcdChoice("PAD ${slotLabel(padSlot)}", shownDest == 0, { ui.selectFx(ui.effectiveSlot, 0) }, Modifier.weight(1.6f), size = 24.sp)
            LcdChoice("PGM ${'A' + pgmBank.coerceIn(0, 7)}", shownDest == 1, { ui.selectFx(128 + ui.bank, 0) }, Modifier.weight(1.2f), size = 24.sp)
            for (a in 0 until 4) {
                LcdChoice("AUX ${'A' + a}", ui.fxChain == 136 + a, { ui.selectFx(136 + a, 0) }, Modifier.weight(1f), size = 24.sp)
            }
            LcdChoice("MASTER", shownDest == 3, { ui.selectFx(140, 0) }, Modifier.weight(1.4f), size = 24.sp)
        }
        // Cadena.
        ChainRow(ui, chain, sel.slots.map { it.type }, sel.slots.map { it.name }, Modifier.fillMaxWidth().height(60.dp))
        // Tipo del slot activo: pendiente hasta que el núcleo lo confirma (o a los 800 ms). Se reinicia al cambiar de slot.
        key(slot) {
            var pendingType by remember { mutableStateOf<String?>(null) }
            LaunchedEffect(cur.type) { pendingType = null }
            LaunchedEffect(pendingType) { if (pendingType != null) { delay(800); pendingType = null } }
            val shownType = pendingType ?: cur.type
            val full = mixer.fxUsed >= mixer.fxMax && cur.type == "off"
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                for ((id, label) in FxTypes) {
                    LcdChoice(
                        label, shownType == id, { pendingType = id; ui.cmd { fxSetType(chain, slot, id) } },
                        Modifier.weight(1f).alpha(if (full && id != "off") 0.35f else 1f), size = 20.sp,
                    )
                }
            }
            Row(Modifier.fillMaxWidth().weight(1f), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                Column(Modifier.weight(1f).fillMaxHeight(), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    if (cur.type == "off") {
                        Box(Modifier.fillMaxWidth().weight(1f), contentAlignment = Alignment.Center) {
                            LcdText(if (full) "FX FULL ${mixer.fxUsed}/${mixer.fxMax}" else "SLOT VACIO · ELIGE UN TIPO", size = 34.sp)
                        }
                        VolRow(ui, mixer, sel.vol, chain, Modifier.fillMaxWidth().weight(1f).heightIn(min = 44.dp, max = 84.dp))
                    } else if (cur.isGeq) {
                        GeqView(ui, chain, slot, cur, Modifier.fillMaxWidth().weight(1f))
                        Row(Modifier.fillMaxWidth().height(52.dp), horizontalArrangement = Arrangement.spacedBy(16.dp)) {
                            MixRow(ui, chain, slot, cur, Modifier.weight(1f).fillMaxHeight(), compact = true)
                            VolRow(ui, mixer, sel.vol, chain, Modifier.weight(1f).fillMaxHeight(), compact = true)
                        }
                    } else if (cur.type == "limit") {
                        LimitView(ui, chain, slot, cur, Modifier.fillMaxWidth().weight(1f))
                        MixRow(ui, chain, slot, cur, Modifier.fillMaxWidth().weight(0.7f).heightIn(min = 44.dp, max = 84.dp))
                        VolRow(ui, mixer, sel.vol, chain, Modifier.fillMaxWidth().weight(0.7f).heightIn(min = 44.dp, max = 84.dp))
                    } else {
                        GenericParams(ui, chain, slot, cur, Modifier.fillMaxWidth().weight(4f))
                        MixRow(ui, chain, slot, cur, Modifier.fillMaxWidth().weight(1f).heightIn(min = 44.dp, max = 84.dp))
                        VolRow(ui, mixer, sel.vol, chain, Modifier.fillMaxWidth().weight(1f).heightIn(min = 44.dp, max = 84.dp))
                    }
                }
                // Medidores del destino.
                Column(Modifier.width(76.dp).fillMaxHeight(), horizontalAlignment = Alignment.CenterHorizontally) {
                    LcdText("OUT", size = 22.sp)
                    val meterMod = Modifier.weight(1f).padding(top = 4.dp, bottom = 4.dp)
                    when (dest) {
                        0 -> if (chain / 16 == ui.bank) MeterBar(ui, chain % 16, meterMod.width(28.dp))
                        1 -> if (mixer.pgm.bank == chain - 128) StereoMeter(ui, Mk2Ui.METER_PGM, 28.dp, meterMod)
                        2 -> StereoMeter(ui, Mk2Ui.METER_AUX + (chain - 136) * 2, 28.dp, meterMod)
                        else -> StereoMeter(ui, Mk2Ui.METER_MASTER, 28.dp, meterMod)
                    }
                }
            }
        }
    }
}

/**
 * Fila de cajas de slot de la cadena. Tocar = elegir el slot. Mantener pulsado y arrastrar en horizontal = reordenar:
 * mientras se arrastra se ve el intercambio del slot de origen con el que hay bajo el dedo; al soltar va un
 * `fxSwap(chain, a, b)` y el foco sigue al slot movido. Todo el gesto va en un solo `pointerInput` (sin manejadores
 * de toque en las cajas) para que el toque corto y la pulsación larga no se pisen.
 */
@Composable
private fun ChainRow(ui: Mk2Ui, chain: Int, types: List<String>, names: List<String>, modifier: Modifier) {
    val p = LocalLcdPalette.current
    val n = types.size.coerceAtLeast(1)
    var widthPx by remember { mutableIntStateOf(1) }
    var drag by remember { mutableStateOf<IntArray?>(null) } // [origen, destino] mientras se arrastra
    var swapped by remember { mutableStateOf<IntArray?>(null) } // intercambio enviado, hasta que el núcleo lo refleje
    LaunchedEffect(types) { swapped = null }
    LaunchedEffect(swapped) { if (swapped != null) { delay(800); swapped = null } }

    fun order(): List<Int> {
        val pair = drag ?: swapped
        val o = MutableList(n) { it }
        if (pair != null && pair[0] in 0 until n && pair[1] in 0 until n) { o[pair[0]] = pair[1]; o[pair[1]] = pair[0] }
        return o
    }
    val shown = order()
    // Resaltado: la caja que se está arrastrando o, si no, el slot activo (el pedido aquí hasta que el núcleo lo confirme).
    val activeBox = drag?.get(1) ?: ui.fxSlot

    Row(
        modifier
            .onSizeChanged { widthPx = it.width.coerceAtLeast(1) }
            .pointerInput(n, chain) {
                fun idxAt(x: Float): Int = (x / widthPx * n).toInt().coerceIn(0, n - 1)
                awaitEachGesture {
                    val down = awaitFirstDown(requireUnconsumed = false)
                    val from = idxAt(down.position.x)
                    // 0 = soltó (toque), 1 = se movió antes de tiempo, null = pasó el tiempo de pulsación larga.
                    val early = withTimeoutOrNull(viewConfiguration.longPressTimeoutMillis) {
                        var r = -1
                        while (r < 0) {
                            val c = awaitPointerEvent().changes.firstOrNull { it.id == down.id }
                            r = when {
                                c == null -> 1
                                !c.pressed -> 0
                                (c.position - down.position).getDistance() > viewConfiguration.touchSlop -> 1
                                else -> -1
                            }
                        }
                        r
                    }
                    when (early) {
                        0 -> ui.selectFx(chain, from)
                        null -> {
                            drag = intArrayOf(from, from)
                            try {
                                while (true) {
                                    val ev = awaitPointerEvent()
                                    val c = ev.changes.firstOrNull { it.id == down.id } ?: break
                                    if (!c.pressed) break
                                    c.consume()
                                    drag = intArrayOf(from, idxAt(c.position.x))
                                }
                            } finally {
                                val d = drag
                                drag = null
                                if (d != null && d[0] != d[1]) {
                                    swapped = d
                                    ui.cmd { fxSwap(chain, d[0], d[1]) }
                                    ui.selectFx(chain, d[1])
                                } else if (d != null) {
                                    ui.selectFx(chain, d[0])
                                }
                            }
                        }
                        else -> Unit
                    }
                }
            },
        horizontalArrangement = Arrangement.spacedBy(6.dp),
    ) {
        for (i in 0 until n) {
            val src = shown[i]
            val type = types.getOrElse(src) { "off" }
            val name = names.getOrElse(src) { "" }
            val on = i == activeBox
            val lifted = drag?.let { it[1] == i } == true
            Box(
                Modifier
                    .weight(1f)
                    .fillMaxHeight()
                    .border(if (lifted) 4.dp else 2.dp, p.ink)
                    .then(if (on) Modifier.background(p.ink) else Modifier),
                contentAlignment = Alignment.Center,
            ) {
                Column(horizontalAlignment = Alignment.CenterHorizontally) {
                    LcdText("${i + 1}", size = 20.sp, textAlign = TextAlign.Center)
                    LcdText(if (type == "off") "-" else name.ifEmpty { type.uppercase() }, size = 28.sp, inverse = on, textAlign = TextAlign.Center)
                }
            }
        }
    }
}

/** Fila MIX (índice 32 de `fxSetParam`). */
@Composable
private fun MixRow(ui: Mk2Ui, chain: Int, slot: Int, fx: FxSlotInfo, modifier: Modifier, compact: Boolean = false) {
    ParamRow(
        "MIX", fx.mix, { String.format(Locale.US, "%d%%", (fx.mix * 100f).roundToInt()) }, absentDefault = null,
        onSend = { v -> ui.cmd { fxSetParam(chain, slot, MIX_INDEX, v) } },
        modifier = modifier,
        textFor = { f -> String.format(Locale.US, "%d%%", (f * 100f).roundToInt()) },
        nameWidth = if (compact) 80.dp else 190.dp, textSize = if (compact) 26.sp else 32.sp,
    )
}

/**
 * Tipos genéricos: 4 controles de la página activa con sus índices reales (`fx.storedAt((page - 1) * 4 + i)`) y, si el tipo tiene
 * más de 4 parámetros (COMP), el selector P1..PN que manda `fxSetPage`. La página mostrada es la pedida aquí hasta que
 * el núcleo la confirma (máx. 800 ms). Si el tipo es COMP, a la derecha del selector se ve la GR en dB.
 */
@Composable
private fun GenericParams(ui: Mk2Ui, chain: Int, slot: Int, fx: FxSlotInfo, modifier: Modifier) {
    var pendingPage by remember { mutableStateOf<Int?>(null) }
    LaunchedEffect(fx.page) { pendingPage = null }
    LaunchedEffect(pendingPage) { if (pendingPage != null) { delay(800); pendingPage = null } }
    val page = (pendingPage ?: fx.page).coerceIn(1, fx.pages)
    Column(modifier, verticalArrangement = Arrangement.spacedBy(8.dp)) {
        if (fx.pages > 1) {
            Row(Modifier.fillMaxWidth().height(44.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                LcdText("PAGINA", Modifier.width(190.dp), size = 28.sp)
                for (pg in 1..fx.pages) {
                    LcdChoice("P$pg", page == pg, { pendingPage = pg; ui.cmd { fxSetPage(chain, slot, pg) } }, Modifier.width(84.dp), size = 26.sp)
                }
                Box(Modifier.weight(1f))
                if (fx.type == "comp") {
                    LcdText("GR " + String.format(Locale.US, "%.1f", fx.gr) + " dB", size = 28.sp)
                }
            }
        }
        for (i in 0 until 4) {
            val slotPos = (page - 1) * 4 + i  // posición de presentación; `idx` es el índice almacenado (COMP: THR RATIO ATK REL | GAIN KNEE)
            val idx = fx.storedAt(slotPos)
            val rowMod = Modifier.fillMaxWidth().weight(1f).heightIn(min = 44.dp, max = 84.dp)
            if (slotPos >= fx.count) {
                Box(rowMod)
                continue
            }
            key(idx) {
                if (fx.steps.getOrElse(idx) { 0 } > 1) {
                    StepRow(ui, chain, slot, idx, fx, rowMod)
                } else {
                    ParamRow(
                        fx.pn.getOrElse(idx) { "" }.ifEmpty { "P${idx + 1}" }, fx.p.getOrElse(idx) { 0.5f }, { fx.pv.getOrElse(idx) { "" } },
                        absentDefault = null, onSend = { v -> ui.cmd { fxSetParam(chain, slot, idx, v) } }, modifier = rowMod,
                    )
                }
            }
        }
    }
}

/** Escala del medidor de GR en dB (el LIMIT puede recortar hasta ~18 dB con GAIN al máximo). */
private const val GR_RANGE_DB = 18f

/** LIMIT: GAIN, CEIL y RELEASE grandes (p0..p2) y el medidor de GR en vivo a la derecha. */
@Composable
private fun LimitView(ui: Mk2Ui, chain: Int, slot: Int, fx: FxSlotInfo, modifier: Modifier) {
    Row(modifier, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
        Column(Modifier.weight(1f).fillMaxHeight(), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            for (idx in 0 until 3) {
                key(idx) {
                    ParamRow(
                        fx.pn.getOrElse(idx) { "" }.ifEmpty { listOf("GAIN", "CEIL", "RELEASE")[idx] },
                        fx.p.getOrElse(idx) { 0.5f }, { fx.pv.getOrElse(idx) { "" } }, absentDefault = null,
                        onSend = { v -> ui.cmd { fxSetParam(chain, slot, idx, v) } },
                        modifier = Modifier.fillMaxWidth().weight(1f).heightIn(min = 56.dp, max = 120.dp),
                        textSize = 40.sp,
                    )
                }
            }
        }
        GrMeter(fx.gr, Modifier.width(96.dp).fillMaxHeight())
    }
}

/** Medidor de reducción de ganancia: barra que crece desde arriba, 0..[GR_RANGE_DB] dB, con marcas cada 3 dB. */
@Composable
private fun GrMeter(gr: Float, modifier: Modifier) {
    val p = LocalLcdPalette.current
    Column(modifier, horizontalAlignment = Alignment.CenterHorizontally) {
        LcdText("GR", size = 28.sp)
        Canvas(Modifier.weight(1f).width(44.dp).padding(vertical = 4.dp).border(2.dp, p.ink)) {
            val frac = (gr / GR_RANGE_DB).coerceIn(0f, 1f)
            drawRect(p.ink, Offset.Zero, Size(size.width, size.height * frac))
            var db = 3f
            while (db < GR_RANGE_DB) {
                val y = size.height * db / GR_RANGE_DB
                drawLine(p.ink.copy(alpha = 0.5f), Offset(size.width * 0.6f, y), Offset(size.width, y), strokeWidth = 1.dp.toPx())
                db += 3f
            }
        }
        LcdText(if (gr < 0.05f) "0.0" else "-" + String.format(Locale.US, "%.1f", gr), size = 28.sp)
    }
}

/** Texto de frecuencia de una banda: 31.5, 250, 1k, 1.25k, 16k. */
private fun freqText(hz: Float): String {
    fun trim(v: Float): String = String.format(Locale.US, "%.2f", v).trimEnd('0').trimEnd('.')
    return if (hz >= 1000f) trim(hz / 1000f) + "k" else trim(hz)
}

private fun gainText(p: Float): String = String.format(Locale.US, "%+.1f", (p - 0.5f) * 24f)

/** Bandas por defecto si el núcleo no manda `geq.freqs` (contrato M8 §2). */
private val GeqDefaultFreqs10 = listOf(31f, 63f, 125f, 250f, 500f, 1000f, 2000f, 4000f, 8000f, 16000f)
private val GeqDefaultFreqs31 = listOf(
    20f, 25f, 31.5f, 40f, 50f, 63f, 80f, 100f, 125f, 160f, 200f, 250f, 315f, 400f, 500f, 630f, 800f, 1000f, 1250f, 1600f,
    2000f, 2500f, 3150f, 4000f, 5000f, 6300f, 8000f, 10000f, 12500f, 16000f, 20000f,
)

/**
 * GEQ: ecualizador gráfico de 10 o 31 faders verticales (p0..p(n-1), 0,5 = 0 dB, ±12 dB) con la frecuencia debajo y la
 * curva compuesta del núcleo (`geq.curve`) dibujada encima, más el fader OUT (p[n]) a la derecha.
 *
 * Gestos (un solo `pointerInput` sobre toda la zona de faders): tocar o arrastrar pone la banda bajo el dedo a la altura
 * del dedo; arrastrar en horizontal "pinta" la curva (se rellenan también las bandas que el dedo se salta); el doble toque
 * sobre una banda la deja a 0 dB. El valor local se ve al instante y se envía cada ~30 ms (y al soltar). La banda tocada
 * se marca y se manda con `geqSelectBand` para que el MK2 (jog, LCD) siga la misma banda. FLAT deja todas a 0 dB.
 */
@Composable
private fun GeqView(ui: Mk2Ui, chain: Int, slot: Int, fx: FxSlotInfo, modifier: Modifier) {
    val p = LocalLcdPalette.current
    val n = geqBands(fx.type)
    val freqs = fx.geq?.freqs?.takeIf { it.size == n } ?: if (n == 10) GeqDefaultFreqs10 else GeqDefaultFreqs31
    val curve = fx.geq?.curve.orEmpty()
    val coreBand = (fx.geq?.band ?: 0).coerceIn(0, n - 1)
    val local = remember { mutableStateMapOf<Int, Float>() }
    var dragging by remember { mutableStateOf(false) }
    var settle by remember { mutableIntStateOf(0) }
    var localBand by remember { mutableStateOf<Int?>(null) }
    val fxState by rememberUpdatedState(fx)
    LaunchedEffect(coreBand) { localBand = null }
    LaunchedEffect(localBand) { if (localBand != null) { delay(800); localBand = null } }
    LaunchedEffect(settle) { if (settle > 0) { delay(600); if (!dragging) local.clear() } }
    LaunchedEffect(fx.p) {
        if (!dragging && local.isNotEmpty()) {
            val done = local.entries.filter { abs(it.value - fx.p.getOrElse(it.key) { 0.5f }) < 0.004f }.map { it.key }
            done.forEach { local.remove(it) }
        }
    }
    val sel = localBand ?: coreBand
    fun shown(i: Int): Float = local[i] ?: fx.p.getOrElse(i) { 0.5f }

    Row(modifier, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
        Column(Modifier.weight(1f).fillMaxHeight()) {
            Row(Modifier.fillMaxWidth().height(40.dp), verticalAlignment = Alignment.CenterVertically) {
                LcdText("BANDA ${freqText(freqs[sel])} Hz   ${gainText(shown(sel))} dB", size = 28.sp)
                Box(Modifier.weight(1f))
                LcdButton(
                    "FLAT",
                    {
                        for (i in 0 until n) local[i] = 0.5f
                        settle++
                        ui.cmd { for (i in 0 until n) fxSetParam(chain, slot, i, 0.5f) }
                    },
                    Modifier.width(120.dp).fillMaxHeight(), size = 26.sp,
                )
            }
            Box(
                Modifier
                    .weight(1f)
                    .fillMaxWidth()
                    .border(2.dp, p.ink)
                    .pointerInput(n, chain, slot) {
                        val slop = viewConfiguration.touchSlop
                        var lastTapAt = 0L
                        var lastTapBand = -1
                        awaitEachGesture {
                            val down = awaitFirstDown(requireUnconsumed = false)
                            val w = size.width.toFloat().coerceAtLeast(1f)
                            val h = size.height.toFloat()
                            val padY = GEQ_PAD.toPx()
                            fun bandAt(x: Float) = (x / w * n).toInt().coerceIn(0, n - 1)
                            fun valueAt(y: Float): Float {
                                val v = (1f - (y - padY) / (h - 2 * padY).coerceAtLeast(1f)).coerceIn(0f, 1f)
                                return if (abs(v - 0.5f) < 0.02f) 0.5f else v // imán a 0 dB
                            }
                            val dirty = LinkedHashMap<Int, Float>()
                            var lastFlush = 0L
                            fun flush(force: Boolean) {
                                val now = SystemClock.uptimeMillis()
                                if (dirty.isNotEmpty() && (force || now - lastFlush >= GEQ_SEND_MS)) {
                                    val items = dirty.toList()
                                    dirty.clear()
                                    lastFlush = now
                                    ui.cmd { for ((i, v) in items) fxSetParam(chain, slot, i, v) }
                                }
                            }
                            fun put(b: Int, v: Float) { local[b] = v; dirty[b] = v }
                            var gestureSel = localBand ?: (fxState.geq?.band ?: 0)
                            fun select(b: Int) {
                                if (b != gestureSel) { gestureSel = b; ui.cmd { geqSelectBand(b) } }
                                localBand = b
                            }
                            dragging = true
                            var prev = bandAt(down.position.x)
                            var moved = false
                            select(prev)
                            put(prev, valueAt(down.position.y))
                            flush(false)
                            try {
                                while (true) {
                                    val ev = awaitPointerEvent()
                                    val ch = ev.changes.firstOrNull { it.id == down.id } ?: break
                                    if (!ch.pressed) break
                                    if (!moved && (ch.position - down.position).getDistance() > slop) moved = true
                                    if (moved) {
                                        val cur = bandAt(ch.position.x)
                                        val v = valueAt(ch.position.y)
                                        val step = if (cur >= prev) 1 else -1
                                        var b = prev
                                        while (true) { put(b, v); if (b == cur) break; b += step }
                                        if (cur != prev) select(cur)
                                        prev = cur
                                        ch.consume()
                                        flush(false)
                                    }
                                }
                            } finally {
                                if (!moved) {
                                    val now = SystemClock.uptimeMillis()
                                    if (now - lastTapAt < 350 && lastTapBand == prev) {
                                        put(prev, 0.5f) // doble toque = 0 dB
                                        lastTapAt = 0L
                                    } else {
                                        lastTapAt = now
                                        lastTapBand = prev
                                    }
                                }
                                flush(true)
                                dragging = false
                                settle++
                            }
                        }
                    },
            ) {
                Canvas(Modifier.fillMaxSize()) {
                    val w = size.width
                    val padY = GEQ_PAD.toPx()
                    val plotH = size.height - 2 * padY
                    fun yOf(v: Float) = padY + (1f - v) * plotH
                    val cell = w / n
                    drawRect(p.ink.copy(alpha = 0.16f), Offset(sel * cell, 0f), Size(cell, size.height))
                    for (db in intArrayOf(-12, -6, 0, 6, 12)) {
                        val y = yOf(0.5f + db / 24f)
                        drawLine(
                            p.ink.copy(alpha = if (db == 0) 0.9f else 0.3f), Offset(0f, y), Offset(w, y),
                            strokeWidth = (if (db == 0) 2.dp else 1.dp).toPx(),
                        )
                    }
                    val y0 = yOf(0.5f)
                    val barW = (cell * 0.5f).coerceAtLeast(4.dp.toPx())
                    val capH = 5.dp.toPx()
                    for (i in 0 until n) {
                        val cx = (i + 0.5f) * cell
                        val y = yOf(shown(i).coerceIn(0f, 1f))
                        drawRect(p.ink.copy(alpha = 0.38f), Offset(cx - barW / 2f, minOf(y, y0)), Size(barW, abs(y - y0)))
                        drawRect(p.ink, Offset(cx - cell * 0.4f, y - capH / 2f), Size(cell * 0.8f, capH))
                    }
                    if (curve.size >= 2) {
                        val lf = FloatArray(n) { ln(freqs[it]) }
                        fun xOf(f: Float): Float {
                            val l = ln(f)
                            var i = 0
                            while (i < n - 2 && l >= lf[i + 1]) i++
                            val t = (l - lf[i]) / (lf[i + 1] - lf[i])
                            return ((i + t + 0.5f) * cell).coerceIn(0f, w)
                        }
                        val path = Path()
                        for (k in curve.indices) {
                            val f = 20f * 1000f.pow(k / (curve.size - 1f))
                            val x = xOf(f)
                            val y = yOf((0.5f + curve[k] / 24f).coerceIn(0f, 1f))
                            if (k == 0) path.moveTo(x, y) else path.lineTo(x, y)
                        }
                        drawPath(path, p.ink, style = Stroke(width = 3.dp.toPx(), join = StrokeJoin.Round))
                    }
                }
            }
            Row(Modifier.fillMaxWidth().height(22.dp)) {
                for (i in 0 until n) {
                    Box(Modifier.weight(1f).fillMaxHeight(), contentAlignment = Alignment.Center) {
                        if (n <= 10 || i % 3 == 0) {
                            LcdText(
                                freqText(freqs[i]), Modifier.wrapContentWidth(Alignment.CenterHorizontally, unbounded = true),
                                size = 17.sp, textAlign = TextAlign.Center,
                            )
                        }
                    }
                }
            }
        }
        // OUT (p[n]): fader vertical, doble toque = 0 dB.
        Column(Modifier.width(76.dp).fillMaxHeight(), horizontalAlignment = Alignment.CenterHorizontally) {
            Box(Modifier.height(40.dp), contentAlignment = Alignment.Center) { LcdText("OUT", size = 28.sp) }
            DragControl(
                value = fx.p.getOrElse(n) { 0.5f }, vertical = true, absolute = true, defaultFrac = 0.5f,
                onSend = { v -> ui.cmd { fxSetParam(chain, slot, n, v) } },
                modifier = Modifier.weight(1f).fillMaxWidth().padding(horizontal = 14.dp).border(2.dp, p.ink),
                insetStart = GEQ_PAD, insetEnd = GEQ_PAD,
            ) { f ->
                Canvas(Modifier.fillMaxSize()) {
                    val padY = GEQ_PAD.toPx()
                    val y = padY + (1f - f) * (size.height - 2 * padY)
                    val y0 = size.height / 2f
                    drawRect(p.ink.copy(alpha = 0.38f), Offset(0f, minOf(y, y0)), Size(size.width, abs(y - y0)))
                    drawLine(p.ink.copy(alpha = 0.9f), Offset(0f, y0), Offset(size.width, y0), strokeWidth = 2.dp.toPx())
                    drawRect(p.ink, Offset(0f, y - 2.5.dp.toPx()), Size(size.width, 5.dp.toPx()))
                }
            }
            Box(Modifier.height(22.dp), contentAlignment = Alignment.Center) {
                LcdText(gainText(fx.p.getOrElse(n) { 0.5f }), size = 20.sp)
            }
        }
    }
}

private val GEQ_PAD = 8.dp
private const val GEQ_SEND_MS = 30L

/** Fader de vol o retorno según el destino: PAD (mixSetVol), PGM (pgmSetVol), AUX (fxSetReturn(aux)) o MASTER (fxSetReturn(4)). */
@Composable
private fun VolRow(ui: Mk2Ui, mixer: MixerInfo, selVol: Float, chain: Int, modifier: Modifier, compact: Boolean = false) {
    val dest = destOf(chain)
    val name = when (dest) { 0 -> "VOL PAD"; 1 -> "VOL PGM"; 2 -> "RETURN"; else -> "MASTER VOL" }
    // `sel.vol` del núcleo; respaldo si falta: lo que se conoce del banco visible (PAD/PGM) o de aux/master.
    val db: Float? = if (!selVol.isNaN()) selVol else when (dest) {
        0 -> if (chain / 16 == ui.bank) mixer.channel(chain % 16).vol else null
        1 -> if (mixer.pgm.bank == chain - 128) mixer.pgm.vol else null
        2 -> mixer.auxAt(chain - 136).ret
        else -> mixer.master.vol
    }
    if (db == null) {
        Row(modifier, verticalAlignment = Alignment.CenterVertically) {
            LcdText("$name: VER EL BANCO ${'A' + (if (dest == 0) chain / 16 else chain - 128).coerceIn(0, 7)}", size = 28.sp, modifier = Modifier.alpha(0.6f))
        }
        return
    }
    ParamRow(
        name, FaderCurve.dbToPos(db), { FaderCurve.dbText(db) + " dB" }, absentDefault = FaderCurve.dbToPos(0f),
        onSend = { f ->
            val v = FaderCurve.posToDb(f)
            ui.cmd {
                when (dest) {
                    0 -> mixSetVol(chain, v)
                    1 -> pgmSetVol(chain - 128, v)
                    2 -> fxSetReturn(chain - 136, v)
                    else -> fxSetReturn(4, v)
                }
            }
        },
        modifier = modifier,
        textFor = { f -> FaderCurve.dbText(FaderCurve.posToDb(f)) + " dB" },
        nameWidth = if (compact) 140.dp else 190.dp, textSize = if (compact) 26.sp else 32.sp,
    )
}

/**
 * Fila de un parámetro continuo: nombre, barra grande (tocar o arrastrar; la posición es el valor local) y el valor
 * a la derecha dentro de la barra. [pv] es el texto del núcleo; [textFor], si existe, calcula el texto a partir del
 * valor local (MIX y vol, que el núcleo no formatea). [absentDefault] != null activa el doble toque = ese valor.
 */
@Composable
private fun ParamRow(
    name: String,
    value: Float,
    pv: () -> String,
    absentDefault: Float?,
    onSend: (Float) -> Unit,
    modifier: Modifier,
    textFor: ((Float) -> String)? = null,
    nameWidth: Dp = 190.dp,
    textSize: TextUnit = 32.sp,
) {
    val p = LocalLcdPalette.current
    Row(modifier, verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
        LcdText(name, Modifier.width(nameWidth), size = textSize)
        DragControl(
            value = value, vertical = false, absolute = true, defaultFrac = absentDefault, onSend = onSend,
            modifier = Modifier.weight(1f).fillMaxHeight().padding(vertical = 4.dp).border(2.dp, p.ink),
        ) { f ->
            Canvas(Modifier.fillMaxSize()) {
                drawRect(p.ink.copy(alpha = 0.38f), Offset.Zero, Size(size.width * f, size.height))
                val w = 6.dp.toPx()
                drawRect(p.ink, Offset((size.width * f - w / 2f).coerceIn(0f, size.width - w), 0f), Size(w, size.height))
            }
            LcdText(
                textFor?.invoke(f) ?: pv(), Modifier.align(Alignment.CenterEnd).padding(end = 10.dp), size = textSize,
                textAlign = TextAlign.End,
            )
        }
    }
}

/** Fila de un parámetro escalonado: una casilla por paso (tocar = elegir); la elegida va en vídeo inverso. */
@Composable
private fun StepRow(ui: Mk2Ui, chain: Int, slot: Int, index: Int, fx: FxSlotInfo, modifier: Modifier) {
    val n = fx.steps[index]
    val fromCore = (fx.p[index] * (n - 1)).roundToInt().coerceIn(0, n - 1)
    var local by remember { mutableStateOf<Int?>(null) }
    LaunchedEffect(fromCore) { local = null }
    LaunchedEffect(local) { if (local != null) { delay(600); local = null } }
    val sel = local ?: fromCore
    val labels = remember(fx.type, index, n, fx.pl) { stepLabels(fx.type, index, n, fx.pl[index]) }
    Row(modifier, verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
        LcdText(fx.pn[index].ifEmpty { "P${index + 1}" }, Modifier.width(190.dp), size = 32.sp)
        Row(Modifier.weight(1f).fillMaxHeight().padding(vertical = 4.dp), horizontalArrangement = Arrangement.spacedBy(4.dp)) {
            for (s in 0 until n) {
                StepCell(labels[s], s == sel, Modifier.weight(1f).fillMaxHeight()) {
                    local = s
                    val v = s / (n - 1).toFloat()
                    ui.cmd { fxSetParam(chain, slot, index, v) }
                }
            }
        }
    }
}

@Composable
private fun StepCell(label: String, on: Boolean, modifier: Modifier, onTap: () -> Unit) {
    val p = LocalLcdPalette.current
    Box(
        modifier
            .border(2.dp, p.ink)
            .then(if (on) Modifier.background(p.ink) else Modifier)
            .pointerInput(Unit) { detectTapGestures(onPress = { onTap() }) },
        contentAlignment = Alignment.Center,
    ) { LcdText(label, inverse = on, size = if (label.length > 4) 22.sp else 28.sp) }
}

/**
 * Etiquetas de los pasos de los parámetros escalonados. Se usan las `pl` del núcleo; si faltan, respaldo para los
 * tipos de M6 (DELAY TIME, FILTER TYPE/LFO) y los nuevos (DRIVE BITS/RATE); si no coincide el número de pasos se numeran.
 */
private fun stepLabels(type: String, index: Int, n: Int, fromCore: List<String>): List<String> {
    if (fromCore.size == n) return fromCore
    val l = when (type) {
        "delay" -> if (index == 0) listOf("1/32", "1/16T", "1/16", "1/8T", "1/8", "1/8D", "1/4", "1/4D", "1/2", "1 BAR") else null
        "filter" -> when (index) {
            2 -> listOf("LP", "BP", "HP")
            3 -> listOf("OFF", "4 BAR", "2 BAR", "1 BAR", "1/2", "1/4", "1/8", "1/16")
            else -> null
        }
        "drive" -> when (index) {
            2 -> listOf("OFF", "12", "11", "10", "9", "8", "7", "6", "5", "4")
            3 -> listOf("OFF", "22k", "16k", "11k", "8k", "6k")
            else -> null
        }
        else -> null
    }
    return if (l != null && l.size == n) l else List(n) { "${it + 1}" }
}

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun FxScreenAuxPreview() {
    val ui = remember { previewMixerUi("fx", selChain = 137) }
    PreviewChassis { FxScreen(ui, Modifier.fillMaxSize()) }
}

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun FxScreenPadPreview() {
    val ui = remember { previewMixerUi("fx", selChain = 5, selSlot = 0) }
    PreviewChassis { FxScreen(ui, Modifier.fillMaxSize()) }
}

/** MASTER, slot 2: COMP (2 páginas, aquí la P1). */
@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun FxScreenMasterPreview() {
    val ui = remember { previewMixerUi("fx", selChain = 140, selSlot = 1) }
    PreviewChassis { FxScreen(ui, Modifier.fillMaxSize()) }
}

/** M8: COMP en la página 2 (GAIN, KNEE). */
@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun FxScreenCompPage2Preview() {
    val ui = remember { previewMixerUi("fx", selChain = 140, selSlot = 1, fxPage = 2) }
    PreviewChassis { FxScreen(ui, Modifier.fillMaxSize()) }
}

/** M8: GEQ de 31 bandas en MASTER. */
@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun FxScreenGeq31Preview() {
    val ui = remember { previewMixerUi("fx", selChain = 140, selSlot = 0) }
    PreviewChassis { FxScreen(ui, Modifier.fillMaxSize()) }
}

/** M8: LIMIT con reducción de ganancia en MASTER. */
@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun FxScreenLimitPreview() {
    val ui = remember { previewMixerUi("fx", selChain = 140, selSlot = 2) }
    PreviewChassis { FxScreen(ui, Modifier.fillMaxSize()) }
}
