package dev.mk2.groovebox.ui.screens

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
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
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.text.PlatformTextStyle
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.style.LineHeightStyle
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.tooling.preview.Preview
import androidx.compose.ui.unit.TextUnit
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.ui.components.DragControl
import dev.mk2.groovebox.ui.components.FaderCurve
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
import dev.mk2.groovebox.ui.state.FakeData
import dev.mk2.groovebox.ui.state.MixerChannel
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.theme.LocalLcdPalette
import dev.mk2.groovebox.ui.theme.Vt323
import java.util.Locale
import kotlin.math.abs
import kotlin.math.exp
import kotlin.math.ln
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

/** Mini indicador del EQ: 3 barras (LOW, MID, HIGH) desde la línea central, ±15 dB. Tocar = abrir el panel. */
@Composable
private fun EqBox(ch: MixerChannel, onTap: () -> Unit) {
    val p = LocalLcdPalette.current
    val tap by rememberUpdatedState(onTap)
    val flat = ch.eqFlat
    Box(
        Modifier
            .fillMaxWidth()
            .height(EqH)
            .border(2.dp, p.ink)
            .pointerInput(Unit) { detectTapGestures(onPress = { tap() }) },
    ) {
        Canvas(Modifier.fillMaxSize().alpha(if (flat) 0.45f else 1f)) {
            val mid = size.height / 2f
            val gains = floatArrayOf(ch.eqLow, ch.eqMid, ch.eqHigh)
            val cell = size.width / 3f
            for (i in 0 until 3) {
                val h = (gains[i] / 15f).coerceIn(-1f, 1f) * (mid - 2.dp.toPx())
                val w = cell * 0.5f
                val x = cell * i + (cell - w) / 2f
                if (h >= 0f) drawRect(p.ink, Offset(x, mid - h), Size(w, maxOf(h, 1.dp.toPx())))
                else drawRect(p.ink, Offset(x, mid), Size(w, -h))
            }
            drawLine(p.ink.copy(alpha = 0.7f), Offset(0f, mid), Offset(size.width, mid), strokeWidth = 1.dp.toPx())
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

private const val EQ_HZ_MIN = 200f
private const val EQ_HZ_MAX = 8000f

private fun eqGainFrac(db: Float) = ((db + 15f) / 30f).coerceIn(0f, 1f)
private fun eqGainFromFrac(f: Float): Float = (Math.round((f * 30f - 15f) * 2f) / 2f).let { if (abs(it) < 0.25f) 0f else it }
private fun eqHzFrac(hz: Float) = (ln(hz.coerceIn(EQ_HZ_MIN, EQ_HZ_MAX) / EQ_HZ_MIN) / ln(EQ_HZ_MAX / EQ_HZ_MIN)).coerceIn(0f, 1f)
private fun eqHzFromFrac(f: Float): Float = Math.round(EQ_HZ_MIN * exp(f.coerceIn(0f, 1f) * ln(EQ_HZ_MAX / EQ_HZ_MIN))).toFloat()
private fun eqGainText(db: Float) = (if (db > 0f) "+" else "") + String.format(Locale.US, "%.1f", db) + " dB"
private fun eqHzText(hz: Float) = if (hz >= 1000f) String.format(Locale.US, "%.2f kHz", hz / 1000f) else "${hz.roundToInt()} Hz"

/**
 * Panel modal del EQ de un canal: LOW, MID, FREQ (log 200 Hz..8 kHz) y HIGH como barras arrastrables (doble toque =
 * plano / 1 kHz), RESET y CERRAR. Tocar fuera cierra. Va sobre el LCD (el fondo no recibe toques mientras está abierto).
 */
@Composable
private fun BoxScope.EqPanel(ui: Mk2Ui, slot: Int, ch: MixerChannel, onClose: () -> Unit) {
    val p = LocalLcdPalette.current
    Box(
        Modifier.matchParentSize().background(p.ink.copy(alpha = 0.4f))
            .pointerInput(Unit) { detectTapGestures(onTap = { onClose() }) },
    )
    Column(
        Modifier
            .align(Alignment.Center)
            .width(720.dp)
            .background(p.bgTop)
            .border(3.dp, p.ink)
            .padding(14.dp)
            .pointerInput(Unit) { detectTapGestures { } },
        verticalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            MixText("EQ  ${slotLabel(slot)} ${ui.nameOf(slot).take(14)}", Modifier.weight(1f), size = 30.sp)
            LcdChoice("RESET", false, {
                ui.cmd { mixSetEq(slot, 0, 0f); mixSetEq(slot, 1, 0f); mixSetEq(slot, 2, 1000f); mixSetEq(slot, 3, 0f) }
            }, Modifier.width(130.dp), size = 24.sp)
            LcdChoice("CERRAR", true, onClose, Modifier.width(130.dp), size = 24.sp)
        }
        EqRow("LOW", eqGainFrac(ch.eqLow), 0.5f, { eqGainText(eqGainFromFrac(it)) }) { f -> val v = eqGainFromFrac(f); ui.cmd { mixSetEq(slot, 0, v) } }
        EqRow("MID", eqGainFrac(ch.eqMid), 0.5f, { eqGainText(eqGainFromFrac(it)) }) { f -> val v = eqGainFromFrac(f); ui.cmd { mixSetEq(slot, 1, v) } }
        EqRow("FREQ", eqHzFrac(ch.eqHz), eqHzFrac(1000f), { eqHzText(eqHzFromFrac(it)) }) { f -> val v = eqHzFromFrac(f); ui.cmd { mixSetEq(slot, 2, v) } }
        EqRow("HIGH", eqGainFrac(ch.eqHigh), 0.5f, { eqGainText(eqGainFromFrac(it)) }) { f -> val v = eqGainFromFrac(f); ui.cmd { mixSetEq(slot, 3, v) } }
        MixText("DOBLE TOQUE = RESET DE LA BANDA", size = 18.sp, modifier = Modifier.alpha(0.7f))
    }
}

@Composable
private fun EqRow(name: String, value: Float, defaultFrac: Float, text: (Float) -> String, onSend: (Float) -> Unit) {
    val p = LocalLcdPalette.current
    Row(Modifier.fillMaxWidth().height(60.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
        MixText(name, Modifier.width(100.dp), size = 30.sp)
        DragControl(
            value = value, vertical = false, absolute = true, defaultFrac = defaultFrac, onSend = onSend,
            modifier = Modifier.weight(1f).fillMaxHeight().border(2.dp, p.ink),
        ) { f ->
            Canvas(Modifier.fillMaxSize()) {
                val c = size.width * defaultFrac
                val x = size.width * f
                drawRect(p.ink.copy(alpha = 0.38f), Offset(minOf(c, x), 0f), Size(abs(x - c), size.height))
                val w = 6.dp.toPx()
                drawRect(p.ink, Offset((x - w / 2f).coerceIn(0f, size.width - w), 0f), Size(w, size.height))
                drawLine(p.ink.copy(alpha = 0.6f), Offset(c, 0f), Offset(c, size.height), strokeWidth = 1.dp.toPx())
            }
            MixText(text(f), Modifier.align(Alignment.CenterEnd).padding(end = 10.dp), size = 28.sp, align = TextAlign.End)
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
