package dev.mk2.groovebox.ui.theme

import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.Font
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.TextUnit
import androidx.compose.ui.unit.em
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.R

/** IBM Plex Sans Condensed (OFL) para el chasis y VT323 (OFL) para el LCD. Ver assets/licenses. */
val PlexCondensed = FontFamily(
    Font(R.font.plex_condensed_medium, FontWeight.Medium),
    Font(R.font.plex_condensed_semibold, FontWeight.SemiBold),
    Font(R.font.plex_condensed_bold, FontWeight.Bold),
)
val Vt323 = FontFamily(Font(R.font.vt323_regular, FontWeight.Normal))

/** Estilo de etiqueta del chasis: mayúsculas con letter-spacing (el texto se pasa ya en mayúsculas). */
fun chassisStyle(
    size: TextUnit = 13.sp,
    weight: FontWeight = FontWeight.Bold,
    spacing: TextUnit = 0.16.em,
): TextStyle = TextStyle(
    fontFamily = PlexCondensed,
    fontWeight = weight,
    fontSize = size,
    letterSpacing = spacing,
)
