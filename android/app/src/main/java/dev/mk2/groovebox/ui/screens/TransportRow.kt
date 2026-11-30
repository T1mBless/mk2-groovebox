package dev.mk2.groovebox.ui.screens

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import dev.mk2.groovebox.ui.components.HardKey
import dev.mk2.groovebox.ui.components.Led
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.theme.Mk2Colors

/** REC, OVER DUB, STOP, PLAY y PLAY START con sus LEDs. Se usa en PADS y en las demás pantallas. */
@Composable
fun TransportRow(ui: Mk2Ui, modifier: Modifier = Modifier) {
    val s = ui.core
    val recording = s.transport == "recording"
    val countIn = s.transport == "countin"
    val running = s.transport != "stopped"
    Row(
        modifier.fillMaxWidth().padding(horizontal = 14.dp),
        horizontalArrangement = Arrangement.spacedBy(12.dp),
        verticalAlignment = Alignment.Bottom,
    ) {
        val m = Modifier.weight(1f)
        HardKey(
            "REC", { ui.cmd { toggleRecord() } }, m, height = 52.dp, shadow = 3.dp,
            active = recording || countIn,
            textColor = if (recording || countIn || s.recordArmed) Mk2Colors.RecActiveText else Mk2Colors.Text,
            ledAbove = {
                // Fijo grabando; parpadeando en la cuenta previa; tenue si está armado.
                Led(
                    on = recording || countIn || s.recordArmed, color = Mk2Colors.LedRed,
                    blink = countIn, dim = s.recordArmed && !recording && !countIn,
                )
            },
        )
        HardKey(
            // Por ahora hace lo mismo que REC si el transporte está en marcha (overdub real: pendiente).
            "OVER DUB", { if (running) ui.cmd { toggleRecord() } }, m, height = 52.dp, shadow = 3.dp,
            ledAbove = { Led(on = false, color = Mk2Colors.LedRed) },
        )
        HardKey(
            "STOP", { ui.cmd { stop() } }, m, height = 52.dp, shadow = 3.dp,
            ledAbove = { Led(on = false, color = Mk2Colors.LedGreen) },
        )
        HardKey(
            "PLAY", { ui.cmd { play() } }, m, height = 52.dp, shadow = 3.dp,
            active = s.transport == "playing" || recording,
            ledAbove = { Led(on = s.transport == "playing" || recording, color = Mk2Colors.LedGreen) },
        )
        HardKey(
            "PLAY START", { ui.cmd { playFromStart() } }, m, height = 52.dp, shadow = 3.dp,
            ledAbove = { Led(on = false, color = Mk2Colors.LedGreen) },
        )
    }
}
