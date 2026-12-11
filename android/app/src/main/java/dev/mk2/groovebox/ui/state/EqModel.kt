package dev.mk2.groovebox.ui.state

import androidx.compose.runtime.Immutable
import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.log10
import kotlin.math.max
import kotlin.math.pow
import kotlin.math.sin
import kotlin.math.sqrt

/*
 * EQ paramétrico de 4 bandas de un canal de pad (espejo de PadEq / ParamEq de core/include/mk2/engine/fx.hpp).
 * Tipos (índice = EqType del núcleo): 0 LOW CUT, 1 LOW SHELF, 2 BELL, 3 HIGH SHELF, 4 HIGH CUT, 5 NOTCH. Los CUT son de 12 dB/oct;
 * CUT y NOTCH no usan la ganancia. Las fórmulas de la curva son las MISMAS (RBJ Audio EQ Cookbook) que las del núcleo.
 */

const val EQ_BANDS = 4
const val EQ_MIN_HZ = 20f
const val EQ_MAX_HZ = 20000f
const val EQ_MAX_DB = 18f
const val EQ_MIN_Q = 0.3f
const val EQ_MAX_Q = 10f

/** Nombres de los 6 tipos (selector de la tablet). */
val EQ_TYPE_NAMES = listOf("LOW CUT", "LOW SHELF", "BELL", "HIGH SHELF", "HIGH CUT", "NOTCH")

/** Nombres cortos (cajas estrechas). */
val EQ_TYPE_SHORT = listOf("LCUT", "LSHF", "BELL", "HSHF", "HCUT", "NOTCH")

/** Parámetros `param` de `mixSetEq` (band 0..3). */
const val EQ_P_TYPE = 0
const val EQ_P_FREQ = 1
const val EQ_P_GAIN = 2
const val EQ_P_Q = 3
const val EQ_P_ON = 4

/** Con `band` = -1: [EQ_P_ON] = EQ del canal ON / bypass, y [EQ_P_RESET] = valores por defecto. */
const val EQ_P_RESET = 5

@Immutable
data class EqBandInfo(
    val on: Boolean = true,
    val type: Int = 2,
    val freq: Float = 1000f,
    val gain: Float = 0f,
    val q: Float = 1f,
) {
    /** true si el tipo usa ganancia (LOW SHELF, BELL, HIGH SHELF). */
    val hasGain: Boolean get() = type == 1 || type == 2 || type == 3

    /** true si la banda modifica la señal (ON y, si tiene ganancia, distinta de 0 dB). */
    val needed: Boolean get() = on && (!hasGain || abs(gain) > 0.005f)
}

/** Banda [i] por defecto: B1 LOW SHELF 100 Hz, B2 BELL 400 Hz, B3 BELL 2,5 kHz, B4 HIGH SHELF 8 kHz; 0 dB y ON. */
fun defaultEqBand(i: Int): EqBandInfo = when (i) {
    0 -> EqBandInfo(type = 1, freq = 100f, q = 0.7071f)
    1 -> EqBandInfo(type = 2, freq = 400f, q = 1f)
    2 -> EqBandInfo(type = 2, freq = 2500f, q = 1f)
    else -> EqBandInfo(type = 3, freq = 8000f, q = 0.7071f)
}

@Immutable
data class ChannelEq(
    val on: Boolean = true,
    val bands: List<EqBandInfo> = List(EQ_BANDS) { defaultEqBand(it) },
) {
    /** true si el núcleo no procesa nada (bypass, o todo plano y sin CUT / NOTCH). */
    val flat: Boolean get() = !on || bands.none { it.needed }

    fun band(i: Int): EqBandInfo = bands.getOrElse(i) { defaultEqBand(i) }

    fun with(i: Int, b: EqBandInfo): ChannelEq = copy(bands = bands.mapIndexed { k, x -> if (k == i) b else x })
}

object EqMath {
    /** Coeficientes normalizados [b0, b1, b2, a1, a2] (a0 = 1) de la banda a [sr] Hz (RBJ). */
    fun coefs(bd: EqBandInfo, sr: Double): DoubleArray {
        val f0 = bd.freq.toDouble().coerceIn(EQ_MIN_HZ.toDouble(), 0.45 * sr)
        val q = bd.q.toDouble().coerceIn(EQ_MIN_Q.toDouble(), EQ_MAX_Q.toDouble())
        val w0 = 2.0 * PI * f0 / sr
        val cs = cos(w0)
        val sn = sin(w0)
        val alpha = sn / (2.0 * q)
        val a = 10.0.pow(bd.gain.toDouble().coerceIn(-EQ_MAX_DB.toDouble(), EQ_MAX_DB.toDouble()) / 40.0)
        val b0: Double; val b1: Double; val b2: Double; val a0: Double; val a1: Double; val a2: Double
        when (bd.type) {
            0 -> { b0 = (1.0 + cs) * 0.5; b1 = -(1.0 + cs); b2 = b0; a0 = 1.0 + alpha; a1 = -2.0 * cs; a2 = 1.0 - alpha }
            4 -> { b0 = (1.0 - cs) * 0.5; b1 = 1.0 - cs; b2 = b0; a0 = 1.0 + alpha; a1 = -2.0 * cs; a2 = 1.0 - alpha }
            5 -> { b0 = 1.0; b1 = -2.0 * cs; b2 = 1.0; a0 = 1.0 + alpha; a1 = -2.0 * cs; a2 = 1.0 - alpha }
            1 -> {
                val tsa = 2.0 * sqrt(a) * alpha
                b0 = a * ((a + 1.0) - (a - 1.0) * cs + tsa)
                b1 = 2.0 * a * ((a - 1.0) - (a + 1.0) * cs)
                b2 = a * ((a + 1.0) - (a - 1.0) * cs - tsa)
                a0 = (a + 1.0) + (a - 1.0) * cs + tsa
                a1 = -2.0 * ((a - 1.0) + (a + 1.0) * cs)
                a2 = (a + 1.0) + (a - 1.0) * cs - tsa
            }
            3 -> {
                val tsa = 2.0 * sqrt(a) * alpha
                b0 = a * ((a + 1.0) + (a - 1.0) * cs + tsa)
                b1 = -2.0 * a * ((a - 1.0) + (a + 1.0) * cs)
                b2 = a * ((a + 1.0) + (a - 1.0) * cs - tsa)
                a0 = (a + 1.0) - (a - 1.0) * cs + tsa
                a1 = 2.0 * ((a - 1.0) - (a + 1.0) * cs)
                a2 = (a + 1.0) - (a - 1.0) * cs - tsa
            }
            else -> {  // BELL
                b0 = 1.0 + alpha * a; b1 = -2.0 * cs; b2 = 1.0 - alpha * a
                a0 = 1.0 + alpha / a; a1 = -2.0 * cs; a2 = 1.0 - alpha / a
            }
        }
        val inv = 1.0 / a0
        return doubleArrayOf(b0 * inv, b1 * inv, b2 * inv, a1 * inv, a2 * inv)
    }

    /** Respuesta en dB de una banda (0 si no es necesaria) a [hz]. */
    fun bandDb(bd: EqBandInfo, hz: Double, sr: Double = 48000.0): Double {
        if (!bd.needed) return 0.0
        val c = coefs(bd, sr)
        return bandDb(c, hz, sr)
    }

    private fun bandDb(c: DoubleArray, hz: Double, sr: Double): Double {
        val w = 2.0 * PI * hz / sr
        val c1 = cos(w); val s1 = sin(w); val c2 = cos(2.0 * w); val s2 = sin(2.0 * w)
        val nr = c[0] + c[1] * c1 + c[2] * c2
        val ni = -(c[1] * s1 + c[2] * s2)
        val dr = 1.0 + c[3] * c1 + c[4] * c2
        val di = -(c[3] * s1 + c[4] * s2)
        return 10.0 * log10(max(nr * nr + ni * ni, 1e-30) / max(dr * dr + di * di, 1e-30))
    }

    /** Respuesta compuesta (suma en dB de las bandas necesarias; 0 en bypass) a [hz]. */
    fun responseDb(eq: ChannelEq, hz: Double, sr: Double = 48000.0): Double {
        if (!eq.on) return 0.0
        var db = 0.0
        for (b in eq.bands) db += bandDb(b, hz, sr)
        return db
    }

    /** Curva de [n] puntos con la frecuencia en escala log 20 Hz..20 kHz (cada banda calcula sus coeficientes una sola vez). */
    fun curve(eq: ChannelEq, n: Int, sr: Double = 48000.0): FloatArray {
        val out = FloatArray(n)
        if (!eq.on || n <= 0) return out
        val lr = ln(EQ_MAX_HZ / EQ_MIN_HZ)
        for (b in eq.bands) {
            if (!b.needed) continue
            val c = coefs(b, sr)
            for (i in 0 until n) {
                val hz = EQ_MIN_HZ * kotlin.math.exp(lr * i / max(n - 1, 1))
                out[i] += bandDb(c, hz.toDouble(), sr).toFloat()
            }
        }
        return out
    }

    private fun ln(x: Float): Float = kotlin.math.ln(x)

    // Mapas de los ejes (0..1) <-> valor: frecuencia y Q logarítmicos, ganancia lineal.
    fun freqToFrac(hz: Float): Float = (kotlin.math.ln(hz.coerceIn(EQ_MIN_HZ, EQ_MAX_HZ) / EQ_MIN_HZ) / kotlin.math.ln(EQ_MAX_HZ / EQ_MIN_HZ)).coerceIn(0f, 1f)
    fun fracToFreq(f: Float): Float = EQ_MIN_HZ * (EQ_MAX_HZ / EQ_MIN_HZ).pow(f.coerceIn(0f, 1f))
    fun qToFrac(q: Float): Float = (kotlin.math.ln(q.coerceIn(EQ_MIN_Q, EQ_MAX_Q) / EQ_MIN_Q) / kotlin.math.ln(EQ_MAX_Q / EQ_MIN_Q)).coerceIn(0f, 1f)
    fun fracToQ(f: Float): Float = EQ_MIN_Q * (EQ_MAX_Q / EQ_MIN_Q).pow(f.coerceIn(0f, 1f))
    fun gainToFrac(db: Float): Float = ((db + EQ_MAX_DB) / (2f * EQ_MAX_DB)).coerceIn(0f, 1f)
    fun fracToGain(f: Float): Float = f.coerceIn(0f, 1f) * 2f * EQ_MAX_DB - EQ_MAX_DB

    fun freqText(hz: Float): String =
        if (hz >= 1000f) String.format(java.util.Locale.US, "%.2f kHz", hz / 1000f) else String.format(java.util.Locale.US, "%.0f Hz", hz)

    fun gainText(db: Float): String = (if (db > 0f) "+" else "") + String.format(java.util.Locale.US, "%.1f dB", db)
}
