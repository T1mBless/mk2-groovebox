package dev.mk2.groovebox.audio

import android.Manifest
import android.content.Context
import android.content.pm.PackageManager
import android.media.AudioDeviceCallback
import android.media.AudioDeviceInfo
import android.media.AudioManager
import android.os.Handler
import android.os.Looper
import android.util.Log
import dev.mk2.groovebox.NativeBridge
import java.util.concurrent.Executors

/**
 * Entradas de audio y permiso de micrófono para REC IN (núcleo: Groovebox::setInputDevices / setRecPermission).
 *
 * - Lista las entradas con AudioManager.getDevices(GET_DEVICES_INPUTS) usando el id REAL de AudioDeviceInfo (es el
 *   que el núcleo pasa a AAudio como deviceId), con nombre legible y tipo ("builtin_mic", "usb_device", "usb_headset",
 *   "wired_headset" o "bluetooth"). El elemento 0 es siempre "Predeterminado" (id 0 = el que elija el sistema).
 * - Escucha los cambios (AudioDeviceCallback) y reenvía la lista.
 * - [hasPermission] / [requestPermission]: la Activity registra el lanzador de RequestPermission con [setLauncher] (como
 *   el de carpetas de LibraryManager) y avisa del resultado con [onPermissionResult]. Tras cada cambio se llama a
 *   NativeBridge.recPermission(granted). Sin permiso, armar una fuente INPUT da "SIN PERMISO DE MICROFONO" y RESAMPLE
 *   sigue funcionando.
 *
 * Las llamadas nativas van en un hilo propio: NativeBridge.init mantiene el mutex del lado C++ y no debe bloquear el
 * hilo principal.
 */
object AudioInputManager {
    private const val TAG = "MK2"
    private const val SEP = "\u001F"

    private val lock = Any()
    private var app: Context? = null
    private var audioManager: AudioManager? = null
    private var launcher: (() -> Unit)? = null
    private var registered = false
    private val main = Handler(Looper.getMainLooper())
    private val nativeExec = Executors.newSingleThreadExecutor { r -> Thread(r, "mk2-audio-input").also { it.isDaemon = true } }

    private val callback = object : AudioDeviceCallback() {
        override fun onAudioDevicesAdded(addedDevices: Array<out AudioDeviceInfo>) = refreshDevices()
        override fun onAudioDevicesRemoved(removedDevices: Array<out AudioDeviceInfo>) = refreshDevices()
    }

    /** Idempotente. Registra el callback de dispositivos y envía la lista y el permiso al núcleo. */
    fun init(context: Context) {
        synchronized(lock) {
            if (app == null) {
                app = context.applicationContext
                audioManager = app!!.getSystemService(Context.AUDIO_SERVICE) as AudioManager
            }
            if (!registered) {
                audioManager?.registerAudioDeviceCallback(callback, main)
                registered = true
            }
        }
        refreshDevices()
        publishPermission()
    }

    /** Quita el callback (el servicio al pararse). Se puede volver a llamar a [init]. */
    fun shutdown() {
        synchronized(lock) {
            if (registered) audioManager?.unregisterAudioDeviceCallback(callback)
            registered = false
        }
    }

    fun hasPermission(): Boolean {
        val c = synchronized(lock) { app } ?: return false
        return c.checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED
    }

    /** Lanza el diálogo de permiso (necesita la Activity: ver [setLauncher]). Si ya está concedido, solo lo publica. */
    fun requestPermission() {
        if (hasPermission()) {
            publishPermission()
            return
        }
        val l = synchronized(lock) { launcher }
        if (l == null) {
            Log.w(TAG, "requestPermission: no hay Activity registrada")
            return
        }
        main.post { l() }
    }

    /** La Activity registra aquí su ActivityResultLauncher<String>(RequestPermission) (null al destruirse). */
    fun setLauncher(l: (() -> Unit)?) {
        synchronized(lock) { launcher = l }
    }

    /** Resultado del diálogo de permiso (lo llama la Activity). */
    @Suppress("UNUSED_PARAMETER")
    fun onPermissionResult(granted: Boolean) = publishPermission()

    /** Vuelve a leer el permiso (p. ej. la Activity al volver a primer plano: se pudo cambiar en Ajustes). */
    fun publishPermission() {
        val granted = hasPermission()
        nativeExec.execute {
            try {
                NativeBridge.recPermission(granted)
            } catch (e: Throwable) {
                Log.w(TAG, "recPermission falló: $e")
            }
        }
    }

    /** Relee las entradas y las envía al núcleo. */
    fun refreshDevices() {
        val items = listDevices()
        nativeExec.execute {
            try {
                NativeBridge.setInputDevices(items.toTypedArray())
            } catch (e: Throwable) {
                Log.w(TAG, "setInputDevices falló: $e")
            }
        }
    }

    /** Elementos "id\u001Fname\u001Ftype"; el primero es siempre el predeterminado (id 0). */
    fun listDevices(): List<String> {
        val am = synchronized(lock) { audioManager }
        val out = ArrayList<String>()
        out += "0${SEP}Predeterminado${SEP}default"
        if (am == null) return out
        val seen = HashMap<String, Int>()
        for (d in am.getDevices(AudioManager.GET_DEVICES_INPUTS)) {
            val type = typeName(d.type) ?: continue
            var name = displayName(d, type)
            val n = (seen[name] ?: 0) + 1
            seen[name] = n
            if (n > 1) name = "$name $n"
            out += "${d.id}$SEP${name.replace(SEP, " ")}$SEP$type"
        }
        return out
    }

    private fun typeName(t: Int): String? = when (t) {
        AudioDeviceInfo.TYPE_BUILTIN_MIC -> "builtin_mic"
        AudioDeviceInfo.TYPE_USB_DEVICE, AudioDeviceInfo.TYPE_USB_ACCESSORY -> "usb_device"
        AudioDeviceInfo.TYPE_USB_HEADSET -> "usb_headset"
        AudioDeviceInfo.TYPE_WIRED_HEADSET, AudioDeviceInfo.TYPE_WIRED_HEADPHONES, AudioDeviceInfo.TYPE_LINE_ANALOG,
        AudioDeviceInfo.TYPE_LINE_DIGITAL -> "wired_headset"
        AudioDeviceInfo.TYPE_BLUETOOTH_SCO, AudioDeviceInfo.TYPE_BLE_HEADSET, AudioDeviceInfo.TYPE_BLUETOOTH_A2DP -> "bluetooth"
        else -> null
    }

    private fun displayName(d: AudioDeviceInfo, type: String): String {
        val product = d.productName?.toString()?.trim().orEmpty()
        return when (type) {
            "builtin_mic" -> "Micrófono interno"
            "usb_device" -> if (product.isNotEmpty()) "USB $product" else "Entrada USB"
            "usb_headset" -> if (product.isNotEmpty()) "USB $product" else "Auriculares USB"
            "wired_headset" -> if (product.isNotEmpty() && d.type != AudioDeviceInfo.TYPE_WIRED_HEADSET) product else "Auriculares con micro"
            else -> if (product.isNotEmpty()) "Bluetooth $product" else "Bluetooth"
        }
    }
}
