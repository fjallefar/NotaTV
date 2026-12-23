package tv.nota.remote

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
