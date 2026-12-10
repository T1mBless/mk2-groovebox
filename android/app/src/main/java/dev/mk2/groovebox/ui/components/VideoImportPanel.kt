package dev.mk2.groovebox.ui.components

import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.PickVisualMediaRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.theme.Mk2Colors
import dev.mk2.groovebox.ui.theme.chassisStyle

/**
 * Importar video: dos teclas (GALERÍA = selector de fotos del sistema solo con videos; ARCHIVOS = selector de
 * documentos, para Drive u otras carpetas) y una línea de estado debajo. El audio va al pad seleccionado y abre SAMPLE.
 * Mientras extrae, las teclas se desactivan y la línea dice "EXTRAYENDO AUDIO...".
 */
@Composable
fun VideoImportPanel(ui: Mk2Ui, modifier: Modifier = Modifier) {
    val status = ui.videoStatus
    val gallery = rememberLauncherForActivityResult(ActivityResultContracts.PickVisualMedia()) { uri ->
        if (uri != null) ui.importVideo(uri)
    }
    val files = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null) ui.importVideo(uri)
    }
    Column(modifier.fillMaxWidth(), verticalArrangement = Arrangement.spacedBy(4.dp)) {
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            HardKey(
                label = if (status.busy) "EXTRAYENDO…" else "VIDEO · GALERÍA",
                onClick = {
                    if (!status.busy) gallery.launch(PickVisualMediaRequest(ActivityResultContracts.PickVisualMedia.VideoOnly))
                },
                modifier = Modifier.weight(1f), height = 36.dp, shadow = 2.dp, enabled = !status.busy,
                active = status.busy, fontSize = 12.sp, spacing = 1.2.sp,
            )
            HardKey(
                label = "VIDEO · ARCHIVOS",
                onClick = { if (!status.busy) files.launch(arrayOf("video/*")) },
                modifier = Modifier.weight(1f), height = 36.dp, shadow = 2.dp, enabled = !status.busy,
                fontSize = 12.sp, spacing = 1.2.sp,
            )
        }
        if (status.message.isNotEmpty()) {
            Text(
                status.message,
                color = if (status.error) Mk2Colors.LedAmber else if (status.busy) Mk2Colors.Text else Mk2Colors.TextDim,
                maxLines = 2, overflow = TextOverflow.Ellipsis,
                style = chassisStyle(11.sp, spacing = 0.8.sp),
            )
        }
    }
}
