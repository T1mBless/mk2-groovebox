package dev.mk2.groovebox.ui.state

/** Lo visto de una carpeta: ventana de entradas, su offset en la lista completa y la selección que tenía. */
class BrowseLevel(val entries: List<BrowseEntry>, val offset: Int, val sel: Int, val total: Int) {
    /** Posición (en la ventana) de la entrada llamada [name], o -1. */
    fun indexOfName(name: String): Int = entries.indexOfFirst { it.name == name }
}

/**
 * Caché de la UI para las columnas de la izquierda de la vista COLUMNAS: el núcleo solo informa de la carpeta actual,
 * así que se recuerda (por raíz y ruta) lo que la propia UI vio al bajar. Si se navegó desde el MK2 no habrá
 * entradas del nivel superior y la columna izquierda se limita al nombre de la carpeta padre.
 * Solo guarda listas sin filtro y no ocupadas. Se usa desde el hilo principal.
 */
class BrowseCache {
    private val levels = HashMap<String, BrowseLevel>()
    private var lastKey = ""
    private var lastSel = -1
    private var lastOffset = -1
    private var lastSize = -1

    private fun key(root: Int, path: List<String>) = "$root|${path.joinToString("\u001F")}"

    fun clear() {
        levels.clear()
        lastKey = ""
    }

    fun observe(b: BrowseState) {
        if (!b.available || b.busy || b.filter.isNotEmpty() || b.entries.isEmpty()) return
        val k = key(b.root, b.path)
        if (k == lastKey && b.sel == lastSel && b.offset == lastOffset && b.entries.size == lastSize) return
        lastKey = k; lastSel = b.sel; lastOffset = b.offset; lastSize = b.entries.size
        if (levels.size > 64 && k !in levels) levels.clear()
        levels[k] = BrowseLevel(b.entries, b.offset, b.sel, b.total)
    }

    /** La carpeta que contiene a la actual, si se vio y todavía contiene a la carpeta actual; si no, null. */
    fun parentOf(b: BrowseState): BrowseLevel? {
        if (b.path.isEmpty()) return null
        val lvl = levels[key(b.root, b.path.dropLast(1))] ?: return null
        return lvl.takeIf { it.indexOfName(b.path.last()) >= 0 }
    }
}
