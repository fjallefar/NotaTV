package tv.nota.remote

import android.app.PendingIntent
import android.content.Intent
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.service.quicksettings.Tile
import android.service.quicksettings.TileService
import org.json.JSONObject
import java.util.concurrent.Executors

/** A button in the phone's quick settings. It asks the TV each time the panel is opened, never in between. */
abstract class BoxTile : TileService() {
    private val main = Handler(Looper.getMainLooper())

    /** on a worker thread */
    protected abstract fun press(box: BoxClient, state: JSONObject)
    protected abstract fun show(t: Tile, state: JSONObject)

    override fun onStartListening() = work { it.state() }

    override fun onClick() = work { box ->
        press(box, box.state())
        Thread.sleep(600) // the TV needs a moment before its answer has changed
        box.state()
    }

    private fun work(f: (BoxClient) -> JSONObject) {
        val app = applicationContext
        io.execute {
            val r = runCatching { BoxClient.current(Store(app))?.let(f) }
            main.post {
                val t = qsTile ?: return@post
                val s = r.getOrNull()
                if (s != null) show(t, s)
                else {
                    t.state = Tile.STATE_INACTIVE
                    subtitle(t, getString(if (r.isFailure) R.string.no_contact else R.string.not_set_up))
                }
                t.updateTile()
            }
        }
    }

    protected fun subtitle(t: Tile, s: String) { if (Build.VERSION.SDK_INT >= 29) t.subtitle = s }

    private companion object { val io = Executors.newSingleThreadExecutor() }
}

class PlayTile : BoxTile() {
    override fun press(box: BoxClient, state: JSONObject) { if (state.play != null) box.key("playpause") }

    override fun show(t: Tile, state: JSONObject) {
        val p = state.play
        t.state = if (p != null && !p.optBoolean("paused")) Tile.STATE_ACTIVE else Tile.STATE_INACTIVE
        subtitle(t, p?.optString("t") ?: getString(R.string.nothing_plays))
    }
}

class PowerTile : BoxTile() {
    override fun press(box: BoxClient, state: JSONObject) = box.power(if (state.optBoolean("sleep")) "on" else "sleep")

    override fun show(t: Tile, state: JSONObject) {
        val sleeps = state.optBoolean("sleep")
        t.state = if (sleeps) Tile.STATE_INACTIVE else Tile.STATE_ACTIVE
        subtitle(t, getString(if (sleeps) R.string.off else R.string.on))
    }
}

/** "Mirror to the TV" in the quick settings: opens the app for the screen capture consent, or stops a running mirror */
class MirrorTile : TileService() {
    override fun onStartListening() {
        val t = qsTile ?: return
        val on = MirrorService.active
        t.state = if (on) Tile.STATE_ACTIVE else Tile.STATE_INACTIVE
        if (Build.VERSION.SDK_INT >= 29) t.subtitle = getString(if (on) R.string.mirror_on else R.string.mirror_off)
        t.updateTile()
    }

    override fun onClick() {
        if (MirrorService.active) {
            MirrorService.stop(this)
            qsTile?.apply {
                state = Tile.STATE_INACTIVE
                if (Build.VERSION.SDK_INT >= 29) subtitle = getString(R.string.mirror_off)
                updateTile()
            }
            return
        }
        val i = Intent(this, MainActivity::class.java)
            .setAction(MainActivity.ACTION_MIRROR)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_SINGLE_TOP)
        try {
            if (Build.VERSION.SDK_INT >= 34) {
                val pi = PendingIntent.getActivity(this, 0, i, PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)
                startActivityAndCollapse(pi)
            } else {
                @Suppress("DEPRECATION")
                startActivityAndCollapse(i)
            }
        } catch (_: Exception) { }
    }
}
