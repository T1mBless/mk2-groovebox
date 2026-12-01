package dev.mk2.groovebox.ui.screens

import androidx.compose.foundation.Canvas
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
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.tooling.preview.Preview
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.ui.components.FKey
import dev.mk2.groovebox.ui.components.FKeyRow
import dev.mk2.groovebox.ui.components.HardKey
import dev.mk2.groovebox.ui.components.Lcd
import dev.mk2.groovebox.ui.components.LcdConfirmBand
import dev.mk2.groovebox.ui.components.LcdText
import dev.mk2.groovebox.ui.components.LcdTitleBar
import dev.mk2.groovebox.ui.components.LcdWaveform
import dev.mk2.groovebox.ui.components.pageField
import dev.mk2.groovebox.ui.state.FakeBackend
import dev.mk2.groovebox.ui.state.FakeData
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.state.UiMenu
import dev.mk2.groovebox.ui.state.PageField
import dev.mk2.groovebox.ui.state.PageState
import dev.mk2.groovebox.ui.state.parseUiStatus
import dev.mk2.groovebox.ui.theme.LocalLcdPalette
import java.util.Locale

/**
 * Pantalla genérica de página: LCD con el título y los campos en dos columnas (el campo con foco en vídeo
 * inverso), teclas F contextuales y transporte. En la página `program` añade a la derecha la onda del pad
 * seleccionado (con marcadores Start/End) y una mini rejilla para elegir pad sin que suene.
 * Si la página no tiene campos muestra su mensaje (por defecto "EN CONSTRUCCIÓN").
 */
@Composable
fun PageScreen(ui: Mk2Ui, page: PageState, modifier: Modifier = Modifier) {
    val program = page.mode == "program"
    Column(modifier, verticalArrangement = Arrangement.spacedBy(12.dp)) {
        Row(Modifier.weight(1f).fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(24.dp)) {
            Column(Modifier.weight(1f).fillMaxHeight(), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                Lcd(
                    ui.lcdTheme.palette, Modifier.fillMaxWidth().weight(1f),
                    onLongPress = { ui.openMenu(UiMenu.PALETTE) }, onBounds = ui::reportLcdBounds,
                ) {
                    val s = ui.core
                    LcdTitleBar("==== ${page.title.ifEmpty { "PAGE" }} ====", String.format(Locale.US, "BAR %03d.%02d.000", s.bar, s.beat))
                    if (page.fields.isEmpty()) {
                        Box(Modifier.fillMaxSize().padding(top = 34.dp), contentAlignment = Alignment.Center) {
                            LcdText(page.message.ifEmpty { "EN CONSTRUCCIÓN" }, size = 40.sp)
                        }
                    } else {
                        PageFields(ui, page, Modifier.padding(start = 14.dp, top = 46.dp, end = 14.dp))
                    }
                    LcdConfirmBand(ui)
                }
                if (page.mode == "step") StepRow(ui, Modifier.fillMaxWidth().padding(horizontal = 14.dp))
                PageFKeys(ui, page)
            }
            if (program) ProgramSide(ui, page, Modifier.width(430.dp).fillMaxHeight())
        }
        TransportRow(ui)
    }
}

private val FieldRowHeight = 40.dp
private val FieldRowGap = 2.dp

/**
 * Campos en dos columnas. Si no caben todas las filas en el LCD se muestra una ventana de filas que sigue
 * al foco (también cuando cambia desde el MK2): la fila enfocada siempre es visible. Sin scroll táctil
 * (arrastrar en vertical ajusta el campo); ^ / v indican que hay más filas arriba o abajo.
 */
@Composable
private fun PageFields(ui: Mk2Ui, page: PageState, modifier: Modifier) {
    val rows = page.fields.chunked(2)
    val holder = remember { intArrayOf(0) }
    BoxWithConstraints(modifier.fillMaxWidth().fillMaxHeight().padding(bottom = 6.dp)) {
        val slotH = FieldRowHeight + FieldRowGap
        val visible = ((maxHeight + FieldRowGap) / slotH).toInt().coerceIn(1, rows.size.coerceAtLeast(1))
        val focusRow = (page.focus.coerceIn(0, (page.fields.size - 1).coerceAtLeast(0))) / 2
        var first = holder[0]
        if (focusRow < first) first = focusRow
        if (focusRow >= first + visible) first = focusRow - visible + 1
        first = first.coerceIn(0, (rows.size - visible).coerceAtLeast(0))
        holder[0] = first
        Column(Modifier.fillMaxWidth(), verticalArrangement = Arrangement.spacedBy(FieldRowGap)) {
            for (row in first until minOf(rows.size, first + visible)) {
                val pair = rows[row]
                Row(Modifier.fillMaxWidth().height(FieldRowHeight), horizontalArrangement = Arrangement.spacedBy(24.dp)) {
                    pair.forEachIndexed { col, f ->
                        val idx = row * 2 + col
                        FieldCell(ui, idx, f, idx == page.focus, Modifier.weight(1f))
                    }
                    if (pair.size == 1) Spacer(Modifier.weight(1f))
                }
            }
        }
        if (first > 0) LcdText("^", Modifier.align(Alignment.TopEnd), size = 22.sp)
        if (first + visible < rows.size) LcdText("v", Modifier.align(Alignment.BottomEnd), size = 22.sp)
    }
}

/** Etiqueta y valor de un campo; el valor va en vídeo inverso si tiene el foco. Gestos: ver [pageField]. */
@Composable
private fun FieldCell(ui: Mk2Ui, index: Int, f: PageField, focused: Boolean, modifier: Modifier) {
    Row(
        modifier.fillMaxHeight().pageField(ui, index, f.editable),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        LcdText("${f.label}:")
        Spacer(Modifier.width(8.dp))
        LcdText(f.value, inverse = focused)
    }
}

@Composable
private fun PageFKeys(ui: Mk2Ui, page: PageState) {
    val n = page.fields.size
    val f = page.focus.coerceIn(0, (n - 1).coerceAtLeast(0))
    val has = n > 0
    FKeyRow(
        listOf(
            FKey("◄ CAMPO", enabled = has, onPress = { ui.cmd { focusField((f - 1 + n) % n) } }),
            FKey("CAMPO ►", enabled = has, onPress = { ui.cmd { focusField((f + 1) % n) } }),
            FKey("−", enabled = has, onPress = { ui.cmd { adjustField(f, -1, false) } }),
            FKey("+", enabled = has, onPress = { ui.cmd { adjustField(f, 1, false) } }),
            FKey("DEFAULT", enabled = has, onPress = { ui.cmd { fieldDefault(f) } }),
            FKey("ENTER", onPress = { ui.cmd { pressEnter() } }),
        ),
    )
}

// ---------------------------------------------------------------------------------------------
// Panel derecho de PROGRAM
// ---------------------------------------------------------------------------------------------

@Composable
private fun ProgramSide(ui: Mk2Ui, page: PageState, modifier: Modifier) {
    val slot = ui.effectiveSlot
    val name = ui.nameOf(slot)
    LaunchedEffect(slot, name, ui.waveVersion) { ui.loadWave(slot) }
    val dur = durationSeconds(page)
    val startFrac = fraction(page.field("start"), dur)
    val endFrac = fraction(page.field("end"), dur)
    val title = if (slot < 0) "--" else "${'A' + slot / 16}${String.format(Locale.US, "%02d", slot % 16 + 1)} $name"
    Column(modifier, verticalArrangement = Arrangement.spacedBy(12.dp)) {
        Lcd(ui.lcdTheme.palette, Modifier.fillMaxWidth().height(250.dp)) {
            LcdTitleBar(title, "")
            Box(Modifier.fillMaxSize().padding(start = 4.dp, end = 4.dp, top = 46.dp, bottom = 8.dp)) {
                LcdWaveform(ui.wave, Modifier.fillMaxSize())
                WaveMarkers(startFrac, endFrac, Modifier.fillMaxSize())
                FilterCurve(page, Modifier.fillMaxSize())
            }
        }
        MiniPadGrid(ui, slot, Modifier.weight(1f).fillMaxWidth())
    }
}

/** Líneas verticales de Start y End sobre la onda ([LcdWaveform] deja 8 dp de margen a cada lado). */
@Composable
private fun WaveMarkers(start: Float?, end: Float?, modifier: Modifier) {
    val p = LocalLcdPalette.current
    Canvas(modifier) {
        val padX = 8.dp.toPx()
        val w = size.width - 2 * padX
        fun mark(frac: Float?, flagRight: Boolean) {
            if (frac == null) return
            val x = padX + frac.coerceIn(0f, 1f) * w
            drawLine(p.ink, Offset(x, 0f), Offset(x, size.height), strokeWidth = 3.dp.toPx())
            val fw = 12.dp.toPx()
            val fh = 10.dp.toPx()
            drawRect(p.ink, Offset(if (flagRight) x else x - fw, 0f), Size(fw, fh))
        }
        mark(start, flagRight = true)
        mark(end, flagRight = false)
    }
}

/** Número de un valor tipo "1.3k", "1200 Hz", "25", "+40" (con sufijo k = x1000); null si no hay. */
private fun number(f: PageField?): Double? {
    val v = f?.value?.trim() ?: return null
    val m = Regex("^[-+]?\\d+(?:[.,]\\d+)?").find(v) ?: return null
    val x = m.value.replace(',', '.').toDoubleOrNull() ?: return null
    return if (v.substring(m.range.last + 1).trimStart().startsWith("k", ignoreCase = true)) x * 1000.0 else x
}

/**
 * Curva orientativa del filtro (ftype/cutoff/reso de la página) sobre la onda. Solo si ftype no es OFF.
 * Respuesta de 2º orden: LP por defecto; HP o BP si el tipo lo contiene. Eje de frecuencia logarítmico 20 Hz..20 kHz.
 */
@Composable
private fun FilterCurve(page: PageState, modifier: Modifier) {
    val type = page.field("ftype")?.value?.trim()?.uppercase() ?: return
    if (type.isEmpty() || type == "OFF") return
    val cutoff = (number(page.field("cutoff")) ?: 1000.0).coerceIn(20.0, 20000.0)
    val resoRaw = number(page.field("reso")) ?: 0.0
    val reso = (if (resoRaw > 1.0) resoRaw / 100.0 else resoRaw).coerceIn(0.0, 1.0)
    val p = LocalLcdPalette.current
    Canvas(modifier) {
        val q = 0.7 + reso * 8.0
        val path = androidx.compose.ui.graphics.Path()
        val steps = 96
        val top = size.height * 0.1f
        val bottom = size.height * 0.9f
        for (i in 0..steps) {
            val f = 20.0 * Math.pow(1000.0, i / steps.toDouble())
            val x = f / cutoff
            val den = Math.sqrt((1 - x * x) * (1 - x * x) + (x / q) * (x / q))
            val mag = when {
                type.contains("HP") -> x * x / den
                type.contains("BP") -> (x / q) / den
                else -> 1.0 / den
            }
            val db = (20 * Math.log10(mag.coerceAtLeast(1e-6))).coerceIn(-36.0, 18.0)
            val y = bottom - ((db + 36.0) / 54.0).toFloat() * (bottom - top)
            val px = size.width * i / steps
            if (i == 0) path.moveTo(px, y) else path.lineTo(px, y)
        }
        drawPath(path, p.ink, style = androidx.compose.ui.graphics.drawscope.Stroke(2.dp.toPx()))
    }
}

@Composable
private fun MiniPadGrid(ui: Mk2Ui, selected: Int, modifier: Modifier) {
    val bank = ui.bank
    Column(modifier, verticalArrangement = Arrangement.spacedBy(6.dp)) {
        PadRows.forEach { row ->
            Row(Modifier.weight(1f).fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                row.forEach { n ->
                    val slot = bank * 16 + n - 1
                    HardKey(
                        label = String.format(Locale.US, "%02d", n),
                        onClick = { ui.selectSlotSilently(slot) },
                        modifier = Modifier.weight(1f),
                        height = 52.dp,
                        shadow = 2.dp,
                        active = slot == selected,
                        textColor = if (ui.core.isMuted(n - 1)) dev.mk2.groovebox.ui.theme.Mk2Colors.TextDim
                        else dev.mk2.groovebox.ui.theme.Mk2Colors.Text,
                    )
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Start/End en fracción de la duración
// ---------------------------------------------------------------------------------------------

private val DURATION_IDS = listOf("length", "len", "dur", "duration", "total")

/** Valor numérico de un campo ("0.250", "0.25s", "250ms") en segundos, o null. */
private fun seconds(f: PageField?): Double? {
    val v = f?.value?.trim() ?: return null
    val m = Regex("^[-+]?\\d+(?:[.,]\\d+)?").find(v) ?: return null
    val x = m.value.replace(',', '.').toDoubleOrNull() ?: return null
    return if (v.substring(m.range.last + 1).trim().equals("ms", ignoreCase = true)) x / 1000.0 else x
}

/** Duración del sample en segundos si algún campo la informa (length, dur...); si no, null (sin marcadores). */
private fun durationSeconds(page: PageState): Double? =
    DURATION_IDS.firstNotNullOfOrNull { id -> seconds(page.field(id))?.takeIf { it > 0.0 } }

private fun fraction(f: PageField?, duration: Double?): Float? {
    val sec = seconds(f) ?: return null
    val d = duration ?: return null
    return (sec / d).toFloat().coerceIn(0f, 1f)
}

// ---------------------------------------------------------------------------------------------
// Previews
// ---------------------------------------------------------------------------------------------

internal fun previewPageUi(json: String): Mk2Ui = previewUi().also {
    val p = parseUiStatus(json)
    it.core = p.ui
    it.browse = p.browse
    it.project = p.project
}

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun PageScreenProgramPreview() {
    val ui = remember { previewPageUi(FakeData.programStatusJson) }
    PreviewChassis { PageScreen(ui, ui.core.page!!, Modifier.fillMaxSize()) }
}

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun PageScreenMachinePreview() {
    val ui = remember { previewPageUi(FakeData.machineStatusJson) }
    PreviewChassis { PageScreen(ui, ui.core.page!!, Modifier.fillMaxSize()) }
}

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun PageScreenEmptyPreview() {
    val ui = remember { Mk2Ui(FakeBackend) }
    PreviewChassis { PageScreen(ui, PageState("mixer", "MIXER"), Modifier.fillMaxSize()) }
}

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun PageScreenStepPreview() {
    val ui = remember { previewSeqUi(FakeData.seqStatusJson("step", tick = 960)) }
    PreviewChassis { PageScreen(ui, ui.core.page!!, Modifier.fillMaxSize()) }
}
