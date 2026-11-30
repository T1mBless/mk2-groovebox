package dev.mk2.groovebox.library

import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Handler
import android.os.Looper
import android.provider.DocumentsContract
import android.util.Log
import dev.mk2.groovebox.NativeBridge
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.util.concurrent.Executors

/**
 * Carpetas de la biblioteca: la carpeta de la app ("Samples (app)") y las que el usuario autoriza con SAF
 * (ACTION_OPEN_DOCUMENT_TREE, permiso persistente guardado en SharedPreferences). Singleton (mismo proceso):
 * la UI usa [folders], [requestAddFolder], [removeFolder], [samplesPath] y [version].
 */
object LibraryManager {
    private const val TAG = "MK2"
    private const val PREFS = "mk2_library"
    private const val KEY_TREES = "saf_trees"
    const val SAMPLES_ROOT_NAME = "Samples (app)"

    private class Tree(val uri: String, val name: String)

    private val lock = Any()
    private var app: Context? = null
    private var trees: List<Tree> = emptyList()
    private var launcher: (() -> Unit)? = null
    private val main = Handler(Looper.getMainLooper())
    private val refresher = Executors.newSingleThreadExecutor { r -> Thread(r, "mk2-library-refresh") }
    private val versionFlow = MutableStateFlow(0)

    /** Sube cada vez que cambian las carpetas (para que la UI se refresque). */
    val version: StateFlow<Int> get() = versionFlow

    /** Idempotente. Debe llamarse antes de NativeBridge.init (la biblioteca nativa llama a LibraryBridge). */
    fun init(context: Context) {
        synchronized(lock) {
            if (app != null) return
            app = context.applicationContext
            trees = load(app!!)
        }
        samplesDir() // la crea para que sea visible desde adb y el gestor de archivos
    }

    internal fun context(): Context? = synchronized(lock) { app }

    /** Ruta real de la carpeta "Samples (app)": getExternalFilesDir("samples") (se crea si no existe). */
    fun samplesPath(): String = samplesDir().absolutePath

    internal fun samplesDir(): File {
        val c = context() ?: return File("")
        val dir = c.getExternalFilesDir("samples") ?: File(c.filesDir, "samples")
        dir.mkdirs()
        return dir
    }

    /** Ruta real de los proyectos: getExternalFilesDir("projects"). */
    fun projectsPath(): String {
        val c = context() ?: return ""
        val dir = c.getExternalFilesDir("projects") ?: File(c.filesDir, "projects")
        dir.mkdirs()
        return dir.absolutePath
    }

    /** Carpetas SAF autorizadas: (id, nombre visible). El id es el de la raiz ("saf:<treeUri>|<documentId>"). */
    fun folders(): List<Pair<String, String>> = synchronized(lock) {
        trees.mapNotNull { t -> runCatching { rootId(t.uri) to t.name }.getOrNull() }
    }

    /** Todas las raices del browser, en orden: Samples (app) y las carpetas SAF. */
    internal fun roots(): List<Pair<String, String>> =
        listOf(LibraryIds.file(samplesPath()) to SAMPLES_ROOT_NAME) + folders()

    private fun rootId(treeUri: String): String =
        LibraryIds.saf(treeUri, DocumentsContract.getTreeDocumentId(Uri.parse(treeUri)))

    /** Lanza el selector de carpetas del sistema (a traves de la Activity registrada). */
    fun requestAddFolder() {
        val l = synchronized(lock) { launcher }
        if (l == null) {
            Log.w(TAG, "requestAddFolder: no hay Activity registrada")
            return
        }
        main.post { l() }
    }

    /** La Activity registra aqui como lanzar el selector (null al destruirse). */
    fun setLauncher(l: (() -> Unit)?) {
        synchronized(lock) { launcher = l }
    }

    /** Resultado del selector (null = cancelado). */
    fun onFolderPicked(uri: Uri?) {
        val c = context()
        if (uri == null || c == null) return
        try {
            c.contentResolver.takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION)
        } catch (e: Exception) {
            Log.w(TAG, "takePersistableUriPermission fallo: $e")
        }
        val s = uri.toString()
        refresher.execute {
            // El nombre se consulta fuera del hilo principal (puede tardar con proveedores lentos).
            val name = displayName(c, uri)
            synchronized(lock) {
                if (trees.any { it.uri == s }) return@execute
                trees = trees + Tree(s, name)
                save(c, trees)
            }
            changed()
        }
    }

    /** Quita la carpeta SAF [id] (el id de [folders]) y libera el permiso persistido. */
    fun removeFolder(id: String) {
        val c = context() ?: return
        val parsed = LibraryIds.parse(id) as? LibraryId.Saf ?: return
        val removed = synchronized(lock) {
            val t = trees.firstOrNull { it.uri == parsed.tree } ?: return
            trees = trees - t
            save(c, trees)
            t
        }
        try {
            c.contentResolver.releasePersistableUriPermission(Uri.parse(removed.uri), Intent.FLAG_GRANT_READ_URI_PERMISSION)
        } catch (e: Exception) {
            Log.w(TAG, "releasePersistableUriPermission fallo: $e")
        }
        LibraryBridge.forget(parsed.tree)
        changed()
    }

    private fun changed() {
        versionFlow.value = versionFlow.value + 1
        // setMediaLibrary espera al motor (mutex nativo): nunca en el hilo de la UI.
        refresher.execute {
            try {
                NativeBridge.libraryRefresh()
            } catch (e: Throwable) {
                Log.w(TAG, "libraryRefresh fallo: $e")
            }
        }
    }

    private fun displayName(c: Context, tree: Uri): String {
        var name: String? = null
        try {
            val doc = DocumentsContract.buildDocumentUriUsingTree(tree, DocumentsContract.getTreeDocumentId(tree))
            c.contentResolver.query(doc, arrayOf(DocumentsContract.Document.COLUMN_DISPLAY_NAME), null, null, null)
                ?.use { if (it.moveToFirst()) name = it.getString(0) }
        } catch (e: Exception) {
            Log.w(TAG, "nombre de carpeta SAF: $e")
        }
        return name?.takeIf { it.isNotBlank() }
            ?: Uri.decode(tree.lastPathSegment ?: "Carpeta")
    }

    private fun load(c: Context): List<Tree> {
        val raw = c.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getString(KEY_TREES, null) ?: return emptyList()
        return try {
            val a = JSONArray(raw)
            (0 until a.length()).mapNotNull {
                val o = a.getJSONObject(it)
                val u = o.optString("uri")
                if (u.isEmpty()) null else Tree(u, o.optString("name", "Carpeta"))
            }
        } catch (e: Exception) {
            Log.w(TAG, "carpetas guardadas ilegibles: $e")
            emptyList()
        }
    }

    private fun save(c: Context, list: List<Tree>) {
        val a = JSONArray()
        for (t in list) a.put(JSONObject().put("uri", t.uri).put("name", t.name))
        c.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putString(KEY_TREES, a.toString()).apply()
    }
}
