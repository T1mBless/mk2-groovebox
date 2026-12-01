package dev.mk2.groovebox.ui.state

import android.os.SystemClock
import android.view.MotionEvent
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import dev.mk2.groovebox.NativeBridge
import java.util.concurrent.Executors

/**
 * Reposo de la tablet (M7.1): tras [IDLE_MS] sin toques en la tablet ni entrada en el MK2 aparece el salvapantallas.
 *
 *  - Los toques los ve MainActivity.dispatchTouchEvent -> [filterTouch]; mientras el salvapantallas esta activo, el toque
 *    que lo cierra (y el resto de su gesto) se CONSUME: no llega a la UI de debajo.
 *  - La entrada del MK2 llega por `inputSeq` en statusJson: cualquier cambio cuenta como actividad ([markActivity]) y cierra.
 *  - Cada toque avisa al nucleo (userActivity) como mucho 1 vez por segundo para que el LCD del MK2 no entre en reposo.
 *  - El audio no se toca.
 */
object ScreenSaver {
    const val IDLE_MS = 5L * 60L * 1000L

    /** true = el salvapantallas se muestra (estado de Compose; solo se escribe en el hilo principal). */
    var active by mutableStateOf(false)
        private set

    @Volatile var lastActivityMs: Long = SystemClock.uptimeMillis()
        private set
    private var swallow = false
    private var lastNativePing = 0L
    private val io = Executors.newSingleThreadExecutor { r -> Thread(r, "mk2-user-activity").apply { isDaemon = true } }

    /** Hilo principal. true = el evento lo consume el salvapantallas y no debe llegar a la UI. */
    fun filterTouch(ev: MotionEvent): Boolean {
        val a = ev.actionMasked
        val end = a == MotionEvent.ACTION_UP || a == MotionEvent.ACTION_CANCEL
        pingNative()
        lastActivityMs = SystemClock.uptimeMillis()
        if (active) {
            active = false
            swallow = !end
            return true
        }
        if (swallow) {
            if (end) swallow = false
            return true
        }
        return false
    }

    /** Hilo principal. true = la tecla cerro el salvapantallas (se consume). */
    fun filterKey(): Boolean {
        lastActivityMs = SystemClock.uptimeMillis()
        if (!active) return false
        active = false
        return true
    }

    /** Actividad que no es un toque (entrada del MK2, la app vuelve a primer plano): reinicia la cuenta y cierra. */
    fun markActivity() {
        lastActivityMs = SystemClock.uptimeMillis()
        if (active) active = false
    }

    /** Llamado cada ~1 s por la UI: activa el salvapantallas si ya paso el tiempo. */
    fun checkIdle() {
        if (!active && SystemClock.uptimeMillis() - lastActivityMs >= IDLE_MS) active = true
    }

    private fun pingNative() {
        val now = SystemClock.uptimeMillis()
        if (now - lastNativePing < 1000L) return
        lastNativePing = now
        io.execute { try { NativeBridge.userActivity() } catch (_: Throwable) { } }
    }
}
