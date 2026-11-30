package dev.mk2.groovebox.ui.theme

import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.graphics.Color

/** Paleta del LCD: fondo retroiluminado (degradado), brillo interior, tinta y tinta invertida ("lit"). */
data class LcdPalette(
    val bgTop: Color,
    val bgBottom: Color,
    val glow: Color,
    val ink: Color,
    val lit: Color,
)

enum class LcdTheme(val label: String, val palette: LcdPalette) {
    VERDE("VERDE", LcdPalette(Color(0xFFB5C3A2), Color(0xFFA3B38F), Color(0xFF6E7D5C), Color(0xFF1D2618), Color(0xFFAEBD9A))),
    AMBAR("ÁMBAR", LcdPalette(Color(0xFFE9B860), Color(0xFFD9A044), Color(0xFF9C6A1E), Color(0xFF2A1A06), Color(0xFFE4B25A))),
    AZUL("AZUL", LcdPalette(Color(0xFFADD0DC), Color(0xFF8EB6C8), Color(0xFF4F7C93), Color(0xFF0B2533), Color(0xFFA9CCDA))),
}

val LocalLcdPalette = staticCompositionLocalOf { LcdTheme.VERDE.palette }
