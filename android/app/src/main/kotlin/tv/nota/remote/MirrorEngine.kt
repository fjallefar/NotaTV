package tv.nota.remote

import android.Manifest
import android.content.Context
import android.content.pm.PackageManager
import android.hardware.display.DisplayManager
import android.hardware.display.VirtualDisplay
import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioPlaybackCaptureConfiguration
import android.media.AudioRecord
import android.media.MediaCodec
import android.media.MediaCodecInfo
import android.media.MediaFormat
import android.media.projection.MediaProjection
import android.net.ConnectivityManager
import android.net.NetworkCapabilities
import android.os.Build
import android.os.Bundle
import android.util.Log
import android.view.Surface
import java.io.DataInputStream
import java.io.IOException
import java.net.InetSocketAddress
import java.net.Socket
import java.util.concurrent.ArrayBlockingQueue
import java.util.concurrent.atomic.AtomicBoolean
import kotlin.concurrent.thread

/**
 * One screen mirroring session: MediaProjection -> VirtualDisplay -> H.264 (MediaCodec surface) and
 * AudioPlaybackCapture -> AAC (Android 10+), muxed to MPEG-TS by TsMuxer and sent encrypted with MirrorProtocol.
 * A fixed 16:9 canvas keeps the stream valid when the phone is turned; Android letterboxes it in the VirtualDisplay.
 */
class MirrorEngine(
    private val context: Context,
    private val projection: MediaProjection,
    private val host: String,
    private val masterKey: ByteArray,
    private val onEnd: (String) -> Unit
) {
    private class Au(val ptsUs: Long, val data: ByteArray, val key: Boolean, val audio: Boolean)

    private inner class Connection(
        val socket: Socket,
        val tx: MirrorProtocol.FrameCipher,
        val rx: MirrorProtocol.FrameCipher
    ) {
        private val ins = DataInputStream(socket.getInputStream())
        private val out = socket.getOutputStream()
        private val writeLock = Any()
        @Volatile var closed = false

        fun sendData(data: ByteArray) {
            var off = 0
            while (off < data.size) {
                val n = minOf(MirrorProtocol.CHUNK, data.size - off)
                val chunk = if (n == data.size) data else data.copyOfRange(off, off + n)
                val frame = tx.sealFrame(chunk)
                synchronized(writeLock) {
                    if (closed) throw IOException("closed")
                    out.write(frame)
                    // the socket itself is unbuffered; flush() is a no-op but keeps the intent clear
                }
                off += n
            }
        }

        fun readLoop() {
            try {
                while (running.get() && !closed) {
                    val h = ByteArray(4)
                    ins.readFully(h)
                    val len = MirrorProtocol.get32(h, 0)
                    if (len < 16 || len > MirrorProtocol.MAX_FRAME) { requestStop("closed"); return }
                    val payload = ByteArray(len)
                    ins.readFully(payload)
                    val plain = rx.openFrame(payload) ?: run { requestStop("closed"); return }
                    if (plain.isNotEmpty() && plain[0].toInt() == 1) {
                        requestStop(String(plain, 1, plain.size - 1, Charsets.UTF_8))
                        return
                    }
                }
            } catch (_: Exception) {
                if (running.get() && !closed && !networkLost) {
                    if (!wifiConnected() && !retriedOnce) {
                        networkLost = true
                        synchronized(stateLock) { stateLock.notifyAll() }
                    } else requestStop("closed")
                }
            }
        }

        fun close() {
            closed = true
            runCatching { socket.close() }
        }
    }

    private val running = AtomicBoolean(true)
    private val stopRequested = AtomicBoolean(false)
    private val stateLock = Object()
    private val connLock = Any()
    @Volatile private var connection: Connection? = null
    @Volatile private var pendingSocket: Socket? = null // socket still in connect(), closeable by stop()
    private val mediaLock = Any()
    @Volatile private var networkLost = false
    @Volatile private var retriedOnce = false
    @Volatile private var stableSince = 0L
    @Volatile private var stopReason: String? = null
    @Volatile private var errorCode: String? = null
    @Volatile private var handshakeError: String? = null

    private var worker: Thread? = null
    private var width = 1920
    private var height = 1080
    private var audioEnabled = false
    private var videoCodec: MediaCodec? = null
    private var audioCodec: MediaCodec? = null
    private var inputSurface: Surface? = null
    private var virtualDisplay: VirtualDisplay? = null
    private var audioRecord: AudioRecord? = null
    private lateinit var muxer: TsMuxer
    private val videoQueue = ArrayBlockingQueue<Au>(6)
    private val audioQueue = ArrayBlockingQueue<Au>(12)
    private val congestionLock = Any()
    @Volatile private var dropUntilKeyframe = false
    @Volatile private var wantKeyframe = false
    @Volatile private var targetBitrate = 0
    private var minBitrate = 2_000_000
    private var baseUs = 0L
    private var videoThread: Thread? = null
    private var audioThread: Thread? = null
    private var sendThread: Thread? = null

    fun start() {
        worker = thread(name = "notatv-mirror", isDaemon = true) { runEngine() }
    }

    /** from the Wi-Fi callback: close the socket and let the coordinator make one short retry */
    fun onNetworkLost() {
        if (!running.get()) return
        networkLost = true
        synchronized(connLock) { connection?.close() }
        synchronized(stateLock) { stateLock.notifyAll() }
    }

    fun stop() {
        stopRequested.set(true)
        running.set(false)
        closeConnection()
        closePending()
        runCatching { audioRecord?.stop() }
        synchronized(stateLock) { stateLock.notifyAll() }
        worker?.interrupt()
        runCatching { worker?.join(900) }
        // the worker may still be winding down; release codecs before stop() returns
        releaseMedia()
    }

    private fun requestStop(reason: String) {
        if (stopReason == null) stopReason = reason
        running.set(false)
        closeConnection()
        closePending()
        synchronized(stateLock) { stateLock.notifyAll() }
    }

    private fun closeConnection() {
        val c = synchronized(connLock) { val x = connection; connection = null; x }
        c?.close()
    }

    private fun closePending() {
        val s = synchronized(connLock) { val x = pendingSocket; pendingSocket = null; x }
        runCatching { s?.close() }
    }

    private fun setConnection(c: Connection) {
        synchronized(connLock) { connection = c }
    }

    private fun currentDpi(): Int = context.resources.displayMetrics.densityDpi

    private fun wifiConnected(): Boolean {
        return runCatching {
            val cm = context.getSystemService(ConnectivityManager::class.java)
            val cap = cm.getNetworkCapabilities(cm.activeNetwork) ?: return false
            cap.hasTransport(NetworkCapabilities.TRANSPORT_WIFI)
        }.getOrDefault(false)
    }

    private fun bitrateFor(h: Int) = if (h >= 1080) 10_000_000 else 6_000_000

    /** tier 2 = low latency keys too, 1 = no B-frames + frame repeat, 0 = only what every encoder takes */
    private fun tryVideoEncoder(w: Int, h: Int, tier: Int): Boolean {
        var codec: MediaCodec? = null
        var surface: Surface? = null
        try {
            codec = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_VIDEO_AVC)
            val fmt = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, w, h)
            fmt.setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface)
            fmt.setInteger(MediaFormat.KEY_BIT_RATE, bitrateFor(h))
            fmt.setInteger(MediaFormat.KEY_FRAME_RATE, 30)
            fmt.setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 1)
            if (tier >= 1) {
                // repeat the last frame while the screen is still, so the stream and lip sync stay alive
                fmt.setInteger(MediaFormat.KEY_REPEAT_PREVIOUS_FRAME_AFTER, 100_000)
                if (Build.VERSION.SDK_INT >= 29) fmt.setInteger(MediaFormat.KEY_MAX_B_FRAMES, 0)
            }
            if (tier >= 2) {
                fmt.setInteger(MediaFormat.KEY_PRIORITY, 0)
                fmt.setInteger(MediaFormat.KEY_OPERATING_RATE, 30)
                if (Build.VERSION.SDK_INT >= 30) {
                    fmt.setInteger(MediaFormat.KEY_LOW_LATENCY, 1)
                    fmt.setInteger(MediaFormat.KEY_LATENCY, 0)
                }
            }
            codec.configure(fmt, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
            surface = codec.createInputSurface()
            codec.start()
            videoCodec = codec
            inputSurface = surface
            width = w
            height = h
            targetBitrate = bitrateFor(h)
            minBitrate = if (h >= 1080) 2_000_000 else 1_500_000
            return true
        } catch (e: Exception) {
            Log.w("NotaTV", "video encoder ${w}x$h tier $tier failed: ${e.message}")
            runCatching { codec?.release() }
            runCatching { surface?.release() }
            videoCodec = null
            inputSurface = null
            return false
        }
    }

    private fun initVideoEncoder(): Boolean {
        // fixed 16:9 canvas; the VirtualDisplay letterboxes a portrait screen itself
        for ((w, h) in listOf(1920 to 1080, 1280 to 720)) {
            for (tier in 2 downTo 0) if (tryVideoEncoder(w, h, tier)) return true
        }
        return false
    }

    private fun initAudio(): Boolean {
        if (Build.VERSION.SDK_INT < 29) return false
        if (context.checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) return false
        var rec: AudioRecord? = null
        var enc: MediaCodec? = null
        try {
            val cfg = AudioPlaybackCaptureConfiguration.Builder(projection)
                .addMatchingUsage(AudioAttributes.USAGE_MEDIA)
                .addMatchingUsage(AudioAttributes.USAGE_GAME)
                .addMatchingUsage(AudioAttributes.USAGE_UNKNOWN)
                .build()
            val fmt = AudioFormat.Builder()
                .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                .setSampleRate(48000)
                .setChannelMask(AudioFormat.CHANNEL_IN_STEREO)
                .build()
            val minBuf = AudioRecord.getMinBufferSize(48000, AudioFormat.CHANNEL_IN_STEREO, AudioFormat.ENCODING_PCM_16BIT)
            rec = AudioRecord.Builder()
                .setAudioPlaybackCaptureConfig(cfg)
                .setAudioFormat(fmt)
                .setBufferSizeInBytes(maxOf(minBuf * 2, 8192))
                .build()
            if (rec.state != AudioRecord.STATE_INITIALIZED) { rec.release(); return false }
            enc = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_AUDIO_AAC)
            val af = MediaFormat.createAudioFormat(MediaFormat.MIMETYPE_AUDIO_AAC, 48000, 2)
            af.setInteger(MediaFormat.KEY_AAC_PROFILE, MediaCodecInfo.CodecProfileLevel.AACObjectLC)
            af.setInteger(MediaFormat.KEY_BIT_RATE, 128_000)
            af.setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, 16_384)
            enc.configure(af, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
            enc.start()
            audioRecord = rec
            audioCodec = enc
            return true
        } catch (e: Exception) {
            Log.w("NotaTV", "audio capture not available: ${e.message}")
            runCatching { enc?.release() }
            runCatching { rec?.release() }
            return false
        }
    }

    private fun connect(): Connection? {
        handshakeError = null
        val sock = Socket()
        synchronized(connLock) {
            if (!running.get()) {
                runCatching { sock.close() }
                return null
            }
            pendingSocket = sock
        }
        try {
            sock.tcpNoDelay = true
            sock.connect(InetSocketAddress(host, MirrorProtocol.PORT), 3000)
            if (!running.get()) { runCatching { sock.close() }; return null }
            sock.soTimeout = 5000
            val txKey = MirrorProtocol.randomBytes(32)
            val txPrefix = MirrorProtocol.randomBytes(16)
            val name = Build.MODEL?.takeIf { it.isNotBlank() } ?: "Android"
            val hello = MirrorProtocol.hello(
                masterKey, System.currentTimeMillis() / 1000, txKey, txPrefix, width, height, audioEnabled, name
            )
            sock.getOutputStream().write(hello)
            sock.getOutputStream().flush()
            val ins = DataInputStream(sock.getInputStream())
            val head = ByteArray(6)
            ins.readFully(head)
            val plen = MirrorProtocol.get16(head, 4)
            if (plen > 1024) throw IOException("reply too long")
            val reply = ByteArray(6 + plen)
            head.copyInto(reply, 0)
            ins.readFully(reply, 6, plen)
            if (!running.get()) { runCatching { sock.close() }; return null }
            val ok = MirrorProtocol.openReply(reply, masterKey)
            sock.soTimeout = 0
            return Connection(sock, MirrorProtocol.FrameCipher(txKey, txPrefix), MirrorProtocol.FrameCipher(ok.key, ok.prefix))
        } catch (e: MirrorProtocol.BoxError) {
            handshakeError = e.code
            runCatching { sock.close() }
            return null
        } catch (e: Exception) {
            handshakeError = "no-contact"
            runCatching { sock.close() }
            return null
        } finally {
            synchronized(connLock) { if (pendingSocket === sock) pendingSocket = null }
        }
    }

    private fun startReader(c: Connection) {
        thread(name = "notatv-mirror-rx", isDaemon = true) { c.readLoop() }
    }

    private fun congest() {
        synchronized(congestionLock) {
            if (dropUntilKeyframe) return
            dropUntilKeyframe = true
            wantKeyframe = true
            targetBitrate = maxOf(minBitrate, targetBitrate * 3 / 4)
            videoQueue.clear()
        }
    }

    private fun startVideoThread() {
        videoThread = thread(name = "notatv-mirror-venc", isDaemon = true) {
            val codec = videoCodec ?: return@thread
            val info = MediaCodec.BufferInfo()
            try {
                while (running.get()) {
                    if (wantKeyframe) {
                        wantKeyframe = false
                        runCatching {
                            val b = Bundle()
                            b.putInt(MediaCodec.PARAMETER_KEY_REQUEST_SYNC_FRAME, 0)
                            b.putInt(MediaCodec.PARAMETER_KEY_VIDEO_BITRATE, targetBitrate)
                            codec.setParameters(b)
                        }
                    }
                    val idx = try {
                        codec.dequeueOutputBuffer(info, 10_000)
                    } catch (e: Exception) { break }
                    if (idx == MediaCodec.INFO_TRY_AGAIN_LATER || idx == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED || idx < 0) continue
                    val buf = codec.getOutputBuffer(idx)
                    if (buf != null && info.size > 0) {
                        buf.position(info.offset)
                        buf.limit(info.offset + info.size)
                        val data = ByteArray(info.size)
                        buf.get(data, 0, info.size)
                        if ((info.flags and MediaCodec.BUFFER_FLAG_CODEC_CONFIG) != 0) {
                            muxer.setVideoConfig(data)
                        } else {
                            val key = (info.flags and MediaCodec.BUFFER_FLAG_KEY_FRAME) != 0
                            val pts = (info.presentationTimeUs - baseUs).coerceAtLeast(0)
                            synchronized(congestionLock) {
                                if (!(dropUntilKeyframe && !key)) {
                                    if (key && dropUntilKeyframe) {
                                        videoQueue.clear()
                                        dropUntilKeyframe = false
                                    }
                                    val au = Au(pts, data, key, false)
                                    if (!videoQueue.offer(au)) {
                                        congest()
                                        if (key) {
                                            videoQueue.clear()
                                            videoQueue.offer(au)
                                            dropUntilKeyframe = false
                                        }
                                    } else if (videoQueue.size >= 5) congest()
                                }
                            }
                        }
                    }
                    codec.releaseOutputBuffer(idx, false)
                }
            } catch (_: Exception) { }
        }
    }

    private fun drainAudio(enc: MediaCodec, info: MediaCodec.BufferInfo) {
        while (true) {
            val idx = enc.dequeueOutputBuffer(info, 0)
            if (idx == MediaCodec.INFO_TRY_AGAIN_LATER) break
            if (idx == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) continue
            if (idx < 0) continue
            val buf = enc.getOutputBuffer(idx)
            if (buf != null && info.size > 0) {
                buf.position(info.offset)
                buf.limit(info.offset + info.size)
                val data = ByteArray(info.size)
                buf.get(data, 0, info.size)
                if ((info.flags and MediaCodec.BUFFER_FLAG_CODEC_CONFIG) != 0) {
                    muxer.setAudioConfig(data)
                } else {
                    val au = Au(info.presentationTimeUs.coerceAtLeast(0), data, false, true)
                    if (!audioQueue.offer(au)) {
                        audioQueue.poll()
                        audioQueue.offer(au)
                    }
                }
            }
            enc.releaseOutputBuffer(idx, false)
        }
    }

    private fun startAudioThread() {
        val rec = audioRecord ?: return
        val enc = audioCodec ?: return
        audioThread = thread(name = "notatv-mirror-aenc", isDaemon = true) {
            val pcm = ByteArray(1024 * 2 * 2) // 1024 stereo 16-bit frames = 21 ms
            val info = MediaCodec.BufferInfo()
            var frames = 0L
            var audioStartUs = 0L
            try {
                rec.startRecording()
                audioStartUs = System.nanoTime() / 1000
                while (running.get()) {
                    drainAudio(enc, info)
                    val n = rec.read(pcm, 0, pcm.size, AudioRecord.READ_NON_BLOCKING)
                    if (n > 0) {
                        val bytes = n - (n % 4)
                        if (bytes >= 4) {
                            val pts = (audioStartUs - baseUs) + frames * 1_000_000L / 48_000L
                            val inIdx = enc.dequeueInputBuffer(10_000)
                            if (inIdx >= 0) {
                                val buf = enc.getInputBuffer(inIdx)!!
                                buf.clear()
                                buf.put(pcm, 0, bytes)
                                enc.queueInputBuffer(inIdx, 0, bytes, pts, 0)
                            }
                            // advance the clock even when the encoder dropped this chunk, so later PTS keep the gap
                            frames += bytes / 4
                        }
                    } else {
                        Thread.sleep(2)
                    }
                }
            } catch (_: Exception) { } finally {
                runCatching { rec.stop() }
            }
        }
    }

    private fun nextAu(): Au? = synchronized(congestionLock) {
        val v = videoQueue.peek()
        val a = audioQueue.peek()
        when {
            v == null && a == null -> null
            a == null -> videoQueue.poll()
            v == null -> audioQueue.poll()
            v.ptsUs <= a.ptsUs -> videoQueue.poll()
            else -> audioQueue.poll()
        }
    }

    private fun startSendThread() {
        sendThread = thread(name = "notatv-mirror-tx", isDaemon = true) {
            while (running.get()) {
                val c = synchronized(connLock) { connection }
                if (c == null || c.closed) { Thread.sleep(5); continue }
                val au = nextAu()
                if (au == null) { Thread.sleep(2); continue }
                val ts = if (au.audio) muxer.writeAudio(au.ptsUs, au.data) else muxer.writeVideo(au.ptsUs, au.data, au.key)
                if (ts.isEmpty()) continue
                val t0 = System.nanoTime()
                try {
                    c.sendData(ts)
                    val ms = (System.nanoTime() - t0) / 1_000_000
                    if (ms > 200) congest()
                } catch (_: Exception) {
                    c.close()
                    if (running.get() && !networkLost) {
                        if (!wifiConnected() && !retriedOnce) {
                            networkLost = true
                            synchronized(stateLock) { stateLock.notifyAll() }
                        } else requestStop("closed")
                    }
                }
            }
        }
    }

    private fun resetMuxerForNewConnection() {
        muxer.resetStream()
        synchronized(congestionLock) {
            videoQueue.clear()
            audioQueue.clear()
            dropUntilKeyframe = true
            wantKeyframe = true
        }
    }

    private fun releaseMedia() {
        synchronized(mediaLock) {
            runCatching { audioRecord?.stop() }
            runCatching { virtualDisplay?.release() }
            runCatching { audioCodec?.stop() }
            runCatching { videoCodec?.stop() }
            runCatching { audioCodec?.release() }
            runCatching { videoCodec?.release() }
            runCatching { inputSurface?.release() }
            runCatching { audioRecord?.release() }
            virtualDisplay = null
            inputSurface = null
            videoCodec = null
            audioCodec = null
            audioRecord = null
        }
    }

    private fun runEngine() {
        try {
            if (!initVideoEncoder()) {
                errorCode = "no-video"
                return
            }
            if (!running.get()) return
            audioEnabled = initAudio()
            if (!running.get()) return
            muxer = TsMuxer(audioEnabled)
            val c = connect()
            if (!running.get()) { c?.close(); return }
            if (c == null) {
                errorCode = handshakeError ?: "no-contact"
                return
            }
            setConnection(c)
            if (!running.get()) return
            startReader(c)
            baseUs = System.nanoTime() / 1000
            try {
                virtualDisplay = projection.createVirtualDisplay(
                    "notatv-mirror", width, height, currentDpi(),
                    DisplayManager.VIRTUAL_DISPLAY_FLAG_AUTO_MIRROR, inputSurface, null, null
                )
            } catch (e: Exception) {
                errorCode = "no-video"
                return
            }
            if (virtualDisplay == null) { errorCode = "no-video"; return }
            if (!running.get()) return
            if (audioEnabled) startAudioThread()
            startVideoThread()
            startSendThread()

            while (running.get()) {
                synchronized(stateLock) {
                    if (running.get() && !networkLost) stateLock.wait(200)
                }
                if (!running.get()) break
                if (networkLost) {
                    if (retriedOnce) {
                        errorCode = "no-contact"
                        running.set(false)
                        break
                    }
                    closeConnection()
                    Thread.sleep(500)
                    if (!running.get()) break
                    val nc = connect()
                    if (!running.get()) { nc?.close(); break }
                    if (nc == null) {
                        errorCode = handshakeError ?: "no-contact"
                        running.set(false)
                        break
                    }
                    networkLost = false
                    retriedOnce = true
                    stableSince = System.nanoTime()
                    resetMuxerForNewConnection()
                    setConnection(nc)
                    startReader(nc)
                } else if (retriedOnce && (System.nanoTime() - stableSince) > 5_000_000_000L) {
                    retriedOnce = false
                }
            }
        } catch (e: Exception) {
            if (!stopRequested.get()) errorCode = "no-contact"
            Log.w("NotaTV", "mirror engine: ${e.message}")
        } catch (t: Throwable) {
            if (!stopRequested.get()) errorCode = "failed"
            Log.w("NotaTV", "mirror engine: ${t.message}")
        } finally {
            running.set(false)
            closeConnection()
            runCatching { audioRecord?.stop() }
            runCatching { videoThread?.join(300) }
            runCatching { audioThread?.join(300) }
            runCatching { sendThread?.join(300) }
            releaseMedia()
            if (!stopRequested.get()) onEnd(errorCode ?: stopReason ?: "failed")
        }
    }
}
