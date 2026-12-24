package dev.mk2.groovebox.library

import android.net.Uri
import android.provider.OpenableColumns
import android.util.Log
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.concurrent.atomic.AtomicBoolean

/** Estado que pinta la UI: [busy] = extrayendo; [message] corto en mayusculas ("" = nada que mostrar). */
data class VideoImportStatus(val busy: Boolean = false, val message: String = "", val error: Boolean = false)

/** La carga en el nucleo no salio: [message] para el aviso; [keepFile] = no se sabe como acabo. */
class LoadFailure(val message: String, val keepFile: Boolean = false)

/** Funciones puras de nombres y tiempos del importador (sin Android, probadas en JVM). */
object VideoNames {
    private const val MAX_NAME = 40

    /**
     * Nombre de archivo (sin extension) valido para el LCD del MK2, que solo pinta ASCII: quita la extension, deja
     * [A-Za-z0-9 _-().], colapsa espacios y recorta a ~40. Si no queda nada: "[prefix]_yyyyMMdd_HHmmss" con [now].
     */
    fun sanitize(display: String?, now: Date = Date(), prefix: String = "VIDEO"): String {
        var base = display?.trim().orEmpty()
        val dot = base.lastIndexOf('.')
        if (dot > 0 && base.length - dot <= 6) base = base.substring(0, dot)
        val sb = StringBuilder(base.length)
        for (c in base) {
            if (c in 'a'..'z' || c in 'A'..'Z' || c in '0'..'9' || c == ' ' || c == '_' || c == '-' || c == '(' ||
                c == ')' || c == '.'
            ) {
                sb.append(c)
            } else if (c == '\t') {
                sb.append(' ')
            }
        }
        var s = sb.toString().replace(Regex(" {2,}"), " ").trim().trim('.')
        if (s.length > MAX_NAME) s = s.substring(0, MAX_NAME).trim().trim('.')
        if (s.isEmpty() || s.all { it == ' ' || it == '_' || it == '-' || it == '.' }) {
            s = prefix + "_" + SimpleDateFormat("yyyyMMdd_HHmmss", Locale.US).format(now)
        }
        return s
    }

    /** `dir/base.wav`, o `base_2.wav`, `base_3.wav`... si ya existe. */
    fun uniqueFile(dir: File, base: String): File {
        var f = File(dir, "$base.wav")
        var n = 2
        while (f.exists()) f = File(dir, "${base}_${n++}.wav")
        return f
    }

    /** "2:31" (m:ss); con horas "1:02:03". */
    fun clock(seconds: Double): String {
        val t = Math.round(seconds).coerceAtLeast(0)
        val h = t / 3600
        val m = (t % 3600) / 60
        val s = t % 60
        return if (h > 0) String.format(Locale.US, "%d:%02d:%02d", h, m, s) else String.format(Locale.US, "%d:%02d", m, s)
    }
}

/**
 * Importa el audio de un video elegido por el usuario: lo decodifica a un WAV en `Samples (app)/video/` (en un hilo
 * propio, sin pasar por el heap) y lo carga en el pad destino abriendo la pagina SAMPLE. Una importacion a la vez.
 */
object VideoImporter {
    const val MAX_SECONDS = 600
    const val SUBDIR = "video"
    private const val TAG = "MK2"
    private const val SHARED_SUBDIR = "compartido"
    private const val MAX_INPUT_BYTES = 2L * 1024 * 1024 * 1024
    private const val MAX_WAV_BYTES = 200L * 1024 * 1024
    private val running = AtomicBoolean(false)

    /**
     * Arranca la importacion de [uri] hacia [slot] (0..127). [onStatus] se llama desde el hilo de trabajo (los estados
     * de Compose admiten escrituras desde cualquier hilo). [load] carga en el nucleo (id, nombre), espera el resultado y
     * devuelve null o el fallo. Con [shared] (menu Compartir) se comprueban antes tipo y tamano, y un WAV ([isWav]) se
     * copia tal cual en vez de decodificarlo. false si ya hay una importacion en curso o la biblioteca no esta lista.
     */
    fun start(
        uri: Uri, load: (String, String) -> LoadFailure?, onStatus: (VideoImportStatus) -> Unit,
        shared: Boolean = false, isWav: Boolean = false, isAudio: Boolean = false,
    ): Boolean {
        val ctx = LibraryManager.context() ?: return false
        if (!running.compareAndSet(false, true)) return false
        onStatus(VideoImportStatus(busy = true, message = "EXTRAYENDO AUDIO..."))
        Thread({
            var out: File? = null
            try {
                if (shared) checkShared(ctx, uri)
                val display = queryDisplayName(ctx, uri)
                val name = VideoNames.sanitize(display, prefix = if (isAudio) "AUDIO" else "VIDEO")
                val dir = File(LibraryManager.samplesDir(), if (shared) SHARED_SUBDIR else SUBDIR).also { it.mkdirs() }
                val file = VideoNames.uniqueFile(dir, name)
                out = file
                val seconds: Double
                var truncated = false
                if (isWav) {
                    seconds = copyWav(ctx, uri, file)
                } else {
                    val res = AudioDecoder.decodeToWavFile(
                        { it.setDataSource(ctx, uri, null) }, file, MAX_SECONDS, truncate = true,
                    )
                    seconds = res.seconds
                    truncated = res.truncated
                }
                val shown = file.nameWithoutExtension
                onStatus(VideoImportStatus(busy = true, message = "CARGANDO $shown..."))
                val failure = load(LibraryIds.file(file.absolutePath), file.name)
                if (failure != null) {
                    if (!failure.keepFile) file.delete()
                    onStatus(VideoImportStatus(message = failure.message, error = true))
                } else {
                    val ok = "LISTO: $shown" + if (seconds > 0) " (${VideoNames.clock(seconds)})" else ""
                    onStatus(
                        VideoImportStatus(
                            message = if (truncated) "SOLO SE TOMARON ${MAX_SECONDS / 60} MIN. $ok" else ok,
                        ),
                    )
                }
            } catch (e: DecodeException) {
                out?.delete()
                onStatus(VideoImportStatus(message = "ERROR: ${e.userMessage}", error = true))
            } catch (e: OutOfMemoryError) {
                out?.delete()
                onStatus(VideoImportStatus(message = "ERROR: SIN MEMORIA", error = true))
            } catch (e: Throwable) {
                Log.w(TAG, "importar video: $e")
                out?.delete()
                onStatus(VideoImportStatus(message = "ERROR: NO SE PUDO IMPORTAR", error = true))
            } finally {
                running.set(false)
            }
        }, "mk2-video-import").start()
        return true
    }

    /** Tipo real y tamano de algo compartido por otra app. Lanza [DecodeException] si no sirve. */
    private fun checkShared(ctx: android.content.Context, uri: Uri) {
        val type = ctx.contentResolver.getType(uri)?.lowercase()
        if (type != null && !type.startsWith("audio/") && !type.startsWith("video/") &&
            type != "application/ogg" && type != "application/octet-stream"
        ) {
            throw DecodeException("SOLO AUDIO O VIDEO")
        }
        var size = -1L
        try {
            ctx.contentResolver.query(uri, arrayOf(OpenableColumns.SIZE), null, null, null)?.use {
                if (it.moveToFirst() && !it.isNull(0)) size = it.getLong(0)
            }
        } catch (e: Exception) {
            Log.w(TAG, "tamano compartido: $e") // sin tamano: la salida ya esta acotada por duracion
        }
        if (size == 0L) throw DecodeException("ARCHIVO VACIO")
        if (size > MAX_INPUT_BYTES) throw DecodeException("ARCHIVO DEMASIADO GRANDE")
    }

    /**
     * Copia un WAV tal cual (el nucleo lo lee sin recodificar) con tope de tamano y cabecera RIFF/WAVE comprobada.
     * Devuelve la duracion en segundos o 0 si no se puede saber; mas de [MAX_SECONDS] es error.
     */
    private fun copyWav(ctx: android.content.Context, uri: Uri, file: File): Double {
        val input = ctx.contentResolver.openInputStream(uri) ?: throw DecodeException("NO SE PUDO LEER")
        input.use { src ->
            file.outputStream().use { dst ->
                val buf = ByteArray(64 * 1024)
                var total = 0L
                while (true) {
                    val n = src.read(buf)
                    if (n < 0) break
                    total += n
                    if (total > MAX_WAV_BYTES) throw DecodeException("ARCHIVO DEMASIADO GRANDE")
                    dst.write(buf, 0, n)
                }
            }
        }
        val head = ByteArray(12)
        val read = file.inputStream().use { it.read(head) }
        if (read < 12 || String(head, 0, 4, Charsets.US_ASCII) != "RIFF" || String(head, 8, 4, Charsets.US_ASCII) != "WAVE") {
            throw DecodeException(AudioDecoder.ERR_UNSUPPORTED)
        }
        var seconds = 0.0
        val extractor = android.media.MediaExtractor()
        try {
            extractor.setDataSource(file.absolutePath)
            if (extractor.trackCount > 0) {
                val f = extractor.getTrackFormat(0)
                if (f.containsKey(android.media.MediaFormat.KEY_DURATION)) {
                    seconds = f.getLong(android.media.MediaFormat.KEY_DURATION) / 1_000_000.0
                }
            }
        } catch (e: Exception) {
            Log.w(TAG, "duracion del WAV: $e") // el nucleo decide si lo puede leer
        } finally {
            extractor.release()
        }
        if (seconds > MAX_SECONDS) throw DecodeException("MAS DE ${MAX_SECONDS / 60} MIN")
        return seconds
    }

    private fun queryDisplayName(ctx: android.content.Context, uri: Uri): String? {
        var name: String? = null
        try {
            ctx.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use {
                if (it.moveToFirst() && !it.isNull(0)) name = it.getString(0)
            }
        } catch (e: Exception) {
            Log.w(TAG, "nombre del video: $e")
        }
        return name ?: uri.lastPathSegment?.substringAfterLast('/')
    }
}
