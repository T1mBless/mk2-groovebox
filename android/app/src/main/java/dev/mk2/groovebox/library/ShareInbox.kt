package dev.mk2.groovebox.library

import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Build
import android.util.Log
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue

/** Un audio o video recibido desde el menu Compartir, pendiente de importar. */
data class SharedMedia(val uri: Uri, val isWav: Boolean, val isAudio: Boolean)

/**
 * Buzon entre la Activity (recibe el intent) y la UI (lo importa). El intent viene de otra app y NO es de fiar: aqui
 * solo se miran cosas que no bloquean (accion, tipo declarado, esquema y autoridad); tipo real y tamano los comprueba
 * el hilo de [VideoImporter] antes de leer. Ningun fallo sale de aqui.
 */
object ShareInbox {
    var pending by mutableStateOf<SharedMedia?>(null)

    /** Motivo del ultimo rechazo ("" = ninguno); lo pinta y borra la UI. */
    var rejected by mutableStateOf("")

    /** true si [intent] era un envio (valido o no) y por tanto ya queda consumido. */
    fun accept(ctx: Context, intent: Intent?): Boolean {
        try {
            if (intent == null || intent.action != Intent.ACTION_SEND) return false
            // Volver desde recientes repite el intent original: no se importa otra vez.
            if (intent.flags and Intent.FLAG_ACTIVITY_LAUNCHED_FROM_HISTORY != 0) return true
            val type = intent.type.orEmpty().lowercase()
            if (!type.startsWith("audio/") && !type.startsWith("video/")) {
                rejected = "SOLO AUDIO O VIDEO"
                return true
            }
            val uri = if (Build.VERSION.SDK_INT >= 33) {
                intent.getParcelableExtra(Intent.EXTRA_STREAM, Uri::class.java)
            } else {
                @Suppress("DEPRECATION")
                intent.getParcelableExtra<android.os.Parcelable>(Intent.EXTRA_STREAM) as? Uri
            }
            // Solo content:// de otra app: nada de file:// ni proveedores propios.
            val authority = uri?.authority?.substringAfterLast('@').orEmpty()
            if (uri == null || uri.scheme != "content" || authority.isEmpty() || authority.startsWith(ctx.packageName)) {
                rejected = "ARCHIVO NO VALIDO"
                return true
            }
            pending = SharedMedia(
                uri, type.endsWith("/wav") || type.endsWith("/x-wav") || type.endsWith("/wave"),
                isAudio = type.startsWith("audio/"),
            )
        } catch (e: Throwable) {
            Log.w("MK2", "compartir: $e")
            rejected = "ARCHIVO NO VALIDO"
        }
        return true
    }
}
