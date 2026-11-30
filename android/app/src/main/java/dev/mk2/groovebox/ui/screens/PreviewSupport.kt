package dev.mk2.groovebox.ui.screens

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import dev.mk2.groovebox.ui.theme.chassis

/** Marco de 1280x800 con el chasis para las previews. */
@Composable
internal fun PreviewChassis(content: @Composable () -> Unit) {
    Box(Modifier.fillMaxSize().chassis()) { content() }
}
