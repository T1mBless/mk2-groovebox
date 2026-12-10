package dev.mk2.groovebox.library

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.Date

class VideoImportTest {
    private fun le(b: ByteArray, off: Int, n: Int): Long {
        var v = 0L
        for (i in 0 until n) v = v or ((b[off + i].toLong() and 0xFF) shl (8 * i))
        return v
    }

    @Test
    fun fileSinkWritesHeaderWithRealSizes() {
        val f = File.createTempFile("mk2sink", ".wav")
        try {
            // buffer minimo (64) para forzar varios vuelcos
            val sink = FilePcmSink(f, 64)
            val frames = 1000 // estereo de 16 bits = 4000 bytes
            val src = ByteBuffer.allocate(frames * 4).order(ByteOrder.LITTLE_ENDIAN)
            for (i in 0 until frames) src.putShort(i.toShort()).putShort((-i).toShort())
            src.flip()
            assertTrue(PcmConvert.append(src, frames * 4, PcmConvert.ENC_16, sink))
            sink.putShort(7)
            sink.putShort(-7)
            assertEquals(4004L, sink.dataBytes)
            sink.finish(44100, 2)
            val b = f.readBytes()
            assertEquals(44 + 4004, b.size)
            assertEquals("RIFF", String(b, 0, 4, Charsets.US_ASCII))
            assertEquals(36L + 4004, le(b, 4, 4))
            assertEquals("data", String(b, 36, 4, Charsets.US_ASCII))
            assertEquals(4004L, le(b, 40, 4))
            assertEquals(2L, le(b, 22, 2))
            assertEquals(44100L, le(b, 24, 4))
            assertEquals(1L, le(b, 1 * 4 + 44 + 0, 2)) // muestra L del frame 1
            assertEquals(0xFFFFL, le(b, 1 * 4 + 44 + 2, 2)) // R = -1
            assertEquals(7L, le(b, 44 + 4000, 2))
        } finally {
            f.delete()
        }
    }

    @Test
    fun fileSinkFloatAndEmpty() {
        val f = File.createTempFile("mk2sink", ".wav")
        try {
            val sink = FilePcmSink(f)
            val src = ByteBuffer.allocate(4).order(ByteOrder.LITTLE_ENDIAN)
            src.putFloat(0.5f).flip()
            PcmConvert.append(src, 4, PcmConvert.ENC_FLOAT, sink)
            sink.finish(48000, 1)
            val b = f.readBytes()
            assertEquals(48, b.size)
            assertEquals(3L, le(b, 20, 2))
            assertEquals(32L, le(b, 34, 2))
            assertEquals(4L, le(b, 40, 4))
        } finally {
            f.delete()
        }
    }

    @Test
    fun sanitizeKeepsAsciiAndTrims() {
        val t = Date(0)
        assertEquals("Mi video (1)", VideoNames.sanitize("Mi   video (1).mp4", t))
        assertEquals("Cancion", VideoNames.sanitize("Canción.mov", t)) // la o con acento se quita
        assertEquals("a_b-c.d", VideoNames.sanitize("a_b-c.d.mp4", t))
        assertTrue(VideoNames.sanitize("ビデオ.mp4", t).startsWith("VIDEO_"))
        assertTrue(VideoNames.sanitize(null, t).startsWith("VIDEO_"))
        assertTrue(VideoNames.sanitize("   ", t).matches(Regex("VIDEO_\\d{8}_\\d{6}")))
        assertEquals(40, VideoNames.sanitize("x".repeat(100) + ".mp4", t).length)
    }

    @Test
    fun uniqueFileAddsSuffix() {
        val dir = File(System.getProperty("java.io.tmpdir"), "mk2uniq" + System.nanoTime()).also { it.mkdirs() }
        try {
            assertEquals("clip.wav", VideoNames.uniqueFile(dir, "clip").also { it.createNewFile() }.name)
            assertEquals("clip_2.wav", VideoNames.uniqueFile(dir, "clip").also { it.createNewFile() }.name)
            assertEquals("clip_3.wav", VideoNames.uniqueFile(dir, "clip").name)
        } finally {
            dir.deleteRecursively()
        }
    }

    @Test
    fun clockFormat() {
        assertEquals("2:31", VideoNames.clock(151.2))
        assertEquals("0:05", VideoNames.clock(5.0))
        assertEquals("10:00", VideoNames.clock(600.0))
        assertEquals("1:02:03", VideoNames.clock(3723.0))
    }

    @Test
    fun videoExtensionsAreListed() {
        assertTrue(LibraryIds.isVideoName("Clip.MP4"))
        assertTrue(LibraryIds.isListedName("a.webm"))
        assertTrue(LibraryIds.isListedName("a.wav"))
        assertTrue(!LibraryIds.isAudioName("a.mp4"))
        assertTrue(!LibraryIds.isListedName("a.txt"))
    }
}
