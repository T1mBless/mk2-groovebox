package dev.mk2.groovebox

import android.content.Context

/** Preferencias de los LEDs del MK2 (SharedPreferences "mk2_ui"). */
object LedPrefs {
    private const val FILE = "mk2_ui"
    private const val KEY_IDLE_DIM = "led_idle_dim"

    /** true = TENUE (por defecto): los botones con función quedan en nivel 1; false = APAGADO (nivel 0). */
    fun idleDim(ctx: Context): Boolean = ctx.getSharedPreferences(FILE, Context.MODE_PRIVATE).getBoolean(KEY_IDLE_DIM, true)

    fun setIdleDim(ctx: Context, dim: Boolean) {
        ctx.getSharedPreferences(FILE, Context.MODE_PRIVATE).edit().putBoolean(KEY_IDLE_DIM, dim).apply()
    }
}
