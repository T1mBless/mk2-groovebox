package dev.mk2.groovebox.library

import android.media.MediaCodec
import android.media.MediaExtractor
import android.media.MediaFormat
import android.util.Log

/** Error de decodificacion con el mensaje corto que ve el usuario en el LCD (mayusculas, sin acentos). */
class DecodeException(val userMessage: String, cause: Throwable? = null) : Exception(userMessage, cause)

/**
 * MediaExtractor + MediaCodec -> WAV en memoria (16 bits, o float de 32 si el decodificador lo entrega).
 * Solo para formatos que el nucleo no lee (mp3, m4a/aac, ogg/opus, flac...). Los WAV los lee el nucleo directo.
 */
object AudioDecoder {
    const val MAX_SECONDS = 300
    const val ERR_TOO_LONG = "MAS DE 5 MIN"
    const val ERR_UNSUPPORTED = "FORMATO NO SOPORTADO"
    private const val TAG = "MK2"
    private const val TIMEOUT_US = 10_000L
    private const val MAX_IDLE_LOOPS = 600 // ~6 s sin ningun avance

    /** [setup] configura el origen del extractor (ruta o descriptor). Lanza [DecodeException]. */
    fun decodeToWav(setup: (MediaExtractor) -> Unit): ByteArray {
        val extractor = MediaExtractor()
        try {
            try {
                setup(extractor)
            } catch (e: Exception) {
                Log.w(TAG, "decoder: setDataSource fallo: $e")
                throw DecodeException(ERR_UNSUPPORTED, e)
            }
            return decodeTrack(extractor)
        } finally {
            extractor.release()
        }
    }

    private fun decodeTrack(extractor: MediaExtractor): ByteArray {
        var track = -1
        var format: MediaFormat? = null
        for (i in 0 until extractor.trackCount) {
            val f = extractor.getTrackFormat(i)
            if (f.getString(MediaFormat.KEY_MIME)?.startsWith("audio/") == true) {
                track = i
                format = f
                break
            }
        }
        if (track < 0 || format == null) throw DecodeException(ERR_UNSUPPORTED)
        val mime = format.getString(MediaFormat.KEY_MIME) ?: throw DecodeException(ERR_UNSUPPORTED)
        var rate = intOr(format, MediaFormat.KEY_SAMPLE_RATE, 0)
        var channels = intOr(format, MediaFormat.KEY_CHANNEL_COUNT, 0)
        if (format.containsKey(MediaFormat.KEY_DURATION) &&
            format.getLong(MediaFormat.KEY_DURATION) > (MAX_SECONDS + 2) * 1_000_000L
        ) {
            throw DecodeException(ERR_TOO_LONG)
        }
        extractor.selectTrack(track)

        val codec = try {
            MediaCodec.createDecoderByType(mime)
        } catch (e: Exception) {
            Log.w(TAG, "decoder: sin decodificador para $mime: $e")
            throw DecodeException(ERR_UNSUPPORTED, e)
        }
        val estimate = if (rate > 0 && channels > 0 && format.containsKey(MediaFormat.KEY_DURATION)) {
            (format.getLong(MediaFormat.KEY_DURATION) / 1_000_000.0 * rate * channels * 2.0 * 1.05)
                .coerceIn(65_536.0, 64.0 * 1024 * 1024).toInt()
        } else {
            1 shl 20
        }
        val sink = PcmSink(estimate)
        var encoding = PcmConvert.ENC_16
        var outFormatSeen = false
        try {
            codec.configure(format, null, null, 0)
            codec.start()
            val info = MediaCodec.BufferInfo()
            var inputDone = false
            var outputDone = false
            var idle = 0
            while (!outputDone) {
                var progressed = false
                if (!inputDone) {
                    val ib = codec.dequeueInputBuffer(TIMEOUT_US)
                    if (ib >= 0) {
                        val buf = codec.getInputBuffer(ib)
                        val n = if (buf != null) extractor.readSampleData(buf, 0) else -1
                        if (n < 0) {
                            codec.queueInputBuffer(ib, 0, 0, 0, MediaCodec.BUFFER_FLAG_END_OF_STREAM)
                            inputDone = true
                        } else {
                            codec.queueInputBuffer(ib, 0, n, extractor.sampleTime, 0)
                            extractor.advance()
                        }
                        progressed = true
                    }
                }
                val ob = codec.dequeueOutputBuffer(info, TIMEOUT_US)
                when {
                    ob >= 0 -> {
                        progressed = true
                        if (info.size > 0 && (info.flags and MediaCodec.BUFFER_FLAG_CODEC_CONFIG) == 0) {
                            if (!outFormatSeen) {
                                val f = codec.outputFormat
                                rate = intOr(f, MediaFormat.KEY_SAMPLE_RATE, rate)
                                channels = intOr(f, MediaFormat.KEY_CHANNEL_COUNT, channels)
                                encoding = intOr(f, MediaFormat.KEY_PCM_ENCODING, PcmConvert.ENC_16)
                                outFormatSeen = true
                            }
                            val out = codec.getOutputBuffer(ob)
                            if (out != null) {
                                out.position(info.offset)
                                out.limit(info.offset + info.size)
                                if (!PcmConvert.append(out, info.size, encoding, sink)) {
                                    throw DecodeException(ERR_UNSUPPORTED)
                                }
                                checkLength(sink, rate, channels)
                            }
                        }
                        codec.releaseOutputBuffer(ob, false)
                        if ((info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) outputDone = true
                    }
                    ob == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED -> {
                        progressed = true
                        val f = codec.outputFormat
                        val newRate = intOr(f, MediaFormat.KEY_SAMPLE_RATE, rate)
                        val newCh = intOr(f, MediaFormat.KEY_CHANNEL_COUNT, channels)
                        if (sink.dataBytes > 0 && (newRate != rate || newCh != channels)) {
                            // Un WAV tiene un unico formato: no se mezclan trozos con otra frecuencia o canales.
                            Log.w(TAG, "decoder: cambio de formato a mitad ($rate/$channels -> $newRate/$newCh)")
                            throw DecodeException(ERR_UNSUPPORTED)
                        }
                        rate = newRate
                        channels = newCh
                        encoding = intOr(f, MediaFormat.KEY_PCM_ENCODING, PcmConvert.ENC_16)
                        outFormatSeen = true
                    }
                    // INFO_TRY_AGAIN_LATER y otros: seguir
                }
                if (progressed) idle = 0 else if (++idle > MAX_IDLE_LOOPS) {
                    Log.w(TAG, "decoder: sin progreso")
                    throw DecodeException(ERR_UNSUPPORTED)
                }
            }
        } catch (e: DecodeException) {
            throw e
        } catch (e: OutOfMemoryError) {
            throw DecodeException("SIN MEMORIA", e)
        } catch (e: Exception) {
            Log.w(TAG, "decoder: fallo ($mime): $e")
            throw DecodeException(ERR_UNSUPPORTED, e)
        } finally {
            try {
                codec.stop()
            } catch (_: Exception) {
            }
            codec.release()
        }
        if (sink.dataBytes == 0L || rate <= 0 || channels <= 0) throw DecodeException(ERR_UNSUPPORTED)
        return sink.toWav(rate, channels)
    }

    private fun checkLength(sink: PcmSink, rate: Int, channels: Int) {
        if (rate <= 0 || channels <= 0) return
        val bytesPerFrame = channels.toLong() * if (sink.floatOut == true) 4 else 2
        if (sink.dataBytes / bytesPerFrame > rate.toLong() * MAX_SECONDS) throw DecodeException(ERR_TOO_LONG)
    }

    private fun intOr(f: MediaFormat, key: String, def: Int): Int =
        if (f.containsKey(key)) f.getInteger(key) else def
}
