package dev.mk2.groovebox.ui.components

import android.content.ActivityNotFoundException
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.widget.Toast
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.lerp
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.theme.LocalLcdPalette

private const val URL_INSTAGRAM = "https://www.instagram.com/timbless98/"
private const val URL_GITHUB = "https://github.com/T1mBless"

/** Abre [url] con un Intent ACTION_VIEW; sin aplicacion que lo gestione avisa con un Toast (no es un dialogo modal). */
private fun openUrl(ctx: Context, url: String) {
    try {
        ctx.startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(url)).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
    } catch (e: ActivityNotFoundException) {
        Toast.makeText(ctx, "No hay ninguna app para abrir el enlace", Toast.LENGTH_SHORT).show()
    } catch (e: Exception) {
        Toast.makeText(ctx, "No se pudo abrir el enlace", Toast.LENGTH_SHORT).show()
    }
}

private fun versionOf(ctx: Context): String = try {
    @Suppress("DEPRECATION")
    ctx.packageManager.getPackageInfo(ctx.packageName, 0).versionName ?: "?"
} catch (e: Exception) {
    "?"
}

/** Boton en estilo LCD: marco, video inverso mientras se pulsa. */
@Composable
private fun AboutButton(text: String, onClick: () -> Unit) {
    val p = LocalLcdPalette.current
    var pressed by remember { mutableStateOf(false) }
    Box(
        Modifier
            .fillMaxWidth()
            .height(52.dp)
            .border(2.dp, p.ink)
            .then(if (pressed) Modifier.background(p.ink) else Modifier)
            .pointerInput(Unit) {
                detectTapGestures(
                    onPress = { pressed = true; try { tryAwaitRelease() } finally { pressed = false } },
                    onTap = { onClick() },
                )
            },
        contentAlignment = Alignment.Center,
    ) { LcdText(text, inverse = pressed, size = 28.sp) }
}

/**
 * Logo TIMBLESS animado (un solo Canvas, sin recomponer): los pixeles aparecen en orden aleatorio (semilla fija) durante
 * ~1,2 s y despues un barrido de brillo lo cruza cada pocos segundos.
 */
@Composable
private fun AnimatedLogo(modifier: Modifier = Modifier) {
    val palette = LocalLcdPalette.current
    val density = LocalDensity.current.density
    val px = 6f * density
    val gap = maxOf(1f, px * 0.14f)
    val tick = remember { mutableLongStateOf(0L) }
    var start by remember { mutableLongStateOf(0L) }
    LaunchedEffect(Unit) {
        while (true) withFrameNanos { ns ->
            if (start == 0L) start = ns
            tick.longValue = ns
        }
    }
    Canvas(modifier) {
        val t = if (start == 0L) 0f else (tick.longValue - start) / 1e9f
        val shown = (t / 1.2f).coerceIn(0f, 1f) * TimblessLogo.lit.size
        val ox = (size.width - TimblessLogo.W * px) / 2f
        val oy = (size.height - TimblessLogo.H * px) / 2f
        val sweepT = t - 1.4f
        val period = 3.5f
        val sx = if (sweepT < 0f) -100f else (sweepT % period) / period * (TimblessLogo.W + 24f) - 12f
        for (i in TimblessLogo.lit.indices) {
            if (TimblessLogo.rank[i] >= shown) continue
            val (lx, ly) = TimblessLogo.lit[i]
            // el barrido es oblicuo (como las letras): la banda depende de x + y/2
            val k = (1f - abs(lx + ly * 0.5f - sx) / 6f).coerceIn(0f, 1f)
            drawRect(
                lerp(palette.bgTop, Color.White, k),
                Offset(ox + lx * px, oy + ly * px), Size(px - gap, px - gap),
            )
        }
    }
}

private fun abs(v: Float) = if (v < 0f) -v else v

/**
 * Ventana ACERCA DE (estilo C): logo animado, autor, enlaces, version y aviso de independencia. Se cierra con CERRAR,
 * tocando fuera o con Atras. Va en la raiz de Mk2App (tambien sobre DIAG).
 */
@Composable
fun AboutDialog(ui: Mk2Ui) {
    if (!ui.aboutOpen) return
    BackHandler { ui.closeAbout() }
    val ctx = LocalContext.current
    val palette = ui.lcdTheme.palette
    val version = remember { versionOf(ctx) }
    Box(
        Modifier
            .fillMaxSize()
            .background(Color(0xB3000000))
            .pointerInput(Unit) { detectTapGestures { ui.closeAbout() } },
        contentAlignment = Alignment.Center,
    ) {
        CompositionLocalProvider(LocalLcdPalette provides palette) {
            Column(
                Modifier
                    .width(580.dp)
                    .background(palette.bgTop)
                    .border(2.dp, palette.ink)
                    .pointerInput(Unit) { detectTapGestures { } }
                    .padding(14.dp),
                verticalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                LcdText("ACERCA DE", size = 26.sp)
                Box(Modifier.fillMaxWidth().background(Color.Black).border(2.dp, palette.ink)) {
                    AnimatedLogo(Modifier.fillMaxWidth().height(110.dp))
                }
                LcdText("por Yimer Sanabria", Modifier.fillMaxWidth(), size = 32.sp, textAlign = TextAlign.Center)
                AboutButton("INSTAGRAM @timbless98") { openUrl(ctx, URL_INSTAGRAM) }
                AboutButton("GITHUB T1mBless") { openUrl(ctx, URL_GITHUB) }
                LcdText("VERSIÓN $version", Modifier.fillMaxWidth(), size = 24.sp, textAlign = TextAlign.Center)
                LcdText("Groovebox para Akai MPC Studio mk2 —", Modifier.fillMaxWidth(), size = 20.sp, textAlign = TextAlign.Center)
                LcdText(
                    "proyecto independiente, no afiliado a Akai Professional", Modifier.fillMaxWidth(), size = 20.sp,
                    textAlign = TextAlign.Center,
                )
                LcdText("Software libre, GPL v3", Modifier.fillMaxWidth(), size = 20.sp, textAlign = TextAlign.Center)
                MenuCloseRow({ ui.closeAbout() })
            }
        }
    }
}
