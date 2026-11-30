package dev.mk2.groovebox.library

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.nio.ByteBuffer
import java.nio.ByteOrder

// Requiere testImplementation("junit:junit:4.13.2") en app/build.gradle.kts (no esta en la cache local de Gradle).
class LibraryPureTest {
    private fun le(b: ByteArray, off: Int, n: Int): Long {
        var v = 0L
        for (i in 0 until n) v = v or ((b[off + i].toLong() and 0xFF) shl (8 * i))
        return v
    }

    @Test
    fun wavHeaderPcm16() {
        val h = WavHeader.build(1000, 44100, 2, 16, false)
        assertEquals(44, h.size)
        assertEquals("RIFF", String(h, 0, 4, Charsets.US_ASCII))
        assertEquals(1036L, le(h, 4, 4))
        assertEquals("WAVEfmt ", String(h, 8, 8, Charsets.US_ASCII))
        assertEquals(16L, le(h, 16, 4))
        assertEquals(1L, le(h, 20, 2))
        assertEquals(2L, le(h, 22, 2))
        assertEquals(44100L, le(h, 24, 4))
        assertEquals(176400L, le(h, 28, 4))
        assertEquals(4L, le(h, 32, 2))
        assertEquals(16L, le(h, 34, 2))
        assertEquals("data", String(h, 36, 4, Charsets.US_ASCII))
        assertEquals(1000L, le(h, 40, 4))
    }

    @Test
    fun wavHeaderFloatMono() {
        val h = WavHeader.build(8, 48000, 1, 32, true)
        assertEquals(3L, le(h, 20, 2))
        assertEquals(4L, le(h, 32, 2))
        assertEquals(32L, le(h, 34, 2))
    }

    @Test
    fun sinkProducesWholeWav() {
        val sink = PcmSink(16)
        val src = ByteBuffer.allocate(8).order(ByteOrder.LITTLE_ENDIAN)
        src.putShort(1).putShort(-2).putShort(3).putShort(-4).flip()
        assertTrue(PcmConvert.append(src, 8, PcmConvert.ENC_16, sink))
        val wav = sink.toWav(44100, 2)
        assertEquals(52, wav.size)
        assertEquals(8L, le(wav, 40, 4))
        assertEquals(1L, le(wav, 44, 2))
    }

    @Test
    fun floatInputGivesFloatWav() {
        val sink = PcmSink(16)
        val src = ByteBuffer.allocate(4).order(ByteOrder.LITTLE_ENDIAN)
        src.putFloat(0.5f).flip()
        PcmConvert.append(src, 4, PcmConvert.ENC_FLOAT, sink)
        val wav = sink.toWav(48000, 1)
        assertEquals(3L, le(wav, 20, 2))
        assertEquals(java.lang.Float.floatToIntBits(0.5f).toLong() and 0xFFFFFFFFL, le(wav, 44, 4))
    }

    @Test
    fun parseIds() {
        assertEquals(LibraryId.FilePath("/sdcard/a b/x.wav"), LibraryIds.parse("file:/sdcard/a b/x.wav"))
        val tree = "content://com.android.externalstorage.documents/tree/primary%3AMusic"
        assertEquals(LibraryId.Saf(tree, "primary:Music/a|b"), LibraryIds.parse(LibraryIds.saf(tree, "primary:Music/a|b")))
        assertNull(LibraryIds.parse("file:"))
        assertNull(LibraryIds.parse("saf:nobar"))
        assertNull(LibraryIds.parse("saf:|doc"))
        assertNull(LibraryIds.parse("saf:tree|"))
        assertNull(LibraryIds.parse("otra"))
    }

    @Test
    fun audioNames() {
        assertTrue(LibraryIds.isAudioName("Kick.WAV"))
        assertTrue(LibraryIds.isAudioName("a.opus"))
        assertTrue(!LibraryIds.isAudioName("notas.txt"))
        assertTrue(!LibraryIds.isAudioName("wav"))
        assertTrue(LibraryIds.isWavName("x.wave"))
        assertArrayEquals(charArrayOf(' ', 'a'), LibraryIds.cleanField("\u001Fa").toCharArray())
    }
}
