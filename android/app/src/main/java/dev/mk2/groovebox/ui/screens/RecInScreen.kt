package dev.mk2.groovebox.ui.screens

import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.PathEffect
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.tooling.preview.Preview
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.audio.AudioInputManager
import dev.mk2.groovebox.ui.components.HardKey
import dev.mk2.groovebox.ui.components.Lcd
import dev.mk2.groovebox.ui.components.LcdConfirmBand
import dev.mk2.groovebox.ui.components.LcdText
import dev.mk2.groovebox.ui.components.LcdTitleBar
import dev.mk2.groovebox.ui.components.Led
import dev.mk2.groovebox.ui.components.fieldGestures
import dev.mk2.groovebox.ui.components.slotLabel
import dev.mk2.groovebox.ui.state.FakeData
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.state.PageState
import dev.mk2.groovebox.ui.state.RecInInfo
import dev.mk2.groovebox.ui.theme.LocalLcdPalette
import dev.mk2.groovebox.ui.theme.Mk2Colors
import dev.mk2.groovebox.ui.theme.Vt323
import dev.mk2.groovebox.ui.theme.chassisStyle
import kotlinx.coroutines.delay
import java.util.Locale
import kotlin.math.log10
import kotlin.math.pow

private val ModeOrder = listOf("now", "thresh", "sync")
private val LenOrder = listOf("free", "0.5", "1", "2", "4", "8", "16")
private val LenLabels = listOf("FREE", "½", "1", "2", "4", "8", "16")
private val SrcOrder = listOf("input", "resample")

/** Rango de dB que cubren los medidores y el umbral (-60..0). */
private const val METER_MIN_DB = -60f

/** Ganancia mostrada en la perilla: -24..+24 dB. */
/** Monitor mostrado en la perilla: -40..+6 dB. */
private const val MON_MIN_DB = -40.0
private const val MON_MAX_DB = 6.0

private const val GAIN_MIN_DB = -24.0
private const val GAIN_MAX_DB = 24.0

/**
 * Pantalla REC IN (modo "recin", samplear): LCD grande con estado, medidores L/R y onda creciendo; selector de
 * fuente (dispositivos + RESAMPLE); controles (ganancia, modo, umbral, duración, cuenta previa, canales, monitor,
 * TRIM/NORM y pad destino); teclas grandes REC / PARAR Y GUARDAR / CANCELAR / EDITAR / DESHACER.
 *
 * El núcleo manda: todo sale de `statusJson.recIn` y los campos de `page.fields`; los campos se editan con
 * `focusField` + `adjustField` (delta calculado desde el valor actual) o `pressEnter`. Los medidores, el tiempo y la
 * onda viven en estados de [Mk2Ui] que solo se leen en la fase de dibujo (o en un Text mínimo), así que el sondeo
 * de 33 ms no recompone la pantalla.
 */
@Composable
fun RecInScreen(
    ui: Mk2Ui,
    modifier: Modifier = Modifier,
    hasPermission: () -> Boolean = { runCatching { AudioInputManager.hasPermission() }.getOrDefault(true) },
    requestPermission: () -> Unit = { runCatching { AudioInputManager.requestPermission() } },
) {
    val info by remember(ui) { derivedStateOf { ui.core.recIn ?: RecInInfo() } }
    val page by remember(ui) { derivedStateOf { ui.core.page } }
    val i = info
    val fields = remember(ui, page) { RecFields(ui, page) }
    val needPerm = !i.resample && (!i.permission || !hasPermission())

    // Onda de la toma: cada ~100 ms mientras graba y una vez al terminar.
    LaunchedEffect(ui, i.state) {
        when (i.state) {
            "recording" -> while (true) { ui.loadRecPeaks(RECORD_BUCKETS); delay(100) }
            "done" -> ui.loadRecPeaks(RECORD_BUCKETS)
            "idle", "armed" -> ui.clearRecWave()
        }
    }

    Column(modifier, verticalArrangement = Arrangement.spacedBy(12.dp)) {
        Row(Modifier.weight(1f).fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(24.dp)) {
            Column(Modifier.weight(1f).fillMaxHeight(), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                Lcd(
                    ui.lcdTheme.palette, Modifier.fillMaxWidth().weight(1f),
                    onLongPress = { ui.openMenu(dev.mk2.groovebox.ui.state.UiMenu.PALETTE) }, onBounds = ui::reportLcdBounds,
                ) {
                    RecLcd(ui, i)
                    LcdConfirmBand(ui)
                }
                SourceRow(i, fields)
                if (needPerm) PermissionPanel(requestPermission)
                RecKeys(ui, i, fields, canRec = !needPerm && !i.processing)
            }
            ControlsPanel(ui, i, fields, Modifier.width(430.dp).fillMaxHeight())
        }
        TransportRow(ui)
    }
}

private const val RECORD_BUCKETS = 600

// ---------------------------------------------------------------------------------------------
// Edición de campos del núcleo
// ---------------------------------------------------------------------------------------------

/** Operaciones sobre los campos de la página `recin` (por id). Si el campo no existe no hacen nada. */
private class RecFields(private val ui: Mk2Ui, private val page: PageState?) {
    private fun index(id: String) = page?.indexOf(id) ?: -1

    fun has(id: String) = index(id) >= 0

    fun focus(id: String) {
        val i = index(id)
        if (i >= 0) ui.cmd { focusField(i) }
    }

    fun adjust(id: String, delta: Int, fine: Boolean = false) {
        val i = index(id)
        if (i < 0 || delta == 0) return
        ui.cmd { focusField(i); adjustField(i, delta, fine) }
    }

    fun default(id: String) {
        val i = index(id)
        if (i >= 0) ui.cmd { focusField(i); fieldDefault(i) }
    }

    fun press(id: String) {
        val i = index(id)
        if (i >= 0) ui.cmd { focusField(i); pressEnter() }
    }

    /** Cambia un campo on/off al estado contrario del actual [on]. */
    fun toggle(id: String, on: Boolean) = adjust(id, if (on) -1 else 1)

    /** Lleva un campo enumerado de [current] a [target] según el orden [order] (delta = diferencia de posiciones). */
    fun choose(id: String, order: List<String>, current: String, target: String) {
        val a = order.indexOf(current)
        val b = order.indexOf(target)
        if (a >= 0 && b >= 0) adjust(id, b - a)
    }
}

// ---------------------------------------------------------------------------------------------
// LCD
// ---------------------------------------------------------------------------------------------

@Composable
private fun RecLcd(ui: Mk2Ui, i: RecInInfo) {
    val srcName = if (i.resample) "RESAMPLE" else (i.device?.name ?: "--")
    Box(Modifier.fillMaxSize()) {
        Column(Modifier.fillMaxSize()) {
            LcdTitleBar("== REC IN ==", srcName.take(24).uppercase())
            Column(
                Modifier.fillMaxSize().padding(start = 14.dp, end = 14.dp, top = 10.dp, bottom = if (i.error.isNotEmpty()) 58.dp else 10.dp),
                verticalArrangement = Arrangement.spacedBy(10.dp),
            ) {
                StateLine(ui, i)
                LevelMeter("L", { ui.recLevelL.floatValue }, if (i.mode == "thresh") i.threshDb else null)
                LevelMeter("R", { ui.recLevelR.floatValue }, if (i.mode == "thresh") i.threshDb else null)
                if (i.note.isNotEmpty()) LcdText(i.note, size = 24.sp, overflow = TextOverflow.Ellipsis)
                RecWave(ui, i, Modifier.weight(1f).fillMaxWidth())
            }
        }
        if (i.error.isNotEmpty()) ErrorBand(i.error)
    }
}

@Composable
private fun BoxScope.ErrorBand(text: String) {
    val p = LocalLcdPalette.current
    Box(
        Modifier
            .align(Alignment.BottomCenter)
            .fillMaxWidth()
            .padding(start = 8.dp, end = 8.dp, bottom = 6.dp)
            .height(44.dp)
            .background(p.ink),
        contentAlignment = Alignment.Center,
    ) { LcdText("ERROR: $text", inverse = true, size = 28.sp, overflow = TextOverflow.Ellipsis) }
}

@Composable
private fun StateLine(ui: Mk2Ui, i: RecInInfo) {
    Row(Modifier.fillMaxWidth().height(52.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.SpaceBetween) {
        when (i.state) {
            "recording" -> RecTimerText(ui)
            "armed" -> {
                val hint = when (i.mode) { "thresh" -> "  ESPERANDO SEÑAL"; "sync" -> "  ESPERANDO PLAY"; else -> "" }
                BlinkText("ARMED$hint")
            }
            "processing" -> LcdText("PROCESANDO...", size = 46.sp)
            "done" -> LcdText("HECHO > ${slotLabel(i.lastSlot)}", inverse = true, size = 46.sp)
            "error" -> LcdText("ERROR", inverse = true, size = 46.sp)
            else -> LcdText("IDLE", size = 46.sp)
        }
        LcdText("DEST ${slotLabel(i.dest)}", size = 32.sp)
    }
}

/** "● REC mm:ss.d": lee `recSeconds` aquí dentro, así que solo recompone este texto (y solo al cambiar la décima). */
@Composable
private fun RecTimerText(ui: Mk2Ui) {
    val tenths by remember(ui) { derivedStateOf { (ui.recSeconds.floatValue * 10f).toInt() } }
    LcdText("● REC ${formatRecTime(tenths)}", inverse = true, size = 46.sp)
}

private fun formatRecTime(tenths: Int): String {
    val t = tenths.coerceAtLeast(0)
    return String.format(Locale.US, "%02d:%02d.%d", t / 600, (t / 10) % 60, t % 10)
}

/** Texto del LCD que parpadea (el alfa se lee en la capa gráfica: no recompone). */
@Composable
private fun BlinkText(text: String) {
    val phase = rememberInfiniteTransition(label = "armed").animateFloat(
        initialValue = 0f, targetValue = 1f,
        animationSpec = infiniteRepeatable(tween(700, easing = LinearEasing), RepeatMode.Restart),
        label = "armedPhase",
    )
    LcdText(text, Modifier.graphicsLayer { alpha = if (phase.value < 0.5f) 1f else 0.2f }, size = 46.sp)
}

/** Fracción 0..1 de un pico lineal 0..1 en la escala de -60..0 dB. */
private fun levelFrac(peak: Float): Float =
    if (peak <= 0.001f) 0f else ((20f * log10(peak) - METER_MIN_DB) / -METER_MIN_DB).coerceIn(0f, 1f)

@Composable
private fun LevelMeter(label: String, level: () -> Float, threshDb: Float?) {
    val p = LocalLcdPalette.current
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        LcdText(label, Modifier.width(22.dp), size = 30.sp)
        Canvas(Modifier.weight(1f).height(28.dp)) {
            val bw = 2.dp.toPx()
            drawRect(p.ink, Offset(bw / 2, bw / 2), Size(size.width - bw, size.height - bw), style = Stroke(bw))
            val innerX = bw + 2.dp.toPx()
            val innerW = size.width - 2 * innerX
            val seg = 8.dp.toPx()
            val gap = 2.dp.toPx()
            val n = (innerW / (seg + gap)).toInt().coerceAtLeast(1)
            val lit = kotlin.math.ceil(levelFrac(level()) * n).toInt().coerceIn(0, n)
            val top = bw + 2.dp.toPx()
            for (k in 0 until lit) {
                drawRect(p.ink, Offset(innerX + k * (seg + gap), top), Size(seg, size.height - 2 * top))
            }
            if (threshDb != null) {
                val x = innerX + ((threshDb - METER_MIN_DB) / -METER_MIN_DB).coerceIn(0f, 1f) * innerW
                drawRect(p.ink, Offset(x - 1.5.dp.toPx(), 0f), Size(3.dp.toPx(), size.height))
                drawRect(p.ink, Offset(x - 5.dp.toPx(), 0f), Size(10.dp.toPx(), 4.dp.toPx()))
            }
        }
    }
}

/** Onda de la toma creciendo hacia la derecha mientras graba; entera al terminar. Lee `recWave` y `recSeconds` al dibujar. */
@Composable
private fun RecWave(ui: Mk2Ui, i: RecInInfo, modifier: Modifier) {
    val p = LocalLcdPalette.current
    val recording = i.recording
    // Con FREE (maxSeconds = 300 s) la onda ocupa todo el ancho, escalada a lo grabado.
    val maxSec = if (i.len == "free") 0f else i.maxSeconds.toFloat()
    val threshAmp = if (i.mode == "thresh") 10f.pow(i.threshDb / 20f) else -1f
    Canvas(modifier) {
        val bw = 2.dp.toPx()
        drawRect(p.ink, Offset(bw / 2, bw / 2), Size(size.width - bw, size.height - bw), style = Stroke(bw))
        val padX = 6.dp.toPx() + bw
        val innerW = size.width - 2 * padX
        val midY = size.height / 2f
        val maxH = size.height - 16.dp.toPx()
        val peaks = ui.recWave
        val frac = if (recording && maxSec > 0f) (ui.recSeconds.floatValue / maxSec).coerceIn(0.02f, 1f) else 1f
        val n = peaks.size
        if (n == 0) {
            drawRect(p.ink.copy(alpha = 0.4f), Offset(padX, midY - 1.dp.toPx()), Size(innerW, 2.dp.toPx()))
        } else {
            val usedW = innerW * frac
            val slot = usedW / n
            val barW = maxOf(1f, slot - if (slot >= 3.dp.toPx()) 1.dp.toPx() else 0.3.dp.toPx())
            val minH = 3.dp.toPx()
            for (k in 0 until n) {
                val h = maxOf(minH, peaks[k].coerceIn(0f, 1f) * maxH)
                drawRect(p.ink, Offset(padX + k * slot, midY - h / 2), Size(barW, h))
            }
            if (frac < 1f) {
                // Lo que falta por grabar: línea tenue y cabezal.
                drawRect(p.ink.copy(alpha = 0.25f), Offset(padX + usedW, midY - 1.dp.toPx()), Size(innerW - usedW, 2.dp.toPx()))
                drawRect(p.ink, Offset(padX + usedW, 0f), Size(3.dp.toPx(), size.height))
            }
        }
        if (threshAmp > 0f) {
            val dy = (threshAmp.coerceAtMost(1f) * maxH / 2f)
            val dash = PathEffect.dashPathEffect(floatArrayOf(10.dp.toPx(), 6.dp.toPx()))
            for (y in floatArrayOf(midY - dy, midY + dy)) {
                drawLine(p.ink, Offset(padX, y), Offset(padX + innerW, y), strokeWidth = 2.dp.toPx(), pathEffect = dash)
            }
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Fuente, permiso y teclas grandes
// ---------------------------------------------------------------------------------------------

@Composable
private fun SourceRow(i: RecInInfo, f: RecFields) {
    val busy = i.recording || i.processing
    Row(
        Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()).padding(horizontal = 14.dp),
        horizontalArrangement = Arrangement.spacedBy(8.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text("FUENTE", color = Mk2Colors.TextDim, style = chassisStyle(11.sp, spacing = 2.sp), modifier = Modifier.padding(end = 4.dp))
        val cur = i.deviceIndex
        i.devices.forEachIndexed { idx, d ->
            HardKey(
                label = "${deviceTypeLabel(d.type)} · ${d.name}",
                onClick = {
                    // Pasa a INPUT si estaba en RESAMPLE y luego mueve dev desde el actual hasta este.
                    if (i.resample) f.choose("src", SrcOrder, i.src, "input")
                    f.adjust("dev", idx - cur)
                },
                height = 38.dp, shadow = 2.dp, stretch = false, horizontalPadding = 12.dp,
                active = !i.resample && idx == cur, enabled = !busy, fontSize = 12.sp, spacing = 1.2.sp,
                ledInside = { Led(on = !i.resample && idx == cur, color = Mk2Colors.LedAmber) },
            )
        }
        HardKey(
            label = "RESAMPLE (MEZCLA)",
            onClick = { if (!i.resample) f.choose("src", SrcOrder, i.src, "resample") },
            height = 38.dp, shadow = 2.dp, stretch = false, horizontalPadding = 12.dp,
            active = i.resample, enabled = !busy, fontSize = 12.sp, spacing = 1.2.sp,
            ledInside = { Led(on = i.resample, color = Mk2Colors.LedAmber) },
        )
    }
}

private fun deviceTypeLabel(type: String): String = when {
    type.isBlank() -> "IN"
    type.contains("usb", true) -> "USB"
    type.contains("mic", true) || type.contains("builtin", true) -> "MIC"
    else -> type.uppercase().take(6)
}

@Composable
private fun PermissionPanel(onRequest: () -> Unit) {
    Row(
        Modifier
            .fillMaxWidth()
            .padding(horizontal = 14.dp)
            .clip(RoundedCornerShape(6.dp))
            .background(Mk2Colors.Recess)
            .border(1.dp, Mk2Colors.LedAmber, RoundedCornerShape(6.dp))
            .padding(12.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(14.dp),
    ) {
        Text(
            "Para grabar desde el micrófono o una interfaz USB, la app necesita permiso. RESAMPLE funciona sin él.",
            Modifier.weight(1f), color = Mk2Colors.TextBright, style = chassisStyle(13.sp, spacing = 0.6.sp),
        )
        HardKey("PERMITIR", onRequest, Modifier.width(150.dp), height = 44.dp, shadow = 3.dp, stretch = true, fontSize = 13.sp)
    }
}

@Composable
private fun RecKeys(ui: Mk2Ui, i: RecInInfo, f: RecFields, canRec: Boolean) {
    val live = i.armed || i.recording
    Row(Modifier.fillMaxWidth().padding(horizontal = 14.dp), horizontalArrangement = Arrangement.spacedBy(12.dp), verticalAlignment = Alignment.Bottom) {
        val m = Modifier.weight(1f)
        HardKey(
            "REC", { ui.cmd { recArm() } }, m, height = 60.dp, shadow = 3.dp, enabled = canRec, active = live,
            textColor = if (live) Mk2Colors.RecActiveText else Mk2Colors.Text,
            ledAbove = { Led(on = live, color = Mk2Colors.LedRed, blink = i.armed) },
        )
        HardKey(
            "PARAR Y GUARDAR", { ui.cmd { recStop() } }, m, height = 60.dp, shadow = 3.dp, enabled = i.recording,
            fontSize = 12.sp, spacing = 1.2.sp,
        )
        HardKey(
            "CANCELAR", { ui.cmd { recCancel() } }, m, height = 60.dp, shadow = 3.dp, enabled = live || i.processing,
            fontSize = 12.sp, spacing = 1.2.sp,
        )
        HardKey(
            "EDITAR / TROCEAR",
            {
                val slot = i.lastSlot
                ui.selectSlotSilently(slot)
                ui.cmd { setMode("sample") }
            },
            m, height = 60.dp, shadow = 3.dp, enabled = i.done && i.lastSlot >= 0, fontSize = 12.sp, spacing = 1.2.sp,
        )
        HardKey(
            "DESHACER", { f.press("undo") }, m, height = 60.dp, shadow = 3.dp, enabled = i.done && i.undoAvailable && f.has("undo"),
            fontSize = 12.sp, spacing = 1.2.sp,
        )
    }
}

// ---------------------------------------------------------------------------------------------
// Panel de controles
// ---------------------------------------------------------------------------------------------

@Composable
private fun ControlsPanel(ui: Mk2Ui, i: RecInInfo, f: RecFields, modifier: Modifier) {
    val page by remember(ui) { derivedStateOf { ui.core.page } }
    fun value(id: String) = page?.field(id)?.value.orEmpty()
    val busy = i.recording || i.processing
    Column(
        modifier
            .clip(RoundedCornerShape(8.dp))
            .background(Mk2Colors.Recess)
            .verticalScroll(rememberScrollState())
            .padding(16.dp),
        verticalArrangement = Arrangement.spacedBy(14.dp),
    ) {
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
            Knob(
                "GAIN", value("gain"), ((i.gain - GAIN_MIN_DB) / (GAIN_MAX_DB - GAIN_MIN_DB)).toFloat().coerceIn(0f, 1f),
                "gain", f, true, Modifier.weight(1f),
            )
            Knob("MONITOR", value("monvol"), ((i.monvol - MON_MIN_DB) / (MON_MAX_DB - MON_MIN_DB)).toFloat().coerceIn(0f, 1f), "monvol", f, i.mon, Modifier.weight(1f))
        }

        Section("MODO")
        ChipRow(listOf("NOW", "THRESH", "SYNC"), ModeOrder.indexOf(i.mode), !busy) { f.choose("mode", ModeOrder, i.mode, ModeOrder[it]) }
        ThresholdRow(value("thresh"), i.mode == "thresh", f)

        Section("DURACIÓN (COMPASES)")
        ChipRow(LenLabels, LenOrder.indexOf(i.len), !busy) { f.choose("len", LenOrder, i.len, LenOrder[it]) }

        Section("CANALES")
        ChipRow(listOf("MONO", "ST"), if (i.mono) 0 else 1, !busy) { want ->
            if ((want == 0) != i.mono) f.adjust("ch", if (want == 0) -1 else 1)
        }

        ToggleRow("CUENTA PREVIA", i.cin, !busy) { f.toggle("cin", i.cin) }
        ToggleRow("MONITOR", i.mon, true) { f.toggle("mon", i.mon) }
        if (i.mon && i.internalMic) FeedbackWarning()
        ToggleRow("RECORTAR (TRIM)", i.trim, !busy) { f.toggle("trim", i.trim) }
        ToggleRow("NORMALIZAR (NORM)", i.norm, !busy) { f.toggle("norm", i.norm) }

        Section("PAD DESTINO · ${slotLabel(i.dest)}")
        DestGrid(ui, i, f)
    }
}

@Composable
private fun Section(text: String) {
    Text(text, color = Mk2Colors.TextDim, style = chassisStyle(11.sp, spacing = 2.sp))
}

/** Fila de teclas de elección única. [selected] = posición marcada (-1 = ninguna). */
@Composable
private fun ChipRow(labels: List<String>, selected: Int, enabled: Boolean, onPick: (Int) -> Unit) {
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        labels.forEachIndexed { idx, l ->
            HardKey(
                l, { if (idx != selected) onPick(idx) }, Modifier.weight(1f), height = 38.dp, shadow = 2.dp,
                active = idx == selected, enabled = enabled, fontSize = 12.sp, spacing = 1.2.sp,
            )
        }
    }
}

@Composable
private fun ToggleRow(label: String, on: Boolean, enabled: Boolean, onToggle: () -> Unit) {
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
        Led(on = on, color = Mk2Colors.LedAmber)
        HardKey(label, onToggle, Modifier.weight(1f), height = 38.dp, shadow = 2.dp, enabled = enabled, fontSize = 12.sp, spacing = 1.4.sp)
    }
}

@Composable
private fun FeedbackWarning() {
    Box(
        Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(4.dp))
            .border(1.dp, Mk2Colors.LedRed, RoundedCornerShape(4.dp))
            .padding(10.dp),
    ) {
        Text(
            "¡REALIMENTACIÓN! El monitor con el micrófono interno sonará por los altavoces y chillará. Usa auriculares.",
            color = Mk2Colors.RecActiveText, style = chassisStyle(12.sp, spacing = 0.5.sp),
        )
    }
}

/** Umbral: − valor + (arrastrar el valor también lo ajusta). Atenuado si el modo no es THRESH. */
@Composable
private fun ThresholdRow(value: String, active: Boolean, f: RecFields) {
    Row(
        Modifier.fillMaxWidth().alpha(if (active) 1f else 0.45f),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        Text("UMBRAL", color = Mk2Colors.TextDim, style = chassisStyle(11.sp, spacing = 2.sp), modifier = Modifier.width(70.dp))
        HardKey("−", { f.adjust("thresh", -1) }, Modifier.width(60.dp), height = 38.dp, shadow = 2.dp, enabled = active, fontSize = 16.sp)
        Box(
            Modifier
                .weight(1f)
                .height(38.dp)
                .clip(RoundedCornerShape(2.dp))
                .background(Mk2Colors.LcdFrame)
                .fieldGestures(
                    enabled = active && f.has("thresh"),
                    onFocus = { f.focus("thresh") },
                    onAdjust = { d, fine -> f.adjust("thresh", d, fine) },
                    onDefault = { f.default("thresh") },
                ),
            contentAlignment = Alignment.Center,
        ) { Text(value.ifEmpty { "--" }, color = Color(0xFFAEBD9A), style = TextStyle(fontFamily = Vt323, fontSize = 24.sp)) }
        HardKey("+", { f.adjust("thresh", 1) }, Modifier.width(60.dp), height = 38.dp, shadow = 2.dp, enabled = active, fontSize = 16.sp)
    }
}

/** Perilla: arrastrar en vertical ajusta el campo [id] (un paso por 14 dp; con dos dedos, fino); doble toque = valor por defecto. */
@Composable
private fun Knob(label: String, value: String, fraction: Float, id: String, f: RecFields, enabled: Boolean, modifier: Modifier) {
    Column(modifier.alpha(if (enabled) 1f else 0.5f), horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(4.dp)) {
        Text(label, color = Mk2Colors.TextDim, style = chassisStyle(11.sp, spacing = 2.sp))
        Canvas(
            Modifier
                .size(96.dp)
                .fieldGestures(
                    enabled = f.has(id),
                    onFocus = { f.focus(id) },
                    onAdjust = { d, fine -> f.adjust(id, d, fine) },
                    onDefault = { f.default(id) },
                ),
        ) {
            val sw = 5.dp.toPx()
            val arcSize = Size(size.width - 2 * sw, size.height - 2 * sw)
            val tl = Offset(sw, sw)
            drawArc(Color(0xFF1A1C1F), 135f, 270f, false, tl, arcSize, style = Stroke(sw, cap = StrokeCap.Round))
            if (fraction > 0.001f) {
                drawArc(Mk2Colors.LedAmber, 135f, 270f * fraction, false, tl, arcSize, style = Stroke(sw, cap = StrokeCap.Round))
            }
            val c = Offset(size.width / 2, size.height / 2)
            drawCircle(Color(0xFF3E4248), size.width * 22f / 72f, c)
            drawCircle(Mk2Colors.KeyBorder, size.width * 22f / 72f, c, style = Stroke(2.dp.toPx()))
            val a = Math.toRadians((135.0 + 270.0 * fraction))
            val r = size.width * 18f / 72f
            drawLine(
                Mk2Colors.TextBright, c, Offset(c.x + (r * Math.cos(a)).toFloat(), c.y + (r * Math.sin(a)).toFloat()),
                strokeWidth = 3.dp.toPx(), cap = StrokeCap.Round,
            )
        }
        Box(Modifier.clip(RoundedCornerShape(2.dp)).background(Mk2Colors.LcdFrame).padding(horizontal = 8.dp), contentAlignment = Alignment.Center) {
            Text(value.ifEmpty { "--" }, color = Color(0xFFAEBD9A), maxLines = 1, style = TextStyle(fontFamily = Vt323, fontSize = 22.sp))
        }
    }
}

/** Banco A..H y minirejilla 4x4 del banco: tocar un pad lo pone como destino (dest, por delta desde el actual). */
@Composable
private fun DestGrid(ui: Mk2Ui, i: RecInInfo, f: RecFields) {
    var viewBank by remember(i.dest) { mutableIntStateOf(if (i.dest >= 0) i.dest / 16 else ui.bank) }
    val busy = i.recording || i.processing
    Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(4.dp)) {
            for (b in 0 until 8) {
                HardKey(
                    "${'A' + b}", { viewBank = b }, Modifier.weight(1f), height = 34.dp, shadow = 2.dp, active = b == viewBank,
                    fontSize = 12.sp, spacing = 0.5.sp,
                )
            }
        }
        PadRows.forEach { row ->
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                row.forEach { n ->
                    val slot = viewBank * 16 + n - 1
                    HardKey(
                        String.format(Locale.US, "%02d", n), { f.adjust("dest", slot - i.dest.coerceAtLeast(0)) },
                        Modifier.weight(1f), height = 44.dp, shadow = 2.dp, active = slot == i.dest, enabled = !busy,
                    )
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Previews
// ---------------------------------------------------------------------------------------------

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun RecInIdlePreview() {
    val ui = remember { previewPageUi(FakeData.recInStatusJson("idle")) }
    PreviewChassis { RecInScreen(ui, Modifier.fillMaxSize(), hasPermission = { true }, requestPermission = {}) }
}

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun RecInRecordingPreview() {
    val ui = remember {
        previewPageUi(FakeData.recInStatusJson("recording", mon = true, mode = "thresh")).also {
            it.recLevelL.floatValue = 0.68f
            it.recLevelR.floatValue = 0.55f
            it.recSeconds.floatValue = 3.41f
            it.recWave = FakeData.recWave(RECORD_BUCKETS * 2 / 3)
        }
    }
    PreviewChassis { RecInScreen(ui, Modifier.fillMaxSize(), hasPermission = { true }, requestPermission = {}) }
}

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun RecInNoPermissionPreview() {
    val ui = remember { previewPageUi(FakeData.recInStatusJson("idle", permission = false, error = "SIN PERMISO")) }
    PreviewChassis { RecInScreen(ui, Modifier.fillMaxSize(), hasPermission = { false }, requestPermission = {}) }
}

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun RecInDonePreview() {
    val ui = remember {
        previewPageUi(FakeData.recInStatusJson("done")).also { it.recWave = FakeData.recWave(RECORD_BUCKETS) }
    }
    PreviewChassis { RecInScreen(ui, Modifier.fillMaxSize(), hasPermission = { true }, requestPermission = {}) }
}
