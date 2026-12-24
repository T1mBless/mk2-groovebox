package dev.mk2.groovebox

import android.Manifest
import android.content.Context
import android.content.pm.PackageManager
import android.os.Build
import android.os.Bundle
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.WindowManager
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.remember
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.unit.Density
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import dev.mk2.groovebox.audio.AudioInputManager
import dev.mk2.groovebox.library.LibraryManager
import dev.mk2.groovebox.library.ShareInbox
import dev.mk2.groovebox.ui.Mk2App
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.state.NativeBackend
import dev.mk2.groovebox.ui.state.ScreenSaver

class MainActivity : ComponentActivity() {
    private val notifPermission =
        registerForActivityResult(ActivityResultContracts.RequestPermission()) {
            // Si se deniega, el servicio sigue funcionando (solo sin notificación visible).
            GrooveboxService.start(this)
        }

    // Selector de carpetas (SAF) para la biblioteca de samples; lo lanza LibraryManager.requestAddFolder().
    private val pickFolder =
        registerForActivityResult(ActivityResultContracts.OpenDocumentTree()) { uri ->
            LibraryManager.onFolderPicked(uri)
        }

    // Permiso de micrófono (REC IN); lo lanza AudioInputManager.requestPermission().
    private val micPermission =
        registerForActivityResult(ActivityResultContracts.RequestPermission()) { granted ->
            AudioInputManager.onPermissionResult(granted)
        }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        LibraryManager.init(applicationContext)
        LibraryManager.setLauncher { pickFolder.launch(null) }
        AudioInputManager.init(applicationContext)
        AudioInputManager.setLauncher { micPermission.launch(Manifest.permission.RECORD_AUDIO) }
        WindowCompat.setDecorFitsSystemWindows(window, false)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        hideSystemBars()

        GrooveboxService.start(this)
        // Solo en el arranque de verdad: al recrear la Activity el intent ya se atendio.
        if (savedInstanceState == null) takeShare(intent)
        if (Build.VERSION.SDK_INT >= 33 &&
            checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED
        ) {
            notifPermission.launch(Manifest.permission.POST_NOTIFICATIONS)
        }

        setContent {
            val prefs = getSharedPreferences("mk2_ui", Context.MODE_PRIVATE)
            val ui = remember { Mk2Ui(NativeBackend, prefs) }
            // El diseño está en dp fijos (1280x800): se ignora la escala de fuente del sistema.
            val d = LocalDensity.current
            CompositionLocalProvider(LocalDensity provides Density(d.density, 1f)) {
                Mk2App(ui)
            }
        }
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) hideSystemBars()
    }

    /** Modo inmersivo: barras ocultas; un gesto desde el borde las muestra un momento. */
    private fun hideSystemBars() {
        val c = WindowInsetsControllerCompat(window, window.decorView)
        c.systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
        c.hide(WindowInsetsCompat.Type.systemBars())
    }

    // Reposo / salvapantallas (M7.1): cada toque reinicia la cuenta; con el salvapantallas activo, el toque se consume.
    override fun dispatchTouchEvent(ev: MotionEvent): Boolean =
        if (ScreenSaver.filterTouch(ev)) true else super.dispatchTouchEvent(ev)

    override fun dispatchKeyEvent(event: KeyEvent): Boolean =
        if (ScreenSaver.filterKey()) true else super.dispatchKeyEvent(event)

    override fun onStart() {
        super.onStart()
        ScreenSaver.markActivity()  // volver a primer plano no cuenta como tiempo de reposo
        AudioInputManager.publishPermission()  // se pudo cambiar en Ajustes mientras estaba en segundo plano
    }

    override fun onStop() {
        super.onStop()
        // Pasa a segundo plano: autosave en un hilo de fondo por si el sistema mata el proceso.
        GrooveboxService.flushAutosaveAsync()
    }

    override fun onDestroy() {
        LibraryManager.setLauncher(null)
        AudioInputManager.setLauncher(null)
        super.onDestroy()
    }

    override fun onNewIntent(intent: android.content.Intent) {
        super.onNewIntent(intent)
        GrooveboxService.start(this)
        takeShare(intent)
    }

    /** Menu Compartir: deja el audio o video en el buzon y sustituye el intent para no atenderlo dos veces. */
    private fun takeShare(incoming: android.content.Intent?) {
        if (ShareInbox.accept(this, incoming)) setIntent(android.content.Intent(this, MainActivity::class.java))
    }
}
