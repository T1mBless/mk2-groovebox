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
import kotlinx.coroutines.flow.MutableStateFlow
import java.io.File
import java.util.concurrent.Executors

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
        worker.execute { stopEngine() }
        worker.shutdown()
        super.onDestroy()
    }

    // Siempre en el hilo `worker`.
    private fun startEngine() {
        if (midi != null) return
        if (!NativeBridge.init(filesDir.absolutePath)) {
            Log.e(tag, "Servicio: NativeBridge.init falló")
            return
        }
        loadKitIfPresent()
        midi = MidiController(this) { AppState.midi.value = it }.also {
            AppState.controller = it
            it.start()
        }
    }

    private fun stopEngine() {
        AppState.controller = null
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

        fun start(ctx: Context) {
            ctx.startForegroundService(Intent(ctx, GrooveboxService::class.java))
        }
    }
}
