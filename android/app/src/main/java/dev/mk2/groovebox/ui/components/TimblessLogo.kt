package dev.mk2.groovebox.ui.components

/**
 * Logo "TIMBLESS" en pixel art propio (82x12, '#' = pixel encendido).
 *
 * IMPORTANTE: es la copia del bitmap de core/include/mk2/app/logo_timbless.hpp (el que dibuja el LCD del MK2).
 * Los dos DEBEN MANTENERSE IGUALES: si cambias uno, cambia el otro.
 */
object TimblessLogo {
    const val W = 82
    const val H = 12

    val ROWS: List<String> = listOf(
        "...##########..##..##........##..########...##........########...#######...#######",
        "..##########..##..###......###..##.....##..##........########..########..########.",
        "......##......##..####....####..##.....##..##........##........##........##.......",
        "......##......##..##.##..##.##..##.....##..##........##........##........##.......",
        ".....##......##..##..####..##..########...##........######.....######....######...",
        ".....##......##..##...##...##..########...##........######.....######....######...",
        ".....##......##..##........##..##.....##..##........##..............##........##..",
        "....##......##..##........##..##.....##..##........##..............##........##...",
        "....##......##..##........##..##.....##..########..########..########..########...",
        "....##......##..##........##..########...########..########..#######...#######....",
        "..................................................................................",
        "####..############################################################################"
    )

    /** Coordenadas (x, y) de los pixeles encendidos, en orden de lectura. */
    val lit: List<Pair<Int, Int>> = buildList {
        for (y in 0 until H) for (x in 0 until W) if (ROWS[y][x] == '#') add(x to y)
    }

    /** Orden de aparicion pixel a pixel (indices de [lit]), barajado con semilla fija. */
    val revealOrder: IntArray = IntArray(lit.size) { it }.also { a ->
        val rnd = java.util.Random(0x7131B1E5L)
        for (i in a.size - 1 downTo 1) {
            val j = rnd.nextInt(i + 1)
            val t = a[i]; a[i] = a[j]; a[j] = t
        }
    }

    /** rank[i] = momento (0..lit.size-1) en que aparece el pixel lit[i]. */
    val rank: IntArray = IntArray(lit.size).also { r -> revealOrder.forEachIndexed { pos, idx -> r[idx] = pos } }
}
