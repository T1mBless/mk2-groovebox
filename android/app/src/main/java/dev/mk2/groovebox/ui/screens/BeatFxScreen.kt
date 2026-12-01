package dev.mk2.groovebox.ui.screens

import android.os.SystemClock
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.State
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.BiasAlignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.PointerId
import androidx.compose.ui.input.pointer.changedToDown
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.tooling.preview.Preview
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.ui.components.DragControl
import dev.mk2.groovebox.ui.components.Lcd
import dev.mk2.groovebox.ui.components.LcdChoice
import dev.mk2.groovebox.ui.components.LcdConfirmBand
import dev.mk2.groovebox.ui.components.LcdText
import dev.mk2.groovebox.ui.components.LcdTitleBar
import dev.mk2.groovebox.ui.state.BeatFxDefaults
import dev.mk2.groovebox.ui.state.BeatFxInfo
import dev.mk2.groovebox.ui.state.FakeData
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.state.parseUiStatus
import dev.mk2.groovebox.ui.theme.LocalLcdPalette
import dev.mk2.groovebox.ui.theme.Mk2Colors
import dev.mk2.groovebox.ui.theme.chassisStyle
import kotlinx.coroutines.delay
import java.util.Locale
import kotlin.math.roundToInt

/**
 * Pantalla BEAT FX (modo "beatfx", M7 §5), estilo C: rejilla 4x4 grande de pads de efecto (el pad 1 abajo a la izquierda,
 * como PADS) y, a la derecha, un LCD con QUANT, LATCH, el fader WET y la tira táctil (ctlLabel).
 *
 * Gestos: la rejilla es un único `pointerInput` multitáctil; cada dedo manda `beatFxPad(pad, true)` al bajar y
 * `beatFxPad(pad, false)` al subir (con cuenta por pad: dos dedos en el mismo pad solo mandan un down y un up). Al salir de la
 * pantalla o cancelarse el gesto se sueltan los pads que queden pulsados. La tira manda `beatFxSetCtl(x, true)` cada
 * ~15 ms mientras se toca y `beatFxSetCtl(x, false)` al soltar.
 *
 * Páginas (M8, M7.2): los chips P1/P2 llaman a `beatFxSetPage`, la misma página activa que los botones de banco A / B del MK2, así
 * que la tablet y el MK2 quedan sincronizados; la rejilla muestra `fx.page` (la activa o, con SHIFT mantenido en el MK2, la otra).
 * La página 2 manda `beatFxPad2` (los 16 pads tienen efecto: id = 15 + pad). Un pad se suelta en la página en que se pulsó.
 * `active` es el último efecto pulsado y `activeList` / `pendingList` TODOS los activos y pendientes (ids 0..30; en la página 1
 * id = pad, en la 2 id = 15 + pad, 16 = LOOPER); `held` usa 0..15 para la página 1 y 16..31 (pad + 16) para la 2. Con MULTI (por
 * defecto) suenan a la vez 1 efecto de TIEMPO y hasta 3 PROC en cadena de orden fijo; la cadena se escribe en el panel. Con el
 * LOOPER activo aparecen los chips de longitud (1/16 … BAR) y la tira se llama SPEED, con marcas −2 / 0 / 1× / +2.
 *
 * La tira CTL sigue a `fx.ctl` del núcleo (el MK2 también la mueve) salvo mientras se toca en la tablet y hasta que el núcleo
 * confirma la posición soltada (tope de 800 ms).
 */
@Composable
fun BeatFxScreen(ui: Mk2Ui, modifier: Modifier = Modifier) {
    val fx = ui.core.beatFx
    // Página pedida desde la tablet, hasta que el núcleo la confirme (patrón "pending", tope de 800 ms).
    var pendingPage by remember { mutableStateOf<Int?>(null) }
    LaunchedEffect(fx.page) { pendingPage = null }
    LaunchedEffect(pendingPage) { if (pendingPage != null) { delay(800); pendingPage = null } }
    val page = pendingPage ?: fx.page
    Row(modifier, horizontalArrangement = Arrangement.spacedBy(20.dp)) {
        BeatPadGrid(ui, fx, page, Modifier.weight(1f).fillMaxHeight())
        SidePanel(ui, fx, page, { pendingPage = it; ui.cmd { beatFxSetPage(it) } }, Modifier.width(400.dp).fillMaxHeight())
    }
}

/**
 * Color de cada familia (`fam` 0..11): OFF, REPEAT, TIEMPO, GATE, CHOP, FILTRO, ECHO, LO-FI, LOOP, MOD, BUILD, PITCH (página 2). Saturados, sobre
 * pad oscuro.
 */
internal val BeatFxFamilyColors = listOf(
    Color(0xFFC9CDD2), // 0 OFF: gris claro
    Color(0xFFFF6B4A), // 1 REPEAT: coral
    Color(0xFF3FC7E0), // 2 TIEMPO: cian
    Color(0xFF5FD06A), // 3 GATE: verde
    Color(0xFFF5C542), // 4 CHOP: amarillo
    Color(0xFF9B8CFF), // 5 FILTRO: violeta
    Color(0xFFE873C4), // 6 ECHO: magenta
    Color(0xFFF08A3A), // 7 LO-FI: naranja
    Color(0xFFB6E34A), // 8 LOOP: lima
    Color(0xFF4F8CFF), // 9 MOD: azul (talkbox, flanger, phaser, autopan, ring mod)
    Color(0xFFFF7FA8), // 10 BUILD: rosa (riser, down lift)
    Color(0xFF2FE0B4), // 11 PITCH: aguamarina (pitch stutter, octava)
)

fun beatFxFamilyColor(fam: Int): Color = BeatFxFamilyColors[fam.coerceIn(0, BeatFxFamilyColors.lastIndex)]

// ---------------------------------------------------------------------------------------------
// Rejilla de pads
// ---------------------------------------------------------------------------------------------

private val GridGap = 14.dp

@Composable
private fun BeatPadGrid(ui: Mk2Ui, fx: BeatFxInfo, page: Int, modifier: Modifier) {
    val pressed = remember { mutableIntStateOf(0) } // máscara de pads con algún dedo: bit pad (página 1) o pad + 16 (página 2)
    val pageNow = rememberUpdatedState(page)
    val blink = remember { mutableStateOf(false) }
    val hasPending = fx.pending >= 0 || fx.pendingList.isNotEmpty()
    LaunchedEffect(hasPending) {
        blink.value = false
        while (hasPending) {
            delay(125) // ~4 Hz de parpadeo completo
            blink.value = !blink.value
        }
    }
    Box(
        modifier
            .drawBehind {
                val corner = CornerRadius(8.dp.toPx())
                drawRoundRect(Mk2Colors.Recess, Offset.Zero, size, corner)
                drawRoundRect(
                    Brush.verticalGradient(listOf(Mk2Colors.KeyBorder, Color.Transparent), 0f, 8.dp.toPx()),
                    Offset.Zero, Size(size.width, 8.dp.toPx()), corner,
                )
            }
            .padding(16.dp)
            .pointerInput(Unit) {
                val owner = HashMap<PointerId, Int>() // código de pad: 0..15 página 1, 16..31 página 2
                val counts = IntArray(32)
                fun press(code: Int) {
                    if (counts[code]++ == 0) {
                        pressed.intValue = pressed.intValue or (1 shl code)
                        if (code >= 16) ui.cmd { beatFxPad2(code - 16, true) } else ui.cmd { beatFxPad(code, true) }
                    }
                }
                fun release(code: Int) {
                    if (counts[code] > 0 && --counts[code] == 0) {
                        pressed.intValue = pressed.intValue and (1 shl code).inv()
                        if (code >= 16) ui.cmd { beatFxPad2(code - 16, false) } else ui.cmd { beatFxPad(code, false) }
                    }
                }
                try {
                    awaitPointerEventScope {
                        while (true) {
                            val ev = awaitPointerEvent()
                            for (ch in ev.changes) {
                                if (ch.changedToDown() && ch.id !in owner) {
                                    val col = (ch.position.x / size.width * 4f).toInt().coerceIn(0, 3)
                                    val row = (ch.position.y / size.height * 4f).toInt().coerceIn(0, 3)
                                    val pad = (3 - row) * 4 + col + (if (pageNow.value == 2) 16 else 0) // fila de abajo = pads 1..4
                                    owner[ch.id] = pad
                                    ch.consume()
                                    press(pad)
                                } else if (ch.id in owner) {
                                    if (!ch.pressed) release(owner.remove(ch.id)!!) else ch.consume()
                                }
                            }
                        }
                    }
                } finally {
                    // Salir de la pantalla o gesto cancelado: suelta lo que quede pulsado.
                    for (code in owner.values.toList()) release(code)
                    owner.clear()
                }
            },
    ) {
        Column(Modifier.fillMaxSize(), verticalArrangement = Arrangement.spacedBy(GridGap)) {
            for (r in 0 until 4) {
                Row(Modifier.weight(1f).fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(GridGap)) {
                    for (c in 0 until 4) {
                        val idx = (3 - r) * 4 + c
                        BeatPadCell(
                            idx, fx, page, pressed, blink,
                            Modifier.weight(1f).fillMaxHeight(),
                        )
                    }
                }
            }
        }
    }
}

/** Un pad: activo = relleno del color de la familia (invertido), pendiente = parpadea, mantenido = borde ámbar y "HELD". */
@Composable
private fun BeatPadCell(idx: Int, fx: BeatFxInfo, page: Int, pressed: State<Int>, blink: State<Boolean>, modifier: Modifier) {
    val p2 = page == 2
    val pad = if (p2) fx.pad2(idx) else fx.pad(idx)
    val empty = p2 && pad.id == "none"
    val color = if (empty) Mk2Colors.KeyBorder else beatFxFamilyColor(pad.fam)
    // Página 1: el id de efecto es el pad. Página 2: 15 + pad (pad 2 = LOOPER = 16); el pad 1 es OFF y nunca está activo.
    val effectId = if (p2) (if (idx == 0) -2 else 15 + idx) else idx
    val isActive = effectId > 0 && (effectId in fx.activeList || (fx.activeList.isEmpty() && fx.active == effectId)) // TODOS los activos
    val isPending = effectId > 0 && (effectId in fx.pendingList || (fx.pendingList.isEmpty() && fx.pending == effectId))
    val code = if (p2) idx + 16 else idx
    val isHeld = code in fx.held
    val inverted = isActive || (isPending && blink.value)
    val textColor = if (inverted) Mk2Colors.PadLabelText else color
    val idColor = if (inverted) Mk2Colors.PadLabelText.copy(alpha = 0.7f) else Mk2Colors.PadId
    Box(
        modifier.drawBehind {
            val corner = CornerRadius(6.dp.toPx())
            val hit = (pressed.value shr code) and 1 == 1
            if (!hit) drawRoundRect(Mk2Colors.KeyBorder, Offset(0f, 3.dp.toPx()), size, corner)
            val brush = when {
                inverted -> Brush.verticalGradient(listOf(color, color.copy(alpha = 0.82f)))
                hit -> Brush.verticalGradient(listOf(Mk2Colors.PadHitTop, Mk2Colors.PadHitBottom))
                else -> Brush.verticalGradient(listOf(Mk2Colors.PadTop, Mk2Colors.PadBottom))
            }
            drawRoundRect(brush, Offset.Zero, size, corner)
            if (hit && inverted) drawRoundRect(Color.Black.copy(alpha = 0.18f), Offset.Zero, size, corner)
            if (hit && !inverted) {
                drawRoundRect(
                    Brush.verticalGradient(listOf(Color.Black.copy(alpha = 0.45f), Color.Transparent), 0f, 12.dp.toPx()),
                    Offset.Zero, Size(size.width, 12.dp.toPx()), corner,
                )
            }
            if (!inverted && !empty) {
                // Franja de la familia abajo: identifica el color también con el pad apagado.
                drawRoundRect(color, Offset(10.dp.toPx(), size.height - 9.dp.toPx()), Size(size.width - 20.dp.toPx(), 4.dp.toPx()), CornerRadius(2.dp.toPx()))
            }
            val bw = if (isHeld) 3.dp.toPx() else if (isPending) 2.dp.toPx() else 1.dp.toPx()
            val bc = if (isHeld) Mk2Colors.LedAmber else if (isPending) color else Mk2Colors.KeyBorder
            drawRoundRect(bc, Offset(bw / 2, bw / 2), Size(size.width - bw, size.height - bw), corner, style = Stroke(bw))
        }.padding(12.dp),
    ) {
        Text(
            (idx + 1).toString(), color = idColor, maxLines = 1, modifier = Modifier.align(Alignment.TopStart),
            style = chassisStyle(13.sp, spacing = 1.1.sp),
        )
        if (isHeld) {
            Text(
                "HELD", color = if (inverted) Mk2Colors.PadLabelText else Mk2Colors.LedAmber, maxLines = 1,
                modifier = Modifier.align(Alignment.TopEnd), style = chassisStyle(12.sp, spacing = 1.2.sp),
            )
        }
        Text(
            pad.name, color = if (empty) Mk2Colors.PadId else textColor, maxLines = 1, overflow = TextOverflow.Ellipsis, textAlign = TextAlign.Center,
            modifier = Modifier.align(Alignment.Center).fillMaxWidth(), style = chassisStyle(24.sp, spacing = 0.6.sp),
        )
    }
}

// ---------------------------------------------------------------------------------------------
// Panel lateral
// ---------------------------------------------------------------------------------------------

@Composable
private fun SidePanel(ui: Mk2Ui, fx: BeatFxInfo, page: Int, onPage: (Int) -> Unit, modifier: Modifier) {
    Lcd(ui.lcdTheme.palette, modifier, onBounds = ui::reportLcdBounds) {
        Column(Modifier.fillMaxSize()) {
            LcdTitleBar("== BEAT FX P$page ==", fx.activeName)
            Column(
                Modifier.fillMaxSize().padding(horizontal = 10.dp, vertical = 8.dp),
                verticalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                Row(Modifier.fillMaxWidth().weight(1f), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                    Column(Modifier.weight(1f).fillMaxHeight(), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                        PageChips(page, onPage)
                        QuantChips(ui, fx)
                        LatchSwitch(ui, fx)
                        MultiSwitch(ui, fx)
                        if (fx.looperOn) LenChips(ui, fx)
                        StatusLines(fx)
                    }
                    WetFader(ui, fx, Modifier.width(96.dp).fillMaxHeight())
                }
                CtlStrip(ui, fx, Modifier.fillMaxWidth().height(if (fx.looperOn) 214.dp else 190.dp))
            }
        }
        LcdConfirmBand(ui)
    }
}

/** Conmutador de página P1 / P2: llama a `beatFxSetPage` (la página activa del núcleo, la de los botones de banco del MK2). */
@Composable
private fun PageChips(page: Int, onPage: (Int) -> Unit) {
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(4.dp), verticalAlignment = Alignment.CenterVertically) {
        LcdText("PAGE", size = 26.sp, modifier = Modifier.weight(1f))
        LcdChoice("P1", page == 1, { onPage(1) }, Modifier.width(72.dp), size = 22.sp)
        LcdChoice("P2", page == 2, { onPage(2) }, Modifier.width(72.dp), size = 22.sp)
    }
}

/** MULTI: varios efectos a la vez (1 TIEMPO + 3 PROC). Apagarlo vuelve a un solo efecto y suelta lo que suene. */
@Composable
private fun MultiSwitch(ui: Mk2Ui, fx: BeatFxInfo) {
    var pending by remember { mutableStateOf<Boolean?>(null) }
    LaunchedEffect(fx.multi) { pending = null }
    LaunchedEffect(pending) { if (pending != null) { delay(800); pending = null } }
    val shown = pending ?: fx.multi
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(4.dp), verticalAlignment = Alignment.CenterVertically) {
        LcdText("MULTI", size = 26.sp, modifier = Modifier.weight(1f))
        LcdChoice(if (shown) "ON" else "OFF", shown, { val v = !shown; pending = v; ui.cmd { beatFxSetMulti(v) } }, Modifier.width(150.dp), size = 22.sp)
    }
}

/** Longitud del LOOPER (1/16 … BAR); se aplica en vivo (recaptura con crossfade). */
@Composable
private fun LenChips(ui: Mk2Ui, fx: BeatFxInfo) {
    var pending by remember { mutableStateOf<Int?>(null) }
    LaunchedEffect(fx.len) { pending = null }
    LaunchedEffect(pending) { if (pending != null) { delay(800); pending = null } }
    val shown = pending ?: fx.len
    LcdText("LEN", size = 26.sp)
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(4.dp)) {
        fx.lenLabels.forEachIndexed { i, label ->
            LcdChoice(label, shown == i, { pending = i; ui.cmd { beatFxSetLen(i) } }, Modifier.weight(1f), size = 22.sp)
        }
    }
}

@Composable
private fun QuantChips(ui: Mk2Ui, fx: BeatFxInfo) {
    var pending by remember { mutableStateOf<Int?>(null) }
    LaunchedEffect(fx.quant) { pending = null }
    LaunchedEffect(pending) { if (pending != null) { delay(800); pending = null } }
    val shown = pending ?: fx.quant
    LcdText("QUANT", size = 26.sp)
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(4.dp)) {
        BeatFxDefaults.QUANT_LABELS.forEachIndexed { i, label ->
            LcdChoice(label, shown == i, { pending = i; ui.cmd { beatFxSetQuant(i) } }, Modifier.weight(1f), size = 22.sp)
        }
    }
}

@Composable
private fun LatchSwitch(ui: Mk2Ui, fx: BeatFxInfo) {
    var pending by remember { mutableStateOf<Boolean?>(null) }
    LaunchedEffect(fx.latch) { pending = null }
    LaunchedEffect(pending) { if (pending != null) { delay(800); pending = null } }
    val shown = pending ?: fx.latch
    LcdText("LATCH", size = 26.sp)
    LcdChoice(
        if (shown) "ON" else "OFF", shown, { val v = !shown; pending = v; ui.cmd { beatFxSetLatch(v) } },
        Modifier.fillMaxWidth(), size = 26.sp,
    )
}

@Composable
private fun StatusLines(fx: BeatFxInfo) {
    // La cadena activa en el orden real de proceso: TIEMPO → filtros → modulación → gate / pan → color → echo.
    val chain = fx.chainText
    LcdText(if (chain.isEmpty()) "FX: -" else "FX: $chain", size = 22.sp, lineHeight = 24.sp, overflow = TextOverflow.Ellipsis)
    val pend = fx.pendingList.ifEmpty { if (fx.pending >= 0) listOf(fx.pending) else emptyList() }
    if (pend.isNotEmpty()) {
        LcdText("SIGUE: ${pend.joinToString(" → ") { fx.effectName(it) }}", size = 22.sp, lineHeight = 24.sp, overflow = TextOverflow.Ellipsis)
    }
}

/** Fader vertical de WET (0..1), absoluto, con el patrón de valor local de [DragControl]. */
@Composable
private fun WetFader(ui: Mk2Ui, fx: BeatFxInfo, modifier: Modifier) {
    val p = LocalLcdPalette.current
    Column(modifier, horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(4.dp)) {
        LcdText("WET", size = 26.sp)
        DragControl(
            value = fx.wet, vertical = true, absolute = true,
            onSend = { v -> ui.cmd { beatFxSetWet(v) } },
            modifier = Modifier.fillMaxWidth().weight(1f),
            defaultFrac = 1f,
        ) { v ->
            Box(
                Modifier.fillMaxSize().drawBehind {
                    val bw = 2.dp.toPx()
                    drawRect(p.ink, Offset(bw / 2, bw / 2), Size(size.width - bw, size.height - bw), style = Stroke(bw))
                    val h = (size.height - 2 * bw) * v.coerceIn(0f, 1f)
                    drawRect(p.ink, Offset(bw, size.height - bw - h), Size(size.width - 2 * bw, h))
                    for (i in 1..3) { // marcas al 25, 50 y 75 %
                        val y = size.height * i / 4f
                        drawLine(p.lit.copy(alpha = 0.55f), Offset(bw, y), Offset(size.width * 0.3f, y), strokeWidth = 1.dp.toPx())
                    }
                },
            )
        }
        LcdText(String.format(Locale.US, "%d%%", (fx.wet * 100f).roundToInt()), size = 26.sp)
    }
}

/**
 * Tira táctil horizontal grande. Manda `beatFxSetCtl(x, true)` al tocar y cada ~15 ms al mover, y `beatFxSetCtl(x, false)`
 * al soltar o al cancelarse el gesto. [BeatFxInfo.ctlLabel] dice qué controla con el efecto activo. Con el LOOPER activo
 * (SPEED) la tira lleva marcas −2 / 0 / 1× / +2 (x = 0, 0,25, 0,5, 1) y muestra la velocidad en lugar del porcentaje.
 */
@Composable
private fun CtlStrip(ui: Mk2Ui, fx: BeatFxInfo, modifier: Modifier) {
    val p = LocalLcdPalette.current
    val x = remember { mutableFloatStateOf(0.5f) } // valor local: manda mientras se toca y hasta que el núcleo confirme
    val touching = remember { mutableStateOf(false) }
    val holdLocal = remember { mutableStateOf(false) } // soltado: se mantiene el local hasta la confirmación (tope de 800 ms)
    val releases = remember { mutableIntStateOf(0) }
    LaunchedEffect(releases.intValue) {
        if (releases.intValue > 0) {
            delay(800)
            if (!touching.value) holdLocal.value = false
        }
    }
    LaunchedEffect(fx.ctl, holdLocal.value) {
        if (holdLocal.value && !touching.value && kotlin.math.abs(fx.ctl - x.floatValue) < 0.02f) holdLocal.value = false
    }
    // Sin dedo de la tablet, la tira sigue a `ctl` del núcleo (el MK2 también la mueve con su strip).
    val shownX = if (touching.value || holdLocal.value) x.floatValue else fx.ctl
    val speed = fx.looperOn
    Column(modifier, verticalArrangement = Arrangement.spacedBy(2.dp)) {
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
            LcdText("STRIP: ${if (speed) "SPEED" else fx.ctlLabel.ifEmpty { BeatFxDefaults.ctlLabelFor(fx.active) }}", size = 26.sp, overflow = TextOverflow.Ellipsis)
            LcdText(
                if (speed) String.format(Locale.US, "%+.2fx", BeatFxDefaults.looperSpeed(shownX))
                else String.format(Locale.US, "%d%%", (shownX * 100f).roundToInt()),
                size = 26.sp,
            )
        }
        Box(
            Modifier
                .fillMaxWidth()
                .weight(1f)
                .drawBehind {
                    val bw = 2.dp.toPx()
                    val on = touching.value || fx.ctlTouching // también se ilumina si el dedo está en el strip del MK2
                    if (on) drawRect(p.ink.copy(alpha = 0.18f), Offset(bw, bw), Size(size.width - 2 * bw, size.height - 2 * bw))
                    drawRect(p.ink, Offset(bw / 2, bw / 2), Size(size.width - bw, size.height - bw), style = Stroke(bw))
                    for (i in 1..9) { // regla de 10 divisiones
                        val gx = size.width * i / 10f
                        val len = if (i == 5) 18.dp.toPx() else 9.dp.toPx()
                        drawLine(p.ink.copy(alpha = 0.6f), Offset(gx, bw), Offset(gx, bw + len), strokeWidth = 1.dp.toPx())
                        drawLine(p.ink.copy(alpha = 0.6f), Offset(gx, size.height - bw), Offset(gx, size.height - bw - len), strokeWidth = 1.dp.toPx())
                    }
                    if (speed) { // marcas de −2, 0, 1× y +2 (los puntos fijos de la curva de velocidad)
                        for (mk in floatArrayOf(0f, 0.25f, 0.5f, 1f)) {
                            val gx = (size.width * mk).coerceIn(bw, size.width - bw)
                            drawLine(p.lit, Offset(gx, bw), Offset(gx, size.height - bw), strokeWidth = 2.dp.toPx())
                        }
                    }
                    val mx = size.width * shownX.coerceIn(0f, 1f)
                    drawLine(p.ink, Offset(mx, bw), Offset(mx, size.height - bw), strokeWidth = if (on) 8.dp.toPx() else 4.dp.toPx())
                }
                .pointerInput(Unit) {
                    awaitEachGesture {
                        val down = awaitFirstDown(requireUnconsumed = false)
                        down.consume()
                        fun fracOf(px: Float) = (px / size.width.coerceAtLeast(1)).coerceIn(0f, 1f)
                        var cur = fracOf(down.position.x)
                        x.floatValue = cur
                        touching.value = true
                        holdLocal.value = true
                        var lastAt = SystemClock.uptimeMillis()
                        val first = cur
                        ui.cmd { beatFxSetCtl(first, true) }
                        try {
                            while (true) {
                                val ev = awaitPointerEvent()
                                val ch = ev.changes.firstOrNull { it.id == down.id } ?: break
                                if (!ch.pressed) break
                                ch.consume()
                                cur = fracOf(ch.position.x)
                                x.floatValue = cur
                                val now = SystemClock.uptimeMillis()
                                if (now - lastAt >= CTL_MS) {
                                    lastAt = now
                                    val v = cur
                                    ui.cmd { beatFxSetCtl(v, true) }
                                }
                            }
                        } finally {
                            touching.value = false
                            releases.intValue++
                            val v = cur
                            ui.cmd { beatFxSetCtl(v, false) }
                        }
                    }
                },
        )
        if (speed) { // etiquetas bajo las marcas, a su x (el sesgo del alineamiento reparte de 0 a 1 el ancho)
            Box(Modifier.fillMaxWidth().height(24.dp)) {
                for ((label, mk) in listOf("-2" to 0f, "0" to 0.25f, "1x" to 0.5f, "+2" to 1f)) {
                    LcdText(label, modifier = Modifier.align(BiasAlignment(2f * mk - 1f, 0f)), size = 22.sp)
                }
            }
        }
    }
}

private const val CTL_MS = 15L

// ---------------------------------------------------------------------------------------------
// Preview
// ---------------------------------------------------------------------------------------------

private fun beatFxPreviewUi(): Mk2Ui = previewUi().also {
    it.core = it.core.copy(beatFx = parseUiStatus(FakeData.beatFxStatusJson()).ui.beatFx)
}

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun BeatFxScreenPreview() {
    val ui = remember { beatFxPreviewUi() }
    PreviewChassis { BeatFxScreen(ui, Modifier.fillMaxSize().padding(16.dp)) }
}
