package tv.nota.remote

import android.app.Activity
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.BroadcastReceiver
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.ServiceInfo
import android.graphics.drawable.Icon
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import android.net.NetworkRequest
import android.net.wifi.WifiManager
import android.media.projection.MediaProjection
import android.media.projection.MediaProjectionManager
import android.os.Build
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.service.quicksettings.TileService
import android.widget.Toast
import java.util.Base64
import java.util.concurrent.atomic.AtomicBoolean

/**
 * Mirrors the phone's screen (and sound on Android 10+) to the TV in the foreground, as a mediaProjection
 * service. Started with a fresh consent token from MainActivity; the token is used once, here.
 */
class MirrorService : Service() {
    private val main = Handler(Looper.getMainLooper())
    private val finishing = AtomicBoolean(false)
    private var generation = 0L // invalidates callbacks from an earlier start
    private var engine: MirrorEngine? = null
    private var projection: MediaProjection? = null
    private var projectionCallback: MediaProjection.Callback? = null
    private var wifiLock: WifiManager.WifiLock? = null
    private var netCallback: ConnectivityManager.NetworkCallback? = null
    private var screenReceiver: BroadcastReceiver? = null

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onCreate() {
        super.onCreate()
        val nm = getSystemService(NotificationManager::class.java)
        nm.createNotificationChannel(
            NotificationChannel(CHANNEL, getString(R.string.mirror_channel), NotificationManager.IMPORTANCE_LOW).apply {
                setShowBadge(false)
                lockscreenVisibility = Notification.VISIBILITY_PUBLIC
            }
        )
    }

    override fun onStartCommand(intent: Intent?, flags: Int, id: Int): Int {
        if (intent?.action == ACTION_STOP) {
            stopSelf()
            return START_NOT_STICKY
        }
        val gen = ++generation
        // Foreground first: Android 14+ requires the mediaProjection type before getMediaProjection().
        val n = notification()
        if (Build.VERSION.SDK_INT >= 29) startForeground(NOTIF_ID, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION)
        else startForeground(NOTIF_ID, n)
        finishing.set(false)
        active = true
        refreshTile(this)
        Toast.makeText(applicationContext, R.string.mirror_limits, Toast.LENGTH_SHORT).show()

        if (engine != null) cleanup()
        @Suppress("DEPRECATION")
        val data = intent?.getParcelableExtra<Intent>(EXTRA_DATA)
        val code = intent?.getIntExtra(EXTRA_CODE, Activity.RESULT_CANCELED) ?: Activity.RESULT_CANCELED
        if (code != Activity.RESULT_OK || data == null) {
            stopSelf(id)
            return START_NOT_STICKY
        }
        val store = Store(this)
        val box = store.current()
        val login = box?.let { store.login(it) }
        val keyStr = login?.key
        if (box == null || keyStr == null) {
            main.post { Toast.makeText(applicationContext, R.string.mirror_scan, Toast.LENGTH_SHORT).show() }
            stopSelf(id)
            return START_NOT_STICKY
        }
        val mp = try {
            getSystemService(MediaProjectionManager::class.java).getMediaProjection(code, data)
        } catch (e: Exception) {
            null
        }
        if (mp == null) {
            Toast.makeText(applicationContext, R.string.mirror_failed, Toast.LENGTH_SHORT).show()
            stopSelf(id)
            return START_NOT_STICKY
        }
        projection = mp
        val cb = object : MediaProjection.Callback() {
            override fun onStop() {
                // user ended it from the status bar, another capture started, or the phone was locked
                main.post { if (gen == generation) stopSelf(id) }
            }
        }
        projectionCallback = cb
        // must be registered before createVirtualDisplay on Android 14+
        mp.registerCallback(cb, main)

        try {
            val wm = applicationContext.getSystemService(WifiManager::class.java)
            @Suppress("DEPRECATION")
            val mode = if (Build.VERSION.SDK_INT >= 29) WifiManager.WIFI_MODE_FULL_LOW_LATENCY else WifiManager.WIFI_MODE_FULL_HIGH_PERF
            wifiLock = wm.createWifiLock(mode, "notatv-mirror").apply {
                setReferenceCounted(false)
                acquire()
            }
        } catch (_: Exception) { }

        try {
            val cm = getSystemService(ConnectivityManager::class.java)
            val req = NetworkRequest.Builder().addTransportType(NetworkCapabilities.TRANSPORT_WIFI).build()
            val ncb = object : ConnectivityManager.NetworkCallback() {
                override fun onLost(network: Network) { engine?.onNetworkLost() }
            }
            netCallback = ncb
            cm.registerNetworkCallback(req, ncb)
        } catch (_: Exception) { }

        try {
            val sr = object : BroadcastReceiver() {
                override fun onReceive(c: Context, i: Intent) {
                    if (i.action == Intent.ACTION_SCREEN_OFF) stopSelf()
                }
            }
            screenReceiver = sr
            val filter = IntentFilter(Intent.ACTION_SCREEN_OFF)
            if (Build.VERSION.SDK_INT >= 33) registerReceiver(sr, filter, Context.RECEIVER_NOT_EXPORTED)
            else registerReceiver(sr, filter)
        } catch (_: Exception) { }

        val key = try { Base64.getUrlDecoder().decode(keyStr) } catch (e: Exception) { null }
        if (key == null) { stopSelf(id); return START_NOT_STICKY }
        val e = MirrorEngine(applicationContext, mp, box.host, key) { reason ->
            main.post {
                if (gen == generation && !finishing.get()) {
                    showEndMessage(reason)
                    stopSelf(id)
                }
            }
        }
        engine = e
        e.start()
        return START_NOT_STICKY
    }

    private fun cleanup() {
        runCatching { netCallback?.let { getSystemService(ConnectivityManager::class.java).unregisterNetworkCallback(it) } }
        netCallback = null
        runCatching { screenReceiver?.let { unregisterReceiver(it) } }
        screenReceiver = null
        runCatching { engine?.stop() }
        engine = null
        runCatching { projectionCallback?.let { projection?.unregisterCallback(it) } }
        projectionCallback = null
        runCatching { projection?.stop() }
        projection = null
        runCatching { wifiLock?.release() }
        wifiLock = null
    }

    override fun onDestroy() {
        finishing.set(true)
        cleanup()
        active = false
        refreshTile(this)
        super.onDestroy()
    }

    private fun showEndMessage(code: String) {
        val res = when (code) {
            "no-contact" -> R.string.no_contact
            "closed" -> R.string.mirror_stopped
            "replaced" -> R.string.mirror_replaced
            "disabled" -> R.string.mirror_disabled
            "bad-key", "replay" -> R.string.mirror_bad_key
            "clock" -> R.string.mirror_clock
            "no-key" -> R.string.mirror_scan
            "busy", "too-big" -> R.string.mirror_busy
            else -> R.string.mirror_failed
        }
        Toast.makeText(applicationContext, res, Toast.LENGTH_SHORT).show()
    }

    private fun notification(): Notification {
        val open = PendingIntent.getActivity(
            this, 0, Intent(this, MainActivity::class.java),
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT
        )
        val stop = PendingIntent.getService(
            this, 1, Intent(this, MirrorService::class.java).setAction(ACTION_STOP),
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT
        )
        return Notification.Builder(this, CHANNEL)
            .setSmallIcon(R.drawable.ic_tile_mirror)
            .setContentTitle(getString(R.string.mirror_channel))
            .setContentText(getString(R.string.mirror_notif))
            .setContentIntent(open)
            .setOngoing(true)
            .setShowWhen(false)
            .addAction(
                Notification.Action.Builder(Icon.createWithResource(this, R.drawable.ic_stop), getString(R.string.mirror_stop), stop).build()
            )
            .build()
    }

    companion object {
        private const val CHANNEL = "mirror"
        private const val NOTIF_ID = 2
        private const val ACTION_STOP = "tv.nota.remote.MIRROR_STOP"
        private const val EXTRA_CODE = "code"
        private const val EXTRA_DATA = "data"
        @Volatile var active = false
            private set

        fun start(c: Context, resultCode: Int, data: Intent): Boolean {
            val i = Intent(c, MirrorService::class.java)
                .putExtra(EXTRA_CODE, resultCode)
                .putExtra(EXTRA_DATA, data)
            // Android 12+ can refuse a foreground start; the caller shows mirror_failed
            return runCatching { c.startForegroundService(i) }.isSuccess
        }

        fun stop(c: Context) { c.stopService(Intent(c, MirrorService::class.java)) }

        internal fun refreshTile(c: Context) {
            runCatching {
                TileService.requestListeningState(c.applicationContext, ComponentName(c.applicationContext, MirrorTile::class.java))
            }
        }
    }
}
