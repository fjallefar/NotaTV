package tv.nota.remote

import java.security.SecureRandom

/**
 * The wire protocol to the box's Android mirroring receiver (src/shell/mirror.c, TCP 7400).
 * All integers are big-endian. The hello and the box's ok are sealed with the key from the TV's QR code; after that
 * each side has its own key and 16-byte nonce prefix, and a frame is [u32 length][tag+ciphertext] with the nonce
 * prefix followed by an 8-byte counter.
 */
object MirrorProtocol {
    const val PORT = 7400
    const val CHUNK = 32 * 1024
    const val MAX_FRAME = 64 * 1024
    private val MAGIC = byteArrayOf('N'.code.toByte(), 'T'.code.toByte(), 'M'.code.toByte(), 1)
    private val random = SecureRandom()

    class BoxError(val code: String) : Exception(code)

    class BoxReply(val key: ByteArray, val prefix: ByteArray)

    fun randomBytes(n: Int) = ByteArray(n).also(random::nextBytes)

    fun put16(b: ByteArray, off: Int, v: Int) {
        b[off] = (v ushr 8).toByte()
        b[off + 1] = v.toByte()
    }

    fun put32(b: ByteArray, off: Int, v: Int) {
        b[off] = (v ushr 24).toByte()
        b[off + 1] = (v ushr 16).toByte()
        b[off + 2] = (v ushr 8).toByte()
        b[off + 3] = v.toByte()
    }

    fun get16(b: ByteArray, off: Int): Int =
        ((b[off].toInt() and 255) shl 8) or (b[off + 1].toInt() and 255)

    fun get32(b: ByteArray, off: Int): Int =
        ((b[off].toInt() and 255) shl 24) or ((b[off + 1].toInt() and 255) shl 16) or
            ((b[off + 2].toInt() and 255) shl 8) or (b[off + 3].toInt() and 255)

    /** header + sealed hello for a new connection; txKey/txPrefix are kept for the send cipher */
    fun hello(
        masterKey: ByteArray,
        nowSec: Long,
        txKey: ByteArray,
        txPrefix: ByteArray,
        width: Int,
        height: Int,
        audio: Boolean,
        name: String,
        nonce: ByteArray = randomBytes(24)
    ): ByteArray {
        val nb = name.toByteArray(Charsets.UTF_8).let { if (it.size <= 63) it else it.copyOf(63) }
        val plain = ByteArray(63 + nb.size)
        plain[0] = 1
        for (i in 0 until 8) plain[1 + i] = (nowSec ushr (56 - 8 * i)).toByte()
        txPrefix.copyInto(plain, 9)
        txKey.copyInto(plain, 25)
        put16(plain, 57, width)
        put16(plain, 59, height)
        plain[61] = if (audio) 1 else 0
        plain[62] = nb.size.toByte()
        nb.copyInto(plain, 63)
        val sealed = SecretBox.seal(plain, masterKey, nonce)
        val out = ByteArray(6 + sealed.size)
        MAGIC.copyInto(out, 0)
        put16(out, 4, sealed.size)
        sealed.copyInto(out, 6)
        return out
    }

    /** reads the box's answer; throws BoxError with the box's code when it refused */
    fun openReply(reply: ByteArray, masterKey: ByteArray): BoxReply {
        if (reply.size < 7 || !reply.copyOfRange(0, 4).contentEquals(MAGIC)) throw BoxError("bad-reply")
        val len = get16(reply, 4)
        if (reply.size != 6 + len || len < 1) throw BoxError("bad-reply")
        if (reply[6].toInt() == 1) throw BoxError(String(reply, 7, len - 1, Charsets.US_ASCII).trim())
        if (reply[6].toInt() != 0) throw BoxError("bad-reply")
        val opened = SecretBox.open(reply.copyOfRange(7, 6 + len), masterKey) ?: throw BoxError("bad-key")
        if (opened.size != 49 || opened[0].toInt() != 1) throw BoxError("bad-reply")
        return BoxReply(opened.copyOfRange(17, 49), opened.copyOfRange(1, 17))
    }

    /** one direction: nonce = prefix (16) || counter (8, big-endian) */
    class FrameCipher(key: ByteArray, prefix: ByteArray) {
        private val key = key.copyOf()
        private val prefix = prefix.copyOf()
        private var counter = 0L

        @Synchronized
        private fun nonce(): ByteArray {
            val n = ByteArray(24)
            prefix.copyInto(n, 0)
            val c = counter++
            for (i in 0 until 8) n[16 + i] = (c ushr (56 - 8 * i)).toByte()
            return n
        }

        fun nonceForTest(c: Long): ByteArray {
            val n = ByteArray(24)
            prefix.copyInto(n, 0)
            for (i in 0 until 8) n[16 + i] = (c ushr (56 - 8 * i)).toByte()
            return n
        }

        /** [u32 length][tag + ciphertext] */
        @Synchronized
        fun sealFrame(data: ByteArray): ByteArray {
            val box = SecretBox.sealDetached(data, key, nonce())
            val out = ByteArray(4 + box.size)
            put32(out, 0, box.size)
            box.copyInto(out, 4)
            return out
        }

        /** payload is the bytes after the length; null = wrong key or damaged */
        @Synchronized
        fun openFrame(payload: ByteArray): ByteArray? {
            if (payload.size < 16) return null
            val p = SecretBox.openDetached(payload, key, nonce()) ?: return null
            return p
        }
    }
}
