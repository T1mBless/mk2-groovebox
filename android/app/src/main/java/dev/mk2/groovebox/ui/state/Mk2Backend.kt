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
    /** Carga el archivo [id] (id de biblioteca) en el pad [slot]; con [openSample] termina en la página SAMPLE. */
    fun loadFileToSlot(id: String, name: String, slot: Int, openSample: Boolean): Boolean
    fun browseSetFilter(text: String)
    fun browsePreviewEnabled(enabled: Boolean)
    /** Devuelve el nombre con el que se guardó ("" = el actual o PROJ_001...). */
    fun saveProject(name: String): String
    fun loadProject(id: String)
    fun newProject()
    /** Elementos "id\u001Fname". */
    fun listProjects(): Array<String>
    fun flushAutosave()
    fun libraryRefresh()

    // Edición y troceo de samples (modo SAMPLE). Los frames son del sample completo; mode: "equal"|"trans"|"bpm"|"manual".
    fun sampleSetStart(frame: Int)
    fun sampleSetEnd(frame: Int)
    fun sliceAdd(frame: Int)
    fun sliceRemove(index: Int)
    fun sliceMove(index: Int, frame: Int)
    fun sliceClear()
    fun sampleChop(mode: String, count: Int, sens: Float, bars: Int)
    fun sampleSelectSlice(index: Int)
    fun sampleSetCursor(frame: Int)
    /** [mode]: "pads" (no destructivo) o "new" (samples nuevos). */
    fun sampleApply(destSlot: Int, mode: String)
    fun sampleCrop()
    /** [index] -1 = región completa, -2 = parar. */
    fun sampleAudition(index: Int)
    /** LIVE CHOP: lanza / para la preescucha de start..end. */
    fun sampleLiveToggle()
    /** LIVE CHOP: marcador en el cabezal para el pad [pad] 0..15 (-1 = primer pad libre). */
    fun sampleLiveHit(pad: Int)
    fun sampleLiveUndo()
    fun sampleSetSnap(on: Boolean)
    fun sampleSetThru(on: Boolean)
    fun sampleSetChoke(on: Boolean)
    fun padSetStretch(slot: Int, mode: String)
    fun padSetStretchBars(slot: Int, bars: Float)
    fun sampleSetLink(on: Boolean)
    fun sampleAuditionSlice(index: Int)
    /** Picos 0..1 de [fromFrame, toFrame) en [buckets] bloques. */
    fun slotPeaksRange(slot: Int, fromFrame: Int, toFrame: Int, buckets: Int): FloatArray

    // REC IN (samplear). recArm arma, empieza o para según el estado.
    fun recArm()
    fun recStop()
    fun recCancel()
    /** Picos 0..1 de lo grabado hasta ahora (o de la toma terminada) en [buckets] bloques. */
    fun recPeaks(buckets: Int): FloatArray

    // Secuencias, eventos y song (M5). Los índices de secuencia son 0..15; los ticks son de 960 por negra.
    /** Con el transporte en marcha la deja en cola como NEXT. */
    fun seqSelect(index: Int)
    fun seqCopy(src: Int, dst: Int)
    fun seqClear(index: Int)
    fun seqFork()
    fun seqDouble()
    /** Ver [NativeBridge.loadFileTracked] y [NativeBridge.loadResult]. */
    fun loadFileTracked(id: String, name: String, slot: Int): Int
    fun loadResult(ticket: Int): String
    fun seqSetLength(bars: Int)
    /** Bloques de 7 enteros de la secuencia activa: tick, slot, vel, durTicks, tune, cutoff y length. */
    fun seqEvents(fromTick: Int, toTick: Int): IntArray
    fun eventAdd(slot: Int, tick: Int, vel: Int, durTicks: Int)
    fun eventRemove(slot: Int, tick: Int)
    fun eventSetVel(slot: Int, tick: Int, vel: Int)
    fun eventMove(slot: Int, tick: Int, newTick: Int)
    fun songSetMode(on: Boolean)
    fun songSetLoop(on: Boolean)
    fun songInsert(pos: Int, seq: Int, reps: Int)
    fun songRemove(pos: Int)
    fun songSet(pos: Int, seq: Int, reps: Int)
    fun songSetCursor(pos: Int)
    fun songMove(from: Int, to: Int)
    fun songUndo()
    fun songRedo()
    /** [what]: "seq" o "song". */
    fun exportWav(what: String, loops: Int)

    // Mixer tipo MPC (M6.1). chain: 0..127 pad, 128..135 programa, 136..139 AUX, 140 MASTER.
    fun mixSetVol(slot: Int, db: Float)
    fun mixSetPan(slot: Int, pan: Float)
    fun mixSetSend(slot: Int, aux: Int, amount: Float)
    fun mixSetSolo(slot: Int, on: Boolean)
    /** EQ paramétrico: [band] 0..3 con [param] 0 TYPE, 1 FREQ, 2 GAIN, 3 Q, 4 ON; [band] -1: 4 = bypass, 5 = reset (ver NativeBridge.mixSetEq). */
    fun mixSetEq(slot: Int, band: Int, param: Int, value: Float)
    fun pgmSetVol(bank: Int, db: Float)
    fun fxSetType(chain: Int, slot: Int, type: String)
    /** [index] 0..31 = parámetro, 32 = mix (M8); [value] 0..1. */
    fun fxSetParam(chain: Int, slot: Int, index: Int, value: Float)
    /** M8: página (1..N) de parámetros del efecto del slot. */
    fun fxSetPage(chain: Int, slot: Int, page: Int)
    /** M8: banda seleccionada del GEQ (0..N-1). */
    fun geqSelectBand(band: Int)
    /** M8: prueba de estrés de [seconds] segundos. */
    fun stressTest(seconds: Int)
    fun fxSwap(chain: Int, a: Int, b: Int)
    /** [aux] 0..3 = retorno del AUX; 4 = vol master. */
    fun fxSetReturn(aux: Int, db: Float)
    fun fxSelect(chain: Int, slot: Int)
    /** 30 valores: 16 pads, AUX A..D L/R, PGM L/R, MASTER L/R, cpu, fxUsed. */
    fun mixerMeters(bank: Int): FloatArray

    // BEAT FX (M7). [pad] 0..15; quant: 0 OFF, 1 1/16, 2 1/8, 3 1/4, 4 BAR.
    fun beatFxPad(pad: Int, down: Boolean)
    fun beatFxPad2(pad: Int, down: Boolean)
    fun beatFxSetLen(index: Int)
    fun beatFxSetQuant(index: Int)
    fun beatFxSetLatch(on: Boolean)
    fun beatFxSetWet(wet: Float)
    fun beatFxSetCtl(x: Float, touching: Boolean)
    fun beatFxSetPage(page: Int)
    fun beatFxSetMulti(on: Boolean)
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
    override fun loadFileToSlot(id: String, name: String, slot: Int, openSample: Boolean): Boolean =
        NativeBridge.loadFileToSlot(id, name, slot, openSample)
    override fun browseSetFilter(text: String) = NativeBridge.browseSetFilter(text)
    override fun browsePreviewEnabled(enabled: Boolean) = NativeBridge.browsePreviewEnabled(enabled)
    override fun saveProject(name: String) = NativeBridge.saveProject(name)
    override fun loadProject(id: String) = NativeBridge.loadProject(id)
    override fun newProject() = NativeBridge.newProject()
    override fun listProjects() = NativeBridge.listProjects()
    override fun flushAutosave() = NativeBridge.flushAutosave()
    override fun libraryRefresh() = NativeBridge.libraryRefresh()
    override fun sampleSetStart(frame: Int) { NativeBridge.sampleSetStart(frame) }
    override fun sampleSetEnd(frame: Int) { NativeBridge.sampleSetEnd(frame) }
    override fun sliceAdd(frame: Int) { NativeBridge.sliceAdd(frame) }
    override fun sliceRemove(index: Int) { NativeBridge.sliceRemove(index) }
    override fun sliceMove(index: Int, frame: Int) { NativeBridge.sliceMove(index, frame) }
    override fun sliceClear() { NativeBridge.sliceClear() }
    override fun sampleChop(mode: String, count: Int, sens: Float, bars: Int) { NativeBridge.sampleChop(mode, count, sens, bars) }
    override fun sampleSelectSlice(index: Int) { NativeBridge.sampleSelectSlice(index) }
    override fun sampleSetCursor(frame: Int) { NativeBridge.sampleSetCursor(frame) }
    override fun sampleApply(destSlot: Int, mode: String) { NativeBridge.sampleApply(destSlot, mode) }
    override fun sampleCrop() { NativeBridge.sampleCrop() }
    override fun sampleAudition(index: Int) { NativeBridge.sampleAudition(index) }
    override fun sampleLiveToggle() { NativeBridge.sampleLiveToggle() }
    override fun sampleLiveHit(pad: Int) { NativeBridge.sampleLiveHit(pad) }
    override fun sampleLiveUndo() { NativeBridge.sampleLiveUndo() }
    override fun sampleSetSnap(on: Boolean) { NativeBridge.sampleSetSnap(on) }
    override fun sampleSetThru(on: Boolean) { NativeBridge.sampleSetThru(on) }
    override fun sampleSetChoke(on: Boolean) { NativeBridge.sampleSetChoke(on) }
    override fun padSetStretch(slot: Int, mode: String) { NativeBridge.padSetStretch(slot, mode) }
    override fun padSetStretchBars(slot: Int, bars: Float) { NativeBridge.padSetStretchBars(slot, bars) }
    override fun sampleSetLink(on: Boolean) { NativeBridge.sampleSetLink(on) }
    override fun sampleAuditionSlice(index: Int) { NativeBridge.sampleAuditionSlice(index) }
    override fun slotPeaksRange(slot: Int, fromFrame: Int, toFrame: Int, buckets: Int): FloatArray =
        NativeBridge.slotPeaksRange(slot, fromFrame, toFrame, buckets)
    override fun recArm() { NativeBridge.recArm() }
    override fun recStop() { NativeBridge.recStop() }
    override fun recCancel() { NativeBridge.recCancel() }
    override fun recPeaks(buckets: Int): FloatArray = NativeBridge.recPeaks(buckets)
    override fun seqSelect(index: Int) { NativeBridge.seqSelect(index) }
    override fun seqCopy(src: Int, dst: Int) { NativeBridge.seqCopy(src, dst) }
    override fun seqClear(index: Int) { NativeBridge.seqClear(index) }
    override fun seqFork() { NativeBridge.seqFork() }
    override fun seqDouble() { NativeBridge.seqDouble() }
    override fun loadFileTracked(id: String, name: String, slot: Int): Int = NativeBridge.loadFileTracked(id, name, slot)
    override fun loadResult(ticket: Int): String = NativeBridge.loadResult(ticket)
    override fun seqSetLength(bars: Int) { NativeBridge.seqSetLength(bars) }
    override fun seqEvents(fromTick: Int, toTick: Int): IntArray = NativeBridge.seqEvents(fromTick, toTick)
    override fun eventAdd(slot: Int, tick: Int, vel: Int, durTicks: Int) { NativeBridge.eventAdd(slot, tick, vel, durTicks) }
    override fun eventRemove(slot: Int, tick: Int) { NativeBridge.eventRemove(slot, tick) }
    override fun eventSetVel(slot: Int, tick: Int, vel: Int) { NativeBridge.eventSetVel(slot, tick, vel) }
    override fun eventMove(slot: Int, tick: Int, newTick: Int) { NativeBridge.eventMove(slot, tick, newTick) }
    override fun songSetMode(on: Boolean) { NativeBridge.songSetMode(on) }
    override fun songSetLoop(on: Boolean) { NativeBridge.songSetLoop(on) }
    override fun songInsert(pos: Int, seq: Int, reps: Int) { NativeBridge.songInsert(pos, seq, reps) }
    override fun songRemove(pos: Int) { NativeBridge.songRemove(pos) }
    override fun songSet(pos: Int, seq: Int, reps: Int) { NativeBridge.songSet(pos, seq, reps) }
    override fun songSetCursor(pos: Int) { NativeBridge.songSetCursor(pos) }
    override fun songMove(from: Int, to: Int) { NativeBridge.songMove(from, to) }
    override fun songUndo() { NativeBridge.songUndo() }
    override fun songRedo() { NativeBridge.songRedo() }
    override fun exportWav(what: String, loops: Int) { NativeBridge.exportWav(what, loops) }
    override fun mixSetVol(slot: Int, db: Float) { NativeBridge.mixSetVol(slot, db) }
    override fun mixSetPan(slot: Int, pan: Float) { NativeBridge.mixSetPan(slot, pan) }
    override fun mixSetSend(slot: Int, aux: Int, amount: Float) { NativeBridge.mixSetSend(slot, aux, amount) }
    override fun mixSetSolo(slot: Int, on: Boolean) { NativeBridge.mixSetSolo(slot, on) }
    override fun mixSetEq(slot: Int, band: Int, param: Int, value: Float) { NativeBridge.mixSetEq(slot, band, param, value) }
    override fun pgmSetVol(bank: Int, db: Float) { NativeBridge.pgmSetVol(bank, db) }
    override fun fxSetType(chain: Int, slot: Int, type: String) { NativeBridge.fxSetType(chain, slot, type) }
    override fun fxSetParam(chain: Int, slot: Int, index: Int, value: Float) { NativeBridge.fxSetParam(chain, slot, index, value) }
    override fun fxSetPage(chain: Int, slot: Int, page: Int) { NativeBridge.fxSetPage(chain, slot, page) }
    override fun geqSelectBand(band: Int) { NativeBridge.geqSelectBand(band) }
    override fun stressTest(seconds: Int) { NativeBridge.stressTest(seconds) }
    override fun fxSwap(chain: Int, a: Int, b: Int) { NativeBridge.fxSwap(chain, a, b) }
    override fun fxSetReturn(aux: Int, db: Float) { NativeBridge.fxSetReturn(aux, db) }
    override fun fxSelect(chain: Int, slot: Int) { NativeBridge.fxSelect(chain, slot) }
    override fun mixerMeters(bank: Int): FloatArray = NativeBridge.mixerMeters(bank)
    override fun beatFxPad(pad: Int, down: Boolean) { NativeBridge.beatFxPad(pad, down) }
    override fun beatFxPad2(pad: Int, down: Boolean) { NativeBridge.beatFxPad2(pad, down) }
    override fun beatFxSetLen(index: Int) { NativeBridge.beatFxSetLen(index) }
    override fun beatFxSetQuant(index: Int) { NativeBridge.beatFxSetQuant(index) }
    override fun beatFxSetLatch(on: Boolean) { NativeBridge.beatFxSetLatch(on) }
    override fun beatFxSetWet(wet: Float) { NativeBridge.beatFxSetWet(wet) }
    override fun beatFxSetCtl(x: Float, touching: Boolean) { NativeBridge.beatFxSetCtl(x, touching) }
    override fun beatFxSetPage(page: Int) { NativeBridge.beatFxSetPage(page) }
    override fun beatFxSetMulti(on: Boolean) { NativeBridge.beatFxSetMulti(on) }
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
    override fun loadFileToSlot(id: String, name: String, slot: Int, openSample: Boolean): Boolean = true
    override fun browseSetFilter(text: String) {}
    override fun browsePreviewEnabled(enabled: Boolean) {}
    override fun saveProject(name: String) = name.ifEmpty { "PROJ_004" }
    override fun loadProject(id: String) {}
    override fun newProject() {}
    override fun listProjects() = FakeData.projects
    override fun flushAutosave() {}
    override fun libraryRefresh() {}
    override fun sampleSetStart(frame: Int) {}
    override fun sampleSetEnd(frame: Int) {}
    override fun sliceAdd(frame: Int) {}
    override fun sliceRemove(index: Int) {}
    override fun sliceMove(index: Int, frame: Int) {}
    override fun sliceClear() {}
    override fun sampleChop(mode: String, count: Int, sens: Float, bars: Int) {}
    override fun sampleSelectSlice(index: Int) {}
    override fun sampleSetCursor(frame: Int) {}
    override fun sampleApply(destSlot: Int, mode: String) {}
    override fun sampleCrop() {}
    override fun sampleAudition(index: Int) {}
    override fun sampleLiveToggle() {}
    override fun sampleLiveHit(pad: Int) {}
    override fun sampleLiveUndo() {}
    override fun sampleSetSnap(on: Boolean) {}
    override fun sampleSetThru(on: Boolean) {}
    override fun sampleSetChoke(on: Boolean) {}
    override fun padSetStretch(slot: Int, mode: String) {}
    override fun padSetStretchBars(slot: Int, bars: Float) {}
    override fun sampleSetLink(on: Boolean) {}
    override fun sampleAuditionSlice(index: Int) {}
    override fun slotPeaksRange(slot: Int, fromFrame: Int, toFrame: Int, buckets: Int): FloatArray =
        FakeData.rangePeaks(fromFrame, toFrame, buckets, FakeData.SAMPLE_FRAMES)
    override fun recArm() {}
    override fun recStop() {}
    override fun recCancel() {}
    override fun recPeaks(buckets: Int): FloatArray = FakeData.recWave(buckets)
    override fun seqSelect(index: Int) {}
    override fun seqCopy(src: Int, dst: Int) {}
    override fun seqClear(index: Int) {}
    override fun seqFork() {}
    override fun seqDouble() {}
    override fun loadFileTracked(id: String, name: String, slot: Int): Int = 1
    override fun loadResult(ticket: Int): String = "OK"
    override fun seqSetLength(bars: Int) {}
    override fun seqEvents(fromTick: Int, toTick: Int): IntArray = FakeData.seqEvents
    override fun eventAdd(slot: Int, tick: Int, vel: Int, durTicks: Int) {}
    override fun eventRemove(slot: Int, tick: Int) {}
    override fun eventSetVel(slot: Int, tick: Int, vel: Int) {}
    override fun eventMove(slot: Int, tick: Int, newTick: Int) {}
    override fun songSetMode(on: Boolean) {}
    override fun songSetLoop(on: Boolean) {}
    override fun songInsert(pos: Int, seq: Int, reps: Int) {}
    override fun songRemove(pos: Int) {}
    override fun songSet(pos: Int, seq: Int, reps: Int) {}
    override fun songSetCursor(pos: Int) {}
    override fun songMove(from: Int, to: Int) {}
    override fun songUndo() {}
    override fun songRedo() {}
    override fun exportWav(what: String, loops: Int) {}
    override fun mixSetVol(slot: Int, db: Float) {}
    override fun mixSetPan(slot: Int, pan: Float) {}
    override fun mixSetSend(slot: Int, aux: Int, amount: Float) {}
    override fun mixSetSolo(slot: Int, on: Boolean) {}
    override fun mixSetEq(slot: Int, band: Int, param: Int, value: Float) {}
    override fun pgmSetVol(bank: Int, db: Float) {}
    override fun fxSetType(chain: Int, slot: Int, type: String) {}
    override fun fxSetParam(chain: Int, slot: Int, index: Int, value: Float) {}
    override fun fxSetPage(chain: Int, slot: Int, page: Int) {}
    override fun geqSelectBand(band: Int) {}
    override fun stressTest(seconds: Int) {}
    override fun fxSwap(chain: Int, a: Int, b: Int) {}
    override fun fxSetReturn(aux: Int, db: Float) {}
    override fun fxSelect(chain: Int, slot: Int) {}
    override fun mixerMeters(bank: Int): FloatArray = FakeData.meters(System.nanoTime() / 1_000_000L)
    override fun beatFxPad(pad: Int, down: Boolean) {}
    override fun beatFxPad2(pad: Int, down: Boolean) {}
    override fun beatFxSetLen(index: Int) {}
    override fun beatFxSetQuant(index: Int) {}
    override fun beatFxSetLatch(on: Boolean) {}
    override fun beatFxSetWet(wet: Float) {}
    override fun beatFxSetCtl(x: Float, touching: Boolean) {}
    override fun beatFxSetPage(page: Int) {}
    override fun beatFxSetMulti(on: Boolean) {}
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

    const val SAMPLE_FRAMES = 111_600

    /** statusJson en SAMPLE con un sample falso (breakbeat, 2.53 s) y 8 slices. */
    val sampleStatusJson = """
        {"initialized":true,"transport":"stopped","bpm":92.0,"bank":0,
         "page":{"mode":"sample","title":"SAMPLE EDIT","focus":0,"modeMenu":false,"fields":[
           {"id":"pad","label":"Pad","value":"A01","editable":false},
           {"id":"start","label":"Start","value":"0.000","editable":true},
           {"id":"end","label":"End","value":"2.531","editable":true}]},
         "sampleEdit":{"slot":0,"name":"breakbeat_95","frames":$SAMPLE_FRAMES,"rate":44100,"channels":2,
           "start":0,"end":$SAMPLE_FRAMES,
           "slices":[0,13950,27900,41292,55800,69192,83700,97092],"sel":2,"cursor":30000,
           "chop":"equal","count":8,"sens":0.5,"bars":2,"bpm":95.0,"zoom":0,"dest":16,"amode":"pads",
           "busy":false,"cropUndo":false,"applyUndo":false},
         "selectedSlot":0,"stripMode":"focus","levels16":false,"lcdPalette":0}
    """.trimIndent()

    /** Estado SAMPLE de un pad sin sample. */
    val sampleEmptyStatusJson = """
        {"initialized":true,"transport":"stopped","bpm":92.0,"bank":0,
         "page":{"mode":"sample","title":"SAMPLE EDIT","focus":0,"modeMenu":false,"fields":[]},
         "sampleEdit":{"slot":3,"name":"","frames":0,"rate":44100,"channels":1,"start":0,"end":0,"slices":[],"sel":-1},
         "selectedSlot":3,"stripMode":"focus","levels16":false,"lcdPalette":0}
    """.trimIndent()

    /**
     * statusJson en REC IN. [state]: idle|armed|recording|processing|done|error. [permission] false = sin permiso de micro;
     * [src] "input" o "resample". Incluye la página con los campos del modo "recin".
     */
    fun recInStatusJson(
        state: String = "idle",
        permission: Boolean = true,
        src: String = "input",
        mon: Boolean = false,
        mode: String = "now",
        error: String = "",
        dev: Int = 1,
    ): String {
        val rec = state == "recording"
        return """
        {"initialized":true,"transport":"stopped","bpm":92.0,"bank":1,
         "page":{"mode":"recin","title":"REC IN","focus":0,"modeMenu":false,"fields":[
           {"id":"src","label":"Src","value":"${if (src == "resample") "RESAMPLE" else "INPUT"}","editable":true},
           {"id":"dev","label":"Dev","value":"USB IN 1-2","editable":true},
           {"id":"gain","label":"Gain","value":"+06dB","editable":true},
           {"id":"ch","label":"Ch","value":"ST","editable":true},
           {"id":"mode","label":"Mode","value":"${mode.uppercase()}","editable":true},
           {"id":"thresh","label":"Thresh","value":"-24dB","editable":true},
           {"id":"len","label":"Len","value":"2 BARS","editable":true},
           {"id":"cin","label":"CountIn","value":"OFF","editable":true},
           {"id":"mon","label":"Monitor","value":"${if (mon) "ON" else "OFF"}","editable":true},
           {"id":"monvol","label":"MonVol","value":"-12dB","editable":true},
           {"id":"dest","label":"Dest","value":"B04","editable":true},
           {"id":"trim","label":"Trim","value":"ON","editable":true},
           {"id":"norm","label":"Norm","value":"ON","editable":true},
           {"id":"rec","label":"Rec","value":"${if (rec) "STOP" else "ARM"}","editable":true},
           {"id":"undo","label":"Undo","value":"--","editable":true}]},
         "selectedSlot":19,"padMutes":[false,false,false,false,false,false,false,false,false,false,false,false,false,false,false,false],
         "stripMode":"focus","levels16":false,"lcdPalette":0,
         "recIn":{"state":"$state","src":"$src",
           "devices":[{"id":1,"name":"Micrófono interno","type":"mic"},{"id":7,"name":"USB IN 1-2","type":"usb"}],
           "dev":$dev,"gain":6.0,"ch":"st","mode":"$mode","thresh":-24.0,"len":"2","cin":false,"mon":$mon,"monvol":-12.0,
           "dest":19,"trim":true,"norm":true,"peakL":${if (rec) 0.68 else 0.0},"peakR":${if (rec) 0.55 else 0.0},
           "seconds":${if (rec) 3.41 else 0.0},"maxSeconds":5.22,"permission":$permission,"error":"$error","lastSlot":19,"note":"","undoAvailable":${state == "done"}}}
        """.trimIndent()
    }

    /**
     * Eventos falsos de la secuencia activa (4 compases a 1/16, 7 enteros por evento: tick, slot, vel, dur, tune, cutoff,
     * length), con los patrones del diseño. Los slots siguen el orden de [kit].
     */
    val seqEvents: IntArray by lazy {
        val pats = listOf(
            0 to "x...x.....x.x...", 1 to "....x.......x...", 2 to "............x..x", 4 to "x.x.x.x.x.x.x.x.",
            5 to ".......x.......x", 6 to "..............x.", 9 to "...x............", 10 to ".xxx.xxx.xxx.xxx",
            12 to "x.....x...x.....", 14 to "........x.....x.",
        )
        val out = ArrayList<IntArray>()
        for (bar in 0 until 4) for ((li, p) in pats.withIndex()) {
            val (slot, pat) = p
            for (i in pat.indices) if (pat[i] == 'x') {
                if (bar == 3 && slot == 2 && i == 12) continue
                val vel = (60 + ((i * 7 + li * 3) % 5) * 17).coerceIn(1, 127)
                out += intArrayOf(bar * 3840 + i * 240, slot, vel, 240, 0, 0, 0)
            }
        }
        out.sortBy { it[0] }
        IntArray(out.size * 7).also { a -> out.forEachIndexed { k, e -> e.copyInto(a, k * 7) } }
    }

    /**
     * statusJson del secuenciador para el modo [mode] ("seq", "nextseq", "song" o "step"). Seq 01 activa (4 compases),
     * Seq 05 en cola, una song de tres pasos sonando en el segundo.
     */
    fun seqStatusJson(mode: String = "seq", tick: Int = 5760, songMode: Boolean = true): String {
        val title = when (mode) { "nextseq" -> "NEXT SEQ"; "song" -> "SONG"; "step" -> "STEP SEQ"; else -> "SEQ EDIT" }
        val fields = if (mode == "step") """
            {"id":"pad","label":"Pad","value":"A05 hat_closed","editable":true},
            {"id":"bar","label":"Bar","value":"1","editable":true},
            {"id":"grid","label":"Grid","value":"1/16","editable":true},
            {"id":"vel","label":"Vel","value":"100","editable":true}""".trimIndent() else ""
        val used = List(16) { it in setOf(0, 1, 2, 4, 7) }.joinToString(",")
        val lens = List(16) { when (it) { 0 -> 4; 1 -> 2; 2 -> 4; 4 -> 8; 7 -> 1; else -> 0 } }.joinToString(",")
        val names = List(16) { when (it) { 0 -> "Beat_031"; 1 -> "Break"; 2 -> "Verso"; 4 -> "Estribillo"; 7 -> "Outro"; else -> "" } }
            .joinToString(",") { "\"$it\"" }
        return """
        {"initialized":true,"transport":"playing","bpm":92.0,"bar":2,"beat":3,"loopBars":4,"bank":0,
         "page":{"mode":"$mode","title":"$title","focus":0,"modeMenu":false,"fields":[$fields]},
         "selectedSlot":4,"padMutes":[false,false,true,false,false,false,false,false,false,false,false,false,false,false,false,false],
         "stripMode":"focus","levels16":false,"lcdPalette":0,
         "seq":{"current":0,"next":4,"used":[$used],"lengths":[$lens],"names":[$names],"ppq":960,"loopTicks":15360,
           "tick":$tick,"revision":7,"songMode":$songMode,"songLoop":true,
           "song":[{"seq":0,"reps":2},{"seq":1,"reps":1},{"seq":4,"reps":4}],"songPos":1,"songRep":0,
           "stepPad":4,"stepBar":0,"stepGrid":4,"exporting":false,"exportProgress":0,"exportPath":""}}
        """.trimIndent()
    }

    /** Onda falsa de una toma en curso o terminada. */
    fun recWave(n: Int): FloatArray = FloatArray(n) { i ->
        val x = i / n.coerceAtLeast(1).toFloat()
        (0.25f + 0.75f * kotlin.math.abs(kotlin.math.sin(x * 23f) * kotlin.math.sin(x * 5.3f))).coerceIn(0f, 1f) * minOf(1f, x * 12f)
    }

    /** Picos falsos de un tramo [from, to) de un sample de [total] frames: golpes que decaen cada 1/8. */
    fun rangePeaks(from: Int, to: Int, buckets: Int, total: Int): FloatArray = FloatArray(buckets) { i ->
        val f = from + (to - from).toLong() * i / buckets.coerceAtLeast(1)
        val x = f.toFloat() / total
        val local = (x * 8f) % 1f
        (kotlin.math.exp(-local * 5f) * (0.65f + 0.35f * kotlin.math.abs(kotlin.math.sin(x * 900f))) + 0.05f).coerceIn(0f, 1f)
    }

    /** 30 medidores falsos (16 pads, AUX A..D L/R, PGM L/R, MASTER L/R, cpu, fxUsed) con movimiento según [ms]. */
    fun meters(ms: Long): FloatArray = FloatArray(30) { i ->
        val t = ms / 1000.0
        val wob = 0.5 + 0.5 * kotlin.math.sin(t * (2.0 + i * 0.37) + i)
        when (i) {
            28 -> (0.23 + 0.05 * kotlin.math.sin(t)).toFloat()
            29 -> 8f
            else -> {
                val base = if (i < 16) 0.75 - (i % 8) * 0.07 else 0.5
                (base * wob * wob).toFloat().coerceIn(0f, 1.2f)
            }
        }
    }

    private val fxNames = mapOf(
        "off" to "OFF", "eq" to "EQ", "filter" to "FILTER", "comp" to "COMP", "drive" to "DRIVE", "chorus" to "CHORUS",
        "delay" to "DELAY", "reverb" to "REVERB", "vinyl" to "VINYL", "geq10" to "GEQ10", "geq31" to "GEQ31", "limit" to "LIMIT",
    )

    /** Bandas ISO de 1/3 de octava (31) y de octava (10) del contrato M8. */
    val geqFreqs31 = listOf(
        20f, 25f, 31.5f, 40f, 50f, 63f, 80f, 100f, 125f, 160f, 200f, 250f, 315f, 400f, 500f, 630f, 800f, 1000f, 1250f, 1600f,
        2000f, 2500f, 3150f, 4000f, 5000f, 6300f, 8000f, 10000f, 12500f, 16000f, 20000f,
    )
    val geqFreqs10 = listOf(31f, 63f, 125f, 250f, 500f, 1000f, 2000f, 4000f, 8000f, 16000f)

    private fun geqText(g: Float) = String.format(java.util.Locale.US, "%+.1fdB", g)

    /** Bloque `geq` falso: ganancias en dB por banda (0..n-1) -> freqs, banda seleccionada y curva de 64 puntos (campanas gaussianas en log). */
    private fun geqJson(freqs: List<Float>, gains: List<Float>, band: Int): String {
        val width = if (freqs.size > 12) 0.22 else 0.7 // octavas
        val curve = (0 until 64).joinToString(",") { k ->
            val f = 20.0 * Math.pow(1000.0, k / 63.0)
            val db = freqs.indices.sumOf { i -> gains[i] * Math.exp(-Math.pow(Math.log(f / freqs[i]) / Math.log(2.0) / width, 2.0) / 2.0) }
            String.format(java.util.Locale.US, "%.2f", db)
        }
        return "{\"freqs\":[${freqs.joinToString(",")}],\"band\":$band,\"curve\":[$curve]}"
    }

    /** JSON de un slot de FX de la cadena con foco (tipo, parámetros con nombre/valor/pasos/etiquetas, mix); [fxPage] = página activa si hay varias. */
    private fun fxSlotJson(type: String, fxPage: Int = 1): String {
        fun slot(
            p: String, pn: String, pv: String, steps: String, mix: Double, pl: String = "[[],[],[],[]]",
            count: Int = 4, gr: Double = 0.0, extra: String = "",
        ): String {
            val pages = (count + 3) / 4
            val page = if (pages > 1) fxPage.coerceIn(1, pages) else 1
            return "{\"type\":\"$type\",\"name\":\"${fxNames[type]}\",\"count\":$count,\"page\":$page,\"pages\":$pages,\"gr\":$gr," +
                "\"p\":$p,\"pn\":$pn,\"pv\":$pv,\"steps\":$steps,\"pl\":$pl,\"mix\":$mix$extra}"
        }
        if (type == "geq10" || type == "geq31") {
            val freqs = if (type == "geq10") geqFreqs10 else geqFreqs31
            val n = freqs.size
            // Ganancias en dB: un "smile" suave con un bache en medios y una banda marcada.
            val gains = List(n) { i -> val x = i / (n - 1f); (7f * Math.pow((2.0 * x - 1.0), 2.0).toFloat() - 3.5f).let { g -> if (i == n / 2) -6f else g } }
            val out = 0.5f
            val p = (gains.map { 0.5f + it / 24f } + out).joinToString(",", "[", "]")
            val pn = (freqs.map { f -> if (f >= 1000f) "${(f / 1000f).toString().removeSuffix(".0")}k" else f.toString().removeSuffix(".0") } + "OUT")
            val pv = gains.map { geqText(it) } + "+0.0dB"
            val c = n + 1
            return slot(
                p, strs(pn), strs(pv), List(c) { 0 }.joinToString(",", "[", "]"), 1.0,
                List(c) { "[]" }.joinToString(",", "[", "]"), count = c,
                extra = ",\"geq\":" + geqJson(freqs, gains, n / 3),
            )
        }
        return when (type) {
            "limit" -> slot("[0.3,0.85,0.4,0.0]", "[\"GAIN\",\"CEIL\",\"RELEASE\",\"\"]", "[\"+5.4dB\",\"-1.0dB\",\"100ms\",\"\"]", "[0,0,0,0]", 1.0, gr = 3.2)
            "reverb" -> slot("[0.5,0.4,0.1,0.8]", "[\"SIZE\",\"DAMP\",\"PRE\",\"WIDTH\"]", "[\"2.1s\",\"40%\",\"20ms\",\"80%\"]", "[0,0,0,0]", 1.0)
            "delay" -> slot("[0.44,0.35,0.6,0.5]", "[\"TIME\",\"FDBK\",\"TONE\",\"PING\"]", "[\"1/8\",\"33%\",\"8.2k\",\"50%\"]", "[10,0,0,0]", 1.0,
                "[[\"1/32\",\"1/16T\",\"1/16\",\"1/8T\",\"1/8\",\"1/8D\",\"1/4\",\"1/4D\",\"1/2\",\"1 BAR\"],[],[],[]]")
            "filter" -> slot("[0.62,0.3,0.0,0.43]", "[\"CUT\",\"RES\",\"TYPE\",\"LFO\"]", "[\"2.4k\",\"3.1\",\"LP\",\"1/2\"]", "[0,0,3,8]", 0.8,
                "[[],[],[\"LP\",\"BP\",\"HP\"],[\"OFF\",\"4 BAR\",\"2 BAR\",\"1 BAR\",\"1/2\",\"1/4\",\"1/8\",\"1/16\"]]")
            "comp" -> slot(
                "[0.4,0.35,0.3,0.1,0.55,0.25]", "[\"THR\",\"RATIO\",\"REL\",\"GAIN\",\"ATK\",\"KNEE\"]",
                "[\"-16dB\",\"4.0:1\",\"250ms\",\"+2dB\",\"5.0ms\",\"3dB\"]", "[0,0,0,0,0,0]", 1.0,
                "[[],[],[],[],[],[]]", count = 6, gr = 4.5, extra = ",\"map\":[0,1,4,2,3,5]",
            )
            "vinyl" -> slot("[0.3,0.2,0.1,0.5]", "[\"CRACK\",\"NOISE\",\"WOW\",\"AGE\"]", "[\"30%\",\"20%\",\"10%\",\"50%\"]", "[0,0,0,0]", 1.0)
            "eq" -> slot("[0.6,0.5,0.4,0.43]", "[\"LOW\",\"MID\",\"FREQ\",\"HIGH\"]", "[\"+3.0dB\",\"0.0dB\",\"1.0k\",\"-2.0dB\"]", "[0,0,0,0]", 1.0)
            "chorus" -> slot("[0.3,0.5,0.2,0.7]", "[\"RATE\",\"DEPTH\",\"FDBK\",\"WIDTH\"]", "[\"1.6Hz\",\"50%\",\"14%\",\"70%\"]", "[0,0,0,0]", 0.5)
            "drive" -> slot("[0.4,0.7,0.0,0.0]", "[\"DRIVE\",\"TONE\",\"BITS\",\"RATE\"]", "[\"12dB\",\"9.5k\",\"OFF\",\"OFF\"]", "[0,0,10,6]", 1.0,
                "[[],[],[\"OFF\",\"12\",\"11\",\"10\",\"9\",\"8\",\"7\",\"6\",\"5\",\"4\"],[\"OFF\",\"22k\",\"16k\",\"11k\",\"8k\",\"6k\"]]")
            else -> slot("[0.5,0.5,0.5,0.5]", "[\"\",\"\",\"\",\"\"]", "[\"\",\"\",\"\",\"\"]", "[0,0,0,0]", 1.0)
        }
    }

    /** Contenido de las cadenas de la preview: pad A01 EQ, pad A06 DRIVE, pad A10 COMP, PGM A COMP, AUX A REVERB, AUX B DELAY, MASTER GEQ31 + COMP + LIMIT + VINYL. */
    private fun chainTypes(chain: Int): List<String> = when (chain) {
        0 -> listOf("eq", "off")
        5 -> listOf("drive", "off")
        9 -> listOf("comp", "off")
        128 -> listOf("comp", "off")
        136 -> listOf("reverb", "off", "off")
        137 -> listOf("delay", "off", "off")
        140 -> listOf("geq31", "comp", "limit", "vinyl")
        in 0..127, in 128..135 -> listOf("off", "off")
        in 136..139 -> listOf("off", "off", "off")
        else -> listOf("off", "off", "off", "off")
    }

    private fun strs(l: List<String>) = l.joinToString(",", "[", "]") { "\"$it\"" }

    /** Bloque `cpu` (M8) falso; con [guard] activo el guard de voces ha bajado a 16 voces. */
    fun cpuJson(guard: Boolean = true): String =
        if (guard) "{\"load\":0.62,\"peak\":0.91,\"overloads\":3,\"xruns\":1,\"voiceCap\":16,\"guardEvents\":2}"
        else "{\"load\":0.23,\"peak\":0.31,\"overloads\":0,\"xruns\":0,\"voiceCap\":32,\"guardEvents\":0}"

    /**
     * statusJson del mixer (M6.1) para el modo [mode] ("mixer" o "fx"): banco A, pad 6 seleccionado con EQ e insert
     * DRIVE, un mute, un solo opcional; AUX A = REVERB, AUX B = DELAY, MASTER = COMP + VINYL; [selChain]/[selSlot] es
     * la cadena con foco en la página FX (136 = AUX A por defecto).
     */
    fun mixerStatusJson(
        mode: String = "mixer", anySolo: Boolean = false, selChain: Int = 136, selSlot: Int = 0, fxPage: Int = 1,
        cpuGuard: Boolean = true,
    ): String {
        val ch = (0 until 16).joinToString(",") { i ->
            val vol = when (i) { 0 -> -4.0; 1 -> -7.5; 2 -> -60.0; 4 -> -10.0; 5 -> 0.0; 9 -> 3.0; 12 -> -2.0; else -> -6.0 - (i % 4) }
            val pan = when (i) { 4 -> -0.4; 5 -> 0.55; 10 -> 0.3; else -> 0.0 }
            val sa = if (i % 3 == 0) 0.25 else if (i == 5) 0.6 else 0.0
            val sb = if (i == 1 || i == 4) 0.4 else 0.0
            val sd = if (i == 5) 0.2 else 0.0
            val eq = if (i == 5) "[3.0,-2.0,1500.0,4.5]" else "[0,0,1000,0]"
            "{\"vol\":$vol,\"pan\":$pan,\"s\":[$sa,$sb,0,$sd],\"eq\":$eq,\"solo\":${anySolo && i == 1},\"ins\":${strs(chainTypes(i))}}"
        }
        val aux = (0 until 4).joinToString(",") { a ->
            "{\"ret\":${if (a == 1) -3.0 else 0.0},\"chain\":${strs(chainTypes(136 + a))}}"
        }
        val used = (0..140).sumOf { c -> chainTypes(c).count { it != "off" } }
        val label = when (selChain) {
            in 0..127 -> "PAD ${'A' + selChain / 16}${String.format(java.util.Locale.US, "%02d", selChain % 16 + 1)}"
            in 128..135 -> "PGM ${'A' + selChain - 128}"
            in 136..139 -> "AUX ${'A' + selChain - 136}"
            else -> "MASTER"
        }
        val selVol = when (selChain) { 5 -> 0.0; 128 -> -1.5; 137 -> -3.0; 140 -> -4.0; else -> 0.0 }
        val slots = chainTypes(selChain).joinToString(",") { fxSlotJson(it, fxPage) }
        val title = if (mode == "fx") "FX" else "MIXER"
        val mutes = (0 until 16).joinToString(",") { (it == 2).toString() }
        return """
        {"initialized":true,"transport":"playing","bpm":92.0,"bar":2,"beat":3,"loopBars":4,"bank":0,
         "page":{"mode":"$mode","title":"$title","focus":0,"modeMenu":false,"fields":[]},
         "selectedSlot":5,"padMutes":[$mutes],"stripMode":"focus","levels16":false,"lcdPalette":0,
         "cpu":${cpuJson(cpuGuard)},
         "mixer":{"anySolo":$anySolo,"fxUsed":$used,"fxMax":24,"ch":[$ch],
           "pgm":{"bank":0,"vol":-1.5,"ins":${strs(chainTypes(128))}},
           "aux":[$aux],
           "master":{"vol":-4.0,"chain":${strs(chainTypes(140))}},
           "sel":{"chain":$selChain,"slot":$selSlot,"label":"$label","vol":$selVol,"slots":[$slots]}}}
        """.trimIndent()
    }

    /**
     * statusJson en BEAT FX (M7): un efecto activo ([active], índice de pad 0..15; por defecto 6 = REVERSE, mantenido) y
     * otro pendiente ([pending], por defecto 11 = GATE16 esperando su límite de rejilla). -1 = ninguno.
     */
    fun beatFxStatusJson(
        active: Int = 6, pending: Int = 11, held: List<Int> = listOf(6), quant: Int = 1, latch: Boolean = false, wet: Double = 0.8,
        page: Int = 1, len: Int = 2, activeList: List<Int> = listOf(6, 13), pendingList: List<Int> = listOf(11), multi: Boolean = true,
        ctl: Double = 0.5, ctlTouching: Boolean = false,
    ): String {
        val pads = BeatFxDefaults.pads.joinToString(",") { "{\"id\":\"${it.id}\",\"name\":\"${it.name}\",\"fam\":${it.fam}}" }
        val pads2 = BeatFxDefaults.pads2.joinToString(",") { "{\"id\":\"${it.id}\",\"name\":\"${it.name}\",\"fam\":${it.fam}}" }
        val lenLabels = BeatFxDefaults.LEN_LABELS.joinToString(",") { "\"$it\"" }
        return """
        {"initialized":true,"transport":"playing","bpm":92.0,"bar":2,"beat":3,"loopBars":4,"bank":0,
         "page":{"mode":"beatfx","title":"BEAT FX","focus":0,"modeMenu":false,"fields":[]},
         "selectedSlot":5,"padMutes":[false,false,false,false,false,false,false,false,false,false,false,false,false,false,false,false],
         "stripMode":"focus","levels16":false,"lcdPalette":0,
         "beatfx":{"active":$active,"pending":$pending,"activeList":${activeList.joinToString(",", "[", "]")},"pendingList":${pendingList.joinToString(",", "[", "]")},"multi":$multi,"ctl":$ctl,"ctlTouching":$ctlTouching,"held":${held.joinToString(",", "[", "]")},"quant":$quant,"latch":$latch,"wet":$wet,
           "pads":[$pads],"pads2":[$pads2],"page":$page,"len":$len,"lenLabels":[$lenLabels],
           "ctlLabel":"${if (active == 16) "SPEED" else "WET"}"}}
        """.trimIndent()
    }

    val kit = listOf(
        "kick", "snare", "clap", "rim", "hat_closed", "hat_open", "tom_hi", "tom_mid",
        "tom_lo", "cowbell", "shaker", "crash", "bass_C2", "bass_Eb2", "bass_F2", "bass_G2",
    )

    fun peaks(n: Int) = FloatArray(n) { i ->
        val e = kotlin.math.exp(-((i % 24) / 7.0)).toFloat()
        (e * (0.55f + 0.45f * kotlin.math.abs(kotlin.math.sin(i * 1.9f)))).coerceIn(0f, 1f)
    }
}
