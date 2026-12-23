package com.example.ui

import android.view.LayoutInflater
import androidx.annotation.OptIn
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.viewinterop.AndroidView
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.media3.common.C
import androidx.media3.common.MediaItem
import androidx.media3.common.PlaybackException
import androidx.media3.common.Player
import androidx.media3.common.TrackSelectionParameters
import androidx.media3.common.VideoSize
import androidx.media3.common.util.UnstableApi
import androidx.media3.exoplayer.DefaultLoadControl
import androidx.media3.exoplayer.DefaultRenderersFactory
import androidx.media3.exoplayer.ExoPlayer
import androidx.media3.exoplayer.analytics.AnalyticsListener
import androidx.media3.exoplayer.rtsp.RtspMediaSource
import androidx.media3.ui.AspectRatioFrameLayout
import androidx.media3.ui.PlayerView
import com.example.R
import com.example.data.RtspSdpSanitizingProxy
import com.example.model.RtspPlaybackStatus
import com.example.model.RtspStatusState
import androidx.compose.runtime.rememberCoroutineScope
import com.example.util.ChickSightLogger
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlin.math.roundToInt

/**
 * High-performance, fault-tolerant Media3 ExoPlayer RTSP surface tailored for live H264 1080p@30fps.
 *
 * - Forces RTP/TCP (configurable) with hardware decoder fallback and audio track disabled.
 * - Tracks true rendered FPS, dropped frames, and pixelWidthHeightRatio (SAR) for accurate YOLO letterbox rescaling.
 * - Includes active watchdog recovery for errors, stuck BUFFERING (>=8s), and frozen 0fps READY (>=8s).
 */
@OptIn(UnstableApi::class)
@Composable
fun RtspVideoSurface(
    rtspUrl: String,
    forceRtpTcp: Boolean,
    reloadNonce: Long,
    modifier: Modifier = Modifier,
    onStatusChange: (RtspStatusState) -> Unit,
) {
    val context = LocalContext.current
    val lifecycleOwner = LocalLifecycleOwner.current
    val currentOnStatus by rememberUpdatedState(onStatusChange)
    var reconnectCount by remember { mutableIntStateOf(0) }
    var activeTcp by remember(rtspUrl, forceRtpTcp, reloadNonce) { mutableIntStateOf(if (forceRtpTcp) 1 else 0) }
    var triedFallback by remember(rtspUrl, forceRtpTcp, reloadNonce) { mutableIntStateOf(0) }
    var lastPersistentError by remember(rtspUrl, forceRtpTcp, reloadNonce) { androidx.compose.runtime.mutableStateOf<String?>(null) }
    val sdpProxy = remember { RtspSdpSanitizingProxy() }
    val uiScope = rememberCoroutineScope()
    val openJobRef = remember { arrayOfNulls<Job>(1) }
    val lastOpenMsRef = remember { longArrayOf(0L) }

    val player = remember {
        val renderersFactory = DefaultRenderersFactory(context)
            .setEnableDecoderFallback(true)
            .setExtensionRendererMode(DefaultRenderersFactory.EXTENSION_RENDERER_MODE_OFF)

        val loadControl = DefaultLoadControl.Builder()
            .setBufferDurationsMs(
                /* minBufferMs = */ 1000,
                /* maxBufferMs = */ 3000,
                /* bufferForPlaybackMs = */ 400,
                /* bufferForPlaybackAfterRebufferMs = */ 800,
            )
            .setPrioritizeTimeOverSizeThresholds(true)
            .build()

        ExoPlayer.Builder(context, renderersFactory)
            .setLoadControl(loadControl)
            .build()
            .apply {
                trackSelectionParameters = trackSelectionParameters
                    .buildUpon()
                    .setTrackTypeDisabled(C.TRACK_TYPE_AUDIO, true)
                    .setTrackTypeDisabled(C.TRACK_TYPE_TEXT, true)
                    .build()
                videoChangeFrameRateStrategy = C.VIDEO_CHANGE_FRAME_RATE_STRATEGY_OFF
                addAnalyticsListener(
                    object : AnalyticsListener {
                        override fun onVideoDecoderInitialized(
                            eventTime: AnalyticsListener.EventTime,
                            decoderName: String,
                            initializedTimestampMs: Long,
                            initializationDurationMs: Long,
                        ) {
                            ChickSightLogger.i(
                                ChickSightLogger.TAG_RTSP,
                                "Video decoder initialized: $decoderName (${initializationDurationMs}ms)",
                            )
                        }

                        override fun onVideoInputFormatChanged(
                            eventTime: AnalyticsListener.EventTime,
                            format: androidx.media3.common.Format,
                            decoderReuseEvaluation: androidx.media3.exoplayer.DecoderReuseEvaluation?,
                        ) {
                            ChickSightLogger.i(
                                ChickSightLogger.TAG_RTSP,
                                "Video format: ${format.width}x${format.height} codecs=${format.codecs} color=${format.colorInfo?.toLogString()} reuse=${decoderReuseEvaluation?.result}",
                            )
                        }

                        override fun onVideoCodecError(
                            eventTime: AnalyticsListener.EventTime,
                            videoCodecError: Exception,
                        ) {
                            ChickSightLogger.e(
                                ChickSightLogger.TAG_RTSP,
                                "Video codec error: ${videoCodecError.message ?: videoCodecError::class.java.simpleName}",
                            )
                        }
                    }
                )
                playWhenReady = true
                repeatMode = Player.REPEAT_MODE_OFF
            }
    }

    fun redactRtspUrl(url: String): String =
        url.replace(Regex("://([^:@/]+):([^@/]+)@"), "://$1:***@")

    fun formatPlaybackError(error: PlaybackException, tcpUsed: Boolean): String {
        val transportTag = if (tcpUsed) "TCP" else "UDP"
        val baseCode = error.errorCodeName
            .replace("ERROR_CODE_", "")
            .replace("_", " ")
            .lowercase()
            .replaceFirstChar { it.uppercase() }

        val causes = mutableListOf<String>()
        var cur: Throwable? = error.cause
        var depth = 0
        while (cur != null && depth < 3) {
            val m = cur.message?.trim()
            if (!m.isNullOrEmpty() && causes.none { it.contains(m) }) {
                causes.add(m.take(90))
            } else if (causes.isEmpty()) {
                causes.add(cur::class.java.simpleName)
            }
            cur = cur.cause
            depth++
        }
        val detail = causes.firstOrNull().orEmpty()
        return if (detail.isNotEmpty()) {
            "[$transportTag] $baseCode: $detail"
        } else {
            "[$transportTag] $baseCode"
        }
    }

    fun normalizeRtspUrl(raw: String): String {
        return raw.trim().replace(Regex("\\s+"), "")
    }

    fun buildAndStartSource(targetUrl: String, tcp: Boolean, reason: String) {
        val clean = normalizeRtspUrl(targetUrl)
        if (clean.isEmpty()) {
            player.stop()
            player.clearMediaItems()
            lastPersistentError = null
            currentOnStatus(RtspStatusState(status = RtspPlaybackStatus.IDLE))
            return
        }
        if (!clean.startsWith("rtsp://", ignoreCase = true) && !clean.startsWith("rtsps://", ignoreCase = true)) {
            val msg = "URL RTSP harus diawali rtsp://"
            lastPersistentError = msg
            ChickSightLogger.e(ChickSightLogger.TAG_RTSP, "$msg (input=${redactRtspUrl(clean)})")
            currentOnStatus(
                RtspStatusState(
                    status = RtspPlaybackStatus.ERROR,
                    reconnectCount = reconnectCount,
                    errorMessage = msg,
                )
            )
            return
        }

        openJobRef[0]?.cancel()
        lastOpenMsRef[0] = System.currentTimeMillis()
        openJobRef[0] = uiScope.launch {
            val playbackUri = if (tcp && clean.startsWith("rtsp://", ignoreCase = true)) {
                withContext(Dispatchers.IO) { sdpProxy.prepareUrl(clean) }
            } else {
                clean
            }
            ChickSightLogger.i(
                ChickSightLogger.TAG_RTSP,
                "Opening RTSP [r4] ($reason, tcp=$tcp, proxy=${playbackUri != clean}): ${redactRtspUrl(clean)}",
            )
            try {
                val mediaSource = RtspMediaSource.Factory()
                    .setForceUseRtpTcp(tcp)
                    .setTimeoutMs(10_000L)
                    .setDebugLoggingEnabled(true)
                    .createMediaSource(MediaItem.fromUri(playbackUri))
                player.setMediaSource(mediaSource)
                player.prepare()
                player.playWhenReady = true
            } catch (e: Exception) {
                val msg = "[${if (tcp) "TCP" else "UDP"}] ${e.message?.take(100) ?: "Alamat RTSP tidak valid"}"
                lastPersistentError = msg
                ChickSightLogger.e(ChickSightLogger.TAG_RTSP, "Failed to create RTSP source", e)
                currentOnStatus(
                    RtspStatusState(
                        status = RtspPlaybackStatus.ERROR,
                        reconnectCount = reconnectCount,
                        errorMessage = msg,
                    )
                )
            }
        }
    }

    LaunchedEffect(rtspUrl, forceRtpTcp, reloadNonce) {
        val clean = normalizeRtspUrl(rtspUrl)
        if (clean.isEmpty()) {
            player.stop()
            player.clearMediaItems()
            lastPersistentError = null
            currentOnStatus(RtspStatusState(status = RtspPlaybackStatus.IDLE))
            return@LaunchedEffect
        }
        currentOnStatus(
            RtspStatusState(
                status = RtspPlaybackStatus.BUFFERING,
                reconnectCount = reconnectCount,
                errorMessage = null,
            )
        )
        buildAndStartSource(clean, forceRtpTcp, reason = if (reloadNonce > 0) "manual_reload" else "initial")
    }

    // Listener for state transitions, resolution/SAR changes, and playback errors
    DisposableEffect(player, rtspUrl, forceRtpTcp) {
        var lastWidth = 0
        var lastHeight = 0
        var lastSar = 1f
        var lastStatus = RtspPlaybackStatus.IDLE
        var lastError: String? = null
        var lastFps = 0
        var lastDropped = 0
        var lastEmitted: RtspStatusState? = null

        fun emit() {
            val next = RtspStatusState(
                status = lastStatus,
                videoWidth = lastWidth,
                videoHeight = lastHeight,
                pixelWidthHeightRatio = lastSar,
                fps = lastFps,
                droppedFrames = lastDropped,
                reconnectCount = reconnectCount,
                errorMessage = lastError,
            )
            if (next != lastEmitted) {
                lastEmitted = next
                currentOnStatus(next)
            }
        }

        val listener = object : Player.Listener {
            override fun onPlaybackStateChanged(playbackState: Int) {
                when (playbackState) {
                    Player.STATE_IDLE -> {
                        if (normalizeRtspUrl(rtspUrl).isEmpty()) {
                            lastStatus = RtspPlaybackStatus.IDLE
                            lastError = null
                            lastPersistentError = null
                        }
                    }
                    Player.STATE_BUFFERING -> {
                        lastStatus = RtspPlaybackStatus.BUFFERING
                        // Keep previous error hint visible while reconnecting so user can actually read why it failed
                        lastError = lastPersistentError
                        ChickSightLogger.d(ChickSightLogger.TAG_RTSP, "State -> BUFFERING (tcp=${activeTcp == 1})")
                    }
                    Player.STATE_READY -> {
                        lastStatus = RtspPlaybackStatus.PLAYING
                        lastError = null
                        lastPersistentError = null
                        triedFallback = 0
                        ChickSightLogger.i(
                            ChickSightLogger.TAG_RTSP,
                            "State -> READY (${lastWidth}x${lastHeight}, sar=$lastSar, tcp=${activeTcp == 1})",
                        )
                    }
                    Player.STATE_ENDED -> {
                        lastStatus = RtspPlaybackStatus.BUFFERING
                        ChickSightLogger.w(ChickSightLogger.TAG_RTSP, "Live RTSP signaled ENDED — reconnecting")
                        val clean = normalizeRtspUrl(rtspUrl)
                        if (clean.isNotEmpty()) {
                            reconnectCount++
                            buildAndStartSource(clean, activeTcp == 1, reason = "eos_recover")
                        }
                    }
                }
                emit()
            }

            override fun onRenderedFirstFrame() {
                ChickSightLogger.i(
                    ChickSightLogger.TAG_RTSP,
                    "First frame rendered (${lastWidth}x${lastHeight}, tcp=${activeTcp == 1})",
                )
            }

            override fun onVideoSizeChanged(videoSize: VideoSize) {
                if (videoSize.width > 0 && videoSize.height > 0) {
                    val sar = if (videoSize.pixelWidthHeightRatio.isFinite() && videoSize.pixelWidthHeightRatio > 0f) {
                        videoSize.pixelWidthHeightRatio
                    } else {
                        1f
                    }
                    if (videoSize.width != lastWidth || videoSize.height != lastHeight || sar != lastSar) {
                        lastWidth = videoSize.width
                        lastHeight = videoSize.height
                        lastSar = sar
                        ChickSightLogger.i(
                            ChickSightLogger.TAG_RTSP,
                            "Video size changed: ${lastWidth}x${lastHeight} (SAR=$lastSar)",
                        )
                        emit()
                    }
                }
            }

            override fun onPlayerError(error: PlaybackException) {
                val tcpUsed = activeTcp == 1
                val readable = formatPlaybackError(error, tcpUsed)
                lastStatus = RtspPlaybackStatus.ERROR
                lastFps = 0
                lastError = readable
                lastPersistentError = readable
                ChickSightLogger.e(
                    ChickSightLogger.TAG_RTSP,
                    "Playback error: $readable | raw=${error.errorCodeName} (${error.cause?.message ?: error.message})",
                )
                emit()
            }
        }

        player.addListener(listener)
        onDispose {
            player.removeListener(listener)
        }
    }

    // Performance monitor & active watchdog (recovers from error, stuck BUFFERING, or frozen 0fps)
    LaunchedEffect(player, rtspUrl, forceRtpTcp, reloadNonce) {
        var prevRendered = -1
        var prevTimeMs = System.currentTimeMillis()
        var errorTicks = 0
        var bufferingTicks = 0
        var zeroFpsTicks = 0
        var retryBackoffSec = 3
        var lastPerfLogMs = 0L

        while (isActive) {
            delay(1000L)
            val isForeground = lifecycleOwner.lifecycle.currentState.isAtLeast(Lifecycle.State.STARTED)
            val clean = normalizeRtspUrl(rtspUrl)
            if (clean.isEmpty() || !isForeground) {
                errorTicks = 0
                bufferingTicks = 0
                zeroFpsTicks = 0
                continue
            }

            val state = player.playbackState
            val counters = player.videoDecoderCounters
            val nowMs = System.currentTimeMillis()
            val dtSec = ((nowMs - prevTimeMs).coerceAtLeast(250L)) / 1000.0

            val rendered = counters?.renderedOutputBufferCount ?: -1
            val dropped = counters?.droppedBufferCount ?: 0
            val measuredFps = if (state == Player.STATE_READY && rendered >= 0 && prevRendered >= 0 && rendered >= prevRendered) {
                ((rendered - prevRendered) / dtSec).roundToInt().coerceIn(0, 120)
            } else {
                0
            }
            prevRendered = rendered
            prevTimeMs = nowMs

            // Watchdog 1: Explicit player error (with automatic TCP <-> UDP fallback!)
            val currentErr = player.playerError
            if (currentErr != null) {
                errorTicks++
                bufferingTicks = 0
                zeroFpsTicks = 0
                if (errorTicks >= retryBackoffSec) {
                    errorTicks = 0
                    reconnectCount++
                    val errText = currentErr.cause?.message.orEmpty()
                    val isTransportError = errText.contains("461") ||
                        errText.contains("Unsupported", ignoreCase = true) ||
                        errText.contains("SETUP", ignoreCase = true) ||
                        errText.contains("453")
                    val nextTcp = if (forceRtpTcp && clean.startsWith("rtsp://", ignoreCase = true)) {
                        // Never bypass the local SDP-sanitizing proxy when TCP is enabled,
                        // otherwise malformed s=/SPS from reCamera will crash Media3's HandlerThread.
                        activeTcp = 1
                        true
                    } else if (isTransportError) {
                        val flipped = if (activeTcp == 1) 0 else 1
                        triedFallback = 1
                        activeTcp = flipped
                        flipped == 1
                    } else if (triedFallback == 0) {
                        val flipped = if (activeTcp == 1) 0 else 1
                        triedFallback = 1
                        activeTcp = flipped
                        flipped == 1
                    } else {
                        triedFallback = 0
                        activeTcp = if (forceRtpTcp) 1 else 0
                        forceRtpTcp
                    }
                    ChickSightLogger.w(
                        ChickSightLogger.TAG_RTSP,
                        "Watchdog retry #$reconnectCount (tcp=$nextTcp, backoff=${retryBackoffSec}s)",
                    )
                    retryBackoffSec = (retryBackoffSec * 2).coerceAtMost(12)
                    buildAndStartSource(clean, nextTcp, reason = "error_watchdog")
                }
                continue
            }
            errorTicks = 0

            // Watchdog 2: Stuck buffering >= 10s (keep TCP proxy when forceRtpTcp is enabled)
            if (state == Player.STATE_BUFFERING) {
                bufferingTicks++
                zeroFpsTicks = 0
                if (bufferingTicks >= STUCK_BUFFERING_TIMEOUT_SEC) {
                    bufferingTicks = 0
                    reconnectCount++
                    val nextTcp = if (forceRtpTcp && clean.startsWith("rtsp://", ignoreCase = true)) {
                        activeTcp = 1
                        true
                    } else if (triedFallback == 0) {
                        val flipped = if (activeTcp == 1) 0 else 1
                        triedFallback = 1
                        activeTcp = flipped
                        flipped == 1
                    } else {
                        triedFallback = 0
                        activeTcp = if (forceRtpTcp) 1 else 0
                        forceRtpTcp
                    }
                    ChickSightLogger.w(
                        ChickSightLogger.TAG_RTSP,
                        "Watchdog retry #$reconnectCount: stuck BUFFERING >= ${STUCK_BUFFERING_TIMEOUT_SEC}s (switching tcp=$nextTcp)",
                    )
                    buildAndStartSource(clean, nextTcp, reason = "buffering_watchdog")
                }
                continue
            }
            bufferingTicks = 0

            // Watchdog 3: READY state but frozen at 0fps >= 10s
            if (state == Player.STATE_READY) {
                if (measuredFps == 0) {
                    zeroFpsTicks++
                    if (zeroFpsTicks >= FROZEN_VIDEO_TIMEOUT_SEC) {
                        zeroFpsTicks = 0
                        reconnectCount++
                        ChickSightLogger.w(
                            ChickSightLogger.TAG_RTSP,
                            "Watchdog retry #$reconnectCount: video frozen 0fps >= ${FROZEN_VIDEO_TIMEOUT_SEC}s",
                        )
                        buildAndStartSource(clean, activeTcp == 1, reason = "frozen_watchdog")
                        continue
                    }
                } else {
                    zeroFpsTicks = 0
                    retryBackoffSec = 3
                }

                val vs = player.videoSize
                val sar = if (vs.pixelWidthHeightRatio.isFinite() && vs.pixelWidthHeightRatio > 0f) {
                    vs.pixelWidthHeightRatio
                } else {
                    1f
                }

                currentOnStatus(
                    RtspStatusState(
                        status = RtspPlaybackStatus.PLAYING,
                        videoWidth = vs.width,
                        videoHeight = vs.height,
                        pixelWidthHeightRatio = sar,
                        fps = measuredFps,
                        droppedFrames = dropped,
                        reconnectCount = reconnectCount,
                        errorMessage = null,
                    )
                )

                if (nowMs - lastPerfLogMs >= PERF_LOG_INTERVAL_MS) {
                    lastPerfLogMs = nowMs
                    ChickSightLogger.d(
                        ChickSightLogger.TAG_PERF,
                        "RTSP ${vs.width}x${vs.height} tcp=${activeTcp == 1} fps=$measuredFps dropped=$dropped retries=$reconnectCount",
                    )
                }
            }
        }
    }

    // Handle pause/resume cleanly with host lifecycle (rebuild stale RTSP session on resume)
    DisposableEffect(lifecycleOwner, player, rtspUrl, forceRtpTcp) {
        var pausedAtMs = 0L
        val observer = LifecycleEventObserver { _, event ->
            when (event) {
                Lifecycle.Event.ON_PAUSE -> {
                    pausedAtMs = System.currentTimeMillis()
                    player.playWhenReady = false
                }
                Lifecycle.Event.ON_RESUME -> {
                    val clean = normalizeRtspUrl(rtspUrl)
                    if (clean.isNotEmpty()) {
                        val nowMs = System.currentTimeMillis()
                        val sinceLastOpenMs = nowMs - lastOpenMsRef[0]
                        val pauseDurationMs = if (pausedAtMs > 0L) nowMs - pausedAtMs else 0L
                        val recentlyOpened = sinceLastOpenMs < 1_500L
                        if (!recentlyOpened && (player.playerError != null || player.playbackState == Player.STATE_IDLE || pauseDurationMs > 10_000L)) {
                            reconnectCount++
                            buildAndStartSource(clean, activeTcp == 1, reason = "resume_refresh")
                        } else {
                            player.playWhenReady = true
                        }
                    }
                }
                else -> Unit
            }
        }
        lifecycleOwner.lifecycle.addObserver(observer)
        onDispose {
            lifecycleOwner.lifecycle.removeObserver(observer)
        }
    }

    DisposableEffect(player, sdpProxy) {
        onDispose {
            ChickSightLogger.d(ChickSightLogger.TAG_RTSP, "Releasing ExoPlayer instance & SDP proxy")
            player.release()
            sdpProxy.stop()
        }
    }

    AndroidView(
        modifier = modifier,
        factory = { ctx ->
            (LayoutInflater.from(ctx).inflate(R.layout.rtsp_player_view, null, false) as PlayerView).apply {
                this.player = player
                useController = false
                resizeMode = AspectRatioFrameLayout.RESIZE_MODE_FIT
                keepScreenOn = true
            }
        },
        update = { view ->
            if (view.player !== player) {
                view.player = player
            }
        },
    )
}

private const val STUCK_BUFFERING_TIMEOUT_SEC = 10
private const val FROZEN_VIDEO_TIMEOUT_SEC = 10
private const val PERF_LOG_INTERVAL_MS = 10_000L
