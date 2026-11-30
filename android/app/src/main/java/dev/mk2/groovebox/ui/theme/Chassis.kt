package dev.mk2.groovebox.ui.theme

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.padding
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.unit.dp

/** Fondo del chasis (degradado vertical) con los márgenes del diseño: 14 arriba, 26 lados, 22 abajo. */
fun Modifier.chassis(): Modifier = this
    .background(Brush.verticalGradient(listOf(Mk2Colors.ChassisTop, Mk2Colors.ChassisBottom)))
    .padding(start = 26.dp, end = 26.dp, top = 14.dp, bottom = 22.dp)
