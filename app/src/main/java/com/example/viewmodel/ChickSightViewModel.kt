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
import com.example.data.MqttClientEngine
import com.example.data.NodeRedApiClient
import com.example.data.StreamSettingsStore
import com.example.data.UnauthorizedException
import com.example.model.BackendMode
import com.example.model.BatchStatus
import com.example.model.BoxScaleMode
import com.example.model.CameraConfig
import com.example.model.ChatMessage
import com.example.model.CoordFormat
import com.example.model.CountingLine
import com.example.model.DashboardPayload
import com.example.model.DetectedBox
import com.example.model.DetectionSnapshot
import com.example.model.DiscoveredCameraClient
import com.example.model.DocBatch
import com.example.model.LineDirection
import com.example.model.LineOrientation
import com.example.model.LiveDetectionState
import com.example.model.MqttConnectionStatus
import com.example.model.MqttStatusState
import com.example.model.NavSection
import com.example.model.RtspPlaybackStatus
import com.example.model.RtspStatusState
import com.example.model.StreamSettings
import com.example.model.StreamSourceMode
import com.example.model.UserProfile
import com.example.tracker.ChuteObjectTracker
import com.example.tracker.ParsedDetectionFrame
import com.example.tracker.TimestampBoxSyncBuffer
import com.example.tracker.YoloParser
import com.example.util.ChickSightLogger
import com.example.util.DateTimeCompat
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.util.concurrent.atomic.AtomicLong
import kotlin.math.max
import kotlin.math.roundToInt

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
    val streamSettings: StreamSettings = StreamSettings(),
    val mqttStatus: MqttStatusState = MqttStatusState(),
    val rtspStatus: RtspStatusState = RtspStatusState(),
    val rtspReloadNonce: Long = 0L,
    val clockSkewMs: Long = 0L,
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
    private val streamSettingsStore = StreamSettingsStore(application)
    private val localStore = LocalStoreEngine(application)
    private val nodeRedClient = NodeRedApiClient()
    private val streamManager = CameraStreamManager(nodeRedClient.okHttpClient, nodeRedClient)
    private val mqttEngine = MqttClientEngine()
    private val boxSyncBuffer = TimestampBoxSyncBuffer()
    private val aiRepository: AiRepository = ChickSightAiRepository(nodeRedClient)
    private val tracker = ChuteObjectTracker()

    @OptIn(ExperimentalCoroutinesApi::class)
    private val frameDispatcher = Dispatchers.Default.limitedParallelism(1)

    private val trackingLock = Any()
    private val mqttRateLock = Any()
    private val mqttMsgTimestamps = ArrayDeque<Long>(64)
    private val sessionEpoch = AtomicLong(0L)
    private val refreshSeq = AtomicLong(0L)
    private val mqttParseErrors = AtomicLong(0L)
    private val lastMqttRxEpochMs = AtomicLong(0L)
    @Volatile
    private var lastParseErrorLogMs: Long = 0L
    private var lastLoggedVideoDim: String = ""
    private var refreshJob: Job? = null
    private var staleWatchdogJob: Job? = null

    private val _uiState = MutableStateFlow(
        ChickSightUiState(
            darkMode = prefs.getBoolean(KEY_DARK_MODE, false),
            streamSettings = streamSettingsStore.load(),
        )
    )
    val uiState: StateFlow<ChickSightUiState> = _uiState.asStateFlow()

    private var currentBatchId: Int? = null
    private var currentLineKey: String = ""
    private var pendingCrossedDelta: Int = 0
    private var lastAutoSyncMs: Long = 0L
    private var lastWsUrl: String = ""
    private var lastMjpegUrl: String = ""
    private var lastMqttKey: String = ""

    init {
        bootSession()
    }

    private fun bootSession() {
        val bootEpoch = sessionEpoch.get()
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

                if (bootEpoch != sessionEpoch.get()) return@launch

                val hasUsers = try {
                    if (mode == BackendMode.NODERED) {
                        nodeRedClient.authStatus(url)
                    } else {
                        withContext(Dispatchers.IO) { localStore.hasUsers() }
                    }
                } catch (_: Exception) {
                    if (mode == BackendMode.LOCAL) false else null
                }

                if (bootEpoch != sessionEpoch.get()) return@launch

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
                        if (bootEpoch != sessionEpoch.get()) return@launch
                        _uiState.update {
                            it.copy(
                                token = savedToken,
                                user = profile,
                                hasUsers = true,
                            )
                        }
                        refreshAllData()
                        connectNodeRedLiveWs()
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

    private fun resetStreamAndTrackerState() {
        streamManager.release()
        mqttEngine.stop()
        boxSyncBuffer.reset()
        synchronized(mqttRateLock) {
            mqttMsgTimestamps.clear()
        }
        refreshJob?.cancel()
        refreshJob = null
        staleWatchdogJob?.cancel()
        staleWatchdogJob = null
        mqttParseErrors.set(0L)
        lastMqttRxEpochMs.set(0L)
        lastLoggedVideoDim = ""
        lastWsUrl = ""
        lastMjpegUrl = ""
        lastMqttKey = ""
        synchronized(trackingLock) {
            tracker.reset()
            currentBatchId = null
            currentLineKey = ""
            pendingCrossedDelta = 0
            lastAutoSyncMs = 0L
        }
    }

    private fun clearSavedAuth() {
        sessionEpoch.incrementAndGet()
        refreshSeq.incrementAndGet()
        prefs.edit().remove(KEY_AUTH_TOKEN).apply()
        resetStreamAndTrackerState()
        _uiState.update {
            it.copy(
                token = null,
                user = null,
                activeSection = NavSection.OVERVIEW,
                searchQuery = "",
                dashboard = null,
                batches = emptyList(),
                snapshots = emptyList(),
                loadingData = false,
                loadError = null,
                liveFrame = null,
                liveBitmap = null,
                mjpegBitmap = null,
                mjpegLoaded = false,
                mjpegError = false,
                sessionCrossedCount = 0,
                wsConnected = false,
                directWsConnected = false,
                directWsError = null,
                mqttStatus = MqttStatusState(),
                rtspStatus = RtspStatusState(),
                clockSkewMs = 0L,
                savingSnapshot = false,
                discoveredCameras = emptyList(),
                hasScannedCameras = false,
                pairingCameraId = null,
                cameraStatusMsg = null,
                cameraErrorMsg = null,
                aiChatOpen = false,
                aiMessages = emptyList(),
                aiLoading = false,
                aiError = null,
            )
        }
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
        val epoch = sessionEpoch.incrementAndGet()
        viewModelScope.launch {
            _uiState.update { it.copy(authSubmitting = true, authError = null) }
            try {
                val state = _uiState.value
                val (token, user) = if (state.backendMode == BackendMode.NODERED) {
                    nodeRedClient.login(state.nodeRedUrl, email, password)
                } else {
                    withContext(Dispatchers.IO) { localStore.login(email, password) }
                }
                if (epoch != sessionEpoch.get()) return@launch
                resetStreamAndTrackerState()
                saveAuth(token, state.backendMode, state.nodeRedUrl)
                _uiState.update {
                    it.copy(
                        token = token,
                        user = user,
                        hasUsers = true,
                        authSubmitting = false,
                        activeSection = NavSection.OVERVIEW,
                    )
                }
                refreshAllData()
                connectNodeRedLiveWs()
            } catch (e: Exception) {
                if (epoch == sessionEpoch.get()) {
                    _uiState.update { it.copy(authSubmitting = false, authError = e.message ?: "Login gagal") }
                }
            }
        }
    }

    fun register(name: String, email: String, password: String) {
        val epoch = sessionEpoch.incrementAndGet()
        viewModelScope.launch {
            _uiState.update { it.copy(authSubmitting = true, authError = null) }
            try {
                val state = _uiState.value
                val (token, user) = if (state.backendMode == BackendMode.NODERED) {
                    nodeRedClient.register(state.nodeRedUrl, name, email, password)
                } else {
                    withContext(Dispatchers.IO) { localStore.register(name, email, password) }
                }
                if (epoch != sessionEpoch.get()) return@launch
                resetStreamAndTrackerState()
                saveAuth(token, state.backendMode, state.nodeRedUrl)
                _uiState.update {
                    it.copy(
                        token = token,
                        user = user,
                        hasUsers = true,
                        authSubmitting = false,
                        activeSection = NavSection.OVERVIEW,
                    )
                }
                refreshAllData()
                connectNodeRedLiveWs()
            } catch (e: Exception) {
                if (epoch == sessionEpoch.get()) {
                    _uiState.update { it.copy(authSubmitting = false, authError = e.message ?: "Registrasi gagal") }
                }
            }
        }
    }

    fun logout() {
        val state = _uiState.value
        val token = state.token
        val mode = state.backendMode
        val url = state.nodeRedUrl
        clearSavedAuth()
        if (!token.isNullOrBlank()) {
            viewModelScope.launch {
                try {
                    if (mode == BackendMode.NODERED) {
                        nodeRedClient.logout(url, token)
                    } else {
                        withContext(Dispatchers.IO) { localStore.logout(token) }
                    }
                } catch (_: Exception) {
                    // ignore
                }
            }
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
            sessionEpoch.incrementAndGet()
            refreshSeq.incrementAndGet()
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
            resetStreamAndTrackerState()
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
                    batches = emptyList(),
                    snapshots = emptyList(),
                    liveFrame = null,
                    liveBitmap = null,
                    mjpegBitmap = null,
                    mjpegLoaded = false,
                    mjpegError = false,
                    sessionCrossedCount = 0,
                    wsConnected = false,
                    directWsConnected = false,
                    directWsError = null,
                    discoveredCameras = emptyList(),
                    hasScannedCameras = false,
                    cameraStatusMsg = null,
                    cameraErrorMsg = null,
                    aiMessages = emptyList(),
                    aiError = null,
                )
            }
            onSuccess()
        }
    }

    fun disconnectNodeRed() {
        sessionEpoch.incrementAndGet()
        refreshSeq.incrementAndGet()
        viewModelScope.launch {
            prefs.edit()
                .remove(KEY_NODERED_URL)
                .putString(KEY_BACKEND_MODE, "local")
                .remove(KEY_AUTH_TOKEN)
                .apply()
            resetStreamAndTrackerState()
            val hasUsers = withContext(Dispatchers.IO) { localStore.hasUsers() }
            _uiState.update {
                it.copy(
                    backendMode = BackendMode.LOCAL,
                    nodeRedUrl = "",
                    token = null,
                    user = null,
                    hasUsers = hasUsers,
                    dashboard = null,
                    batches = emptyList(),
                    snapshots = emptyList(),
                    liveFrame = null,
                    liveBitmap = null,
                    mjpegBitmap = null,
                    mjpegLoaded = false,
                    mjpegError = false,
                    sessionCrossedCount = 0,
                    wsConnected = false,
                    directWsConnected = false,
                    directWsError = null,
                    discoveredCameras = emptyList(),
                    hasScannedCameras = false,
                    cameraStatusMsg = null,
                    cameraErrorMsg = null,
                    aiMessages = emptyList(),
                    aiError = null,
                )
            }
        }
    }

    fun refreshAllData() {
        val state = _uiState.value
        val token = state.token ?: return
        val epoch = sessionEpoch.get()
        val seq = refreshSeq.incrementAndGet()
        refreshJob?.cancel()
        refreshJob = viewModelScope.launch {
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

                if (epoch != sessionEpoch.get() || seq != refreshSeq.get()) return@launch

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
                if (epoch == sessionEpoch.get()) {
                    clearSavedAuth()
                }
            } catch (e: Exception) {
                if (epoch == sessionEpoch.get() && seq == refreshSeq.get()) {
                    _uiState.update {
                        it.copy(
                            loadingData = false,
                            loadError = e.message ?: "Gagal memuat data",
                        )
                    }
                }
            }
        }
    }

    private fun syncTrackerWithDashboard(dash: DashboardPayload) {
        val cfg = dash.cameraConfig
        val nextLineKey = "${cfg.lineOrientation.wireValue}:${cfg.linePosition}:${cfg.lineDirection.wireValue}"
        val activeBatchId = dash.activeBatch?.id
        val batchCounted = dash.activeBatch?.countedTotal ?: 0

        synchronized(trackingLock) {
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
    }

    private fun connectNodeRedLiveWs() {
        val state = _uiState.value
        val token = state.token
        if (state.backendMode != BackendMode.NODERED || token.isNullOrBlank() || state.nodeRedUrl.isBlank()) {
            streamManager.stopNodeRedLiveWs()
            _uiState.update { it.copy(wsConnected = false) }
            return
        }
        val expectedEpoch = sessionEpoch.get()
        val wsUrl = nodeRedClient.getLiveWsUrl(state.nodeRedUrl, token)
        streamManager.startNodeRedLiveWs(
            scope = viewModelScope,
            wsUrl = wsUrl,
            onConnectedChange = { connected ->
                if (sessionEpoch.get() == expectedEpoch) {
                    _uiState.update { it.copy(wsConnected = connected) }
                }
            },
            onMessageJson = { msg ->
                if (sessionEpoch.get() != expectedEpoch) return@startNodeRedLiveWs
                val userId = _uiState.value.user?.id
                val msgUserId = msg.optInt("userId", -1)
                if (msgUserId > 0 && userId != null && msgUserId != userId) return@startNodeRedLiveWs

                when (msg.optString("type")) {
                    "detection:frame" -> {
                        val s = _uiState.value
                        val settings = s.streamSettings
                        val allowWsRelay = when (settings.sourceMode) {
                            StreamSourceMode.RTSP_WS -> true
                            StreamSourceMode.RTSP_MQTT -> s.mqttStatus.status != MqttConnectionStatus.CONNECTED
                            StreamSourceMode.WS_LEGACY -> !s.directWsConnected
                        }
                        if (allowWsRelay) {
                            val frameObj = msg.optJSONObject("frame") ?: return@startNodeRedLiveWs
                            val cfg = s.dashboard?.cameraConfig ?: return@startNodeRedLiveWs
                            val videoW = (s.rtspStatus.videoWidth * s.rtspStatus.pixelWidthHeightRatio)
                                .roundToInt()
                                .takeIf { it > 0 } ?: 1920
                            val videoH = s.rtspStatus.videoHeight.takeIf { it > 0 } ?: 1080
                            val parsed = YoloParser.parseRecameraPayload(
                                root = frameObj,
                                confidenceThreshold = cfg.confidenceThreshold,
                                coordFormat = cfg.coordFormat,
                                boxScaleMode = if (settings.isRtspEnabled) settings.boxScaleMode else BoxScaleMode.STRETCH,
                                videoWidth = videoW,
                                videoHeight = videoH,
                            ) ?: return@startNodeRedLiveWs
                            enqueueParsedLiveFrame(parsed, source = msg.optString("source", "nodered_ws"), expectedEpoch = expectedEpoch)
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
        val settings = _uiState.value.streamSettings

        // 1. MQTT Box Stream (active in RTSP_MQTT mode)
        val mqttKey = if (settings.isMqttEnabled) {
            "${settings.mqttHost}:${settings.mqttPort}:${settings.mqttTopic}:${settings.mqttUsername}:${settings.mqttPassword.hashCode()}"
        } else {
            ""
        }
        if (forceReconnect || mqttKey != lastMqttKey) {
            lastMqttKey = mqttKey
            synchronized(mqttRateLock) {
                mqttMsgTimestamps.clear()
            }
            boxSyncBuffer.reset()
            mqttParseErrors.set(0L)
            lastMqttRxEpochMs.set(0L)
            staleWatchdogJob?.cancel()
            staleWatchdogJob = null
            if (!settings.isMqttEnabled) {
                mqttEngine.stop()
                _uiState.update { it.copy(mqttStatus = MqttStatusState(), clockSkewMs = 0L) }
            } else {
                val expectedEpoch = sessionEpoch.get()
                startStaleBoxWatchdog(expectedEpoch)
                mqttEngine.start(
                    scope = viewModelScope,
                    host = settings.mqttHost,
                    port = settings.mqttPort,
                    topic = settings.mqttTopic,
                    username = settings.mqttUsername,
                    password = settings.mqttPassword,
                    onStatus = { status, err, refused, reconnectCount ->
                        if (sessionEpoch.get() == expectedEpoch) {
                            val counters = mqttEngine.snapshotCounters()
                            _uiState.update { prev ->
                                prev.copy(
                                    mqttStatus = prev.mqttStatus.copy(
                                        status = status,
                                        errorMessage = err,
                                        isConnectionRefused = refused,
                                        reconnectCount = reconnectCount,
                                        totalMessages = counters.totalMessages,
                                        droppedMessages = counters.droppedMessages,
                                        parseErrors = mqttParseErrors.get(),
                                        messagesPerSec = if (status == MqttConnectionStatus.CONNECTED) prev.mqttStatus.messagesPerSec else 0.0,
                                        isStale = if (status == MqttConnectionStatus.CONNECTED) prev.mqttStatus.isStale else false,
                                    )
                                )
                            }
                        }
                    },
                    onMessage = { _, payload, receivedEpochMs, isRetained ->
                        if (sessionEpoch.get() != expectedEpoch) return@start
                        if (isRetained) {
                            ChickSightLogger.d(
                                ChickSightLogger.TAG_MQTT,
                                "Ignored retained MQTT payload (${payload.length} bytes) to prevent ghost boxes",
                            )
                            return@start
                        }
                        lastMqttRxEpochMs.set(receivedEpochMs)
                        val rate = recordMqttMessageRate()
                        val state = _uiState.value
                        val activeCfg = state.dashboard?.cameraConfig ?: return@start
                        val videoW = (state.rtspStatus.videoWidth * state.rtspStatus.pixelWidthHeightRatio)
                            .roundToInt()
                            .takeIf { it > 0 } ?: 1920
                        val videoH = state.rtspStatus.videoHeight.takeIf { it > 0 } ?: 1080
                        val parsed = YoloParser.parseRecameraPayload(
                            rawJson = payload,
                            confidenceThreshold = activeCfg.confidenceThreshold,
                            coordFormat = CoordFormat.CENTER,
                            boxScaleMode = state.streamSettings.boxScaleMode,
                            videoWidth = videoW,
                            videoHeight = videoH,
                        )
                        if (parsed == null) {
                            val errCount = mqttParseErrors.incrementAndGet()
                            val nowMs = System.currentTimeMillis()
                            if (nowMs - lastParseErrorLogMs >= 5_000L) {
                                lastParseErrorLogMs = nowMs
                                ChickSightLogger.w(
                                    ChickSightLogger.TAG_MQTT,
                                    "Skipped invalid/non-detection payload (#$errCount, len=${payload.length})",
                                )
                                val counters = mqttEngine.snapshotCounters()
                                _uiState.update { prev ->
                                    if (sessionEpoch.get() != expectedEpoch) return@update prev
                                    prev.copy(
                                        mqttStatus = prev.mqttStatus.copy(
                                            totalMessages = counters.totalMessages,
                                            droppedMessages = counters.droppedMessages,
                                            parseErrors = errCount,
                                            messagesPerSec = rate,
                                        )
                                    )
                                }
                            }
                            return@start
                        }
                        enqueueParsedLiveFrame(
                            parsed = parsed,
                            source = "recamera_mqtt",
                            expectedEpoch = expectedEpoch,
                            receivedEpochMs = receivedEpochMs,
                            mqttRate = rate,
                        )
                    },
                )
            }
        }

        // 2. Direct legacy WS & MJPEG (active only in WS_LEGACY mode)
        val useLegacyWs = settings.sourceMode == StreamSourceMode.WS_LEGACY
        val nextWsUrl = if (useLegacyWs) cfg.wsUrl.trim() else ""
        if (forceReconnect || nextWsUrl != lastWsUrl) {
            lastWsUrl = nextWsUrl
            if (useLegacyWs) {
                synchronized(trackingLock) {
                    tracker.reset()
                }
            }
            _uiState.update {
                it.copy(
                    liveFrame = if (useLegacyWs) null else it.liveFrame,
                    liveBitmap = if (useLegacyWs) null else it.liveBitmap,
                    directWsError = if (nextWsUrl.isEmpty()) null else it.directWsError,
                )
            }
            if (nextWsUrl.isEmpty()) {
                streamManager.stopDirectCameraStream()
                _uiState.update { it.copy(directWsConnected = false, directWsError = null) }
            } else {
                val expectedEpoch = sessionEpoch.get()
                streamManager.startDirectCameraStream(
                    scope = viewModelScope,
                    wsUrl = nextWsUrl,
                    onConnectedChange = { connected ->
                        if (sessionEpoch.get() == expectedEpoch) {
                            _uiState.update {
                                it.copy(
                                    directWsConnected = connected,
                                    directWsError = if (connected) null else it.directWsError,
                                )
                            }
                        }
                    },
                    onError = { err ->
                        if (sessionEpoch.get() == expectedEpoch) {
                            _uiState.update {
                                it.copy(
                                    directWsError = err,
                                    cameraStatusMsg = if (err != null) null else it.cameraStatusMsg,
                                )
                            }
                        }
                    },
                    onPayload = { rawText ->
                        if (sessionEpoch.get() != expectedEpoch) return@startDirectCameraStream
                        val activeCfg = _uiState.value.dashboard?.cameraConfig ?: return@startDirectCameraStream
                        val parsed = YoloParser.parseRecameraPayload(
                            rawJson = rawText,
                            confidenceThreshold = activeCfg.confidenceThreshold,
                            coordFormat = activeCfg.coordFormat,
                            boxScaleMode = BoxScaleMode.STRETCH,
                        ) ?: return@startDirectCameraStream
                        enqueueParsedLiveFrame(parsed, source = "recamera_ws", expectedEpoch = expectedEpoch)
                    },
                )
            }
        }

        val nextMjpegUrl = if (useLegacyWs) cfg.mjpegUrl.trim() else ""
        if (forceReconnect || nextMjpegUrl != lastMjpegUrl) {
            lastMjpegUrl = nextMjpegUrl
            _uiState.update { it.copy(mjpegLoaded = false, mjpegError = false, mjpegBitmap = null) }
            if (nextMjpegUrl.isNotEmpty()) {
                val expectedEpoch = sessionEpoch.get()
                streamManager.startMjpegStream(
                    scope = viewModelScope,
                    mjpegUrl = nextMjpegUrl,
                    onFrameBytes = { bytes ->
                        if (sessionEpoch.get() != expectedEpoch) return@startMjpegStream
                        val bmp = try {
                            BitmapFactory.decodeByteArray(bytes, 0, bytes.size)
                        } catch (_: OutOfMemoryError) {
                            null
                        } catch (_: Exception) {
                            null
                        }
                        if (bmp != null && sessionEpoch.get() == expectedEpoch) {
                            _uiState.update { it.copy(mjpegBitmap = bmp.asImageBitmap(), mjpegLoaded = true, mjpegError = false) }
                        }
                    },
                    onStatus = { loaded, error ->
                        if (sessionEpoch.get() == expectedEpoch) {
                            _uiState.update { it.copy(mjpegLoaded = loaded, mjpegError = error) }
                        }
                    },
                )
            } else {
                streamManager.stopMjpegStream()
            }
        }
    }

    private fun recordMqttMessageRate(): Double = synchronized(mqttRateLock) {
        val now = System.currentTimeMillis()
        mqttMsgTimestamps.addLast(now)
        val cutoff = now - 3000L
        while (mqttMsgTimestamps.isNotEmpty() && mqttMsgTimestamps.first() < cutoff) {
            mqttMsgTimestamps.removeFirst()
        }
        if (mqttMsgTimestamps.size < 2) {
            mqttMsgTimestamps.size.toDouble()
        } else {
            val spanSec = ((now - mqttMsgTimestamps.first()).coerceAtLeast(250L)) / 1000.0
            ((mqttMsgTimestamps.size / spanSec) * 10.0).toInt() / 10.0
        }
    }

    private fun startStaleBoxWatchdog(expectedEpoch: Long) {
        staleWatchdogJob?.cancel()
        staleWatchdogJob = viewModelScope.launch {
            while (isActive && sessionEpoch.get() == expectedEpoch) {
                delay(1_000L)
                val state = _uiState.value
                if (state.streamSettings.sourceMode != StreamSourceMode.RTSP_MQTT) continue
                val lastRx = lastMqttRxEpochMs.get()
                if (lastRx <= 0L) continue

                val ageMs = (System.currentTimeMillis() - lastRx).coerceAtLeast(0L)
                val counters = mqttEngine.snapshotCounters()
                if (ageMs >= STALE_BOX_TIMEOUT_MS) {
                    val wasStale = state.mqttStatus.isStale
                    if (!wasStale) {
                        synchronized(trackingLock) {
                            tracker.reset()
                        }
                        ChickSightLogger.w(
                            ChickSightLogger.TAG_SYNC,
                            "MQTT box stream stale (${ageMs}ms without frames) — cleared overlay boxes",
                        )
                    }
                    _uiState.update { prev ->
                        if (sessionEpoch.get() != expectedEpoch) return@update prev
                        val clearedFrame = prev.liveFrame?.takeIf { it.boxes.isNotEmpty() }?.copy(
                            boxes = emptyList(),
                            totalCount = 0,
                            inZoneCount = 0,
                            crossedDelta = 0,
                        ) ?: prev.liveFrame
                        prev.copy(
                            liveFrame = clearedFrame,
                            mqttStatus = prev.mqttStatus.copy(
                                isStale = true,
                                lastMessageAgeMs = ageMs,
                                messagesPerSec = 0.0,
                                totalMessages = counters.totalMessages,
                                droppedMessages = counters.droppedMessages,
                                parseErrors = mqttParseErrors.get(),
                                reconnectCount = counters.reconnectCount,
                            ),
                        )
                    }
                } else if (state.mqttStatus.isStale) {
                    _uiState.update { prev ->
                        if (sessionEpoch.get() != expectedEpoch) return@update prev
                        prev.copy(
                            mqttStatus = prev.mqttStatus.copy(
                                isStale = false,
                                lastMessageAgeMs = ageMs,
                            )
                        )
                    }
                }
            }
        }
    }

    fun updateRtspStatus(status: RtspStatusState) {
        if (status.videoWidth > 0 && status.videoHeight > 0) {
            val dimKey = "${status.videoWidth}x${status.videoHeight}@${"%.2f".format(status.pixelWidthHeightRatio)}"
            if (dimKey != lastLoggedVideoDim) {
                lastLoggedVideoDim = dimKey
                val effW = (status.videoWidth * status.pixelWidthHeightRatio).roundToInt()
                ChickSightLogger.i(
                    ChickSightLogger.TAG_RTSP,
                    "Active video dimensions: ${status.videoWidth}x${status.videoHeight} (SAR=${"%.3f".format(status.pixelWidthHeightRatio)}, effW=$effW)",
                )
            }
        }
        _uiState.update { prev ->
            if (prev.rtspStatus == status) prev else prev.copy(rtspStatus = status)
        }
    }

    fun saveStreamSettings(settings: StreamSettings) {
        val clean = settings.copy(
            rtspUrl = settings.rtspUrl.trim(),
            mqttHost = settings.mqttHost.trim(),
            mqttPort = settings.mqttPort.coerceIn(1, 65535),
            mqttTopic = settings.mqttTopic.trim(),
            mqttUsername = settings.mqttUsername.trim(),
        )
        streamSettingsStore.save(clean)
        synchronized(trackingLock) {
            tracker.reset()
        }
        boxSyncBuffer.reset()
        _uiState.update { prev ->
            prev.copy(
                streamSettings = clean,
                rtspReloadNonce = prev.rtspReloadNonce + 1L,
                liveFrame = null,
                liveBitmap = if (clean.isRtspEnabled) null else prev.liveBitmap,
                cameraStatusMsg = "Pengaturan RTSP & MQTT berhasil disimpan.",
                cameraErrorMsg = null,
            )
        }
        val cfg = _uiState.value.dashboard?.cameraConfig
        if (cfg != null) {
            ensureCameraConnections(cfg, forceReconnect = true)
        }
    }

    private fun enqueueParsedLiveFrame(
        parsed: ParsedDetectionFrame,
        source: String,
        expectedEpoch: Long,
        receivedEpochMs: Long = System.currentTimeMillis(),
        mqttRate: Double? = null,
    ) {
        viewModelScope.launch(frameDispatcher) {
            if (expectedEpoch != sessionEpoch.get()) return@launch
            applyParsedLiveFrame(parsed, source, expectedEpoch, receivedEpochMs, mqttRate)
        }
    }

    private fun applyParsedLiveFrame(
        parsed: ParsedDetectionFrame,
        source: String,
        expectedEpoch: Long,
        receivedEpochMs: Long = System.currentTimeMillis(),
        mqttRate: Double? = null,
    ) {
        val activeCfg = _uiState.value.dashboard?.cameraConfig ?: return
        val direction = YoloParser.normalizeLineDirection(activeCfg.lineDirection, activeCfg.lineOrientation)
        val configuredLine = YoloParser.configToCountingLine(activeCfg)

        val decodedBitmap = parsed.imageBase64?.let { decodeDataUriToImageBitmap(it) }
        if (expectedEpoch != sessionEpoch.get()) return

        var deltaToSync = 0
        var shouldSync = false
        val tracked = synchronized(trackingLock) {
            val res = tracker.update(parsed.boxes, configuredLine, direction)
            if (res.newlyCrossed > 0) {
                pendingCrossedDelta += res.newlyCrossed
            }
            val now = System.currentTimeMillis()
            val hasDelta = pendingCrossedDelta > 0
            val syncInterval = if (hasDelta) 3000L else 15000L
            if (now - lastAutoSyncMs >= syncInterval && (hasDelta || res.boxes.isNotEmpty())) {
                lastAutoSyncMs = now
                deltaToSync = pendingCrossedDelta
                pendingCrossedDelta = 0
                shouldSync = true
            }
            res
        }

        val liveStateRaw = LiveDetectionState(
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
            sourceEpochMs = parsed.sourceEpochMs,
        )

        val synced = boxSyncBuffer.push(
            state = liveStateRaw,
            receivedEpochMs = receivedEpochMs,
            targetDisplayDelayMs = 100L,
        )
        val liveState = synced.state
        val isMqttSource = source == "recamera_mqtt"
        val mqttCounters = if (isMqttSource) mqttEngine.snapshotCounters() else null

        _uiState.update { prev ->
            if (expectedEpoch != sessionEpoch.get()) return@update prev
            prev.copy(
                sessionCrossedCount = prev.sessionCrossedCount + tracked.newlyCrossed,
                liveFrame = liveState,
                liveBitmap = decodedBitmap ?: prev.liveBitmap,
                clockSkewMs = synced.clockSkewMs,
                mqttStatus = if (isMqttSource && mqttCounters != null) {
                    prev.mqttStatus.copy(
                        messagesPerSec = mqttRate ?: prev.mqttStatus.messagesPerSec,
                        totalMessages = mqttCounters.totalMessages,
                        droppedMessages = mqttCounters.droppedMessages,
                        parseErrors = mqttParseErrors.get(),
                        reconnectCount = mqttCounters.reconnectCount,
                        isStale = false,
                        lastMessageAgeMs = 0L,
                    )
                } else {
                    prev.mqttStatus
                },
            )
        }

        if (shouldSync && expectedEpoch == sessionEpoch.get()) {
            syncSnapshotToBackend(
                boxes = tracked.boxes,
                lines = listOf(configuredLine),
                crossedDelta = deltaToSync,
                avgConfidence = parsed.avgConfidence,
                inferenceMs = parsed.inferenceMs,
                fps = parsed.fps,
                source = source,
                expectedEpoch = expectedEpoch,
            )
        }
    }

    private fun syncSnapshotToBackend(
        boxes: List<DetectedBox>,
        lines: List<CountingLine>,
        crossedDelta: Int,
        avgConfidence: Double,
        inferenceMs: Double,
        fps: Double,
        source: String,
        expectedEpoch: Long,
    ) {
        val state = _uiState.value
        val token = state.token ?: return
        viewModelScope.launch {
            if (expectedEpoch != sessionEpoch.get()) return@launch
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
                if (expectedEpoch == sessionEpoch.get()) {
                    refreshAllData()
                }
            } catch (_: UnauthorizedException) {
                if (expectedEpoch == sessionEpoch.get()) {
                    clearSavedAuth()
                }
            } catch (_: Exception) {
                if (expectedEpoch == sessionEpoch.get()) {
                    synchronized(trackingLock) {
                        pendingCrossedDelta += crossedDelta
                    }
                }
            }
        }
    }

    fun saveManualSnapshot() {
        val frame = _uiState.value.liveFrame ?: return
        val state = _uiState.value
        val token = state.token ?: return
        val expectedEpoch = sessionEpoch.get()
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
                if (expectedEpoch == sessionEpoch.get()) {
                    refreshAllData()
                }
            } catch (_: UnauthorizedException) {
                if (expectedEpoch == sessionEpoch.get()) {
                    clearSavedAuth()
                }
            } catch (e: Exception) {
                if (expectedEpoch == sessionEpoch.get()) {
                    _uiState.update { it.copy(loadError = e.message ?: "Gagal menyimpan snapshot") }
                }
            } finally {
                _uiState.update { it.copy(savingSnapshot = false) }
            }
        }
    }

    fun resetSessionCounter() {
        val state = _uiState.value
        val token = state.token
        val expectedEpoch = sessionEpoch.get()
        val activeBatchId = state.dashboard?.activeBatch?.id

        refreshJob?.cancel()
        refreshSeq.incrementAndGet()
        synchronized(trackingLock) {
            tracker.reset()
            pendingCrossedDelta = 0
            lastAutoSyncMs = 0L
        }

        _uiState.update { prev ->
            val dash = prev.dashboard
            val updatedDash = if (dash != null && dash.activeBatch != null) {
                dash.copy(activeBatch = dash.activeBatch.copy(countedTotal = 0))
            } else {
                dash
            }
            val updatedFrame = prev.liveFrame?.copy(crossedDelta = 0)
            prev.copy(
                sessionCrossedCount = 0,
                dashboard = updatedDash,
                liveFrame = updatedFrame,
            )
        }

        if (token.isNullOrBlank()) return
        viewModelScope.launch {
            try {
                if (state.backendMode == BackendMode.NODERED) {
                    if (activeBatchId != null) {
                        nodeRedClient.resetBatchCounter(state.nodeRedUrl, token, activeBatchId)
                    }
                } else {
                    withContext(Dispatchers.IO) {
                        localStore.resetActiveBatchCounter(token)
                    }
                }
                if (expectedEpoch == sessionEpoch.get()) {
                    refreshAllData()
                }
            } catch (_: UnauthorizedException) {
                if (expectedEpoch == sessionEpoch.get()) {
                    clearSavedAuth()
                }
            } catch (_: Exception) {
                // Keep local UI reset even if remote Node-RED server does not support countedTotal PATCH
            }
        }
    }

    fun reconnectDirectWs() {
        _uiState.update { it.copy(rtspReloadNonce = it.rtspReloadNonce + 1L) }
        val cfg = _uiState.value.dashboard?.cameraConfig ?: return
        ensureCameraConnections(cfg, forceReconnect = true)
    }

    fun scanCameras() {
        val state = _uiState.value
        val token = state.token ?: return
        val expectedEpoch = sessionEpoch.get()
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
                if (expectedEpoch != sessionEpoch.get()) return@launch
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
                if (expectedEpoch == sessionEpoch.get()) {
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
    }

    fun pairCamera(device: DiscoveredCameraClient) {
        val state = _uiState.value
        val token = state.token ?: return
        val currentCfg = state.dashboard?.cameraConfig ?: return
        val expectedEpoch = sessionEpoch.get()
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
                if (expectedEpoch != sessionEpoch.get()) return@launch
                applyUpdatedCameraConfig(updated)
                ensureCameraConnections(updated, forceReconnect = true)
                _uiState.update {
                    it.copy(
                        pairingCameraId = null,
                        cameraStatusMsg = "Kamera \"${updated.name}\" dipilih. Menghubungkan stream...",
                    )
                }
            } catch (e: Exception) {
                if (expectedEpoch == sessionEpoch.get()) {
                    _uiState.update {
                        it.copy(
                            pairingCameraId = null,
                            cameraErrorMsg = e.message ?: "Gagal menghubungkan kamera",
                        )
                    }
                }
            }
        }
    }

    fun saveManualCamera(name: String, wsUrl: String, mjpegUrl: String) {
        val currentCfg = _uiState.value.dashboard?.cameraConfig ?: return
        val expectedEpoch = sessionEpoch.get()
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
                if (expectedEpoch != sessionEpoch.get()) return@launch
                applyUpdatedCameraConfig(updated)
                ensureCameraConnections(updated, forceReconnect = true)
                _uiState.update { it.copy(cameraStatusMsg = "Pengaturan alamat kamera berhasil disimpan.") }
            } catch (e: Exception) {
                if (expectedEpoch == sessionEpoch.get()) {
                    _uiState.update { it.copy(cameraErrorMsg = e.message ?: "Gagal menyimpan pengaturan") }
                }
            }
        }
    }

    fun saveCountingLine(orientation: LineOrientation, position: Double, direction: LineDirection, onDone: (String) -> Unit) {
        val currentCfg = _uiState.value.dashboard?.cameraConfig ?: return
        val expectedEpoch = sessionEpoch.get()
        viewModelScope.launch {
            try {
                val updated = saveCameraConfigInternal(
                    currentCfg.copy(
                        lineOrientation = orientation,
                        linePosition = position,
                        lineDirection = direction,
                    )
                )
                if (expectedEpoch != sessionEpoch.get()) return@launch
                applyUpdatedCameraConfig(updated)
                _uiState.value.dashboard?.let { syncTrackerWithDashboard(it) }
                onDone("Garis hitung & arah prosotan berhasil disimpan ke konfigurasi.")
            } catch (e: Exception) {
                if (expectedEpoch == sessionEpoch.get()) {
                    _uiState.update { it.copy(cameraErrorMsg = e.message ?: "Gagal menyimpan garis hitung") }
                }
            }
        }
    }

    fun saveThresholds(confidenceThreshold: Double, targetBoxCapacity: Int, onDone: (String) -> Unit) {
        val currentCfg = _uiState.value.dashboard?.cameraConfig ?: return
        val expectedEpoch = sessionEpoch.get()
        viewModelScope.launch {
            try {
                val updated = saveCameraConfigInternal(
                    currentCfg.copy(
                        confidenceThreshold = confidenceThreshold,
                        targetBoxCapacity = targetBoxCapacity,
                    )
                )
                if (expectedEpoch != sessionEpoch.get()) return@launch
                applyUpdatedCameraConfig(updated)
                onDone("Pengaturan hitungan dan target sesi prosotan berhasil disimpan.")
            } catch (e: Exception) {
                if (expectedEpoch == sessionEpoch.get()) {
                    _uiState.update { it.copy(loadError = e.message ?: "Gagal menyimpan pengaturan") }
                }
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
        val expectedEpoch = sessionEpoch.get()
        viewModelScope.launch {
            try {
                if (state.backendMode == BackendMode.NODERED) {
                    nodeRedClient.createBatch(state.nodeRedUrl, token, batchCode, hatcherySource, strain, targetCount)
                } else {
                    withContext(Dispatchers.IO) {
                        localStore.createBatch(token, batchCode, hatcherySource, strain, targetCount)
                    }
                }
                if (expectedEpoch == sessionEpoch.get()) {
                    refreshAllData()
                }
            } catch (e: Exception) {
                if (expectedEpoch == sessionEpoch.get()) {
                    _uiState.update { it.copy(loadError = e.message ?: "Gagal membuat sesi baru") }
                }
            }
        }
    }

    fun updateBatchStatus(id: Int, status: BatchStatus) {
        val state = _uiState.value
        val token = state.token ?: return
        val expectedEpoch = sessionEpoch.get()
        viewModelScope.launch {
            try {
                if (state.backendMode == BackendMode.NODERED) {
                    nodeRedClient.updateBatchStatus(state.nodeRedUrl, token, id, status)
                } else {
                    withContext(Dispatchers.IO) { localStore.updateBatchStatus(token, id, status) }
                }
                if (expectedEpoch == sessionEpoch.get()) {
                    refreshAllData()
                }
            } catch (e: Exception) {
                if (expectedEpoch == sessionEpoch.get()) {
                    _uiState.update { it.copy(loadError = e.message ?: "Gagal memperbarui status sesi") }
                }
            }
        }
    }

    fun deleteBatch(id: Int) {
        val state = _uiState.value
        val token = state.token ?: return
        val expectedEpoch = sessionEpoch.get()
        viewModelScope.launch {
            try {
                if (state.backendMode == BackendMode.NODERED) {
                    nodeRedClient.deleteBatch(state.nodeRedUrl, token, id)
                } else {
                    withContext(Dispatchers.IO) { localStore.deleteBatch(token, id) }
                }
                if (expectedEpoch == sessionEpoch.get()) {
                    refreshAllData()
                }
            } catch (e: Exception) {
                if (expectedEpoch == sessionEpoch.get()) {
                    _uiState.update { it.copy(loadError = e.message ?: "Gagal menghapus sesi") }
                }
            }
        }
    }

    fun markAllAlertsRead() {
        val state = _uiState.value
        val token = state.token ?: return
        val expectedEpoch = sessionEpoch.get()
        viewModelScope.launch {
            try {
                if (state.backendMode == BackendMode.NODERED) {
                    nodeRedClient.markAllAlertsRead(state.nodeRedUrl, token)
                } else {
                    withContext(Dispatchers.IO) { localStore.markAllAlertsRead(token) }
                }
                if (expectedEpoch == sessionEpoch.get()) {
                    _uiState.update { prev ->
                        val dash = prev.dashboard ?: return@update prev
                        prev.copy(
                            dashboard = dash.copy(
                                unreadAlertsCount = 0,
                                alerts = dash.alerts.map { it.copy(isRead = true) },
                            )
                        )
                    }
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

        val expectedEpoch = sessionEpoch.get()
        val timeFmt = DateTimeCompat.formatNowHHmm()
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
                if (expectedEpoch != sessionEpoch.get()) return@launch
                val replyTime = DateTimeCompat.formatNowHHmm()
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
                if (expectedEpoch == sessionEpoch.get()) {
                    _uiState.update {
                        it.copy(
                            aiLoading = false,
                            aiError = e.message ?: "Gagal terhubung ke AI Assistant",
                        )
                    }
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
        } catch (_: OutOfMemoryError) {
            null
        } catch (_: Exception) {
            null
        }
    }

    override fun onCleared() {
        super.onCleared()
        sessionEpoch.incrementAndGet()
        staleWatchdogJob?.cancel()
        staleWatchdogJob = null
        refreshJob?.cancel()
        refreshJob = null
        streamManager.release()
        mqttEngine.stop()
    }

    companion object {
        private const val KEY_AUTH_TOKEN = "chicksight_auth_token"
        private const val KEY_BACKEND_MODE = "chicksight_backend_mode"
        private const val KEY_NODERED_URL = "chicksight_nodered_url"
        private const val KEY_DARK_MODE = "chicksight_dark_mode"
        private const val STALE_BOX_TIMEOUT_MS = 4_000L
    }
}
