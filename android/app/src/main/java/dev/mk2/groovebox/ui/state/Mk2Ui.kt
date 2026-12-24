package dev.mk2.groovebox.ui.state

import android.content.SharedPreferences
import android.os.SystemClock
import android.util.Log
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import dev.mk2.groovebox.library.LoadFailure
import dev.mk2.groovebox.ui.components.PadTouch
import dev.mk2.groovebox.ui.theme.LcdTheme
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlin.math.roundToInt

/** Menús superpuestos de la UI; solo uno abierto a la vez. Los pinta [dev.mk2.groovebox.ui.components.MenuLayer]. */
enum class UiMenu { NONE, PALETTE, LEVELS16, MODES, SAVE, LOAD, SAMPLE_APPLY, SAMPLE_CROP, NEW }

/** Carga de proyecto pendiente de confirmar: posición en la lista filtrada del browser y nombre mostrado. */
data class PendingLoad(val index: Int, val name: String)

/** Estado del diálogo GUARDAR. */
sealed interface SaveStatus {
    data object Idle : SaveStatus
    data object Saving : SaveStatus
    data class Done(val name: String) : SaveStatus
    data class Failed(val reason: String) : SaveStatus
}

enum class VelocityMode(val label: String) { PRESION("PRESIÓN"), POSICION("POSICIÓN"), FIJA("FIJA 100") }

/**
 * Estado de la UI y puerta única hacia el motor.
 *
 * Reparto de estado para que no se recomponga de más:
 *  - [core]: transporte, BPM, banco, flags... (cambia poco; lo leen LCD, teclas F y transporte).
 *  - [audio]: solo la cabecera.
 *  - [loopPos]: se lee en el dibujado de la barra de progreso (nunca recompone).
 *  - [names], [bank], [selectedSlot], [wave]: la cuadrícula de pads y el LCD.
 *  - [flash]: un estado por pad que PadButton lee al dibujar (el destello no recompone).
 */
private const val LOAD_TIMEOUT_MS = 90_000L

@OptIn(ExperimentalCoroutinesApi::class)
class Mk2Ui(
    private val backend: Mk2Backend,
    private val prefs: SharedPreferences? = null,
    /** Carpetas de samples autorizadas (las previews pasan un falso). */
    val library: LibrarySource = RealLibrarySource,
) {
    var core by mutableStateOf(UiStatus())
        internal set
    var audio by mutableStateOf(AudioInfo())
        internal set
    var bank by mutableIntStateOf(0)
        internal set
    var names by mutableStateOf(List(16) { "" })
        internal set
    /** Slot absoluto seleccionado (último pad tocado aquí o en el MK2) o -1. */
    var selectedSlot by mutableIntStateOf(-1)
        internal set
    var wave by mutableStateOf(FloatArray(0))
        internal set
    var waveVersion by mutableIntStateOf(0)
        private set
    /** Browser y proyecto: estados aparte de [core] para que su sondeo no recomponga el resto de pantallas. */
    var browse by mutableStateOf(BrowseState())
        internal set
    var project by mutableStateOf(ProjectState())
        internal set
    val loopPos = mutableFloatStateOf(0f)
    val flash = Array(16) { mutableStateOf(false) }

    /** Menú superpuesto abierto: único lugar donde vive ese estado (cierra todo con [closeMenus]). */
    var menu by mutableStateOf(UiMenu.NONE)
        private set

    fun openMenu(m: UiMenu) { menu = m }

    /** Ventana ACERCA DE (logo, autor, enlaces); la pinta AboutDialog en la raiz, tambien sobre DIAG. */
    var aboutOpen by mutableStateOf(false)
        private set

    fun openAbout() { menu = UiMenu.NONE; aboutOpen = true }

    fun closeAbout() { aboutOpen = false }

    fun closeMenus() { if (menu != UiMenu.NONE) menu = UiMenu.NONE }

    /** Marco (en ventana) del LCD principal visible; los menús se colocan sobre él dejando libre la fila de etiquetas F. */
    var lcdBounds by mutableStateOf<androidx.compose.ui.geometry.Rect?>(null)
        private set

    fun reportLcdBounds(r: androidx.compose.ui.geometry.Rect) { if (r != lcdBounds) lcdBounds = r }

    var lcdTheme by mutableStateOf(
        runCatching { LcdTheme.valueOf(prefs?.getString(PREF_LCD, null) ?: "VERDE") }.getOrDefault(LcdTheme.VERDE),
    )
        private set

    /** Cambia la paleta solo aquí (guarda la preferencia, sin avisar al MK2). */
    fun applyLcdTheme(t: LcdTheme) {
        lcdTheme = t
        prefs?.edit()?.putString(PREF_LCD, t.name)?.apply()
    }

    /** Elección del usuario: cambia la paleta aquí y en el LCD del MK2. */
    fun chooseLcdTheme(t: LcdTheme) {
        applyLcdTheme(t)
        val idx = t.ordinal
        cmd { setLcdPalette(idx) }
    }

    /** Selecciona un pad (sin que suene), aquí y en el núcleo. */
    fun selectSlotSilently(slot: Int) {
        selectedSlot = slot
        cmd { selectSlot(slot) }
    }

    /** Slot que muestra el LCD: el seleccionado o, por defecto, el pad 1 del banco. */
    val effectiveSlot: Int get() = if (selectedSlot >= 0) selectedSlot else bank * 16

    /** Caché de nombres de los 8 bancos (16 por banco); se refresca rotando un banco cada pocos ciclos de sondeo. */
    var allNames by mutableStateOf(List(8) { List(16) { "" } })
        private set

    /** Nombre del pad de [slot]: del banco visible si está en él; si no, la caché de todos los bancos. */
    fun nameOf(slot: Int): String = when {
        slot < 0 || slot >= 128 -> ""
        slot / 16 == bank -> names.getOrElse(slot % 16) { "" }
        else -> allNames[slot / 16].getOrElse(slot % 16) { "" }.ifEmpty { if (slot == core.lastSlot) core.lastName else "" }
    }

    /** true si el pad [slot] (cualquier banco) está silenciado. */
    fun isSlotMuted(slot: Int): Boolean =
        if (core.mutedSlotsKnown) slot in core.mutedSlots
        else slot / 16 == bank && core.isMuted(slot % 16)

    /** Pide los nombres de los 8 bancos de golpe (por el hilo de órdenes). */
    fun refreshAllNames() {
        cmd {
            val res = List(8) { b ->
                try { bankNames(b).toList().let { l -> List(16) { l.getOrElse(it) { "" } } } } catch (e: Throwable) { null }
            }
            val cur = allNames
            allNames = List(8) { res[it] ?: cur[it] }
        }
    }

    // Todas las órdenes al motor salen por un único hilo en orden (setBpm en ráfaga no se reordena).
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Default.limitedParallelism(1))

    fun cmd(block: Mk2Backend.() -> Unit) {
        scope.launch {
            try {
                backend.block()
            } catch (e: Throwable) {
                Log.w(TAG, "orden al motor falló: $e")
            }
        }
    }

    // Guardar/cargar proyecto pueden tardar: van en su propio hilo para no bloquear la cola de órdenes.
    private val ioScope = CoroutineScope(SupervisorJob() + Dispatchers.IO)

    fun close() {
        scope.cancel()
        ioScope.cancel()
    }

    // ---- proyectos --------------------------------------------------------------------------

    var saveStatus by mutableStateOf<SaveStatus>(SaveStatus.Idle)
        private set

    var pendingLoad by mutableStateOf<PendingLoad?>(null)
        private set

    private var libraryRefreshed = -1

    /** Pide al núcleo releer la biblioteca si cambió su versión (carpetas añadidas o quitadas) desde la última vez. */
    fun syncLibrary(version: Int) {
        if (version == libraryRefreshed) return
        libraryRefreshed = version
        browseCache.clear()
        cmd { libraryRefresh() }
    }

    /** Abre el diálogo GUARDAR (desde la tecla de BROWSE o el menú de pulsación larga del LCD). */
    fun openSaveDialog() {
        if (saveStatus !is SaveStatus.Saving) saveStatus = SaveStatus.Idle
        openMenu(UiMenu.SAVE)
    }

    /** NUEVO (M7 §6): con cambios sin guardar pide confirmación (diálogo); sin cambios crea el proyecto en blanco ya. */
    fun requestNewProject() {
        if (project.dirty) openMenu(UiMenu.NEW) else confirmNewProject()
    }

    fun confirmNewProject() {
        closeMenus()
        cmd { newProject() }
        showNotice("PROYECTO NUEVO")
    }

    /** Nombres (los mostrados) de los proyectos ya guardados, para avisar de que se sobrescribirá. */
    suspend fun projectNames(): List<String> = withContext(Dispatchers.IO) {
        try {
            backend.listProjects().map { it.substringAfter(Char(31)) }
        } catch (e: Throwable) {
            emptyList()
        }
    }

    /** Guarda el proyecto en un hilo de fondo; [saveStatus] recoge el resultado ("" = nombre automático). */
    fun saveProject(name: String) {
        if (saveStatus is SaveStatus.Saving) return
        saveStatus = SaveStatus.Saving
        ioScope.launch {
            val r = try {
                SaveStatus.Done(backend.saveProject(name.trim()))
            } catch (e: Throwable) {
                Log.w(TAG, "saveProject falló: $e")
                SaveStatus.Failed(e.message ?: "ERROR")
            }
            withContext(Dispatchers.Main) {
                saveStatus = r
                if (r is SaveStatus.Done) showNotice("GUARDADO: ${r.name}")
            }
        }
    }

    /** Pide confirmar la carga del proyecto en la posición [index] de la lista (nombre [name]). */
    fun requestLoad(index: Int, name: String) {
        pendingLoad = PendingLoad(index, name)
        openMenu(UiMenu.LOAD)
    }

    fun cancelLoad() {
        pendingLoad = null
        closeMenus()
    }

    /** Confirmado: abre la entrada. Si la lista cambió entre tanto (otro jog en el MK2), no carga nada. */
    fun confirmLoad() {
        val p = pendingLoad ?: return
        pendingLoad = null
        closeMenus()
        val b = browse
        if (b.entries.getOrNull(p.index - b.offset)?.name != p.name) {
            showNotice("LISTA CAMBIADA: REPITE")
            return
        }
        cmd { browseOpen(p.index) }
    }

    /** Abre la entrada [index] de la lista: los proyectos piden confirmación; el resto va directo al núcleo. */
    fun openBrowseEntry(index: Int) {
        val b = browse
        val e = b.entries.getOrNull(index - b.offset)
        if (e != null && e.isProject) requestLoad(index, e.name) else cmd { browseOpen(index) }
    }

    // ---- vista del browser ------------------------------------------------------------------

    /** Vista de BROWSE: false = LISTA (por defecto), true = COLUMNAS (padre | actual | info). Va en SharedPreferences. */
    var browseColumns by mutableStateOf(prefs?.getBoolean(PREF_BROWSE_COLUMNS, false) ?: false)
        private set

    fun toggleBrowseView() {
        browseColumns = !browseColumns
        prefs?.edit()?.putBoolean(PREF_BROWSE_COLUMNS, browseColumns)?.apply()
    }

    /** Lo que esta UI ya vio de cada carpeta (para la columna izquierda de la vista COLUMNAS). No es estado de Compose. */
    val browseCache = BrowseCache()

    /**
     * Sube [ups] niveles y luego selecciona (archivo) o abre (carpeta) la entrada [index] de esa carpeta
     * (índice de la lista sin filtrar de la carpeta de destino). Con [index] < 0 solo sube.
     */
    fun browseJump(ups: Int, index: Int, open: Boolean) {
        cmd {
            repeat(ups) { browseUp() }
            if (index >= 0) { if (open) browseOpen(index) else browseSelect(index) }
        }
    }

    // ---- pads -------------------------------------------------------------------------------

    /** Modo de velocity (menú del LCD, guardado en SharedPreferences). */
    var velocityMode by mutableStateOf(
        runCatching { VelocityMode.valueOf(prefs?.getString(PREF_VEL, null) ?: "PRESION") }.getOrDefault(VelocityMode.PRESION),
    )
        private set

    fun cycleVelocityMode() {
        velocityMode = VelocityMode.entries[(velocityMode.ordinal + 1) % VelocityMode.entries.size]
        prefs?.edit()?.putString(PREF_VEL, velocityMode.name)?.apply()
    }

    private val calibrator = VelocityCalibrator()
    private var touchLogged = 0

    /** Ventana de pico (ms) antes de disparar el pad: 0, 5, 10 o 15. */
    var peakWindowMs by mutableIntStateOf(prefs?.getInt(PREF_WINDOW, 10)?.takeIf { it in WINDOWS } ?: 10)
        private set

    fun cyclePeakWindow() {
        peakWindowMs = WINDOWS[(WINDOWS.indexOf(peakWindowMs) + 1) % WINDOWS.size]
        prefs?.edit()?.putInt(PREF_WINDOW, peakWindowMs)?.apply()
    }

    /** Log continuo de toques (para recalibrar). Si está apagado solo se registran los 20 primeros. */
    var logTouches by mutableStateOf(prefs?.getBoolean(PREF_LOG, false) ?: false)
        private set

    fun toggleLogTouches() {
        logTouches = !logTouches
        prefs?.edit()?.putBoolean(PREF_LOG, logTouches)?.apply()
    }

    private fun positionVel(yFrac: Float): Int =
        (127f - yFrac.coerceIn(0f, 1f) * (127f - 35f)).roundToInt().coerceIn(1, 127)

    /**
     * Velocity de un toque. FULL LEVEL = 127. Si no, según [velocityMode]: PRESIÓN (pico de presión de la
     * ventana, calibración adaptativa en [VelocityCalibrator]; si la presión es constante cae a POSICIÓN),
     * POSICIÓN (arriba 127, abajo 35) o FIJA 100. Registra en logcat (tag MK2) los 20 primeros toques
     * o todos si el log continuo está activo.
     */
    fun velocityFor(t: PadTouch): Int {
        var note = ""
        val v = when {
            core.fullLevel -> 127
            velocityMode == VelocityMode.FIJA -> 100
            velocityMode == VelocityMode.POSICION -> positionVel(t.yFrac)
            else -> calibrator.velocity(t.pressure, t.stylus) ?: positionVel(t.yFrac).also { note = " DEGRADADO->POSICION" }
        }
        if (touchLogged < 20 || logTouches) {
            touchLogged++
            Log.i(
                TAG,
                "toque #$touchLogged tipo=${if (t.stylus) "lapiz" else "dedo"} pressureDown=${t.pressureDown} " +
                    "pressurePeak=${t.pressure} msAlPico=${t.msToPeak} ventana=${peakWindowMs}ms " +
                    "pLo=${calibrator.lo} pHi=${calibrator.hi} y=${t.yFrac} modo=$velocityMode vel=$v$note",
            )
        }
        return v
    }

    /** Pulsa el pad [idx] (0..15) del banco visible. Devuelve el slot absoluto (token para [padUp]). */
    fun padDown(idx: Int, touch: PadTouch): Int {
        val slot = bank * 16 + idx
        selectedSlot = slot
        // Directo desde el hilo principal (sin cola) para la mínima latencia; la llamada nativa es breve.
        try {
            backend.padDown(slot, velocityFor(touch))
        } catch (e: Throwable) {
            Log.w(TAG, "padDown falló: $e")
        }
        return slot
    }

    fun padUp(slot: Int) {
        try {
            backend.padUp(slot)
        } catch (e: Throwable) {
            Log.w(TAG, "padUp falló: $e")
        }
    }


    // ---- teclas rápidas ---------------------------------------------------------------------

    /** Aviso corto en el LCD (p. ej. "LENGTH: SOLO EN PARADO"); caduca en el bucle de lectura. */
    var notice by mutableStateOf("")
        private set
    private var noticeUntil = 0L

    fun showNotice(text: String) {
        notice = text
        noticeUntil = SystemClock.uptimeMillis() + 2000
    }

    // ---- importar video (audio de un video -> sample del pad seleccionado) -----------------------

    /** Estado de la importación de video; las pantallas BROWSE y SAMPLE lo pintan junto a sus botones VIDEO. */
    var videoStatus by mutableStateOf(dev.mk2.groovebox.library.VideoImportStatus())
        private set

    /** Extrae el audio de [uri] al pad seleccionado y abre SAMPLE. No hace nada si ya hay una importación. */
    fun importVideo(uri: android.net.Uri) {
        if (videoStatus.busy) return
        val slot = effectiveSlot
        val started = dev.mk2.groovebox.library.VideoImporter.start(
            uri,
            { id, name -> loadAndWait(id, name, slot) },
            { videoStatus = it },
        )
        if (!started) videoStatus = dev.mk2.groovebox.library.VideoImportStatus(message = "ERROR: IMPORTACION NO DISPONIBLE", error = true)
    }

    // ---- compartido desde otra app --------------------------------------------------------------

    /** Hay un aviso de importacion compartida en pantalla (lo pinta ShareBanner con [videoStatus]). */
    var shareBanner by mutableStateOf(false)
        private set

    fun dismissShareBanner() { shareBanner = false }

    fun rejectShared(reason: String) {
        if (!videoStatus.busy) videoStatus = dev.mk2.groovebox.library.VideoImportStatus(message = "ERROR: $reason", error = true)
        shareBanner = true
    }

    /** Extrae o copia lo compartido y lo carga en un pad vacio (nunca sobrescribe), abriendo SAMPLE. */
    fun importShared(media: dev.mk2.groovebox.library.SharedMedia) {
        shareBanner = true
        val started = dev.mk2.groovebox.library.VideoImporter.start(
            media.uri, { id, name -> loadShared(id, name) }, { videoStatus = it },
            shared = true, isWav = media.isWav, isAudio = media.isAudio,
        )
        if (!started) videoStatus = dev.mk2.groovebox.library.VideoImportStatus(message = "ERROR: IMPORTACION NO DISPONIBLE", error = true)
    }

    // En el hilo del importador. En un arranque en frio el motor aun esta restaurando la sesion: hay que esperarlo para
    // que la restauracion no pise el pad (el servicio publica el controlador cuando ha terminado de cargar).
    private fun loadShared(id: String, name: String): LoadFailure? {
        val limit = SystemClock.uptimeMillis() + 45_000
        while (dev.mk2.groovebox.AppState.controller == null) {
            if (SystemClock.uptimeMillis() > limit) return LoadFailure("MOTOR NO DISPONIBLE")
            Thread.sleep(100)
        }
        return loadAndWait(id, name, -1)
    }

    // En el hilo del importador: pide la carga y espera SU resultado. null = cargado de verdad.
    private fun loadAndWait(id: String, name: String, slot: Int): LoadFailure? {
        val ticket = backend.loadFileTracked(id, name, slot)
        if (ticket == -2) return LoadFailure("NO HAY PADS VACIOS")
        if (ticket <= 0) return LoadFailure("BIBLIOTECA NO DISPONIBLE")
        val limit = SystemClock.uptimeMillis() + LOAD_TIMEOUT_MS
        while (SystemClock.uptimeMillis() < limit) {
            when (val result = backend.loadResult(ticket)) {
                "" -> Thread.sleep(100)
                "OK" -> return null
                "NO EMPTY PAD" -> return LoadFailure("NO HAY PADS VACIOS")
                else -> return LoadFailure("ERROR: $result")
            }
        }
        // La carga puede llegar tarde y el pad apuntaria al archivo: no se borra.
        return LoadFailure("SIN CONFIRMACION DE CARGA", keepFile = true)
    }

    private var swingLocal = 50.0

    /** Swing mostrado: el del motor si lo informa; si no, el último que se pidió desde aquí. */
    fun swingPercent(): Double = if (core.swing >= 0) core.swing else swingLocal

    fun toggleQuantize() {
        val c = core
        val grid = if (c.quantizeGrid in 0..7) c.quantizeGrid else 4
        cmd { setQuantize(!c.quantize, grid) }
    }

    fun cycleSwing() {
        val values = doubleArrayOf(50.0, 54.0, 58.0, 62.0, 66.0)
        val cur = swingPercent()
        var idx = 0
        for (i in values.indices) if (kotlin.math.abs(values[i] - cur) < kotlin.math.abs(values[idx] - cur)) idx = i
        val next = values[(idx + 1) % values.size]
        swingLocal = next
        cmd { setSwing(next.toFloat()) }
    }

    fun cycleLength() {
        if (core.transport != "stopped") {
            showNotice("LENGTH: SOLO EN PARADO")
            return
        }
        val opts = intArrayOf(1, 2, 4, 8)
        val i = opts.indexOf(core.loopBars)
        val next = opts[(i + 1) % opts.size] // si no está en la lista (i = -1) empieza en 1
        cmd { setLengthBars(next) }
    }

    fun cycleClick() {
        val cur = when (core.clickMode) { "rec" -> 1; "on" -> 2; else -> 0 }
        val next = (cur + 1) % 3
        cmd { setClickMode(next) }
    }

    fun undo() = cmd { undo() }

    fun redo() = cmd { redo() }

    fun clearSequence() = cmd { clearSequence() }

    fun toggleLevels16() = cmd { toggleLevels16() }

    /** Recorre el tipo de 16 LEVELS: VEL, TUNE, FILTER, DECAY. */
    fun cycleLevels16Type() {
        val i = LEVELS16_TYPES.indexOf(core.levels16Type)
        val next = LEVELS16_TYPES[(i + 1) % LEVELS16_TYPES.size] // i = -1 empieza en "vel"
        cmd { setLevels16Type(next) }
    }

    /** Escala de 16 LEVELS TUNE por id (ver [SCALES]); la tónica y la octava se editan con los campos de MAIN. */
    fun setScale(id: String) = cmd { setScale(id) }

    fun setRoot(root: Int) = cmd { setRoot(root) }

    fun setOct(oct: Int) = cmd { setOct(oct) }

    fun setLevels16Type(type: String) = cmd { setLevels16Type(type) }

    var eraseHeld by mutableStateOf(false)
        private set

    fun eraseDown() {
        eraseHeld = true
        cmd { setErase(true) }
    }

    fun eraseUp() {
        eraseHeld = false
        cmd { setErase(false) }
    }

    // ---- tempo (arrastre en el LCD) ---------------------------------------------------------

    private var dragBpm = 90.0

    fun beginBpmDrag() {
        dragBpm = core.bpm
    }

    fun nudgeBpm(delta: Double) {
        dragBpm = (((dragBpm + delta) * 10.0).roundToInt() / 10.0).coerceIn(20.0, 300.0)
        val v = dragBpm
        cmd { setBpm(v) }
    }

    // ---- forma de onda ----------------------------------------------------------------------

    private val waveCache = HashMap<Int, Pair<String, FloatArray>>()

    /** Carga (con caché por slot y nombre) la forma de onda de [slot]. Llamar desde un LaunchedEffect. */
    suspend fun loadWave(slot: Int) {
        val name = nameOf(slot)
        if (slot < 0 || (name.isEmpty() && slot / 16 == bank)) {
            wave = EMPTY
            return
        }
        waveCache[slot]?.let { if (it.first == name) { wave = it.second; return } }
        val p = withContext(Dispatchers.Default) {
            try { backend.slotPeaks(slot, WAVE_BUCKETS) } catch (e: Throwable) { EMPTY }
        }
        if (p.isNotEmpty()) waveCache[slot] = name to p
        wave = p
    }

    // ---- picos por tramo (pantalla SAMPLE) ----------------------------------------------------

    private val rangeCache = object : LinkedHashMap<String, FloatArray>(32, 0.75f, true) {
        override fun removeEldestEntry(eldest: MutableMap.MutableEntry<String, FloatArray>?) = size > RANGE_CACHE_MAX
    }

    /** Picos en caché de un tramo, o null (no pide nada al núcleo). [stamp] identifica el contenido del sample. */
    fun cachedPeaksRange(stamp: String, slot: Int, from: Int, to: Int, buckets: Int): FloatArray? =
        synchronized(rangeCache) { rangeCache["$stamp|$slot|$from|$to|$buckets"] }

    /** Picos 0..1 de [from, to) en [buckets] bloques, con caché LRU de 32 tramos. Vacío si falla. */
    suspend fun loadPeaksRange(stamp: String, slot: Int, from: Int, to: Int, buckets: Int): FloatArray {
        cachedPeaksRange(stamp, slot, from, to, buckets)?.let { return it }
        val p = withContext(Dispatchers.Default) {
            try { backend.slotPeaksRange(slot, from, to, buckets) } catch (e: Throwable) { EMPTY }
        }
        if (p.isNotEmpty()) synchronized(rangeCache) { rangeCache["$stamp|$slot|$from|$to|$buckets"] = p }
        return p
    }

    // ---- REC IN -------------------------------------------------------------------------------

    /** Medidores L/R (con caída suave) y tiempo de la toma: se leen solo en la fase de dibujo o en composables mínimos. */
    val recLevelL = mutableFloatStateOf(0f)
    val recLevelR = mutableFloatStateOf(0f)
    val recSeconds = mutableFloatStateOf(0f)

    /** Onda de la toma (picos 0..1) pedida con [loadRecPeaks]. */
    var recWave by mutableStateOf(FloatArray(0))
        internal set

    /** Pide la onda de la toma en [buckets] bloques (hilo de fondo). Si falla o llega vacía, conserva la anterior. */
    suspend fun loadRecPeaks(buckets: Int) {
        val p = withContext(Dispatchers.Default) {
            try { backend.recPeaks(buckets) } catch (e: Throwable) { EMPTY }
        }
        if (p.isNotEmpty()) recWave = p
    }

    fun clearRecWave() { if (recWave.isNotEmpty()) recWave = EMPTY }

    // ---- secuenciador ---------------------------------------------------------------------------

    /** Cabezal de la secuencia activa en ticks: se lee solo en la fase de dibujo o en composables mínimos. */
    val seqTick = mutableIntStateOf(0)

    /** Eventos de la secuencia activa (bloques de 7: tick, slot, vel, dur, tune, cutoff, length), cacheados por [seqEventsKey]. */
    var seqEvents by mutableStateOf(IntArray(0))
        internal set

    /** Clave ("secuencia|revision|loopTicks") de lo que hay en [seqEvents]. */
    var seqEventsKey by mutableStateOf("")
        internal set

    /**
     * Pide al núcleo los eventos de todo el loop solo si [seq] cambió de secuencia, de revisión o de longitud desde la
     * última carga (la lectura de 33 ms no los vuelve a pedir). Llamar desde un LaunchedEffect.
     */
    suspend fun loadSeqEvents(seq: SeqInfo) {
        val key = "${seq.current}|${seq.revision}|${seq.loopTicks}"
        if (key == seqEventsKey) return
        val e = withContext(Dispatchers.Default) {
            try { backend.seqEvents(0, seq.loopTicks.coerceAtLeast(seq.barTicks)) } catch (t: Throwable) { null }
        } ?: return
        seqEvents = e
        seqEventsKey = key
    }

    // ---- mixer y FX -----------------------------------------------------------------------------

    /**
     * Medidores (30, ver `mixerMeters`): 16 pads del banco visible, AUX A..D L/R (16..23), PGM L/R (24, 25), MASTER L/R
     * (26, 27), cpu (28, fracción) y fxUsed (29). No es estado de Compose: los Canvas lo leen al dibujar junto con
     * [meterTick] (que es lo que invalida el dibujo, sin recomponer).
     */
    val meters = FloatArray(METER_COUNT)
    val meterTick = mutableIntStateOf(0)

    private var fxChainPending by mutableIntStateOf(-1)
    private var fxSlotPending by mutableIntStateOf(0)
    private var fxSelUntil = 0L

    /** Cadena de FX visible (0..127 pad, 128..135 PGM, 136..139 AUX, 140 MASTER): la del núcleo, o la pedida aquí hasta que se confirme. */
    val fxChain: Int get() = if (fxChainPending >= 0) fxChainPending else core.mixer.sel.chain

    /** Slot activo de la cadena de FX visible (el pedido aquí hasta que el núcleo lo confirme). */
    val fxSlot: Int get() = if (fxChainPending >= 0) fxSlotPending else core.mixer.sel.slot

    /** Elige cadena y slot en el núcleo (y en el LCD del MK2) y los muestra ya, sin esperar la confirmación. */
    fun selectFx(chain: Int, slot: Int) {
        fxChainPending = chain.coerceIn(0, 140)
        fxSlotPending = slot.coerceAtLeast(0)
        fxSelUntil = SystemClock.uptimeMillis() + 800
        cmd { fxSelect(chain, slot) }
    }

    /** Lleva a la página FX con esa cadena y slot (chips de MIXER). */
    fun openFx(chain: Int, slot: Int) {
        selectFx(chain, slot)
        cmd { setMode("fx") }
    }

    /**
     * Pide `mixerMeters(bank)` cada ~50 ms fuera del hilo de UI y publica el resultado en [meters]. Llamar desde un
     * LaunchedEffect de la pantalla MIXER o FX (solo mientras sea visible): ver `MetersEffect`.
     */
    suspend fun pollMeters() {
        while (true) {
            val t0 = SystemClock.uptimeMillis()
            val m = withContext(Dispatchers.Default) {
                try { backend.mixerMeters(bank) } catch (e: Throwable) { null }
            }
            if (m != null && m.size >= METER_COUNT) {
                m.copyInto(meters, 0, 0, METER_COUNT)
            } else {
                meters.fill(0f)
            }
            meterTick.intValue++
            delay((METER_MS - (SystemClock.uptimeMillis() - t0)).coerceAtLeast(1L))
        }
    }

    // ---- lectura periódica ------------------------------------------------------------------

    private class Snap(
        val parsed: ParsedStatus, val counts: IntArray, val countsBank: Int, val names: List<String>?,
        val rotBank: Int = -1, val rotNames: List<String>? = null,
    )

    @Volatile private var polledBank = 0
    @Volatile private var namesBank = -1

    private fun read(tick: Int): Snap {
        val parsed = parseUiStatus(backend.statusJson())
        val b = parsed.ui.bank
        val counts = try { backend.triggerCounts(polledBank) } catch (e: Throwable) { IntArray(0) }
        val cb = polledBank
        polledBank = b
        var nm: List<String>? = null
        if (tick % 30 == 0 || namesBank != b) {
            nm = try { backend.bankNames(b).toList().let { l -> List(16) { l.getOrElse(it) { "" } } } } catch (e: Throwable) { null }
            if (nm != null) namesBank = b
        }
        // Un banco por rotación cada 10 ciclos (los 8 en ~3 s) para la caché de nombres de SEQ EDIT.
        var rb = -1
        var rn: List<String>? = null
        if (tick % 10 == 5) {
            rb = (tick / 10) % 8
            rn = try { backend.bankNames(rb).toList().let { l -> List(16) { l.getOrElse(it) { "" } } } } catch (e: Throwable) { null }
        }
        return Snap(parsed, counts, cb, nm, rb, rn)
    }

    /**
     * Bucle de lectura de ~33 ms. Llamar desde un LaunchedEffect ligado al ciclo de vida (visible).
     * La lectura y el parseo van en Default; los estados de Compose se escriben en el hilo principal.
     */
    suspend fun poll() {
        var tick = 0
        var prevCounts: IntArray? = null
        var prevCountsBank = -1
        var prevLastSlot = -2
        var prevNativeSel = -2
        var prevPalette = -2
        var prevMode: String? = "?"
        var prevTransport = "stopped"
        var prevRecState: String? = null
        val deadline = LongArray(16)
        while (true) {
            val t0 = SystemClock.uptimeMillis()
            val snap = try {
                withContext(Dispatchers.Default) { read(tick) }
            } catch (e: Throwable) {
                Log.w(TAG, "lectura de estado falló: $e")
                null
            }
            if (snap != null) {
                val st = snap.parsed.ui
                core = st
                if (fxChainPending >= 0 &&
                    ((st.mixer.sel.chain == fxChainPending && st.mixer.sel.slot == fxSlotPending) || SystemClock.uptimeMillis() > fxSelUntil)
                ) fxChainPending = -1
                // Un cambio de página (tecla de modo local o MK2) cierra cualquier menú superpuesto.
                val mode = st.page?.mode
                if (mode != prevMode) { prevMode = mode; closeMenus() }
                audio = snap.parsed.audio
                browseCache.observe(snap.parsed.browse)
                browse = snap.parsed.browse // mismo contenido: no invalida
                project = snap.parsed.project
                loopPos.floatValue = snap.parsed.loopPos
                seqTick.intValue = snap.parsed.seqTick
                val rm = snap.parsed.recMeter
                // Subida inmediata, caída suave (~0,86 por lectura).
                recLevelL.floatValue = maxOf(rm.peakL, recLevelL.floatValue * REC_DECAY).let { if (it < 0.002f) 0f else it }
                recLevelR.floatValue = maxOf(rm.peakR, recLevelR.floatValue * REC_DECAY).let { if (it < 0.002f) 0f else it }
                recSeconds.floatValue = rm.seconds
                if (bank != st.bank) bank = st.bank
                snap.names?.let { n ->
                    if (n != names) {
                        // Si cambia el nombre de un pad del banco, su onda cacheada ya no vale.
                        for (i in 0 until 16) if (n[i] != names[i]) waveCache.remove(st.bank * 16 + i)
                        names = n
                    }
                }
                if (snap.rotNames != null && snap.rotBank in 0..7 && allNames[snap.rotBank] != snap.rotNames) {
                    allNames = allNames.toMutableList().also { it[snap.rotBank] = snap.rotNames }
                }
                if (st.nativeSelectedSlot >= 0) {
                    // El núcleo informa el slot seleccionado: se sigue solo cuando cambia (así un toque local no parpadea).
                    if (st.nativeSelectedSlot != prevNativeSel) {
                        prevNativeSel = st.nativeSelectedSlot
                        selectedSlot = st.nativeSelectedSlot
                    }
                } else if (st.lastSlot != prevLastSlot) {
                    prevLastSlot = st.lastSlot
                    if (st.lastSlot >= 0) selectedSlot = st.lastSlot
                }
                if (st.lcdPalette in LcdTheme.entries.indices && st.lcdPalette != prevPalette) {
                    prevPalette = st.lcdPalette
                    val t = LcdTheme.entries[st.lcdPalette]
                    if (t != lcdTheme) applyLcdTheme(t)
                }
                if (prevTransport == "recording" && st.transport != "recording") {
                    waveCache.clear() // una grabación pudo cambiar samples
                    waveVersion++
                }
                prevTransport = st.transport
                val recState = st.recIn?.state
                if (recState == "done" && prevRecState != "done") {
                    waveCache.clear() // una toma nueva sustituyó el sample del pad destino
                    waveVersion++
                }
                prevRecState = recState

                val now = SystemClock.uptimeMillis()
                val c = snap.counts
                val p = prevCounts
                if (c.size == 16 && p != null && prevCountsBank == snap.countsBank && p.size == 16) {
                    for (i in 0 until 16) if (c[i] != p[i]) deadline[i] = now + FLASH_MS
                }
                if (c.size == 16) { prevCounts = c; prevCountsBank = snap.countsBank }
                for (i in 0 until 16) flash[i].value = now < deadline[i] // mismo valor: no invalida
            }
            if (notice.isNotEmpty() && SystemClock.uptimeMillis() > noticeUntil) notice = ""
            tick++
            delay((POLL_MS - (SystemClock.uptimeMillis() - t0)).coerceAtLeast(1L))
        }
    }

    companion object {
        private const val TAG = "MK2"
        const val PREF_LCD = "lcd_theme"
        const val PREF_VEL = "vel_mode"
        const val PREF_WINDOW = "peak_window_ms"
        const val PREF_LOG = "log_touches"
        const val PREF_BROWSE_COLUMNS = "browse_columns"
        val WINDOWS = listOf(0, 5, 10, 15)
        val LEVELS16_TYPES = listOf("vel", "tune", "filter", "decay")
        /** Escalas de 16 LEVELS TUNE: id del núcleo (statusJson().scale) y nombre en el menú. Mismo orden que el núcleo. */
        val SCALES = listOf(
            "chromatic" to "CHROMATIC", "major" to "MAJOR", "minor" to "MINOR", "harmonic_minor" to "HARM MIN",
            "melodic_minor" to "MEL MIN", "dorian" to "DORIAN", "phrygian" to "PHRYGIAN", "lydian" to "LYDIAN",
            "mixolydian" to "MIXOLYD", "locrian" to "LOCRIAN", "penta_major" to "PENTA MAJ", "penta_minor" to "PENTA MIN",
            "blues" to "BLUES", "hirajoshi" to "HIRAJOSHI", "whole_tone" to "WHOLE TONE",
        )
        val ROOT_NAMES = listOf("C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B")
        const val POLL_MS = 33L
        const val METER_COUNT = 30
        const val METER_AUX = 16
        const val METER_PGM = 24
        const val METER_MASTER = 26
        const val METER_CPU = 28
        const val METER_MS = 50L
        const val FLASH_MS = 120L
        const val WAVE_BUCKETS = 128
        const val REC_DECAY = 0.86f
        private const val RANGE_CACHE_MAX = 32
        private val EMPTY = FloatArray(0)
    }
}
