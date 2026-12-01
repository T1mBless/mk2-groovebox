package dev.mk2.groovebox.ui.state

import org.json.JSONArray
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
    /** Índices de slot (0..127) silenciados, de todos los bancos. Vacío si el núcleo no lo informa. */
    val mutedSlots: Set<Int> = emptySet(),
    /** true si el JSON traía `mutedSlots` (para distinguir "ninguno" de "no informado"). */
    val mutedSlotsKnown: Boolean = false,
    /** "auto", "tune", "vol", "focus", "filter", "pitch", "fx", "throw" o "" si no se informa. */
    val stripMode: String = "",
    /** Destino asignado al strip en modo FX ("AUX B TIME"), "" = ninguno. */
    val stripTarget: String = "",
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
    /** Contador de entradas recibidas del MK2 (reposo: un cambio = actividad en el controlador). */
    val inputSeq: Long = 0,
    /** Bloque `machine` (preset del modo MACHINE); null si el núcleo no lo informa. */
    val machine: MachineInfo? = null,
    /** Bloque `sampleEdit` (modo SAMPLE); null si el núcleo no lo informa. */
    val sampleEdit: SampleEditInfo? = null,
    /** Bloque `recIn` (modo REC IN, sin medidores ni tiempo: esos van en [RecMeter]); null si el núcleo no lo informa. */
    val recIn: RecInInfo? = null,
    /** Bloque `seq` (secuenciador, NEXT SEQ y SONG); null si el núcleo no lo informa. El cabezal (`tick`) va aparte: [ParsedStatus.seqTick]. */
    val seq: SeqInfo? = null,
    /** Bloque `mixer` (MIXER y FX); con valores por defecto seguros si el núcleo no lo informa. */
    val mixer: MixerInfo = MixerInfo(),
    /** Bloque `beatfx` (BEAT FX, M7); con valores por defecto seguros si el núcleo no lo informa. */
    val beatFx: BeatFxInfo = BeatFxInfo(),
) {
    /** Slot absoluto del último pad tocado o -1. */
    val lastSlot: Int get() = if (lastPad < 0) -1 else lastBank * 16 + lastPad

    fun isMuted(idx: Int): Boolean = padMutes.getOrElse(idx) { false }

    /** Profundidad de undo para mostrar: la informada o, si no, 1/0 según undoAvailable. */
    val undoShown: Int get() = if (undoDepth >= 0) undoDepth else if (undoAvailable) 1 else 0
}

/**
 * Bloque `machine` de statusJson: [preset] es un id de texto ("clean", "v1226", "lofi8", "custom"...) y [name] el
 * nombre mostrable ("12/26", "CUSTOM"). La cabecera muestra "MACH: <name>" cuando no es CLEAN.
 */
data class MachineInfo(val preset: String = "", val name: String = "") {
    val isClean: Boolean get() = preset.equals("clean", ignoreCase = true) || name.equals("CLEAN", ignoreCase = true)

    val showInHeader: Boolean get() = !isClean && (name.isNotEmpty() || preset.isNotEmpty())

    fun headerText(): String = "MACH: " + name.ifEmpty { preset.uppercase() }
}

/**
 * Bloque `sampleEdit` de statusJson. Con [frames] = 0 el pad no tiene sample. [slices] son los frames de inicio de
 * cada slice; [sel] el slice seleccionado (-1 = ninguno); [chop] es "equal", "trans", "bpm" o "manual"; [amode] "pads" o "new".
 */
@androidx.compose.runtime.Immutable
data class SampleEditInfo(
    val slot: Int = -1,
    val name: String = "",
    val frames: Int = 0,
    val rate: Int = 44100,
    val channels: Int = 1,
    val start: Int = 0,
    val end: Int = 0,
    val slices: List<Int> = emptyList(),
    val sel: Int = -1,
    val cursor: Int = 0,
    val chop: String = "equal",
    val count: Int = 8,
    val sens: Float = 0.5f,
    val bars: Int = 1,
    val bpm: Double = 0.0,
    val zoom: Int = 0,
    val dest: Int = 0,
    val amode: String = "pads",
    val busy: Boolean = false,
    val cropUndo: Boolean = false,
    val applyUndo: Boolean = false,
) {
    val hasSample: Boolean get() = frames > 0
    val durationSec: Double get() = if (rate > 0) frames.toDouble() / rate else 0.0

    /** Fin (frame) del slice [i]: el siguiente inicio o el End de la región. */
    fun sliceEnd(i: Int): Int = if (i + 1 < slices.size) slices[i + 1] else (if (end > 0) end else frames)

    fun sliceDurationSec(i: Int): Double =
        if (i !in slices.indices || rate <= 0) 0.0 else (sliceEnd(i) - slices[i]).coerceAtLeast(0).toDouble() / rate
}

private fun parseSampleEdit(o: JSONObject?): SampleEditInfo? {
    o ?: return null
    val arr = o.optJSONArray("slices")
    val slices = if (arr == null) emptyList() else List(arr.length()) { arr.optInt(it) }
    return SampleEditInfo(
        slot = o.optInt("slot", -1),
        name = o.optString("name"),
        frames = o.optInt("frames").coerceAtLeast(0),
        rate = o.optInt("rate", 44100).coerceAtLeast(1),
        channels = o.optInt("channels", 1).coerceAtLeast(1),
        start = o.optInt("start"),
        end = o.optInt("end"),
        slices = slices,
        sel = o.optInt("sel", -1),
        cursor = o.optInt("cursor"),
        chop = o.optString("chop", "equal").lowercase().ifEmpty { "equal" },
        count = o.optInt("count", 8).coerceAtLeast(1),
        sens = o.optDouble("sens", 0.5).let { if (it.isNaN()) 0.5f else it.toFloat().coerceIn(0f, 1f) },
        bars = o.optInt("bars", 1).coerceAtLeast(1),
        bpm = o.optDouble("bpm", 0.0).let { if (it.isNaN()) 0.0 else it },
        zoom = o.optInt("zoom"),
        dest = o.optInt("dest"),
        amode = o.optString("amode", "pads").lowercase().ifEmpty { "pads" },
        busy = o.optBoolean("busy"),
        cropUndo = o.optBoolean("cropUndo"),
        applyUndo = o.optBoolean("applyUndo"),
    )
}

/** Dispositivo de entrada de audio del bloque `recIn`. [type] llega en texto libre ("mic", "usb", "builtin"...). */
@androidx.compose.runtime.Immutable
data class RecDevice(val id: Int, val name: String, val type: String)

/**
 * Bloque `recIn` de statusJson (REC IN). [state]: idle|armed|recording|processing|done|error; [src]: input|resample;
 * [mode]: now|thresh|sync; [len]: "free"|"0.5"|"1"|"2"|"4"|"8"|"16" (compases). [gain] en dB y [thresh] en dB (si llega
 * un valor positivo se toma como lineal 0..1); [monvol] en dB. [dest] y [lastSlot] son slots absolutos (-1 = ninguno).
 * Los medidores y el tiempo NO están aquí (cambian cada lectura): ver [RecMeter].
 */
@androidx.compose.runtime.Immutable
data class RecInInfo(
    val state: String = "idle",
    val src: String = "input",
    val devices: List<RecDevice> = emptyList(),
    val dev: Int = 0,
    val gain: Double = 0.0,
    val mono: Boolean = false,
    val mode: String = "now",
    val thresh: Double = -24.0,
    val len: String = "free",
    val cin: Boolean = false,
    val mon: Boolean = false,
    val monvol: Double = -12.0,
    val dest: Int = -1,
    val trim: Boolean = false,
    val norm: Boolean = false,
    val maxSeconds: Double = 0.0,
    val permission: Boolean = true,
    val error: String = "",
    val lastSlot: Int = -1,
    val note: String = "",
    val undoAvailable: Boolean = false,
) {
    val armed: Boolean get() = state == "armed"
    val recording: Boolean get() = state == "recording"
    val processing: Boolean get() = state == "processing"
    val done: Boolean get() = state == "done"
    val resample: Boolean get() = src == "resample"

    /** Posición en [devices] del dispositivo elegido: [dev] se toma como id y, si no coincide ninguno, como posición. */
    val deviceIndex: Int
        get() = devices.indexOfFirst { it.id == dev }.takeIf { it >= 0 } ?: dev.coerceIn(0, (devices.size - 1).coerceAtLeast(0))

    val device: RecDevice? get() = if (resample) null else devices.getOrNull(deviceIndex)

    /** Umbral en dB (<= 0). */
    val threshDb: Float
        get() = if (thresh > 0.0) (20.0 * Math.log10(thresh.coerceAtLeast(1e-6))).toFloat() else thresh.toFloat()

    /** Micrófono del propio aparato (el monitor realimentaría con los altavoces). */
    val internalMic: Boolean
        get() = device?.type?.lowercase()?.let { it.contains("mic") || it.contains("builtin") || it.contains("internal") } == true
}

/** Medidores y tiempo de `recIn`: cambian en cada lectura, por eso no forman parte de [UiStatus]. */
data class RecMeter(val peakL: Float = 0f, val peakR: Float = 0f, val seconds: Float = 0f)

private fun JSONObject.optOn(key: String): Boolean = when (val v = opt(key)) {
    is Boolean -> v
    is Number -> v.toDouble() > 0.0
    is String -> v.equals("on", true) || v.equals("true", true) || (v.toDoubleOrNull() ?: 0.0) > 0.0
    else -> false
}

private fun normLen(o: JSONObject): String {
    val v = o.opt("len")
    val d = when (v) {
        is Number -> v.toDouble()
        is String -> v.trim().toDoubleOrNull()
        else -> null
    } ?: return "free"
    return if (d <= 0.0) "free" else if (d == Math.floor(d)) d.toInt().toString() else "0.5"
}

private fun parseRecIn(o: JSONObject?): RecInInfo? {
    o ?: return null
    val arr = o.optJSONArray("devices")
    val devices = ArrayList<RecDevice>()
    if (arr != null) {
        for (i in 0 until arr.length()) {
            val d = arr.optJSONObject(i) ?: continue
            devices += RecDevice(d.optInt("id"), d.optString("name"), d.optString("type"))
        }
    }
    val ch = o.opt("ch")
    val mono = when (ch) {
        is Number -> ch.toInt() == 1
        is String -> ch.trim().lowercase().let { it.startsWith("m") || it == "1" }
        else -> false
    }
    return RecInInfo(
        state = o.optString("state", "idle").lowercase().ifEmpty { "idle" },
        src = o.optString("src", "input").lowercase().ifEmpty { "input" },
        devices = devices,
        dev = o.optInt("dev"),
        gain = o.optDouble("gain", 0.0).let { if (it.isNaN()) 0.0 else it },
        mono = mono,
        mode = o.optString("mode", "now").lowercase().ifEmpty { "now" },
        thresh = o.optDouble("thresh", -24.0).let { if (it.isNaN()) -24.0 else it },
        len = normLen(o),
        cin = o.optOn("cin"),
        mon = o.optOn("mon"),
        monvol = o.optDouble("monvol", -12.0).let { if (it.isNaN()) -12.0 else it },
        dest = o.optInt("dest", -1),
        trim = o.optOn("trim"),
        norm = o.optOn("norm"),
        maxSeconds = o.optDouble("maxSeconds", 0.0).let { if (it.isNaN()) 0.0 else it },
        permission = if (o.has("permission")) o.optBoolean("permission") else true,
        error = o.optString("error"),
        lastSlot = o.optInt("lastSlot", -1),
        note = o.optString("note"),
        undoAvailable = o.optBoolean("undoAvailable"),
    )
}

private fun parseRecMeter(o: JSONObject?): RecMeter {
    o ?: return RecMeter()
    fun f(k: String) = o.optDouble(k, 0.0).let { if (it.isNaN()) 0f else it.toFloat() }
    return RecMeter(f("peakL").coerceIn(0f, 1f), f("peakR").coerceIn(0f, 1f), f("seconds").coerceAtLeast(0f))
}

/** Paso de la song: secuencia (0..15) y repeticiones. */
@androidx.compose.runtime.Immutable
data class SongStep(val seq: Int, val reps: Int)

/**
 * Bloque `seq` de statusJson. Los índices de secuencia son 0..15 (la UI muestra +1). [next] = -1 o igual a [current]
 * significa que no hay ninguna en cola. [revision] cambia cuando cambia el contenido de la secuencia activa: solo
 * entonces se vuelve a pedir `seqEvents`. El cabezal NO está aquí (cambia cada lectura): ver [ParsedStatus.seqTick].
 * [stepPad] es un slot absoluto; [stepGrid] indexa [GRID_LABELS].
 */
@androidx.compose.runtime.Immutable
data class SeqInfo(
    val current: Int = 0,
    val next: Int = -1,
    val used: List<Boolean> = List(16) { false },
    val lengths: List<Int> = List(16) { 0 },
    val names: List<String> = List(16) { "" },
    val ppq: Int = 960,
    val loopTicks: Int = 0,
    val revision: Int = 0,
    val songMode: Boolean = false,
    val songLoop: Boolean = false,
    val song: List<SongStep> = emptyList(),
    val songPos: Int = -1,
    val songRep: Int = 0,
    val stepPad: Int = -1,
    val stepBar: Int = 0,
    val stepGrid: Int = 4,
    val exporting: Boolean = false,
    val exportProgress: Float = 0f,
    val exportPath: String = "",
) {
    val barTicks: Int get() = ppq.coerceAtLeast(1) * 4

    /** Compases del loop de la secuencia activa. */
    val bars: Int get() = if (loopTicks > 0) (loopTicks / barTicks).coerceAtLeast(1) else lengths.getOrElse(current) { 1 }.coerceAtLeast(1)

    val queued: Boolean get() = next in 0..15 && next != current

    fun isUsed(i: Int): Boolean = used.getOrElse(i) { false }

    fun lengthOf(i: Int): Int = lengths.getOrElse(i) { 0 }

    /** Nombre de la secuencia [i] o, si no tiene, "SEQ 03". */
    fun label(i: Int): String = names.getOrElse(i) { "" }.ifEmpty { String.format(java.util.Locale.US, "SEQ %02d", i + 1) }

    /** Ticks de un paso de la rejilla [grid] (índice de [GRID_LABELS]). */
    fun stepTicks(grid: Int): Int = seqStepTicks(ppq, grid)
}

/** Duración en ticks de un paso de cada rejilla: 1/4, 1/4T, 1/8, 1/8T, 1/16, 1/16T, 1/32, 1/32T. */
fun seqStepTicks(ppq: Int, grid: Int): Int {
    val q = ppq.coerceAtLeast(1)
    return when (grid) {
        0 -> q
        1 -> q * 2 / 3
        2 -> q / 2
        3 -> q / 3
        5 -> q / 6
        6 -> q / 8
        7 -> q / 12
        else -> q / 4
    }.coerceAtLeast(1)
}

private fun anyOn(v: Any?): Boolean = when (v) {
    is Boolean -> v
    is Number -> v.toDouble() > 0.0
    is String -> v.equals("true", true) || v == "1"
    else -> false
}

private fun parseSeq(o: JSONObject?): SeqInfo? {
    o ?: return null
    fun <T> list16(a: org.json.JSONArray?, pad: T, f: (Int) -> T): List<T> =
        List(maxOf(16, a?.length() ?: 0)) { if (a != null && it < a.length()) f(it) else pad }
    val usedA = o.optJSONArray("used")
    val lenA = o.optJSONArray("lengths")
    val namA = o.optJSONArray("names")
    val songA = o.optJSONArray("song")
    val song = ArrayList<SongStep>()
    if (songA != null) {
        for (i in 0 until songA.length()) {
            val s = songA.optJSONObject(i) ?: continue
            song += SongStep(s.optInt("seq").coerceIn(0, 15), s.optInt("reps", 1).coerceAtLeast(1))
        }
    }
    return SeqInfo(
        current = o.optInt("current").coerceIn(0, 15),
        next = o.optInt("next", -1),
        used = list16(usedA, false) { anyOn(usedA!!.opt(it)) },
        lengths = list16(lenA, 0) { lenA!!.optInt(it) },
        names = list16(namA, "") { namA!!.optString(it) },
        ppq = o.optInt("ppq", 960).coerceAtLeast(1),
        loopTicks = o.optInt("loopTicks").coerceAtLeast(0),
        revision = o.optInt("revision"),
        songMode = o.optBoolean("songMode"),
        songLoop = o.optBoolean("songLoop"),
        song = song,
        songPos = o.optInt("songPos", -1),
        songRep = o.optInt("songRep"),
        stepPad = o.optInt("stepPad", -1),
        stepBar = o.optInt("stepBar").coerceAtLeast(0),
        stepGrid = o.optInt("stepGrid", 4).coerceIn(0, 7),
        exporting = o.optBoolean("exporting"),
        exportProgress = o.optDouble("exportProgress", 0.0).let { if (it.isNaN()) 0f else it.toFloat().coerceIn(0f, 1f) },
        exportPath = o.optString("exportPath"),
    )
}

/**
 * Canal del mixer (un pad del banco visible): [vol] en dB (-60..+6), [pan] -1..1, envíos [send] A..D 0..1, EQ de
 * 3 bandas ([eqLow]/[eqMid]/[eqHigh] en dB, ±15, y [eqHz] de MID, 200..8000) e [ins] = tipos de los 2 inserts ("off" = vacío).
 */
@androidx.compose.runtime.Immutable
data class MixerChannel(
    val vol: Float = 0f,
    val pan: Float = 0f,
    val send: List<Float> = List(4) { 0f },
    val eqLow: Float = 0f,
    val eqMid: Float = 0f,
    val eqHz: Float = 1000f,
    val eqHigh: Float = 0f,
    val solo: Boolean = false,
    val ins: List<String> = List(2) { "off" },
) {
    /** true si las tres ganancias son 0 dB (el núcleo no procesa el EQ). */
    val eqFlat: Boolean get() = eqLow == 0f && eqMid == 0f && eqHigh == 0f
}

/** Programa (banco) visible: vol en dB y 2 inserts. */
@androidx.compose.runtime.Immutable
data class PgmInfo(val bank: Int = 0, val vol: Float = 0f, val ins: List<String> = List(2) { "off" })

/** AUX A..D: retorno en dB y los 3 slots de su cadena (tipos). */
@androidx.compose.runtime.Immutable
data class AuxInfo(val ret: Float = 0f, val chain: List<String> = List(3) { "off" })

/** MASTER: vol en dB y los 4 slots de su cadena (tipos). */
@androidx.compose.runtime.Immutable
data class MasterInfo(val vol: Float = 0f, val chain: List<String> = List(4) { "off" })

/**
 * Un slot de la cadena con foco. [p] normalizados 0..1; [pn] nombres y [pv] textos de los 4 parámetros tal como los
 * da el núcleo; [steps] > 0 = parámetro escalonado de N valores; [pl] etiquetas de todos los pasos de cada escalonado.
 */
@androidx.compose.runtime.Immutable
data class FxSlotInfo(
    val type: String = "off",
    val name: String = "OFF",
    val p: List<Float> = List(4) { 0.5f },
    val pn: List<String> = List(4) { "" },
    val pv: List<String> = List(4) { "" },
    val steps: List<Int> = List(4) { 0 },
    val pl: List<List<String>> = List(4) { emptyList() },
    val mix: Float = 1f,
)

/** Cadena con foco en la página FX: [chain] (0..127 pad, 128..135 PGM, 136..139 AUX, 140 MASTER), [slot] activo, [label] y todos sus slots. */
@androidx.compose.runtime.Immutable
data class FxSelInfo(
    val chain: Int = 136,
    val slot: Int = 0,
    val label: String = "AUX A",
    val slots: List<FxSlotInfo> = List(3) { FxSlotInfo() },
    /** dB del destino (vol pad / vol pgm / retorno aux / vol master); NaN = el núcleo no lo manda. */
    val vol: Float = Float.NaN,
) {
    fun current(): FxSlotInfo = slots.getOrElse(slot) { FxSlotInfo() }
}

/** Bloque `mixer` de statusJson (M6.1): 16 canales del banco visible, PGM, 4 AUX, MASTER y la cadena con foco. */
@androidx.compose.runtime.Immutable
data class MixerInfo(
    val anySolo: Boolean = false,
    val fxUsed: Int = 0,
    val fxMax: Int = 24,
    val ch: List<MixerChannel> = List(16) { MixerChannel() },
    val pgm: PgmInfo = PgmInfo(),
    val aux: List<AuxInfo> = List(4) { AuxInfo() },
    val master: MasterInfo = MasterInfo(),
    val sel: FxSelInfo = FxSelInfo(),
) {
    fun channel(i: Int): MixerChannel = ch.getOrElse(i) { MixerChannel() }
    fun auxAt(i: Int): AuxInfo = aux.getOrElse(i) { AuxInfo() }
}

private fun parseMixer(o: JSONObject?): MixerInfo {
    o ?: return MixerInfo()
    fun JSONObject.f(k: String, d: Double): Float = optDouble(k, d).let { if (it.isNaN()) d.toFloat() else it.toFloat() }
    fun JSONArray?.fl(i: Int, d: Double): Float = (this?.optDouble(i, d)?.takeUnless { it.isNaN() } ?: d).toFloat()
    fun JSONArray?.types(n: Int): List<String> = List(n) { i -> this?.optString(i, "off").orEmpty().lowercase().ifEmpty { "off" } }
    val chA = o.optJSONArray("ch")
    val ch = List(16) { i ->
        val c = chA?.optJSONObject(i)
        if (c == null) MixerChannel() else {
            val sA = c.optJSONArray("s")
            val eA = c.optJSONArray("eq")
            MixerChannel(
                vol = c.f("vol", 0.0).coerceIn(-60f, 6f),
                pan = c.f("pan", 0.0).coerceIn(-1f, 1f),
                send = List(4) { k -> sA.fl(k, 0.0).coerceIn(0f, 1f) },
                eqLow = eA.fl(0, 0.0).coerceIn(-15f, 15f),
                eqMid = eA.fl(1, 0.0).coerceIn(-15f, 15f),
                eqHz = eA.fl(2, 1000.0).coerceIn(200f, 8000f),
                eqHigh = eA.fl(3, 0.0).coerceIn(-15f, 15f),
                solo = c.optBoolean("solo"),
                ins = c.optJSONArray("ins").types(2),
            )
        }
    }
    val pg = o.optJSONObject("pgm")
    val pgm = if (pg == null) PgmInfo() else PgmInfo(
        bank = pg.optInt("bank", 0).coerceIn(0, 7), vol = pg.f("vol", 0.0).coerceIn(-60f, 6f), ins = pg.optJSONArray("ins").types(2),
    )
    val auxA = o.optJSONArray("aux")
    val aux = List(4) { a ->
        val x = auxA?.optJSONObject(a)
        if (x == null) AuxInfo() else AuxInfo(ret = x.f("ret", 0.0).coerceIn(-60f, 6f), chain = x.optJSONArray("chain").types(3))
    }
    val ms = o.optJSONObject("master")
    val master = if (ms == null) MasterInfo() else MasterInfo(vol = ms.f("vol", 0.0).coerceIn(-60f, 6f), chain = ms.optJSONArray("chain").types(4))
    val se = o.optJSONObject("sel")
    val sel = if (se == null) FxSelInfo() else {
        val sl = se.optJSONArray("slots")
        val slots = List(sl?.length() ?: 0) { k ->
            val f = sl?.optJSONObject(k) ?: JSONObject()
            val pA = f.optJSONArray("p")
            val nA = f.optJSONArray("pn")
            val vA = f.optJSONArray("pv")
            val stA = f.optJSONArray("steps")
            val plA = f.optJSONArray("pl")
            val type = f.optString("type", "off").lowercase().ifEmpty { "off" }
            FxSlotInfo(
                type = type,
                name = f.optString("name").ifEmpty { type.uppercase() },
                p = List(4) { i -> pA.fl(i, 0.5).coerceIn(0f, 1f) },
                pn = List(4) { i -> nA?.optString(i).orEmpty() },
                pv = List(4) { i -> vA?.optString(i).orEmpty() },
                steps = List(4) { i -> (stA?.optInt(i, 0) ?: 0).coerceAtLeast(0) },
                pl = List(4) { i -> plA?.optJSONArray(i)?.let { a -> List(a.length()) { n -> a.optString(n) } } ?: emptyList() },
                mix = f.f("mix", 1.0).coerceIn(0f, 1f),
            )
        }
        val chain = se.optInt("chain", 136).coerceIn(0, 140)
        FxSelInfo(
            chain = chain,
            slot = se.optInt("slot", 0).coerceAtLeast(0),
            label = se.optString("label"),
            slots = slots.ifEmpty { List(chainSlotCount(chain)) { FxSlotInfo() } },
            vol = if (se.isNull("vol")) Float.NaN else se.optDouble("vol", Double.NaN).let { if (it.isNaN()) Float.NaN else it.toFloat().coerceIn(-60f, 6f) },
        )
    }
    return MixerInfo(
        anySolo = o.optBoolean("anySolo"),
        fxUsed = o.optInt("fxUsed", 0).coerceAtLeast(0),
        fxMax = o.optInt("fxMax", 24).coerceAtLeast(1),
        ch = ch, pgm = pgm, aux = aux, master = master, sel = sel,
    )
}

/**
 * Un pad de BEAT FX: [id] ("rep8"), [name] corto del LCD ("RPT 1/8") y [fam] 0..8 (OFF, REPEAT, TIEMPO, GATE, CHOP, FILTRO,
 * ECHO, LO-FI, LOOP). Los pads vacíos de la página 2 llegan como id "none", name "-".
 */
@androidx.compose.runtime.Immutable
data class BeatFxPad(val id: String, val name: String, val fam: Int)

/** Los 16 pads de BEAT FX según el contrato M7 §2 (el pad 1 es el índice 0). */
object BeatFxDefaults {
    val pads: List<BeatFxPad> = listOf(
        BeatFxPad("off", "OFF", 0), BeatFxPad("rep4", "RPT 1/4", 1), BeatFxPad("rep8", "RPT 1/8", 1),
        BeatFxPad("rep16", "RPT 1/16", 1), BeatFxPad("rep32", "RPT 1/32", 1), BeatFxPad("rep16t", "RPT 16T", 1),
        BeatFxPad("rev", "REVERSE", 2), BeatFxPad("tstop", "TAPESTP", 2), BeatFxPad("half", "HALF", 2),
        BeatFxPad("scr", "SCRATCH", 2), BeatFxPad("gate8", "GATE 8", 3), BeatFxPad("gate16", "GATE16", 3),
        BeatFxPad("chop", "CHOP", 4), BeatFxPad("djflt", "DJ FILT", 5), BeatFxPad("echo", "ECHOOUT", 6),
        BeatFxPad("crush", "LO-FI", 7),
    )

    /** Página 2 (SHIFT en el MK2): OFF, LOOPER (familia 8) y 14 pads vacíos. */
    val pads2: List<BeatFxPad> = List(16) { i ->
        when (i) {
            0 -> BeatFxPad("off", "OFF", 0)
            1 -> BeatFxPad("looper", "LOOPER", 8)
            else -> BeatFxPad("none", "-", 0)
        }
    }
    val QUANT_LABELS = listOf("OFF", "1/16", "1/8", "1/4", "BAR")

    /** Longitud del LOOPER (índice 0..4). */
    val LEN_LABELS = listOf("1/16", "1/8", "1/4", "1/2", "BAR")

    /** Id de efecto del LOOPER en `active` / `pending`. */
    const val LOOPER_ID = 16

    /**
     * Velocidad del LOOPER (-2..+2) para la posición x (0..1) de la tira; misma curva que `looperSpeed` del núcleo:
     * x <= 0,24: -2 + 2x/0,24; 0,24..0,26: 0; 0,26..0,5: (x-0,26)/0,24 (1x en el centro); > 0,5: 1 + 2(x-0,5).
     */
    fun looperSpeed(x: Float): Float {
        val t = x.coerceIn(0f, 1f)
        return when {
            t <= 0.24f -> -2f + 2f * t / 0.24f
            t < 0.26f -> 0f
            t <= 0.5f -> (t - 0.26f) / 0.24f
            else -> 1f + 2f * (t - 0.5f)
        }
    }
}

/**
 * Bloque `beatfx` de statusJson. [active] y [pending] son ids de efecto 0..16 (-1 = ninguno; en la página 1 el id es el
 * pad; 16 = LOOPER); [held] los pads mantenidos (0..15 página 1, 16..31 página 2 = pad + 16); [quant] 0 OFF, 1 1/16, 2 1/8,
 * 3 1/4, 4 BAR; [wet] 0..1; [ctlLabel] lo que controla la tira; [page] la página que muestra el MK2 (2 con SHIFT); [len] y
 * [lenLabels] la longitud del LOOPER; [pads2] los pads de la página 2.
 */
@androidx.compose.runtime.Immutable
data class BeatFxInfo(
    val active: Int = -1,
    val pending: Int = -1,
    val held: Set<Int> = emptySet(),
    val quant: Int = 1,
    val latch: Boolean = false,
    val wet: Float = 1f,
    val pads: List<BeatFxPad> = BeatFxDefaults.pads,
    val ctlLabel: String = "WET",
    val page: Int = 1,
    val len: Int = 2,
    val lenLabels: List<String> = BeatFxDefaults.LEN_LABELS,
    val pads2: List<BeatFxPad> = BeatFxDefaults.pads2,
) {
    fun pad(i: Int): BeatFxPad = pads.getOrElse(i) { BeatFxDefaults.pads[i.coerceIn(0, 15)] }
    fun pad2(i: Int): BeatFxPad = pads2.getOrElse(i) { BeatFxDefaults.pads2[i.coerceIn(0, 15)] }

    /** Nombre del efecto de id [id] (0..16) o "-". */
    fun effectName(id: Int): String = when (id) {
        in 0..15 -> pad(id).name
        BeatFxDefaults.LOOPER_ID -> pads2[1].name
        else -> "-"
    }

    /** Nombre del efecto activo o "-". */
    val activeName: String get() = effectName(active)

    /** El LOOPER suena o espera su arranque: se muestran la longitud y la tira SPEED. */
    val looperOn: Boolean get() = active == BeatFxDefaults.LOOPER_ID || pending == BeatFxDefaults.LOOPER_ID
}

private fun parseBeatFx(o: JSONObject?): BeatFxInfo {
    o ?: return BeatFxInfo()
    val arr = o.optJSONArray("pads")
    val pads = List(16) { i ->
        val d = BeatFxDefaults.pads[i]
        val p = arr?.optJSONObject(i)
        if (p == null) d else BeatFxPad(
            id = p.optString("id", d.id).ifEmpty { d.id },
            name = p.optString("name", d.name).ifEmpty { d.name },
            fam = p.optInt("fam", d.fam).coerceIn(0, 8),
        )
    }
    val arr2 = o.optJSONArray("pads2")
    val pads2 = List(16) { i ->
        val d = BeatFxDefaults.pads2[i]
        val p = arr2?.optJSONObject(i)
        if (p == null) d else BeatFxPad(
            id = p.optString("id", d.id).ifEmpty { d.id },
            name = p.optString("name", d.name).ifEmpty { d.name },
            fam = p.optInt("fam", d.fam).coerceIn(0, 8),
        )
    }
    val lA = o.optJSONArray("lenLabels")
    val lenLabels = if (lA == null || lA.length() == 0) BeatFxDefaults.LEN_LABELS else List(lA.length()) { lA.optString(it) }
    val hA = o.optJSONArray("held")
    val wet = o.optDouble("wet", 1.0).let { if (it.isNaN()) 1.0 else if (it > 1.5) it / 100.0 else it }
    return BeatFxInfo(
        active = o.optInt("active", -1).let { if (it in 0..16) it else -1 },
        pending = o.optInt("pending", -1).let { if (it in 0..16) it else -1 },
        held = if (hA == null) emptySet() else (0 until hA.length()).map { hA.optInt(it, -1) }.filter { it in 0..31 }.toSet(),
        quant = o.optInt("quant", 1).coerceIn(0, 4),
        latch = o.optBoolean("latch"),
        wet = wet.toFloat().coerceIn(0f, 1f),
        pads = pads,
        ctlLabel = o.optString("ctlLabel", "WET").ifEmpty { "WET" },
        page = o.optInt("page", 1).let { if (it == 2) 2 else 1 },
        len = o.optInt("len", 2).coerceIn(0, lenLabels.size - 1),
        lenLabels = lenLabels,
        pads2 = pads2,
    )
}

/** Slots de una cadena (contrato M6.1 §2): pad y programa 2, AUX 3, MASTER 4. */
fun chainSlotCount(chain: Int): Int = when { chain < 136 -> 2; chain < 140 -> 3; else -> 4 }

private fun parseMachine(m: JSONObject?): MachineInfo? =
    if (m == null) null else MachineInfo(preset = m.optString("preset"), name = m.optString("name"))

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

/** Entrada de la ventana del browser (archivo, carpeta o proyecto). */
@androidx.compose.runtime.Immutable
data class BrowseEntry(val name: String, val isDir: Boolean, val isProject: Boolean, val size: Long)

/**
 * Bloque `browse` de statusJson. [entries] es una ventana de la lista filtrada: la entrada i es el índice
 * `offset + i` en las llamadas browse*; [sel] y [total] son índices/recuentos de la lista completa.
 */
@androidx.compose.runtime.Immutable
data class BrowseState(
    val available: Boolean = false,
    val root: Int = 0,
    val rootName: String = "",
    val roots: List<String> = emptyList(),
    val path: List<String> = emptyList(),
    val entries: List<BrowseEntry> = emptyList(),
    val offset: Int = 0,
    val sel: Int = 0,
    val total: Int = 0,
    val filter: String = "",
    val busy: Boolean = false,
    val preview: Boolean = true,
    val error: String = "",
) {
    /** Entrada seleccionada si está dentro de la ventana. */
    val selected: BrowseEntry? get() = entries.getOrNull(sel - offset)

    /** Archivo de audio seleccionado (ni carpeta ni proyecto): se puede cargar en un pad. */
    val selectedIsAudio: Boolean get() = selected?.let { !it.isDir && !it.isProject } == true

    /** Cambia al entrar en otra carpeta, raíz o filtro (la lista se vuelve a empezar). */
    val listingKey: String get() = "$root|${path.joinToString("/")}|$filter"
}

/** Bloque `project` de statusJson. */
@androidx.compose.runtime.Immutable
data class ProjectState(val name: String = "", val dirty: Boolean = false)

class ParsedStatus(
    val ui: UiStatus,
    val audio: AudioInfo,
    val loopPos: Float,
    val browse: BrowseState = BrowseState(),
    val project: ProjectState = ProjectState(),
    val recMeter: RecMeter = RecMeter(),
    /** Cabezal (ticks) de `seq.tick`: cambia en cada lectura, por eso no forma parte de [SeqInfo]. */
    val seqTick: Int = 0,
)

private fun parseBrowse(b: JSONObject?): BrowseState {
    b ?: return BrowseState()
    val arr = b.optJSONArray("entries")
    val entries = ArrayList<BrowseEntry>(arr?.length() ?: 0)
    if (arr != null) {
        for (i in 0 until arr.length()) {
            val e = arr.optJSONObject(i) ?: continue
            entries += BrowseEntry(
                name = e.optString("name"),
                isDir = e.optBoolean("isDir"),
                isProject = e.optBoolean("isProject"),
                size = e.optLong("size"),
            )
        }
    }
    return BrowseState(
        available = b.optBoolean("available"),
        root = b.optInt("root"),
        rootName = b.optString("rootName"),
        roots = parseStrings(b.optJSONArray("roots")),
        path = parseStrings(b.optJSONArray("path")),
        entries = entries,
        offset = b.optInt("offset").coerceAtLeast(0),
        sel = b.optInt("sel").coerceAtLeast(0),
        total = b.optInt("total").coerceAtLeast(0),
        filter = b.optString("filter"),
        busy = b.optBoolean("busy"),
        preview = b.optBoolean("preview", true),
        error = b.optString("error"),
    )
}

private fun parseProject(p: JSONObject?): ProjectState =
    if (p == null) ProjectState() else ProjectState(p.optString("name"), p.optBoolean("dirty"))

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
            mutedSlots = o.optJSONArray("mutedSlots")?.let { a -> (0 until a.length()).map { a.optInt(it, -1) }.filter { it >= 0 }.toSet() } ?: emptySet(),
            mutedSlotsKnown = o.has("mutedSlots"),
            stripMode = o.optString("stripMode"),
            stripTarget = o.optString("stripTarget"),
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
            inputSeq = o.optLong("inputSeq", 0),
            machine = parseMachine(o.optJSONObject("machine")),
            sampleEdit = parseSampleEdit(o.optJSONObject("sampleEdit")),
            recIn = parseRecIn(o.optJSONObject("recIn")),
            seq = parseSeq(o.optJSONObject("seq")),
            mixer = parseMixer(o.optJSONObject("mixer")),
            beatFx = parseBeatFx(o.optJSONObject("beatfx")),
        ),
        AudioInfo(
            sampleRate = a?.optInt("sampleRate") ?: 0,
            latencyMs = a?.optDouble("latencyMs", 0.0)?.takeUnless { it.isNaN() } ?: 0.0,
            cpu = o.optInt("cpu"),
            midiConnected = m?.optBoolean("connected") ?: false,
        ),
        o.optDouble("loopPos", 0.0).let { if (it.isNaN()) 0f else it.toFloat() },
        parseBrowse(o.optJSONObject("browse")),
        parseProject(o.optJSONObject("project")),
        parseRecMeter(o.optJSONObject("recIn")),
        o.optJSONObject("seq")?.optInt("tick")?.coerceAtLeast(0) ?: 0,
    )
} catch (e: Exception) {
    ParsedStatus(UiStatus(), AudioInfo(), 0f)
}

fun UiStatus.swingText(): String = if (swing < 0) "--" else "${swing.roundToInt()}%"
