package com.example.data

import com.example.model.AlertItem
import com.example.model.BatchStatus
import com.example.model.CameraConfig
import com.example.model.CountingLine
import com.example.model.DailyTrendItem
import com.example.model.DashboardPayload
import com.example.model.DetectedBox
import com.example.model.DetectionSnapshot
import com.example.model.DiscoveredCameraClient
import com.example.model.DocBatch
import com.example.model.UserProfile
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull
import okhttp3.HttpUrl.Companion.toHttpUrlOrNull
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody.Companion.toRequestBody
import org.json.JSONArray
import org.json.JSONObject
import java.net.Inet4Address
import java.net.NetworkInterface
import java.util.concurrent.TimeUnit

class NodeRedApiClient(
    val okHttpClient: OkHttpClient = OkHttpClient.Builder()
        .connectTimeout(5, TimeUnit.SECONDS)
        .readTimeout(10, TimeUnit.SECONDS)
        .writeTimeout(10, TimeUnit.SECONDS)
        .build(),
) {
    private val jsonMediaType = "application/json; charset=utf-8".toMediaType()

    fun normalizeUrl(raw: String): String {
        val trimmed = raw.trim().trimEnd('/')
        if (trimmed.isEmpty()) return ""
        return if (trimmed.startsWith("http://", ignoreCase = true) ||
            trimmed.startsWith("https://", ignoreCase = true)
        ) {
            trimmed
        } else {
            "http://$trimmed"
        }
    }

    fun getLiveWsUrl(nodeRedUrl: String, token: String): String? {
        val base = normalizeUrl(nodeRedUrl)
        if (base.isEmpty() || token.isBlank()) return null
        val wsBase = when {
            base.startsWith("https://", ignoreCase = true) -> "wss://" + base.removePrefix("https://")
            base.startsWith("http://", ignoreCase = true) -> "ws://" + base.removePrefix("http://")
            else -> "ws://$base"
        }
        val encoded = java.net.URLEncoder.encode(token, "UTF-8")
        return "$wsBase/ws/live?token=$encoded"
    }

    suspend fun testHealth(rawUrl: String, timeoutMs: Long = 2000L): Boolean = withContext(Dispatchers.IO) {
        val base = normalizeUrl(rawUrl)
        val httpUrl = "$base/api/health".toHttpUrlOrNull() ?: return@withContext false
        val client = okHttpClient.newBuilder()
            .connectTimeout(timeoutMs, TimeUnit.MILLISECONDS)
            .readTimeout(timeoutMs, TimeUnit.MILLISECONDS)
            .build()
        try {
            val req = Request.Builder().url(httpUrl).get().build()
            client.newCall(req).execute().use { res ->
                if (!res.isSuccessful) return@withContext false
                val body = res.body?.string().orEmpty()
                val json = JSONObject(body)
                json.optBoolean("ok", false) && json.optString("backend") == "nodered"
            }
        } catch (_: Exception) {
            false
        }
    }

    suspend fun scanNodeRedServers(savedUrl: String): List<String> = coroutineScope {
        val candidates = linkedSetOf<String>()
        if (savedUrl.isNotBlank()) candidates.add(normalizeUrl(savedUrl))
        candidates.add("http://192.168.42.1:1880")
        candidates.add("http://recamera.local:1880")
        candidates.add("http://127.0.0.1:1880")
        candidates.add("http://localhost:1880")

        // Also probe gateway .1 on any active local IPv4 Wi-Fi/LAN subnet
        getLocalIpv4Subnets().forEach { prefix ->
            candidates.add("http://$prefix.1:1880")
        }

        candidates.map { url ->
            async {
                val ok = withTimeoutOrNull(2500L) { testHealth(url, 1800L) } == true
                if (ok) url else null
            }
        }.awaitAll().filterNotNull()
    }

    fun getLocalIpv4Subnets(): List<String> {
        val prefixes = linkedSetOf<String>()
        try {
            val interfaces = NetworkInterface.getNetworkInterfaces() ?: return emptyList()
            for (intf in interfaces) {
                if (!intf.isUp || intf.isLoopback) continue
                for (addr in intf.inetAddresses) {
                    if (addr is Inet4Address && !addr.isLoopbackAddress) {
                        val host = addr.hostAddress ?: continue
                        val parts = host.split(".")
                        if (parts.size == 4) {
                            prefixes.add("${parts[0]}.${parts[1]}.${parts[2]}")
                        }
                    }
                }
            }
        } catch (_: Exception) {
            // ignore
        }
        return prefixes.toList()
    }

    private suspend fun executeJson(
        baseUrl: String,
        path: String,
        method: String,
        body: JSONObject? = null,
        token: String? = null,
    ): String = withContext(Dispatchers.IO) {
        val base = normalizeUrl(baseUrl)
        val httpUrl = "$base$path".toHttpUrlOrNull()
            ?: throw IllegalArgumentException("Alamat server Node-RED tidak valid.")
        val builder = Request.Builder().url(httpUrl)
        if (!token.isNullOrBlank()) {
            builder.header("Authorization", "Bearer $token")
        }
        val reqBody = body?.toString()?.toRequestBody(jsonMediaType)
        when (method.uppercase()) {
            "GET" -> builder.get()
            "DELETE" -> if (reqBody != null) builder.delete(reqBody) else builder.delete()
            "PUT" -> builder.put(reqBody ?: "{}".toRequestBody(jsonMediaType))
            "PATCH" -> builder.patch(reqBody ?: "{}".toRequestBody(jsonMediaType))
            "POST" -> builder.post(reqBody ?: "{}".toRequestBody(jsonMediaType))
            else -> builder.method(method.uppercase(), reqBody)
        }
        okHttpClient.newCall(builder.build()).execute().use { res ->
            val text = res.body?.string().orEmpty()
            if (res.code == 401) throw UnauthorizedException()
            if (!res.isSuccessful) {
                val msg = try {
                    JSONObject(text).optString("error").ifBlank { "Permintaan gagal (${res.code})" }
                } catch (_: Exception) {
                    "Permintaan gagal (${res.code})"
                }
                throw IllegalStateException(msg)
            }
            text
        }
    }

    suspend fun authStatus(baseUrl: String): Boolean {
        val text = executeJson(baseUrl, "/api/auth/status", "GET")
        return JSONObject(text).optBoolean("hasUsers", false)
    }

    suspend fun login(baseUrl: String, email: String, password: String): Pair<String, UserProfile> {
        val payload = JSONObject().put("email", email).put("password", password)
        val obj = JSONObject(executeJson(baseUrl, "/api/auth/login", "POST", payload))
        val u = obj.getJSONObject("user")
        return obj.getString("token") to UserProfile(
            id = u.getInt("id"),
            email = u.getString("email"),
            name = u.getString("name"),
            role = u.optString("role", "operator"),
        )
    }

    suspend fun register(baseUrl: String, name: String, email: String, password: String): Pair<String, UserProfile> {
        val payload = JSONObject().put("name", name).put("email", email).put("password", password)
        val obj = JSONObject(executeJson(baseUrl, "/api/auth/register", "POST", payload))
        val u = obj.getJSONObject("user")
        return obj.getString("token") to UserProfile(
            id = u.getInt("id"),
            email = u.getString("email"),
            name = u.getString("name"),
            role = u.optString("role", "operator"),
        )
    }

    suspend fun logout(baseUrl: String, token: String) {
        try {
            executeJson(baseUrl, "/api/auth/logout", "POST", token = token)
        } catch (_: Exception) {
            // ignore
        }
    }

    suspend fun me(baseUrl: String, token: String): UserProfile {
        val obj = JSONObject(executeJson(baseUrl, "/api/auth/me", "GET", token = token))
        val u = obj.getJSONObject("user")
        return UserProfile(
            id = u.getInt("id"),
            email = u.getString("email"),
            name = u.getString("name"),
            role = u.optString("role", "operator"),
        )
    }

    suspend fun getDashboard(baseUrl: String, token: String): DashboardPayload {
        val obj = JSONObject(executeJson(baseUrl, "/api/dashboard", "GET", token = token))
        val cfg = LocalStoreEngine.parseCameraConfig(obj.getJSONObject("cameraConfig"))
        val activeBatch = if (obj.isNull("activeBatch")) null else LocalStoreEngine.parseDocBatch(obj.getJSONObject("activeBatch"))
        val latestSnap = if (obj.isNull("latestSnapshot")) null else LocalStoreEngine.parseSnapshot(obj.getJSONObject("latestSnapshot"))

        val trendArr = obj.optJSONArray("dailyTrend") ?: JSONArray()
        val trend = (0 until trendArr.length()).mapNotNull { idx ->
            val d = trendArr.optJSONObject(idx) ?: return@mapNotNull null
            DailyTrendItem(
                date = d.optString("date"),
                label = d.optString("label"),
                total = d.optInt("total"),
                batches = d.optInt("batches"),
                samples = d.optInt("samples"),
            )
        }

        val snapsArr = obj.optJSONArray("recentSnapshots") ?: JSONArray()
        val recentSnaps = (0 until snapsArr.length()).mapNotNull { idx ->
            snapsArr.optJSONObject(idx)?.let { LocalStoreEngine.parseSnapshot(it) }
        }

        val alertsArr = obj.optJSONArray("alerts") ?: JSONArray()
        val alerts = (0 until alertsArr.length()).mapNotNull { idx ->
            alertsArr.optJSONObject(idx)?.let { LocalStoreEngine.parseAlert(it) }
        }

        return DashboardPayload(
            cameraConfig = cfg,
            activeBatch = activeBatch,
            latestSnapshot = latestSnap,
            batchesCount = obj.optInt("batchesCount", 0),
            todayTotalCounted = obj.optInt("todayTotalCounted", 0),
            dailyTrend = trend,
            recentSnapshots = recentSnaps,
            alerts = alerts,
            unreadAlertsCount = obj.optInt("unreadAlertsCount", 0),
        )
    }

    suspend fun getBatches(baseUrl: String, token: String): List<DocBatch> {
        val arr = JSONArray(executeJson(baseUrl, "/api/batches", "GET", token = token))
        return (0 until arr.length()).mapNotNull { idx ->
            arr.optJSONObject(idx)?.let { LocalStoreEngine.parseDocBatch(it) }
        }
    }

    suspend fun createBatch(
        baseUrl: String,
        token: String,
        batchCode: String,
        hatcherySource: String,
        strain: String,
        targetCount: Int,
    ): DocBatch {
        val body = JSONObject()
            .put("batchCode", batchCode)
            .put("hatcherySource", hatcherySource)
            .put("strain", strain)
            .put("targetCount", targetCount)
            .put("activate", true)
        val obj = JSONObject(executeJson(baseUrl, "/api/batches", "POST", body, token))
        return LocalStoreEngine.parseDocBatch(obj)
    }

    suspend fun updateBatchStatus(baseUrl: String, token: String, id: Int, status: BatchStatus) {
        val body = JSONObject().put("status", status.wireValue)
        executeJson(baseUrl, "/api/batches/$id", "PATCH", body, token)
    }

    suspend fun deleteBatch(baseUrl: String, token: String, id: Int) {
        executeJson(baseUrl, "/api/batches/$id", "DELETE", token = token)
    }

    suspend fun resetBatchCounter(baseUrl: String, token: String, id: Int) {
        val body = JSONObject().put("countedTotal", 0)
        executeJson(baseUrl, "/api/batches/$id", "PATCH", body, token)
    }

    suspend fun getSnapshots(baseUrl: String, token: String, limit: Int = 100): List<DetectionSnapshot> {
        val arr = JSONArray(executeJson(baseUrl, "/api/snapshots?limit=$limit", "GET", token = token))
        return (0 until arr.length()).mapNotNull { idx ->
            arr.optJSONObject(idx)?.let { LocalStoreEngine.parseSnapshot(it) }
        }
    }

    suspend fun saveSnapshot(
        baseUrl: String,
        token: String,
        boxes: List<DetectedBox>,
        lines: List<CountingLine>,
        crossedDelta: Int,
        inferenceMs: Double,
        fps: Double,
        source: String,
    ) {
        val boxesArr = JSONArray().apply {
            boxes.forEach { b ->
                put(JSONObject().apply {
                    put("x", b.x)
                    put("y", b.y)
                    put("w", b.w)
                    put("h", b.h)
                    put("conf", b.conf)
                    put("label", b.label)
                    if (b.trackId != null) put("trackId", b.trackId)
                    put("pastLine", b.pastLine)
                })
            }
        }
        val linesArr = JSONArray().apply {
            lines.forEach { l ->
                put(JSONObject().put("x1", l.x1).put("y1", l.y1).put("x2", l.x2).put("y2", l.y2))
            }
        }
        val body = JSONObject()
            .put("boxes", boxesArr)
            .put("lines", linesArr)
            .put("coordFormat", "topleft")
            .put("width", 1)
            .put("height", 1)
            .put("crossedDelta", crossedDelta)
            .put("inferenceMs", inferenceMs)
            .put("fps", fps)
            .put("source", source)
        executeJson(baseUrl, "/api/snapshots", "POST", body, token)
    }

    suspend fun updateCameraConfig(baseUrl: String, token: String, config: CameraConfig): CameraConfig {
        val body = JSONObject()
            .put("name", config.name)
            .put("wsUrl", config.wsUrl)
            .put("mjpegUrl", config.mjpegUrl)
            .put("modelName", config.modelName)
            .put("coordFormat", config.coordFormat.wireValue)
            .put("confidenceThreshold", config.confidenceThreshold)
            .put("targetBoxCapacity", config.targetBoxCapacity)
            .put("lineOrientation", config.lineOrientation.wireValue)
            .put("linePosition", config.linePosition)
            .put("lineDirection", config.lineDirection.wireValue)
        val obj = JSONObject(executeJson(baseUrl, "/api/camera", "PUT", body, token))
        return LocalStoreEngine.parseCameraConfig(obj)
    }

    suspend fun scanCameras(baseUrl: String, token: String): List<DiscoveredCameraClient> {
        val obj = JSONObject(executeJson(baseUrl, "/api/camera/scan", "POST", token = token))
        val arr = obj.optJSONArray("devices") ?: return emptyList()
        return (0 until arr.length()).mapNotNull { idx ->
            val d = arr.optJSONObject(idx) ?: return@mapNotNull null
            val portsArr = d.optJSONArray("openPorts") ?: JSONArray()
            val ports = (0 until portsArr.length()).map { portsArr.optInt(it) }
            DiscoveredCameraClient(
                deviceId = d.optString("deviceId"),
                ip = d.optString("ip"),
                name = d.optString("name"),
                mode = d.optString("mode", "lan"),
                wsUrl = d.optString("wsUrl"),
                mjpegUrl = d.optString("mjpegUrl"),
                openPorts = ports,
                signalNote = d.optString("signalNote"),
            )
        }
    }

    suspend fun pairCamera(baseUrl: String, token: String, deviceId: String): CameraConfig {
        val body = JSONObject().put("deviceId", deviceId)
        val obj = JSONObject(executeJson(baseUrl, "/api/camera/pair", "POST", body, token))
        return LocalStoreEngine.parseCameraConfig(obj)
    }

    suspend fun markAllAlertsRead(baseUrl: String, token: String) {
        executeJson(baseUrl, "/api/alerts/read-all", "PATCH", token = token)
    }

    suspend fun exportCsv(baseUrl: String, token: String): String =
        executeJson(baseUrl, "/api/snapshots/export", "GET", token = token)

    suspend fun analyzeAi(
        baseUrl: String,
        token: String,
        question: String,
        liveTotalCount: Int?,
        liveInZoneCount: Int?,
        liveAvgConf: Double?,
        liveFps: Double?,
        frameBase64: String?,
    ): String {
        val liveCounts = if (liveTotalCount != null) {
            JSONObject()
                .put("totalCount", liveTotalCount)
                .put("inZoneCount", liveInZoneCount ?: 0)
                .put("avgConfidence", liveAvgConf ?: 0.0)
                .put("fps", liveFps ?: 0.0)
        } else {
            JSONObject.NULL
        }
        val body = JSONObject()
            .put("question", question)
            .put("liveCounts", liveCounts)
            .put("frameBase64", frameBase64 ?: JSONObject.NULL)
        val obj = JSONObject(executeJson(baseUrl, "/api/ai/analyze", "POST", body, token))
        return obj.optString("analysis", "Tidak ada respons analisis.")
    }
}
