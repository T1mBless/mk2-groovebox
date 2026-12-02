package dev.mk2.groovebox.ui.components

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.theme.LocalLcdPalette
import java.util.Locale

/** Casilla de elección en estilo LCD (>= 44 dp de alto): vídeo inverso si está elegida. */
@Composable
fun LcdChoice(
    text: String,
    selected: Boolean,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    size: androidx.compose.ui.unit.TextUnit = 24.sp,
    marked: Boolean = false,
) {
    val p = LocalLcdPalette.current
    val click by rememberUpdatedState(onClick)
    Box(
        modifier
            .height(44.dp)
            .border(2.dp, p.ink)
            .then(if (selected) Modifier.background(p.ink) else Modifier)
            .pointerInput(Unit) { detectTapGestures { click() } },
        contentAlignment = Alignment.Center,
    ) { LcdText(if (marked) "$text*" else text, inverse = selected, size = size) }
}

/** Nombre de un slot absoluto: "A01".."H16". */
fun slotLabel(slot: Int): String =
    if (slot < 0) "--" else "${'A' + (slot / 16).coerceIn(0, 7)}${String.format(Locale.US, "%02d", slot % 16 + 1)}"

/**
 * Diálogo APLICAR (dentro de [MenuLayer]): destino con una minirejilla de bancos A..H y 16 pads, modo PADS (no
 * destructivo: los pads apuntan a trozos del sample) o NUEVOS (cada slice se copia como sample nuevo) y confirmación.
 * El núcleo no pide confirmación: se confirma aquí.
 */
@Composable
fun SampleApplyDialog(ui: Mk2Ui) {
    val info = remember { ui.core.sampleEdit }
    val initial = (info?.dest ?: -1).takeIf { it in 0 until 128 } ?: ui.effectiveSlot.coerceAtLeast(0)
    var dest by remember { mutableIntStateOf(initial) }
    var bank by remember { mutableIntStateOf(initial / 16) }
    var mode by remember { mutableStateOf(if (info?.amode == "new") "new" else "pads") }
    var choke by remember { mutableStateOf(info?.choke ?: true) }
    val n = info?.slices?.size ?: 0
    Column(Modifier.padding(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
        LcdText("- APLICAR SLICES -", size = 28.sp)
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
            Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                for (r in 0 until 2) {
                    Row(horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                        for (c in 0 until 4) {
                            val b = r * 4 + c
                            LcdChoice(('A' + b).toString(), b == bank, { bank = b }, Modifier.weight(1f))
                        }
                    }
                }
                for (row in listOf(listOf(13, 14, 15, 16), listOf(9, 10, 11, 12), listOf(5, 6, 7, 8), listOf(1, 2, 3, 4))) {
                    Row(horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                        row.forEach { k ->
                            val slot = bank * 16 + k - 1
                            val named = slot / 16 == ui.bank && ui.names.getOrElse(slot % 16) { "" }.isNotEmpty()
                            LcdChoice(
                                String.format(Locale.US, "%02d", k), slot == dest, { dest = slot },
                                Modifier.weight(1f), marked = named,
                            )
                        }
                    }
                }
            }
            Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(6.dp)) {
                LcdText("DESTINO: ${slotLabel(dest)}", size = 26.sp)
                LcdChoice("PADS", mode == "pads", { mode = "pads" }, Modifier.fillMaxWidth())
                LcdChoice("NUEVOS", mode == "new", { mode = "new" }, Modifier.fillMaxWidth())
                LcdText(
                    if (mode == "pads") "NO DESTRUCTIVO: LOS PADS" else "COPIA CADA SLICE COMO",
                    size = 20.sp,
                )
                LcdText(
                    if (mode == "pads") "APUNTAN A CADA TROZO" else "SAMPLE NUEVO",
                    size = 20.sp,
                )
                LcdChoice(
                    if (choke) "CHOKE: UN TROZO A LA VEZ" else "CHOKE OFF: SE PISAN", choke, { choke = !choke },
                    Modifier.fillMaxWidth(),
                )
                LcdText("$n SLICES DESDE ${slotLabel(dest)}", size = 22.sp)
                LcdText("* = PAD CON SAMPLE", size = 18.sp)
            }
        }
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            LcdButton("APLICAR", {
                val d = dest
                val m = mode
                val c = choke
                ui.cmd {
                    sampleSetChoke(c)
                    sampleApply(d, m)
                }
                ui.closeMenus()
            }, Modifier.weight(1f), enabled = n > 0)
            LcdButton("CANCELAR", { ui.closeMenus() }, Modifier.weight(1f))
        }
    }
}

/** Confirmación de RECORTAR: descarta lo que queda fuera de START..END. */
@Composable
fun SampleCropDialog(ui: Mk2Ui) {
    val info = remember { ui.core.sampleEdit }
    val rate = (info?.rate ?: 44100).coerceAtLeast(1)
    val total = (info?.frames ?: 0).toDouble() / rate
    val kept = ((info?.end ?: 0) - (info?.start ?: 0)).coerceAtLeast(0).toDouble() / rate
    Column(Modifier.padding(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
        LcdText("¿RECORTAR EL SAMPLE?", size = 30.sp)
        LcdText(String.format(Locale.US, "SE QUEDA START..END: %.3fs DE %.3fs", kept, total), size = 22.sp)
        LcdText("LO DE FUERA SE DESCARTA (HAY DESHACER)", size = 22.sp)
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            LcdButton("RECORTAR", {
                ui.cmd { sampleCrop() }
                ui.closeMenus()
            }, Modifier.weight(1f))
            LcdButton("CANCELAR", { ui.closeMenus() }, Modifier.weight(1f))
        }
    }
}
