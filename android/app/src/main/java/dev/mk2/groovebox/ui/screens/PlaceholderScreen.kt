package dev.mk2.groovebox.ui.screens

import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.tooling.preview.Preview
import dev.mk2.groovebox.ui.state.FakeBackend
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.state.PageState

/**
 * Pantalla "en construcción" para un modo sin página del núcleo (nativo antiguo): una [PageScreen] sin campos.
 * Con nativo nuevo, Mk2App usa directamente la página que informa el núcleo.
 */
@Composable
fun PlaceholderScreen(ui: Mk2Ui, title: String, modifier: Modifier = Modifier) {
    PageScreen(ui, PageState(mode = title.lowercase(), title = title), modifier)
}

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun PlaceholderPreview() {
    val ui = androidx.compose.runtime.remember { Mk2Ui(FakeBackend) }
    PreviewChassis { PlaceholderScreen(ui, "SAMPLE", Modifier.fillMaxSize()) }
}
