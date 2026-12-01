package dev.mk2.groovebox.ui.components

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.text.TextRange
import androidx.compose.ui.text.input.TextFieldValue
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.state.SaveStatus
import dev.mk2.groovebox.ui.state.UiMenu
import kotlinx.coroutines.delay

/**
 * Diálogo GUARDAR (dentro de [MenuLayer]): campo de nombre (prerrellenado con el del proyecto y seleccionado),
 * GUARDAR y CANCELAR. El guardado va en un hilo de fondo ([Mk2Ui.saveProject]); el resultado se muestra aquí y,
 * si fue bien, el diálogo se cierra solo.
 */
@Composable
fun SaveDialog(ui: Mk2Ui) {
    val status = ui.saveStatus
    var tf by remember {
        val n = ui.project.name
        mutableStateOf(TextFieldValue(n, TextRange(0, n.length)))
    }
    val existing by produceState(emptyList<String>()) { value = ui.projectNames() }
    val focus = remember { FocusRequester() }
    LaunchedEffect(Unit) { runCatching { focus.requestFocus() } }
    LaunchedEffect(status) {
        if (status is SaveStatus.Done) {
            delay(900)
            if (ui.menu == UiMenu.SAVE) ui.closeMenus()
        }
    }
    val busy = status is SaveStatus.Saving || status is SaveStatus.Done
    val name = tf.text.trim()
    val save = { if (!busy) ui.saveProject(name) }
    Column(Modifier.padding(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
        LcdText("- GUARDAR PROYECTO -", size = 28.sp)
        LcdTextField(
            tf, { tf = it }, Modifier.fillMaxWidth(), placeholder = "NOMBRE (VACÍO = AUTOMÁTICO)",
            focusRequester = focus, onAction = save, enabled = !busy,
        )
        Row(Modifier.fillMaxWidth().height(32.dp)) {
            when {
                status is SaveStatus.Saving -> LcdText("GUARDANDO…", size = 24.sp)
                status is SaveStatus.Done -> LcdText("GUARDADO: ${status.name}", inverse = true, size = 24.sp)
                status is SaveStatus.Failed -> LcdText("ERROR: ${status.reason}", inverse = true, size = 24.sp)
                name.isNotEmpty() && existing.any { it.equals(name, ignoreCase = true) } ->
                    LcdText("YA EXISTE: SE SOBRESCRIBE", size = 24.sp)
            }
        }
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            LcdButton("GUARDAR", save, Modifier.weight(1f), enabled = !busy)
            LcdButton("CANCELAR", { ui.closeMenus() }, Modifier.weight(1f), enabled = status !is SaveStatus.Saving)
        }
    }
}

/** Confirmación de NUEVO proyecto (solo con cambios sin guardar): "¿DESCARTAR CAMBIOS?" y NUEVO / CANCELAR. */
@Composable
fun NewDialog(ui: Mk2Ui) {
    Column(Modifier.padding(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
        LcdText("¿PROYECTO NUEVO?", size = 32.sp)
        Row(Modifier.fillMaxWidth().height(32.dp)) {
            LcdText("Se perderán los cambios no guardados", inverse = true, size = 24.sp)
        }
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            LcdButton("NUEVO", { ui.confirmNewProject() }, Modifier.weight(1f))
            LcdButton("CANCELAR", { ui.closeMenus() }, Modifier.weight(1f))
        }
    }
}

/** Confirmación de carga de proyecto: "¿CARGAR X?" y, con cambios sin guardar, el aviso de que se perderán. */
@Composable
fun LoadDialog(ui: Mk2Ui) {
    val pending = ui.pendingLoad
    if (pending == null) {
        LcdText("-")
        return
    }
    Column(Modifier.padding(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
        LcdText("¿CARGAR ${pending.name}?", size = 32.sp)
        Row(Modifier.fillMaxWidth().height(32.dp)) {
            if (ui.project.dirty) LcdText("Se perderán los cambios no guardados", inverse = true, size = 24.sp)
        }
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            LcdButton("CARGAR", { ui.confirmLoad() }, Modifier.weight(1f))
            LcdButton("CANCELAR", { ui.cancelLoad() }, Modifier.weight(1f))
        }
    }
}
