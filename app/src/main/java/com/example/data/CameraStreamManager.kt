package com.example.data

import com.example.model.DiscoveredCameraClient
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeoutOrNull
import okhttp3.Call
import okhttp3.HttpUrl.Companion.toHttpUrlOrNull
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response
import okhttp3.WebSocket
import okhttp3.WebSocketListener
import okio.ByteString
import org.json.JSONObject
import java.io.BufferedInputStream
import java.io.ByteArrayOutputStream
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicLong

class CameraStreamManager(
    private val okHttpClient: OkHttpClient,
    private val nodeRedClient: NodeRedApiClient,
) {
    private val streamLock = Any()
    private val directGeneration = AtomicLong(0L)
    private val nodeRedGeneration = AtomicLong(0L)
    private val mjpegGeneration = AtomicLong(0L)

    private var directWs: WebSocket? = null
    private var directReconnectJob: Job? = null
    private var nodeRedWs: WebSocket? = null
    private var nodeRedReconnectJob: Job? = null
    private var mjpegJob: Job? = null
    private var activeMjpegCall: Call? = null

    fun startDirectCameraStream(
        scope: CoroutineScope,
        wsUrl: String,
        onConnectedChange: (Boolean) -> Unit,
        onError: (String?) -> Unit,
        onPayload: (String) -> Unit,
    ) {
        val trimmed = wsUrl.trim()
        val gen: Long
        synchronized(streamLock) {
            gen = directGeneration.incrementAndGet()
            directReconnectJob?.cancel()
            directReconnectJob = null
            directWs?.cancel()
            directWs = null
        }
        if (trimmed.isEmpty()) {
            onConnectedChange(false)
            onError(null)
            return
        }

        fun scheduleReconnect(connectFn: () -> Unit) {
            synchronized(streamLock) {
                if (directGeneration.get() != gen) return
                directReconnectJob?.cancel()
                directReconnectJob = scope.launch {
                    delay(5000L)
                    if (isActive && directGeneration.get() == gen) {
                        connectFn()
                    }
                }
            }
        }

        fun connect() {
            if (directGeneration.get() != gen) return
            try {
                val request = Request.Builder().url(trimmed).build()
                val ws = okHttpClient.newWebSocket(request, object : WebSocketListener() {
                    override fun onOpen(webSocket: WebSocket, response: Response) {
                        if (directGeneration.get() != gen) {
                            webSocket.close(1000, null)
                            return
                        }
                        onConnectedChange(true)
                        onError(null)
                    }

                    override fun onMessage(webSocket: WebSocket, text: String) {
                        if (directGeneration.get() == gen) onPayload(text)
                    }

                    override fun onMessage(webSocket: WebSocket, bytes: ByteString) {
                        if (directGeneration.get() == gen) onPayload(bytes.utf8())
                    }

                    override fun onClosing(webSocket: WebSocket, code: Int, reason: String) {
                        webSocket.close(code, reason)
                    }

                    override fun onClosed(webSocket: WebSocket, code: Int, reason: String) {
                        if (directGeneration.get() != gen) return
                        onConnectedChange(false)
                        scheduleReconnect { connect() }
                    }

                    override fun onFailure(webSocket: WebSocket, t: Throwable, response: Response?) {
                        if (directGeneration.get() != gen) return
                        onConnectedChange(false)
                        onError("Tidak dapat terhubung ke kamera. Pastikan berada di Wi-Fi yang sama.")
                        scheduleReconnect { connect() }
                    }
                })
                synchronized(streamLock) {
                    if (directGeneration.get() != gen) {
                        ws.cancel()
                    } else {
                        directWs = ws
                    }
                }
            } catch (_: Exception) {
                if (directGeneration.get() == gen) {
                    onConnectedChange(false)
                    onError("Alamat koneksi kamera tidak valid.")
                }
            }
        }

        connect()
    }

    fun stopDirectCameraStream() = synchronized(streamLock) {
        directGeneration.incrementAndGet()
        directReconnectJob?.cancel()
        directReconnectJob = null
        directWs?.close(1000, "Stopped")
        directWs = null
    }

    fun startNodeRedLiveWs(
        scope: CoroutineScope,
        wsUrl: String?,
        onConnectedChange: (Boolean) -> Unit,
        onMessageJson: (JSONObject) -> Unit,
    ) {
        val gen: Long
        synchronized(streamLock) {
            gen = nodeRedGeneration.incrementAndGet()
            nodeRedReconnectJob?.cancel()
            nodeRedReconnectJob = null
            nodeRedWs?.cancel()
            nodeRedWs = null
        }
        val trimmed = wsUrl?.trim().orEmpty()
        if (trimmed.isEmpty()) {
            onConnectedChange(false)
            return
        }

        fun scheduleReconnect(connectFn: () -> Unit) {
            synchronized(streamLock) {
                if (nodeRedGeneration.get() != gen) return
                nodeRedReconnectJob?.cancel()
                nodeRedReconnectJob = scope.launch {
                    delay(5000L)
                    if (isActive && nodeRedGeneration.get() == gen) {
                        connectFn()
                    }
                }
            }
        }

        fun connect() {
            if (nodeRedGeneration.get() != gen) return
            try {
                val request = Request.Builder().url(trimmed).build()
                val ws = okHttpClient.newWebSocket(request, object : WebSocketListener() {
                    override fun onOpen(webSocket: WebSocket, response: Response) {
                        if (nodeRedGeneration.get() != gen) {
                            webSocket.close(1000, null)
                            return
                        }
                        onConnectedChange(true)
                    }

                    override fun onMessage(webSocket: WebSocket, text: String) {
                        if (nodeRedGeneration.get() != gen) return
                        try {
                            onMessageJson(JSONObject(text))
                        } catch (_: Exception) {
                            // ignore malformed ws payload
                        }
                    }

                    override fun onClosing(webSocket: WebSocket, code: Int, reason: String) {
                        webSocket.close(code, reason)
                    }

                    override fun onClosed(webSocket: WebSocket, code: Int, reason: String) {
                        if (nodeRedGeneration.get() != gen) return
                        onConnectedChange(false)
                        scheduleReconnect { connect() }
                    }

                    override fun onFailure(webSocket: WebSocket, t: Throwable, response: Response?) {
                        if (nodeRedGeneration.get() != gen) return
                        onConnectedChange(false)
                        scheduleReconnect { connect() }
                    }
                })
                synchronized(streamLock) {
                    if (nodeRedGeneration.get() != gen) {
                        ws.cancel()
                    } else {
                        nodeRedWs = ws
                    }
                }
            } catch (_: Exception) {
                if (nodeRedGeneration.get() == gen) onConnectedChange(false)
            }
        }

        connect()
    }

    fun stopNodeRedLiveWs() = synchronized(streamLock) {
        nodeRedGeneration.incrementAndGet()
        nodeRedReconnectJob?.cancel()
        nodeRedReconnectJob = null
        nodeRedWs?.close(1000, "Stopped")
        nodeRedWs = null
    }

    fun startMjpegStream(
        scope: CoroutineScope,
        mjpegUrl: String,
        onFrameBytes: (ByteArray) -> Unit,
        onStatus: (loaded: Boolean, error: Boolean) -> Unit,
    ) {
        val trimmed = mjpegUrl.trim()
        val gen: Long
        synchronized(streamLock) {
            gen = mjpegGeneration.incrementAndGet()
            activeMjpegCall?.cancel()
            activeMjpegCall = null
            mjpegJob?.cancel()
            mjpegJob = null
        }
        val httpUrl = trimmed.toHttpUrlOrNull()
        if (trimmed.isEmpty() || httpUrl == null) {
            onStatus(false, trimmed.isNotEmpty())
            return
        }

        val job = scope.launch(Dispatchers.IO) {
            val mjpegClient = okHttpClient.newBuilder()
                .readTimeout(15, TimeUnit.SECONDS)
                .build()
            val call = mjpegClient.newCall(Request.Builder().url(httpUrl).build())
            synchronized(streamLock) {
                if (mjpegGeneration.get() != gen) {
                    call.cancel()
                    return@launch
                }
                activeMjpegCall = call
            }
            try {
                call.execute().use { res ->
                    if (!res.isSuccessful) {
                        if (mjpegGeneration.get() == gen) onStatus(false, true)
                        return@launch
                    }
                    val body = res.body ?: run {
                        if (mjpegGeneration.get() == gen) onStatus(false, true)
                        return@launch
                    }
                    val input = BufferedInputStream(body.byteStream(), 16 * 1024)
                    val buffer = ByteArrayOutputStream(64 * 1024)
                    var prevByte = -1
                    var inJpeg = false
                    var reportedLoaded = false
                    while (isActive && mjpegGeneration.get() == gen) {
                        val b = input.read()
                        if (b == -1) break
                        if (!inJpeg) {
                            if (prevByte == 0xFF && b == 0xD8) {
                                inJpeg = true
                                buffer.reset()
                                buffer.write(0xFF)
                                buffer.write(0xD8)
                            }
                        } else {
                            buffer.write(b)
                            if (prevByte == 0xFF && b == 0xD9) {
                                inJpeg = false
                                val jpeg = buffer.toByteArray()
                                if (jpeg.size > 128 && mjpegGeneration.get() == gen) {
                                    if (!reportedLoaded) {
                                        reportedLoaded = true
                                        onStatus(true, false)
                                    }
                                    onFrameBytes(jpeg)
                                }
                            } else if (buffer.size() > 2 * 1024 * 1024) {
                                inJpeg = false
                                buffer.reset()
                            }
                        }
                        prevByte = b
                    }
                }
            } catch (_: Exception) {
                if (isActive && mjpegGeneration.get() == gen) onStatus(false, true)
            } finally {
                synchronized(streamLock) {
                    if (activeMjpegCall === call) activeMjpegCall = null
                }
            }
        }
        job.invokeOnCompletion {
            synchronized(streamLock) {
                if (mjpegGeneration.get() != gen) {
                    activeMjpegCall?.cancel()
                }
            }
        }
        synchronized(streamLock) {
            if (mjpegGeneration.get() == gen) {
                mjpegJob = job
            } else {
                job.cancel()
            }
        }
    }

    fun stopMjpegStream() = synchronized(streamLock) {
        mjpegGeneration.incrementAndGet()
        activeMjpegCall?.cancel()
        activeMjpegCall = null
        mjpegJob?.cancel()
        mjpegJob = null
    }

    suspend fun probeCamera8090(): List<DiscoveredCameraClient> = coroutineScope {
        val candidates = linkedListOfCandidates()
        val probeClient = okHttpClient.newBuilder()
            .connectTimeout(1200, TimeUnit.MILLISECONDS)
            .readTimeout(1200, TimeUnit.MILLISECONDS)
            .build()

        candidates.map { cand ->
            async(Dispatchers.IO) {
                val url = "ws://${cand.ip}:8090"
                val deferred = CompletableDeferred<Boolean>()
                var ws: WebSocket? = null
                try {
                    val req = Request.Builder().url(url).build()
                    ws = probeClient.newWebSocket(req, object : WebSocketListener() {
                        override fun onOpen(webSocket: WebSocket, response: Response) {
                            deferred.complete(true)
                            webSocket.close(1000, null)
                        }

                        override fun onFailure(webSocket: WebSocket, t: Throwable, response: Response?) {
                            deferred.complete(false)
                        }
                    })
                    val ok = withTimeoutOrNull(1300L) { deferred.await() } == true
                    if (!ok) return@async null
                    DiscoveredCameraClient(
                        deviceId = "android_${cand.ip.replace('.', '_')}",
                        ip = cand.ip,
                        name = cand.name,
                        mode = cand.mode,
                        wsUrl = url,
                        mjpegUrl = "",
                        openPorts = listOf(8090),
                        signalNote = cand.note,
                    )
                } catch (_: Exception) {
                    null
                } finally {
                    ws?.cancel()
                }
            }
        }.awaitAll().filterNotNull()
    }

    private data class CandidateIp(val ip: String, val name: String, val mode: String, val note: String)

    private fun linkedListOfCandidates(): List<CandidateIp> {
        val list = mutableListOf(
            CandidateIp(
                ip = "192.168.42.1",
                name = "Kamera Prosotan (Hotspot Kamera)",
                mode = "ap",
                note = "Terhubung langsung ke Hotspot Kamera (AP)",
            ),
        )
        nodeRedClient.getLocalIpv4Subnets().forEach { prefix ->
            val gw = "$prefix.1"
            if (gw != "192.168.42.1") {
                list.add(
                    CandidateIp(
                        ip = gw,
                        name = "Kamera Prosotan ($gw)",
                        mode = "lan",
                        note = "Kamera di jaringan Wi-Fi · $gw",
                    )
                )
            }
        }
        return list
    }

    fun release() {
        stopDirectCameraStream()
        stopNodeRedLiveWs()
        stopMjpegStream()
    }
}
