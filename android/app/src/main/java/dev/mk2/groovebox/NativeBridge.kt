package dev.mk2.groovebox

import android.media.midi.MidiDevice

/**
 * Puente JNI con libmk2jni.so (src/main/cpp/jni_bridge.cpp). Todas las llamadas se serializan en el
 * lado C++ con un mutex; no llames desde el hilo principal a las que pueden tardar (init, shutdown,
 * attachMidi, loadKitFolder).
 */
object NativeBridge {
    init {
        System.loadLibrary("mk2jni")
    }

    /**
     * Crea Groovebox, abre el audio (AAudio), carga el kit de prueba, conecta la biblioteca (browser) y restaura el
     * autosave si existe. [projectsDir] = getExternalFilesDir("projects") (ruta real escribible). Idempotente.
     * Requiere LibraryManager.init(context) ya hecho (la biblioteca llama a LibraryBridge por JNI).
     */
    external fun init(filesDir: String, projectsDir: String): Boolean

    /** silence -> 100 ms -> parar audio -> detachController -> cerrar AMidi -> destruir. Idempotente. */
    external fun shutdown()

    /** devOutPort: puerto de salida del MK2 (MK2 -> app). devInPort: puerto de entrada (app -> MK2). */
    external fun attachMidi(device: MidiDevice, devOutPort: Int, devInPort: Int): Boolean
    /**
     * deviceGone = true cuando el MK2 ya no está: marca el transporte como muerto y omite la limpieza
     * visual (pads/LEDs/LCD). false = apagado normal con el dispositivo presente.
     */
    external fun detachMidi(deviceGone: Boolean)

    /** Nombre del dispositivo MIDI que se muestra en statusJson().midi.name. */
    external fun setMidiName(name: String)

    /** Vacío = MIDI sano; si no, el error de envío/recepción del transporte (p. ej. servidor MIDI muerto). */
    external fun midiError(): String

    external fun play()
    external fun stop()
    external fun toggleRecord()
    external fun setBpm(bpm: Double)
    external fun setBank(bank: Int)

    /** Carga los .wav de [path] en el banco A. Cadena vacía = OK; si no, el error. */
    external fun loadKitFolder(path: String): String

    // --- UI de pantalla (slot = ABSOLUTO 0..127 = banco*16 + pad; grid = indice de Grid 0..7:
    //     1/4, 1/4T, 1/8, 1/8T, 1/16, 1/16T, 1/32, 1/32T). No hacen nada si el motor no esta iniciado. ---
    external fun padDown(slot: Int, velocity: Int)
    external fun padUp(slot: Int)
    /**
     * Golpe con modificadores explicitos: [tune] semitonos -48..48, [cutoff] 0 = el del pad o 1..255 = corte
     * absoluto (log, 40 Hz a 18 kHz), [length] 0 = completo o 1..255 = fraccion de la duracion. Se graban con
     * el evento. Es para tocar los pads con 16 LEVELS aplicado desde la tablet (slot = el de 16 LEVELS); es
     * opcional: con 16 LEVELS activo, [padDown] normal ya aplica el tipo en el nucleo.
     */
    external fun padDownMod(slot: Int, velocity: Int, tune: Int, cutoff: Int, length: Int)
    /** Activa/desactiva 16 LEVELS sobre el pad seleccionado (como el boton del MK2). */
    external fun toggleLevels16()
    /** "vel", "tune", "filter" o "decay" (statusJson().levels16Type). Cualquier otro valor se ignora. */
    external fun setLevels16Type(type: String)
    /**
     * Escala de 16 LEVELS TUNE por id: "chromatic", "major", "minor", "harmonic_minor", "melodic_minor", "dorian",
     * "phrygian", "lydian", "mixolydian", "locrian", "penta_major", "penta_minor", "blues", "hirajoshi",
     * "whole_tone" (statusJson().scale). Cualquier otro valor se ignora.
     */
    external fun setScale(id: String)
    /** Tonica de la escala, 0..11 = C..B (statusJson().root). */
    external fun setRoot(root: Int)
    /** Octava de la escala, -2..+2 (statusJson().oct). */
    external fun setOct(oct: Int)
    external fun playFromStart()
    external fun toggleFullLevel()
    /** Latch desde la UI; el NOTE REPEAT mantenido del MK2 tambien lo activa. */
    external fun setNoteRepeat(active: Boolean, grid: Int)
    external fun tapTempo()
    external fun setQuantize(on: Boolean, grid: Int)
    /** 50..75 %. */
    external fun setSwing(percent: Float)
    /** 0 off, 1 rec, 2 on (como SHIFT+TAP del MK2). */
    external fun setClickMode(mode: Int)
    /** Deshace un nivel (hasta 16). Sin niveles no hace nada. */
    external fun undo()
    /** Rehace un nivel deshecho; cualquier cambio nuevo vacia la pila de redo. */
    external fun redo()
    /** true al pulsar (mantener), false al soltar. */
    external fun setErase(held: Boolean)
    external fun clearSequence()
    /** 1/2/4/8, solo con el transporte parado. */
    external fun setLengthBars(bars: Int)
    /** 16 nombres del banco en orden de slot (pad 1..16); "" = vacio. */
    external fun bankNames(bank: Int): Array<String>
    /** Picos 0..1 por bloque del sample del slot; array vacio si no hay sample. Puede tardar ~ms. */
    external fun slotPeaks(slot: Int, buckets: Int): FloatArray
    /** 16 contadores de disparos del banco (cambian cuando suena el pad, tambien por la secuencia). */
    external fun triggerCounts(bank: Int): IntArray

    // --- Paginas y campos (el modelo vive en el nucleo; el MK2 y la tablet comparten el mismo estado).
    //     Todas son seguras sin motor iniciado. ---
    /** Ids: main, sample, recin, browse, program, seq, step, song, mixer, padmute, trackmute, nextseq, settings, machine. */
    external fun setMode(mode: String)
    /** Da el foco al campo [index] de la pagina actual (solo campos editables). */
    external fun focusField(index: Int)
    /** Ajusta el campo (jog); [fine] = ajuste fino (SHIFT + jog). Tambien enfoca ese campo. */
    external fun adjustField(index: Int, delta: Int, fine: Boolean)
    /** Valor por defecto del campo (SHIFT + pulsar el jog). Tambien enfoca ese campo. */
    external fun fieldDefault(index: Int)
    /** "Enter" del campo con foco (pulsar el jog). */
    external fun pressEnter()
    /** Silencia / activa el slot (absoluto 0..127). */
    external fun toggleSlotMute(slot: Int)
    /** 0 verde, 1 ambar, 2 azul (LCD del MK2). */
    external fun setLcdPalette(palette: Int)
    /** Selecciona el pad (slot absoluto) sin hacerlo sonar. */
    external fun selectSlot(slot: Int)

    // --- Edicion y troceo de samples (M3-A; pagina "sample"). Operan sobre el pad seleccionado (selectSlot); los frames
    //     son del sample (statusJson().sampleEdit.rate). El analisis de transitorios, apply y crop corren en el
    //     trabajador del nucleo (sampleEdit.busy). `slices` = frames de INICIO de cada slice, el primero es start.
    //     Los indices empiezan en 0. Editar los cortes a mano pasa el troceo a "manual". ---
    external fun sampleSetStart(frame: Int)
    external fun sampleSetEnd(frame: Int)
    external fun sliceAdd(frame: Int)
    /** El corte 0 (start) no se quita. */
    external fun sliceRemove(index: Int)
    external fun sliceMove(index: Int, frame: Int)
    /** Deja solo el corte de start. */
    external fun sliceClear()
    /** [mode] = "equal" | "trans" | "bpm" | "manual" | "live" | "trim" (solo si el pad es un corte: sampleEdit.trimAvail);[count] 2..64, [sens] 0..100 (%), [bars] 1..16. */
    external fun sampleChop(mode: String, count: Int, sens: Float, bars: Int)
    external fun sampleSelectSlice(index: Int)
    external fun sampleSetCursor(frame: Int)
    /** [destSlot] absoluto 0..127 (< 0 = sampleEdit.dest); [mode] = "pads" | "new". Sin confirmacion (la confirma la tablet). */
    external fun sampleApply(destSlot: Int, mode: String)
    /** Recorte destructivo a start..end (respaldo de un nivel; se deshace con el campo `undo`). Sin confirmacion. */
    external fun sampleCrop()
    /** Audicion por el canal de preescucha: index >= 0 = ese slice, -1 = region completa, -2 = parar. No se graba. */
    external fun sampleAudition(index: Int)
    // --- LIVE CHOP (sampleChop("live")): preescucha de start..end por el canal de preescucha; golpes = marcadores. ---
    /** Lanza / para la preescucha LIVE (no toca el transporte). Estado en sampleEdit.livePlaying / playhead. */
    external fun sampleLiveToggle()
    /** Con la preescucha sonando pone un marcador en el cabezal para el pad [pad] 0..15 (-1 = el primer pad libre); parada, audiciona. */
    external fun sampleLiveHit(pad: Int)
    /** Quita el ultimo marcador colocado. */
    external fun sampleLiveUndo()
    /** Ajuste de cada golpe al transitorio / cruce por cero (por defecto true). */
    external fun sampleSetSnap(on: Boolean)
    /** MANUAL / LIVE: true = THRU (pad parado = play desde su region hasta end), false = SLICE (solo su region). */
    external fun sampleSetThru(on: Boolean)
    external fun sampleSetChoke(on: Boolean)
    /** STRETCH del pad [slot] (0..127): [mode] "off" | "tape" | "beats" | "smooth". Estado en sampleEdit.stretch*. */
    external fun padSetStretch(slot: Int, mode: String)
    /** Largo del STRETCH en compases: 0.25, 0.5, 1, 2, 3, 4, 6, 8 o 16. */
    external fun padSetStretchBars(slot: Int, bars: Float)
    /** TRIM (sampleEdit.trim): true = mover start/end del pad arrastra el borde adyacente de los pads vecinos (por defecto true). */
    external fun sampleSetLink(on: Boolean)
    /** Como sampleAudition pero solo esa region, sin play-through (en LIVE index = pad 0..15). */
    external fun sampleAuditionSlice(index: Int)
    /** Picos absolutos 0..1 por bucket de [fromFrame, toFrame); array vacio si no hay sample o el rango es nulo. */
    external fun slotPeaksRange(slot: Int, fromFrame: Int, toFrame: Int, buckets: Int): FloatArray

    // --- Browser de samples y proyectos (contrato M2; el modelo vive en el nucleo, ver core/README.md).
    //     Son seguras sin motor iniciado. El estado llega en statusJson().browse y .project. Las que esperan al
    //     trabajador (saveProject, loadProject, listProjects, flushAutosave) llamalas desde un hilo de fondo. ---
    /** Cambia de raiz (indice en browse.roots; la ultima es PROYECTOS). */
    external fun browseSetRoot(index: Int)
    /** [index] = browse.offset + posicion en entries (lista filtrada): carpeta entra, audio carga, proyecto carga. */
    external fun browseOpen(index: Int)
    external fun browseUp()
    /** Mueve la seleccion y dispara la preescucha (150 ms). */
    external fun browseSelect(index: Int)
    /** Carga el audio en el slot absoluto 0..127 (lo selecciona, no suena). */
    external fun browseLoadToSlot(index: Int, slot: Int)

    /** Carga el archivo [id] (id de biblioteca) en el pad [slot]; con [openSample] termina en la pagina SAMPLE. */
    external fun loadFileToSlot(id: String, name: String, slot: Int, openSample: Boolean): Boolean
    external fun browseSetFilter(text: String)
    external fun browsePreviewEnabled(enabled: Boolean)
    /** "" = el nombre actual o PROJ_001...; devuelve el nombre usado. */
    external fun saveProject(name: String): String
    /** [id] = el de listProjects(). */
    external fun loadProject(id: String)
    /** Proyecto nuevo en blanco (M7 §6). Sin confirmación (la pide la UI si hay cambios sin guardar); asíncrono. */
    external fun newProject()
    /** Elementos "id\u001Fname". */
    external fun listProjects(): Array<String>
    /** Guarda el autosave ahora si hay cambios (espera al trabajador). */
    external fun flushAutosave()
    /** Vuelve a llamar a setMediaLibrary (raices nuevas o quitadas); reinicia el browser. */
    external fun libraryRefresh()

    // --- REC IN (M4: samplear). El estado llega en statusJson().recIn y los campos editables en page.fields de
    //     "recin" (adjustField). Seguras sin motor iniciado. ---
    /** Como el boton REC del MK2 en REC IN: arma, empieza o para y guarda segun el estado. */
    external fun recArm()
    /** Para y guarda la toma en curso (no hace nada si no hay). */
    external fun recStop()
    /** Cancela (armado o grabando) sin guardar. */
    external fun recCancel()
    /** Onda 0..1 (picos por bloque) de lo grabado hasta ahora; vacio si no hay toma. */
    external fun recPeaks(buckets: Int): FloatArray
    /** Lista de entradas de audio (la llama Kotlin): elementos "id\u001Fname\u001Ftype". El id 0 = por defecto. */
    external fun setInputDevices(devices: Array<String>)
    /** Estado del permiso RECORD_AUDIO (lo llama Kotlin). Sin permiso, armar INPUT da "SIN PERMISO DE MICROFONO". */
    external fun recPermission(granted: Boolean)

    /** Extra: el servicio no pudo ponerse en primer plano con el tipo microphone; cancela la toma INPUT con este error. */
    external fun recFail(message: String)
    /** Extra: hay una toma con fuente INPUT armada o grabando (el servicio sube/baja el tipo microphone). Barata. */
    external fun recInputActive(): Boolean

    // --- Secuencias, edicion de eventos, song y exportar (M5-A). El estado llega en statusJson().seq y los campos
    //     de las paginas "seq", "step", "nextseq" y "song" en page.fields. Seguras sin motor iniciado. ---
    /** Cambia a la secuencia 0..15: parado = ya; en marcha = se pone en cola (NEXT) y cambia al acabar el loop. */
    external fun seqSelect(index: Int)
    external fun seqCopy(src: Int, dst: Int)
    external fun seqClear(index: Int)
    /** Bifurca la secuencia activa en la siguiente libre y pasa a ella (parado = ya; en marcha = NEXT). */
    external fun seqFork()
    /** Dobla (x2) el largo y el contenido de la secuencia activa; un solo undo lo deshace. */
    external fun seqDouble()
    /**
     * Carga el archivo [id] en el pad [slot] (< 0 = uno vacio) y abre SAMPLE. Identificador > 0 para [loadResult],
     * -1 (no se puede) o -2 (no quedan pads vacios).
     */
    external fun loadFileTracked(id: String, name: String, slot: Int): Int
    /** "" mientras no ha terminado, "OK" o el motivo del fallo de esa carga. */
    external fun loadResult(ticket: Int): String
    /** Compases de la secuencia activa (1, 2, 4, 8, 16 o 32); solo con el transporte parado. */
    external fun seqSetLength(bars: Int)
    /** Extra: nombre de la secuencia [index] (vacio = "SEQnn"). */
    external fun seqRename(index: Int, name: String)
    /** [tick, slot, vel, durTicks, tune, cutoff, length] x N de la secuencia activa con fromTick <= tick < toTick. */
    external fun seqEvents(fromTick: Int, toTick: Int): IntArray
    external fun eventAdd(slot: Int, tick: Int, vel: Int, durTicks: Int)
    /** Borra los eventos de ese slot en ese tick (+-1 tick). */
    external fun eventRemove(slot: Int, tick: Int)
    external fun eventSetVel(slot: Int, tick: Int, vel: Int)
    external fun eventMove(slot: Int, tick: Int, newTick: Int)
    external fun songSetMode(on: Boolean)
    external fun songSetLoop(on: Boolean)
    external fun songInsert(pos: Int, seq: Int, reps: Int)
    external fun songRemove(pos: Int)
    external fun songSet(pos: Int, seq: Int, reps: Int)
    /** M7.2: mueve el cursor de SONG (el paso en edicion; lo comparten el MK2 y la tablet). */
    external fun songSetCursor(pos: Int)
    /** M7.2: reordena (el paso [from] pasa a [to]; el cursor lo sigue). */
    external fun songMove(from: Int, to: Int)
    /** M7.2: deshace / rehace las ediciones de la canción (16 niveles). */
    external fun songUndo()
    external fun songRedo()
    /** [what] = "seq" (la secuencia activa x [loops], 1..16) o "song"; render offline en el nucleo, 2 s de cola. */
    external fun exportWav(what: String, loops: Int)

    // M6.1 Mixer tipo MPC (docs/m6.1-mixer-pro.md §3). implementado en jni_bridge.cpp (M6.1-B)
    /** Vol del pad en dB (-60..+6). */
    external fun mixSetVol(slot: Int, db: Float)
    /** Pan -1..1. */
    external fun mixSetPan(slot: Int, pan: Float)
    /** [aux] 0..3 = A..D; [amount] 0..1. */
    external fun mixSetSend(slot: Int, aux: Int, amount: Float)
    external fun mixSetSolo(slot: Int, on: Boolean)
    /**
     * EQ paramétrico de 4 bandas del pad (valores reales, no normalizados). [band] 0..3: [param] 0 TYPE (0 LOW CUT, 1 LOW SHELF,
     * 2 BELL, 3 HIGH SHELF, 4 HIGH CUT, 5 NOTCH), 1 FREQ Hz (20..20000), 2 GAIN dB (±18), 3 Q (0,3..10), 4 ON (0/1).
     * [band] -1 = el EQ entero: [param] 4 = ON / bypass, 5 = valores por defecto.
     */
    external fun mixSetEq(slot: Int, band: Int, param: Int, value: Float)
    /** Vol del programa (banco 0..7) en dB. */
    external fun pgmSetVol(bank: Int, db: Float)
    /** [chain] 0..127 pad, 128..135 programa, 136..139 AUX, 140 MASTER; [type] "off"|"eq"|"filter"|"comp"|"drive"|"chorus"|"delay"|"reverb"|"vinyl". El aviso FX FULL sale en "message". */
    external fun fxSetType(chain: Int, slot: Int, type: String)
    /** [index] 0..31 = parámetro, 32 = mix (M8: antes 0..3 y 4 = mix); [value] 0..1. */
    external fun fxSetParam(chain: Int, slot: Int, index: Int, value: Float)
    /** Intercambia dos slots de la cadena. */
    external fun fxSwap(chain: Int, a: Int, b: Int)
    /** [aux] 0..3 = retorno del AUX; 4 = vol master (dB). */
    external fun fxSetReturn(aux: Int, db: Float)
    /** Cadena y slot con foco en la página FX (sincroniza MK2 y tablet). */
    external fun fxSelect(chain: Int, slot: Int)
    /** 30 valores: 16 pads del banco, AUX A..D L/R (8), PGM del banco L/R (2), MASTER L/R (2), cpu, fxUsed. */
    external fun mixerMeters(bank: Int): FloatArray

    // M8 Mezcla pro (docs/m8-mezcla-pro.md §4): implementado en jni_bridge.cpp (M8-B).
    /** Página de parámetros (1..N) del efecto del slot; solo tiene efecto si el tipo tiene más de 4 parámetros. */
    external fun fxSetPage(chain: Int, slot: Int, page: Int)
    /** Banda seleccionada del GEQ (0..N-1), para sincronizar con el MK2 (jog, LCD). */
    external fun geqSelectBand(band: Int)
    /** Prueba de estrés de [seconds] s (16 pads a 1/16, vel 100, sin grabar); el estado llega en statusJson().stress. */
    external fun stressTest(seconds: Int)

    // BEAT FX (M7): implementado en jni_bridge.cpp (M7-B).
    /** Pulsar o soltar el pad [pad] (0..15) en modo BEAT FX, igual que un pad del MK2. */
    external fun beatFxPad(pad: Int, down: Boolean)
    /** Página 2 (SHIFT en el MK2): pad 0 = OFF, pad 1 = LOOPER, el resto vacíos. */
    external fun beatFxPad2(pad: Int, down: Boolean)
    /** Longitud del LOOPER: 0 1/16, 1 1/8, 2 1/4, 3 1/2, 4 BAR. */
    external fun beatFxSetLen(index: Int)
    /**
     * Probador de LEDs (DIAG). Con [target] < 0 los 4 botones de banco del MK2 muestran [value] (0..127); con [staircase],
     * value + i. Con [target] >= 0 (nota del botón) solo ese botón muestra [value] y los bancos siguen normales.
     */
    external fun ledProbe(value: Int, staircase: Boolean, target: Int)
    /** LEDs de reposo del MK2: true = TENUE (botones con función en nivel 1), false = APAGADO (nivel 0). */
    external fun ledIdleDim(dim: Boolean)
    /** Apaga el probador: vuelven los LEDs de banco normales. */
    external fun ledProbeOff()
    /** Toque en la tablet: reinicia el reposo del MK2 y quita su salvapantallas (la UI lo limita a 1 por segundo). */
    external fun userActivity()
    /** 0 OFF, 1 1/16, 2 1/8, 3 1/4, 4 BAR. */
    external fun beatFxSetQuant(index: Int)
    external fun beatFxSetLatch(on: Boolean)
    /** [wet] 0..1. */
    external fun beatFxSetWet(wet: Float)
    /** [x] 0..1 posición del strip; [touching] true mientras se toca. */
    external fun beatFxSetCtl(x: Float, touching: Boolean)
    /** M7.2: página activa de BEAT FX (1 | 2), la misma que los botones de banco A / B del MK2; se guarda en el proyecto. */
    external fun beatFxSetPage(page: Int)
    /** M7.2: varios efectos a la vez (1 TIEMPO + 3 PROC); apagarlo vuelve a un solo efecto. Cambiarlo suelta todo. */
    external fun beatFxSetMulti(on: Boolean)

    /** Estado completo en JSON (ver jni_bridge.cpp). */
    external fun statusJson(): String
}
