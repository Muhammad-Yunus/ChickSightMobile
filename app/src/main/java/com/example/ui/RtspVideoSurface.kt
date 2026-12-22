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
import androidx.media3.exoplayer.rtsp.RtspMediaSource
import androidx.media3.ui.AspectRatioFrameLayout
import androidx.media3.ui.PlayerView
import com.example.R
import com.example.model.RtspPlaybackStatus
import com.example.model.RtspStatusState
import com.example.util.ChickSightLogger
import kotlinx.coroutines.delay
import kotlinx.coroutines.isActive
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

    val player = remember {
        val renderersFactory = DefaultRenderersFactory(context)
            .setEnableDecoderFallback(true)
            .setExtensionRendererMode(DefaultRenderersFactory.EXTENSION_RENDERER_MODE_OFF)

        val loadControl = DefaultLoadControl.Builder()
            .setBufferDurationsMs(
                /* minBufferMs = */ 200,
                /* maxBufferMs = */ 800,
                /* bufferForPlaybackMs = */ 100,
                /* bufferForPlaybackAfterRebufferMs = */ 200,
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
                playWhenReady = true
                repeatMode = Player.REPEAT_MODE_OFF
            }
    }

    fun redactRtspUrl(url: String): String =
        url.replace(Regex("://([^:@/]+):([^@/]+)@"), "://$1:***@")

    fun buildAndStartSource(targetUrl: String, tcp: Boolean, reason: String) {
        val clean = targetUrl.trim()
        if (clean.isEmpty()) {
            player.stop()
            player.clearMediaItems()
            currentOnStatus(RtspStatusState(status = RtspPlaybackStatus.IDLE))
            return
        }
        ChickSightLogger.i(
            ChickSightLogger.TAG_RTSP,
            "Opening RTSP ($reason, tcp=$tcp): ${redactRtspUrl(clean)}",
        )
        try {
            val mediaSource = RtspMediaSource.Factory()
                .setForceUseRtpTcp(tcp)
                .setTimeoutMs(6_000L)
                .createMediaSource(MediaItem.fromUri(clean))
            player.setMediaSource(mediaSource)
            player.prepare()
            player.playWhenReady = true
        } catch (e: Exception) {
            val msg = e.message?.take(100) ?: "Alamat RTSP tidak valid"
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

    LaunchedEffect(rtspUrl, forceRtpTcp, reloadNonce) {
        val clean = rtspUrl.trim()
        if (clean.isEmpty()) {
            player.stop()
            player.clearMediaItems()
            currentOnStatus(RtspStatusState(status = RtspPlaybackStatus.IDLE))
            return@LaunchedEffect
        }
        currentOnStatus(
            RtspStatusState(
                status = RtspPlaybackStatus.BUFFERING,
                reconnectCount = reconnectCount,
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
                        if (rtspUrl.isBlank()) {
                            lastStatus = RtspPlaybackStatus.IDLE
                            lastError = null
                        }
                    }
                    Player.STATE_BUFFERING -> {
                        lastStatus = RtspPlaybackStatus.BUFFERING
                        lastError = null
                        ChickSightLogger.d(ChickSightLogger.TAG_RTSP, "State -> BUFFERING")
                    }
                    Player.STATE_READY -> {
                        lastStatus = RtspPlaybackStatus.PLAYING
                        lastError = null
                        ChickSightLogger.i(
                            ChickSightLogger.TAG_RTSP,
                            "State -> READY (${lastWidth}x${lastHeight}, sar=$lastSar)",
                        )
                    }
                    Player.STATE_ENDED -> {
                        lastStatus = RtspPlaybackStatus.BUFFERING
                        ChickSightLogger.w(ChickSightLogger.TAG_RTSP, "Live RTSP signaled ENDED — reconnecting")
                        if (rtspUrl.isNotBlank()) {
                            reconnectCount++
                            buildAndStartSource(rtspUrl, forceRtpTcp, reason = "eos_recover")
                        }
                    }
                }
                emit()
            }

            override fun onRenderedFirstFrame() {
                ChickSightLogger.i(
                    ChickSightLogger.TAG_RTSP,
                    "First frame rendered (${lastWidth}x${lastHeight}, tcp=$forceRtpTcp)",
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
                lastStatus = RtspPlaybackStatus.ERROR
                lastFps = 0
                val readable = error.errorCodeName
                    .replace("ERROR_CODE_", "")
                    .replace("_", " ")
                    .lowercase()
                    .replaceFirstChar { it.uppercase() }
                lastError = readable
                ChickSightLogger.e(
                    ChickSightLogger.TAG_RTSP,
                    "Playback error: ${error.errorCodeName} (${error.cause?.message ?: error.message})",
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
    LaunchedEffect(player, rtspUrl, forceRtpTcp) {
        var prevRendered = -1
        var prevTimeMs = System.currentTimeMillis()
        var errorTicks = 0
        var bufferingTicks = 0
        var zeroFpsTicks = 0
        var retryBackoffSec = 2
        var lastPerfLogMs = 0L

        while (isActive) {
            delay(1000L)
            val isForeground = lifecycleOwner.lifecycle.currentState.isAtLeast(Lifecycle.State.STARTED)
            val clean = rtspUrl.trim()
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

            // Watchdog 1: Explicit player error
            if (player.playerError != null) {
                errorTicks++
                bufferingTicks = 0
                zeroFpsTicks = 0
                if (errorTicks >= retryBackoffSec) {
                    errorTicks = 0
                    reconnectCount++
                    ChickSightLogger.w(
                        ChickSightLogger.TAG_RTSP,
                        "Watchdog retry #$reconnectCount after error (backoff=${retryBackoffSec}s)",
                    )
                    retryBackoffSec = (retryBackoffSec * 2).coerceAtMost(10)
                    buildAndStartSource(clean, forceRtpTcp, reason = "error_watchdog")
                }
                continue
            }
            errorTicks = 0

            // Watchdog 2: Stuck buffering >= 8s
            if (state == Player.STATE_BUFFERING) {
                bufferingTicks++
                zeroFpsTicks = 0
                if (bufferingTicks >= STUCK_BUFFERING_TIMEOUT_SEC) {
                    bufferingTicks = 0
                    reconnectCount++
                    ChickSightLogger.w(
                        ChickSightLogger.TAG_RTSP,
                        "Watchdog retry #$reconnectCount: stuck BUFFERING >= ${STUCK_BUFFERING_TIMEOUT_SEC}s",
                    )
                    buildAndStartSource(clean, forceRtpTcp, reason = "buffering_watchdog")
                }
                continue
            }
            bufferingTicks = 0

            // Watchdog 3: READY state but frozen at 0fps >= 8s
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
                        buildAndStartSource(clean, forceRtpTcp, reason = "frozen_watchdog")
                        continue
                    }
                } else {
                    zeroFpsTicks = 0
                    retryBackoffSec = 2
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
                        "RTSP ${vs.width}x${vs.height} fps=$measuredFps dropped=$dropped retries=$reconnectCount",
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
                    val clean = rtspUrl.trim()
                    if (clean.isNotEmpty()) {
                        val pauseDurationMs = if (pausedAtMs > 0L) System.currentTimeMillis() - pausedAtMs else 0L
                        if (player.playerError != null || player.playbackState == Player.STATE_IDLE || pauseDurationMs > 10_000L) {
                            reconnectCount++
                            buildAndStartSource(clean, forceRtpTcp, reason = "resume_refresh")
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

    DisposableEffect(player) {
        onDispose {
            ChickSightLogger.d(ChickSightLogger.TAG_RTSP, "Releasing ExoPlayer instance")
            player.release()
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

private const val STUCK_BUFFERING_TIMEOUT_SEC = 8
private const val FROZEN_VIDEO_TIMEOUT_SEC = 8
private const val PERF_LOG_INTERVAL_MS = 10_000L
