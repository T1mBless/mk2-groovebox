package dev.mk2.groovebox.ui.screens

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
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
import androidx.compose.runtime.key
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.getValue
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
import dev.mk2.groovebox.ui.state.FakeData
import dev.mk2.groovebox.ui.state.FxUnitInfo
import dev.mk2.groovebox.ui.state.MixerChannel
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.theme.LocalLcdPalette
import dev.mk2.groovebox.ui.theme.Vt323
import kotlin.math.abs
import kotlin.math.roundToInt

/**
 * Pantalla MIXER (modo "mixer"), estilo C. Pestañas de banco A–H y, en el ancho del LCD, las 16 tiras del banco más
 * 3 de retorno (FX A, FX B, MASTER); cada tira mide ~60 dp a 1280 dp de ancho. Decisión: las 16 caben con texto de
 * 16–18 sp y botones M/S apilados (cada uno de ancho completo de tira), así que no hay scroll ni media banco: ver el
 * banco entero a la vez es lo que se usa para mezclar.
 *
 * Tira de canal (arriba a abajo): nombre del pad (tocar = seleccionarlo), pan, SND A, SND B, dB + medidor + fader,
 * M y S. Los medidores se dibujan en Canvas que leen `ui.meters` al dibujar (ver [MetersEffect]) y no recomponen.
 * Los controles muestran el valor local al instante y mandan al núcleo con limitación de ~30 ms ([DragControl]).
 */
@Composable
fun MixerScreen(ui: Mk2Ui, modifier: Modifier = Modifier) {
    MetersEffect(ui)
    LaunchedEffect(ui) { ui.refreshAllNames() }
    val mixer = ui.core.mixer
    val selected = ui.effectiveSlot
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
                        Modifier.fillMaxWidth().weight(1f).padding(horizontal = 6.dp, vertical = 4.dp),
                        horizontalArrangement = Arrangement.spacedBy(3.dp),
                    ) {
                        for (i in 0 until 16) {
                            val slot = ui.bank * 16 + i
                            ChannelStrip(
                                ui, slot, i, mixer.channel(i), slot == selected, ui.isSlotMuted(slot),
                                dim = mixer.anySolo && !mixer.channel(i).solo,
                                modifier = Modifier.weight(1f).fillMaxHeight(),
                            )
                        }
                        Spacer(Modifier.width(5.dp))
                        for (u in 0 until 3) ReturnStrip(ui, u, mixer.unit(u), Modifier.weight(1.3f).fillMaxHeight())
                    }
                }
            }
            LcdConfirmBand(ui)
        }
        TransportRow(ui)
    }
}

private val NameH = 42.dp
private val CtlH = 26.dp
private val BtnH = 34.dp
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
        MixText("DOBLE TOQUE = RESET", size = 18.sp, modifier = Modifier.alpha(0.7f))
    }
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
                MixText(slotLabel(slot), size = 16.sp, inverse = selected)
                MixText(name.ifEmpty { "--" }.take(8), size = 18.sp, inverse = selected)
            }
        }
        // Pan.
        DragControl(
            value = (ch.pan + 1f) / 2f, vertical = false, absolute = true, defaultFrac = 0.5f,
            onSend = { f -> val v = snapPan(f * 2f - 1f); ui.cmd { mixSetPan(slot, v) } },
            modifier = Modifier.fillMaxWidth().height(CtlH).border(2.dp, p.ink),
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
                panText(v), Modifier.align(if (v > 0.05f) Alignment.CenterStart else Alignment.CenterEnd).padding(horizontal = 4.dp),
                size = 16.sp,
            )
        }
        Send(ui, slot, 0, "A", ch.sa)
        Send(ui, slot, 1, "B", ch.sb)
        // dB + medidor + fader.
        Fader(ui, ch.vol, listOf(idx), { db -> ui.cmd { mixSetVol(slot, db) } }, Modifier.weight(1f).fillMaxWidth())
        // M / S.
        StripButton("M", muted, { ui.cmd { toggleSlotMute(slot) } })
        StripButton("S", ch.solo, { ui.cmd { mixSetSolo(slot, !ch.solo) } })
    }
}

private fun snapPan(v: Float): Float {
    val c = v.coerceIn(-1f, 1f)
    return if (abs(c) < 0.05f) 0f else (c * 100f).roundToInt() / 100f
}

/** Mini barra de envío 0..1 (arrastrar o tocar): etiqueta [label] y porcentaje si > 0. */
@Composable
private fun Send(ui: Mk2Ui, slot: Int, bus: Int, label: String, value: Float) {
    val p = LocalLcdPalette.current
    DragControl(
        value = value, vertical = false, absolute = true, defaultFrac = 0f,
        onSend = { f -> val v = snapSend(f); ui.cmd { mixSetSend(slot, bus, v) } },
        modifier = Modifier.fillMaxWidth().height(CtlH).border(2.dp, p.ink),
    ) { f ->
        val v = snapSend(f)
        Canvas(Modifier.fillMaxSize()) {
            drawRect(p.ink.copy(alpha = 0.38f), Offset.Zero, Size(size.width * v, size.height))
        }
        MixText(
            label + if (v > 0f) (v * 100f).roundToInt().toString() else "",
            Modifier.align(Alignment.CenterStart).padding(horizontal = 4.dp), size = 16.sp,
        )
    }
}

private fun snapSend(v: Float): Float = ((v.coerceIn(0f, 1f) * 100f).roundToInt() / 100f).let { if (it < 0.02f) 0f else it }

/**
 * Fader vertical con valor en dB arriba y medidor(es) a su izquierda. [meterIdx] son índices de `ui.meters`: uno = mono
 * (canal), dos = L/R (retornos). Escala con 0 dB al 75 % de la altura; doble toque = 0 dB.
 */
@Composable
private fun Fader(ui: Mk2Ui, db: Float, meterIdx: List<Int>, onDb: (Float) -> Unit, modifier: Modifier) {
    val p = LocalLcdPalette.current
    Row(modifier, horizontalArrangement = Arrangement.spacedBy(3.dp)) {
        Column(Modifier.fillMaxHeight().padding(top = ValueH + HandleH / 2, bottom = HandleH / 2)) {
            if (meterIdx.size == 1) MeterBar(ui, meterIdx[0], Modifier.width(12.dp).fillMaxHeight())
            else StereoMeter(ui, meterIdx[0], 7.dp, Modifier.fillMaxHeight())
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
                    MixText(FaderCurve.dbText(FaderCurve.posToDb(f)), size = 18.sp, align = TextAlign.Center)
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
private fun StripButton(label: String, on: Boolean, onPress: () -> Unit, modifier: Modifier = Modifier) {
    val p = LocalLcdPalette.current
    val press by rememberUpdatedState(onPress)
    Box(
        modifier
            .fillMaxWidth()
            .height(BtnH)
            .border(2.dp, p.ink)
            .then(if (on) Modifier.background(p.ink) else Modifier)
            .pointerInput(Unit) { detectTapGestures(onPress = { press() }) },
        contentAlignment = Alignment.Center,
    ) { MixText(label, size = 24.sp, inverse = on) }
}

// ---------------------------------------------------------------------------------------------
// Retornos
// ---------------------------------------------------------------------------------------------

/** Retorno de FX A, FX B o MASTER: nombre del tipo (tocar = abrir FX con esa unidad), fader y medidor estéreo. */
@Composable
private fun ReturnStrip(ui: Mk2Ui, unit: Int, fx: FxUnitInfo, modifier: Modifier) {
    val p = LocalLcdPalette.current
    val title = when (unit) { 0 -> "FX A"; 1 -> "FX B"; else -> "MASTER" }
    Column(modifier.padding(2.dp), verticalArrangement = Arrangement.spacedBy(StripGap)) {
        Box(Modifier.fillMaxWidth().height(NameH).background(p.ink), contentAlignment = Alignment.Center) {
            MixText(title, size = 22.sp, inverse = true)
        }
        Box(
            Modifier
                .fillMaxWidth()
                .height(CtlH * 3 + StripGap * 2)
                .border(2.dp, p.ink)
                .pointerInput(unit) {
                    detectTapGestures(onPress = { ui.selectFxUnit(unit); ui.cmd { setMode("fx") } })
                },
            contentAlignment = Alignment.Center,
        ) {
            Column(horizontalAlignment = Alignment.CenterHorizontally) {
                MixText(fx.name, size = 20.sp, modifier = Modifier.alpha(if (fx.type == "off") 0.55f else 1f))
                MixText("EDITAR >", size = 16.sp, modifier = Modifier.alpha(0.7f))
            }
        }
        Fader(
            ui, fx.ret, listOf(16 + unit * 2, 17 + unit * 2),
            { db -> ui.cmd { fxSetReturn(unit, db) } }, Modifier.weight(1f).fillMaxWidth(),
        )
        Box(Modifier.fillMaxWidth().height(BtnH * 2 + StripGap), contentAlignment = Alignment.Center) {
            MixText(if (unit == 2) "VOL MASTER" else "RETORNO", size = 16.sp, modifier = Modifier.alpha(0.7f))
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Previews
// ---------------------------------------------------------------------------------------------

/** UI de preview con el mixer de [FakeData] y medidores con valores. */
internal fun previewMixerUi(mode: String = "mixer", anySolo: Boolean = false, fxUnit: Int = 0): Mk2Ui =
    previewPageUi(FakeData.mixerStatusJson(mode, anySolo, fxUnit)).also {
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
