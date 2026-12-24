package dev.mk2.groovebox.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.layout.RowScope
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.tooling.preview.Preview
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.repeatOnLifecycle
import dev.mk2.groovebox.library.ShareInbox
import dev.mk2.groovebox.ui.components.AboutDialog
import dev.mk2.groovebox.ui.components.HardKey
import dev.mk2.groovebox.ui.components.ScreenSaverLayer
import dev.mk2.groovebox.ui.components.Led
import dev.mk2.groovebox.ui.components.Mode
import dev.mk2.groovebox.ui.components.ModeMapOverlay
import dev.mk2.groovebox.ui.components.modeLabel
import dev.mk2.groovebox.ui.components.ModeBar
import dev.mk2.groovebox.ui.components.MenuLayer
import dev.mk2.groovebox.ui.screens.BeatFxScreen
import dev.mk2.groovebox.ui.screens.BrowseScreen
import dev.mk2.groovebox.ui.screens.FxScreen
import dev.mk2.groovebox.ui.screens.MixerScreen
import dev.mk2.groovebox.ui.screens.NextSeqScreen
import dev.mk2.groovebox.ui.screens.SequenceScreen
import dev.mk2.groovebox.ui.screens.SongScreen
import dev.mk2.groovebox.ui.screens.PadsScreen
import dev.mk2.groovebox.ui.screens.PadMuteScreen
import dev.mk2.groovebox.ui.screens.PageScreen
import dev.mk2.groovebox.ui.screens.RecInScreen
import dev.mk2.groovebox.ui.screens.SampleEditScreen
import dev.mk2.groovebox.ui.screens.previewUi
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.state.PageState
import dev.mk2.groovebox.ui.state.ScreenSaver
import dev.mk2.groovebox.ui.state.UiMenu
import dev.mk2.groovebox.ui.theme.Mk2Colors
import dev.mk2.groovebox.ui.theme.chassis
import dev.mk2.groovebox.ui.theme.chassisStyle
import java.util.Locale

/**
 * Raíz de la UI: chasis, cabecera (marca, modos, MODOS, audio, MK2, DIAG) y la pantalla activa.
 * La pantalla la decide `page.mode` del núcleo (el MK2 manda); con un nativo antiguo sin página, el modo local.
 */
@Composable
fun Mk2App(ui: Mk2Ui) {
    var diag by rememberSaveable { mutableStateOf(false) }
    var localMode by rememberSaveable { mutableStateOf("main") }
    val mapOpen = ui.menu == UiMenu.MODES

    // Lectura de estado (~33 ms) solo mientras la actividad está visible (STARTED).
    val lifecycle = LocalLifecycleOwner.current.lifecycle
    LaunchedEffect(ui, lifecycle) {
        lifecycle.repeatOnLifecycle(Lifecycle.State.STARTED) {
            try {
                ui.poll()
            } finally {
                ui.cmd { flushAutosave() } // la app deja de estar visible: guarda la sesión si hay cambios
            }
        }
    }
    DisposableEffect(ui) { onDispose { ui.close() } }

    // Lo recibido por el menu Compartir; si hay otra importacion en curso espera a que acabe.
    LaunchedEffect(ui, ShareInbox.pending, ui.videoStatus.busy) {
        val media = ShareInbox.pending
        if (media != null && !ui.videoStatus.busy) {
            ShareInbox.pending = null
            ui.importShared(media)
        }
    }
    LaunchedEffect(ui, ShareInbox.rejected) {
        val reason = ShareInbox.rejected
        if (reason.isNotEmpty()) {
            ShareInbox.rejected = ""
            ui.rejectShared(reason)
        }
    }

    // Reposo (M7.1): cada segundo mira si hubo entrada en el MK2 (inputSeq cambia) y si ya pasaron 5 min sin actividad.
    LaunchedEffect(ui) {
        var seq = ui.core.inputSeq
        while (true) {
            kotlinx.coroutines.delay(1000)
            val s = ui.core.inputSeq
            if (s != seq) {
                seq = s
                ScreenSaver.markActivity()
            }
            ScreenSaver.checkIdle()
        }
    }

    val page = ui.core.page
    val modeId = page?.mode ?: localMode
    val pick: (String) -> Unit = { id ->
        localMode = id
        diag = false
        ui.closeMenus()
        ui.cmd { setMode(id) }
    }

    MaterialTheme(colorScheme = darkColorScheme(primary = Color(0xFF4FC3F7))) {
        Box(Modifier.fillMaxSize()) {
        Column(Modifier.fillMaxSize().chassis(), verticalArrangement = Arrangement.spacedBy(14.dp)) {
            Header(
                ui, modeId, diag, mapOpen, onMode = { pick(it.id) },
                onMap = { if (mapOpen) ui.closeMenus() else ui.openMenu(UiMenu.MODES) },
                onDiag = { diag = !diag; ui.closeMenus() },
            )
            Box(Modifier.fillMaxWidth().weight(1f)) {
                val full = Modifier.fillMaxSize()
                if (diag) {
                    Surface(full, color = Color(0xFF0F1115)) { DiagScreen(onAbout = { ui.openAbout() }) }
                } else {
                    when (modeId) {
                        "main" -> PadsScreen(ui, full)
                        "padmute" -> PadMuteScreen(ui, full)
                        "browse" -> BrowseScreen(ui, full)
                        "sample" -> SampleEditScreen(ui, full)
                        "recin" -> RecInScreen(ui, full)
                        "seq" -> SequenceScreen(ui, full)
                        "nextseq" -> NextSeqScreen(ui, full)
                        "song" -> SongScreen(ui, full)
                        "mixer" -> MixerScreen(ui, full)
                        "fx" -> FxScreen(ui, full)
                        "beatfx" -> BeatFxScreen(ui, full)
                        // "step" usa PageScreen: añade la fila de 16 pasos (StepRow) bajo el LCD.
                        else -> PageScreen(ui, page ?: PageState(modeId, modeLabel(modeId)), full)
                    }
                }
            }
        }
        // Capas superpuestas en la raíz (cubren toda la pantalla, no solo el LCD).
        if (!diag && (mapOpen || page?.modeMenu == true)) {
            ModeMapOverlay(
                ui.lcdTheme.palette, modeId, onPick = pick,
                onClose = if (mapOpen) ({ ui.closeMenus() }) else null, // modeMenu del MK2: se cierra al soltar MODE
            )
        }
        if (!diag) MenuLayer(ui)
        AboutDialog(ui)
        ShareBanner(ui, Modifier.align(Alignment.TopCenter).padding(top = 56.dp))
        ScreenSaverLayer()  // siempre encima de todo
        }
    }
}

/** Progreso y resultado de lo recibido por Compartir; se quita al tocarlo o unos segundos despues de acabar. */
@Composable
private fun ShareBanner(ui: Mk2Ui, modifier: Modifier = Modifier) {
    val status = ui.videoStatus
    if (!ui.shareBanner || status.message.isEmpty()) return
    LaunchedEffect(status) {
        if (!status.busy) {
            kotlinx.coroutines.delay(5000)
            ui.dismissShareBanner()
        }
    }
    Text(
        status.message,
        modifier
            .background(Color(0xF0101215))
            .clickable { ui.dismissShareBanner() }
            .padding(horizontal = 16.dp, vertical = 10.dp),
        color = if (status.error) Mk2Colors.LedAmber else Mk2Colors.TextBright,
        maxLines = 2, overflow = TextOverflow.Ellipsis,
        style = chassisStyle(13.sp, spacing = 1.2.sp),
    )
}

@Composable
private fun Header(
    ui: Mk2Ui,
    modeId: String,
    diag: Boolean,
    mapOpen: Boolean,
    onMode: (Mode) -> Unit,
    onMap: () -> Unit,
    onDiag: () -> Unit,
) {
    val barMode = if (diag) null else Mode.entries.firstOrNull { it.id == modeId }
    Row(
        Modifier
            .fillMaxWidth()
            .height(48.dp)
            .drawBehind {
                drawLine(
                    Mk2Colors.Divider, Offset(0f, size.height - 0.5.dp.toPx()), Offset(size.width, size.height - 0.5.dp.toPx()),
                    strokeWidth = 1.dp.toPx(),
                )
            }
            .padding(bottom = 2.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(10.dp),
    ) {
        Column(Modifier.widthIn(max = 200.dp), verticalArrangement = Arrangement.Center) {
            Text(
                "MK2 GROOVEBOX", color = Mk2Colors.TextBright,
                style = chassisStyle(15.sp, spacing = 3.sp),
            )
            ProjectTag(ui)
        }
        ModeBar(barMode, onMode, Modifier.padding(start = 6.dp))
        HardKey(
            "MODOS", onMap, height = 28.dp, shadow = 0.dp, active = mapOpen || (!diag && barMode == null),
            fontSize = 10.sp, spacing = 1.2.sp, stretch = false, horizontalPadding = 8.dp,
        )
        Spacer(Modifier.weight(1f))
        AudioStatus(ui)
        HardKey(
            "DIAG", onDiag, height = 28.dp, shadow = 0.dp, active = diag, fontSize = 11.sp, spacing = 1.5.sp,
            stretch = false, horizontalPadding = 10.dp,
        )
    }
}

/** Nombre del proyecto con "*" si tiene cambios sin guardar; lee solo `ui.project`. */
@Composable
private fun ProjectTag(ui: Mk2Ui) {
    val p = ui.project
    if (p.name.isEmpty() && !p.dirty) return
    Text(
        (p.name.ifEmpty { "SIN TÍTULO" }) + if (p.dirty) "*" else "",
        color = Mk2Colors.TextDim, maxLines = 1, overflow = TextOverflow.Ellipsis,
        style = chassisStyle(10.sp, spacing = 1.5.sp),
    )
}

/** Texto de audio, indicador del strip y LED del MK2; lee solo `ui.audio` y `ui.core.stripMode`. */
@Composable
private fun RowScope.AudioStatus(ui: Mk2Ui) {
    val a = ui.audio
    // M8: con el guard de voces activo (voiceCap < 32) se muestra el pico y el límite: "CPU 62% (16v)".
    val ci = a.cpuInfo
    val cpuText = if (ci.guardActive) {
        String.format(Locale.US, "CPU %d%% (%dv)", Math.round(maxOf(ci.peak, ci.load) * 100f), ci.voiceCap)
    } else {
        String.format(Locale.US, "CPU %d%%", a.cpu)
    }
    val text = String.format(Locale.US, "%d kHz · %d ms · %s", a.sampleRate / 1000, Math.round(a.latencyMs), cpuText)
    val strip = when (ui.core.stripMode) {
        "tune" -> "TUNE"; "vol" -> "VOL"; "focus" -> "FOCO"; "filter" -> "FILTER"; "pitch" -> "PITCH"; "throw" -> "THROW"
        "fx" -> ui.core.stripTarget.let { if (it.isEmpty()) "FX" else "FX · $it" }
        // AUTO: lo que controla en la página actual
        "auto" -> "AUTO · " + when (ui.core.page?.mode) { "mixer" -> "VOL"; "fx" -> "MIX"; "beatfx" -> "CTL"; "sample" -> "CURSOR"; else -> "TUNE" }
        else -> ""
    }
    Column(horizontalAlignment = Alignment.End) {
        Text(text, color = Mk2Colors.TextDim, style = chassisStyle(11.sp, spacing = 2.sp))
        val mach = ui.core.machine?.takeIf { it.showInHeader }?.headerText().orEmpty()
        if (strip.isNotEmpty() || mach.isNotEmpty()) {
            Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                if (mach.isNotEmpty()) Text(mach, color = Mk2Colors.TextDim, style = chassisStyle(10.sp, spacing = 1.5.sp))
                if (strip.isNotEmpty()) Text("STRIP: $strip", color = Mk2Colors.TextDim, style = chassisStyle(10.sp, spacing = 1.5.sp))
            }
        }
    }
    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        Led(on = a.midiConnected, color = Mk2Colors.LedGreen)
        Text("MK2", color = Mk2Colors.TextHeader, style = chassisStyle(11.sp, spacing = 1.8.sp))
    }
}

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun HeaderPreview() {
    val ui = androidx.compose.runtime.remember { previewUi() }
    Box(Modifier.chassis()) { Header(ui, "main", false, false, {}, {}, {}) }
}

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun ModeMapPreview() {
    val ui = androidx.compose.runtime.remember { previewUi() }
    Box(Modifier.chassis()) { ModeMapOverlay(ui.lcdTheme.palette, "program", {}, {}) }
}
