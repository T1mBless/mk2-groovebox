package dev.mk2.groovebox.library

import java.nio.ByteBuffer

/** Cabecera RIFF/WAVE de 44 bytes (fmt de 16 bytes). Sin dependencias de Android. */
object WavHeader {
    const val SIZE = 44

    /**
     * [bitsPerSample] 16 (PCM entero) o 32 con [isFloat] (IEEE float, formato 3). [dataBytes] = bytes del chunk data.
     */
    fun build(dataBytes: Long, sampleRate: Int, channels: Int, bitsPerSample: Int, isFloat: Boolean): ByteArray {
        require(sampleRate > 0) { "sampleRate" }
        require(channels in 1..0xFFFF) { "channels" }
        require(bitsPerSample > 0 && bitsPerSample % 8 == 0) { "bitsPerSample" }
        require(!isFloat || bitsPerSample == 32) { "float solo a 32 bits" }
        require(dataBytes in 0..(0xFFFFFFFFL - 36)) { "dataBytes" }
        val blockAlign = channels * bitsPerSample / 8
        val b = ByteBuffer.allocate(SIZE).order(java.nio.ByteOrder.LITTLE_ENDIAN)
        b.put("RIFF".toByteArray(Charsets.US_ASCII))
        b.putInt((36 + dataBytes).toInt())
        b.put("WAVE".toByteArray(Charsets.US_ASCII))
        b.put("fmt ".toByteArray(Charsets.US_ASCII))
        b.putInt(16)
        b.putShort((if (isFloat) 3 else 1).toShort())
        b.putShort(channels.toShort())
        b.putInt(sampleRate)
        b.putInt(sampleRate * blockAlign)
        b.putShort(blockAlign.toShort())
        b.putShort(bitsPerSample.toShort())
        b.put("data".toByteArray(Charsets.US_ASCII))
        b.putInt(dataBytes.toInt())
        return b.array()
    }
}

/**
 * Acumula PCM en memoria con 44 bytes reservados al principio para la cabecera. El tipo de muestra de salida
 * (16 bits entero o float de 32) se fija con la primera escritura; las conversiones de entrada lo respetan.
 */
class PcmSink(initialCapacity: Int) {
    private var buf = ByteArray(WavHeader.SIZE + initialCapacity.coerceAtLeast(4096))
    private var pos = WavHeader.SIZE

    /** null hasta la primera escritura; true = float de 32 bits, false = entero de 16 bits. */
    var floatOut: Boolean? = null
        private set

    val dataBytes: Long get() = (pos - WavHeader.SIZE).toLong()

    private fun ensure(extra: Int) {
        val need = pos.toLong() + extra
        if (need > Int.MAX_VALUE - 16) throw OutOfMemoryError("PCM demasiado grande")
        if (need > buf.size) {
            var cap = buf.size.toLong()
            while (cap < need) cap = cap * 2
            buf = buf.copyOf(minOf(cap, (Int.MAX_VALUE - 16).toLong()).toInt())
        }
    }

    /** Fija el tipo de salida la primera vez; devuelve el vigente. */
    fun fixType(wantFloat: Boolean): Boolean {
        val f = floatOut
        if (f != null) return f
        floatOut = wantFloat
        return wantFloat
    }

    fun putBytes(src: ByteBuffer, count: Int) {
        ensure(count)
        src.get(buf, pos, count)
        pos += count
    }

    fun putShort(v: Int) {
        ensure(2)
        buf[pos++] = v.toByte()
        buf[pos++] = (v shr 8).toByte()
    }

    fun putFloat(v: Float) {
        ensure(4)
        val bits = java.lang.Float.floatToRawIntBits(v)
        buf[pos++] = bits.toByte()
        buf[pos++] = (bits shr 8).toByte()
        buf[pos++] = (bits shr 16).toByte()
        buf[pos++] = (bits shr 24).toByte()
    }

    /** WAV completo (cabecera + datos) con el formato dado. */
    fun toWav(sampleRate: Int, channels: Int): ByteArray {
        val isFloat = floatOut == true
        val header = WavHeader.build(dataBytes, sampleRate, channels, if (isFloat) 32 else 16, isFloat)
        System.arraycopy(header, 0, buf, 0, WavHeader.SIZE)
        return buf.copyOf(pos)
    }
}

/** Conversion de los codigos de codificacion PCM de Android (AudioFormat.ENCODING_*) a la salida del [PcmSink]. */
object PcmConvert {
    const val ENC_16 = 2
    const val ENC_8 = 3
    const val ENC_FLOAT = 4
    const val ENC_24_PACKED = 21
    const val ENC_32 = 22

    fun bytesPerSample(enc: Int): Int = when (enc) {
        ENC_8 -> 1
        ENC_16 -> 2
        ENC_24_PACKED -> 3
        ENC_FLOAT, ENC_32 -> 4
        else -> 0
    }

    /** Anade [count] bytes de [src] (little endian, codificacion [enc]) al sink. false si la codificacion no se conoce. */
    fun append(src: ByteBuffer, count: Int, enc: Int, sink: PcmSink): Boolean {
        val bps = bytesPerSample(enc)
        if (bps == 0) return false
        val wantFloat = sink.fixType(enc == ENC_FLOAT || enc == ENC_24_PACKED || enc == ENC_32)
        src.order(java.nio.ByteOrder.LITTLE_ENDIAN)
        if (!wantFloat && enc == ENC_16) {
            sink.putBytes(src, count - count % 2)
            return true
        }
        if (wantFloat && enc == ENC_FLOAT) {
            sink.putBytes(src, count - count % 4)
            return true
        }
        val n = count / bps
        for (i in 0 until n) {
            val f: Float = when (enc) {
                ENC_8 -> ((src.get().toInt() and 0xFF) - 128) / 128f
                ENC_16 -> src.getShort() / 32768f
                ENC_24_PACKED -> {
                    val b0 = src.get().toInt() and 0xFF
                    val b1 = src.get().toInt() and 0xFF
                    val b2 = src.get().toInt()
                    ((b2 shl 16) or (b1 shl 8) or b0) / 8388608f
                }
                ENC_32 -> src.getInt() / 2147483648f
                else -> src.getFloat()
            }
            if (wantFloat) {
                sink.putFloat(if (f.isNaN()) 0f else f)
            } else {
                val s = Math.round(f.coerceIn(-1f, 1f) * 32767f)
                sink.putShort(s)
            }
        }
        return true
    }
}
