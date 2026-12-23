package tv.nota.remote

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class SecretBoxTest {
    private val key = ByteArray(32) { (it * 7 + 3).toByte() }
    private val nonce = ByteArray(24) { (255 - it * 5).toByte() }

    /** the boxes were made with the page's own tweetnacl (nacl-fast.min.js), by message length */
    @Test fun sameAsThePage() {
        val made = mapOf(
            0 to "f9db89b92b2fdf0b7dce714f7fa81522",
            1 to "99d61bb02fcb447963f654093438920b88",
            16 to "e67142d6356e963df14ab655ba13905b998b0945a666800fa8bec2ca4dd23f8b",
            33 to "dd24979b8171721aa42cfd26ae1dbb0aa8bc1836d779b13cb94933d97cfd2ef80c8dc03498d7cce9bee69622d829d8a8a5",
            200 to "3d58a426b69579bab070b092f7cb61ec4143f19d6eded847e0e68a02951af753a5d2a95fc170653247094f99714ea1c30ca8ce074931d08c1f73e992ab78842ef0660e2a0e8e40af563b93a9db9f908ca85322cd91817b798c1f73755e44f601daca8f71805456cbffa6566b1eb16e669061ab99d0d47a4ba83b4a3cbb13bd68bab7a5835cb531ba0e62f436e18e0d9a247c80a37a91453da6d07068432fd61ded3bf4d94a3f38a3725d420c7e7afd7807cdc51537f60f387d1d4dd9bb5e6c5ac9f5c4386a8f694a51ea884385e6c5b130fdd3647cc2a290",
        )
        for ((n, hex) in made) {
            val msg = ByteArray(n) { (it * 11 + n).toByte() }
            val box = SecretBox.seal(msg, key, nonce)
            assertEquals(hex, nonceless(box))
            assertArrayEquals(msg, SecretBox.open(box, key))
            box[box.size - 1] = (box.last().toInt() xor 1).toByte()
            assertNull(SecretBox.open(box, key))
        }
    }

    private fun nonceless(b: ByteArray) = b.drop(24).joinToString("") { "%02x".format(it) }

    @Test fun youTubeLinks() {
        fun f(s: String) = YouTubeLink.find(s)
        assertEquals("dQw4w9WgXcQ", f("https://youtu.be/dQw4w9WgXcQ?si=abc"))
        assertEquals("dQw4w9WgXcQ:83", f("See https://www.youtube.com/watch?app=x&v=dQw4w9WgXcQ&t=1m23s now"))
        assertEquals("dQw4w9WgXcQ:90", f("https://youtu.be/dQw4w9WgXcQ?t=90"))
        assertEquals("a-b_c4w9WgX", f("https://m.youtube.com/shorts/a-b_c4w9WgX"))
        assertNull(f("https://example.com/watch?v=dQw4w9WgXcQ"))
    }
}
