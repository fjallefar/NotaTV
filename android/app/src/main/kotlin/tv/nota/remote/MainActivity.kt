package tv.nota.remote

import android.Manifest
import android.annotation.SuppressLint
import android.app.StatusBarManager
import android.content.ActivityNotFoundException
import android.content.ComponentName
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Color
import android.graphics.drawable.Icon
import android.media.projection.MediaProjectionManager
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.SystemClock
import android.os.VibrationEffect
import android.os.Vibrator
import android.util.Base64
import android.view.KeyEvent
import android.view.ViewGroup
import android.view.WindowManager
import android.webkit.JavascriptInterface
import android.webkit.RenderProcessGoneDetail
import android.webkit.ValueCallback
import android.webkit.WebChromeClient
import android.webkit.WebResourceRequest
import android.webkit.WebResourceResponse
import android.webkit.WebView
import android.webkit.WebViewClient
import android.widget.FrameLayout
import android.widget.Toast
import androidx.activity.ComponentActivity
import androidx.activity.OnBackPressedCallback
import androidx.activity.SystemBarStyle
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.core.view.ViewCompat
import androidx.core.view.WindowInsetsCompat
import com.journeyapps.barcodescanner.ScanContract
import com.journeyapps.barcodescanner.ScanOptions
import org.json.JSONArray
import org.json.JSONObject
import java.io.ByteArrayInputStream
import java.util.Locale

/**
 * The box's phone page in an app. The page, its script and the translations come from the app (assets/www, the same
 * files as on the box) but are shown as http://<box>/, so its requests to /cgi-bin go straight to the box. Nothing
 * from the network is ever run as a page: only the answers of /cgi-bin come from there.
 */
class MainActivity : ComponentActivity() {
    private lateinit var store: Store
    private lateinit var finder: Finder
    private lateinit var web: WebView
    private lateinit var root: FrameLayout

    @Volatile private var box: Box? = null //  the TV in use; null = none yet, or one is being added
    private var typed: String? = null // a code typed for a TV that is not known yet: saved when one accepts it
    @Volatile private var login: Login? = null // for the page that is shown (also read by Bridge.pin)
    @Volatile private var shown = NO_BOX       // the address the page is shown for
    private var checking = false      // the page is asking it, no answer yet
    private var online = false        // the page has contact with it
    private var playing = false       // something plays: the volume keys are the TV's
    private var searching = false     // no contact: the boxes found on the network are tried
    private val tried = HashSet<String>()
    private val waiting = LinkedHashSet<String>()
    private var lastVolume = 0L

    private var pickFile: ValueCallback<Array<Uri>>? = null
    private var toSave: ByteArray? = null

    private val scanner = registerForActivityResult(ScanContract()) { r -> r.contents?.let(::scanned) }
    private val filePicker = registerForActivityResult(ActivityResultContracts.GetContent()) { uri ->
        pickFile?.onReceiveValue(if (uri != null) arrayOf(uri) else null)
        pickFile = null
    }
    private val fileSaver =
        registerForActivityResult(ActivityResultContracts.CreateDocument("application/gzip")) { uri ->
            val data = toSave
            toSave = null
            if (uri != null && data != null) {
                val ok = runCatching { contentResolver.openOutputStream(uri)!!.use { it.write(data) } }.isSuccess
                toast(if (ok) R.string.saved else R.string.not_saved)
            }
        }
    private val mirrorConsent = registerForActivityResult(ActivityResultContracts.StartActivityForResult()) { r ->
        if (r.resultCode == RESULT_OK && r.data != null && !MirrorService.start(this, r.resultCode, r.data!!)) toast(R.string.mirror_failed)
    }
    private val mirrorPerms = registerForActivityResult(ActivityResultContracts.RequestMultiplePermissions()) {
        launchMirrorConsent()
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        enableEdgeToEdge(SystemBarStyle.dark(Color.TRANSPARENT), SystemBarStyle.dark(Color.TRANSPARENT))
        super.onCreate(savedInstanceState)
        store = Store(this)
        finder = Finder(this, ::boxFound)
        root = FrameLayout(this)
        root.setBackgroundColor(getColor(R.color.bg))
        setContentView(root)
        ViewCompat.setOnApplyWindowInsetsListener(root) { v, insets ->
            val i = insets.getInsets(
                WindowInsetsCompat.Type.systemBars() or WindowInsetsCompat.Type.displayCutout() or WindowInsetsCompat.Type.ime()
            )
            v.setPadding(i.left, i.top, i.right, i.bottom)
            WindowInsetsCompat.CONSUMED
        }
        onBackPressedDispatcher.addCallback(this, object : OnBackPressedCallback(true) {
            override fun handleOnBackPressed() {
                // the page closes what is open (a sheet, a tab); nothing open = leave the app
                web.evaluateJavascript("window.appBack?appBack():false") { 
                    if (it == "true") return@evaluateJavascript
                    if (box == null && store.current() != null) cancelAdding() else moveTaskToBack(true)
                }
            }
        })
        makeWeb()
        box = store.current()
        show(box?.host ?: NO_BOX)
        if (savedInstanceState == null && intent?.action == ACTION_MIRROR) root.post { startMirror() }
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        setIntent(intent)
        if (intent.action == ACTION_MIRROR) startMirror()
    }

    override fun onStart() {
        super.onStart()
        web.onResume()
        tried.clear()
        if (searching) finder.start()
    }

    override fun onStop() {
        finder.stop()
        web.onPause()
        super.onStop()
    }

    override fun onDestroy() {
        web.destroy()
        super.onDestroy()
    }

    @SuppressLint("SetJavaScriptEnabled")
    private fun makeWeb() {
        web = WebView(this)
        web.setBackgroundColor(getColor(R.color.bg))
        web.settings.apply {
            javaScriptEnabled = true
            domStorageEnabled = true
            allowFileAccess = false
            allowContentAccess = true // a chosen file (cookies.txt, subscriptions.csv)
            textZoom = 100
        }
        web.addJavascriptInterface(Bridge(), "NotaApp")
        web.webViewClient = Client()
        web.webChromeClient = object : WebChromeClient() {
            override fun onShowFileChooser(v: WebView, cb: ValueCallback<Array<Uri>>, p: FileChooserParams): Boolean {
                pickFile?.onReceiveValue(null)
                pickFile = cb
                return try {
                    filePicker.launch("*/*") // Android knows no type for many .csv/.txt files; the box checks the content
                    true
                } catch (_: ActivityNotFoundException) {
                    pickFile = null
                    false
                }
            }
        }
        root.addView(web, FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT))
    }

    /** part: what a QR code asked for besides the key, e.g. "youtube" */
    private fun show(host: String, part: String = "") {
        shown = host
        checking = host != NO_BOX
        online = false
        playing = false
        login = typed?.let { Login(pin = it) } ?: box?.let(store::login)
        val key = login?.key
        // ?n= makes it a new page load: a change after # alone would not start the page again
        web.loadUrl("http://$host/?n=${SystemClock.elapsedRealtime()}" + if (key != null) "#k=$key$part" else "")
    }

    private fun scan() {
        scanner.launch(
            ScanOptions().setDesiredBarcodeFormats(ScanOptions.QR_CODE).setPrompt(getString(R.string.scan_prompt))
                .setBeepEnabled(false).setOrientationLocked(false)
        )
    }

    private fun scanned(text: String) {
        val m = QR.matchEntire(text.trim()) ?: return toast(R.string.not_nota)
        val host = m.groupValues[1].lowercase()
        val key = Login(key = m.groupValues[2])
        stopSearch()
        typed = null
        // a TV the phone knows (a new QR code, or the same one at a new address), otherwise a new one
        val known = store.boxes().let { l -> l.find { it.host == host } ?: l.find { store.login(it) == key } }
        if (known != null) {
            store.setLogin(known.id, key)
            store.setHost(known.id, host)
            store.use(known.id)
        } else store.add(host, key)
        box = store.current()
        show(host, m.groupValues[3])
    }

    /** the phone page code says nothing about where the box is: the one shown is asked, otherwise those on the network */
    private fun codeTyped(pin: String) {
        stopSearch()
        val b = box
        if (b != null) {
            store.setLogin(b.id, Login(pin = pin))
            box = store.current()
            return show(b.host)
        }
        typed = pin
        if (shown != NO_BOX) return show(shown)
        tried.addAll(store.boxes().map { it.host }) // a new TV is wanted, not one of those
        searching = true
        finder.start()
    }

    // ---------- more than one TV ----------

    private fun open(b: Box?) {
        stopSearch()
        typed = null
        box = b
        show(b?.host ?: NO_BOX)
    }

    private fun cancelAdding() = open(store.current())

    private fun boxesJson(): String {
        val a = JSONArray()
        val now = box?.id
        for (b in store.boxes()) a.put(JSONObject().put("id", b.id).put("name", b.name).put("host", b.host).put("on", b.id == now))
        return a.toString()
    }

    // ---------- the box has a new address ----------

    private fun stopSearch() {
        searching = false
        finder.stop()
        tried.clear()
        waiting.clear()
    }

    private fun boxFound(host: String) {
        if (!searching || host == shown || host in tried) return
        waiting.add(host)
        if (!online && !checking) tryNext()
    }

    /** the key or code decides: a box that does not accept it is passed over */
    private fun tryNext() {
        val host = waiting.firstOrNull() ?: return
        waiting.remove(host)
        tried.add(shown)
        show(host)
    }

    private fun contact(on: Boolean) {
        checking = false
        if (on) {
            online = true
            val b = box
            val pin = typed
            if (b != null && b.host != shown) store.setHost(b.id, shown)
            else if (b == null && pin != null) store.add(shown, Login(pin = pin))
            typed = null
            box = store.current()
            stopSearch()
            return
        }
        online = false
        playing = false
        val home = box?.host
        if (home == null && typed == null) return
        if (!searching) {
            searching = true
            finder.start()
        } else if (waiting.isNotEmpty()) {
            tryNext()
        } else if (home != null && shown != home) {
            // not ours: back to the known address. The search goes on, but this one is not tried again until
            // the app is opened anew
            tried.add(shown)
            show(home)
        }
        // (a code typed for the first time: the page stays and says what was wrong)
    }

    // ---------- volume keys ----------

    override fun dispatchKeyEvent(event: KeyEvent): Boolean {
        val e = event
        val k = when (e.keyCode) {
            KeyEvent.KEYCODE_VOLUME_UP -> "volup"
            KeyEvent.KEYCODE_VOLUME_DOWN -> "voldown"
            else -> return super.dispatchKeyEvent(e)
        }
        if (!online || !playing) return super.dispatchKeyEvent(e)
        if (e.action == KeyEvent.ACTION_DOWN && (e.repeatCount == 0 || e.eventTime - lastVolume >= 140)) {
            lastVolume = e.eventTime
            web.evaluateJavascript("key('$k')", null)
        }
        return true
    }

    // ---------- what the page's settings do here ----------

    /** started here, while the app is open; it stops by itself when nothing plays */
    private fun lockControl() {
        if (!store.pageFlag("lock")) ControlService.stop(this)
        else if (online && playing) ControlService.start(this)
    }

    private fun buzz(strong: Boolean, ok: Boolean) {
        val v = getSystemService(Vibrator::class.java) ?: return
        v.vibrate(
            if (Build.VERSION.SDK_INT >= 29) VibrationEffect.createPredefined(
                if (strong) (if (ok) VibrationEffect.EFFECT_HEAVY_CLICK else VibrationEffect.EFFECT_CLICK)
                else (if (ok) VibrationEffect.EFFECT_CLICK else VibrationEffect.EFFECT_TICK)
            ) else VibrationEffect.createOneShot(if (strong) (if (ok) 35L else 20L) else (if (ok) 14L else 8L), VibrationEffect.DEFAULT_AMPLITUDE)
        )
    }

    /** Android 13+ can ask right away; before that the button is dragged in by hand (the page says how) */
    private fun addTile(which: String) {
        if (Build.VERSION.SDK_INT < 33) return
        val cls = when (which) {
            "play" -> PlayTile::class.java
            "mirror" -> MirrorTile::class.java
            else -> PowerTile::class.java
        }
        val label = when (which) {
            "play" -> R.string.play_pause
            "mirror" -> R.string.tile_mirror
            else -> R.string.tile_power
        }
        val icon = when (which) {
            "play" -> R.drawable.ic_tile_play
            "mirror" -> R.drawable.ic_tile_mirror
            else -> R.drawable.ic_tile_power
        }
        getSystemService(StatusBarManager::class.java).requestAddTileService(
            ComponentName(this, cls), getString(label), Icon.createWithResource(this, icon), mainExecutor
        ) {}
    }

    private fun toast(id: Int) = Toast.makeText(this, id, Toast.LENGTH_SHORT).show()

    // ---------- mirror the screen (button on the phone page, quick settings tile) ----------

    private fun startMirror() {
        val b = store.current() ?: return toast(R.string.not_set_up)
        if (store.login(b)?.key == null) return toast(R.string.mirror_scan)
        val perms = ArrayList<String>()
        if (Build.VERSION.SDK_INT >= 29 && checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED)
            perms.add(Manifest.permission.RECORD_AUDIO)
        if (Build.VERSION.SDK_INT >= 33 && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED)
            perms.add(Manifest.permission.POST_NOTIFICATIONS)
        if (perms.isEmpty()) launchMirrorConsent() else mirrorPerms.launch(perms.toTypedArray())
    }

    private fun launchMirrorConsent() {
        try {
            val mpm = getSystemService(MediaProjectionManager::class.java)
            mirrorConsent.launch(mpm.createScreenCaptureIntent())
        } catch (_: Exception) {
            toast(R.string.mirror_failed)
        }
    }

    /** What the page can ask the app for (window.NotaApp). Called on a thread of the WebView. */
    private inner class Bridge {
        @JavascriptInterface fun scan() = runOnUiThread { this@MainActivity.scan() }

        @JavascriptInterface fun code(pin: String) = runOnUiThread { codeTyped(pin) }

        /** the saved code, for a page without a key */
        @JavascriptInterface fun pin(): String = if (shown == NO_BOX) "" else login?.pin.orEmpty()

        /** host: the page's own address, so a late answer from an earlier page counts for nothing */
        @JavascriptInterface fun contact(host: String, on: Boolean) =
            runOnUiThread { if (host == shown) this@MainActivity.contact(on) }

        @JavascriptInterface fun playing(on: Boolean) = runOnUiThread {
            playing = on
            if (on) lockControl()
        }

        @JavascriptInterface fun mirror() = runOnUiThread { this@MainActivity.startMirror() }

        @JavascriptInterface fun forget() = runOnUiThread {
            box?.let { store.remove(it.id) }
            open(store.current())
        }

        // more than one TV
        @JavascriptInterface fun boxes(): String = boxesJson()
        @JavascriptInterface fun use(id: String) = runOnUiThread { store.use(id); open(store.current()) }
        @JavascriptInterface fun add() = runOnUiThread { open(null) }
        @JavascriptInterface fun adding(): Boolean = box == null && store.boxes().isNotEmpty()
        @JavascriptInterface fun cancel() = runOnUiThread { cancelAdding() }
        @JavascriptInterface fun name(name: String) = runOnUiThread {
            val b = box
            if (b != null && b.name != name) { store.setName(b.id, name); box = store.current() }
        }

        // this phone
        @JavascriptInterface fun prefs(): String = store.pagePrefs
        @JavascriptInterface fun setPrefs(json: String) {
            store.pagePrefs = json
            runOnUiThread { lockControl() }
        }
        @JavascriptInterface fun awake(on: Boolean) = runOnUiThread {
            if (on) window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
            else window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        }
        @JavascriptInterface fun haptic(strong: Boolean, ok: Boolean) = buzz(strong, ok)
        @JavascriptInterface fun canTile(): Boolean = Build.VERSION.SDK_INT >= 33
        @JavascriptInterface fun tile(which: String) = runOnUiThread { addTile(which) }

        @JavascriptInterface fun save(name: String, base64: String) {
            val data = Base64.decode(base64, Base64.DEFAULT)
            runOnUiThread {
                toSave = data
                try {
                    fileSaver.launch(name)
                } catch (_: ActivityNotFoundException) {
                    toSave = null
                    toast(R.string.not_saved)
                }
            }
        }
    }

    private inner class Client : WebViewClient() {
        override fun shouldInterceptRequest(v: WebView, r: WebResourceRequest): WebResourceResponse? = intercept(r)

        override fun shouldOverrideUrlLoading(v: WebView, r: WebResourceRequest) = true // the page links nowhere

        override fun onRenderProcessGone(v: WebView, d: RenderProcessGoneDetail): Boolean {
            root.removeView(v)
            v.destroy()
            makeWeb()
            show(shown)
            return true
        }
    }

    private fun intercept(r: WebResourceRequest): WebResourceResponse? {
        val path = r.url.path.orEmpty()
        if (r.url.scheme == "blob" || r.url.scheme == "data") return null
        if (r.url.host == NO_BOX) {
            if (path == "/cgi-bin/lang") return answer(200, "text/plain", Locale.getDefault().language.toByteArray())
        } else if (path.startsWith("/cgi-bin/") && !r.isForMainFrame) {
            return null // to the box
        }
        val file = when {
            path == "/" -> "index.html"
            ART.matches(path) -> path.drop(1)
            path == "/nacl-fast.min.js" || LANG.matches(path) -> path.drop(1)
            else -> return answer(404, "text/plain", ByteArray(0))
        }
        val type = when (file.substringAfterLast('.')) {
            "html" -> "text/html"
            "js" -> "text/javascript"
            "jpg" -> "image/jpeg"
            else -> "text/plain"
        }
        val data = runCatching { assets.open("www/$file").use { it.readBytes() } }.getOrNull()
            ?: return answer(404, "text/plain", ByteArray(0))
        return answer(200, type, data)
    }

    private fun answer(status: Int, type: String, data: ByteArray) = WebResourceResponse(
        type, "utf-8", status, if (status == 200) "OK" else "Not Found",
        mapOf("Cache-Control" to "no-store", "Content-Security-Policy" to CSP), ByteArrayInputStream(data)
    )

    companion object {
        const val ACTION_MIRROR = "tv.nota.remote.MIRROR"
        private const val NO_BOX = "notatv.invalid" // no box yet: the page's connect screen
        private const val CSP = "default-src 'none'; script-src 'self' 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'self'; img-src 'self' data:"
        private val QR = Regex("""http://([0-9A-Za-z.\-]+|\[[0-9A-Fa-f:]+])/#k=([A-Za-z0-9_-]{43})((?:&[a-z]+)?)""")
        private val ART = Regex("/art/thumb-[a-z0-9_-]+\\.jpg")
        private val LANG = Regex("/lang/[a-z]{2}\\.po")
    }
}
