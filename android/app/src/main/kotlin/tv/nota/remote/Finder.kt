package tv.nota.remote

import android.content.Context
import android.net.nsd.NsdManager
import android.net.nsd.NsdServiceInfo
import android.os.Build
import android.os.Handler
import android.os.Looper
import java.net.Inet4Address

/**
 * Finds NotaTV boxes on the network (mDNS), for when the box has got a new address. Every box announces its
 * mirroring service; only the address is used here. All calls and callbacks are on the main thread.
 */
class Finder(ctx: Context, private val found: (String) -> Unit) {
    private val nsd = ctx.getSystemService(NsdManager::class.java)
    private val main = Handler(Looper.getMainLooper())
    private var listener: NsdManager.DiscoveryListener? = null
    private val queue = ArrayDeque<NsdServiceInfo>()
    private var resolving = false

    fun start() {
        if (listener != null) return
        val l = object : NsdManager.DiscoveryListener {
            override fun onServiceFound(s: NsdServiceInfo) {
                main.post { if (listener === this) { queue.add(s); next() } }
            }
            override fun onServiceLost(s: NsdServiceInfo) {}
            override fun onDiscoveryStarted(type: String) {}
            override fun onDiscoveryStopped(type: String) {}
            override fun onStartDiscoveryFailed(type: String, error: Int) {
                main.post { if (listener === this) listener = null }
            }
            override fun onStopDiscoveryFailed(type: String, error: Int) {}
        }
        listener = l
        nsd.discoverServices(TYPE, NsdManager.PROTOCOL_DNS_SD, l)
    }

    fun stop() {
        val l = listener ?: return
        listener = null
        queue.clear()
        runCatching { nsd.stopServiceDiscovery(l) }
    }

    /** one at a time: older Androids refuse to resolve two services at once */
    @Suppress("DEPRECATION")
    private fun next() {
        if (resolving) return
        val s = queue.removeFirstOrNull() ?: return
        resolving = true
        nsd.resolveService(s, object : NsdManager.ResolveListener {
            override fun onServiceResolved(r: NsdServiceInfo) {
                val all = if (Build.VERSION.SDK_INT >= 34) r.hostAddresses else listOfNotNull(r.host)
                val ip = all.firstOrNull { it is Inet4Address }?.hostAddress
                main.post {
                    resolving = false
                    if (ip != null && listener != null) found(ip)
                    next()
                }
            }
            override fun onResolveFailed(r: NsdServiceInfo, error: Int) {
                main.post { resolving = false; next() }
            }
        })
    }

    private companion object { const val TYPE = "_notatv-mirror._tcp" }
}
