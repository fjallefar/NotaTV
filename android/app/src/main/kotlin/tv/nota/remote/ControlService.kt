package tv.nota.remote

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.ServiceInfo
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.drawable.Icon
import android.media.MediaMetadata
import android.media.VolumeProvider
import android.media.session.MediaSession
import android.media.session.PlaybackState
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.PowerManager
import android.os.SystemClock
import org.json.JSONObject
import java.util.concurrent.Executors
import kotlin.concurrent.thread

/**
 * What plays on the TV, on the phone's lock screen and in its media controls (More -> Control from the lock screen).
 * Started by the page when something plays and the app is open; stops by itself shortly after nothing plays any more.
 * It has the same long poll as the page, and only asks while the phone's screen is on.
 */
class ControlService : Service() {
    private val main = Handler(Looper.getMainLooper())
    private val io = Executors.newSingleThreadExecutor()
    private lateinit var store: Store
    private lateinit var session: MediaSession
    private val screen = Object()
    private var poller: Thread? = null
    @Volatile private var stopped = false

    private var play: JSONObject? = null
    private var art: Bitmap? = null
    private var artOf = "" // host + number of the poster in art

    private val screenOn = object : BroadcastReceiver() {
        override fun onReceive(c: Context, i: Intent) = synchronized(screen) { screen.notifyAll() }
    }

    override fun onBind(i: Intent?): IBinder? = null

    override fun onCreate() {
        super.onCreate()
        store = Store(this)
        getSystemService(NotificationManager::class.java).createNotificationChannel(
            NotificationChannel(CHANNEL, getString(R.string.channel), NotificationManager.IMPORTANCE_LOW).apply {
                setShowBadge(false)
                lockscreenVisibility = Notification.VISIBILITY_PUBLIC
            }
        )
        registerReceiver(screenOn, IntentFilter(Intent.ACTION_SCREEN_ON))
        session = MediaSession(this, "NotaTV")
        session.setCallback(object : MediaSession.Callback() {
            override fun onPlay() { if (play?.optBoolean("paused") != false) key("playpause") }
            override fun onPause() { if (play?.optBoolean("paused") == false) key("playpause") }
            override fun onSeekTo(pos: Long) = send { it.cmd("seek:" + pos / 1000) }
            override fun onSkipToNext() = key("down")    // live TV: the next channel
            override fun onSkipToPrevious() = key("up")
            override fun onCustomAction(action: String, extras: Bundle?) = key(action)
        }, main)
        // the volume keys are the TV's while this is in front (the TV says no level, so only up and down)
        session.setPlaybackToRemote(object : VolumeProvider(VOLUME_CONTROL_RELATIVE, 100, 50) {
            override fun onAdjustVolume(direction: Int) {
                if (direction > 0) key("volup") else if (direction < 0) key("voldown")
            }
        })
        session.isActive = true
    }

    override fun onStartCommand(i: Intent?, flags: Int, id: Int): Int {
        if (i?.action == ACTION_KEY) key("playpause")
        if (Build.VERSION.SDK_INT >= 29) startForeground(1, notification(), ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE)
        else startForeground(1, notification())
        if (poller == null) poller = thread(name = "tv-state") { poll() }
        return START_NOT_STICKY
    }

    override fun onDestroy() {
        stopped = true
        synchronized(screen) { screen.notifyAll() }
        unregisterReceiver(screenOn)
        session.release()
        io.shutdown()
        super.onDestroy()
    }

    private fun key(k: String) = send { it.key(k) }

    private fun send(f: (BoxClient) -> Unit) {
        if (!stopped) io.execute { runCatching { BoxClient.current(store)?.let(f) } }
    }

    /** the worker: asks until nothing has played for a while, or the box has been away for some minutes */
    private fun poll() {
        val power = getSystemService(PowerManager::class.java)
        var since = ""
        var host = ""
        var seen = SystemClock.elapsedRealtime()   // last contact
        var played = seen                          // last time something played
        while (!stopped) {
            if (!power.isInteractive) {
                synchronized(screen) { if (!stopped && !power.isInteractive) screen.wait(60_000) }
                if (!power.isInteractive) continue
                seen = SystemClock.elapsedRealtime()
                played = seen
                since = "" // ask for how it is now, not for the next change
            }
            val b = store.current() ?: break
            if (b.host != host) { host = b.host; since = "" }
            try {
                val box = BoxClient(b.host, store.login(b) ?: break)
                val s = box.state(since)
                since = s.optString("k")
                seen = SystemClock.elapsedRealtime()
                val p = s.play
                if (p != null && !s.optBoolean("sleep")) played = seen
                else if (seen - played > IDLE_MS) break
                else since = "" // so the wait for the end is not a 20 s one
                val n = p?.optInt("art") ?: 0
                val want = if (n > 0) "$host/$n" else ""
                val pic = if (want.isEmpty()) null else if (want == artOf) art
                    else runCatching { box.poster().let { BitmapFactory.decodeByteArray(it, 0, it.size) } }.getOrNull()
                main.post { if (!stopped) { art = pic; artOf = if (pic != null) want else ""; show(p) } }
                if (p == null) Thread.sleep(1_500)
            } catch (_: BoxClient.Refused) {
                break
            } catch (_: Exception) {
                since = ""
                if (SystemClock.elapsedRealtime() - seen > AWAY_MS) break
                Thread.sleep(4_000)
            }
        }
        main.post { if (!stopped) stopSelf() }
    }

    private fun show(p: JSONObject?) {
        if (p == null) { // between two episodes, or the end: the old one stays, paused, until it is known which
            session.setPlaybackState(PlaybackState.Builder().setState(PlaybackState.STATE_PAUSED, 0, 0f).build())
            return
        }
        play = p
        val live = p.optBoolean("live")
        val paused = p.optBoolean("paused")
        session.setMetadata(MediaMetadata.Builder().apply {
            putString(MediaMetadata.METADATA_KEY_TITLE, p.optString("t"))
            putString(MediaMetadata.METADATA_KEY_ARTIST, p.optString("s"))
            putLong(MediaMetadata.METADATA_KEY_DURATION, if (live) -1 else p.optLong("dur") * 1000)
            art?.let { putBitmap(MediaMetadata.METADATA_KEY_ALBUM_ART, it) }
        }.build())
        session.setPlaybackState(PlaybackState.Builder().apply {
            var a = PlaybackState.ACTION_PLAY or PlaybackState.ACTION_PAUSE or PlaybackState.ACTION_PLAY_PAUSE
            if (p.optBoolean("seek")) a = a or PlaybackState.ACTION_SEEK_TO
            if (live) a = a or PlaybackState.ACTION_SKIP_TO_NEXT or PlaybackState.ACTION_SKIP_TO_PREVIOUS
            else {
                addCustomAction("left", getString(R.string.back10), R.drawable.ic_back10)
                addCustomAction("right", getString(R.string.forward10), R.drawable.ic_forward10)
            }
            setActions(a)
            setState(if (paused) PlaybackState.STATE_PAUSED else PlaybackState.STATE_PLAYING, p.optLong("pos") * 1000, if (paused) 0f else 1f)
        }.build())
        getSystemService(NotificationManager::class.java).notify(1, notification())
    }

    private fun notification(): Notification {
        val open = PendingIntent.getActivity(this, 0, Intent(this, MainActivity::class.java), PendingIntent.FLAG_IMMUTABLE)
        val toggle = PendingIntent.getService(this, 1, Intent(this, ControlService::class.java).setAction(ACTION_KEY), PendingIntent.FLAG_IMMUTABLE)
        val paused = play?.optBoolean("paused") == true
        return Notification.Builder(this, CHANNEL)
            .setSmallIcon(R.drawable.ic_tile_tv)
            .setContentTitle(play?.optString("t") ?: "NotaTV")
            .setContentText(play?.optString("s").orEmpty())
            .setLargeIcon(art)
            .setContentIntent(open)
            .setVisibility(Notification.VISIBILITY_PUBLIC)
            .setShowWhen(false)
            .addAction(
                Notification.Action.Builder(
                    Icon.createWithResource(this, if (paused) R.drawable.ic_play else R.drawable.ic_pause), getString(R.string.play_pause), toggle
                ).build()
            )
            .setStyle(Notification.MediaStyle().setMediaSession(session.sessionToken).setShowActionsInCompactView(0))
            .build()
    }

    companion object {
        private const val CHANNEL = "control"
        private const val ACTION_KEY = "tv.nota.remote.PLAYPAUSE"
        private const val IDLE_MS = 20_000L
        private const val AWAY_MS = 180_000L

        /** only from the open app: Android lets nothing else start it */
        fun start(c: Context) { runCatching { c.startForegroundService(Intent(c, ControlService::class.java)) } }
        fun stop(c: Context) { c.stopService(Intent(c, ControlService::class.java)) }
    }
}
