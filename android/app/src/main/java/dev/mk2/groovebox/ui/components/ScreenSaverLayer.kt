package dev.mk2.groovebox.ui.components

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.drawscope.translate
import androidx.compose.ui.platform.LocalDensity
import dev.mk2.groovebox.ui.state.ScreenSaver
import dev.mk2.groovebox.ui.theme.LcdTheme
import kotlin.math.abs

/** Estado del rebote; vive fuera de la composicion (se actualiza al dibujar, sin recomponer). */
private class Bouncer {
    var x = 40f
    var y = 30f
    var vx = 1f
    var vy = 1f
    var colorIdx = 0
    var flash = 0f
    var lastNs = 0L
}

/**
 * Salvapantallas estilo DVD: capa negra con el logo TIMBLESS rebotando a ~120 dp/s. En cada rebote cambia de color (verde,
 * ambar, azul de las paletas del LCD); si toca una esquina (o casi) hay un destello. Un solo Canvas animado con
 * withFrameNanos: solo se invalida el dibujado, el arbol no se recompone. El que lo cierra y consume los toques es
 * [ScreenSaver] (MainActivity.dispatchTouchEvent); esta capa solo pinta.
 */
@Composable
fun ScreenSaverLayer() {
    if (!ScreenSaver.active) return
    val density = LocalDensity.current.density
    val px = 4f * density  // un pixel del logo = 4 dp
    val gap = maxOf(1f, px * 0.14f)
    val path = remember(px) {
        Path().apply {
            for ((lx, ly) in TimblessLogo.lit)
                addRect(Rect(lx * px, ly * px, lx * px + px - gap, ly * px + px - gap))
        }
    }
    val colors = remember { LcdTheme.entries.map { it.palette.bgTop } }
    val b = remember { Bouncer() }
    val tick = remember { mutableLongStateOf(0L) }
    LaunchedEffect(Unit) {
        while (true) withFrameNanos { ns -> tick.longValue = ns }
    }
    Box(Modifier.fillMaxSize().background(Color.Black)) {
        Canvas(Modifier.fillMaxSize()) {
            val ns = tick.longValue  // lectura en el dibujado: invalida solo esta capa
            val lw = TimblessLogo.W * px
            val lh = TimblessLogo.H * px
            val maxX = (size.width - lw).coerceAtLeast(0f)
            val maxY = (size.height - lh).coerceAtLeast(0f)
            val dt = if (b.lastNs == 0L) 0f else ((ns - b.lastNs) / 1e9f).coerceIn(0f, 0.05f)
            b.lastNs = ns
            val step = 120f * density * dt
            b.x += b.vx * step
            b.y += b.vy * step
            var bx = false
            var by = false
            if (b.x <= 0f) { b.x = 0f; b.vx = abs(b.vx); bx = true }
            if (b.x >= maxX) { b.x = maxX; b.vx = -abs(b.vx); bx = true }
            if (b.y <= 0f) { b.y = 0f; b.vy = abs(b.vy); by = true }
            if (b.y >= maxY) { b.y = maxY; b.vy = -abs(b.vy); by = true }
            if (bx || by) {
                b.colorIdx = (b.colorIdx + 1) % colors.size
                // esquina exacta o casi: el otro eje esta a menos de 12 dp de su borde
                val near = 12f * density
                val corner = (bx && by) ||
                    (bx && (b.y < near || maxY - b.y < near)) || (by && (b.x < near || maxX - b.x < near))
                if (corner) b.flash = 1f
            }
            b.flash = (b.flash - dt * 2.5f).coerceAtLeast(0f)
            val c = colors[b.colorIdx]
            if (b.flash > 0f) drawRect(c.copy(alpha = 0.28f * b.flash))
            translate(b.x, b.y) { drawPath(path, c) }
        }
    }
}
