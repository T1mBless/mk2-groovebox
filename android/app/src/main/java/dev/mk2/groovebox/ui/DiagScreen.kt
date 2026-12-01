package dev.mk2.groovebox.ui

import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.background
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.AppState
import dev.mk2.groovebox.GrooveboxService
import dev.mk2.groovebox.LedPrefs
import dev.mk2.groovebox.MidiUiState
import dev.mk2.groovebox.NativeBridge
import dev.mk2.groovebox.ui.state.CpuInfo
import dev.mk2.groovebox.ui.state.StressInfo
import dev.mk2.groovebox.ui.state.parseCpuAny
import dev.mk2.groovebox.ui.state.parseStressInfo
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.json.JSONObject
import java.util.Locale

/** Copia tipada de statusJson() (ver jni_bridge.cpp). */
data class Status(
    val initialized: Boolean = false,
    val initError: String = "",
    val transport: String = "stopped",
    val bpm: Double = 90.0,
    val bar: Int = 1,
    val beat: Int = 1,
    val countInBeat: Int = 0,
    val lengthBars: Int = 2,
    val recordArmed: Boolean = false,
    val bank: Int = 0,
    val lastPad: Int = -1,
    val lastBank: Int = 0,
    val lastVelocity: Int = 0,
    val lastPadName: String = "",
    val voices: Int = 0,
    val cpuPercent: Int = 0,
    /** M8: bloque `cpu` (carga, pico, overloads, xruns, límite de voces) y estado/informe de la prueba de estrés. */
    val cpu: CpuInfo = CpuInfo(),
    val stress: StressInfo = StressInfo(),
    val message: String = "",
    val audioRunning: Boolean = false,
    val sampleRate: Int = 0,
    val framesPerBurst: Int = 0,
    val bufferSizeFrames: Int = 0,
    val latencyMs: Double = 0.0,
    val underruns: Long = 0,
    val sharing: String = "",
    val audioError: String = "",
    val midiConnected: Boolean = false,
    val midiName: String = "",
    val midiError: String = "",
)

fun parseStatus(json: String): Status = try {
    val o = JSONObject(json)
    if (!o.optBoolean("initialized")) {
        Status(initialized = false, initError = o.optString("initError"))
    } else {
        val a = o.getJSONObject("audio")
        val m = o.getJSONObject("midi")
        val cpu = parseCpuAny(o)
        Status(
            initialized = true,
            transport = o.optString("transport", "stopped"),
            bpm = o.optDouble("bpm", 90.0),
            bar = o.optInt("bar", 1),
            beat = o.optInt("beat", 1),
            countInBeat = o.optInt("countInBeat"),
            lengthBars = o.optInt("loopBars", 2),
            recordArmed = o.optBoolean("recordArmed"),
            bank = o.optInt("bank"),
            lastPad = o.optInt("lastPad", -1),
            lastBank = o.optInt("lastBank"),
            lastVelocity = o.optInt("lastVel"),
            lastPadName = o.optString("lastName"),
            voices = o.optInt("voices"),
            cpuPercent = Math.round(cpu.load * 100f),
            cpu = cpu,
            stress = parseStressInfo(o.optJSONObject("stress")) ?: StressInfo(),
            message = o.optString("message"),
            audioRunning = a.optBoolean("running"),
            sampleRate = a.optInt("sampleRate"),
            framesPerBurst = a.optInt("framesPerBurst"),
            bufferSizeFrames = a.optInt("bufferSizeFrames"),
            latencyMs = a.optDouble("latencyMs"),
            underruns = a.optLong("underruns"),
            sharing = a.optString("sharing"),
            audioError = a.optString("lastError"),
            midiConnected = m.optBoolean("connected"),
            midiName = m.optString("name"),
            midiError = m.optString("midiError"),
        )
    }
} catch (e: Exception) {
    Status(initialized = false, initError = "JSON inválido: ${e.message}")
}

private val Accent = Color(0xFF4FC3F7)
private val Ok = Color(0xFF66BB6A)
private val Bad = Color(0xFFEF5350)
private val Warn = Color(0xFFFFB74D)
private val Muted = Color(0xFF9AA3AE)

@Composable
fun DiagScreen(onAbout: () -> Unit = {}) {
    val ctx = LocalContext.current
    var status by remember { mutableStateOf(Status()) }
    var kitMsg by remember { mutableStateOf("") }
    val scope = rememberCoroutineScope()
    val kitPath = remember { GrooveboxService.kitDir(ctx).absolutePath }
    val midi by AppState.midi.collectAsState()

    // El probador de LEDs de banco se apaga solo al salir de DIAG (vuelven los LEDs normales).
    DisposableEffect(Unit) {
        onDispose { Thread { NativeBridge.ledProbeOff() }.start() }
    }

    // Refresco cada 100 ms fuera del hilo principal (statusJson toma el mutex nativo).
    LaunchedEffect(Unit) {
        while (true) {
            status = withContext(Dispatchers.Default) { parseStatus(NativeBridge.statusJson()) }
            delay(100)
        }
    }

    fun nativeCall(block: () -> Unit) {
        scope.launch(Dispatchers.Default) { block() }
    }

    BoxWithConstraints(Modifier.fillMaxSize().safeDrawingPadding()) {
        val wide = maxWidth >= 720.dp
        val left: @Composable () -> Unit = {
            Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
                Mk2Card(status, midi)
                AudioCard(status)
                CpuCard(status, ::nativeCall)
                LedIdleCard(status.initialized, ::nativeCall)
                LedProbeCard(status.initialized, ::nativeCall)
            }
        }
        val right: @Composable () -> Unit = {
            Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
                TransportCard(status, ::nativeCall)
                PadsCard(status, ::nativeCall)
                KitCard(kitPath, kitMsg, status.initialized) {
                    scope.launch {
                        kitMsg = "Cargando…"
                        val r = withContext(Dispatchers.IO) { NativeBridge.loadKitFolder(kitPath) }
                        kitMsg = if (r.isEmpty()) "Kit cargado en el banco A" else r
                    }
                }
            }
        }
        Column(
            Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(12.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                Text("MK2 Groovebox", fontSize = 22.sp, fontWeight = FontWeight.SemiBold, modifier = Modifier.weight(1f))
                OutlinedButton(onClick = onAbout, modifier = Modifier.height(44.dp)) {
                    Text("ACERCA DE", fontWeight = FontWeight.Bold)
                }
            }
            if (!status.initialized) EngineOffCard(status.initError) { GrooveboxService.start(ctx) }
            if (wide) {
                Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                    Box(Modifier.weight(1f)) { left() }
                    Box(Modifier.weight(1.4f)) { right() }
                }
            } else {
                left()
                right()
            }
        }
    }
}

@Composable
private fun SectionCard(title: String, content: @Composable () -> Unit) {
    Card(
        Modifier.fillMaxWidth(),
        colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surface),
    ) {
        Column(Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
            Text(title, color = Muted, fontSize = 13.sp, fontWeight = FontWeight.Medium)
            content()
        }
    }
}

@Composable
private fun Line(label: String, value: String, valueColor: Color = Color.Unspecified) {
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
        Text(label, color = Muted, fontSize = 15.sp)
        Text(value, color = valueColor, fontSize = 15.sp, fontFamily = FontFamily.Monospace)
    }
}

@Composable
private fun Dot(color: Color) {
    Box(Modifier.size(12.dp).clip(CircleShape).background(color))
}

@Composable
private fun EngineOffCard(error: String, onStart: () -> Unit) {
    SectionCard("MOTOR") {
        Text(if (error.isNotEmpty()) "Motor detenido: $error" else "Motor detenido", color = Warn)
        Button(onClick = onStart) { Text("Iniciar motor") }
    }
}

@Composable
private fun PortPicker(title: String, names: List<String>, selected: Int, onPick: (Int) -> Unit) {
    Text(title, color = Muted, fontSize = 12.sp)
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        names.indices.forEach { i ->
            val sel = i == selected
            Button(
                onClick = { onPick(i) },
                modifier = Modifier.weight(1f).height(40.dp),
                contentPadding = PaddingValues(0.dp),
                colors = ButtonDefaults.buttonColors(
                    containerColor = if (sel) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.surfaceVariant,
                    contentColor = if (sel) Color.Black else Color.White,
                ),
            ) { Text(i.toString(), fontSize = 16.sp, fontWeight = FontWeight.Bold) }
        }
    }
    Text(
        names.mapIndexed { i, n -> "$i: ${n.ifEmpty { "(sin nombre)" }}" }.joinToString("   "),
        color = Muted, fontSize = 11.sp, fontFamily = FontFamily.Monospace,
    )
}

@Composable
private fun Mk2Card(s: Status, midi: MidiUiState) {
    SectionCard("MK2") {
        val connected = s.midiConnected && midi.connected
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            Dot(if (connected) Ok else if (midi.present) Warn else Bad)
            Text(
                if (connected) "MK2 conectado" else if (midi.present) "MK2 detectado" else "MK2 no conectado",
                fontSize = 20.sp, fontWeight = FontWeight.SemiBold,
            )
        }
        if (!midi.present) {
            Text("Conecta el MPC Studio MK2 por USB a la tablet.", color = Muted, fontSize = 14.sp)
        } else {
            Line("Dispositivo", midi.name)
            if (midi.detecting) {
                Text("Toca un pad para detectar el puerto", color = Accent, fontSize = 16.sp, fontWeight = FontWeight.Medium)
                Text(
                    "Se escuchan los puertos del MK2 y se guarda el que recibe la nota; sin actividad en 10 s se usa la elección guardada o 0/0.",
                    color = Muted, fontSize = 12.sp,
                )
            } else if (connected) {
                Line("Puertos", "MK2→app ${midi.outSel}, app→MK2 ${midi.inSel}")
                Text("Elegidos por: ${midi.how}", color = Muted, fontSize = 12.sp)
            }
            PortPicker("Salida del MK2 (MK2→app)", midi.outNames, midi.outSel) { o ->
                AppState.controller?.setPorts(o, if (midi.inSel >= 0) midi.inSel else o)
            }
            PortPicker("Entrada del MK2 (app→MK2)", midi.inNames, midi.inSel) { i ->
                AppState.controller?.setPorts(if (midi.outSel >= 0) midi.outSel else 0, i)
            }
            OutlinedButton(onClick = { AppState.controller?.redetect() }) { Text("Detectar puerto tocando un pad") }
        }
        if (midi.error.isNotEmpty()) Text(midi.error, color = Warn, fontSize = 14.sp)
        if (connected && s.midiError.isNotEmpty()) {
            Text("Error MIDI: ${s.midiError} (reconectando…)", color = Warn, fontSize = 13.sp)
        }
    }
}

@Composable
private fun AudioCard(s: Status) {
    SectionCard("AUDIO") {
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            Dot(if (s.audioRunning) Ok else Bad)
            Text(if (s.audioRunning) "Salida activa" else "Audio parado", fontSize = 16.sp)
        }
        Line("Frecuencia", "${s.sampleRate} Hz")
        Line("Burst", "${s.framesPerBurst} frames")
        Line("Buffer", "${s.bufferSizeFrames} frames")
        Line("Latencia", String.format(Locale.US, "%.1f ms", s.latencyMs))
        Line("Underruns", s.underruns.toString(), if (s.underruns > 0) Warn else Color.Unspecified)
        Line("Modo", s.sharing)
        if (s.audioError.isNotEmpty()) Text(s.audioError, color = Warn, fontSize = 13.sp)
    }
}

private fun pct(f: Float) = "${Math.round(f * 100f)} %"

/** Duración de la prueba de estrés (s); el contrato M8 §4 la deja a elección de la tablet. */
private const val STRESS_SECONDS = 10

/**
 * M8: carga de CPU del motor (actual y pico de 3 s), overloads (callbacks que tardaron más que el bloque), xruns reales del
 * stream, límite de voces del guard (32/24/16) y cuántas veces ha bajado, más la PRUEBA DE ESTRÉS: 10 s disparando los 16 pads
 * del banco visible a 1/16 (sin grabar), con progreso y el informe de la última prueba.
 */
@Composable
private fun CpuCard(s: Status, call: (() -> Unit) -> Unit) {
    val c = s.cpu
    val st = s.stress
    SectionCard("CPU") {
        Line("Carga", pct(c.load), if (c.load >= 0.85f) Warn else Color.Unspecified)
        Line("Pico (3 s)", pct(c.peak), if (c.peak >= 0.9f) Warn else Color.Unspecified)
        Line("Overloads", c.overloads.toString(), if (c.overloads > 0) Warn else Color.Unspecified)
        Line("Xruns", c.xruns.toString(), if (c.xruns > 0) Warn else Color.Unspecified)
        Line("Límite de voces", "${c.voiceCap} / 32", if (c.guardActive) Warn else Color.Unspecified)
        Line("Bajadas del guard", c.guardEvents.toString(), if (c.guardEvents > 0) Warn else Color.Unspecified)
        Button(
            onClick = { call { NativeBridge.stressTest(STRESS_SECONDS) } },
            enabled = s.initialized && !st.running,
            modifier = Modifier.fillMaxWidth().height(52.dp),
        ) { Text(if (st.running) "PROBANDO… ${Math.ceil(st.left.toDouble()).toInt()} s" else "PRUEBA DE ESTRÉS ($STRESS_SECONDS s)", fontWeight = FontWeight.Bold) }
        if (st.running) {
            LinearProgressIndicator(
                progress = { (1f - st.left / STRESS_SECONDS).coerceIn(0f, 1f) },
                modifier = Modifier.fillMaxWidth(),
            )
        } else if (st.cpuPeak > 0f || st.overloads > 0 || st.xruns > 0 || st.guardEvents > 0) {
            Text("Informe de la última prueba", color = Muted, fontSize = 13.sp, fontWeight = FontWeight.Medium)
            Line("Pico de CPU", pct(st.cpuPeak), if (st.cpuPeak >= 0.9f) Warn else Color.Unspecified)
            Line("Overloads", st.overloads.toString(), if (st.overloads > 0) Warn else Color.Unspecified)
            Line("Xruns", st.xruns.toString(), if (st.xruns > 0) Warn else Color.Unspecified)
            Line("Voces mínimas (voiceCap)", st.minVoiceCap.toString(), if (st.minVoiceCap < 32) Warn else Color.Unspecified)
            Line("Bajadas del guard", st.guardEvents.toString(), if (st.guardEvents > 0) Warn else Color.Unspecified)
        }
        Text(
            "Usa los efectos que tengas puestos; el resultado es el límite real de tu tablet.",
            color = Muted, fontSize = 12.sp,
        )
    }
}

@OptIn(ExperimentalFoundationApi::class)
@Composable
private fun StepButton(label: String, onClick: () -> Unit, onLongClick: () -> Unit) {
    Box(
        Modifier
            .size(56.dp)
            .clip(RoundedCornerShape(12.dp))
            .background(MaterialTheme.colorScheme.surfaceVariant)
            .combinedClickable(onClick = onClick, onLongClick = onLongClick),
        contentAlignment = Alignment.Center,
    ) {
        Text(label, fontSize = 26.sp)
    }
}

@Composable
private fun TransportCard(s: Status, call: (() -> Unit) -> Unit) {
    SectionCard("TRANSPORTE") {
        val playing = s.transport == "playing" || s.transport == "recording" || s.transport == "countin"
        val stateColor = when (s.transport) {
            "recording" -> Bad
            "countin" -> Warn
            "playing" -> Ok
            else -> Muted
        }
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
            Button(
                onClick = { call { NativeBridge.play() } },
                enabled = s.initialized,
                modifier = Modifier.weight(1f).height(64.dp),
                colors = ButtonDefaults.buttonColors(containerColor = if (playing) Ok else MaterialTheme.colorScheme.primary),
            ) { Text("PLAY", fontSize = 18.sp, fontWeight = FontWeight.Bold) }
            OutlinedButton(
                onClick = { call { NativeBridge.stop() } },
                enabled = s.initialized,
                modifier = Modifier.weight(1f).height(64.dp),
            ) { Text("STOP", fontSize = 18.sp, fontWeight = FontWeight.Bold) }
            Button(
                onClick = { call { NativeBridge.toggleRecord() } },
                enabled = s.initialized,
                modifier = Modifier.weight(1f).height(64.dp),
                colors = ButtonDefaults.buttonColors(containerColor = if (s.recordArmed || s.transport == "recording") Bad else Color(0xFF5A2A2A)),
            ) { Text("REC", fontSize = 18.sp, fontWeight = FontWeight.Bold, color = Color.White) }
        }
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            Dot(stateColor)
            val extra = if (s.transport == "countin") " ${s.countInBeat}" else ""
            Text(s.transport.uppercase() + extra, color = stateColor, fontSize = 18.sp, fontWeight = FontWeight.Bold)
            if (s.recordArmed && s.transport == "stopped") Text("(REC armado)", color = Bad, fontSize = 14.sp)
        }
        Row(
            Modifier.fillMaxWidth(),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            StepButton("−", { call { NativeBridge.setBpm(s.bpm - 1.0) } }, { call { NativeBridge.setBpm(s.bpm - 0.1) } })
            Column(horizontalAlignment = Alignment.CenterHorizontally) {
                Text(String.format(Locale.US, "%.1f", s.bpm), fontSize = 34.sp, fontFamily = FontFamily.Monospace, fontWeight = FontWeight.Bold)
                Text("BPM (pulsación larga ±0,1)", color = Muted, fontSize = 11.sp)
            }
            StepButton("+", { call { NativeBridge.setBpm(s.bpm + 1.0) } }, { call { NativeBridge.setBpm(s.bpm + 0.1) } })
        }
        Line("Compás.tiempo", "${s.bar}.${s.beat}")
        Line("Longitud", "${s.lengthBars} compases")
    }
}

@Composable
private fun PadsCard(s: Status, call: (() -> Unit) -> Unit) {
    SectionCard("PADS") {
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            for (i in 0 until 8) {
                val selected = i == s.bank
                val letter = ('A' + i).toString()
                Button(
                    onClick = { call { NativeBridge.setBank(i) } },
                    enabled = s.initialized,
                    modifier = Modifier.weight(1f).height(48.dp),
                    contentPadding = PaddingValues(0.dp),
                    colors = ButtonDefaults.buttonColors(
                        containerColor = if (selected) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.surfaceVariant,
                        contentColor = if (selected) Color.Black else Color.White,
                    ),
                ) { Text(letter, fontSize = 18.sp, fontWeight = FontWeight.Bold) }
            }
        }
        val last = if (s.lastPad < 0) "—" else {
            "${'A' + s.lastBank}${s.lastPad + 1} ${s.lastPadName} v${s.lastVelocity}"
        }
        Line("Último pad", last)
        Line("Voces", s.voices.toString())
        Line("CPU", "${s.cpuPercent} %", if (s.cpuPercent >= 80) Warn else Color.Unspecified)
        if (s.message.isNotEmpty()) Text(s.message, color = Accent, fontSize = 16.sp, fontWeight = FontWeight.Medium)
    }
}

/** Botones del MK2 que se pueden probar uno a uno: (nombre, nota). El destino -1 son los 4 botones de banco. */
private val LedTargets: List<Pair<String, Int>> = listOf(
    "BANCOS" to -1,
    "PAD MUTE" to 4, "ERASE" to 9, "NOTE REPEAT" to 11, "QUANTIZE" to 12, "TRACK SELECT" to 13, "PROGRAM SELECT" to 14,
    "TC ON/OFF" to 15, "SAMPLE START" to 33, "SAMPLE END" to 34, "FULL LEVEL" to 39, "16 LEVELS" to 40, "SAMPLE SELECT" to 42,
    "SHIFT" to 49, "BROWSE" to 50, "MAIN" to 52, "TAP TEMPO" to 53, "PLUS" to 54, "MINUS" to 55, "ZOOM" to 66, "UNDO" to 67,
    "NUDGE <" to 68, "NUDGE >" to 69, "LOCATE" to 70, "SEEK BACK" to 71, "SEEK FWD" to 72, "RECORD" to 73,
    "AUTOMATION R/W" to 75, "TUNE" to 79, "OVERDUB" to 80, "STOP" to 81, "PLAY" to 82, "PLAY START" to 83, "MODE" to 114, "COPY" to 122,
)

/**
 * LEDs de reposo: TENUE (por defecto) deja cada botón con función en nivel 1 y lo sube a 2 al pulsarlo o estar activo;
 * APAGADO vuelve al comportamiento antiguo (nivel 0). Se guarda en SharedPreferences y se manda al motor al arrancar.
 */
@Composable
private fun LedIdleCard(enabled: Boolean, call: (() -> Unit) -> Unit) {
    val ctx = LocalContext.current
    var dimOn by remember { mutableStateOf(LedPrefs.idleDim(ctx)) }
    fun set(v: Boolean) {
        dimOn = v
        LedPrefs.setIdleDim(ctx, v)
        call { NativeBridge.ledIdleDim(v) }
    }
    SectionCard("LEDS DE REPOSO") {
        Text(
            "TENUE: cada botón con función del MK2 queda en nivel 1 y pasa a 2 al pulsarlo o estar activo. " +
                "APAGADO: solo se ilumina lo activo (comportamiento antiguo).",
            color = Muted, fontSize = 12.sp,
        )
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
            for ((label, v) in listOf("TENUE" to true, "APAGADO" to false)) {
                val sel = dimOn == v
                Button(
                    onClick = { set(v) },
                    enabled = enabled,
                    modifier = Modifier.weight(1f).height(48.dp),
                    colors = ButtonDefaults.buttonColors(
                        containerColor = if (sel) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.surfaceVariant,
                        contentColor = if (sel) Color.Black else Color.White,
                    ),
                ) { Text(label, fontWeight = FontWeight.Bold) }
            }
        }
    }
}

/**
 * Probador de LEDs del MK2: para descubrir el color real de cada valor. Con destino BANCOS actúa sobre los 4 botones de banco
 * (BANK_AE..BANK_DH); ESCALERA muestra v, v+1, v+2, v+3 en AE, BF, CG, DH. Con otro destino solo prueba ese botón (los bancos
 * siguen normales). Cada cambio se envía al momento. Se apaga al salir de DIAG.
 */
@Composable
private fun LedProbeCard(enabled: Boolean, call: (() -> Unit) -> Unit) {
    var value by remember { mutableIntStateOf(2) }
    var stair by remember { mutableStateOf(false) }
    var on by remember { mutableStateOf(false) }
    var tIdx by remember { mutableIntStateOf(0) }
    val target = LedTargets[tIdx]
    val banks = target.second < 0
    fun send(v: Int, s: Boolean, ti: Int = tIdx) {
        val nv = v.coerceIn(0, 127)
        val tn = LedTargets[ti].second
        val st = s && tn < 0
        value = nv
        stair = st
        on = true
        tIdx = ti
        call { NativeBridge.ledProbe(nv, st, tn) }
    }
    fun goTarget(i: Int) {
        if (on) send(value, stair, i) else tIdx = i
    }
    SectionCard("PROBAR LEDS") {
        Text(
            if (banks) "Mira los 4 botones de banco del MK2 y anota el color de cada valor."
            else "Mira el botón ${target.first} del MK2 y anota el color de cada valor (0 apagado, 1 tenue, 2 pleno).",
            fontSize = 14.sp, fontWeight = FontWeight.Medium,
        )
        Row(
            Modifier.fillMaxWidth(),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            val n = LedTargets.size
            StepButton("◀", { goTarget((tIdx + n - 1) % n) }, { goTarget(0) })
            Column(Modifier.weight(1f), horizontalAlignment = Alignment.CenterHorizontally) {
                Text(target.first, fontSize = 22.sp, fontFamily = FontFamily.Monospace, fontWeight = FontWeight.Bold)
                Text("destino (${tIdx + 1}/$n; pulsación larga = BANCOS)", color = Muted, fontSize = 11.sp)
            }
            StepButton("▶", { goTarget((tIdx + 1) % n) }, { goTarget(0) })
        }
        Text(
            if (banks) {
                "Cada valor (0..127) se envía como CC a los 4 botones A-E, B-F, C-G y D-H. Con ESCALERA, el botón i muestra valor + i " +
                    "(A-E = v, B-F = v+1, C-G = v+2, D-H = v+3), para comparar cuatro valores a la vez."
            } else {
                "El valor (0..127) se envía como CC solo a ese botón; el resto del MK2 sigue con su lógica normal."
            },
            color = Muted, fontSize = 12.sp,
        )
        Row(
            Modifier.fillMaxWidth(),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            StepButton("−", { send(value - 1, stair) }, { send(value - 10, stair) })
            Column(horizontalAlignment = Alignment.CenterHorizontally) {
                Text(value.toString(), fontSize = 34.sp, fontFamily = FontFamily.Monospace, fontWeight = FontWeight.Bold)
                Text(if (on) "valor enviado (pulsación larga ±10)" else "sin enviar (pulsa un valor)", color = Muted, fontSize = 11.sp)
            }
            StepButton("+", { send(value + 1, stair) }, { send(value + 10, stair) })
        }
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(4.dp)) {
            for (i in 0..8) {
                val sel = on && value == i
                Button(
                    onClick = { send(i, stair) },
                    enabled = enabled,
                    modifier = Modifier.weight(1f).height(44.dp),
                    contentPadding = PaddingValues(0.dp),
                    colors = ButtonDefaults.buttonColors(
                        containerColor = if (sel) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.surfaceVariant,
                        contentColor = if (sel) Color.Black else Color.White,
                    ),
                ) { Text(i.toString(), fontSize = 16.sp, fontWeight = FontWeight.Bold) }
            }
        }
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(10.dp), verticalAlignment = Alignment.CenterVertically) {
            Button(
                onClick = { send(value, !stair) },
                enabled = enabled && banks,
                modifier = Modifier.weight(1f).height(48.dp),
                colors = ButtonDefaults.buttonColors(
                    containerColor = if (stair) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.surfaceVariant,
                    contentColor = if (stair) Color.Black else Color.White,
                ),
            ) { Text(if (stair) "ESCALERA: SÍ" else "ESCALERA: NO", fontWeight = FontWeight.Bold) }
            OutlinedButton(
                onClick = { on = false; call { NativeBridge.ledProbeOff() } },
                enabled = enabled && on,
                modifier = Modifier.weight(1f).height(48.dp),
            ) { Text("APAGAR PROBADOR") }
        }
        if (on) {
            Text(
                if (!banks) "${target.first} muestra $value"
                else if (stair) "AE=$value  BF=${(value + 1).coerceAtMost(127)}  CG=${(value + 2).coerceAtMost(127)}  DH=${(value + 3).coerceAtMost(127)}"
                else "Los 4 botones de banco muestran $value",
                color = Accent, fontSize = 14.sp, fontFamily = FontFamily.Monospace,
            )
        }
    }
}

@Composable
private fun KitCard(path: String, msg: String, enabled: Boolean, onReload: () -> Unit) {
    SectionCard("KIT") {
        Text(path, fontFamily = FontFamily.Monospace, fontSize = 12.sp, color = Muted)
        Text("Copia los .wav con adb push a esta carpeta (hasta 16, orden alfabético).", color = Muted, fontSize = 12.sp)
        OutlinedButton(onClick = onReload, enabled = enabled) { Text("Recargar kit") }
        if (msg.isNotEmpty()) Text(msg, fontSize = 14.sp)
    }
}
