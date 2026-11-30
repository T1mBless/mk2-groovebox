package dev.mk2.groovebox.ui.components

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.TextFieldValue
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.theme.LocalLcdPalette
import dev.mk2.groovebox.ui.theme.Vt323

/** Botón en estilo LCD (borde de tinta, vídeo inverso al pulsar). 48 dp de alto (>= 44 dp táctiles). */
@Composable
fun LcdButton(
    text: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    enabled: Boolean = true,
    inverse: Boolean = false,
    size: androidx.compose.ui.unit.TextUnit = 26.sp,
) {
    val p = LocalLcdPalette.current
    val click by rememberUpdatedState(onClick)
    var pressed by remember { mutableStateOf(false) }
    val on = pressed || inverse
    Box(
        modifier
            .height(48.dp)
            .alpha(if (enabled) 1f else 0.4f)
            .border(2.dp, p.ink)
            .then(if (on) Modifier.background(p.ink) else Modifier)
            .pointerInput(enabled) {
                if (enabled) {
                    detectTapGestures(
                        onPress = { pressed = true; try { tryAwaitRelease() } finally { pressed = false } },
                        onTap = { click() },
                    )
                }
            },
        contentAlignment = Alignment.Center,
    ) { LcdText(text, inverse = on, size = size) }
}

/** Campo de texto en estilo LCD (teclado del sistema). [trailing] va dentro del marco, a la derecha. */
@Composable
fun LcdTextField(
    value: TextFieldValue,
    onValueChange: (TextFieldValue) -> Unit,
    modifier: Modifier = Modifier,
    placeholder: String = "",
    focusRequester: FocusRequester? = null,
    imeAction: ImeAction = ImeAction.Done,
    onAction: () -> Unit = {},
    enabled: Boolean = true,
    trailing: (@Composable () -> Unit)? = null,
) {
    val p = LocalLcdPalette.current
    val style = TextStyle(fontFamily = Vt323, fontSize = 28.sp, lineHeight = 30.sp, color = p.ink)
    BasicTextField(
        value = value,
        onValueChange = onValueChange,
        modifier = modifier
            .height(48.dp)
            .border(2.dp, p.ink)
            .then(if (focusRequester != null) Modifier.focusRequester(focusRequester) else Modifier),
        enabled = enabled,
        singleLine = true,
        textStyle = style,
        cursorBrush = SolidColor(p.ink),
        keyboardOptions = KeyboardOptions(imeAction = imeAction),
        keyboardActions = KeyboardActions(onDone = { onAction() }, onSearch = { onAction() }),
        decorationBox = { inner ->
            Row(Modifier.fillMaxSize().padding(start = 10.dp), verticalAlignment = Alignment.CenterVertically) {
                Box(Modifier.weight(1f), contentAlignment = Alignment.CenterStart) {
                    if (value.text.isEmpty()) Text(placeholder, color = p.ink.copy(alpha = 0.5f), maxLines = 1, softWrap = false, style = style)
                    inner()
                }
                trailing?.invoke()
            }
        },
    )
}

/**
 * Banda en vídeo inverso con la confirmación pendiente del MK2 ("SAVE PROJ_003? JOG=OK", "LOAD? JOG=OK") en la
 * parte baja del LCD. Solo se ve si `message` pide confirmar con el jog; se confirma en el MK2. Lee `ui.core` aquí
 * dentro, así que solo recompone la banda.
 */
@Composable
fun BoxScope.LcdConfirmBand(ui: Mk2Ui) {
    val msg = ui.core.message
    if (!msg.contains("JOG=OK", ignoreCase = true)) return
    val p = LocalLcdPalette.current
    Box(
        Modifier
            .align(Alignment.BottomCenter)
            .fillMaxWidth()
            .padding(start = 8.dp, end = 8.dp, bottom = 6.dp)
            .height(44.dp)
            .background(p.ink),
        contentAlignment = Alignment.Center,
    ) {
        LcdText(msg, inverse = true, size = 30.sp)
    }
}
