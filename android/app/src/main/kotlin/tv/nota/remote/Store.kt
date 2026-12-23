package tv.nota.remote

import android.content.Context
import android.content.SharedPreferences
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import android.util.Base64
import org.json.JSONArray
import org.json.JSONObject
import java.security.KeyStore
import java.util.UUID
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

/** How the phone gets in: the QR code's key, or the phone page code. */
data class Login(val key: String? = null, val pin: String? = null)

/** A TV the phone knows. secret is the login, encrypted: it is only opened when it is needed. */
data class Box(val id: String, val name: String, val host: String, val isKey: Boolean, val secret: String)

/**
 * The boxes and what the page wants remembered. The logins are encrypted with a key that never leaves the phone's
 * Keystore. Read from the page's threads, the quick buttons and the lock screen service too.
 */
class Store(ctx: Context) {
    private val prefs: SharedPreferences = ctx.applicationContext.getSharedPreferences("box", Context.MODE_PRIVATE)

    init { migrate() }

    /** the page's settings (PREFS in index.html), as it wrote them */
    var pagePrefs: String
        get() = prefs.getString("page", null).orEmpty()
        set(v) = prefs.edit().putString("page", v).apply()

    fun pageFlag(name: String) = runCatching { JSONObject(pagePrefs).optBoolean(name) }.getOrDefault(false)

    fun boxes(): List<Box> = runCatching {
        val a = JSONArray(prefs.getString("boxes", "[]"))
        List(a.length()) { i ->
            a.getJSONObject(i).run {
                Box(getString("id"), optString("name"), getString("host"), getBoolean("isKey"), getString("secret"))
            }
        }
    }.getOrDefault(emptyList())

    fun current(): Box? = boxes().let { l -> l.find { it.id == prefs.getString("current", null) } ?: l.firstOrNull() }

    fun use(id: String) = prefs.edit().putString("current", id).apply()

    fun add(host: String, login: Login): Box {
        val b = withLogin(Box(UUID.randomUUID().toString(), "", host, false, ""), login)
        synchronized(LOCK) { write(boxes() + b) }
        use(b.id)
        return b
    }

    fun setLogin(id: String, login: Login) = change(id) { withLogin(it, login) }
    fun setHost(id: String, host: String) = change(id) { it.copy(host = host) }
    fun setName(id: String, name: String) = change(id) { it.copy(name = name) }
    fun remove(id: String) = synchronized(LOCK) { write(boxes().filter { it.id != id }) }

    fun login(b: Box): Login? = runCatching { open(b.secret) }.getOrNull()?.let { if (b.isKey) Login(key = it) else Login(pin = it) }

    private fun withLogin(b: Box, l: Login) = b.copy(isKey = l.key != null, secret = seal(l.key ?: l.pin.orEmpty()))

    private fun change(id: String, f: (Box) -> Box) =
        synchronized(LOCK) { write(boxes().map { if (it.id == id) f(it) else it }) }

    private fun write(l: List<Box>) {
        val a = JSONArray()
        for (b in l) a.put(
            JSONObject().put("id", b.id).put("name", b.name).put("host", b.host).put("isKey", b.isKey).put("secret", b.secret)
        )
        prefs.edit().putString("boxes", a.toString()).apply()
    }

    /** the first builds knew one box: host + key or pin, encrypted the same way */
    private fun migrate() = synchronized(LOCK) {
        val host = prefs.getString("host", null) ?: return@synchronized
        val key = prefs.getString("key", null)
        val secret = key ?: prefs.getString("pin", null)
        if (secret != null && boxes().isEmpty()) write(listOf(Box(UUID.randomUUID().toString(), "", host, key != null, secret)))
        prefs.edit().remove("host").remove("key").remove("pin").apply()
    }

    private fun master(): SecretKey = synchronized(LOCK) {
        val ks = KeyStore.getInstance("AndroidKeyStore").apply { load(null) }
        (ks.getKey(ALIAS, null) as? SecretKey)?.let { return it }
        return KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, "AndroidKeyStore").run {
            init(
                KeyGenParameterSpec.Builder(ALIAS, KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT)
                    .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                    .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
                    .setKeySize(256).build()
            )
            generateKey()
        }
    }

    private fun seal(s: String): String {
        val c = Cipher.getInstance(ALG).apply { init(Cipher.ENCRYPT_MODE, master()) }
        return Base64.encodeToString(c.iv + c.doFinal(s.toByteArray()), Base64.NO_WRAP)
    }

    private fun open(s: String): String {
        val b = Base64.decode(s, Base64.NO_WRAP)
        val c = Cipher.getInstance(ALG).apply { init(Cipher.DECRYPT_MODE, master(), GCMParameterSpec(128, b, 0, 12)) }
        return String(c.doFinal(b, 12, b.size - 12))
    }

    private companion object {
        val LOCK = Any()
        const val ALIAS = "box-key"
        const val ALG = "AES/GCM/NoPadding"
    }
}
