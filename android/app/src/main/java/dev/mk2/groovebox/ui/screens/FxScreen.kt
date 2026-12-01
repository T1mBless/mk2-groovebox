package dev.mk2.groovebox.ui.screens

import androidx.compose.foundation.Canvas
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
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.input.pointer.pointerInput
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
import dev.mk2.groovebox.ui.components.MetersEffect
import dev.mk2.groovebox.ui.components.StereoMeter
import dev.mk2.groovebox.ui.state.FxUnitInfo
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.theme.LocalLcdPalette
import kotlinx.coroutines.delay
import java.util.Locale
import kotlin.math.roundToInt

/**
 * Pantalla FX (modo "fx"), estilo C: pestañas A / B / MASTER (la unidad es `core.mixer.fxUnit`, vía `ui.fxUnit`, que MIXER deja elegida
 * al tocar un retorno), chips de tipo, 4 controles grandes con el nombre (`pn`) y el valor (`pv`) tal como los da el
 * núcleo (los escalonados, `steps` > 0, como una fila de pasos tocables), MIX y RETURN (en MASTER: MASTER VOL, que
 * va por `fxSetReturn(2, db)`) y los medidores de la unidad. Los controles muestran el valor local al instante y
 * mandan al núcleo con limitación de ~30 ms; los medidores se dibujan sin recomponer (ver [MetersEffect]).
 */
@Composable
fun FxScreen(ui: Mk2Ui, modifier: Modifier = Modifier) {
    MetersEffect(ui)
    val unit = ui.fxUnit.coerceIn(0, 2)
    val fx = ui.core.mixer.unit(unit)
    Column(modifier, verticalArrangement = Arrangement.spacedBy(12.dp)) {
        Lcd(ui.lcdTheme.palette, Modifier.fillMaxWidth().weight(1f), onBounds = ui::reportLcdBounds) {
            Column(Modifier.fillMaxSize()) {
                LcdTitleBar("== FX ${UnitTabs[unit]} · ${fx.name} ==", "MODE + 14")
                key(unit) { FxBody(ui, unit, fx) }
            }
            LcdConfirmBand(ui)
        }
        TransportRow(ui)
    }
}

private val UnitTabs = listOf("A", "B", "MASTER")
private val FxTypes = listOf("off" to "OFF", "delay" to "DELAY", "reverb" to "REVERB", "filter" to "FILTER", "vinyl" to "VINYL", "comp" to "COMP")

@Composable
private fun FxBody(ui: Mk2Ui, unit: Int, fx: FxUnitInfo) {
    // Tipo pendiente: se muestra al instante hasta que el núcleo lo confirma (o a los 800 ms).
    var pendingType by remember { mutableStateOf<String?>(null) }
    LaunchedEffect(fx.type) { pendingType = null }
    LaunchedEffect(pendingType) { if (pendingType != null) { delay(800); pendingType = null } }
    val shownType = pendingType ?: fx.type

    Column(Modifier.fillMaxSize().padding(horizontal = 10.dp, vertical = 6.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            for (u in 0 until 3) {
                val t = ui.core.mixer.unit(u)
                LcdChoice(
                    UnitTabs[u] + if (t.type != "off") "  ${t.name}" else "", u == unit,
                    { ui.selectFxUnit(u) }, Modifier.weight(1f), size = 24.sp,
                )
            }
        }
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            for ((id, label) in FxTypes) {
                LcdChoice(label, shownType == id, { pendingType = id; ui.cmd { fxSetType(unit, id) } }, Modifier.weight(1f), size = 24.sp)
            }
        }
        Row(Modifier.fillMaxWidth().weight(1f), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
            Column(Modifier.weight(1f).fillMaxHeight(), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                if (fx.type == "off") {
                    Box(Modifier.fillMaxWidth().weight(1f), contentAlignment = Alignment.Center) {
                        LcdText("SIN EFECTO · ELIGE UN TIPO", size = 34.sp)
                    }
                } else {
                    for (i in 0 until 4) {
                        val rowMod = Modifier.fillMaxWidth().weight(1f).heightIn(min = 52.dp, max = 84.dp)
                        if (fx.steps[i] > 1) {
                            StepRow(ui, unit, i, fx, rowMod)
                        } else {
                            ParamRow(
                                fx.pn[i].ifEmpty { "P${i + 1}" }, fx.p[i], { fx.pv[i] }, absentDefault = null,
                                onSend = { v -> ui.cmd { fxSetParam(unit, i, v) } }, modifier = rowMod,
                            )
                        }
                    }
                    ParamRow(
                        "MIX", fx.mix, { String.format(Locale.US, "%d%%", (fx.mix * 100f).roundToInt()) }, absentDefault = null,
                        onSend = { v -> ui.cmd { fxSetParam(unit, 4, v) } },
                        modifier = Modifier.fillMaxWidth().weight(1f).heightIn(min = 52.dp, max = 84.dp),
                        textFor = { f -> String.format(Locale.US, "%d%%", (f * 100f).roundToInt()) },
                    )
                }
                ParamRow(
                    if (unit == 2) "MASTER VOL" else "RETURN", FaderCurve.dbToPos(fx.ret), { FaderCurve.dbText(fx.ret) + " dB" },
                    absentDefault = FaderCurve.dbToPos(0f),
                    onSend = { f -> val db = FaderCurve.posToDb(f); ui.cmd { fxSetReturn(unit, db) } },
                    modifier = Modifier.fillMaxWidth().weight(1f).heightIn(min = 52.dp, max = 84.dp),
                    textFor = { f -> FaderCurve.dbText(FaderCurve.posToDb(f)) + " dB" },
                )
            }
            // Medidores de la unidad.
            Column(Modifier.width(76.dp).fillMaxHeight(), horizontalAlignment = Alignment.CenterHorizontally) {
                LcdText("OUT", size = 22.sp)
                StereoMeter(ui, 16 + unit * 2, 28.dp, Modifier.weight(1f).padding(top = 4.dp, bottom = 4.dp))
            }
        }
    }
}

/**
 * Fila de un parámetro continuo: nombre, barra grande (tocar o arrastrar; la posición es el valor local) y el valor
 * a la derecha dentro de la barra. [pv] es el texto del núcleo; [textFor], si existe, calcula el texto a partir del
 * valor local (MIX y RETURN, que el núcleo no formatea). [absentDefault] != null activa el doble toque = ese valor.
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
) {
    val p = LocalLcdPalette.current
    Row(modifier, verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
        LcdText(name, Modifier.width(170.dp), size = 32.sp)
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
                textFor?.invoke(f) ?: pv(), Modifier.align(Alignment.CenterEnd).padding(end = 10.dp), size = 32.sp,
                textAlign = TextAlign.End,
            )
        }
    }
}

/** Fila de un parámetro escalonado: una casilla por paso (tocar = elegir); la elegida va en vídeo inverso. */
@Composable
private fun StepRow(ui: Mk2Ui, unit: Int, index: Int, fx: FxUnitInfo, modifier: Modifier) {
    val n = fx.steps[index]
    val fromCore = (fx.p[index] * (n - 1)).roundToInt().coerceIn(0, n - 1)
    var local by remember { mutableStateOf<Int?>(null) }
    LaunchedEffect(fromCore) { local = null }
    LaunchedEffect(local) { if (local != null) { delay(600); local = null } }
    val sel = local ?: fromCore
    val labels = remember(fx.type, index, n, fx.pl) { stepLabels(fx.type, index, n, fx.pl[index]) }
    Row(modifier, verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
        LcdText(fx.pn[index].ifEmpty { "P${index + 1}" }, Modifier.width(170.dp), size = 32.sp)
        Row(Modifier.weight(1f).fillMaxHeight().padding(vertical = 4.dp), horizontalArrangement = Arrangement.spacedBy(4.dp)) {
            for (s in 0 until n) {
                StepCell(labels[s], s == sel, Modifier.weight(1f).fillMaxHeight()) {
                    local = s
                    val v = s / (n - 1).toFloat()
                    ui.cmd { fxSetParam(unit, index, v) }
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
 * Etiquetas de los pasos de los parámetros escalonados (del contrato, §2). Respaldo si el núcleo no manda `pl`; si el tipo o el número de pasos no coincide con la tabla se numeran los pasos.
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
        else -> null
    }
    return if (l != null && l.size == n) l else List(n) { "${it + 1}" }
}

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun FxScreenPreview() {
    val ui = remember { previewMixerUi("fx", fxUnit = 1) }
    PreviewChassis { FxScreen(ui, Modifier.fillMaxSize()) }
}

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun FxScreenMasterPreview() {
    val ui = remember { previewMixerUi("fx", fxUnit = 2) }
    PreviewChassis { FxScreen(ui, Modifier.fillMaxSize()) }
}
