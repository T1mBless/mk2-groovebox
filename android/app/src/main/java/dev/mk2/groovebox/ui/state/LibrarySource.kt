package dev.mk2.groovebox.ui.state

import dev.mk2.groovebox.library.LibraryManager
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow

/** Carpetas de samples autorizadas (SAF). Existe para que las previews no toquen [LibraryManager]. */
interface LibrarySource {
    /** (id, nombre) de las carpetas autorizadas. */
    fun folders(): List<Pair<String, String>>
    /** Abre el selector de carpetas del sistema. */
    fun requestAddFolder()
    fun removeFolder(id: String)
    /** Ruta de la carpeta Samples de la app (para copiar WAV por adb o con el gestor de archivos). */
    fun samplesPath(): String
    /** Cambia al añadir o quitar carpetas. */
    val version: StateFlow<Int>
}

/** Implementación real: delega en [LibraryManager]. */
object RealLibrarySource : LibrarySource {
    override fun folders() = LibraryManager.folders()
    override fun requestAddFolder() = LibraryManager.requestAddFolder()
    override fun removeFolder(id: String) = LibraryManager.removeFolder(id)
    override fun samplesPath() = LibraryManager.samplesPath()
    override val version: StateFlow<Int> get() = LibraryManager.version
}

/** Datos falsos para @Preview. */
class FakeLibrarySource(private val list: List<Pair<String, String>> = FakeData.folders) : LibrarySource {
    override fun folders() = list
    override fun requestAddFolder() {}
    override fun removeFolder(id: String) {}
    override fun samplesPath() = FakeData.samplesPath
    override val version: StateFlow<Int> = MutableStateFlow(0)
}
