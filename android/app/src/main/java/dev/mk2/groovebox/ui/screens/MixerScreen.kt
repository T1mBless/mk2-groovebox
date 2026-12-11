package dev.mk2.groovebox.ui.screens

import android.os.SystemClock
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.text.PlatformTextStyle
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.drawText
import androidx.compose.ui.text.rememberTextMeasurer
import androidx.compose.ui.text.style.LineHeightStyle
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.tooling.preview.Preview
import androidx.compose.ui.unit.TextUnit
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.ui.components.DragControl
import dev.mk2.groovebox.ui.components.FaderCurve
import dev.mk2.groovebox.ui.components.Knob
import dev.mk2.groovebox.ui.components.Lcd
import dev.mk2.groovebox.ui.components.LcdChoice
import dev.mk2.groovebox.ui.components.LcdConfirmBand
import dev.mk2.groovebox.ui.components.LcdTitleBar
import dev.mk2.groovebox.ui.components.MeterBar
import dev.mk2.groovebox.ui.components.MetersEffect
import dev.mk2.groovebox.ui.components.StereoMeter
import dev.mk2.groovebox.ui.components.panText
import dev.mk2.groovebox.ui.components.slotLabel
import dev.mk2.groovebox.ui.state.AuxInfo
import dev.mk2.groovebox.ui.state.ChannelEq
import dev.mk2.groovebox.ui.state.EQ_BANDS
import dev.mk2.groovebox.ui.state.EQ_MAX_DB
import dev.mk2.groovebox.ui.state.EQ_MAX_HZ
import dev.mk2.groovebox.ui.state.EQ_MAX_Q
import dev.mk2.groovebox.ui.state.EQ_MIN_HZ
import dev.mk2.groovebox.ui.state.EQ_MIN_Q
import dev.mk2.groovebox.ui.state.EQ_P_FREQ
import dev.mk2.groovebox.ui.state.EQ_P_GAIN
import dev.mk2.groovebox.ui.state.EQ_P_ON
import dev.mk2.groovebox.ui.state.EQ_P_Q
import dev.mk2.groovebox.ui.state.EQ_P_RESET
import dev.mk2.groovebox.ui.state.EQ_P_TYPE
import dev.mk2.groovebox.ui.state.EQ_TYPE_NAMES
import dev.mk2.groovebox.ui.state.EqBandInfo
import dev.mk2.groovebox.ui.state.EqMath
import dev.mk2.groovebox.ui.state.defaultEqBand
import dev.mk2.groovebox.ui.state.FakeData
import dev.mk2.groovebox.ui.state.MixerChannel
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.theme.LocalLcdPalette
import dev.mk2.groovebox.ui.theme.Vt323
import kotlinx.coroutines.delay
import java.util.Locale
import kotlin.math.abs
import kotlin.math.roundToInt

/**
 * Pantalla MIXER (modo "mixer"), estilo C, mixer tipo MPC (M6.1). Pestañas de banco A–H con CPU y FX n/24 a la derecha
 * y, en el ancho del LCD, las 16 tiras del banco más 6 a la derecha (PGM, AUX A..D y MASTER).
 *
 * Decisión de reparto: las 22 columnas caben a la vez (~54 dp cada una a 1280 dp) porque las tiras de canal son
 * estrechas por diseño: los 4 envíos son 4 mini barras de una línea (no hace falta el selector A/B/C/D), el EQ es un
 * indicador de 3 barras que abre un panel modal, y M/S van en una sola fila. No hay segunda fila ni conmutador, así
 * que se ve todo el mixer a la vez. Las tiras de la derecha no tienen pan/envíos/EQ y dan esa altura al fader.
 *
 * Tira de canal (arriba a abajo): nombre del pad (tocar = seleccionarlo), pan, envíos A..D, EQ, 2 chips de insert
 * (tocar = abrir FX en esa cadena y slot), dB + medidor + fader, M y S. Los medidores se dibujan en Canvas que leen
 * `ui.meters` al dibujar (ver [MetersEffect]) y no recomponen. Los controles muestran el valor local al instante y
 * mandan al núcleo con limitación de ~30 ms ([DragControl]).
 */
@Composable
fun MixerScreen(ui: Mk2Ui, modifier: Modifier = Modifier) {
    MetersEffect(ui)
    LaunchedEffect(ui) { ui.refreshAllNames() }
    val mixer = ui.core.mixer
    val selected = ui.effectiveSlot
    var eqSlot by remember { mutableIntStateOf(-1) }
    Column(modifier, verticalArrangement = Arrangement.spacedBy(12.dp)) {
        Lcd(ui.lcdTheme.palette, Modifier.fillMaxWidth().weight(1f), onBounds = ui::reportLcdBounds) {
            Column(Modifier.fillMaxSize()) {
                LcdTitleBar(
                    "== MIXER ==  BANCO ${'A' + ui.bank}",
                    slotLabel(selected) + " " + ui.nameOf(selected).take(14),
                )
                BankTabs(ui)
                // key(banco): el estado local de los controles no pasa de un banco al siguiente.
                key(ui.bank) {
                    Row(
                        Modifier.fillMaxWidth().weight(1f).padding(horizontal = 4.dp, vertical = 4.dp),
                        horizontalArrangement = Arrangement.spacedBy(2.dp),
                    ) {
                        for (i in 0 until 16) {
                            val slot = ui.bank * 16 + i
                            ChannelStrip(
                                ui, slot, i, mixer.channel(i), slot == selected, ui.isSlotMuted(slot),
                                dim = mixer.anySolo && !mixer.channel(i).solo,
                                onEq = { eqSlot = slot },
                                modifier = Modifier.weight(1f).fillMaxHeight(),
                            )
                        }
                        Spacer(Modifier.width(6.dp))
                        val pgmBank = mixer.pgm.bank
                        BusStrip(
                            ui, "PGM ${'A' + pgmBank}", 128 + pgmBank, mixer.pgm.ins, mixer.pgm.vol,
                            listOf(Mk2Ui.METER_PGM, Mk2Ui.METER_PGM + 1),
                            { db -> ui.cmd { pgmSetVol(pgmBank, db) } }, Modifier.weight(1f).fillMaxHeight(),
                        )
                        for (a in 0 until 4) {
                            val aux: AuxInfo = mixer.auxAt(a)
                            BusStrip(
                                ui, "AUX ${'A' + a}", 136 + a, aux.chain, aux.ret,
                                listOf(Mk2Ui.METER_AUX + a * 2, Mk2Ui.METER_AUX + a * 2 + 1),
                                { db -> ui.cmd { fxSetReturn(a, db) } }, Modifier.weight(1f).fillMaxHeight(),
                            )
                        }
                        BusStrip(
                            ui, "MASTER", 140, mixer.master.chain, mixer.master.vol,
                            listOf(Mk2Ui.METER_MASTER, Mk2Ui.METER_MASTER + 1),
                            { db -> ui.cmd { fxSetReturn(4, db) } }, Modifier.weight(1.1f).fillMaxHeight(),
                        )
                    }
                }
            }
            if (eqSlot >= 0 && eqSlot / 16 == ui.bank) EqPanel(ui, eqSlot, mixer.channel(eqSlot % 16)) { eqSlot = -1 }
            LcdConfirmBand(ui)
        }
        TransportRow(ui)
    }
}

private val NameH = 36.dp
private val PanH = 22.dp
private val SendH = 18.dp
private val EqH = 24.dp
private val ChipH = 20.dp
private val BtnH = 30.dp
private val StripGap = 3.dp
private val ValueH = 20.dp
private val HandleH = 16.dp

@Composable
private fun BankTabs(ui: Mk2Ui) {
    Row(
        Modifier.fillMaxWidth().padding(horizontal = 8.dp, vertical = 4.dp),
        horizontalArrangement = Arrangement.spacedBy(4.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        MixText("BANCO", size = 22.sp, modifier = Modifier.padding(end = 2.dp))
        for (b in 0 until 8) {
            val has = if (b == ui.bank) ui.names.any { it.isNotEmpty() } else ui.allNames[b].any { it.isNotEmpty() }
            LcdChoice("${'A' + b}", ui.bank == b, { ui.cmd { setBank(b) } }, Modifier.width(52.dp), size = 22.sp, marked = has)
        }
        Spacer(Modifier.weight(1f))
        MixText("DOBLE TOQUE = RESET", size = 18.sp, modifier = Modifier.alpha(0.7f).padding(end = 12.dp))
        CpuFxText(ui)
    }
}

/** "CPU 23%  FX 7/24": solo esta hoja recompone, y solo cuando cambia el porcentaje de CPU. */
@Composable
private fun CpuFxText(ui: Mk2Ui) {
    val cpu by remember(ui) {
        derivedStateOf { if (ui.meterTick.intValue < 0) 0 else (ui.meters[Mk2Ui.METER_CPU] * 100f).roundToInt().coerceIn(0, 999) }
    }
    val mx = ui.core.mixer
    MixText("CPU $cpu%  FX ${mx.fxUsed}/${mx.fxMax}", size = 22.sp)
}

/** Texto VT323 en el color de tinta (o claro, en vídeo inverso) sin el relleno que añade LcdText. */
@Composable
private fun MixText(
    text: String,
    modifier: Modifier = Modifier,
    size: TextUnit = 18.sp,
    inverse: Boolean = false,
    align: TextAlign = TextAlign.Start,
) {
    val p = LocalLcdPalette.current
    Text(
        text, modifier, color = if (inverse) p.lit else p.ink, maxLines = 1, softWrap = false,
        overflow = TextOverflow.Clip, textAlign = align,
        style = TextStyle(
            fontFamily = Vt323, fontSize = size, lineHeight = size * 1.1f,
            lineHeightStyle = LineHeightStyle(LineHeightStyle.Alignment.Center, LineHeightStyle.Trim.None),
            platformStyle = PlatformTextStyle(includeFontPadding = false),
        ),
    )
}

// ---------------------------------------------------------------------------------------------
// Tira de canal
// ---------------------------------------------------------------------------------------------

@Composable
private fun ChannelStrip(
    ui: Mk2Ui,
    slot: Int,
    idx: Int,
    ch: MixerChannel,
    selected: Boolean,
    muted: Boolean,
    dim: Boolean,
    onEq: () -> Unit,
    modifier: Modifier,
) {
    val p = LocalLcdPalette.current
    val name = ui.nameOf(slot)
    Column(
        modifier
            .alpha(if (dim || (muted && !selected)) 0.6f else 1f)
            .then(if (selected) Modifier.border(2.dp, p.ink) else Modifier.padding(2.dp)),
        verticalArrangement = Arrangement.spacedBy(StripGap),
    ) {
        // Nombre del pad: tocar = seleccionarlo (sin que suene).
        Box(
            Modifier
                .fillMaxWidth()
                .height(NameH)
                .border(2.dp, p.ink)
                .then(if (selected) Modifier.background(p.ink) else Modifier)
                .pointerInput(slot) { detectTapGestures(onPress = { ui.selectSlotSilently(slot) }) },
            contentAlignment = Alignment.Center,
        ) {
            Column(horizontalAlignment = Alignment.CenterHorizontally) {
                MixText(slotLabel(slot), size = 14.sp, inverse = selected)
                MixText(name.ifEmpty { "--" }.take(7), size = 16.sp, inverse = selected)
            }
        }
        // Pan.
        DragControl(
            value = (ch.pan + 1f) / 2f, vertical = false, absolute = true, defaultFrac = 0.5f,
            onSend = { f -> val v = snapPan(f * 2f - 1f); ui.cmd { mixSetPan(slot, v) } },
            modifier = Modifier.fillMaxWidth().height(PanH).border(2.dp, p.ink),
        ) { f ->
            val v = snapPan(f * 2f - 1f)
            Canvas(Modifier.fillMaxSize()) {
                val mx = size.width * 0.5f
                drawLine(p.ink.copy(alpha = 0.4f), Offset(mx, 0f), Offset(mx, size.height), strokeWidth = 1.dp.toPx())
                val w = 4.dp.toPx()
                val x = (size.width * f - w / 2f).coerceIn(0f, size.width - w)
                drawRect(p.ink, Offset(x, 0f), Size(w, size.height))
            }
            MixText(
                panText(v), Modifier.align(if (v > 0.05f) Alignment.CenterStart else Alignment.CenterEnd).padding(horizontal = 3.dp),
                size = 15.sp,
            )
        }
        for (a in 0 until 4) Send(ui, slot, a, "ABCD"[a].toString(), ch.send[a])
        EqBox(ch, onEq)
        for (k in 0 until 2) InsChip(ch.ins[k]) { ui.openFx(slot, k) }
        // dB + medidor + fader.
        Fader(ui, ch.vol, listOf(idx), { db -> ui.cmd { mixSetVol(slot, db) } }, Modifier.weight(1f).fillMaxWidth())
        // M / S en una fila.
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(2.dp)) {
            StripButton("M", muted, { ui.cmd { toggleSlotMute(slot) } }, Modifier.weight(1f))
            StripButton("S", ch.solo, { ui.cmd { mixSetSolo(slot, !ch.solo) } }, Modifier.weight(1f))
        }
    }
}

/** Chip de un slot de insert: el tipo en vídeo inverso o "-" si está vacío. Tocar = [onTap]. */
@Composable
private fun InsChip(type: String, modifier: Modifier = Modifier, onTap: () -> Unit) {
    val p = LocalLcdPalette.current
    val tap by rememberUpdatedState(onTap)
    val on = type != "off"
    Box(
        modifier
            .fillMaxWidth()
            .height(ChipH)
            .border(2.dp, p.ink)
            .then(if (on) Modifier.background(p.ink) else Modifier)
            .pointerInput(Unit) { detectTapGestures(onPress = { tap() }) },
        contentAlignment = Alignment.Center,
    ) { MixText(if (on) type.uppercase().take(6) else "-", size = 14.sp, inverse = on) }
}

/** Mini indicador del EQ: la curva de respuesta de las 4 bandas (±18 dB, eje log) sobre la línea de 0 dB. Tocar = abrir el panel. */
@Composable
private fun EqBox(ch: MixerChannel, onTap: () -> Unit) {
    val p = LocalLcdPalette.current
    val tap by rememberUpdatedState(onTap)
    val flat = ch.eqFlat
    val curve = remember(ch.eq) { if (ch.eq.flat) FloatArray(0) else EqMath.curve(ch.eq, 40) }
    Box(
        Modifier
            .fillMaxWidth()
            .height(EqH)
            .border(2.dp, p.ink)
            .pointerInput(Unit) { detectTapGestures(onPress = { tap() }) },
    ) {
        Canvas(Modifier.fillMaxSize().alpha(if (flat) 0.45f else 1f)) {
            val mid = size.height / 2f
            drawLine(p.ink.copy(alpha = 0.7f), Offset(0f, mid), Offset(size.width, mid), strokeWidth = 1.dp.toPx())
            if (curve.size > 1) {
                val amp = mid - 2.dp.toPx()
                var prev = Offset(0f, mid - (curve[0] / EQ_MAX_DB).coerceIn(-1f, 1f) * amp)
                for (i in 1 until curve.size) {
                    val cur = Offset(size.width * i / (curve.size - 1), mid - (curve[i] / EQ_MAX_DB).coerceIn(-1f, 1f) * amp)
                    drawLine(p.ink, prev, cur, strokeWidth = 2.dp.toPx())
                    prev = cur
                }
            }
        }
        if (flat) MixText("EQ", Modifier.align(Alignment.Center), size = 14.sp)
    }
}

private fun snapPan(v: Float): Float {
    val c = v.coerceIn(-1f, 1f)
    return if (abs(c) < 0.05f) 0f else (c * 100f).roundToInt() / 100f
}

/** Mini barra de envío 0..1 al AUX [aux] (arrastrar o tocar): etiqueta [label] y porcentaje si > 0. */
@Composable
private fun Send(ui: Mk2Ui, slot: Int, aux: Int, label: String, value: Float) {
    val p = LocalLcdPalette.current
    DragControl(
        value = value, vertical = false, absolute = true, defaultFrac = 0f,
        onSend = { f -> val v = snapSend(f); ui.cmd { mixSetSend(slot, aux, v) } },
        modifier = Modifier.fillMaxWidth().height(SendH).border(2.dp, p.ink),
    ) { f ->
        val v = snapSend(f)
        Canvas(Modifier.fillMaxSize()) {
            drawRect(p.ink.copy(alpha = 0.38f), Offset.Zero, Size(size.width * v, size.height))
        }
        MixText(
            label + if (v > 0f) (v * 100f).roundToInt().toString() else "",
            Modifier.align(Alignment.CenterStart).padding(horizontal = 3.dp), size = 14.sp,
        )
    }
}

private fun snapSend(v: Float): Float = ((v.coerceIn(0f, 1f) * 100f).roundToInt() / 100f).let { if (it < 0.02f) 0f else it }

/**
 * Fader vertical con valor en dB arriba y medidor(es) a su izquierda. [meterIdx] son índices de `ui.meters`: uno = mono
 * (canal), dos = L/R (PGM, AUX, MASTER). Escala con 0 dB al 75 % de la altura; doble toque = 0 dB.
 */
@Composable
private fun Fader(ui: Mk2Ui, db: Float, meterIdx: List<Int>, onDb: (Float) -> Unit, modifier: Modifier) {
    val p = LocalLcdPalette.current
    Row(modifier, horizontalArrangement = Arrangement.spacedBy(3.dp)) {
        Column(Modifier.fillMaxHeight().padding(top = ValueH + HandleH / 2, bottom = HandleH / 2)) {
            if (meterIdx.size == 1) MeterBar(ui, meterIdx[0], Modifier.width(10.dp).fillMaxHeight())
            else StereoMeter(ui, meterIdx[0], 6.dp, Modifier.fillMaxHeight())
        }
        DragControl(
            value = FaderCurve.dbToPos(db), vertical = true, absolute = false,
            defaultFrac = FaderCurve.dbToPos(0f),
            onSend = { f -> onDb(FaderCurve.posToDb(f)) },
            modifier = Modifier.weight(1f).fillMaxHeight(),
            insetStart = ValueH + HandleH / 2, insetEnd = HandleH / 2,
        ) { f ->
            Column(Modifier.fillMaxSize()) {
                Box(Modifier.fillMaxWidth().height(ValueH), contentAlignment = Alignment.Center) {
                    MixText(FaderCurve.dbText(FaderCurve.posToDb(f)), size = 16.sp, align = TextAlign.Center)
                }
                Canvas(Modifier.fillMaxWidth().weight(1f)) {
                    val hh = HandleH.toPx()
                    val top = hh / 2f
                    val trackH = size.height - hh
                    val cx = size.width / 2f
                    drawRect(p.ink.copy(alpha = 0.3f), Offset(cx - 2.dp.toPx(), top), Size(4.dp.toPx(), trackH))
                    for (t in TICKS) {
                        val y = top + trackH * (1f - FaderCurve.dbToPos(t))
                        val w = if (t == 0f) size.width else size.width * 0.5f
                        drawLine(p.ink.copy(alpha = if (t == 0f) 0.9f else 0.5f), Offset(cx - w / 2f, y), Offset(cx + w / 2f, y), strokeWidth = 1.dp.toPx())
                    }
                    val y = top + trackH * (1f - f)
                    val hw = minOf(size.width, 40.dp.toPx())
                    drawRect(p.ink, Offset(cx - hw / 2f, y - hh / 2f), Size(hw, hh))
                    drawLine(p.lit, Offset(cx - hw / 2f + 3.dp.toPx(), y), Offset(cx + hw / 2f - 3.dp.toPx(), y), strokeWidth = 2.dp.toPx())
                }
            }
        }
    }
}

private val TICKS = listOf(6f, 0f, -6f, -12f, -24f, -40f)

@Composable
private fun StripButton(label: String, on: Boolean, onPress: () -> Unit, modifier: Modifier) {
    val p = LocalLcdPalette.current
    val press by rememberUpdatedState(onPress)
    Box(
        modifier
            .height(BtnH)
            .border(2.dp, p.ink)
            .then(if (on) Modifier.background(p.ink) else Modifier)
            .pointerInput(Unit) { detectTapGestures(onPress = { press() }) },
        contentAlignment = Alignment.Center,
    ) { MixText(label, size = 22.sp, inverse = on) }
}

// ---------------------------------------------------------------------------------------------
// PGM, AUX y MASTER
// ---------------------------------------------------------------------------------------------

/**
 * Tira de PGM, AUX o MASTER: título, chips de su cadena (tocar = abrir FX con esa cadena y slot), fader de vol o retorno
 * y medidor estéreo ([meterIdx] = los dos índices L/R).
 */
@Composable
private fun BusStrip(
    ui: Mk2Ui,
    title: String,
    chain: Int,
    types: List<String>,
    db: Float,
    meterIdx: List<Int>,
    onDb: (Float) -> Unit,
    modifier: Modifier,
) {
    val p = LocalLcdPalette.current
    Column(modifier.padding(2.dp), verticalArrangement = Arrangement.spacedBy(StripGap)) {
        Box(Modifier.fillMaxWidth().height(NameH).background(p.ink), contentAlignment = Alignment.Center) {
            MixText(title, size = 18.sp, inverse = true)
        }
        // Siempre 4 filas (la cadena más larga, MASTER) para que los faders de la derecha queden alineados.
        for (k in 0 until 4) {
            if (k < types.size) InsChip(types[k]) { ui.openFx(chain, k) } else Spacer(Modifier.height(ChipH))
        }
        Fader(ui, db, meterIdx, onDb, Modifier.weight(1f).fillMaxWidth())
        Box(Modifier.fillMaxWidth().height(BtnH), contentAlignment = Alignment.Center) {
            MixText(if (chain in 136..139) "RET" else "VOL", size = 16.sp, modifier = Modifier.alpha(0.7f))
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Panel de EQ
// ---------------------------------------------------------------------------------------------

/**
 * Panel modal del EQ paramétrico de un canal: curva de respuesta (suma de las 4 bandas con las mismas fórmulas RBJ del núcleo,
 * eje log 20 Hz..20 kHz, ±18 dB) con un nodo arrastrable por banda (X = frecuencia, Y = ganancia; en CUT y NOTCH solo X; doble
 * toque en un nodo = esa banda por defecto), selector de banda y ON, selector de tipo, knobs FREQ / GAIN / Q, EQ ON (bypass
 * general) y RESET. Tocar fuera cierra. Va sobre el LCD (el fondo no recibe toques mientras está abierto).
 *
 * Todo cambio va al núcleo con `mixSetEq` (el mismo camino que el MIXER del MK2). Mientras se edita se muestra un borrador local
 * ([draft]) para que la curva siga al dedo sin esperar al sondeo; se descarta 800 ms después del último cambio.
 */
@Composable
private fun BoxScope.EqPanel(ui: Mk2Ui, slot: Int, ch: MixerChannel, onClose: () -> Unit) {
    val p = LocalLcdPalette.current
    var sel by remember(slot) { mutableIntStateOf(0) }
    var draft by remember(slot) { mutableStateOf<ChannelEq?>(null) }
    var edits by remember(slot) { mutableIntStateOf(0) }
    var dragging by remember { mutableStateOf(false) }
    LaunchedEffect(edits) {
        if (edits > 0) {
            delay(800)
            if (!dragging) draft = null
        }
    }
    val eq = draft ?: ch.eq
    val eqNow by rememberUpdatedState(eq)
    val b = eq.band(sel)
    // Cambia un parámetro de una banda: borrador local + orden al núcleo.
    fun setParam(i: Int, param: Int, v: Float) {
        val cur = eqNow.band(i)
        val nb = when (param) {
            EQ_P_TYPE -> cur.copy(type = v.roundToInt().coerceIn(0, 5))
            EQ_P_FREQ -> cur.copy(freq = v.coerceIn(EQ_MIN_HZ, EQ_MAX_HZ))
            EQ_P_GAIN -> cur.copy(gain = v.coerceIn(-EQ_MAX_DB, EQ_MAX_DB))
            EQ_P_Q -> cur.copy(q = v.coerceIn(EQ_MIN_Q, EQ_MAX_Q))
            else -> cur.copy(on = v >= 0.5f)
        }
        draft = eqNow.with(i, nb)
        edits++
        ui.cmd { mixSetEq(slot, i, param, v) }
    }
    Box(
        Modifier.matchParentSize().background(p.ink.copy(alpha = 0.4f))
            .pointerInput(Unit) { detectTapGestures(onTap = { onClose() }) },
    )
    Column(
        Modifier
            .align(Alignment.Center)
            .width(980.dp)
            .background(p.bgTop)
            .border(3.dp, p.ink)
            .padding(14.dp)
            .pointerInput(Unit) { detectTapGestures { } },
        verticalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            MixText("EQ  ${slotLabel(slot)} ${ui.nameOf(slot).take(14)}", Modifier.weight(1f), size = 30.sp)
            LcdChoice(if (eq.on) "EQ ON" else "EQ OFF", eq.on, {
                val v = !eqNow.on
                draft = eqNow.copy(on = v)
                edits++
                ui.cmd { mixSetEq(slot, -1, EQ_P_ON, if (v) 1f else 0f) }
            }, Modifier.width(150.dp), size = 24.sp)
            LcdChoice("RESET", false, {
                draft = ChannelEq()
                edits++
                ui.cmd { mixSetEq(slot, -1, EQ_P_RESET, 0f) }
            }, Modifier.width(130.dp), size = 24.sp)
            LcdChoice("CERRAR", true, onClose, Modifier.width(130.dp), size = 24.sp)
        }
        EqCurve(
            eq = eq, sel = sel, onSelect = { sel = it },
            onDrag = { i, hz, db, hasGain ->
                setParam(i, EQ_P_FREQ, hz)
                if (hasGain) setParam(i, EQ_P_GAIN, db)
            },
            onDragState = { dragging = it; if (!it) edits++ },
            onReset = { i ->
                val d = defaultEqBand(i)
                draft = eqNow.with(i, d)
                edits++
                ui.cmd {
                    mixSetEq(slot, i, EQ_P_TYPE, d.type.toFloat()); mixSetEq(slot, i, EQ_P_FREQ, d.freq); mixSetEq(slot, i, EQ_P_GAIN, 0f)
                    mixSetEq(slot, i, EQ_P_Q, d.q); mixSetEq(slot, i, EQ_P_ON, 1f)
                }
            },
            modifier = Modifier.fillMaxWidth().height(230.dp),
        )
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp), verticalAlignment = Alignment.CenterVertically) {
            for (i in 0 until EQ_BANDS) {
                val bi = eq.band(i)
                LcdChoice("B${i + 1}" + if (bi.on) "" else "-", sel == i, { sel = i }, Modifier.width(78.dp), size = 24.sp)
            }
            LcdChoice(if (b.on) "BANDA ON" else "BANDA OFF", b.on, { setParam(sel, EQ_P_ON, if (b.on) 0f else 1f) }, Modifier.width(170.dp), size = 22.sp)
            Spacer(Modifier.weight(1f))
            MixText("DOBLE TOQUE EN NODO/KNOB = DEFECTO", size = 16.sp, modifier = Modifier.alpha(0.7f))
        }
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            for (t in 0 until 6) {
                LcdChoice(EQ_TYPE_NAMES[t], b.type == t, { setParam(sel, EQ_P_TYPE, t.toFloat()) }, Modifier.weight(1f), size = 20.sp)
            }
        }
        // key(banda): el estado local de los knobs no pasa de una banda a la siguiente.
        key(sel) {
            val d = defaultEqBand(sel)
            Row(Modifier.fillMaxWidth().height(150.dp), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                Knob(
                    "FREQ", EqMath.freqToFrac(b.freq), { f -> setParam(sel, EQ_P_FREQ, EqMath.fracToFreq(f)) }, Modifier.weight(1f).fillMaxHeight(),
                    textFor = { EqMath.freqText(EqMath.fracToFreq(it)) }, defaultFrac = EqMath.freqToFrac(d.freq),
                    labelSize = 22.sp, valueSize = 26.sp,
                )
                Box(Modifier.weight(1f).fillMaxHeight()) {
                    Knob(
                        "GAIN", EqMath.gainToFrac(b.gain), { f -> setParam(sel, EQ_P_GAIN, snapGain(EqMath.fracToGain(f))) }, Modifier.fillMaxSize().alpha(if (b.hasGain) 1f else 0.3f),
                        textFor = { if (b.hasGain) EqMath.gainText(snapGain(EqMath.fracToGain(it))) else "--" },
                        bipolar = true, defaultFrac = 0.5f, labelSize = 22.sp, valueSize = 26.sp,
                    )
                    if (!b.hasGain) Box(Modifier.matchParentSize().pointerInput(Unit) { detectTapGestures { } })  // CUT / NOTCH: sin ganancia
                }
                Knob(
                    "Q", EqMath.qToFrac(b.q), { f -> setParam(sel, EQ_P_Q, EqMath.fracToQ(f)) }, Modifier.weight(1f).fillMaxHeight(),
                    textFor = { String.format(Locale.US, "%.2f", EqMath.fracToQ(it)) }, defaultFrac = EqMath.qToFrac(d.q),
                    labelSize = 22.sp, valueSize = 26.sp,
                )
            }
        }
    }
}

/** Ganancia a pasos de 0,1 dB con zona muerta alrededor de 0 (±0,25). */
private fun snapGain(db: Float): Float = (Math.round(db * 10f) / 10f).let { if (abs(it) < 0.25f) 0f else it }

/**
 * Curva de respuesta del EQ con sus 4 nodos. Nodo = círculo numerado (relleno = banda sonando, hueco = apagada o plana, aro =
 * seleccionada). Arrastrar un nodo cambia FREQ (X) y, si el tipo tiene ganancia, GAIN (Y); doble toque = banda por defecto.
 */
@Composable
private fun EqCurve(
    eq: ChannelEq,
    sel: Int,
    onSelect: (Int) -> Unit,
    onDrag: (band: Int, hz: Float, db: Float, hasGain: Boolean) -> Unit,
    onDragState: (Boolean) -> Unit,
    onReset: (Int) -> Unit,
    modifier: Modifier,
) {
    val p = LocalLcdPalette.current
    val measurer = rememberTextMeasurer()
    val eqNow by rememberUpdatedState(eq)
    val select by rememberUpdatedState(onSelect)
    val drag by rememberUpdatedState(onDrag)
    val dragState by rememberUpdatedState(onDragState)
    val reset by rememberUpdatedState(onReset)
    var widthPx by remember { mutableIntStateOf(0) }
    val curve = remember(eq, widthPx) { EqMath.curve(eq, (widthPx / 3).coerceIn(2, 400)) }
    fun nodeOf(b: EqBandInfo, w: Float, h: Float) = Offset(EqMath.freqToFrac(b.freq) * w, if (b.hasGain) (1f - EqMath.gainToFrac(b.gain)) * h else h / 2f)
    Canvas(
        modifier
            .border(2.dp, p.ink)
            .pointerInput(Unit) {
                detectTapGestures(onDoubleTap = { pos ->
                    val w = size.width.toFloat(); val h = size.height.toFloat()
                    val i = (0 until EQ_BANDS).minByOrNull { (nodeOf(eqNow.band(it), w, h) - pos).getDistance() } ?: return@detectTapGestures
                    if ((nodeOf(eqNow.band(i), w, h) - pos).getDistance() <= 40.dp.toPx()) { select(i); reset(i) }
                })
            }
            .pointerInput(Unit) {
                awaitEachGesture {
                    val down = awaitFirstDown(requireUnconsumed = false)
                    val w = size.width.toFloat(); val h = size.height.toFloat()
                    val r = 40.dp.toPx()
                    var best = -1
                    var bestD = r
                    for (i in 0 until EQ_BANDS) {
                        val d = (nodeOf(eqNow.band(i), w, h) - down.position).getDistance()
                        if (d <= bestD) { best = i; bestD = d }
                    }
                    if (best < 0) return@awaitEachGesture
                    select(best)
                    val hasGain = eqNow.band(best).hasGain
                    var active = false
                    var lastAt = 0L
                    var lastHz = Float.NaN
                    var lastDb = Float.NaN
                    try {
                        while (true) {
                            val ev = awaitPointerEvent()
                            val c = ev.changes.firstOrNull { it.id == down.id } ?: break
                            if (!c.pressed) break
                            if (!active && (c.position - down.position).getDistance() > viewConfiguration.touchSlop) {
                                active = true
                                dragState(true)
                            }
                            if (active) {
                                lastHz = EqMath.fracToFreq(c.position.x / w)
                                lastDb = snapGain(EqMath.fracToGain(1f - c.position.y / h))
                                val now = SystemClock.uptimeMillis()
                                if (now - lastAt >= 30L) { drag(best, lastHz, lastDb, hasGain); lastAt = now; lastHz = Float.NaN }
                                c.consume()
                            }
                        }
                    } finally {
                        if (active) {
                            if (!lastHz.isNaN()) drag(best, lastHz, lastDb, hasGain)  // último valor si la limitación se lo saltó
                            dragState(false)
                        }
                    }
                }
            },
    ) {
        val w = size.width
        val h = size.height
        widthPx = w.toInt()
        val grid = p.ink.copy(alpha = 0.18f)
        val tick = TextStyle(fontFamily = Vt323, fontSize = 15.sp, color = p.ink.copy(alpha = 0.75f))
        // rejilla: décadas y medias décadas en X; 0 dB, ±6, ±12 y ±18 en Y
        for ((hz, label) in listOf(20f to "20", 50f to "50", 100f to "100", 200f to "200", 500f to "500", 1000f to "1k", 2000f to "2k", 5000f to "5k", 10000f to "10k", 20000f to "")) {
            val x = EqMath.freqToFrac(hz) * w
            drawLine(if (hz == 100f || hz == 1000f || hz == 10000f) p.ink.copy(alpha = 0.32f) else grid, Offset(x, 0f), Offset(x, h), strokeWidth = 1.dp.toPx())
            if (label.isNotEmpty()) drawText(measurer, label, Offset(x + 3.dp.toPx(), h - 18.dp.toPx()), tick)
        }
        for (db in listOf(-18, -12, -6, 0, 6, 12, 18)) {
            val y = (1f - EqMath.gainToFrac(db.toFloat())) * h
            drawLine(if (db == 0) p.ink.copy(alpha = 0.7f) else grid, Offset(0f, y), Offset(w, y), strokeWidth = (if (db == 0) 2 else 1).dp.toPx())
            if (db != 0 && db != 18 && db != -18) drawText(measurer, (if (db > 0) "+" else "") + db, Offset(3.dp.toPx(), y - 14.dp.toPx()), tick)
        }
        // curva y relleno hasta la línea de 0 dB
        if (curve.size > 1) {
            val zero = h / 2f
            fun yOf(db: Float) = (1f - EqMath.gainToFrac(db)) * h
            val line = Path()
            val fill = Path()
            for (i in curve.indices) {
                val x = w * i / (curve.size - 1)
                val y = yOf(curve[i])
                if (i == 0) { line.moveTo(x, y); fill.moveTo(x, zero); fill.lineTo(x, y) } else { line.lineTo(x, y); fill.lineTo(x, y) }
            }
            fill.lineTo(w, zero)
            fill.close()
            drawPath(fill, p.ink.copy(alpha = if (eq.on) 0.2f else 0.08f))
            drawPath(line, p.ink.copy(alpha = if (eq.on) 1f else 0.5f), style = Stroke(3.dp.toPx(), cap = StrokeCap.Round))
        }
        // nodos
        for (i in 0 until EQ_BANDS) {
            val bd = eq.band(i)
            val c = nodeOf(bd, w, h)
            val live = eq.on && bd.on
            val rr = 13.dp.toPx()
            if (live && bd.needed) drawCircle(p.ink, rr, c) else drawCircle(p.bgTop, rr, c)
            drawCircle(p.ink.copy(alpha = if (live) 1f else 0.5f), rr, c, style = Stroke(2.dp.toPx()))
            if (i == sel) drawCircle(p.ink, rr + 5.dp.toPx(), c, style = Stroke(2.dp.toPx()))
            val tl = measurer.measure("${i + 1}", TextStyle(fontFamily = Vt323, fontSize = 20.sp, color = if (live && bd.needed) p.lit else p.ink))
            drawText(tl, topLeft = Offset(c.x - tl.size.width / 2f, c.y - tl.size.height / 2f))
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Previews
// ---------------------------------------------------------------------------------------------

/** UI de preview con el mixer de [FakeData] y medidores con valores. */
internal fun previewMixerUi(
    mode: String = "mixer", anySolo: Boolean = false, selChain: Int = 136, selSlot: Int = 0, fxPage: Int = 1,
): Mk2Ui =
    previewPageUi(FakeData.mixerStatusJson(mode, anySolo, selChain, selSlot, fxPage)).also {
        it.selectedSlot = 5
        it.names = FakeData.kit
        FakeData.meters(1700L).copyInto(it.meters)
        it.meterTick.intValue++
    }

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun MixerScreenPreview() {
    val ui = remember { previewMixerUi() }
    PreviewChassis { MixerScreen(ui, Modifier.fillMaxSize()) }
}

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun MixerScreenSoloPreview() {
    val ui = remember { previewMixerUi(anySolo = true) }
    PreviewChassis { MixerScreen(ui, Modifier.fillMaxSize()) }
}
