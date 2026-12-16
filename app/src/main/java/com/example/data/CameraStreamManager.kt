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

class CameraStreamManager(
    private val okHttpClient: OkHttpClient,
    private val nodeRedClient: NodeRedApiClient,
) {
    private var directWs: WebSocket? = null
    private var directReconnectJob: Job? = null
    private var nodeRedWs: WebSocket? = null
    private var mjpegJob: Job? = null

    fun startDirectCameraStream(
        scope: CoroutineScope,
        wsUrl: String,
        onConnectedChange: (Boolean) -> Unit,
        onError: (String?) -> Unit,
        onPayload: (String) -> Unit,
    ) {
        stopDirectCameraStream()
        val trimmed = wsUrl.trim()
        if (trimmed.isEmpty()) return

        var disposed = false

        fun connect() {
            if (disposed) return
            directReconnectJob?.cancel()
            try {
                val request = Request.Builder().url(trimmed).build()
                directWs = okHttpClient.newWebSocket(request, object : WebSocketListener() {
                    override fun onOpen(webSocket: WebSocket, response: Response) {
                        if (disposed) {
                            webSocket.close(1000, null)
                            return
                        }
                        onConnectedChange(true)
                        onError(null)
                    }

                    override fun onMessage(webSocket: WebSocket, text: String) {
                        if (!disposed) onPayload(text)
                    }

                    override fun onMessage(webSocket: WebSocket, bytes: ByteString) {
                        if (!disposed) onPayload(bytes.utf8())
                    }

                    override fun onClosing(webSocket: WebSocket, code: Int, reason: String) {
                        webSocket.close(code, reason)
                    }

                    override fun onClosed(webSocket: WebSocket, code: Int, reason: String) {
                        if (disposed) return
                        onConnectedChange(false)
                        directReconnectJob = scope.launch {
                            delay(5000)
                            if (isActive && !disposed) connect()
                        }
                    }

                    override fun onFailure(webSocket: WebSocket, t: Throwable, response: Response?) {
                        if (disposed) return
                        onConnectedChange(false)
                        onError("Tidak dapat terhubung ke kamera. Pastikan berada di Wi-Fi yang sama.")
                        directReconnectJob = scope.launch {
                            delay(5000)
                            if (isActive && !disposed) connect()
                        }
                    }
                })
            } catch (_: Exception) {
                onConnectedChange(false)
                onError("Alamat koneksi kamera tidak valid.")
            }
        }

        connect()
    }

    fun stopDirectCameraStream() {
        directReconnectJob?.cancel()
        directReconnectJob = null
        directWs?.close(1000, "Stopped")
        directWs = null
    }

    fun startNodeRedLiveWs(
        wsUrl: String?,
        onConnectedChange: (Boolean) -> Unit,
        onMessageJson: (JSONObject) -> Unit,
    ) {
        stopNodeRedLiveWs()
        if (wsUrl.isNullOrBlank()) {
            onConnectedChange(false)
            return
        }
        try {
            val request = Request.Builder().url(wsUrl).build()
            nodeRedWs = okHttpClient.newWebSocket(request, object : WebSocketListener() {
                override fun onOpen(webSocket: WebSocket, response: Response) {
                    onConnectedChange(true)
                }

                override fun onMessage(webSocket: WebSocket, text: String) {
                    try {
                        onMessageJson(JSONObject(text))
                    } catch (_: Exception) {
                        // ignore malformed message
                    }
                }

                override fun onClosed(webSocket: WebSocket, code: Int, reason: String) {
                    onConnectedChange(false)
                }

                override fun onFailure(webSocket: WebSocket, t: Throwable, response: Response?) {
                    onConnectedChange(false)
                }
            })
        } catch (_: Exception) {
            onConnectedChange(false)
        }
    }

    fun stopNodeRedLiveWs() {
        nodeRedWs?.close(1000, "Stopped")
        nodeRedWs = null
    }

    fun startMjpegStream(
        scope: CoroutineScope,
        mjpegUrl: String,
        onFrameBytes: (ByteArray) -> Unit,
        onStatus: (loaded: Boolean, error: Boolean) -> Unit,
    ) {
        stopMjpegStream()
        val trimmed = mjpegUrl.trim()
        if (trimmed.isEmpty()) {
            onStatus(false, false)
            return
        }
        mjpegJob = scope.launch(Dispatchers.IO) {
            val mjpegClient = okHttpClient.newBuilder()
                .readTimeout(15, TimeUnit.SECONDS)
                .build()
            try {
                val req = Request.Builder().url(trimmed).build()
                mjpegClient.newCall(req).execute().use { res ->
                    if (!res.isSuccessful) {
                        onStatus(false, true)
                        return@launch
                    }
                    val body = res.body ?: run {
                        onStatus(false, true)
                        return@launch
                    }
                    val input = BufferedInputStream(body.byteStream(), 16 * 1024)
                    val buffer = ByteArrayOutputStream()
                    var prevByte = -1
                    var inJpeg = false
                    var reportedLoaded = false
                    while (isActive) {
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
                                if (jpeg.size > 128) {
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
                if (isActive) onStatus(false, true)
            }
        }
    }

    fun stopMjpegStream() {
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
                    ws.cancel()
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
                    ws?.cancel()
                    null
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
