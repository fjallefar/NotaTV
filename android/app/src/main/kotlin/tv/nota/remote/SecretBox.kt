package tv.nota.remote

import java.security.MessageDigest
import java.security.SecureRandom

/**
 * NaCl's secretbox (XSalsa20-Poly1305), the same as nacl.secretbox in the phone page and phonebox on the box:
 * nonce (24 bytes) + tag (16) + the message. Android has no such cipher of its own. Checked against tweetnacl-js in
 * SecretBoxTest. The screen mirroring sends its video through this at up to ~12 Mbit/s, so Salsa20 and Poly1305 work
 * on arrays of ints/longs without BigInteger or a temporary stream buffer.
 */
object SecretBox {
    private val random = SecureRandom()
    private const val MASK26 = 0x3ffffffL

    fun seal(msg: ByteArray, key: ByteArray, nonce: ByteArray = ByteArray(24).also(random::nextBytes)): ByteArray {
        val out = ByteArray(24 + 16 + msg.size)
        nonce.copyInto(out, 0)
        sealDetachedInto(msg, 0, msg.size, key, nonce, out, 24)
        return out
    }

    /** tag + ciphertext only, for a nonce both sides know (the mirroring frames use a counter nonce) */
    fun sealDetached(msg: ByteArray, key: ByteArray, nonce: ByteArray): ByteArray {
        val out = ByteArray(16 + msg.size)
        sealDetachedInto(msg, 0, msg.size, key, nonce, out, 0)
        return out
    }

    /** null = not made with this key, or changed on the way */
    fun open(box: ByteArray, key: ByteArray): ByteArray? {
        if (box.size < 40) return null
        val n = box.size - 40
        val plain = ByteArray(n)
        if (!openDetachedInto(box, 24, box.size - 24, key, box, 0, plain)) return null
        return plain
    }

    /** box is tag + ciphertext; null = not made with this key/nonce, or changed on the way */
    fun openDetached(box: ByteArray, key: ByteArray, nonce: ByteArray): ByteArray? {
        if (box.size < 16) return null
        val plain = ByteArray(box.size - 16)
        if (!openDetachedInto(box, 0, box.size, key, nonce, 0, plain)) return null
        return plain
    }

    private fun sealDetachedInto(msg: ByteArray, msgOff: Int, len: Int, key: ByteArray, nonce: ByteArray, out: ByteArray, outOff: Int) {
        val pk = ByteArray(32)
        streamXor(key, nonce, msg, msgOff, out, outOff + 16, len, pk)
        val tag = poly1305(out, outOff + 16, len, pk)
        tag.copyInto(out, outOff)
    }

    private fun openDetachedInto(box: ByteArray, boxOff: Int, boxLen: Int, key: ByteArray, nonce: ByteArray, nonceOff: Int, out: ByteArray): Boolean {
        if (boxLen < 16) return false
        val cOff = boxOff + 16
        val cLen = boxLen - 16
        val pk = ByteArray(32)
        polyKey(key, nonce, nonceOff, pk)
        val tag = poly1305(box, cOff, cLen, pk)
        var diff = 0
        for (i in 0 until 16) diff = diff or (tag[i].toInt() xor box[boxOff + i].toInt())
        if (diff != 0) return false
        streamXor(key, nonce, nonceOff, box, cOff, out, 0, cLen, pk)
        return true
    }

    private fun le32(b: ByteArray, i: Int): Long =
        (b[i].toLong() and 255) or ((b[i + 1].toLong() and 255) shl 8) or
            ((b[i + 2].toLong() and 255) shl 16) or ((b[i + 3].toLong() and 255) shl 24)

        private fun wle(b: ByteArray, i: Int): Int =
        (b[i].toInt() and 255) or ((b[i + 1].toInt() and 255) shl 8) or
            ((b[i + 2].toInt() and 255) shl 16) or (b[i + 3].toInt() shl 24)

    private fun q(x: IntArray, a: Int, b: Int, c: Int, d: Int) {
        x[b] = x[b] xor (x[a] + x[d]).rotateLeft(7)
        x[c] = x[c] xor (x[b] + x[a]).rotateLeft(9)
        x[d] = x[d] xor (x[c] + x[b]).rotateLeft(13)
        x[a] = x[a] xor (x[d] + x[c]).rotateLeft(18)
    }

    private fun rounds(x: IntArray) {
        repeat(10) {
            q(x, 0, 4, 8, 12); q(x, 5, 9, 13, 1); q(x, 10, 14, 2, 6); q(x, 15, 3, 7, 11)
            q(x, 0, 1, 2, 3); q(x, 5, 6, 7, 4); q(x, 10, 11, 8, 9); q(x, 15, 12, 13, 14)
        }
    }

    /** HSalsa20: a key of its own from the first 16 bytes of the nonce (8 words, little-endian) */
    private fun hsalsa(key: ByteArray, nonce: ByteArray, nonceOff: Int): IntArray {
        val x = IntArray(16)
        x[0] = 0x61707865; x[5] = 0x3320646e; x[10] = 0x79622d32; x[15] = 0x6b206574
        for (i in 0..3) {
            x[1 + i] = wle(key, 4 * i)
            x[11 + i] = wle(key, 16 + 4 * i)
        }
        x[6] = wle(nonce, nonceOff); x[7] = wle(nonce, nonceOff + 4)
        x[8] = wle(nonce, nonceOff + 8); x[9] = wle(nonce, nonceOff + 12)
        rounds(x)
        return IntArray(8) { x[intArrayOf(0, 5, 10, 15, 6, 7, 8, 9)[it]] }
    }

    /** Salsa20 block: x gets the 64 stream bytes as 16 little-endian words */
    private fun block(sub: IntArray, n0: Int, n1: Int, ctr: Long, x: IntArray, y: IntArray) {
        x[0] = 0x61707865; x[5] = 0x3320646e; x[10] = 0x79622d32; x[15] = 0x6b206574
        x[1] = sub[0]; x[2] = sub[1]; x[3] = sub[2]; x[4] = sub[3]
        x[11] = sub[4]; x[12] = sub[5]; x[13] = sub[6]; x[14] = sub[7]
        x[6] = n0; x[7] = n1
        x[8] = ctr.toInt(); x[9] = (ctr ushr 32).toInt()
        System.arraycopy(x, 0, y, 0, 16)
        rounds(x)
        for (i in 0 until 16) x[i] += y[i]
    }

    private fun putBytes(words: IntArray, firstWord: Int, countBytes: Int, out: ByteArray, outOff: Int) {
        for (i in 0 until countBytes) {
            val b = (words[firstWord + (i ushr 2)] ushr (8 * (i and 3))) and 255
            out[outOff + i] = b.toByte()
        }
    }

    private fun xorBytes(words: IntArray, firstWord: Int, src: ByteArray, srcOff: Int, dst: ByteArray, dstOff: Int, count: Int) {
        var i = 0
        while (i + 4 <= count) {
            val w = words[firstWord + (i ushr 2)]
            val s = srcOff + i
            val d = dstOff + i
            dst[d] = (src[s].toInt() xor (w and 255)).toByte()
            dst[d + 1] = (src[s + 1].toInt() xor ((w ushr 8) and 255)).toByte()
            dst[d + 2] = (src[s + 2].toInt() xor ((w ushr 16) and 255)).toByte()
            dst[d + 3] = (src[s + 3].toInt() xor (w ushr 24)).toByte()
            i += 4
        }
        while (i < count) {
            val b = (words[firstWord + (i ushr 2)] ushr (8 * (i and 3))) and 255
            dst[dstOff + i] = (src[srcOff + i].toInt() xor b).toByte()
            i++
        }
    }

    /** the first 32 bytes of the stream are the Poly1305 key */
    private fun polyKey(key: ByteArray, nonce: ByteArray, nonceOff: Int, out: ByteArray) {
        val sub = hsalsa(key, nonce, nonceOff)
        val n0 = wle(nonce, nonceOff + 16); val n1 = wle(nonce, nonceOff + 20)
        val x = IntArray(16); val y = IntArray(16)
        block(sub, n0, n1, 0, x, y)
        putBytes(x, 0, 32, out, 0)
    }

    /** message XOR stream from byte 32 on (the secretbox convention); pk gets the Poly1305 key */
    private fun streamXor(
        key: ByteArray, nonce: ByteArray, msg: ByteArray, msgOff: Int, out: ByteArray, outOff: Int, len: Int, pk: ByteArray
    ) = streamXor(key, nonce, 0, msg, msgOff, out, outOff, len, pk)

    private fun streamXor(
        key: ByteArray, nonce: ByteArray, nonceOff: Int, msg: ByteArray, msgOff: Int, out: ByteArray, outOff: Int, len: Int, pk: ByteArray
    ) {
        val sub = hsalsa(key, nonce, nonceOff)
        val n0 = wle(nonce, nonceOff + 16); val n1 = wle(nonce, nonceOff + 20)
        val x = IntArray(16); val y = IntArray(16)
        block(sub, n0, n1, 0, x, y)
        putBytes(x, 0, 32, pk, 0)
        val first = if (len < 32) len else 32
        if (first > 0) xorBytes(x, 8, msg, msgOff, out, outOff, first)
        var pos = first
        var ctr = 1L
        while (pos < len) {
            block(sub, n0, n1, ctr++, x, y)
            val n = if (len - pos < 64) len - pos else 64
            xorBytes(x, 0, msg, msgOff + pos, out, outOff + pos, n)
            pos += n
        }
    }

    /** Poly1305 with 5 x 26-bit limbs (the same arithmetic as poly1305-donna), no BigInteger */
    private fun poly1305(m: ByteArray, off: Int, len: Int, key: ByteArray): ByteArray {
        val r0 = le32(key, 0) and 0x3ffffffL
        val r1 = (le32(key, 3) ushr 2) and 0x3ffff03L
        val r2 = (le32(key, 6) ushr 4) and 0x3ffc0ffL
        val r3 = (le32(key, 9) ushr 6) and 0x3f03fffL
        val r4 = (le32(key, 12) ushr 8) and 0x00fffffL
        val s1 = r1 * 5; val s2 = r2 * 5; val s3 = r3 * 5; val s4 = r4 * 5
        var h0 = 0L; var h1 = 0L; var h2 = 0L; var h3 = 0L; var h4 = 0L
        val block = ByteArray(16)
        var pos = 0
        while (pos < len) {
            val n = if (len - pos < 16) len - pos else 16
            if (n == 16) {
                System.arraycopy(m, off + pos, block, 0, 16)
            } else {
                java.util.Arrays.fill(block, 0)
                System.arraycopy(m, off + pos, block, 0, n)
                block[n] = 1
            }
            val t0 = le32(block, 0)
            val t1 = le32(block, 4)
            val t2 = le32(block, 8)
            val t3 = le32(block, 12)
            val hibit = if (n == 16) (1L shl 24) else 0L
            h0 += t0 and MASK26
            h1 += ((t0 ushr 26) or (t1 shl 6)) and MASK26
            h2 += ((t1 ushr 20) or (t2 shl 12)) and MASK26
            h3 += ((t2 ushr 14) or (t3 shl 18)) and MASK26
            h4 += (t3 ushr 8) or hibit

            val d0 = h0 * r0 + h1 * s4 + h2 * s3 + h3 * s2 + h4 * s1
            var d1 = h0 * r1 + h1 * r0 + h2 * s4 + h3 * s3 + h4 * s2
            var d2 = h0 * r2 + h1 * r1 + h2 * r0 + h3 * s4 + h4 * s3
            var d3 = h0 * r3 + h1 * r2 + h2 * r1 + h3 * r0 + h4 * s4
            var d4 = h0 * r4 + h1 * r3 + h2 * r2 + h3 * r1 + h4 * r0
            var c = d0 ushr 26
            h0 = d0 and MASK26
            d1 += c; c = d1 ushr 26; h1 = d1 and MASK26
            d2 += c; c = d2 ushr 26; h2 = d2 and MASK26
            d3 += c; c = d3 ushr 26; h3 = d3 and MASK26
            d4 += c; c = d4 ushr 26; h4 = d4 and MASK26
            h0 += c * 5; c = h0 ushr 26; h0 = h0 and MASK26; h1 += c
            pos += 16
        }

        var c = h1 ushr 26; h1 = h1 and MASK26; h2 += c; c = h2 ushr 26; h2 = h2 and MASK26
        h3 += c; c = h3 ushr 26; h3 = h3 and MASK26; h4 += c; c = h4 ushr 26; h4 = h4 and MASK26
        h0 += c * 5; c = h0 ushr 26; h0 = h0 and MASK26; h1 += c

        var g0 = h0 + 5; var gc = g0 ushr 26; g0 = g0 and MASK26
        var g1 = h1 + gc; gc = g1 ushr 26; g1 = g1 and MASK26
        var g2 = h2 + gc; gc = g2 ushr 26; g2 = g2 and MASK26
        var g3 = h3 + gc; gc = g3 ushr 26; g3 = g3 and MASK26
        val g4 = h4 + gc - (1L shl 26)
        if (g4 >= 0) {
            h0 = g0; h1 = g1; h2 = g2; h3 = g3; h4 = g4 and MASK26
        }

        val w0 = (h0 or (h1 shl 26)) and 0xffffffffL
        val w1 = ((h1 ushr 6) or (h2 shl 20)) and 0xffffffffL
        val w2 = ((h2 ushr 12) or (h3 shl 14)) and 0xffffffffL
        val w3 = ((h3 ushr 18) or (h4 shl 8)) and 0xffffffffL
        var f = w0 + le32(key, 16)
        val o0 = f and 0xffffffffL
        var carry = f ushr 32
        f = w1 + le32(key, 20) + carry
        val o1 = f and 0xffffffffL
        carry = f ushr 32
        f = w2 + le32(key, 24) + carry
        val o2 = f and 0xffffffffL
        carry = f ushr 32
        f = w3 + le32(key, 28) + carry
        val o3 = f and 0xffffffffL
        val tag = ByteArray(16)
        for (k in 0..3) {
            tag[k] = (o0 ushr (8 * k)).toByte()
            tag[4 + k] = (o1 ushr (8 * k)).toByte()
            tag[8 + k] = (o2 ushr (8 * k)).toByte()
            tag[12 + k] = (o3 ushr (8 * k)).toByte()
        }
        return tag
    }
}
