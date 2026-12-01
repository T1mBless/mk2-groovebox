package dev.mk2.groovebox.ui.components

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Row
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.ui.theme.Mk2Colors

/** Modos de la app (la tecla DIAG vive aparte, en la cabecera). */
enum class Mode(val label: String, val id: String) {
    PADS("PADS", "main"), SAMPLE("SAMPLE", "sample"), SEQ("SEQ", "seq"), BROWSE("BROWSE", "browse"),
    MIXER("MIXER", "mixer"), FX("FX", "fx"), REC_IN("REC IN", "recin"), PGM("PGM", "program"),
}

/** Fila de modos con el LED ámbar del modo activo ([selected] = null: ninguno, p. ej. en DIAG). */
@Composable
fun ModeBar(selected: Mode?, onSelect: (Mode) -> Unit, modifier: Modifier = Modifier) {
    Row(modifier, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        Mode.entries.forEach { m ->
            val on = m == selected
            HardKey(
                label = m.label,
                onClick = { onSelect(m) },
                height = 32.dp,
                shadow = 0.dp,
                active = on,
                fontSize = 12.sp,
                spacing = 1.7.sp,
                stretch = false,
                horizontalPadding = 10.dp,
                ledInside = { Led(on = on, color = Mk2Colors.LedAmber) },
            )
        }
    }
}
