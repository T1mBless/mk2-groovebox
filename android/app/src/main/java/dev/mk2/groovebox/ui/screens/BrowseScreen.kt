package dev.mk2.groovebox.ui.screens

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.Stable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalFocusManager
import androidx.compose.ui.platform.LocalSoftwareKeyboardController
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.TextFieldValue
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.tooling.preview.Preview
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.mk2.groovebox.ui.components.FKey
import dev.mk2.groovebox.ui.components.FKeyRow
import dev.mk2.groovebox.ui.components.HardKey
import dev.mk2.groovebox.ui.components.Lcd
import dev.mk2.groovebox.ui.components.LcdButton
import dev.mk2.groovebox.ui.components.LcdConfirmBand
import dev.mk2.groovebox.ui.components.LcdText
import dev.mk2.groovebox.ui.components.LcdTextField
import dev.mk2.groovebox.ui.components.LcdTitleBarPath
import dev.mk2.groovebox.ui.components.MenuLayer
import dev.mk2.groovebox.ui.components.VideoImportPanel
import dev.mk2.groovebox.ui.state.BrowseEntry
import dev.mk2.groovebox.ui.state.BrowseState
import dev.mk2.groovebox.ui.state.FakeData
import dev.mk2.groovebox.ui.state.FakeLibrarySource
import dev.mk2.groovebox.ui.state.Mk2Ui
import dev.mk2.groovebox.ui.state.UiMenu
import dev.mk2.groovebox.ui.state.parseUiStatus
import dev.mk2.groovebox.ui.theme.LcdTheme
import dev.mk2.groovebox.ui.theme.LocalLcdPalette
import dev.mk2.groovebox.ui.theme.Mk2Colors
import dev.mk2.groovebox.ui.theme.chassisStyle
import java.util.Locale
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.launch

/** Si el borde de la ventana de entradas queda a menos de tantas filas de lo visible, se pide mover la ventana. */
private const val EDGE_ROWS = 40
private val RowHeight = 44.dp

/**
 * Pantalla BROWSE (el núcleo manda: el MK2 y la tablet comparten ruta, selección y filtro).
 *
 * Ventana y desplazamiento: el núcleo entrega una ventana de hasta 200 entradas alrededor de `sel` (`entries`, con
 * `offset`). La lista de la tablet es un LazyColumn sobre esa ventana con clave = índice global (`offset + i`), así
 * que cuando el núcleo mueve la ventana el desplazamiento se conserva solo. Si el usuario se acerca a menos de
 * [EDGE_ROWS] filas del borde de la ventana (y hay más lista fuera), tras 120 ms de calma se llama a
 * `browseSelect` con la fila del centro de lo visible: el núcleo recentra la ventana ahí. Efecto lateral aceptado:
 * esa fila pasa a ser la seleccionada (y su preescucha suena si está activa).
 *
 * Gestos: tocar una fila no seleccionada = browseSelect (preescucha); tocar la ya seleccionada (o un doble toque,
 * que son dos toques seguidos) = abrir (los proyectos piden confirmar); Atrás = carpeta superior.
 */
@Composable
fun BrowseScreen(ui: Mk2Ui, modifier: Modifier = Modifier) {
    val flash = remember { LoadFlash() }
    val scope = rememberCoroutineScope()
    val loadToSlot: (Int) -> Unit = remember(ui, flash, scope) {
        { slot ->
            val b = ui.browse
            if (b.selectedIsAudio) {
                ui.cmd { browseLoadToSlot(b.sel, slot) }
                flash.trigger(slot, scope)
            }
        }
    }
    // Atrás sube una carpeta mientras haya ruta (MenuLayer, composable después, tiene prioridad si hay un menú abierto).
    val canUp by remember(ui) { derivedStateOf { ui.browse.path.isNotEmpty() } }
    BackHandler(enabled = canUp) { ui.cmd { browseUp() } }
    // Al entrar y al añadir/quitar carpetas, el núcleo vuelve a leer la biblioteca.
    val libVersion by ui.library.version.collectAsState()
    LaunchedEffect(libVersion) { ui.syncLibrary(libVersion) }

    Column(modifier, verticalArrangement = Arrangement.spacedBy(12.dp)) {
        Row(Modifier.weight(1f).fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(24.dp)) {
            Column(Modifier.weight(1f).fillMaxHeight(), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                BrowseLcd(ui, Modifier.fillMaxWidth().weight(1f))
                BrowseFKeys(ui, loadToSlot)
            }
            BrowseSide(ui, flash, loadToSlot, Modifier.width(430.dp).fillMaxHeight())
        }
        TransportRow(ui)
    }
}

/** Parpadeo del pad recién cargado (el estado se lee al componer la rejilla). */
@Stable
private class LoadFlash {
    var slot by mutableIntStateOf(-1)
        private set
    var on by mutableStateOf(false)
        private set
    private var job: Job? = null

    fun trigger(target: Int, scope: kotlinx.coroutines.CoroutineScope) {
        job?.cancel()
        slot = target
        job = scope.launch {
            repeat(4) {
                on = true
                delay(130)
                on = false
                delay(130)
            }
            slot = -1
        }
    }
}

@Composable
private fun rememberFolders(ui: Mk2Ui): List<Pair<String, String>> {
    val ver by ui.library.version.collectAsState()
    return remember(ver, ui) { runCatching { ui.library.folders() }.getOrDefault(emptyList()) }
}

// ---------------------------------------------------------------------------------------------
// LCD
// ---------------------------------------------------------------------------------------------

@Composable
private fun BrowseLcd(ui: Mk2Ui, modifier: Modifier) {
    Lcd(
        ui.lcdTheme.palette, modifier,
        onLongPress = { ui.openMenu(UiMenu.PALETTE) }, onBounds = ui::reportLcdBounds,
    ) {
        BrowseLcdContent(ui)
        LcdConfirmBand(ui)
    }
}

@Composable
private fun BrowseLcdContent(ui: Mk2Ui) {
    val b = ui.browse
    val folders = rememberFolders(ui)
    val isProjects = b.roots.isNotEmpty() && b.root == b.roots.lastIndex
    val needsFolder = !b.available ||
        (folders.isEmpty() && !isProjects && b.entries.isEmpty() && !b.busy && b.filter.isEmpty())
    Column(Modifier.fillMaxSize()) {
        LcdTitleBarPath(
            "== BROWSE ==", crumbs(b), if (b.busy) "LOADING…" else b.total.toString(),
        )
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
            Box(Modifier.weight(1f)) { if (b.roots.isNotEmpty()) RootTabs(ui, b.roots, b.root) }
            ViewKey(ui, Modifier.padding(end = 8.dp))
        }
        SearchField(ui, b.filter)
        Box(Modifier.weight(1f).fillMaxWidth()) {
            when {
                needsFolder -> NeedFolderPanel(ui, b.available)
                b.entries.isEmpty() -> if (!b.busy) {
                    Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
                        LcdText(if (b.filter.isNotEmpty()) "SIN RESULTADOS" else "VACÍO", size = 32.sp)
                    }
                }
                ui.browseColumns -> BrowseColumns(ui, b)
                else -> BrowseList(ui, b)
            }
        }
        StatusLine(b)
    }
}

/** Migas de la ruta: "/Samples/drums"; si hay más de 3 niveles, "…/a/b/c". */
private fun crumbs(b: BrowseState): String {
    val parts = b.path.ifEmpty { listOf(b.rootName).filter { it.isNotEmpty() } }
    val shown = if (parts.size > 3) listOf("…") + parts.takeLast(3) else parts
    return "/" + shown.joinToString("/")
}

/** Tecla "VISTA: LISTA/COLUM" (se guarda en SharedPreferences). */
@Composable
private fun ViewKey(ui: Mk2Ui, modifier: Modifier = Modifier) {
    val p = LocalLcdPalette.current
    Box(
        modifier
            .height(44.dp)
            .border(2.dp, p.ink)
            .pointerInput(Unit) { detectTapGestures { ui.toggleBrowseView() } }
            .padding(horizontal = 4.dp),
        contentAlignment = Alignment.Center,
    ) { LcdText(if (ui.browseColumns) "VISTA: COLUM" else "VISTA: LISTA", size = 26.sp) }
}

@Composable
private fun RootTabs(ui: Mk2Ui, roots: List<String>, active: Int) {
    val p = LocalLcdPalette.current
    Row(
        Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()).padding(horizontal = 8.dp, vertical = 2.dp),
        horizontalArrangement = Arrangement.spacedBy(6.dp),
    ) {
        roots.forEachIndexed { i, name ->
            Box(
                Modifier
                    .height(44.dp)
                    .border(2.dp, p.ink)
                    .pointerInput(i) { detectTapGestures { ui.cmd { browseSetRoot(i) } } }
                    .padding(horizontal = 4.dp),
                contentAlignment = Alignment.Center,
            ) { LcdText(name, inverse = i == active, size = 26.sp) }
        }
    }
}

/** Búsqueda: teclado del sistema y filtro enviado al núcleo con 200 ms de debounce. */
@Composable
private fun SearchField(ui: Mk2Ui, filter: String) {
    var tf by remember { mutableStateOf(TextFieldValue(filter)) }
    var sent by remember { mutableStateOf(filter) }
    val keyboard = LocalSoftwareKeyboardController.current
    val focusManager = LocalFocusManager.current
    // El filtro cambió fuera de aquí (MK2, cambio de carpeta): se refleja sin reenviarlo.
    LaunchedEffect(filter) {
        if (filter != tf.text && filter != sent) {
            sent = filter
            tf = TextFieldValue(filter)
        }
    }
    LaunchedEffect(tf.text) {
        val t = tf.text
        if (t != sent) {
            delay(200)
            sent = t
            ui.cmd { browseSetFilter(t) }
        }
    }
    LcdTextField(
        tf, { tf = it },
        Modifier.fillMaxWidth().padding(horizontal = 8.dp, vertical = 2.dp),
        placeholder = "BUSCAR…",
        imeAction = ImeAction.Search,
        onAction = { keyboard?.hide(); focusManager.clearFocus() },
        trailing = if (tf.text.isNotEmpty()) {
            {
                Box(
                    Modifier.width(48.dp).fillMaxHeight().pointerInput(Unit) { detectTapGestures { tf = TextFieldValue("") } },
                    contentAlignment = Alignment.Center,
                ) { LcdText("✕", size = 28.sp) }
            }
        } else null,
    )
}

@Composable
private fun StatusLine(b: BrowseState) {
    Box(Modifier.fillMaxWidth().height(34.dp).padding(horizontal = 8.dp), contentAlignment = Alignment.CenterStart) {
        if (b.error.isNotEmpty()) {
            LcdText("! ${b.error}", inverse = true, size = 24.sp)
        } else {
            val pos = if (b.total == 0) 0 else b.sel + 1
            LcdText("$pos/${b.total}  PREVIEW ${if (b.preview) "ON" else "OFF"}", size = 24.sp)
        }
    }
}

/** Sin carpetas SAF o sin biblioteca: explica cómo añadir una y dónde copiar WAV a mano. */
@Composable
private fun NeedFolderPanel(ui: Mk2Ui, available: Boolean) {
    val path = remember(ui) { runCatching { ui.library.samplesPath() }.getOrDefault("") }
    Column(
        Modifier.fillMaxSize().padding(horizontal = 14.dp, vertical = 8.dp),
        verticalArrangement = Arrangement.spacedBy(4.dp, Alignment.CenterVertically),
    ) {
        LcdText("AÑADE UNA CARPETA", size = 34.sp)
        LcdText(if (available) "No hay archivos aquí." else "La biblioteca no está disponible.", size = 24.sp)
        LcdText("Da acceso a tus samples con el botón,", size = 24.sp)
        LcdText("o copia WAV (adb o gestor de archivos) a:", size = 24.sp)
        path.chunked(46).forEach { LcdText(it, size = 22.sp) }
        LcdButton("+ AÑADIR CARPETA", { ui.library.requestAddFolder() }, Modifier.padding(top = 8.dp).width(300.dp))
    }
}

// ---------------------------------------------------------------------------------------------
// Lista virtualizada
// ---------------------------------------------------------------------------------------------

@Composable
private fun BrowseList(ui: Mk2Ui, b: BrowseState, compact: Boolean = false) {
    val p = LocalLcdPalette.current
    val listState = rememberLazyListState()
    val latest by rememberUpdatedState(b)
    // Última selección pedida desde aquí (toque o recentrado): el seguimiento de `sel` no la "corrige" con un salto.
    val requested = remember { intArrayOf(-1) }
    val lastKey = remember { arrayOf<String?>(null) }
    val asked = remember { intArrayOf(-1, -1) } // (fila, offset de la ventana) del último recentrado pedido

    val onTap = remember(ui) {
        { g: Int ->
            requested[0] = g
            if (g == ui.browse.sel) ui.openBrowseEntry(g) else ui.cmd { browseSelect(g) }
        }
    }

    // Sigue a `sel` cuando cambia desde fuera (jog del MK2) y reinicia el desplazamiento al cambiar de carpeta o filtro.
    LaunchedEffect(b.listingKey, b.sel, b.offset, b.entries.size) {
        val idx = b.sel - b.offset
        if (idx !in b.entries.indices) return@LaunchedEffect
        if (lastKey[0] != b.listingKey) {
            lastKey[0] = b.listingKey
            requested[0] = -1
            listState.scrollToItem((idx - 2).coerceAtLeast(0))
            return@LaunchedEffect
        }
        if (b.sel == requested[0]) return@LaunchedEffect
        val vis = listState.layoutInfo.visibleItemsInfo
        if (vis.isEmpty() || idx <= vis.first().index || idx >= vis.last().index) {
            listState.scrollToItem((idx - vis.size / 2).coerceAtLeast(0))
        }
    }

    // Pide más lista al acercarse a un borde de la ventana (ver la nota de BrowseScreen).
    LaunchedEffect(listState) {
        snapshotFlow {
            listState.firstVisibleItemIndex to (listState.layoutInfo.visibleItemsInfo.lastOrNull()?.index ?: 0)
        }.collectLatest { (first, last) ->
            delay(120)
            val cur = latest
            val n = cur.entries.size
            if (n == 0) return@collectLatest
            val nearTop = first < EDGE_ROWS && cur.offset > 0
            val nearBottom = last > n - 1 - EDGE_ROWS && cur.offset + n < cur.total
            if (nearTop || nearBottom) {
                // Si la selección sigue a la vista se vuelve a pedir ella misma (no se mueve); si no, la fila central.
                val selVisible = (cur.sel - cur.offset) in first..last
                val target = if (selVisible) cur.sel else cur.offset + (first + last) / 2
                if (asked[0] != target || asked[1] != cur.offset) {
                    asked[0] = target
                    asked[1] = cur.offset
                    requested[0] = target
                    ui.cmd { browseSelect(target) }
                }
            }
        }
    }

    Box(Modifier.fillMaxSize()) {
        LazyColumn(Modifier.fillMaxSize().padding(horizontal = if (compact) 2.dp else 8.dp), state = listState) {
            items(count = b.entries.size, key = { b.offset + it }) { i ->
                val g = b.offset + i
                BrowseRow(g, b.entries[i], g == b.sel, onTap, compact)
            }
        }
        // Posición dentro de la lista completa (se lee al dibujar: no recompone).
        Canvas(Modifier.align(Alignment.CenterEnd).width(5.dp).fillMaxHeight().padding(vertical = 2.dp)) {
            val cur = latest
            val shown = listState.layoutInfo.visibleItemsInfo.size.coerceAtLeast(1)
            if (cur.total <= shown) return@Canvas
            val thumb = (shown.toFloat() / cur.total * size.height).coerceAtLeast(18.dp.toPx())
            val first = (cur.offset + listState.firstVisibleItemIndex).toFloat()
            val y = (first / (cur.total - shown).coerceAtLeast(1)).coerceIn(0f, 1f) * (size.height - thumb)
            drawRect(p.ink, Offset(0f, y), Size(size.width, thumb))
        }
    }
}

@Composable
private fun BrowseRow(index: Int, e: BrowseEntry, selected: Boolean, onTap: (Int) -> Unit, compact: Boolean = false) {
    val p = LocalLcdPalette.current
    Row(
        Modifier
            .fillMaxWidth()
            .height(RowHeight)
            .background(if (selected) p.ink else Color.Transparent)
            .pointerInput(index) { detectTapGestures { onTap(index) } },
        verticalAlignment = Alignment.CenterVertically,
    ) {
        if (compact) {
            RowText(e.name, selected, Modifier.weight(1f), size = 26.sp, prefix = marker(e))
        } else {
            RowText(marker(e), selected, Modifier.width(58.dp))
            RowText(e.name, selected, Modifier.weight(1f))
            RowText(if (e.isDir || e.isProject) "" else formatSize(e.size), selected, Modifier.width(120.dp), TextAlign.End)
        }
    }
}

private fun marker(e: BrowseEntry) = if (e.isDir) "[D]" else if (e.isProject) "[P]" else ""

/** Texto de fila: en vídeo inverso si está seleccionada, con el mismo sangrado seleccionada o no. */
@Composable
private fun RowText(
    text: String, selected: Boolean, modifier: Modifier, align: TextAlign = TextAlign.Start,
    size: androidx.compose.ui.unit.TextUnit = 28.sp, prefix: String = "",
) {
    LcdText(
        if (prefix.isEmpty()) text else "$prefix $text", modifier.padding(horizontal = if (selected) 0.dp else 6.dp),
        inverse = selected, size = size, textAlign = align, overflow = TextOverflow.Ellipsis,
    )
}

// ---------------------------------------------------------------------------------------------
// Vista de columnas (estilo Finder): padre | actual | información
// ---------------------------------------------------------------------------------------------

/**
 * Elegida la variante "padre | actual | info": con el contrato actual el núcleo solo da la carpeta actual y `path`, así
 * que la abuela rara vez estaría disponible; en cambio el panel de información (nombre completo, tipo y tamaño) siempre
 * es útil. La columna padre sale de [dev.mk2.groovebox.ui.state.BrowseCache] (lo que esta UI vio al bajar); sin caché
 * (se navegó desde el MK2) solo muestra el nombre de la carpeta padre resaltado; en la raíz muestra la lista de raíces.
 * La columna actual es la misma lista virtualizada de la vista LISTA (misma ventana, selección y recentrado).
 */
@Composable
private fun BrowseColumns(ui: Mk2Ui, b: BrowseState) {
    val p = LocalLcdPalette.current
    Row(Modifier.fillMaxSize()) {
        Box(Modifier.weight(0.9f).fillMaxHeight()) { ParentColumn(ui, b) }
        Box(Modifier.width(2.dp).fillMaxHeight().background(p.ink))
        Box(Modifier.weight(1.35f).fillMaxHeight()) { BrowseList(ui, b, compact = true) }
        Box(Modifier.width(2.dp).fillMaxHeight().background(p.ink))
        Box(Modifier.weight(1f).fillMaxHeight()) { InfoColumn(b) }
    }
}

@Composable
private fun ParentColumn(ui: Mk2Ui, b: BrowseState) {
    if (b.path.isEmpty()) {
        // Raíz: la columna de la izquierda son las raíces (tocar una = browseSetRoot).
        Column(Modifier.fillMaxSize().padding(horizontal = 2.dp).verticalScroll(rememberScrollState())) {
            b.roots.forEachIndexed { i, name ->
                ColumnRow(name, i == b.root, "[D]") { ui.cmd { browseSetRoot(i) } }
            }
        }
        return
    }
    val level = remember(b.listingKey, b.entries.size, b.sel) { ui.browseCache.parentOf(b) }
    val cur = b.path.last()
    if (level == null) {
        // Sin caché: solo el nombre de la carpeta padre, resaltado (tocar = subir).
        val parentName = if (b.path.size >= 2) b.path[b.path.size - 2] else b.rootName
        Column(Modifier.fillMaxSize().padding(horizontal = 2.dp)) {
            ColumnRow(parentName.ifEmpty { "/" }, true, "[D]") { ui.browseJump(1, -1, false) }
        }
        return
    }
    val mark = level.indexOfName(cur)
    val state = rememberLazyListState()
    LaunchedEffect(b.listingKey) { state.scrollToItem((mark - 2).coerceAtLeast(0)) }
    LazyColumn(Modifier.fillMaxSize().padding(horizontal = 2.dp), state = state) {
        items(count = level.entries.size, key = { level.offset + it }) { i ->
            val e = level.entries[i]
            ColumnRow(e.name, i == mark, marker(e)) {
                // Entrada marcada = la carpeta actual: sin abrir de nuevo, solo (ups - 1) = 0 subidas.
                if (i != mark) ui.browseJump(1, level.offset + i, open = e.isDir)
            }
        }
    }
}

@Composable
private fun ColumnRow(name: String, marked: Boolean, prefix: String, onTap: () -> Unit) {
    val p = LocalLcdPalette.current
    Row(
        Modifier
            .fillMaxWidth()
            .height(RowHeight)
            .background(if (marked) p.ink else Color.Transparent)
            .pointerInput(name, marked) { detectTapGestures { onTap() } },
        verticalAlignment = Alignment.CenterVertically,
    ) {
        RowText(name, marked, Modifier.weight(1f), size = 26.sp, prefix = prefix)
    }
}

/** Panel de información de la entrada seleccionada: nombre completo (en varias líneas), tipo y tamaño. */
@Composable
private fun InfoColumn(b: BrowseState) {
    val e = b.selected
    Column(Modifier.fillMaxSize().padding(horizontal = 8.dp, vertical = 4.dp), verticalArrangement = Arrangement.spacedBy(2.dp)) {
        if (e == null) {
            LcdText("—", size = 26.sp)
            return@Column
        }
        val lines = e.name.chunked(INFO_CHARS)
        lines.take(INFO_LINES).forEachIndexed { i, s ->
            val last = i == INFO_LINES - 1 && lines.size > INFO_LINES
            LcdText(if (last) s.dropLast(1) + "…" else s, size = 26.sp, overflow = TextOverflow.Ellipsis, modifier = Modifier.fillMaxWidth())
        }
        Spacer(Modifier.height(8.dp))
        LcdText(
            when { e.isProject -> "PROYECTO"; e.isDir -> "CARPETA"; else -> "ARCHIVO" },
            size = 24.sp,
        )
        if (!e.isDir && !e.isProject) LcdText(formatSize(e.size), size = 24.sp)
        LcdText("${b.sel + 1}/${b.total}", size = 24.sp)
    }
}

/** Caracteres por línea y líneas máximas del nombre en el panel de información. */
private const val INFO_CHARS = 14
private const val INFO_LINES = 4

private fun formatSize(bytes: Long): String = when {
    bytes < 1024 -> "$bytes B"
    bytes < 1024 * 1024 -> "${bytes / 1024} KB"
    else -> String.format(Locale.US, "%.1f MB", bytes / 1048576.0)
}

// ---------------------------------------------------------------------------------------------
// Teclas F
// ---------------------------------------------------------------------------------------------

@Composable
private fun BrowseFKeys(ui: Mk2Ui, loadToSlot: (Int) -> Unit) {
    val available by remember(ui) { derivedStateOf { ui.browse.available } }
    val hasEntries by remember(ui) { derivedStateOf { ui.browse.entries.isNotEmpty() } }
    val audio by remember(ui) { derivedStateOf { ui.browse.selectedIsAudio } }
    val preview by remember(ui) { derivedStateOf { ui.browse.preview } }
    FKeyRow(
        listOf(
            FKey("◄ ARRIBA", enabled = available, onPress = { ui.cmd { browseUp() } }),
            FKey("ABRIR", enabled = hasEntries, onPress = { ui.openBrowseEntry(ui.browse.sel) }),
            FKey("PREVIEW", enabled = available, active = preview, led = Mk2Colors.LedGreen,
                onPress = { val on = !ui.browse.preview; ui.cmd { browsePreviewEnabled(on) } }),
            FKey("CARGAR → PAD", enabled = audio, onPress = { loadToSlot(ui.effectiveSlot) }),
            FKey("NUEVO", onPress = { ui.requestNewProject() }),
            FKey("GUARDAR", onPress = { ui.openSaveDialog() }),
        ),
    )
}

// ---------------------------------------------------------------------------------------------
// Panel derecho: bancos, mini rejilla de pads y carpetas
// ---------------------------------------------------------------------------------------------

@Composable
private fun BrowseSide(ui: Mk2Ui, flash: LoadFlash, loadToSlot: (Int) -> Unit, modifier: Modifier) {
    Column(modifier, verticalArrangement = Arrangement.spacedBy(10.dp)) {
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(5.dp)) {
            val bank = ui.bank
            for (i in 0 until 8) {
                HardKey(
                    label = ('A' + i).toString(), onClick = { ui.cmd { setBank(i) } },
                    modifier = Modifier.weight(1f), height = 30.dp, shadow = 0.dp, active = i == bank, cornerRadius = 3.dp,
                )
            }
        }
        AssignLabel(ui)
        BrowsePadGrid(ui, flash, loadToSlot, Modifier.weight(1f))
        VideoImportPanel(ui)
        FoldersPanel(ui)
    }
}

@Composable
private fun AssignLabel(ui: Mk2Ui) {
    val sel = ui.browse.selected
    val text = if (sel != null && !sel.isDir && !sel.isProject) {
        "TOCA UN PAD PARA CARGAR · BANCO ${'A' + ui.bank}"
    } else {
        "PADS · BANCO ${'A' + ui.bank} (SELECCIONA UN ARCHIVO)"
    }
    Text(text, color = Mk2Colors.TextDim, maxLines = 1, overflow = TextOverflow.Ellipsis, style = chassisStyle(11.sp, spacing = 1.6.sp))
}

@Composable
private fun BrowsePadGrid(ui: Mk2Ui, flash: LoadFlash, loadToSlot: (Int) -> Unit, modifier: Modifier) {
    val bank = ui.bank
    val names = ui.names
    val selected = ui.selectedSlot
    val onPad: (Int) -> Unit = remember(ui, loadToSlot) {
        { slot -> if (ui.browse.selectedIsAudio) loadToSlot(slot) else ui.selectSlotSilently(slot) }
    }
    Column(
        modifier
            .fillMaxWidth()
            .drawBehind { drawRoundRect(Mk2Colors.Recess, Offset.Zero, size, CornerRadius(8.dp.toPx())) }
            .padding(12.dp),
        verticalArrangement = Arrangement.spacedBy(10.dp),
    ) {
        PadRows.forEach { row ->
            Row(Modifier.weight(1f).fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                row.forEach { n ->
                    val slot = bank * 16 + n - 1
                    BrowsePad(
                        id = "${'A' + bank}${String.format(Locale.US, "%02d", n)}",
                        name = names.getOrElse(n - 1) { "" },
                        selected = slot == selected,
                        flashing = flash.slot == slot && flash.on,
                        slot = slot,
                        onPad = onPad,
                        modifier = Modifier.weight(1f).fillMaxHeight(),
                    )
                }
            }
        }
    }
}

@Composable
private fun BrowsePad(
    id: String, name: String, selected: Boolean, flashing: Boolean, slot: Int, onPad: (Int) -> Unit, modifier: Modifier,
) {
    Box(
        modifier
            .drawBehind {
                val corner = CornerRadius(5.dp.toPx())
                if (!flashing) drawRoundRect(Mk2Colors.KeyBorder, Offset(0f, 3.dp.toPx()), size, corner)
                val brush = if (flashing) {
                    Brush.verticalGradient(listOf(Mk2Colors.LedAmber, Mk2Colors.LedAmber.copy(alpha = 0.7f)))
                } else {
                    Brush.verticalGradient(listOf(Mk2Colors.PadTop, Mk2Colors.PadBottom))
                }
                drawRoundRect(brush, Offset.Zero, size, corner)
                if (selected) {
                    drawRoundRect(
                        Mk2Colors.LedAmber, Offset(1.dp.toPx(), 1.dp.toPx()),
                        Size(size.width - 2.dp.toPx(), size.height - 2.dp.toPx()), corner, style = Stroke(2.dp.toPx()),
                    )
                } else {
                    drawRoundRect(
                        Mk2Colors.KeyBorder, Offset(0.5.dp.toPx(), 0.5.dp.toPx()),
                        Size(size.width - 1.dp.toPx(), size.height - 1.dp.toPx()), corner, style = Stroke(1.dp.toPx()),
                    )
                }
            }
            .pointerInput(slot, onPad) { detectTapGestures { onPad(slot) } }
            .padding(7.dp),
    ) {
        Text(id, color = Mk2Colors.PadId, maxLines = 1, style = chassisStyle(11.sp, spacing = 1.1.sp))
        if (name.isNotEmpty()) {
            Text(
                name, color = Mk2Colors.PadLabelText, maxLines = 1, overflow = TextOverflow.Ellipsis,
                style = chassisStyle(11.sp, spacing = 0.sp),
                modifier = Modifier
                    .align(Alignment.BottomStart)
                    .background(Mk2Colors.PadLabelBg, RoundedCornerShape(2.dp))
                    .padding(horizontal = 5.dp, vertical = 1.dp),
            )
        }
    }
}

/** Carpetas autorizadas (SAF): quitar pide tocar dos veces; AÑADIR abre el selector del sistema. */
@Composable
private fun FoldersPanel(ui: Mk2Ui) {
    val folders = rememberFolders(ui)
    var confirm by remember { mutableStateOf<String?>(null) }
    val path = remember(ui) { runCatching { ui.library.samplesPath() }.getOrDefault("") }
    Column(
        Modifier.fillMaxWidth().background(Mk2Colors.Recess, RoundedCornerShape(8.dp)).padding(10.dp),
        verticalArrangement = Arrangement.spacedBy(6.dp),
    ) {
        Text("CARPETAS AUTORIZADAS", color = Mk2Colors.TextDim, style = chassisStyle(11.sp, spacing = 2.sp))
        Column(Modifier.heightIn(max = 90.dp).verticalScroll(rememberScrollState())) {
            if (folders.isEmpty()) {
                Text("Ninguna todavía", color = Mk2Colors.TextDim, style = chassisStyle(12.sp, spacing = 0.8.sp))
            }
            folders.forEach { (id, name) ->
                Row(Modifier.fillMaxWidth().heightIn(min = 44.dp), verticalAlignment = Alignment.CenterVertically) {
                    Text(
                        name, color = Mk2Colors.Text, maxLines = 1, overflow = TextOverflow.Ellipsis,
                        style = chassisStyle(13.sp, spacing = 0.8.sp), modifier = Modifier.weight(1f),
                    )
                    Spacer(Modifier.width(8.dp))
                    HardKey(
                        label = if (confirm == id) "¿SEGURO?" else "QUITAR",
                        onClick = { if (confirm == id) { confirm = null; ui.library.removeFolder(id) } else confirm = id },
                        height = 32.dp, shadow = 0.dp, active = confirm == id, fontSize = 11.sp, spacing = 1.2.sp,
                        stretch = false, horizontalPadding = 10.dp,
                    )
                }
            }
        }
        if (path.isNotEmpty()) {
            Text(
                "Samples de la app: $path", color = Mk2Colors.TextDim, maxLines = 2, overflow = TextOverflow.Ellipsis,
                style = chassisStyle(10.sp, spacing = 0.3.sp),
            )
        }
        HardKey("+ AÑADIR CARPETA", { ui.library.requestAddFolder() }, height = 36.dp, shadow = 2.dp, fontSize = 12.sp, spacing = 1.5.sp)
    }
}

// ---------------------------------------------------------------------------------------------
// Previews
// ---------------------------------------------------------------------------------------------

private fun previewBrowseUi(json: String, theme: LcdTheme = LcdTheme.VERDE, folders: Boolean = true): Mk2Ui =
    Mk2Ui(dev.mk2.groovebox.ui.state.FakeBackend, null, FakeLibrarySource(if (folders) FakeData.folders else emptyList())).also {
        val parsed = parseUiStatus(json)
        it.core = parsed.ui
        it.browse = parsed.browse
        it.project = parsed.project
        it.audio = dev.mk2.groovebox.ui.state.AudioInfo(48000, 22.0, 4, true)
        it.names = FakeData.kit
        it.bank = parsed.ui.bank
        it.selectedSlot = 19
        it.applyLcdTheme(theme)
    }

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun BrowseScreenPreview() {
    val ui = remember { previewBrowseUi(FakeData.browseStatusJson) }
    PreviewChassis { BrowseScreen(ui, Modifier.fillMaxSize()) }
}

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun BrowseScreenColumnsPreview() {
    val ui = remember {
        previewBrowseUi(FakeData.browseStatusJson).also {
            it.toggleBrowseView()
            // La UI "ya vio" la carpeta padre al bajar.
            it.browseCache.observe(
                it.browse.copy(path = it.browse.path.dropLast(1), entries = FakeData.browseParentEntries, offset = 0, sel = 1, total = 4),
            )
        }
    }
    PreviewChassis { BrowseScreen(ui, Modifier.fillMaxSize()) }
}

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun BrowseScreenColumnsNoCachePreview() {
    val ui = remember { previewBrowseUi(FakeData.browseStatusJson, LcdTheme.AMBAR).also { it.toggleBrowseView() } }
    PreviewChassis { BrowseScreen(ui, Modifier.fillMaxSize()) }
}

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun BrowseScreenProjectsPreview() {
    val ui = remember { previewBrowseUi(FakeData.browseProjectsStatusJson, LcdTheme.AMBAR) }
    PreviewChassis {
        BrowseScreen(ui, Modifier.fillMaxSize())
        MenuLayer(ui.also { it.requestLoad(1, "PROJ_003") })
    }
}

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun BrowseScreenEmptyPreview() {
    val ui = remember { previewBrowseUi(FakeData.browseEmptyStatusJson, folders = false) }
    PreviewChassis { BrowseScreen(ui, Modifier.fillMaxSize()) }
}

@Preview(widthDp = 1280, heightDp = 800)
@Composable
private fun BrowseScreenSavePreview() {
    val ui = remember { previewBrowseUi(FakeData.browseStatusJson, LcdTheme.AZUL).also { it.openSaveDialog() } }
    PreviewChassis {
        BrowseScreen(ui, Modifier.fillMaxSize())
        MenuLayer(ui)
    }
}
