package dev.mk2.groovebox.ui.state

import kotlin.math.pow
import kotlin.math.roundToInt

/**
 * Velocity a partir del pico de presión con calibración adaptativa.
 *
 * Dedo: se guardan los últimos 32 picos; pLo = percentil 5 (mín. 0,03) y pHi = percentil 95 (mín. pLo + 0,08).
 * Con menos de 8 picos se usan los valores por defecto de esta tablet (0,07 y 0,30). Curva x^0,7 hacia 25..127.
 * Si tras 8 toques la presión es casi constante, devuelve null (el llamador cae a POSICIÓN).
 * Lápiz: presión (0..1) x 127 directa.
 */
class VelocityCalibrator {
    private val peaks = ArrayDeque<Float>()

    /** Límites en uso (para el log). */
    var lo = DEF_LO
        private set
    var hi = DEF_HI
        private set

    /** true si la presión es casi constante y no sirve. */
    var flat = false
        private set

    fun velocity(peak: Float, stylus: Boolean): Int? {
        if (stylus) return (peak.coerceIn(0f, 1f) * 127f).roundToInt().coerceIn(1, 127)
        if (peak <= 0f) return null
        peaks.addLast(peak)
        if (peaks.size > 32) peaks.removeFirst()
        if (peaks.size < 8) {
            lo = DEF_LO; hi = DEF_HI; flat = false
        } else {
            val sorted = peaks.sorted()
            fun pct(p: Float) = sorted[((sorted.size - 1) * p).roundToInt()]
            lo = maxOf(pct(0.05f), 0.03f)
            hi = maxOf(pct(0.95f), lo + 0.08f)
            flat = sorted.last() - sorted.first() < 0.01f
        }
        if (flat) return null
        val norm = ((peak - lo) / (hi - lo)).coerceIn(0f, 1f)
        return (25f + 102f * norm.pow(0.7f)).roundToInt().coerceIn(25, 127)
    }

    companion object {
        private const val DEF_LO = 0.07f
        private const val DEF_HI = 0.30f
    }
}
