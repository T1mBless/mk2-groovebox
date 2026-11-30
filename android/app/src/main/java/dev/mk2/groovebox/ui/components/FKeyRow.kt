package dev.mk2.groovebox.ui.components

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.unit.dp

/** Tecla F: [label] es lo que se ve en la tecla (normalmente "F1".."F6"). */
data class FKey(
    val label: String,
    val enabled: Boolean = true,
    val active: Boolean = false,
    val onPress: () -> Unit = {},
    val onLongPress: (() -> Unit)? = null,
    /** Si no es null, la tecla lleva un LED de ese color (encendido cuando [active]). */
    val led: Color? = null,
)

/**
 * 6 teclas F alineadas con las 6 celdas de [LcdSoftRow]: mismo margen lateral (6 dp del LCD + 14 dp del
 * marco = 20 dp) y mismo hueco (4 dp), así cada tecla queda justo debajo de su etiqueta.
 */
@Composable
fun FKeyRow(keys: List<FKey>, modifier: Modifier = Modifier) {
    Row(
        modifier.fillMaxWidth().padding(horizontal = 20.dp),
        horizontalArrangement = Arrangement.spacedBy(4.dp),
    ) {
        keys.forEach { k ->
            val led = k.led
            HardKey(
                label = k.label,
                onClick = k.onPress,
                onLongPress = k.onLongPress,
                enabled = k.enabled,
                active = k.active,
                height = 40.dp,
                modifier = Modifier.weight(1f),
                ledInside = if (led != null) ({ Led(on = k.active, color = led) }) else null,
            )
        }
    }
}
