package dev.mk2.groovebox.ui.state

import org.json.JSONObject
import kotlin.math.roundToInt

/** Estado del motor para la UI (copia defensiva de statusJson; cualquier campo puede faltar). */
data class UiStatus(
    val initialized: Boolean = false,
    /** "stopped", "countin", "playing" o "recording". */
    val transport: String = "stopped",
    val recordArmed: Boolean = false,
    val countInBeat: Int = 0,
    val bpm: Double = 90.0,
    val bar: Int = 1,
    val beat: Int = 1,
    val loopBars: Int = 2,
    val bank: Int = 0,
    /** Índice del pad dentro del banco (0..15) o -1. */
    val lastPad: Int = -1,
    val lastBank: Int = 0,
    val lastName: String = "",
    val lastVel: Int = 0,
    val fullLevel: Boolean = false,
    val repeat: Boolean = false,
    val repeatGrid: Int = 4,
    val quantize: Boolean = false,
    val quantizeGrid: Int = 4,
    /** Swing en %, o -1 si el motor no lo informa. */
    val swing: Double = -1.0,
    /** "off", "rec" u "on". */
    val clickMode: String = "off",
    val message: String = "",
    val erase: Boolean = false,
    val undoAvailable: Boolean = false,
    /** Página del modo actual; null si el nativo es antiguo y no la informa. */
    val page: PageState? = null,
    /** Slot seleccionado según el núcleo (selectedSlot) o -1 si no lo informa. */
    val nativeSelectedSlot: Int = -1,
    /** Mute de los 16 pads del banco actual (vacío si no se informa). */
    val padMutes: List<Boolean> = emptyList(),
    /** "tune", "vol", "focus" o "" si no se informa. */
    val stripMode: String = "",
    val levels16: Boolean = false,
    /** "vel", "tune", "filter" o "decay" (tipo de 16 LEVELS). */
    val levels16Type: String = "vel",
    /** Id de la escala de 16 LEVELS TUNE ("chromatic", "dorian"...; ver SCALES en Mk2Ui). */
    val scale: String = "chromatic",
    /** Tónica 0..11 = C..B. */
    val root: Int = 0,
    /** Octava -2..+2. */
    val oct: Int = 0,
    /** Etiquetas de los 16 pads ("D3", "E3"...) con 16 LEVELS en TUNE; vacío si no aplica. */
    val levels16Labels: List<String> = emptyList(),
    /** Niveles de undo disponibles, o -1 si el núcleo no lo informa. */
    val undoDepth: Int = -1,
    val redoDepth: Int = 0,
    val redoAvailable: Boolean = false,
    /** 0 verde, 1 ámbar, 2 azul, -1 si no se informa. */
    val lcdPalette: Int = -1,
) {
    /** Slot absoluto del último pad tocado o -1. */
    val lastSlot: Int get() = if (lastPad < 0) -1 else lastBank * 16 + lastPad

    fun isMuted(idx: Int): Boolean = padMutes.getOrElse(idx) { false }

    /** Profundidad de undo para mostrar: la informada o, si no, 1/0 según undoAvailable. */
    val undoShown: Int get() = if (undoDepth >= 0) undoDepth else if (undoAvailable) 1 else 0
}

/** Campo de una página (Tempo, Start...). [value] llega ya formateado por el núcleo. */
data class PageField(val id: String, val label: String, val value: String, val editable: Boolean = true)

/** Página del modo actual, que vive en el núcleo (el MK2 y la tablet la comparten). */
data class PageState(
    val mode: String,
    val title: String,
    val focus: Int = 0,
    /** El usuario mantiene MODE en el MK2: la tablet muestra el mapa de modos. */
    val modeMenu: Boolean = false,
    val fields: List<PageField> = emptyList(),
    val message: String = "",
) {
    fun indexOf(id: String): Int = fields.indexOfFirst { it.id.equals(id, ignoreCase = true) }
    fun field(id: String): PageField? = fields.getOrNull(indexOf(id))
}

private fun parsePage(p: JSONObject?): PageState? {
    p ?: return null
    val arr = p.optJSONArray("fields")
    val fields = ArrayList<PageField>()
    if (arr != null) {
        for (i in 0 until arr.length()) {
            val f = arr.optJSONObject(i) ?: continue
            fields += PageField(
                id = f.optString("id"),
                label = f.optString("label"),
                value = f.optString("value"),
                editable = f.optBoolean("editable", true),
            )
        }
    }
    return PageState(
        mode = p.optString("mode", "main"),
        title = p.optString("title"),
        focus = p.optInt("focus", 0),
        modeMenu = p.optBoolean("modeMenu"),
        fields = fields,
        message = p.optString("message"),
    )
}

private fun parseBooleans(a: org.json.JSONArray?): List<Boolean> =
    if (a == null) emptyList() else List(a.length()) { a.optBoolean(it) }

private fun parseStrings(a: org.json.JSONArray?): List<String> =
    if (a == null) emptyList() else List(a.length()) { a.optString(it) }

/** Datos que solo usa la cabecera (cambian por separado: CPU y latencia no recomponen el LCD). */
data class AudioInfo(
    val sampleRate: Int = 0,
    val latencyMs: Double = 0.0,
    val cpu: Int = 0,
    val midiConnected: Boolean = false,
)

class ParsedStatus(val ui: UiStatus, val audio: AudioInfo, val loopPos: Float)

val GRID_LABELS = listOf("1/4", "1/4T", "1/8", "1/8T", "1/16", "1/16T", "1/32", "1/32T")

fun gridLabel(i: Int) = GRID_LABELS.getOrElse(i) { "1/16" }

private fun normTransport(s: String) = when (s.lowercase()) {
    "playing", "play" -> "playing"
    "recording", "rec" -> "recording"
    "countin", "count", "count-in" -> "countin"
    else -> "stopped"
}

fun parseUiStatus(json: String): ParsedStatus = try {
    val o = JSONObject(json)
    val a = o.optJSONObject("audio")
    val m = o.optJSONObject("midi")
    val swingRaw = if (o.has("swing")) o.optDouble("swing", -1.0) else -1.0
    val swing = when {
        swingRaw.isNaN() || swingRaw < 0 -> -1.0
        swingRaw <= 1.0 -> swingRaw * 100.0 // fracción 0..1
        else -> swingRaw
    }
    ParsedStatus(
        UiStatus(
            initialized = o.optBoolean("initialized", true),
            transport = normTransport(o.optString("transport", "stopped")),
            recordArmed = o.optBoolean("recordArmed"),
            countInBeat = o.optInt("countInBeat"),
            bpm = o.optDouble("bpm", 90.0),
            bar = o.optInt("bar", 1),
            beat = o.optInt("beat", 1),
            loopBars = o.optInt("loopBars", 2),
            bank = o.optInt("bank").coerceIn(0, 7),
            lastPad = o.optInt("lastPad", -1),
            lastBank = o.optInt("lastBank").coerceIn(0, 7),
            lastName = o.optString("lastName"),
            lastVel = o.optInt("lastVel"),
            fullLevel = o.optBoolean("fullLevel"),
            repeat = o.optBoolean("repeat"),
            repeatGrid = o.optInt("repeatGrid", 4),
            quantize = o.optBoolean("quantize"),
            quantizeGrid = o.optInt("quantizeGrid", 4),
            swing = swing,
            clickMode = o.optString("clickMode", "off"),
            message = o.optString("message"),
            erase = o.optBoolean("erase"),
            undoAvailable = o.optBoolean("undoAvailable"),
            page = parsePage(o.optJSONObject("page")),
            nativeSelectedSlot = o.optInt("selectedSlot", -1),
            padMutes = parseBooleans(o.optJSONArray("padMutes")),
            stripMode = o.optString("stripMode"),
            levels16 = o.optBoolean("levels16"),
            levels16Type = o.optString("levels16Type", "vel").lowercase().ifEmpty { "vel" },
            scale = o.optString("scale", "chromatic").lowercase().ifEmpty { "chromatic" },
            root = o.optInt("root", 0).coerceIn(0, 11),
            oct = o.optInt("oct", 0).coerceIn(-2, 2),
            levels16Labels = parseStrings(o.optJSONArray("levels16Labels")),
            undoDepth = if (o.has("undoDepth")) o.optInt("undoDepth", 0).coerceAtLeast(0) else -1,
            redoDepth = o.optInt("redoDepth", 0).coerceAtLeast(0),
            redoAvailable = o.optBoolean("redoAvailable"),
            lcdPalette = o.optInt("lcdPalette", -1),
        ),
        AudioInfo(
            sampleRate = a?.optInt("sampleRate") ?: 0,
            latencyMs = a?.optDouble("latencyMs", 0.0)?.takeUnless { it.isNaN() } ?: 0.0,
            cpu = o.optInt("cpu"),
            midiConnected = m?.optBoolean("connected") ?: false,
        ),
        o.optDouble("loopPos", 0.0).let { if (it.isNaN()) 0f else it.toFloat() },
    )
} catch (e: Exception) {
    ParsedStatus(UiStatus(), AudioInfo(), 0f)
}

fun UiStatus.swingText(): String = if (swing < 0) "--" else "${swing.roundToInt()}%"
