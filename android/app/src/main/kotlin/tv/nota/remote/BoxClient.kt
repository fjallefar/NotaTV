package tv.nota.remote

import org.json.JSONObject
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.net.URLEncoder
import java.util.Base64

/**
 * Talks to the box without the page: for the quick buttons, the lock screen and Share. The same requests as the page
 * makes (call/wrap/unseal in index.html). Blocks: never on the main thread. Throws IOException when there is no answer.
 */
class BoxClient(private val host: String, private val login: Login) {
    private val key = login.key?.let { Base64.getUrlDecoder().decode(it) }

    /** what the TV shows (phone_state.c). since: the "k" of the last answer - then it waits (20 s) until something changes */
    fun state(since: String = ""): JSONObject =
        JSONObject(String(unseal(post("state", "since=" + enc(since), 30_000))))

    fun key(name: String) = set("_key", name)
    fun cmd(c: String) = set("_cmd", c)
    fun power(p: String) = set("_power", p)
    fun poster(): ByteArray = unseal(post("art", "_art=1", 8_000))

    private fun set(field: String, value: String) { post("set", field + "=" + enc(value), 8_000) }

    private fun enc(s: String) = URLEncoder.encode(s, "UTF-8")

    private fun unseal(b: ByteArray): ByteArray {
        val k = key ?: return b
        return SecretBox.open(Base64.getUrlDecoder().decode(String(b).trim()), k) ?: throw IOException("seal")
    }

    private fun wrap(body: String): String {
        val k = key ?: return "_pin=" + enc(login.pin.orEmpty()) + "&" + body
        val box = SecretBox.seal((body + "&_ts=" + System.currentTimeMillis() / 1000).toByteArray(), k)
        return "_box=" + Base64.getUrlEncoder().withoutPadding().encodeToString(box)
    }

    private fun post(ep: String, body: String, readMs: Int): ByteArray {
        val data = wrap(body).toByteArray()
        val c = URL("http://$host/cgi-bin/$ep").openConnection() as HttpURLConnection
        try {
            c.requestMethod = "POST"
            c.connectTimeout = 5_000
            c.readTimeout = readMs
            c.instanceFollowRedirects = false
            c.doOutput = true
            c.useCaches = false
            c.setRequestProperty("Content-Type", "application/x-www-form-urlencoded")
            c.setRequestProperty("Connection", "close")
            c.setFixedLengthStreamingMode(data.size)
            c.outputStream.use { it.write(data) }
            if (c.responseCode == 401 || c.responseCode == 403) throw Refused()
            if (c.responseCode != 200) throw IOException("HTTP ${c.responseCode}")
            return c.inputStream.use { it.readBytes() }
        } finally {
            c.disconnect()
        }
    }

    /** the box is there but no longer takes the login (a new QR code, another code): trying again does not help */
    class Refused : IOException("refused")

    companion object {
        /** the box in use; null = none yet */
        fun current(store: Store): BoxClient? = store.current()?.let { b -> store.login(b)?.let { BoxClient(b.host, it) } }
    }
}

/** state's "tv" -> "play"; null = nothing plays */
val JSONObject.play: JSONObject? get() = optJSONObject("tv")?.optJSONObject("play")
