package com.example.viewmodel

import android.app.Application
import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.util.Base64
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import com.example.data.AiRepository
import com.example.data.CameraStreamManager
import com.example.data.ChickSightAiRepository
import com.example.data.LocalStoreEngine
import com.example.data.NodeRedApiClient
import com.example.data.UnauthorizedException
import com.example.model.AlertItem
import com.example.model.BackendMode
import com.example.model.BatchStatus
import com.example.model.CameraConfig
import com.example.model.ChatMessage
import com.example.model.CoordFormat
import com.example.model.DashboardPayload
import com.example.model.DetectedBox
import com.example.model.DetectionSnapshot
import com.example.model.DiscoveredCameraClient
import com.example.model.DocBatch
import com.example.model.LineDirection
import com.example.model.LineOrientation
import com.example.model.LiveDetectionState
import com.example.model.NavSection
import com.example.model.UserProfile
import com.example.tracker.ChuteObjectTracker
import com.example.tracker.YoloParser
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import kotlin.math.max

data class ChickSightUiState(
    val isBooting: Boolean = true,
    val darkMode: Boolean = false,
    val user: UserProfile? = null,
    val token: String? = null,
    val hasUsers: Boolean? = null,
    val backendMode: BackendMode = BackendMode.LOCAL,
    val nodeRedUrl: String = "",
    val activeSection: NavSection = NavSection.OVERVIEW,
    val searchQuery: String = "",
    val dashboard: DashboardPayload? = null,
    val batches: List<DocBatch> = emptyList(),
    val snapshots: List<DetectionSnapshot> = emptyList(),
    val loadingData: Boolean = false,
    val loadError: String? = null,
    val liveFrame: LiveDetectionState? = null,
    val liveBitmap: ImageBitmap? = null,
    val mjpegBitmap: ImageBitmap? = null,
    val mjpegLoaded: Boolean = false,
    val mjpegError: Boolean = false,
    val sessionCrossedCount: Int = 0,
    val wsConnected: Boolean = false,
    val directWsConnected: Boolean = false,
    val directWsError: String? = null,
    val savingSnapshot: Boolean = false,
    // Auth & server setup UI
    val authSubmitting: Boolean = false,
    val authError: String? = null,
    val scanningServers: Boolean = false,
    val connectingServer: Boolean = false,
    val foundServers: List<String> = emptyList(),
    val serverError: String? = null,
    // Camera discovery & pairing
    val scanningCameras: Boolean = false,
    val hasScannedCameras: Boolean = false,
    val discoveredCameras: List<DiscoveredCameraClient> = emptyList(),
    val pairingCameraId: String? = null,
    val cameraStatusMsg: String? = null,
    val cameraErrorMsg: String? = null,
    // AI Inspector chat
    val aiChatOpen: Boolean = false,
    val aiMessages: List<ChatMessage> = emptyList(),
    val aiLoading: Boolean = false,
    val aiError: String? = null,
    val aiIncludeFrame: Boolean = true,
)

class ChickSightViewModel(application: Application) : AndroidViewModel(application) {

    private val prefs = application.getSharedPreferences("chicksight_prefs", Context.MODE_PRIVATE)
    private val localStore = LocalStoreEngine(application)
    private val nodeRedClient = NodeRedApiClient()
    private val streamManager = CameraStreamManager(nodeRedClient.okHttpClient, nodeRedClient)
    private val aiRepository: AiRepository = ChickSightAiRepository(nodeRedClient)
    private val tracker = ChuteObjectTracker()

    private val _uiState = MutableStateFlow(ChickSightUiState(darkMode = prefs.getBoolean(KEY_DARK_MODE, false)))
    val uiState: StateFlow<ChickSightUiState> = _uiState.asStateFlow()

    private var currentBatchId: Int? = null
    private var currentLineKey: String = ""
    private var pendingCrossedDelta: Int = 0
    private var lastAutoSyncMs: Long = 0L
    private var lastWsUrl: String = ""
    private var lastMjpegUrl: String = ""

    init {
        bootSession()
    }

    private fun bootSession() {
        viewModelScope.launch {
            try {
                val savedToken = prefs.getString(KEY_AUTH_TOKEN, null)
                val savedModeStr = prefs.getString(KEY_BACKEND_MODE, "local")
                val savedNodeRed = prefs.getString(KEY_NODERED_URL, "").orEmpty()

                var mode = if (savedModeStr == "nodered") BackendMode.NODERED else BackendMode.LOCAL
                var url = savedNodeRed

                if (mode == BackendMode.NODERED && url.isNotBlank()) {
                    val reachable = nodeRedClient.testHealth(url, 1500L)
                    if (!reachable) {
                        val scanned = nodeRedClient.scanNodeRedServers(url)
                        if (scanned.isNotEmpty()) {
                            url = scanned.first()
                            prefs.edit().putString(KEY_NODERED_URL, url).apply()
                        } else {
                            mode = BackendMode.LOCAL
                            url = ""
                        }
                    }
                } else {
                    val auto = nodeRedClient.scanNodeRedServers("")
                    if (auto.isNotEmpty() && savedToken == null) {
                        mode = BackendMode.NODERED
                        url = auto.first()
                        prefs.edit().putString(KEY_NODERED_URL, url).apply()
                    }
                }

                val hasUsers = try {
                    if (mode == BackendMode.NODERED) {
                        nodeRedClient.authStatus(url)
                    } else {
                        withContext(Dispatchers.IO) { localStore.hasUsers() }
                    }
                } catch (_: Exception) {
                    if (mode == BackendMode.LOCAL) false else null
                }

                _uiState.update {
                    it.copy(
                        backendMode = mode,
                        nodeRedUrl = url,
                        hasUsers = hasUsers,
                    )
                }

                if (!savedToken.isNullOrBlank()) {
                    try {
                        val profile = if (mode == BackendMode.NODERED) {
                            nodeRedClient.me(url, savedToken)
                        } else {
                            withContext(Dispatchers.IO) { localStore.me(savedToken) }
                        }
                        _uiState.update {
                            it.copy(
                                token = savedToken,
                                user = profile,
                                hasUsers = true,
                            )
                        }
                        refreshAllData()
                    } catch (_: UnauthorizedException) {
                        clearSavedAuth()
                    } catch (_: Exception) {
                        clearSavedAuth()
                    }
                }
            } finally {
                _uiState.update { it.copy(isBooting = false) }
            }
        }
    }

    private fun saveAuth(token: String, mode: BackendMode, nodeRedUrl: String) {
        prefs.edit()
            .putString(KEY_AUTH_TOKEN, token)
            .putString(KEY_BACKEND_MODE, if (mode == BackendMode.NODERED) "nodered" else "local")
            .putString(KEY_NODERED_URL, nodeRedUrl)
            .apply()
    }

    private fun clearSavedAuth() {
        prefs.edit().remove(KEY_AUTH_TOKEN).apply()
        _uiState.update { it.copy(token = null, user = null, dashboard = null, batches = emptyList(), snapshots = emptyList()) }
        streamManager.release()
    }

    fun setDarkMode(dark: Boolean) {
        prefs.edit().putBoolean(KEY_DARK_MODE, dark).apply()
        _uiState.update { it.copy(darkMode = dark) }
    }

    fun setActiveSection(section: NavSection) {
        _uiState.update { it.copy(activeSection = section) }
    }

    fun setSearchQuery(query: String) {
        _uiState.update { it.copy(searchQuery = query) }
    }

    fun login(email: String, password: String) {
        viewModelScope.launch {
            _uiState.update { it.copy(authSubmitting = true, authError = null) }
            try {
                val state = _uiState.value
                val (token, user) = if (state.backendMode == BackendMode.NODERED) {
                    nodeRedClient.login(state.nodeRedUrl, email, password)
                } else {
                    withContext(Dispatchers.IO) { localStore.login(email, password) }
                }
                saveAuth(token, state.backendMode, state.nodeRedUrl)
                _uiState.update {
                    it.copy(token = token, user = user, hasUsers = true, authSubmitting = false)
                }
                refreshAllData()
                connectNodeRedLiveWs()
            } catch (e: Exception) {
                _uiState.update { it.copy(authSubmitting = false, authError = e.message ?: "Login gagal") }
            }
        }
    }

    fun register(name: String, email: String, password: String) {
        viewModelScope.launch {
            _uiState.update { it.copy(authSubmitting = true, authError = null) }
            try {
                val state = _uiState.value
                val (token, user) = if (state.backendMode == BackendMode.NODERED) {
                    nodeRedClient.register(state.nodeRedUrl, name, email, password)
                } else {
                    withContext(Dispatchers.IO) { localStore.register(name, email, password) }
                }
                saveAuth(token, state.backendMode, state.nodeRedUrl)
                _uiState.update {
                    it.copy(token = token, user = user, hasUsers = true, authSubmitting = false)
                }
                refreshAllData()
                connectNodeRedLiveWs()
            } catch (e: Exception) {
                _uiState.update { it.copy(authSubmitting = false, authError = e.message ?: "Registrasi gagal") }
            }
        }
    }

    fun logout() {
        viewModelScope.launch {
            val state = _uiState.value
            val token = state.token
            if (!token.isNullOrBlank()) {
                try {
                    if (state.backendMode == BackendMode.NODERED) {
                        nodeRedClient.logout(state.nodeRedUrl, token)
                    } else {
                        withContext(Dispatchers.IO) { localStore.logout(token) }
                    }
                } catch (_: Exception) {
                    // ignore
                }
            }
            lastWsUrl = ""
            lastMjpegUrl = ""
            clearSavedAuth()
        }
    }

    fun clearAuthError() {
        _uiState.update { it.copy(authError = null) }
    }

    fun scanNodeRedServers() {
        viewModelScope.launch {
            _uiState.update { it.copy(scanningServers = true, serverError = null) }
            try {
                val found = nodeRedClient.scanNodeRedServers(_uiState.value.nodeRedUrl)
                _uiState.update {
                    it.copy(
                        scanningServers = false,
                        foundServers = found,
                        serverError = if (found.isEmpty()) {
                            "Server Node-RED (:1880) belum ditemukan otomatis. Masukkan alamat IP secara manual."
                        } else null,
                    )
                }
            } catch (_: Exception) {
                _uiState.update {
                    it.copy(scanningServers = false, serverError = "Gagal memindai server Node-RED.")
                }
            }
        }
    }

    fun connectNodeRed(rawUrl: String, onSuccess: () -> Unit = {}) {
        viewModelScope.launch {
            val normalized = nodeRedClient.normalizeUrl(rawUrl)
            if (normalized.isEmpty()) return@launch
            _uiState.update { it.copy(connectingServer = true, serverError = null) }
            val ok = nodeRedClient.testHealth(normalized, 5000L)
            if (!ok) {
                _uiState.update {
                    it.copy(
                        connectingServer = false,
                        serverError = "Tidak dapat terhubung ke server tersebut. Pastikan Node-RED aktif di port 1880.",
                    )
                }
                return@launch
            }
            prefs.edit()
                .putString(KEY_NODERED_URL, normalized)
                .putString(KEY_BACKEND_MODE, "nodered")
                .remove(KEY_AUTH_TOKEN)
                .apply()

            val hasUsers = try {
                nodeRedClient.authStatus(normalized)
            } catch (_: Exception) {
                null
            }
            streamManager.release()
            lastWsUrl = ""
            lastMjpegUrl = ""
            _uiState.update {
                it.copy(
                    backendMode = BackendMode.NODERED,
                    nodeRedUrl = normalized,
                    token = null,
                    user = null,
                    hasUsers = hasUsers,
                    connectingServer = false,
                    serverError = null,
                    dashboard = null,
                )
            }
            onSuccess()
        }
    }

    fun disconnectNodeRed() {
        viewModelScope.launch {
            prefs.edit()
                .remove(KEY_NODERED_URL)
                .putString(KEY_BACKEND_MODE, "local")
                .remove(KEY_AUTH_TOKEN)
                .apply()
            streamManager.release()
            lastWsUrl = ""
            lastMjpegUrl = ""
            val hasUsers = withContext(Dispatchers.IO) { localStore.hasUsers() }
            _uiState.update {
                it.copy(
                    backendMode = BackendMode.LOCAL,
                    nodeRedUrl = "",
                    token = null,
                    user = null,
                    hasUsers = hasUsers,
                    dashboard = null,
                    wsConnected = false,
                )
            }
        }
    }

    fun refreshAllData() {
        val state = _uiState.value
        val token = state.token ?: return
        viewModelScope.launch {
            _uiState.update { it.copy(loadingData = it.dashboard == null, loadError = null) }
            try {
                val (dash, batches, snaps) = if (state.backendMode == BackendMode.NODERED) {
                    val d = nodeRedClient.getDashboard(state.nodeRedUrl, token)
                    val b = nodeRedClient.getBatches(state.nodeRedUrl, token)
                    val s = nodeRedClient.getSnapshots(state.nodeRedUrl, token, 100)
                    Triple(d, b, s)
                } else {
                    withContext(Dispatchers.IO) {
                        val d = localStore.getDashboard(token)
                        val b = localStore.getBatches(token)
                        val s = localStore.getSnapshots(token, 100)
                        Triple(d, b, s)
                    }
                }

                syncTrackerWithDashboard(dash)
                _uiState.update {
                    it.copy(
                        dashboard = dash,
                        batches = batches,
                        snapshots = snaps,
                        loadingData = false,
                    )
                }
                ensureCameraConnections(dash.cameraConfig)
            } catch (_: UnauthorizedException) {
                clearSavedAuth()
            } catch (e: Exception) {
                _uiState.update {
                    it.copy(
                        loadingData = false,
                        loadError = e.message ?: "Gagal memuat data",
                    )
                }
            }
        }
    }

    private fun syncTrackerWithDashboard(dash: DashboardPayload) {
        val cfg = dash.cameraConfig
        val nextLineKey = "${cfg.lineOrientation.wireValue}:${cfg.linePosition}:${cfg.lineDirection.wireValue}"
        val activeBatchId = dash.activeBatch?.id
        val batchCounted = dash.activeBatch?.countedTotal ?: 0

        if (currentBatchId != activeBatchId) {
            tracker.reset()
            currentBatchId = activeBatchId
            pendingCrossedDelta = 0
            currentLineKey = nextLineKey
            _uiState.update { it.copy(sessionCrossedCount = batchCounted) }
        } else {
            _uiState.update { it.copy(sessionCrossedCount = max(it.sessionCrossedCount, batchCounted)) }
            if (currentLineKey.isNotEmpty() && currentLineKey != nextLineKey) {
                tracker.reset()
            }
            currentLineKey = nextLineKey
        }
    }

    private fun connectNodeRedLiveWs() {
        val state = _uiState.value
        val token = state.token
        if (state.backendMode != BackendMode.NODERED || token.isNullOrBlank() || state.nodeRedUrl.isBlank()) {
            streamManager.stopNodeRedLiveWs()
            _uiState.update { it.copy(wsConnected = false) }
            return
        }
        val wsUrl = nodeRedClient.getLiveWsUrl(state.nodeRedUrl, token)
        streamManager.startNodeRedLiveWs(
            wsUrl = wsUrl,
            onConnectedChange = { connected -> _uiState.update { it.copy(wsConnected = connected) } },
            onMessageJson = { msg ->
                val userId = _uiState.value.user?.id
                val msgUserId = msg.optInt("userId", -1)
                if (msgUserId > 0 && userId != null && msgUserId != userId) return@startNodeRedLiveWs

                when (msg.optString("type")) {
                    "detection:frame" -> {
                        if (!_uiState.value.directWsConnected) {
                            val frameObj = msg.optJSONObject("frame") ?: return@startNodeRedLiveWs
                            val cfg = _uiState.value.dashboard?.cameraConfig ?: return@startNodeRedLiveWs
                            val parsed = YoloParser.parseRecameraPayload(
                                root = frameObj,
                                confidenceThreshold = cfg.confidenceThreshold,
                                coordFormat = cfg.coordFormat,
                            ) ?: return@startNodeRedLiveWs
                            applyParsedLiveFrame(parsed, source = msg.optString("source", "recamera_ws"))
                        }
                    }
                    "alert:new" -> {
                        val alertObj = msg.optJSONObject("alert") ?: return@startNodeRedLiveWs
                        val alert = LocalStoreEngine.parseAlert(alertObj)
                        _uiState.update { prev ->
                            val dash = prev.dashboard ?: return@update prev
                            prev.copy(
                                dashboard = dash.copy(
                                    alerts = (listOf(alert) + dash.alerts).take(20),
                                    unreadAlertsCount = dash.unreadAlertsCount + 1,
                                )
                            )
                        }
                    }
                }
            },
        )
    }

    private fun ensureCameraConnections(cfg: CameraConfig, forceReconnect: Boolean = false) {
        if (forceReconnect || cfg.wsUrl.trim() != lastWsUrl) {
            lastWsUrl = cfg.wsUrl.trim()
            if (lastWsUrl.isEmpty()) {
                streamManager.stopDirectCameraStream()
                _uiState.update { it.copy(directWsConnected = false, directWsError = null) }
            } else {
                streamManager.startDirectCameraStream(
                    scope = viewModelScope,
                    wsUrl = lastWsUrl,
                    onConnectedChange = { connected ->
                        _uiState.update { it.copy(directWsConnected = connected) }
                    },
                    onError = { err ->
                        _uiState.update { it.copy(directWsError = err) }
                    },
                    onPayload = { rawText ->
                        val activeCfg = _uiState.value.dashboard?.cameraConfig ?: return@startDirectCameraStream
                        val parsed = YoloParser.parseRecameraPayload(
                            rawJson = rawText,
                            confidenceThreshold = activeCfg.confidenceThreshold,
                            coordFormat = activeCfg.coordFormat,
                        ) ?: return@startDirectCameraStream
                        applyParsedLiveFrame(parsed, source = "recamera_ws")
                    },
                )
            }
        }

        if (forceReconnect || cfg.mjpegUrl.trim() != lastMjpegUrl) {
            lastMjpegUrl = cfg.mjpegUrl.trim()
            _uiState.update { it.copy(mjpegLoaded = false, mjpegError = false, mjpegBitmap = null) }
            if (lastMjpegUrl.isNotEmpty()) {
                streamManager.startMjpegStream(
                    scope = viewModelScope,
                    mjpegUrl = lastMjpegUrl,
                    onFrameBytes = { bytes ->
                        val bmp = BitmapFactory.decodeByteArray(bytes, 0, bytes.size)
                        if (bmp != null) {
                            _uiState.update { it.copy(mjpegBitmap = bmp.asImageBitmap(), mjpegLoaded = true, mjpegError = false) }
                        }
                    },
                    onStatus = { loaded, error ->
                        _uiState.update { it.copy(mjpegLoaded = loaded, mjpegError = error) }
                    },
                )
            } else {
                streamManager.stopMjpegStream()
            }
        }
    }

    private fun applyParsedLiveFrame(parsed: com.example.tracker.ParsedDetectionFrame, source: String) {
        val activeCfg = _uiState.value.dashboard?.cameraConfig ?: return
        val direction = YoloParser.normalizeLineDirection(activeCfg.lineDirection, activeCfg.lineOrientation)
        val configuredLine = YoloParser.configToCountingLine(activeCfg)
        val tracked = tracker.update(parsed.boxes, configuredLine, direction)

        if (tracked.newlyCrossed > 0) {
            pendingCrossedDelta += tracked.newlyCrossed
            _uiState.update { it.copy(sessionCrossedCount = it.sessionCrossedCount + tracked.newlyCrossed) }
        }

        val decodedBitmap = parsed.imageBase64?.let { decodeDataUriToImageBitmap(it) }

        val liveState = LiveDetectionState(
            boxes = tracked.boxes,
            lines = listOf(configuredLine),
            lineDirection = direction,
            nodeCounts = parsed.nodeCounts,
            totalCount = tracked.boxes.size,
            inZoneCount = tracked.inZoneCount,
            crossedDelta = tracked.newlyCrossed,
            avgConfidence = parsed.avgConfidence,
            inferenceMs = parsed.inferenceMs,
            fps = parsed.fps,
            imageBase64 = parsed.imageBase64,
            missingImage = parsed.missingImage,
            frameWidth = parsed.frameWidth,
            frameHeight = parsed.frameHeight,
            timestamp = parsed.timestamp,
            source = source,
        )

        _uiState.update {
            it.copy(
                liveFrame = liveState,
                liveBitmap = decodedBitmap ?: it.liveBitmap,
            )
        }

        val now = System.currentTimeMillis()
        val hasDelta = pendingCrossedDelta > 0
        val syncInterval = if (hasDelta) 3000L else 15000L
        if (now - lastAutoSyncMs >= syncInterval && (hasDelta || tracked.boxes.isNotEmpty())) {
            lastAutoSyncMs = now
            val deltaToSync = pendingCrossedDelta
            pendingCrossedDelta = 0
            syncSnapshotToBackend(
                boxes = tracked.boxes,
                lines = listOf(configuredLine),
                crossedDelta = deltaToSync,
                avgConfidence = parsed.avgConfidence,
                inferenceMs = parsed.inferenceMs,
                fps = parsed.fps,
                source = source,
            )
        }
    }

    private fun syncSnapshotToBackend(
        boxes: List<DetectedBox>,
        lines: List<com.example.model.CountingLine>,
        crossedDelta: Int,
        avgConfidence: Double,
        inferenceMs: Double,
        fps: Double,
        source: String,
    ) {
        val state = _uiState.value
        val token = state.token ?: return
        viewModelScope.launch {
            try {
                if (state.backendMode == BackendMode.NODERED) {
                    nodeRedClient.saveSnapshot(
                        baseUrl = state.nodeRedUrl,
                        token = token,
                        boxes = boxes,
                        lines = lines,
                        crossedDelta = crossedDelta,
                        inferenceMs = inferenceMs,
                        fps = fps,
                        source = source,
                    )
                } else {
                    withContext(Dispatchers.IO) {
                        localStore.saveSnapshot(
                            token = token,
                            boxes = boxes,
                            crossedDelta = crossedDelta,
                            avgConfidence = avgConfidence,
                            inferenceMs = inferenceMs,
                            fps = fps,
                            source = source,
                        )
                    }
                }
                refreshAllData()
            } catch (_: Exception) {
                pendingCrossedDelta += crossedDelta
            }
        }
    }

    fun saveManualSnapshot() {
        val frame = _uiState.value.liveFrame ?: return
        val state = _uiState.value
        val token = state.token ?: return
        viewModelScope.launch {
            _uiState.update { it.copy(savingSnapshot = true) }
            try {
                if (state.backendMode == BackendMode.NODERED) {
                    nodeRedClient.saveSnapshot(
                        baseUrl = state.nodeRedUrl,
                        token = token,
                        boxes = frame.boxes,
                        lines = frame.lines,
                        crossedDelta = 0,
                        inferenceMs = frame.inferenceMs,
                        fps = frame.fps,
                        source = "manual_snapshot",
                    )
                } else {
                    withContext(Dispatchers.IO) {
                        localStore.saveSnapshot(
                            token = token,
                            boxes = frame.boxes,
                            crossedDelta = 0,
                            avgConfidence = frame.avgConfidence,
                            inferenceMs = frame.inferenceMs,
                            fps = frame.fps,
                            source = "manual_snapshot",
                        )
                    }
                }
                refreshAllData()
            } finally {
                _uiState.update { it.copy(savingSnapshot = false) }
            }
        }
    }

    fun reconnectDirectWs() {
        val cfg = _uiState.value.dashboard?.cameraConfig ?: return
        ensureCameraConnections(cfg, forceReconnect = true)
    }

    fun scanCameras() {
        val state = _uiState.value
        val token = state.token ?: return
        viewModelScope.launch {
            _uiState.update { it.copy(scanningCameras = true, cameraErrorMsg = null) }
            try {
                val serverDevices = if (state.backendMode == BackendMode.NODERED) {
                    try {
                        nodeRedClient.scanCameras(state.nodeRedUrl, token)
                    } catch (_: Exception) {
                        emptyList()
                    }
                } else {
                    emptyList()
                }
                val directDevices = streamManager.probeCamera8090()
                val merged = serverDevices.toMutableList()
                for (d in directDevices) {
                    if (merged.none { it.ip == d.ip || it.wsUrl == d.wsUrl }) {
                        merged.add(d)
                    }
                }
                _uiState.update {
                    it.copy(
                        scanningCameras = false,
                        hasScannedCameras = true,
                        discoveredCameras = merged,
                    )
                }
            } catch (e: Exception) {
                _uiState.update {
                    it.copy(
                        scanningCameras = false,
                        hasScannedCameras = true,
                        cameraErrorMsg = e.message ?: "Gagal memindai kamera di sekitar",
                    )
                }
            }
        }
    }

    fun pairCamera(device: DiscoveredCameraClient) {
        val state = _uiState.value
        val token = state.token ?: return
        val currentCfg = state.dashboard?.cameraConfig ?: return
        viewModelScope.launch {
            _uiState.update { it.copy(pairingCameraId = device.deviceId, cameraStatusMsg = null, cameraErrorMsg = null) }
            try {
                val updated = if (device.deviceId.startsWith("android_") || state.backendMode == BackendMode.LOCAL) {
                    val targetCfg = currentCfg.copy(
                        name = device.name,
                        wsUrl = device.wsUrl,
                        mjpegUrl = device.mjpegUrl,
                        modelName = "Deteksi DOC Prosotan",
                        coordFormat = CoordFormat.CENTER,
                    )
                    saveCameraConfigInternal(targetCfg)
                } else {
                    nodeRedClient.pairCamera(state.nodeRedUrl, token, device.deviceId)
                }
                applyUpdatedCameraConfig(updated)
                ensureCameraConnections(updated, forceReconnect = true)
                _uiState.update {
                    it.copy(
                        pairingCameraId = null,
                        cameraStatusMsg = "Terhubung! Kamera \"${updated.name}\" siap menghitung anak ayam di prosotan.",
                    )
                }
            } catch (e: Exception) {
                _uiState.update {
                    it.copy(
                        pairingCameraId = null,
                        cameraErrorMsg = e.message ?: "Gagal menghubungkan kamera",
                    )
                }
            }
        }
    }

    fun saveManualCamera(name: String, wsUrl: String, mjpegUrl: String) {
        val currentCfg = _uiState.value.dashboard?.cameraConfig ?: return
        viewModelScope.launch {
            _uiState.update { it.copy(cameraStatusMsg = null, cameraErrorMsg = null) }
            try {
                val updated = saveCameraConfigInternal(
                    currentCfg.copy(
                        name = name.ifBlank { currentCfg.name },
                        wsUrl = wsUrl.trim(),
                        mjpegUrl = mjpegUrl.trim(),
                        modelName = "Deteksi DOC Prosotan",
                    )
                )
                applyUpdatedCameraConfig(updated)
                ensureCameraConnections(updated, forceReconnect = true)
                _uiState.update { it.copy(cameraStatusMsg = "Pengaturan alamat kamera berhasil disimpan.") }
            } catch (e: Exception) {
                _uiState.update { it.copy(cameraErrorMsg = e.message ?: "Gagal menyimpan pengaturan") }
            }
        }
    }

    fun saveCountingLine(orientation: LineOrientation, position: Double, direction: LineDirection, onDone: (String) -> Unit) {
        val currentCfg = _uiState.value.dashboard?.cameraConfig ?: return
        viewModelScope.launch {
            try {
                val updated = saveCameraConfigInternal(
                    currentCfg.copy(
                        lineOrientation = orientation,
                        linePosition = position,
                        lineDirection = direction,
                    )
                )
                applyUpdatedCameraConfig(updated)
                syncTrackerWithDashboard(_uiState.value.dashboard!!)
                onDone("Garis hitung & arah prosotan berhasil disimpan ke konfigurasi.")
            } catch (e: Exception) {
                _uiState.update { it.copy(cameraErrorMsg = e.message ?: "Gagal menyimpan garis hitung") }
            }
        }
    }

    fun saveThresholds(confidenceThreshold: Double, targetBoxCapacity: Int, onDone: (String) -> Unit) {
        val currentCfg = _uiState.value.dashboard?.cameraConfig ?: return
        viewModelScope.launch {
            try {
                val updated = saveCameraConfigInternal(
                    currentCfg.copy(
                        confidenceThreshold = confidenceThreshold,
                        targetBoxCapacity = targetBoxCapacity,
                    )
                )
                applyUpdatedCameraConfig(updated)
                onDone("Pengaturan hitungan dan target sesi prosotan berhasil disimpan.")
            } catch (e: Exception) {
                _uiState.update { it.copy(loadError = e.message ?: "Gagal menyimpan pengaturan") }
            }
        }
    }

    private suspend fun saveCameraConfigInternal(targetCfg: CameraConfig): CameraConfig {
        val state = _uiState.value
        val token = state.token ?: throw UnauthorizedException()
        return if (state.backendMode == BackendMode.NODERED) {
            nodeRedClient.updateCameraConfig(state.nodeRedUrl, token, targetCfg)
        } else {
            withContext(Dispatchers.IO) { localStore.updateCameraConfig(token, targetCfg) }
        }
    }

    private fun applyUpdatedCameraConfig(updated: CameraConfig) {
        _uiState.update { prev ->
            val dash = prev.dashboard ?: return@update prev
            prev.copy(dashboard = dash.copy(cameraConfig = updated))
        }
    }

    fun createBatch(batchCode: String, hatcherySource: String, strain: String, targetCount: Int) {
        val state = _uiState.value
        val token = state.token ?: return
        viewModelScope.launch {
            try {
                if (state.backendMode == BackendMode.NODERED) {
                    nodeRedClient.createBatch(state.nodeRedUrl, token, batchCode, hatcherySource, strain, targetCount)
                } else {
                    withContext(Dispatchers.IO) {
                        localStore.createBatch(token, batchCode, hatcherySource, strain, targetCount)
                    }
                }
                refreshAllData()
            } catch (e: Exception) {
                _uiState.update { it.copy(loadError = e.message ?: "Gagal membuat sesi baru") }
            }
        }
    }

    fun updateBatchStatus(id: Int, status: BatchStatus) {
        val state = _uiState.value
        val token = state.token ?: return
        viewModelScope.launch {
            try {
                if (state.backendMode == BackendMode.NODERED) {
                    nodeRedClient.updateBatchStatus(state.nodeRedUrl, token, id, status)
                } else {
                    withContext(Dispatchers.IO) { localStore.updateBatchStatus(token, id, status) }
                }
                refreshAllData()
            } catch (e: Exception) {
                _uiState.update { it.copy(loadError = e.message ?: "Gagal memperbarui status sesi") }
            }
        }
    }

    fun deleteBatch(id: Int) {
        val state = _uiState.value
        val token = state.token ?: return
        viewModelScope.launch {
            try {
                if (state.backendMode == BackendMode.NODERED) {
                    nodeRedClient.deleteBatch(state.nodeRedUrl, token, id)
                } else {
                    withContext(Dispatchers.IO) { localStore.deleteBatch(token, id) }
                }
                refreshAllData()
            } catch (e: Exception) {
                _uiState.update { it.copy(loadError = e.message ?: "Gagal menghapus sesi") }
            }
        }
    }

    fun markAllAlertsRead() {
        val state = _uiState.value
        val token = state.token ?: return
        viewModelScope.launch {
            try {
                if (state.backendMode == BackendMode.NODERED) {
                    nodeRedClient.markAllAlertsRead(state.nodeRedUrl, token)
                } else {
                    withContext(Dispatchers.IO) { localStore.markAllAlertsRead(token) }
                }
                _uiState.update { prev ->
                    val dash = prev.dashboard ?: return@update prev
                    prev.copy(
                        dashboard = dash.copy(
                            unreadAlertsCount = 0,
                            alerts = dash.alerts.map { it.copy(isRead = true) },
                        )
                    )
                }
            } catch (_: Exception) {
                // ignore
            }
        }
    }

    suspend fun buildCsvContent(): String? {
        val state = _uiState.value
        val token = state.token ?: return null
        return try {
            if (state.backendMode == BackendMode.NODERED) {
                nodeRedClient.exportCsv(state.nodeRedUrl, token)
            } else {
                withContext(Dispatchers.IO) { localStore.exportCsv(token) }
            }
        } catch (_: Exception) {
            null
        }
    }

    // AI Inspector Actions
    fun setAiChatOpen(open: Boolean) {
        _uiState.update { it.copy(aiChatOpen = open) }
    }

    fun toggleAiIncludeFrame() {
        _uiState.update { it.copy(aiIncludeFrame = !it.aiIncludeFrame) }
    }

    fun clearAiMessages() {
        _uiState.update { it.copy(aiMessages = emptyList(), aiError = null) }
    }

    fun sendAiQuestion(rawText: String) {
        val trimmed = rawText.trim()
        val state = _uiState.value
        if (trimmed.isEmpty() || state.aiLoading) return

        val timeFmt = SimpleDateFormat("HH:mm", Locale("id", "ID")).format(Date())
        val hasFrame = state.aiIncludeFrame && state.liveFrame?.imageBase64 != null
        val userMsg = ChatMessage(
            id = "${System.currentTimeMillis()}-u",
            isUser = true,
            text = trimmed,
            timestamp = timeFmt,
            attachedFrame = hasFrame,
        )

        _uiState.update {
            it.copy(
                aiMessages = it.aiMessages + userMsg,
                aiLoading = true,
                aiError = null,
            )
        }

        viewModelScope.launch {
            try {
                val res = aiRepository.analyzeChute(
                    question = trimmed,
                    backendMode = state.backendMode,
                    nodeRedUrl = state.nodeRedUrl,
                    token = state.token,
                    liveFrame = state.liveFrame,
                    activeBatch = state.dashboard?.activeBatch,
                    includeFrame = state.aiIncludeFrame,
                )
                val replyTime = SimpleDateFormat("HH:mm", Locale("id", "ID")).format(Date())
                val aiMsg = ChatMessage(
                    id = "${System.currentTimeMillis()}-a",
                    isUser = false,
                    text = res.text,
                    timestamp = replyTime,
                    isPlaceholderNotice = res.isPlaceholder,
                )
                _uiState.update {
                    it.copy(
                        aiMessages = it.aiMessages + aiMsg,
                        aiLoading = false,
                    )
                }
            } catch (e: Exception) {
                _uiState.update {
                    it.copy(
                        aiLoading = false,
                        aiError = e.message ?: "Gagal terhubung ke AI Assistant",
                    )
                }
            }
        }
    }

    private fun decodeDataUriToImageBitmap(dataUri: String): ImageBitmap? {
        return try {
            val base64Part = dataUri.substringAfter("base64,", dataUri)
            val bytes = Base64.decode(base64Part, Base64.DEFAULT)
            val bitmap: Bitmap? = BitmapFactory.decodeByteArray(bytes, 0, bytes.size)
            bitmap?.asImageBitmap()
        } catch (_: Exception) {
            null
        }
    }

    override fun onCleared() {
        super.onCleared()
        streamManager.release()
    }

    companion object {
        private const val KEY_AUTH_TOKEN = "chicksight_auth_token"
        private const val KEY_BACKEND_MODE = "chicksight_backend_mode"
        private const val KEY_NODERED_URL = "chicksight_nodered_url"
        private const val KEY_DARK_MODE = "chicksight_dark_mode"
    }
}
