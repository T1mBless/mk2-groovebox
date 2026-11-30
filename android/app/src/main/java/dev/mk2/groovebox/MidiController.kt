package dev.mk2.groovebox

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbManager
import android.media.midi.MidiDevice
import android.media.midi.MidiDeviceInfo
import android.media.midi.MidiDeviceStatus
import android.media.midi.MidiManager
import android.media.midi.MidiOutputPort
import android.media.midi.MidiReceiver
import android.os.Build
import android.os.Handler
import android.os.HandlerThread
import android.os.SystemClock
import android.util.Log
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean

/** Estado del MK2 visible para la UI (el controlador vive en el servicio). */
data class MidiUiState(
    val connected: Boolean = false,   // puertos abiertos y prestados al núcleo C++
    val detecting: Boolean = false,   // MK2 abierto, esperando un pad para elegir el puerto
    val present: Boolean = false,     // MK2 enumerado por MidiManager
    val name: String = "",
    val outNames: List<String> = emptyList(), // puertos de salida del MK2 (MK2 -> app)
    val inNames: List<String> = emptyList(),  // puertos de entrada del MK2 (app -> MK2)
    val outSel: Int = -1,
    val inSel: Int = -1,
    val how: String = "",             // cómo se eligieron los puertos
    val error: String = "",
)

/**
 * Detecta el MPC Studio MK2 y le presta los puertos al núcleo C++ con NativeBridge.attachMidi.
 *
 * Elección de puertos, por orden: (1) un puerto con "Public" en el nombre; (2) la elección guardada
 * (SharedPreferences); (3) 0/0 (confirmado en el MK2 real). La autodetección por actividad (se
 * escuchan los puertos de salida y el primero que recibe 0x99 gana, 10 s de plazo) solo corre con el
 * botón "Detectar puerto" o si el attach falla; un acierto se guarda.
 *
 * Conexión: WATCHDOG por sondeo cada 1 s (los callbacks de MidiManager y los broadcasts USB no son
 * fiables en la Lenovo TB330FU / ZUI). Cada tick mira UsbManager.getDeviceList() (VID 0x09E8; el
 * deviceName cambia en cada enchufe):
 *  - USB ausente, o deviceName distinto al de la conexión actual -> desconecta (cierra el MidiDevice);
 *  - USB presente y sin conexión -> currentDevices() -> tryConnect (reintento cada >= 1 s);
 *  - conectado con error nativo (midiError) -> reconecta (como mucho cada 2 s);
 *  - openDevice sin respuesta en 3 s -> abandona el intento y reintenta.
 * Los callbacks y el receptor USB solo fuerzan un tick inmediato.
 *
 * Todo ocurre en un hilo propio (HandlerThread). Cada openDevice se cierra siempre; el contador `gen`
 * descarta las aperturas asíncronas obsoletas (se cierran al llegar).
 */
class MidiController(context: Context, private val onState: (MidiUiState) -> Unit) {
    private val tag = "MK2"
    private val appContext = context.applicationContext
    private val manager = appContext.getSystemService(Context.MIDI_SERVICE) as MidiManager
    private val usbManager = appContext.getSystemService(Context.USB_SERVICE) as UsbManager
    private val prefs = appContext.getSharedPreferences("mk2_midi", Context.MODE_PRIVATE)
    private val thread = HandlerThread("mk2-midi").apply { start() }
    private val handler = Handler(thread.looper)

    // Solo se tocan desde el hilo `handler`.
    private var wantedId = -1 // id del dispositivo que estamos abriendo o tenemos abierto
    private var gen = 0       // se incrementa en cada intento de apertura y en cada desconexión
    private var device: MidiDevice? = null
    private var started = false
    private var usbPresent = true // último resultado del sondeo USB
    private var forceDetect = false // el botón "Detectar" pide autodetección en la próxima conexión
    private var state = MidiUiState()
    private var connectedUsbName: String? = null // deviceName USB con el que se abrió la conexión actual
    private var openStartMs = 0L
    private var nextAttemptMs = 0L
    private var lastErrorReconnectMs = -10_000L
    private val stopped = AtomicBoolean(false)
    private val detectPorts = mutableListOf<MidiOutputPort>()
    private val detectTimeout = Runnable { finishDetection(null) }
    private val lastLog = HashMap<String, String>()

    private fun now() = SystemClock.elapsedRealtime()

    /** Registra solo si el mensaje de esa clave cambió (evita inundar logcat desde el sondeo). */
    private fun logChange(key: String, msg: String) {
        if (lastLog[key] != msg) {
            lastLog[key] = msg
            Log.i(tag, msg)
        }
    }

    private val callback = object : MidiManager.DeviceCallback() {
        override fun onDeviceAdded(info: MidiDeviceInfo) {
            Log.i(tag, "MIDI: onDeviceAdded id=${info.id} ${describe(info)}")
            requestTick()
        }

        override fun onDeviceRemoved(info: MidiDeviceInfo) {
            Log.i(tag, "MIDI: onDeviceRemoved id=${info.id}")
            if (info.id == wantedId) disconnect("dispositivo retirado (callback)", deviceGone = true)
            requestTick()
        }

        override fun onDeviceStatusChanged(status: MidiDeviceStatus) {
            val info = status.deviceInfo
            val ins = (0 until info.inputPortCount).map { status.isInputPortOpen(it) }
            val outs = (0 until info.outputPortCount).map { status.getOutputPortOpenCount(it) }
            Log.i(tag, "MIDI: onDeviceStatusChanged id=${info.id} inputPortOpen=$ins outputPortOpenCount=$outs")
        }
    }

    private val usbReceiver = object : BroadcastReceiver() {
        override fun onReceive(c: Context, intent: Intent) {
            val dev: UsbDevice? = if (Build.VERSION.SDK_INT >= 33) {
                intent.getParcelableExtra(UsbManager.EXTRA_DEVICE, UsbDevice::class.java)
            } else {
                @Suppress("DEPRECATION") intent.getParcelableExtra(UsbManager.EXTRA_DEVICE)
            }
            // Intent crudo ANTES de filtrar, para saber si llega.
            Log.i(tag, "USB: broadcast ${intent.action} vid=${dev?.vendorId} pid=${dev?.productId} name=${dev?.deviceName}")
            requestTick()
        }
    }

    private val tickRunnable = Runnable { tick() }

    /** Fuerza un tick inmediato del watchdog (se reprograma solo a 1 s). */
    private fun requestTick() {
        handler.removeCallbacks(tickRunnable)
        handler.post(tickRunnable)
    }

    private fun findUsb(): UsbDevice? {
        val all = try {
            usbManager.deviceList.values.toList()
        } catch (e: Exception) {
            logChange("usbErr", "USB: getDeviceList falló: $e")
            return null
        }
        val mk2 = all.firstOrNull { it.vendorId == MK2_VID }
        logChange(
            "usb",
            "USB: ${all.size} dispositivos; MK2 (vid 0x09E8): " +
                (mk2?.let { "${it.deviceName} pid=${it.productId}" } ?: "ausente"),
        )
        return mk2
    }

    private fun tick() {
        handler.removeCallbacks(tickRunnable)
        if (!started) return
        handler.postDelayed(tickRunnable, 1000)
        val t = now()
        val usb = findUsb()
        val usbName = usb?.deviceName
        usbPresent = usb != null

        if (usb == null) {
            if (wantedId >= 0 || device != null) disconnect("USB ausente (sondeo)", deviceGone = true)
            if (state.present) publish(MidiUiState())
            return
        }
        val busy = wantedId >= 0 || device != null
        if (busy && connectedUsbName != null && usbName != connectedUsbName) {
            disconnect("deviceName USB cambió $connectedUsbName -> $usbName (sondeo)", deviceGone = true)
        }

        if (state.connected) {
            val err = NativeBridge.midiError()
            if (err.isNotEmpty() && t - lastErrorReconnectMs >= 2000) {
                lastErrorReconnectMs = t
                Log.w(tag, "MIDI: error nativo '$err': reconectando")
                disconnect("error nativo", deviceGone = true)
                nextAttemptMs = t + 250
            }
            return
        }
        if (state.detecting) return
        if (wantedId >= 0) {
            if (t - openStartMs > OPEN_TIMEOUT_MS) {
                Log.w(tag, "MIDI: openDevice sin respuesta en $OPEN_TIMEOUT_MS ms, abandonando el intento")
                gen++
                wantedId = -1
                nextAttemptMs = t + 1000
            }
            return
        }
        if (t < nextAttemptMs) return
        nextAttemptMs = t + 1000 // reintento como pronto en 1 s (backoff)
        val devs = currentDevices()
        logChange(
            "devs",
            "MIDI: MidiManager lista ${devs.size}: " +
                devs.joinToString { "id=${it.id} '${prop(it, MidiDeviceInfo.PROPERTY_NAME)}'" },
        )
        val mk2 = devs.firstOrNull { isMk2(it) }
        if (mk2 == null) {
            logChange("skip", "MIDI: USB presente ($usbName) pero MidiManager no lista el MK2: reintentando")
            return
        }
        tryConnect(mk2, usbName)
    }

    private fun publish(s: MidiUiState) {
        state = s
        onState(s)
    }

    fun start() {
        handler.post {
            if (started) return@post
            started = true
            manager.registerDeviceCallback(callback, handler)
            val f = IntentFilter().apply {
                addAction(UsbManager.ACTION_USB_DEVICE_ATTACHED)
                addAction(UsbManager.ACTION_USB_DEVICE_DETACHED)
            }
            if (Build.VERSION.SDK_INT >= 33) {
                appContext.registerReceiver(usbReceiver, f, null, handler, Context.RECEIVER_EXPORTED)
            } else {
                appContext.registerReceiver(usbReceiver, f, null, handler)
            }
            Log.i(tag, "MIDI: controlador iniciado (watchdog 1 s, callback MidiManager y receptor USB registrados)")
            requestTick()
        }
    }

    /** Borra la elección guardada y fuerza la autodetección (toca un pad). */
    fun redetect() {
        prefs.edit().clear().apply()
        Log.i(tag, "MIDI: elección borrada, nueva autodetección")
        handler.post {
            forceDetect = true
            reconnectNow("nueva detección")
        }
    }

    /** Fija y guarda los puertos (índices de dispositivo) y reconecta. */
    fun setPorts(out: Int, inp: Int) {
        prefs.edit().putInt(KEY_OUT, out).putInt(KEY_IN, inp).apply()
        Log.i(tag, "MIDI: el usuario fija puertos out=$out in=$inp")
        handler.post { reconnectNow("cambio de puertos") }
    }

    private fun reconnectNow(reason: String) {
        if (!started) return
        if (wantedId >= 0 || device != null) disconnect(reason, deviceGone = false)
        nextAttemptMs = 0
        requestTick()
    }

    /** Desconecta, suelta callback y receptor y detiene el hilo. Bloquea hasta terminar (no llamar desde el hilo MIDI). */
    fun stop() {
        if (!stopped.compareAndSet(false, true)) return
        val done = CountDownLatch(1)
        handler.post {
            if (started) {
                started = false
                manager.unregisterDeviceCallback(callback)
                try { appContext.unregisterReceiver(usbReceiver) } catch (_: Exception) {}
            }
            handler.removeCallbacks(tickRunnable)
            disconnect("detenido", deviceGone = !usbPresent)
            done.countDown()
        }
        done.await(3, TimeUnit.SECONDS)
        thread.quitSafely()
    }

    @Suppress("DEPRECATION")
    private fun currentDevices(): List<MidiDeviceInfo> {
        val a = if (Build.VERSION.SDK_INT >= 33) {
            manager.getDevicesForTransport(MidiManager.TRANSPORT_MIDI_BYTE_STREAM).toList()
        } else {
            manager.devices.toList()
        }
        if (a.isNotEmpty() || Build.VERSION.SDK_INT < 33) return a
        // Respaldo: la API antigua puede listar dispositivos que la de transporte aún no devuelve.
        return manager.devices.toList()
    }

    private fun prop(info: MidiDeviceInfo, key: String): String = info.properties.getString(key) ?: ""

    private fun describe(info: MidiDeviceInfo) =
        "nombre='${prop(info, MidiDeviceInfo.PROPERTY_NAME)}' producto='${prop(info, MidiDeviceInfo.PROPERTY_PRODUCT)}' " +
            "fabricante='${prop(info, MidiDeviceInfo.PROPERTY_MANUFACTURER)}' in=${info.inputPortCount} out=${info.outputPortCount}"

    private fun isMk2(info: MidiDeviceInfo): Boolean = listOf(
        MidiDeviceInfo.PROPERTY_NAME, MidiDeviceInfo.PROPERTY_PRODUCT, MidiDeviceInfo.PROPERTY_MANUFACTURER,
    ).any { prop(info, it).contains("MPC Studio", ignoreCase = true) }

    private fun portNames(info: MidiDeviceInfo, type: Int): List<String> =
        info.ports.filter { it.type == type }.sortedBy { it.portNumber }.map { it.name ?: "" }

    private fun tryConnect(info: MidiDeviceInfo, usbName: String?) {
        if (wantedId >= 0) {
            logChange("skip", "MIDI: tryConnect omitido: apertura en curso (wantedId=$wantedId)")
            return
        }
        if (!isMk2(info)) {
            logChange("skip", "MIDI: tryConnect omitido: id=${info.id} no es el MK2")
            return
        }
        Log.i(tag, "MIDI: MidiDeviceInfo completo: $info")
        Log.i(tag, "MIDI: propiedades: ${info.properties}")
        for (p in info.ports) {
            val dir = if (p.type == MidiDeviceInfo.PortInfo.TYPE_OUTPUT) "OUTPUT (MK2->app)" else "INPUT (app->MK2)"
            Log.i(tag, "MIDI puerto: tipo=$dir número=${p.portNumber} nombre='${p.name}'")
        }
        val outNames = portNames(info, MidiDeviceInfo.PortInfo.TYPE_OUTPUT)
        val inNames = portNames(info, MidiDeviceInfo.PortInfo.TYPE_INPUT)
        val name = prop(info, MidiDeviceInfo.PROPERTY_NAME).ifBlank { prop(info, MidiDeviceInfo.PROPERTY_PRODUCT) }
            .ifBlank { "MPC Studio" }
        if (outNames.isEmpty() || inNames.isEmpty()) {
            Log.w(tag, "MIDI: el MK2 no expone puertos de entrada y salida")
            publish(MidiUiState(present = true, name = name, error = "El MK2 no expone puertos MIDI utilizables"))
            return
        }
        wantedId = info.id
        connectedUsbName = usbName
        openStartMs = now()
        val myGen = ++gen
        publish(MidiUiState(present = true, name = name, outNames = outNames, inNames = inNames))
        Log.i(tag, "MIDI: openDevice '$name' (id=${info.id}, usb=$usbName, intento $myGen)")
        manager.openDevice(info, { opened ->
            // Se ejecuta en el hilo `handler`.
            if (myGen != gen) {
                Log.i(tag, "MIDI: apertura obsoleta (intento $myGen), cerrando el MidiDevice")
                opened?.close()
            } else if (opened == null) {
                Log.e(tag, "MIDI: openDevice devolvió null (¿sin permiso USB o dispositivo ocupado?)")
                wantedId = -1
                nextAttemptMs = now() + 1000
                publish(state.copy(error = "No se pudo abrir el dispositivo MIDI"))
            } else {
                Log.i(tag, "MIDI: openDevice correcto")
                device = opened
                choosePorts(opened, outNames, inNames)
            }
        }, handler)
    }

    private fun choosePorts(opened: MidiDevice, outNames: List<String>, inNames: List<String>) {
        if (forceDetect) {
            forceDetect = false
            startDetection(opened, outNames.size)
            return
        }
        val pubOut = outNames.indexOfFirst { it.contains("public", ignoreCase = true) }
        val pubIn = inNames.indexOfFirst { it.contains("public", ignoreCase = true) }
        val so = prefs.getInt(KEY_OUT, -1)
        val si = prefs.getInt(KEY_IN, -1)
        val (out, inp, how) = when {
            pubOut >= 0 && pubIn >= 0 -> Triple(pubOut, pubIn, "puerto \"Public\" por nombre")
            so in outNames.indices && si in inNames.indices -> Triple(so, si, "elección guardada")
            else -> Triple(0, 0, "por defecto 0/0")
        }
        if (!attach(opened, out, inp, how)) {
            Log.w(tag, "MIDI: attach falló con $how: autodetección por actividad")
            startDetection(opened, outNames.size)
        }
    }

    /** true si el núcleo aceptó los puertos. Si falla no toca el estado de la UI. */
    private fun attach(opened: MidiDevice, out: Int, inp: Int, how: String): Boolean {
        if (!NativeBridge.attachMidi(opened, out, inp)) return false
        NativeBridge.setMidiName(state.name)
        Log.i(tag, "MIDI: conectado, puertos MK2->app=$out app->MK2=$inp ($how)")
        publish(state.copy(connected = true, detecting = false, outSel = out, inSel = inp, how = how, error = ""))
        return true
    }

    private fun startDetection(opened: MidiDevice, outCount: Int) {
        Log.i(tag, "MIDI: autodetección: escuchando $outCount puertos de salida, toca un pad (10 s)")
        for (p in 0 until outCount) {
            try {
                val port = opened.openOutputPort(p) ?: continue
                port.connect(object : MidiReceiver() {
                    override fun onSend(data: ByteArray, offset: Int, count: Int, timestamp: Long) {
                        var noteOn = false
                        for (i in offset until offset + count) {
                            if ((data[i].toInt() and 0xFF) == 0x99) noteOn = true
                        }
                        if (noteOn) handler.post { if (state.detecting) finishDetection(p) }
                    }
                })
                detectPorts += port
            } catch (e: Exception) {
                Log.w(tag, "MIDI: no se pudo escuchar el puerto de salida $p", e)
            }
        }
        publish(state.copy(detecting = true, connected = false, how = "autodetección"))
        handler.postDelayed(detectTimeout, DETECT_MS)
    }

    private fun closeDetection() {
        handler.removeCallbacks(detectTimeout)
        for (p in detectPorts) try { p.close() } catch (_: Exception) {}
        detectPorts.clear()
    }

    private fun finishDetection(port: Int?) {
        val opened = device ?: return
        if (!state.detecting) return
        closeDetection()
        val so = prefs.getInt(KEY_OUT, -1)
        val si = prefs.getInt(KEY_IN, -1)
        val out = port ?: if (so in state.outNames.indices) so else 0
        var inp = if (si in state.inNames.indices) si else out
        if (inp !in state.inNames.indices) inp = 0
        val how = if (port != null) "detectado por actividad (0x99 en el puerto $port), guardado"
        else "sin actividad en 10 s"
        if (port != null) prefs.edit().putInt(KEY_OUT, out).putInt(KEY_IN, inp).apply()
        if (!attach(opened, out, inp, how)) {
            Log.e(tag, "MIDI: attachMidi falló (out=$out in=$inp), cerrando el MidiDevice")
            publish(
                state.copy(
                    connected = false, detecting = false, outSel = out, inSel = inp,
                    error = "Falló la apertura nativa del MIDI (salida $out, entrada $inp)",
                ),
            )
            closeDevice()
        }
    }

    private fun closeDevice() {
        try {
            device?.close()
        } catch (e: Exception) {
            Log.w(tag, "MIDI: error al cerrar el MidiDevice", e)
        }
        device = null
        wantedId = -1
        gen++
        nextAttemptMs = maxOf(nextAttemptMs, now() + 1000)
    }

    private fun disconnect(reason: String, deviceGone: Boolean) {
        if (wantedId < 0 && device == null) return
        Log.i(tag, "MIDI: desconectando ($reason, dispositivo ausente=$deviceGone)")
        val t0 = now()
        closeDetection()
        NativeBridge.detachMidi(deviceGone)
        val tDetach = now() - t0
        if (tDetach > 1000) Log.w(tag, "MIDI: detachMidi tardó $tDetach ms (> 1 s)")
        closeDevice()
        connectedUsbName = null
        publish(MidiUiState(present = state.present))
        Log.i(tag, "MIDI: desconexión completada en ${now() - t0} ms")
    }

    private companion object {
        const val KEY_OUT = "out"
        const val KEY_IN = "in"
        const val DETECT_MS = 10_000L
        const val OPEN_TIMEOUT_MS = 3000L
        const val MK2_VID = 0x09E8 // Akai Professional (PID del MPC Studio MK2: 74)
    }
}
