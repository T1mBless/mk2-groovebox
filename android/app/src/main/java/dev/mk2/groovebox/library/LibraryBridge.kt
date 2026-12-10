package dev.mk2.groovebox.library

import android.content.Context
import android.net.Uri
import android.provider.DocumentsContract
import android.util.Log
import java.io.ByteArrayOutputStream
import java.io.File
import java.io.FileInputStream
import java.io.IOException
import java.util.Locale
import java.util.concurrent.ConcurrentHashMap

/**
 * Lo que llama el nucleo C++ por JNI (jni_library.cpp), desde el hilo trabajador de Groovebox: nunca desde el
 * hilo de audio ni el de la UI. Metodos estaticos (@JvmStatic); un null devuelto deja el motivo en [lastError].
 * Formato de las listas: "id\u001Fname" (roots) y "id\u001Fname\u001F0|1(isDir)\u001Fsize" (list).
 */
object LibraryBridge {
    private const val TAG = "MK2"
    private const val MAX_READ_BYTES = 400L * 1024 * 1024
    private const val MAX_PARENTS = 100_000
    private val SEP = LibraryIds.SEP

    @Volatile
    private var lastErrorMsg = ""

    /** dirId SAF -> dirId del padre, aprendido al listar (la API de SAF no da el padre de forma fiable). */
    private val parents = ConcurrentHashMap<String, String>()

    private class Row(val id: String, val name: String, val isDir: Boolean, val size: Long)

    @JvmStatic
    fun lastError(): String = lastErrorMsg

    @JvmStatic
    fun roots(): Array<String> =
        LibraryManager.roots().map { (id, name) -> "${LibraryIds.cleanField(id)}$SEP${LibraryIds.cleanField(name)}" }
            .toTypedArray()

    @JvmStatic
    fun list(dirId: String): Array<String>? {
        lastErrorMsg = ""
        return try {
            val rows = when (val id = LibraryIds.parse(dirId)) {
                is LibraryId.FilePath -> listFile(id.path)
                is LibraryId.Saf -> listSaf(dirId, id)
                null -> fail("ID NO VALIDO")
            } ?: return null
            val sorted = rows.sortedWith(
                compareByDescending<Row> { it.isDir }
                    .thenBy { it.name.lowercase(Locale.ROOT) }
                    .thenBy { it.name },
            )
            Array(sorted.size) {
                val r = sorted[it]
                "${r.id}$SEP${LibraryIds.cleanField(r.name)}$SEP${if (r.isDir) 1 else 0}$SEP${r.size}"
            }
        } catch (e: Throwable) {
            Log.w(TAG, "list($dirId): $e")
            lastErrorMsg = if (e is OutOfMemoryError) "SIN MEMORIA" else "ERROR AL LISTAR"
            null
        }
    }

    /** "" si [dirId] es una raiz o no se conoce el padre de una carpeta SAF fuera del arbol (cae a la raiz). */
    @JvmStatic
    fun parent(dirId: String): String {
        return try {
            when (val id = LibraryIds.parse(dirId)) {
                is LibraryId.FilePath -> {
                    val base = LibraryManager.samplesDir().absoluteFile
                    val dir = File(id.path).absoluteFile
                    val up = dir.parentFile
                    if (dir == base || up == null || !(up == base || up.path.startsWith(base.path + File.separator))) ""
                    else LibraryIds.file(up.path)
                }
                is LibraryId.Saf -> {
                    val rootDoc = treeRootDoc(id.tree)
                    if (id.doc == rootDoc) "" else parents[dirId] ?: LibraryIds.saf(id.tree, rootDoc)
                }
                null -> ""
            }
        } catch (e: Throwable) {
            Log.w(TAG, "parent($dirId): $e")
            ""
        }
    }

    @JvmStatic
    fun read(fileId: String): ByteArray? {
        lastErrorMsg = ""
        return try {
            readBytes(fileId)
        } catch (e: OutOfMemoryError) {
            fail("SIN MEMORIA")
        } catch (e: Throwable) {
            Log.w(TAG, "read($fileId): $e")
            fail("ERROR DE LECTURA")
        }
    }

    /** MediaExtractor + MediaCodec -> WAV completo en memoria. Solo para lo que el nucleo no lee directamente. */
    @JvmStatic
    fun decodeToWav(fileId: String): ByteArray? {
        lastErrorMsg = ""
        val ctx = LibraryManager.context() ?: return fail("BIBLIOTECA NO DISPONIBLE")
        return try {
            when (val id = LibraryIds.parse(fileId)) {
                is LibraryId.FilePath -> {
                    if (!File(id.path).isFile) return fail("ARCHIVO NO ENCONTRADO")
                    AudioDecoder.decodeToWav({ it.setDataSource(id.path) }, LibraryIds.isVideoName(id.path))
                }
                is LibraryId.Saf -> decodeSaf(ctx, id)
                null -> fail("ID NO VALIDO")
            }
        } catch (e: DecodeException) {
            fail(e.userMessage)
        } catch (e: OutOfMemoryError) {
            fail("SIN MEMORIA")
        } catch (e: Throwable) {
            Log.w(TAG, "decodeToWav($fileId): $e")
            fail(AudioDecoder.ERR_UNSUPPORTED)
        }
    }

    /** Olvida lo aprendido de un arbol SAF quitado. */
    internal fun forget(tree: String) {
        val prefix = "${LibraryIds.SAF_PREFIX}$tree|"
        parents.keys.removeAll { it.startsWith(prefix) }
    }

    // ---- interno ----
    private fun <T> fail(msg: String): T? {
        lastErrorMsg = msg
        return null
    }

    private fun treeRootDoc(tree: String): String = DocumentsContract.getTreeDocumentId(Uri.parse(tree))

    private fun listFile(path: String): List<Row>? {
        val dir = File(path)
        val files = dir.listFiles()
        if (files == null) return fail(if (dir.isDirectory) "CARPETA ILEGIBLE" else "CARPETA NO ENCONTRADA")
        val out = ArrayList<Row>(files.size)
        for (f in files) {
            val name = f.name
            if (name.startsWith(".")) continue
            val id = LibraryIds.file(f.path)
            if (id.indexOf(SEP) >= 0) continue
            if (f.isDirectory) out.add(Row(id, name, true, 0L))
            else if (LibraryIds.isListedName(name)) out.add(Row(id, name, false, f.length()))
        }
        return out
    }

    private fun listSaf(dirId: String, id: LibraryId.Saf): List<Row>? {
        val ctx = LibraryManager.context() ?: return fail("BIBLIOTECA NO DISPONIBLE")
        val tree = Uri.parse(id.tree)
        // Consulta directa al proveedor (una sola query): DocumentFile.listFiles() hace una por archivo.
        val children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, id.doc)
        val cols = arrayOf(
            DocumentsContract.Document.COLUMN_DOCUMENT_ID,
            DocumentsContract.Document.COLUMN_DISPLAY_NAME,
            DocumentsContract.Document.COLUMN_MIME_TYPE,
            DocumentsContract.Document.COLUMN_SIZE,
        )
        val out = ArrayList<Row>()
        val cursor = try {
            ctx.contentResolver.query(children, cols, null, null, null)
        } catch (e: Exception) {
            Log.w(TAG, "listSaf($dirId): $e")
            return fail("SIN PERMISO O CARPETA NO DISPONIBLE")
        } ?: return fail("CARPETA NO DISPONIBLE")
        if (parents.size > MAX_PARENTS) parents.clear()
        cursor.use { c ->
            while (c.moveToNext()) {
                val docId = c.getString(0) ?: continue
                val name = c.getString(1) ?: continue
                val mime = c.getString(2) ?: ""
                if (name.startsWith(".")) continue
                val childId = LibraryIds.saf(id.tree, docId)
                if (childId.indexOf(SEP) >= 0) continue
                if (mime == DocumentsContract.Document.MIME_TYPE_DIR) {
                    parents[childId] = dirId
                    out.add(Row(childId, name, true, 0L))
                } else if (LibraryIds.isListedName(name)) {
                    out.add(Row(childId, name, false, if (c.isNull(3)) 0L else c.getLong(3)))
                }
            }
        }
        return out
    }

    private fun readBytes(fileId: String): ByteArray? {
        when (val id = LibraryIds.parse(fileId)) {
            is LibraryId.FilePath -> {
                val f = File(id.path)
                if (!f.isFile) return fail("ARCHIVO NO ENCONTRADO")
                val len = f.length()
                if (len > MAX_READ_BYTES) return fail("ARCHIVO MAYOR DE 400 MB")
                val data = ByteArray(len.toInt())
                FileInputStream(f).use { ins ->
                    var off = 0
                    while (off < data.size) {
                        val n = ins.read(data, off, data.size - off)
                        if (n < 0) break
                        off += n
                    }
                    // El archivo cambio de tamano mientras se leia: se devuelve lo leido.
                    return if (off == data.size) data else data.copyOf(off)
                }
            }
            is LibraryId.Saf -> {
                val ctx = LibraryManager.context() ?: return fail("BIBLIOTECA NO DISPONIBLE")
                val uri = docUri(id)
                val ins = ctx.contentResolver.openInputStream(uri) ?: return fail("ARCHIVO NO DISPONIBLE")
                ins.use { s ->
                    val bos = ByteArrayOutputStream(1 shl 20)
                    val tmp = ByteArray(256 * 1024)
                    var total = 0L
                    while (true) {
                        val n = s.read(tmp)
                        if (n < 0) break
                        total += n
                        if (total > MAX_READ_BYTES) return fail("ARCHIVO MAYOR DE 400 MB")
                        bos.write(tmp, 0, n)
                    }
                    return bos.toByteArray()
                }
            }
            null -> return fail("ID NO VALIDO")
        }
    }

    private fun docUri(id: LibraryId.Saf): Uri =
        DocumentsContract.buildDocumentUriUsingTree(Uri.parse(id.tree), id.doc)

    private fun decodeSaf(ctx: Context, id: LibraryId.Saf): ByteArray {
        val afd = try {
            ctx.contentResolver.openAssetFileDescriptor(docUri(id), "r")
        } catch (e: IOException) {
            null
        } catch (e: SecurityException) {
            null
        } ?: throw DecodeException("ARCHIVO NO DISPONIBLE")
        afd.use {
            // En SAF el id no siempre lleva extension: el video se reconoce por su pista de video.
            return AudioDecoder.decodeToWav({ ex ->
                if (it.declaredLength < 0) ex.setDataSource(it.fileDescriptor)
                else ex.setDataSource(it.fileDescriptor, it.startOffset, it.declaredLength)
            })
        }
    }
}
