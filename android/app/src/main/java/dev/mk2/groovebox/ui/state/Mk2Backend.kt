package dev.mk2.groovebox.ui.state

import dev.mk2.groovebox.NativeBridge

/** Lo que la UI necesita del motor. Existe para que las previews usen datos falsos sin cargar el nativo. */
interface Mk2Backend {
    fun statusJson(): String
    fun triggerCounts(bank: Int): IntArray
    fun bankNames(bank: Int): Array<String>
    fun slotPeaks(slot: Int, buckets: Int): FloatArray
    fun padDown(slot: Int, velocity: Int)
    fun padUp(slot: Int)
    fun play()
    fun stop()
    fun toggleRecord()
    fun playFromStart()
    fun toggleFullLevel()
    fun setNoteRepeat(active: Boolean, grid: Int)
    fun tapTempo()
    fun setQuantize(on: Boolean, grid: Int)
    fun setLengthBars(bars: Int)
    fun setSwing(percent: Float)
    fun setClickMode(mode: Int)
    fun undo()
    fun redo()
    fun clearSequence()
    fun toggleLevels16()
    fun setLevels16Type(type: String)
    fun setScale(id: String)
    fun setRoot(root: Int)
    fun setOct(oct: Int)
    fun setErase(held: Boolean)
    fun setBank(bank: Int)
    fun setBpm(bpm: Double)
    fun setMode(mode: String)
    fun focusField(index: Int)
    fun adjustField(index: Int, delta: Int, fine: Boolean)
    fun fieldDefault(index: Int)
    fun pressEnter()
    fun toggleSlotMute(slot: Int)
    fun setLcdPalette(palette: Int)
    fun selectSlot(slot: Int)

    // Browser y proyectos (los índices son de la lista filtrada: offset + posición en la ventana).
    fun browseSetRoot(index: Int)
    fun browseOpen(index: Int)
    fun browseUp()
    fun browseSelect(index: Int)
    fun browseLoadToSlot(index: Int, slot: Int)
    fun browseSetFilter(text: String)
    fun browsePreviewEnabled(enabled: Boolean)
    /** Devuelve el nombre con el que se guardó ("" = el actual o PROJ_001...). */
    fun saveProject(name: String): String
    fun loadProject(id: String)
    /** Elementos "id\u001Fname". */
    fun listProjects(): Array<String>
    fun flushAutosave()
    fun libraryRefresh()
}

/** Implementación real: delega en [NativeBridge]. */
object NativeBackend : Mk2Backend {
    override fun statusJson() = NativeBridge.statusJson()
    override fun triggerCounts(bank: Int) = NativeBridge.triggerCounts(bank)
    override fun bankNames(bank: Int) = NativeBridge.bankNames(bank)
    override fun slotPeaks(slot: Int, buckets: Int) = NativeBridge.slotPeaks(slot, buckets)
    override fun padDown(slot: Int, velocity: Int) = NativeBridge.padDown(slot, velocity)
    override fun padUp(slot: Int) = NativeBridge.padUp(slot)
    override fun play() = NativeBridge.play()
    override fun stop() = NativeBridge.stop()
    override fun toggleRecord() = NativeBridge.toggleRecord()
    override fun playFromStart() = NativeBridge.playFromStart()
    override fun toggleFullLevel() = NativeBridge.toggleFullLevel()
    override fun setNoteRepeat(active: Boolean, grid: Int) = NativeBridge.setNoteRepeat(active, grid)
    override fun tapTempo() = NativeBridge.tapTempo()
    override fun setBank(bank: Int) = NativeBridge.setBank(bank)
    override fun setQuantize(on: Boolean, grid: Int) = NativeBridge.setQuantize(on, grid)
    override fun setLengthBars(bars: Int) = NativeBridge.setLengthBars(bars)
    override fun setSwing(percent: Float) = NativeBridge.setSwing(percent)
    override fun setClickMode(mode: Int) = NativeBridge.setClickMode(mode)
    override fun undo() = NativeBridge.undo()
    override fun redo() = NativeBridge.redo()
    override fun clearSequence() = NativeBridge.clearSequence()
    override fun toggleLevels16() = NativeBridge.toggleLevels16()
    override fun setLevels16Type(type: String) = NativeBridge.setLevels16Type(type)
    override fun setScale(id: String) = NativeBridge.setScale(id)
    override fun setRoot(root: Int) = NativeBridge.setRoot(root)
    override fun setOct(oct: Int) = NativeBridge.setOct(oct)
    override fun setErase(held: Boolean) = NativeBridge.setErase(held)
    override fun setBpm(bpm: Double) = NativeBridge.setBpm(bpm)
    override fun setMode(mode: String) = NativeBridge.setMode(mode)
    override fun focusField(index: Int) = NativeBridge.focusField(index)
    override fun adjustField(index: Int, delta: Int, fine: Boolean) = NativeBridge.adjustField(index, delta, fine)
    override fun fieldDefault(index: Int) = NativeBridge.fieldDefault(index)
    override fun pressEnter() = NativeBridge.pressEnter()
    override fun toggleSlotMute(slot: Int) = NativeBridge.toggleSlotMute(slot)
    override fun setLcdPalette(palette: Int) = NativeBridge.setLcdPalette(palette)
    override fun selectSlot(slot: Int) = NativeBridge.selectSlot(slot)
    override fun browseSetRoot(index: Int) = NativeBridge.browseSetRoot(index)
    override fun browseOpen(index: Int) = NativeBridge.browseOpen(index)
    override fun browseUp() = NativeBridge.browseUp()
    override fun browseSelect(index: Int) = NativeBridge.browseSelect(index)
    override fun browseLoadToSlot(index: Int, slot: Int) = NativeBridge.browseLoadToSlot(index, slot)
    override fun browseSetFilter(text: String) = NativeBridge.browseSetFilter(text)
    override fun browsePreviewEnabled(enabled: Boolean) = NativeBridge.browsePreviewEnabled(enabled)
    override fun saveProject(name: String) = NativeBridge.saveProject(name)
    override fun loadProject(id: String) = NativeBridge.loadProject(id)
    override fun listProjects() = NativeBridge.listProjects()
    override fun flushAutosave() = NativeBridge.flushAutosave()
    override fun libraryRefresh() = NativeBridge.libraryRefresh()
}

/** Datos falsos para @Preview: no toca el nativo. */
object FakeBackend : Mk2Backend {
    override fun statusJson() = FakeData.programStatusJson
    override fun triggerCounts(bank: Int) = IntArray(16)
    override fun bankNames(bank: Int) = FakeData.kit.toTypedArray()
    override fun slotPeaks(slot: Int, buckets: Int) = FakeData.peaks(buckets)
    override fun padDown(slot: Int, velocity: Int) {}
    override fun padUp(slot: Int) {}
    override fun play() {}
    override fun stop() {}
    override fun toggleRecord() {}
    override fun playFromStart() {}
    override fun toggleFullLevel() {}
    override fun setNoteRepeat(active: Boolean, grid: Int) {}
    override fun tapTempo() {}
    override fun setBank(bank: Int) {}
    override fun setQuantize(on: Boolean, grid: Int) {}
    override fun setLengthBars(bars: Int) {}
    override fun setSwing(percent: Float) {}
    override fun setClickMode(mode: Int) {}
    override fun undo() {}
    override fun redo() {}
    override fun clearSequence() {}
    override fun toggleLevels16() {}
    override fun setLevels16Type(type: String) {}
    override fun setScale(id: String) {}
    override fun setRoot(root: Int) {}
    override fun setOct(oct: Int) {}
    override fun setErase(held: Boolean) {}
    override fun setBpm(bpm: Double) {}
    override fun setMode(mode: String) {}
    override fun focusField(index: Int) {}
    override fun adjustField(index: Int, delta: Int, fine: Boolean) {}
    override fun fieldDefault(index: Int) {}
    override fun pressEnter() {}
    override fun toggleSlotMute(slot: Int) {}
    override fun setLcdPalette(palette: Int) {}
    override fun selectSlot(slot: Int) {}
    override fun browseSetRoot(index: Int) {}
    override fun browseOpen(index: Int) {}
    override fun browseUp() {}
    override fun browseSelect(index: Int) {}
    override fun browseLoadToSlot(index: Int, slot: Int) {}
    override fun browseSetFilter(text: String) {}
    override fun browsePreviewEnabled(enabled: Boolean) {}
    override fun saveProject(name: String) = name.ifEmpty { "PROJ_004" }
    override fun loadProject(id: String) {}
    override fun listProjects() = FakeData.projects
    override fun flushAutosave() {}
    override fun libraryRefresh() {}
}

object FakeData {
    val folders = listOf("content://fake/1" to "Mis samples", "content://fake/2" to "Descargas/Breaks")
    const val samplesPath = "/storage/emulated/0/Android/data/dev.mk2.groovebox/files/Samples"
    val projects = arrayOf("PROJ_001\u001FPROJ_001", "PROJ_003\u001FPROJ_003", "_autosave\u001FSESION ANTERIOR")

    private val ENTRIES_RE = Regex("\"entries\":\\[.*?\\],\\s*\"offset\"")

    private fun entry(name: String, kind: String, size: Long) =
        "{\"name\":\"$name\",\"isDir\":${kind == "d"},\"isProject\":${kind == "p"},\"size\":$size}"

    /** statusJson en BROWSE con carpetas y WAV (para previews). */
    val browseStatusJson = """
        {"initialized":true,"transport":"stopped","bpm":92.0,"bank":1,
         "page":{"mode":"browse","title":"BROWSE","focus":0,"modeMenu":false,"fields":[]},
         "selectedSlot":19,"padMutes":[false,false,false,false,false,false,false,false,false,false,false,false,false,false,false,false],
         "stripMode":"focus","levels16":false,"lcdPalette":0,
         "browse":{"available":true,"root":0,"rootName":"Samples","roots":["Samples","Mis samples","PROYECTOS"],
           "path":["Mis samples","Breaks"],"entries":[${listOf(
        entry("Vídeos", "d", 0), entry("amen_chop_95.wav", "f", 446_000), entry("funky_drummer_101.wav", "f", 335_000),
        entry("think_break.wav", "f", 390_000), entry("vinyl_kick_04.wav", "f", 74_000), entry("snare_dusty_12.wav", "f", 67_000),
        entry("hat_loop_120.wav", "f", 352_000), entry("rhodes_Am7.wav", "f", 1_800_000), entry("vox_hey.wav", "f", 97_000),
        entry("sub_808_C.wav", "f", 5_300_000),
    ).joinToString(",")}],
           "offset":0,"sel":1,"total":214,"filter":"","busy":false,"preview":true,"error":""},
         "project":{"name":"PROJ_003","dirty":true},
         "message":"SAVE PROJ_003? JOG=OK"}
    """.trimIndent()

    /** statusJson en BROWSE sobre la raíz PROYECTOS. */
    val browseProjectsStatusJson = browseStatusJson
        .replace("\"root\":0", "\"root\":2").replace("\"rootName\":\"Samples\"", "\"rootName\":\"PROYECTOS\"")
        .replace(ENTRIES_RE, "\"entries\":[" + listOf(
            entry("PROJ_001", "p", 0), entry("PROJ_003", "p", 0), entry("SESION ANTERIOR", "p", 0),
        ).joinToString(",") + "],\"offset\"")
        .replace("\"path\":[\"Mis samples\",\"Breaks\"]", "\"path\":[]")
        .replace("\"total\":214", "\"total\":3")

    /** statusJson de un browser sin biblioteca disponible. */
    val browseEmptyStatusJson = browseStatusJson
        .replace("\"available\":true", "\"available\":false")
        .replace(ENTRIES_RE, "\"entries\":[],\"offset\"")
        .replace("\"path\":[\"Mis samples\",\"Breaks\"]", "\"path\":[]")
        .replace("\"total\":214", "\"total\":0")

    /** statusJson con la página PROGRAM (para previews). */
    val programStatusJson = """
        {"initialized":true,"transport":"playing","bpm":92.0,"bar":2,"beat":3,"loopBars":4,"bank":0,
         "lastPad":5,"lastBank":0,"lastName":"hat_open","lastVel":96,"repeat":true,"quantize":true,
         "quantizeGrid":4,"swing":56,"clickMode":"rec",
         "page":{"mode":"program","title":"PROGRAM","focus":2,"modeMenu":false,"fields":[
           {"id":"pad","label":"Pad","value":"A06 hat_open","editable":false},
           {"id":"tune","label":"Tune","value":"+00.00","editable":true},
           {"id":"start","label":"Start","value":"0.120","editable":true},
           {"id":"end","label":"End","value":"0.710","editable":true},
           {"id":"length","label":"Length","value":"0.900","editable":false},
           {"id":"level","label":"Level","value":"100","editable":true},
           {"id":"pan","label":"Pan","value":"C","editable":true},
           {"id":"mode","label":"Mode","value":"ONE SHOT","editable":true},
           {"id":"ftype","label":"FType","value":"LP","editable":true},
           {"id":"cutoff","label":"Cutoff","value":"1.3k","editable":true},
           {"id":"reso","label":"Reso","value":"25","editable":true},
           {"id":"fenv","label":"FEnv","value":"+40","editable":true},
           {"id":"fdecay","label":"FDecay","value":"0.25","editable":true}]},
         "selectedSlot":5,"padMutes":[false,false,true,false,false,false,true,false,false,false,false,false,false,false,false,false],
         "stripMode":"tune","levels16":false,"levels16Type":"vel",
         "undoDepth":3,"redoDepth":1,"redoAvailable":true,"lcdPalette":0}
    """.trimIndent()

    /** statusJson en PAD MUTE (para previews). */
    val padMuteStatusJson = """
        {"initialized":true,"transport":"stopped","bpm":92.0,"bank":0,
         "page":{"mode":"padmute","title":"PAD MUTE","focus":0,"modeMenu":false,"fields":[]},
         "selectedSlot":5,"padMutes":[false,false,true,false,false,false,true,false,false,false,false,false,false,false,false,true],
         "stripMode":"focus","levels16":false,"lcdPalette":0}
    """.trimIndent()

    /** Entradas de la carpeta padre de [browseStatusJson] (para la vista de columnas): "Breaks" es la carpeta actual. */
    val browseParentEntries = listOf(
        BrowseEntry("Cajas", true, false, 0),BrowseEntry("Breaks", true, false, 0),
        BrowseEntry("Texturas_ambiente_largas", true, false, 0), BrowseEntry("notas.txt.wav", false, false, 12_000),
    )

    /** statusJson en la página MACHINE (preset 12 de 26) para previews. */
    val machineStatusJson = """
        {"initialized":true,"transport":"stopped","bpm":92.0,"bank":0,
         "page":{"mode":"machine","title":"MACHINE","focus":2,"modeMenu":false,"fields":[
           {"id":"mach","label":"Mach","value":"12 LO-FI SP12","editable":true},
           {"id":"rate","label":"Rate","value":"26040","editable":true},
           {"id":"bits","label":"Bits","value":"12","editable":true},
           {"id":"interp","label":"Interp","value":"NEAREST","editable":true},
           {"id":"aa","label":"AA","value":"OFF","editable":true},
           {"id":"outlp","label":"OutLP","value":"9.0k","editable":true},
           {"id":"drive","label":"Drive","value":"20","editable":true},
           {"id":"res","label":"Res","value":"0","editable":true},
           {"id":"dither","label":"Dither","value":"ON","editable":true}]},
         "machine":{"preset":"v1226","name":"12/26"},
         "selectedSlot":5,"stripMode":"focus","levels16":false,"lcdPalette":0}
    """.trimIndent()

    val kit = listOf(
        "kick", "snare", "clap", "rim", "hat_closed", "hat_open", "tom_hi", "tom_mid",
        "tom_lo", "cowbell", "shaker", "crash", "bass_C2", "bass_Eb2", "bass_F2", "bass_G2",
    )

    fun peaks(n: Int) = FloatArray(n) { i ->
        val e = kotlin.math.exp(-((i % 24) / 7.0)).toFloat()
        (e * (0.55f + 0.45f * kotlin.math.abs(kotlin.math.sin(i * 1.9f)))).coerceIn(0f, 1f)
    }
}
