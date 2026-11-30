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

    /** Crea Groovebox y abre el audio (AAudio). Idempotente. */
    external fun init(filesDir: String): Boolean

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
    /** Ids: main, sample, recin, browse, program, seq, step, song, mixer, padmute, trackmute, nextseq, settings. */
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

    /** Estado completo en JSON (ver jni_bridge.cpp). */
    external fun statusJson(): String
}
