package tv.nota.remote

import android.app.Activity
import android.content.Intent
import android.os.Bundle
import android.widget.Toast
import kotlin.concurrent.thread

/** Share -> NotaTV: a YouTube link plays on the TV. Nothing to see but a message; closes when the TV has it. */
class ShareActivity : Activity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val text = if (intent.action == Intent.ACTION_SEND) intent.getStringExtra(Intent.EXTRA_TEXT).orEmpty() else ""
        val video = YouTubeLink.find(text) ?: return done(R.string.only_youtube)
        thread {
            val msg = runCatching {
                val box = BoxClient.current(Store(this)) ?: return@runCatching R.string.not_set_up
                // a box from before 1.0.48 does not say which apps it has, and cannot be asked to play
                val apps = box.state().optJSONObject("tv")?.optJSONArray("apps") ?: return@runCatching R.string.update_tv
                if ((0 until apps.length()).none { apps.getJSONObject(it).optString("id") == "youtube" }) return@runCatching R.string.no_youtube
                box.cmd("yt:$video")
                R.string.sent
            }.getOrDefault(R.string.no_contact)
            runOnUiThread { done(msg) }
        }
    }

    private fun done(msg: Int) {
        Toast.makeText(applicationContext, msg, Toast.LENGTH_LONG).show()
        finish()
    }
}

object YouTubeLink {
    private val ID = Regex("""(?:youtu\.be/|youtube(?:-nocookie)?\.com/(?:watch\?(?:\S*?&)?v=|shorts/|live/|embed/|v/))([A-Za-z0-9_-]{11})(?![A-Za-z0-9_-])""")
    private val START = Regex("""[?&](?:t|start)=(?:(\d+)h)?(?:(\d+)m)?(?:(\d+)s?)?(?![\w])""")

    /** "<id>" or "<id>:<seconds>", as the box takes it; null = no YouTube link in the text */
    fun find(text: String): String? {
        val id = ID.find(text)?.groupValues?.get(1) ?: return null
        val t = START.find(text)?.groupValues?.drop(1)?.map { it.toIntOrNull() ?: 0 } ?: return id
        val s = t[0] * 3600 + t[1] * 60 + t[2]
        return if (s in 1..99_999) "$id:$s" else id
    }
}
