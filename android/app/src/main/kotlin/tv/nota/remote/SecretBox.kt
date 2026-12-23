package tv.nota.remote

import java.math.BigInteger
import java.security.MessageDigest
import java.security.SecureRandom

/**
 * NaCl's secretbox (XSalsa20-Poly1305), the same as nacl.secretbox in the phone page and phonebox on the box:
 * nonce (24 bytes) + tag (16) + the message. Android has no such cipher of its own. Checked against tweetnacl-js in
 * SecretBoxTest. The messages are small (keys, the state, a poster), so it is written to be read, not to be fast.
 */
object SecretBox {
    private val random = SecureRandom()

    fun seal(msg: ByteArray, key: ByteArray, nonce: ByteArray = ByteArray(24).also(random::nextBytes)): ByteArray {
        val s = stream(key, nonce, 32 + msg.size)
        val c = ByteArray(msg.size) { (msg[it].toInt() xor s[32 + it].toInt()).toByte() }
        return nonce + poly1305(c, s) + c
    }

    /** null = not made with this key, or changed on the way */
    fun open(box: ByteArray, key: ByteArray): ByteArray? {
        if (box.size < 40) return null
        val c = box.copyOfRange(40, box.size)
        val s = stream(key, box.copyOf(24), 32 + c.size)
        if (!MessageDigest.isEqual(poly1305(c, s), box.copyOfRange(24, 40))) return null
        return ByteArray(c.size) { (c[it].toInt() xor s[32 + it].toInt()).toByte() }
    }

    private fun le(b: ByteArray, i: Int) =
        (b[i].toInt() and 255) or ((b[i + 1].toInt() and 255) shl 8) or ((b[i + 2].toInt() and 255) shl 16) or (b[i + 3].toInt() shl 24)

    private fun put(b: ByteArray, i: Int, v: Int) { for (k in 0..3) b[i + k] = (v ushr (8 * k)).toByte() }

    private fun block(key: ByteArray, input: ByteArray): IntArray {
        val x = IntArray(16)
        x[0] = 0x61707865; x[5] = 0x3320646e; x[10] = 0x79622d32; x[15] = 0x6b206574 // "expand 32-byte k"
        for (i in 0..3) { x[1 + i] = le(key, 4 * i); x[11 + i] = le(key, 16 + 4 * i); x[6 + i] = le(input, 4 * i) }
        return x
    }

    private fun rounds(x: IntArray) {
        fun q(a: Int, b: Int, c: Int, d: Int) {
            x[b] = x[b] xor (x[a] + x[d]).rotateLeft(7)
            x[c] = x[c] xor (x[b] + x[a]).rotateLeft(9)
            x[d] = x[d] xor (x[c] + x[b]).rotateLeft(13)
            x[a] = x[a] xor (x[d] + x[c]).rotateLeft(18)
        }
        repeat(10) {
            q(0, 4, 8, 12); q(5, 9, 13, 1); q(10, 14, 2, 6); q(15, 3, 7, 11)
            q(0, 1, 2, 3); q(5, 6, 7, 4); q(10, 11, 8, 9); q(15, 12, 13, 14)
        }
    }

    /** XSalsa20: a key of its own from the first 16 bytes of the nonce, then Salsa20 with the last 8 */
    private fun stream(key: ByteArray, nonce: ByteArray, n: Int): ByteArray {
        val h = block(key, nonce).also(::rounds)
        val sub = ByteArray(32)
        intArrayOf(0, 5, 10, 15, 6, 7, 8, 9).forEachIndexed { i, w -> put(sub, 4 * i, h[w]) }
        val input = ByteArray(16)
        nonce.copyInto(input, 0, 16, 24)
        val out = ByteArray((n + 63) / 64 * 64)
        for (b in 0 until out.size / 64) {
            put(input, 8, b)
            val x0 = block(sub, input)
            val x = x0.copyOf().also(::rounds)
            for (i in 0..15) put(out, 64 * b + 4 * i, x[i] + x0[i])
        }
        return out.copyOf(n)
    }

    private val P = BigInteger.ONE.shiftLeft(130) - BigInteger.valueOf(5)

    /** the key is the first 32 bytes of the stream */
    private fun poly1305(m: ByteArray, key: ByteArray): ByteArray {
        fun num(b: ByteArray) = BigInteger(1, b.reversedArray())
        val rb = key.copyOf(16)
        for (i in intArrayOf(3, 7, 11, 15)) rb[i] = (rb[i].toInt() and 15).toByte()
        for (i in intArrayOf(4, 8, 12)) rb[i] = (rb[i].toInt() and 252).toByte()
        val r = num(rb)
        var a = BigInteger.ZERO
        for (i in m.indices step 16) a = (a + num(m.copyOfRange(i, minOf(i + 16, m.size)) + 1)) * r % P
        val t = (a + num(key.copyOfRange(16, 32))).toByteArray().reversedArray()
        return ByteArray(16) { if (it < t.size) t[it] else 0 }
    }
}
