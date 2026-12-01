package dev.mk2.groovebox

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.IBinder
import android.util.Log
import dev.mk2.groovebox.audio.AudioInputManager
import dev.mk2.groovebox.library.LibraryManager
import kotlinx.coroutines.flow.MutableStateFlow
import java.io.File
import java.util.concurrent.Executors
import java.util.concurrent.ScheduledFuture
import java.util.concurrent.TimeUnit

/** Estado compartido (mismo proceso) entre el servicio y la UI. */
object AppState {
    val midi = MutableStateFlow(MidiUiState())

    /** Controlador MIDI activo (para el selector de puertos de la UI). */
    @Volatile
    var controller: MidiController? = null
}

/**
 * Foreground service (mediaPlayback) que posee el motor nativo y el MidiController, de modo que el
 * audio y el MK2 siguen funcionando al cambiar de app. La Activity solo lo arranca y consulta
 * NativeBridge.statusJson().
 */
class GrooveboxService : Service() {
    private val tag = "MK2"
    private val worker = Executors.newSingleThreadExecutor { r -> Thread(r, "mk2-service") }
    private var midi: MidiController? = null

    // REC IN: mientras hay una toma INPUT armada o grabando, el servicio lleva ademas el tipo "microphone" (Android 14 lo
    // exige para usar el micro). Se consulta cada 200 ms a NativeBridge.recInputActive() y se actualiza startForeground.
    private val micPoller = Executors.newSingleThreadScheduledExecutor { r -> Thread(r, "mk2-mic-fg").also { it.isDaemon = true } }
    private var micPollFuture: ScheduledFuture<*>? = null
    private var micForeground = false

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onCreate() {
        super.onCreate()
        val nm = getSystemService(NotificationManager::class.java)
        nm.createNotificationChannel(
            NotificationChannel(CHANNEL_ID, "Motor MK2 Groovebox", NotificationManager.IMPORTANCE_LOW),
        )
        startForeground(NOTIF_ID, buildNotification(), ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK)
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent?.action == ACTION_STOP) {
            Log.i(tag, "Servicio: Detener")
            worker.execute {
                stopEngine()
                stopSelf()
            }
            return START_NOT_STICKY
        }
        worker.execute { startEngine() }
        return START_NOT_STICKY
    }

    override fun onDestroy() {
        // Idempotente: si "Detener" ya paró el motor, no hace nada.
        micPollFuture?.cancel(false)
        micPoller.shutdownNow()
        worker.execute { stopEngine() }
        worker.shutdown()
        super.onDestroy()
    }

    // Siempre en el hilo `worker`.
    private fun startEngine() {
        if (midi != null) return
        // La biblioteca nativa llama a LibraryBridge (Kotlin) durante init: LibraryManager ya debe tener contexto.
        LibraryManager.init(applicationContext)
        if (!NativeBridge.init(filesDir.absolutePath, LibraryManager.projectsPath())) {
            Log.e(tag, "Servicio: NativeBridge.init falló")
            return
        }
        NativeBridge.ledIdleDim(LedPrefs.idleDim(applicationContext))  // LEDs de reposo guardados (TENUE por defecto)
        loadKitIfPresent()
        midi = MidiController(this) { AppState.midi.value = it }.also {
            AppState.controller = it
            it.start()
        }
        AudioInputManager.init(applicationContext)
        micPollFuture?.cancel(false)
        micPollFuture = micPoller.scheduleWithFixedDelay({ updateMicForeground() }, 200, 200, TimeUnit.MILLISECONDS)
    }

    // Hilo micPoller. true -> tipo mediaPlayback|microphone; false -> solo mediaPlayback.
    private fun updateMicForeground() {
        try {
            val want = NativeBridge.recInputActive()
            if (want == micForeground) return
            if (want) {
                if (!AudioInputManager.hasPermission()) {
                    NativeBridge.recFail("SIN PERMISO DE MICROFONO")
                    return
                }
                try {
                    startForeground(
                        NOTIF_ID, buildNotification(),
                        ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK or ServiceInfo.FOREGROUND_SERVICE_TYPE_MICROPHONE,
                    )
                    micForeground = true
                    Log.i(tag, "Servicio: primer plano con tipo microphone")
                } catch (e: Exception) {
                    // Android 14+: no se puede subir el tipo microphone desde segundo plano.
                    Log.w(tag, "Servicio: no se pudo usar el microfono en primer plano: $e")
                    NativeBridge.recFail("MICROFONO: ABRE LA APP PARA GRABAR")
                }
            } else {
                startForeground(NOTIF_ID, buildNotification(), ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK)
                micForeground = false
                Log.i(tag, "Servicio: primer plano sin microphone")
            }
        } catch (e: Throwable) {
            Log.w(tag, "updateMicForeground: $e")
        }
    }

    private fun stopEngine() {
        micPollFuture?.cancel(false)
        micPollFuture = null
        AudioInputManager.shutdown()
        AppState.controller = null
        // Autosave con el audio aun en marcha (shutdown tambien lo hace; sin cambios no cuesta nada).
        NativeBridge.flushAutosave()
        midi?.stop()
        midi = null
        NativeBridge.shutdown()
        AppState.midi.value = MidiUiState()
    }

    /** Si ya hay WAV en getExternalFilesDir/kit, los carga en el banco A al arrancar. */
    private fun loadKitIfPresent() {
        val dir = kitDir(this)
        val hasWav = dir.listFiles { f -> f.extension.equals("wav", ignoreCase = true) }?.isNotEmpty() == true
        if (!hasWav) return
        val err = NativeBridge.loadKitFolder(dir.absolutePath)
        if (err.isNotEmpty()) Log.w(tag, "Kit al arrancar: $err")
    }

    private fun buildNotification(): Notification {
        val open = PendingIntent.getActivity(
            this, 0, Intent(this, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP),
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
        )
        val stop = PendingIntent.getService(
            this, 1, Intent(this, GrooveboxService::class.java).setAction(ACTION_STOP),
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
        )
        return Notification.Builder(this, CHANNEL_ID)
            .setContentTitle("MK2 Groovebox activa")
            .setContentText("Motor de audio y MIDI en marcha")
            .setSmallIcon(android.R.drawable.ic_media_play)
            .setContentIntent(open)
            .setOngoing(true)
            .addAction(Notification.Action.Builder(null, "Detener", stop).build())
            .build()
    }

    companion object {
        const val ACTION_STOP = "dev.mk2.groovebox.STOP"
        private const val CHANNEL_ID = "engine"
        private const val NOTIF_ID = 1

        fun kitDir(ctx: Context): File =
            File(ctx.getExternalFilesDir(null) ?: ctx.filesDir, "kit").also { it.mkdirs() }

        private val autosaveWorker = Executors.newSingleThreadExecutor { r ->
            Thread(r, "mk2-autosave").also { it.isDaemon = true }
        }

        /** Guarda el autosave en un hilo de fondo (la Activity pasa a segundo plano). No bloquea el hilo principal. */
        fun flushAutosaveAsync() {
            autosaveWorker.execute {
                try {
                    NativeBridge.flushAutosave()
                } catch (e: Throwable) {
                    Log.w("MK2", "flushAutosave fallo: $e")
                }
            }
        }

        fun start(ctx: Context) {
            ctx.startForegroundService(Intent(ctx, GrooveboxService::class.java))
        }
    }
}
