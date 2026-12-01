package dev.mk2.groovebox.ui.components

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.layout.positionInWindow
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.state.UiMenu
import dev.mk2.groovebox.ui.theme.LocalLcdPalette

/** Alto de la fila CERRAR (>= 44 dp táctiles). */
private val CloseHeight = 48.dp

/** Fila "CERRAR ✕" en estilo LCD: vídeo inverso mientras se pulsa. */
@Composable
fun MenuCloseRow(onClose: () -> Unit, modifier: Modifier = Modifier) {
    val p = LocalLcdPalette.current
    var pressed by remember { mutableStateOf(false) }
    Box(
        modifier
            .fillMaxWidth()
            .height(CloseHeight)
            .border(2.dp, p.ink)
            .then(if (pressed) Modifier.background(p.ink) else Modifier)
            .pointerInput(Unit) {
                detectTapGestures(
                    onPress = { pressed = true; try { tryAwaitRelease() } finally { pressed = false } },
                    onTap = { onClose() },
                )
            },
        contentAlignment = Alignment.Center,
    ) { LcdText("CERRAR ✕", inverse = pressed, size = 28.sp) }
}

/**
 * Capa única de menús superpuestos (16 LEVELS y paleta; el mapa de modos lo pinta [ModeMapOverlay] con su propio
 * scrim). Va en la raíz de Mk2App, encima de todo:
 *  - scrim a pantalla completa: tocar fuera del recuadro cierra y no llega a lo de debajo;
 *  - Atrás cierra ([BackHandler]);
 *  - el recuadro se coloca sobre el LCD principal y DEJA LIBRE la franja inferior de etiquetas F (40 dp), que
 *    queda visible bajo el scrim; si el contenido no cabe se desplaza (scroll) y "CERRAR ✕" queda fijo abajo.
 */
@Composable
fun MenuLayer(ui: Mk2Ui) {
    val menu = ui.menu
    val dialog = menu == UiMenu.SAVE || menu == UiMenu.LOAD || menu == UiMenu.NEW || menu == UiMenu.SAMPLE_APPLY || menu == UiMenu.SAMPLE_CROP
    if (menu != UiMenu.LEVELS16 && menu != UiMenu.PALETTE && !dialog) return
    BackHandler { ui.closeMenus() }
    val density = LocalDensity.current
    var origin by remember { mutableStateOf(Offset.Zero) }
    val palette = ui.lcdTheme.palette
    Box(
        Modifier
            .fillMaxSize()
            .onGloballyPositioned { origin = it.positionInWindow() }
            .background(Color(0x80000000))
            .pointerInput(Unit) { detectTapGestures { ui.closeMenus() } },
    ) {
        val lcd = ui.lcdBounds
        val panel = if (dialog) {
            // Diálogo (GUARDAR / CARGAR): centrado en horizontal sobre el LCD y en su parte alta, para que el
            // teclado del sistema no lo tape.
            if (lcd != null) {
                with(density) {
                    val w = (lcd.width.toDp() - 40.dp).coerceIn(280.dp, 560.dp)
                    Modifier
                        .offset((lcd.left - origin.x).toDp() + (lcd.width.toDp() - w) / 2, (lcd.top - origin.y).toDp() + 70.dp)
                        .width(w)
                }
            } else Modifier.align(Alignment.TopCenter).padding(top = 120.dp).width(520.dp)
        } else if (lcd != null) {
            // Interior del LCD (marco de 14 dp + 6 dp de margen) menos la franja de etiquetas F (40 dp).
            with(density) {
                Modifier
                    .offset((lcd.left - origin.x).toDp() + 20.dp, (lcd.top - origin.y).toDp() + 20.dp)
                    .size(
                        (lcd.width.toDp() - 40.dp).coerceAtLeast(200.dp),
                        (lcd.height.toDp() - 40.dp - 40.dp - 6.dp).coerceAtLeast(160.dp),
                    )
            }
        } else Modifier.align(Alignment.Center).width(680.dp).heightIn(max = 340.dp)
        CompositionLocalProvider(LocalLcdPalette provides palette) {
            Column(
                panel
                    .background(palette.bgTop)
                    .border(2.dp, palette.ink)
                    .pointerInput(Unit) { detectTapGestures { } }
                    .padding(6.dp),
            ) {
                if (dialog) {
                    when (menu) {
                        UiMenu.SAVE -> SaveDialog(ui)
                        UiMenu.NEW -> NewDialog(ui)
                        UiMenu.SAMPLE_APPLY -> SampleApplyDialog(ui)
                        UiMenu.SAMPLE_CROP -> SampleCropDialog(ui)
                        else -> LoadDialog(ui)
                    }
                } else {
                    Column(Modifier.weight(1f, fill = false).fillMaxWidth().verticalScroll(rememberScrollState())) {
                        if (menu == UiMenu.LEVELS16) Levels16Menu(ui) else PaletteMenu(ui)
                    }
                    MenuCloseRow({ ui.closeMenus() }, Modifier.padding(top = 6.dp))
                }
            }
        }
    }
}
