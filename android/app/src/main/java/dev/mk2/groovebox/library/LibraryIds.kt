package dev.mk2.groovebox.library

import java.util.Locale

/** Id de la biblioteca ya interpretado. Para el nucleo C++ los ids son cadenas opacas. */
sealed class LibraryId {
    /** Ruta absoluta del sistema de archivos (carpeta Samples de la app). */
    data class FilePath(val path: String) : LibraryId()

    /** Documento SAF: [tree] = treeUri (con porcentajes, sin '|') y [doc] = documentId dentro del arbol. */
    data class Saf(val tree: String, val doc: String) : LibraryId()
}

/** Formato de ids ("file:<ruta absoluta>", "saf:<treeUri>|<documentId>") y filtro de nombres de audio. */
object LibraryIds {
    const val FILE_PREFIX = "file:"
    const val SAF_PREFIX = "saf:"

    /** Separador de campos entre Kotlin y C++ (jni_library.cpp). */
    const val SEP = '\u001F'

    /** Extensiones de audio que lista el browser. */
    val AUDIO_EXTENSIONS: Set<String> =
        setOf("wav", "wave", "aif", "aiff", "mp3", "m4a", "aac", "ogg", "oga", "opus", "flac")

    /** Extensiones de video que lista el browser: se carga su pista de audio (max. 5 min por este camino). */
    val VIDEO_EXTENSIONS: Set<String> = setOf("mp4", "m4v", "mov", "3gp", "mkv", "webm")

    fun file(path: String): String = FILE_PREFIX + path

    fun saf(tree: String, doc: String): String = "$SAF_PREFIX$tree|$doc"

    /** null si el id no tiene un formato valido. El treeUri nunca contiene '|' (se codifica); el documentId si puede. */
    fun parse(id: String): LibraryId? {
        if (id.startsWith(FILE_PREFIX)) {
            val path = id.substring(FILE_PREFIX.length)
            return if (path.isEmpty()) null else LibraryId.FilePath(path)
        }
        if (id.startsWith(SAF_PREFIX)) {
            val rest = id.substring(SAF_PREFIX.length)
            val bar = rest.indexOf('|')
            if (bar <= 0 || bar == rest.length - 1) return null
            return LibraryId.Saf(rest.substring(0, bar), rest.substring(bar + 1))
        }
        return null
    }

    fun extensionOf(name: String): String {
        val dot = name.lastIndexOf('.')
        return if (dot < 0 || dot == name.length - 1) "" else name.substring(dot + 1).lowercase(Locale.ROOT)
    }

    fun isAudioName(name: String): Boolean = extensionOf(name) in AUDIO_EXTENSIONS

    fun isVideoName(name: String): Boolean = extensionOf(name) in VIDEO_EXTENSIONS

    /** Lo que lista el browser: audio y video. */
    fun isListedName(name: String): Boolean = isAudioName(name) || isVideoName(name)

    fun isWavName(name: String): Boolean = extensionOf(name).let { it == "wav" || it == "wave" }

    /** Quita separadores y caracteres de control que romperian el protocolo "id\u001Fname\u001F...". */
    fun cleanField(s: String): String {
        var needs = false
        for (c in s) if (c == SEP || c < ' ') { needs = true; break }
        if (!needs) return s
        return buildString(s.length) { for (c in s) append(if (c == SEP || c < ' ') ' ' else c) }
    }
}
