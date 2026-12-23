package tv.nota.remote

import java.io.ByteArrayOutputStream

/**
 * A small MPEG-TS muxer for the phone's H.264 and AAC: PAT/PMT, PES with PTS, PCR on the video PID, an AUD on every
 * access unit, and the cached SPS/PPS before every keyframe. Free of Android classes, so the JVM tests run it and
 * check the result with ffprobe.
 * Timestamps are microseconds on one clock (System.nanoTime); both tracks keep their own PTS, so mpv can sync them.
 */
class TsMuxer(private val hasAudio: Boolean) {
    private val videoPid = 0x100
    private val audioPid = 0x101
    private val pmtPid = 0x1000
    private var patCc = 0
    private var pmtCc = 0
    private var videoCc = 0
    private var audioCc = 0
    private var psiWritten = false
    private var lastPsiUs = Long.MIN_VALUE
    private var spsPps = ByteArray(0)
    private var audioConfig: ByteArray? = null
    private val out = ByteArrayOutputStream(188 * 64)
    private val aud = byteArrayOf(0, 0, 0, 1, 9, 0xf0.toByte())

    @Synchronized
    fun setVideoConfig(annexB: ByteArray) { spsPps = extractParameterSets(annexB) }

    @Synchronized
    fun setAudioConfig(asc: ByteArray) { audioConfig = asc.copyOf() }

    /** after a reconnect: start again with PAT/PMT and continuity 0, but keep the SPS/PPS and AAC config */
    @Synchronized
    fun resetStream() {
        out.reset()
        patCc = 0; pmtCc = 0; videoCc = 0; audioCc = 0
        psiWritten = false
        lastPsiUs = Long.MIN_VALUE
    }

    @Synchronized
    fun writeVideo(ptsUs: Long, frame: ByteArray, keyframe: Boolean): ByteArray {
        val data = prepareVideo(frame, keyframe)
        val pts90 = to90(ptsUs)
        ensurePsi(ptsUs, keyframe)
        writePes(videoPid, 0xe0, pts90, data, pcr = true)
        val b = out.toByteArray()
        out.reset()
        return b
    }

    @Synchronized
    fun writeAudio(ptsUs: Long, frame: ByteArray): ByteArray {
        if (!hasAudio) return ByteArray(0)
        val data = wrapAdts(frame)
        ensurePsi(ptsUs, false)
        writePes(audioPid, 0xc0, to90(ptsUs), data, pcr = false)
        val b = out.toByteArray()
        out.reset()
        return b
    }

    private fun to90(us: Long): Long {
        val v = if (us < 0) 0L else us * 9L / 100L
        return v and 0x1ffffffffL
    }

    private fun ensurePsi(ptsUs: Long, keyframe: Boolean) {
        if (psiWritten && !keyframe && lastPsiUs != Long.MIN_VALUE && ptsUs >= lastPsiUs && ptsUs - lastPsiUs < 500_000L) return
        writePsi()
        psiWritten = true
        lastPsiUs = ptsUs
    }

    // ---------- PSI ----------

    private fun writePsi() {
        val pat = ByteArray(16)
        var p = 0
        pat[p++] = 0x00
        val patLen = 13
        pat[p++] = (0xb0 or (patLen ushr 8)).toByte()
        pat[p++] = patLen.toByte()
        pat[p++] = 0x00; pat[p++] = 0x01
        pat[p++] = 0xc1.toByte()
        pat[p++] = 0x00; pat[p++] = 0x00
        pat[p++] = 0x00; pat[p++] = 0x01
        pat[p++] = (0xe0 or ((pmtPid ushr 8) and 0x1f)).toByte()
        pat[p++] = pmtPid.toByte()
        val patCrc = crc32(pat, p)
        pat[p++] = (patCrc ushr 24).toByte(); pat[p++] = (patCrc ushr 16).toByte()
        pat[p++] = (patCrc ushr 8).toByte(); pat[p++] = patCrc.toByte()
        writeSection(0, pat, p, patCc)
        patCc = (patCc + 1) and 0x0f

        val streams = if (hasAudio) 2 else 1
        val pmt = ByteArray(32)
        p = 0
        pmt[p++] = 0x02
        val pmtLen = 9 + streams * 5 + 4
        pmt[p++] = (0xb0 or (pmtLen ushr 8)).toByte()
        pmt[p++] = pmtLen.toByte()
        pmt[p++] = 0x00; pmt[p++] = 0x01
        pmt[p++] = 0xc1.toByte()
        pmt[p++] = 0x00; pmt[p++] = 0x00
        pmt[p++] = (0xe0 or ((videoPid ushr 8) and 0x1f)).toByte()
        pmt[p++] = videoPid.toByte()
        pmt[p++] = 0xf0.toByte(); pmt[p++] = 0x00
        pmt[p++] = 0x1b
        pmt[p++] = (0xe0 or ((videoPid ushr 8) and 0x1f)).toByte()
        pmt[p++] = videoPid.toByte()
        pmt[p++] = 0xf0.toByte(); pmt[p++] = 0x00
        if (hasAudio) {
            pmt[p++] = 0x0f
            pmt[p++] = (0xe0 or ((audioPid ushr 8) and 0x1f)).toByte()
            pmt[p++] = audioPid.toByte()
            pmt[p++] = 0xf0.toByte(); pmt[p++] = 0x00
        }
        val pmtCrc = crc32(pmt, p)
        pmt[p++] = (pmtCrc ushr 24).toByte(); pmt[p++] = (pmtCrc ushr 16).toByte()
        pmt[p++] = (pmtCrc ushr 8).toByte(); pmt[p++] = pmtCrc.toByte()
        writeSection(pmtPid, pmt, p, pmtCc)
        pmtCc = (pmtCc + 1) and 0x0f
    }

    private fun writeSection(pid: Int, section: ByteArray, len: Int, cc: Int) {
        val pkt = ByteArray(188)
        pkt[0] = 0x47
        pkt[1] = (0x40 or ((pid ushr 8) and 0x1f)).toByte()
        pkt[2] = pid.toByte()
        pkt[3] = (0x10 or (cc and 0x0f)).toByte()
        pkt[4] = 0 // pointer field
        System.arraycopy(section, 0, pkt, 5, len)
        for (i in 5 + len until 188) pkt[i] = 0xff.toByte()
        out.write(pkt, 0, 188)
    }

    // ---------- PES / TS ----------

    private fun writePes(pid: Int, streamId: Int, pts: Long, payload: ByteArray, pcr: Boolean) {
        val lenField = if (streamId == 0xe0) 0 else 8 + payload.size
        val pes = ByteArray(14 + payload.size)
        pes[0] = 0; pes[1] = 0; pes[2] = 1; pes[3] = streamId.toByte()
        MirrorProtocol.put16(pes, 4, lenField)
        pes[6] = 0x80.toByte()
        pes[7] = 0x80.toByte()
        pes[8] = 5
        val p = pts and 0x1ffffffffL
        pes[9] = (0x21 or ((p ushr 29) and 0x0e).toInt()).toByte()
        pes[10] = ((p ushr 22) and 0xff).toByte()
        pes[11] = (0x01 or ((p ushr 14) and 0xfe).toInt()).toByte()
        pes[12] = ((p ushr 7) and 0xff).toByte()
        pes[13] = (0x01 or ((p shl 1) and 0xfe).toInt()).toByte()
        System.arraycopy(payload, 0, pes, 14, payload.size)

        var pos = 0
        var first = true
        var cc = if (pid == videoPid) videoCc else audioCc
        while (pos < pes.size) {
            val remaining = pes.size - pos
            val pkt = ByteArray(188)
            val take: Int
            if (first && pcr) {
                take = if (remaining < 176) remaining else 176
                val adaptTotal = 184 - take
                pkt[0] = 0x47
                pkt[1] = ((0x40 or ((pid ushr 8) and 0x1f))).toByte()
                pkt[2] = pid.toByte()
                pkt[3] = (0x30 or (cc and 0x0f)).toByte()
                pkt[4] = (adaptTotal - 1).toByte()
                pkt[5] = 0x10 // PCR flag
                val base = p and 0x1ffffffffL
                pkt[6] = (base ushr 25).toByte()
                pkt[7] = (base ushr 17).toByte()
                pkt[8] = (base ushr 9).toByte()
                pkt[9] = (base ushr 1).toByte()
                pkt[10] = (((base and 1L) shl 7) or 0x7e).toByte()
                pkt[11] = 0
                val stuffEnd = 4 + adaptTotal
                for (i in 12 until stuffEnd) pkt[i] = 0xff.toByte()
                System.arraycopy(pes, pos, pkt, stuffEnd, take)
                pos += take
            } else {
                if (remaining >= 184) {
                    take = 184
                    pkt[0] = 0x47
                    pkt[1] = (((if (first) 0x40 else 0) or ((pid ushr 8) and 0x1f))).toByte()
                    pkt[2] = pid.toByte()
                    pkt[3] = (0x10 or (cc and 0x0f)).toByte()
                    System.arraycopy(pes, pos, pkt, 4, take)
                    pos += take
                } else {
                    take = remaining
                    val adaptTotal = 184 - take
                    pkt[0] = 0x47
                    pkt[1] = (((if (first) 0x40 else 0) or ((pid ushr 8) and 0x1f))).toByte()
                    pkt[2] = pid.toByte()
                    pkt[3] = (0x30 or (cc and 0x0f)).toByte()
                    pkt[4] = (adaptTotal - 1).toByte()
                    if (adaptTotal >= 2) pkt[5] = 0 // flags: stuffing only
                    for (i in 6 until 4 + adaptTotal) pkt[i] = 0xff.toByte()
                    System.arraycopy(pes, pos, pkt, 4 + adaptTotal, take)
                    pos += take
                }
            }
            out.write(pkt, 0, 188)
            cc = (cc + 1) and 0x0f
            first = false
        }
        if (pid == videoPid) videoCc = cc else audioCc = cc
    }

    // ---------- H.264 ----------

    private fun prepareVideo(frame: ByteArray, keyframe: Boolean): ByteArray {
        var hasAud = false
        var hasSps = false
        var hasPps = false
        forEachNal(frame) { type, _, _ ->
            if (type == 9) hasAud = true
            if (type == 7) hasSps = true
            if (type == 8) hasPps = true
        }
        val needSps = keyframe && spsPps.isNotEmpty() && !(hasSps && hasPps)
        if (hasAud && !needSps) return frame
        val b = ByteArrayOutputStream(frame.size + aud.size + spsPps.size + 16)
        val audEnd = if (hasAud && needSps) leadingAudEnd(frame) else -1
        if (audEnd > 0) {
            // the AUD must stay first so parsers attach SPS/PPS to this keyframe, not the previous AU
            b.write(frame, 0, audEnd)
            b.write(spsPps, 0, spsPps.size)
            b.write(frame, audEnd, frame.size - audEnd)
            return b.toByteArray()
        }
        if (!hasAud) b.write(aud, 0, aud.size)
        if (needSps) b.write(spsPps, 0, spsPps.size)
        b.write(frame, 0, frame.size)
        return b.toByteArray()
    }

    /** byte offset just past a leading AUD NAL, or -1 if the frame does not start with one */
    private fun leadingAudEnd(d: ByteArray): Int {
        val sc = startCodeLen(d, 0)
        if (sc == 0 || sc >= d.size) return -1
        if ((d[sc].toInt() and 0x1f) != 9) return -1
        val next = nextStartCode(d, sc)
        return if (next < 0) d.size else next
    }

    private fun extractParameterSets(annexB: ByteArray): ByteArray {
        val b = ByteArrayOutputStream()
        forEachNal(annexB) { type, start, scLen ->
            if (type == 7 || type == 8) {
                val end = nextStartCode(annexB, start + scLen)
                val e = if (end < 0) annexB.size else end
                b.write(0); b.write(0); b.write(0); b.write(1)
                b.write(annexB, start + scLen, e - (start + scLen))
            }
        }
        return b.toByteArray()
    }

    private fun startCodeLen(d: ByteArray, i: Int): Int {
        if (i + 3 < d.size && d[i] == 0.toByte() && d[i + 1] == 0.toByte() && d[i + 2] == 0.toByte() && d[i + 3] == 1.toByte()) return 4
        if (i + 2 < d.size && d[i] == 0.toByte() && d[i + 1] == 0.toByte() && d[i + 2] == 1.toByte()) return 3
        return 0
    }

    private fun nextStartCode(d: ByteArray, from: Int): Int {
        var i = from
        while (i + 2 < d.size) {
            if (d[i] == 0.toByte() && d[i + 1] == 0.toByte()) {
                if (d[i + 2] == 1.toByte()) return i
                if (i + 3 < d.size && d[i + 2] == 0.toByte() && d[i + 3] == 1.toByte()) return i
            }
            i++
        }
        return -1
    }

    private inline fun forEachNal(d: ByteArray, f: (type: Int, start: Int, scLen: Int) -> Unit) {
        var i = 0
        val n = d.size
        while (i + 2 < n) {
            val sc = startCodeLen(d, i)
            if (sc == 0) { i++; continue }
            val h = i + sc
            if (h >= n) break
            val type = d[h].toInt() and 0x1f
            f(type, i, sc)
            val next = nextStartCode(d, h)
            if (next < 0) break
            i = next
        }
    }

    // ---------- AAC in ADTS ----------

    private fun wrapAdts(frame: ByteArray): ByteArray {
        if (frame.size >= 7 && (frame[0].toInt() and 0xff) == 0xff && (frame[1].toInt() and 0xf0) == 0xf0) return frame
        var objectType = 2 // AAC LC
        var sfIndex = 3     // 48000
        var channels = 2
        val asc = audioConfig
        if (asc != null && asc.size >= 2) {
            val ot = (asc[0].toInt() ushr 3) and 0x1f
            val sfi = ((asc[0].toInt() and 7) shl 1) or ((asc[1].toInt() ushr 7) and 1)
            val cc = (asc[1].toInt() ushr 3) and 0x0f
            if (ot in 1..4) objectType = ot
            if (sfi in 0..12) sfIndex = sfi
            if (cc in 1..7) channels = cc
        }
        val len = frame.size + 7
        val out = ByteArray(len)
        out[0] = 0xff.toByte()
        out[1] = 0xf1.toByte()
        out[2] = ((((objectType - 1) and 3) shl 6) or ((sfIndex and 0x0f) shl 2) or ((channels ushr 2) and 1)).toByte()
        out[3] = (((channels and 3) shl 6) or ((len ushr 11) and 3)).toByte()
        out[4] = ((len ushr 3) and 0xff).toByte()
        out[5] = (((len and 7) shl 5) or 0x1f).toByte()
        out[6] = 0xfc.toByte()
        System.arraycopy(frame, 0, out, 7, frame.size)
        return out
    }

    private companion object {
        val crcTable = IntArray(256) { i ->
            var c = i shl 24
            repeat(8) {
                c = if ((c and 0x80000000.toInt()) != 0) (c shl 1) xor 0x04c11db7 else c shl 1
            }
            c
        }

        fun crc32(data: ByteArray, len: Int): Int {
            var c = -1
            for (i in 0 until len) c = (c shl 8) xor crcTable[((c ushr 24) xor (data[i].toInt() and 0xff)) and 0xff]
            return c
        }
    }
}
