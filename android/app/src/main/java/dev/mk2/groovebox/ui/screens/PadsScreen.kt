package dev.mk2.groovebox.ui.screens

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
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.tooling.preview.Preview
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.ui.components.FKey
import dev.mk2.groovebox.ui.components.FKeyRow
import dev.mk2.groovebox.ui.components.HardKey
import dev.mk2.groovebox.ui.components.Lcd
import dev.mk2.groovebox.ui.components.Led
import dev.mk2.groovebox.ui.components.Levels16Menu
import dev.mk2.groovebox.ui.components.LcdProgress
import dev.mk2.groovebox.ui.components.LcdSoftRow
import dev.mk2.groovebox.ui.components.LcdText
import dev.mk2.groovebox.ui.components.LcdTitleBar
import dev.mk2.groovebox.ui.components.LcdWaveform
import dev.mk2.groovebox.ui.components.PadButton
import dev.mk2.groovebox.ui.components.PaletteMenu
import dev.mk2.groovebox.ui.components.fieldGestures
import dev.mk2.groovebox.ui.components.pageField
import dev.mk2.groovebox.ui.components.SoftLabel
import dev.mk2.groovebox.ui.state.AudioInfo
import dev.mk2.groovebox.ui.state.FakeBackend
import dev.mk2.groovebox.ui.state.FakeData
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.state.PageField
import dev.mk2.groovebox.ui.state.PageState
import dev.mk2.groovebox.ui.state.UiStatus
import dev.mk2.groovebox.ui.state.gridLabel
import dev.mk2.groovebox.ui.theme.LcdTheme
import dev.mk2.groovebox.ui.theme.Mk2Colors
import java.util.Locale
import kotlin.math.roundToInt

/** Pantalla PADS: LCD + teclas F + transporte a la izquierda; bancos y cuadrícula de pads a la derecha. */
@Composable
fun PadsScreen(ui: Mk2Ui, modifier: Modifier = Modifier) {
    var levelsMenu by remember { mutableStateOf(false) }
    Row(modifier, horizontalArrangement = Arrangement.spacedBy(28.dp)) {
        Column(Modifier.width(720.dp).fillMaxHeight(), verticalArrangement = Arrangement.spacedBy(12.dp)) {
            LcdMain(ui, levelsMenu, onLevelsMenuClose = { levelsMenu = false })
            PadsFKeys(ui, onLevelsMenu = { levelsMenu = true })
            Column(Modifier.weight(1f).fillMaxWidth(), verticalArrangement = Arrangement.SpaceEvenly) {
                QuickKeys(ui)
                TransportRow(ui)
            }
        }
        Column(Modifier.weight(1f).fillMaxHeight(), verticalArrangement = Arrangement.spacedBy(12.dp)) {
            BankRow(ui)
            PadGrid(ui, Modifier.weight(1f))
        }
    }
}

// ---------------------------------------------------------------------------------------------
// LCD
// ---------------------------------------------------------------------------------------------

@Composable
private fun LcdMain(ui: Mk2Ui, levelsMenu: Boolean, onLevelsMenuClose: () -> Unit) {
    var menu by remember { mutableStateOf(false) }
    Lcd(ui.lcdTheme.palette, Modifier.fillMaxWidth().height(398.dp), onLongPress = { menu = true }) {
        MainTitle(ui)
        MainFields(ui, Modifier.padding(start = 14.dp, top = 46.dp, end = 14.dp))
        MainWave(ui, Modifier.padding(start = 14.dp, top = 206.dp, end = 14.dp))
        LcdProgress(
            { ui.loopPos.floatValue },
            Modifier.padding(start = 14.dp, top = 294.dp, end = 14.dp).fillMaxWidth().height(12.dp),
        )
        MainNotice(ui, Modifier.padding(start = 14.dp, top = 318.dp))
        MainSoftRow(ui, Modifier.align(Alignment.BottomStart))
        if (menu) PaletteMenu(ui, onClose = { menu = false })
        if (levelsMenu) Levels16Menu(ui, onClose = onLevelsMenuClose)
    }
}

@Composable
private fun MainTitle(ui: Mk2Ui) {
    val s = ui.core
    LcdTitleBar("==== MAIN ====", String.format(Locale.US, "BAR %03d.%02d.000", s.bar, s.beat))
}

@Composable
private fun MainFields(ui: Mk2Ui, modifier: Modifier) {
    val s = ui.core
    val page = s.page?.takeIf { it.mode == "main" }
    val slot = ui.effectiveSlot
    val padText = if (slot < 0) "--" else {
        "${'A' + slot / 16}${String.format(Locale.US, "%02d", slot % 16 + 1)} ${ui.nameOf(slot)}"
    }
    val click = when (s.clickMode) { "rec" -> "REC only"; "on" -> "ON"; else -> "OFF" }
    val tc = if (s.quantize) gridLabel(s.quantizeGrid) else "OFF"
    val vol = page?.field("vol")?.value ?: "--"
    Column(modifier, verticalArrangement = Arrangement.spacedBy(2.dp)) {
        FieldRow({ LcdText("Seq: 01 Sin título") }, { TempoField(ui, page, s) })
        FieldRow(
            {
                // Con 16L TUNE activo (o el foco en scale/root/oct) la fila muestra "16L: TUNE DORI D +1" (la escala,
                // la tónica y la octava son campos de MAIN: tocar para enfocar, arrastrar para cambiar).
                val focusId = page?.fields?.getOrNull(page.focus)?.id
                val scaleFocus = focusId == "scale" || focusId == "root" || focusId == "oct"
                val l16Value = page?.field("l16")?.value ?: if (s.levels16) s.levels16Type.uppercase() else "OFF"
                val showScale = page != null && page.indexOf("scale") >= 0 &&
                    ((s.levels16 && s.levels16Type == "tune") || scaleFocus)
                Row(horizontalArrangement = Arrangement.spacedBy(if (showScale) 8.dp else 14.dp), verticalAlignment = Alignment.CenterVertically) {
                    if (!showScale) LcdText("Pgm: ${'A' + s.bank} kit")
                    MainField(ui, page, "l16", "16L:", l16Value)
                    if (showScale) {
                        MainField(ui, page, "scale", "", page.field("scale")?.value ?: "")
                        MainField(ui, page, "root", "", page.field("root")?.value ?: "")
                        MainField(ui, page, "oct", "", page.field("oct")?.value ?: "")
                    }
                }
            },
            { MainField(ui, page, "loop", "Loop:", "${s.loopBars} bars") },
        )
        FieldRow(
            { MainField(ui, page, "pad", "Pad:", padText) },
            {
                Row(horizontalArrangement = Arrangement.spacedBy(14.dp), verticalAlignment = Alignment.CenterVertically) {
                    LcdText(String.format(Locale.US, "Vel: %03d", s.lastVel))
                    MainField(ui, page, "vol", "Vol:", vol)
                }
            },
        )
        FieldRow(
            {
                Row(horizontalArrangement = Arrangement.spacedBy(14.dp), verticalAlignment = Alignment.CenterVertically) {
                    MainField(ui, page, "tc", "Tc:", tc)
                    MainField(ui, page, "swing", "Sw:", "${ui.swingPercent().roundToInt()}%")
                }
            },
            { MainField(ui, page, "click", "Click:", click) },
        )
    }
}

@Composable
private fun FieldRow(left: @Composable () -> Unit, right: @Composable () -> Unit) {
    Row(Modifier.fillMaxWidth().height(33.6.dp), horizontalArrangement = Arrangement.spacedBy(24.dp)) {
        Box(Modifier.weight(1f), contentAlignment = Alignment.CenterStart) { left() }
        Box(Modifier.weight(1f), contentAlignment = Alignment.CenterStart) { right() }
    }
}

/**
 * Campo de la página MAIN: [id] es el id del campo en `page.fields`. Si tiene el foco va en vídeo inverso.
 * Tocar lo enfoca, arrastrar en vertical lo ajusta (1 paso por 14 dp; con dos dedos, fino) y el doble toque
 * lo lleva a su valor por defecto. Sin página (nativo antiguo) o sin ese campo, es solo texto.
 */
@Composable
private fun MainField(ui: Mk2Ui, page: PageState?, id: String, label: String, value: String) {
    val idx = page?.indexOf(id) ?: -1
    val focused = idx >= 0 && page?.focus == idx
    val mod = if (idx >= 0) Modifier.fillMaxHeight().pageField(ui, idx, page?.fields?.get(idx)?.editable ?: true) else Modifier
    Row(mod, verticalAlignment = Alignment.CenterVertically) {
        if (label.isNotEmpty()) {
            LcdText(label)
            Spacer(Modifier.width(6.dp))
        }
        LcdText(value, inverse = focused)
    }
}

/**
 * Campo Tempo. Con página del núcleo usa el mecanismo general de campos (foco, arrastre con adjustField).
 * Si el nativo es antiguo y no informa la página, cae al arrastre directo de BPM de antes.
 */
@Composable
private fun TempoField(ui: Mk2Ui, page: PageState?, s: UiStatus) {
    val idx = page?.indexOf("tempo") ?: -1
    if (idx >= 0) {
        MainField(ui, page, "tempo", "Tempo:", String.format(Locale.US, "%05.1f", s.bpm))
        return
    }
    Row(
        Modifier
            .fillMaxHeight()
            .fieldGestures(
                onFocus = { ui.beginBpmDrag() },
                onAdjust = { d, fine -> ui.nudgeBpm(d * if (fine) 0.1 else 1.0) },
                onDefault = {},
            ),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        LcdText("Tempo:")
        Spacer(Modifier.width(6.dp))
        LcdText(String.format(Locale.US, "%05.1f", s.bpm), inverse = true)
    }
}

@Composable
private fun MainWave(ui: Mk2Ui, modifier: Modifier) {
    val slot = ui.effectiveSlot
    val name = ui.nameOf(slot)
    LaunchedEffect(slot, name, ui.waveVersion) { ui.loadWave(slot) }
    LcdWaveform(ui.wave, modifier.fillMaxWidth().height(76.dp))
}

@Composable
private fun MainNotice(ui: Mk2Ui, modifier: Modifier) {
    val n = ui.notice
    if (n.isNotEmpty()) LcdText(n, modifier, inverse = true, size = 26.sp)
}

@Composable
private fun MainSoftRow(ui: Mk2Ui, modifier: Modifier) {
    val s = ui.core
    LcdSoftRow(
        listOf(
            SoftLabel("BANK-"), SoftLabel("BANK+"), SoftLabel("FULL LV", active = s.fullLevel),
            SoftLabel(if (s.levels16) "16L ${s.levels16Type.uppercase()}" else "16 LV", active = s.levels16), SoftLabel("N.REPEAT", active = s.repeat), SoftLabel("TAP"),
        ),
        modifier,
    )
}

// ---------------------------------------------------------------------------------------------
// Teclas F
// ---------------------------------------------------------------------------------------------

@Composable
private fun PadsFKeys(ui: Mk2Ui, onLevelsMenu: () -> Unit) {
    val s = ui.core
    FKeyRow(
        listOf(
            FKey("F1", onPress = { ui.cmd { setBank((ui.core.bank - 1).coerceAtLeast(0)) } }),
            FKey("F2", onPress = { ui.cmd { setBank((ui.core.bank + 1).coerceAtMost(7)) } }),
            FKey("F3", active = s.fullLevel, onPress = { ui.cmd { toggleFullLevel() } }),
            FKey("F4", active = s.levels16, onPress = { ui.toggleLevels16() }, onLongPress = onLevelsMenu),
            FKey("F5", active = s.repeat, onPress = {
                val c = ui.core
                val grid = if (c.quantizeGrid in 0..7) c.quantizeGrid else 4
                ui.cmd { setNoteRepeat(!c.repeat, grid) }
            }),
            FKey("F6", onPress = { ui.cmd { tapTempo() } }),
        ),
    )
}

// ---------------------------------------------------------------------------------------------
// Teclas rápidas
// ---------------------------------------------------------------------------------------------

@Composable
private fun QuickKeys(ui: Mk2Ui) {
    val s = ui.core
    Row(
        Modifier.fillMaxWidth().padding(horizontal = 14.dp),
        horizontalArrangement = Arrangement.spacedBy(12.dp),
        verticalAlignment = Alignment.Bottom,
    ) {
        val m = Modifier.weight(1f)
        val amber = Mk2Colors.LedAmber
        HardKey("QUANTIZE", { ui.toggleQuantize() }, m, height = 44.dp, shadow = 3.dp, fontSize = 12.sp, spacing = 1.5.sp,
            ledAbove = { Led(on = s.quantize, color = amber) })
        HardKey("SWING", { ui.cycleSwing() }, m, height = 44.dp, shadow = 3.dp, fontSize = 12.sp, spacing = 1.5.sp,
            ledAbove = { Led(on = ui.swingPercent() > 50.5, color = amber) })
        HardKey("LENGTH", { ui.cycleLength() }, m, height = 44.dp, shadow = 3.dp, fontSize = 12.sp, spacing = 1.5.sp,
            ledAbove = { Led(on = s.transport == "stopped", color = amber, dim = true) })
        HardKey("CLICK", { ui.cycleClick() }, m, height = 44.dp, shadow = 3.dp, fontSize = 12.sp, spacing = 1.5.sp,
            ledAbove = { Led(on = s.clickMode == "rec" || s.clickMode == "on", color = amber) })
        val undoN = s.undoShown
        HardKey(if (undoN > 0) "UNDO $undoN" else "UNDO", { ui.undo() }, m, height = 44.dp, shadow = 3.dp, fontSize = 12.sp, spacing = 1.5.sp,
            ledAbove = { Led(on = undoN > 0, color = amber, dim = true) },
            onLongPress = { ui.redo() })
        HardKey("ERASE", { ui.eraseDown() }, m, height = 44.dp, shadow = 3.dp, fontSize = 12.sp, spacing = 1.5.sp,
            onRelease = { ui.eraseUp() },
            ledAbove = { Led(on = ui.eraseHeld || s.erase, color = Mk2Colors.LedRed) })
    }
}

// ---------------------------------------------------------------------------------------------
// Bancos y pads
// ---------------------------------------------------------------------------------------------

@Composable
private fun BankRow(ui: Mk2Ui) {
    val bank = ui.bank
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        for (i in 0 until 8) {
            HardKey(
                label = ('A' + i).toString(),
                onClick = { ui.cmd { setBank(i) } },
                modifier = Modifier.weight(1f),
                height = 30.dp,
                shadow = 0.dp,
                active = i == bank,
                cornerRadius = 3.dp,
                ledAbove = { Led(on = i == bank, color = Mk2Colors.LedAmber) },
            )
        }
    }
}

internal val PadRows = listOf(listOf(13, 14, 15, 16), listOf(9, 10, 11, 12), listOf(5, 6, 7, 8), listOf(1, 2, 3, 4))

/**
 * Sub-etiqueta del pad [k] (0..15) en 16 LEVELS según el tipo ("vel", "tune", "filter", "decay"). En TUNE usa
 * [labels] (statusJson().levels16Labels, ya calculadas por el núcleo: "D3", "E3"...); sin ellas (nativo antiguo)
 * cae a "+k st".
 */
internal fun level16Label(type: String, k: Int, labels: List<String> = emptyList()): String = when (type) {
    "tune" -> labels.getOrNull(k)?.takeIf { it.isNotEmpty() } ?: "+$k st"
    "filter" -> {
        val hz = 80.0 * Math.pow(2.0, k * 0.5)
        if (hz < 1000.0) "${hz.roundToInt()}" else String.format(Locale.US, "%.1fk", hz / 1000.0)
    }
    "decay" -> "${((k + 1) * 100f / 16f).roundToInt()}%"
    else -> "${(k + 1) * 8 - 1}"
}

@Composable
private fun PadGrid(ui: Mk2Ui, modifier: Modifier) {
    val bank = ui.bank
    val names = ui.names
    val selected = ui.selectedSlot
    Column(
        modifier
            .fillMaxWidth()
            .drawBehind {
                val corner = CornerRadius(8.dp.toPx())
                drawRoundRect(Mk2Colors.Recess, Offset.Zero, size, corner)
                drawRoundRect(
                    Brush.verticalGradient(listOf(Mk2Colors.KeyBorder, Color.Transparent), 0f, 8.dp.toPx()),
                    Offset.Zero, Size(size.width, 8.dp.toPx()), corner,
                )
            }
            .padding(16.dp),
        verticalArrangement = Arrangement.spacedBy(14.dp),
    ) {
        PadRows.forEach { row ->
            Row(Modifier.weight(1f).fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(14.dp)) {
                row.forEach { n ->
                    val idx = n - 1
                    PadButton(
                        id = "${'A' + bank}${String.format(Locale.US, "%02d", n)}",
                        name = names[idx],
                        selected = selected == bank * 16 + idx,
                        flash = ui.flash[idx],
                        onDown = { t -> ui.padDown(idx, t) },
                        onUp = { slot -> ui.padUp(slot) },
                        peakWindowMs = { ui.peakWindowMs },
                        modifier = Modifier.weight(1f).fillMaxHeight(),
                        muted = ui.core.isMuted(idx),
                        subText = if (ui.core.levels16) level16Label(ui.core.levels16Type, idx, ui.core.levels16Labels) else null,
                        levelFrac = if (ui.core.levels16) (idx + 1) / 16f else null,
                    )
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Preview
// ---------------------------------------------------------------------------------------------

internal fun previewUi(theme: LcdTheme = LcdTheme.VERDE): Mk2Ui = Mk2Ui(FakeBackend).also {
    it.core = UiStatus(
        initialized = true, transport = "playing", bpm = 92.0, bar = 2, beat = 3, loopBars = 4, lastPad = 5,
        lastName = "hat_open", lastVel = 96, repeat = true, quantize = true, quantizeGrid = 4, swing = 56.0,
        clickMode = "rec", levels16 = false, undoDepth = 3,
        padMutes = List(16) { it == 2 || it == 7 },
        page = PageState(
            "main", "MAIN", focus = 0,
            fields = listOf(
                PageField("tempo", "Tempo", "092.0"), PageField("loop", "Loop", "4"), PageField("tc", "Tc", "1/16"),
                PageField("swing", "Swing", "56"), PageField("click", "Click", "REC"), PageField("vol", "Vol", "100"),
                PageField("pad", "Pad", "A06"), PageField("l16", "16L", "OFF"),
                PageField("scale", "Scale", "CHR"), PageField("root", "Root", "C"), PageField("oct", "Oct", "+0"),
            ),
        ),
    )
    it.audio = AudioInfo(48000, 22.0, 4, true)
    it.names = FakeData.kit
    it.selectedSlot = 5
    it.wave = FakeData.peaks(128)
    it.loopPos.floatValue = 0.58f
    it.flash[0].value = true
    it.applyLcdTheme(theme)
}

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun PadsScreenPreview() {
    val ui = remember { previewUi() }
    PreviewChassis { PadsScreen(ui, Modifier.fillMaxSize()) }
}

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun PadsScreenAmberPreview() {
    val ui = remember { previewUi(LcdTheme.AMBAR) }
    PreviewChassis { PadsScreen(ui, Modifier.fillMaxSize()) }
}
