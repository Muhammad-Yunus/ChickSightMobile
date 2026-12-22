package com.example.ui

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.AutoAwesome
import androidx.compose.material.icons.filled.CameraAlt
import androidx.compose.material.icons.filled.CloseFullscreen
import androidx.compose.material.icons.filled.OpenInFull
import androidx.compose.material.icons.filled.RestartAlt
import androidx.compose.material.icons.filled.Save
import androidx.compose.material.icons.filled.Videocam
import androidx.compose.material.icons.filled.Wifi
import androidx.compose.material.icons.filled.WifiOff
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.minimumInteractiveComponentSize
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.clipRect
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.drawText
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.rememberTextMeasurer
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.example.R
import com.example.model.BoxScaleMode
import com.example.model.CameraConfig
import com.example.model.DocBatch
import com.example.model.LineDirection
import com.example.model.LiveDetectionState
import com.example.model.MqttConnectionStatus
import com.example.model.MqttStatusState
import com.example.model.RtspPlaybackStatus
import com.example.model.RtspStatusState
import com.example.model.StreamSettings
import com.example.model.StreamSourceMode
import com.example.tracker.YoloParser
import com.example.ui.theme.CameraViewportBg
import com.example.ui.theme.CanaryAmber
import com.example.ui.theme.CanaryGoldDark
import com.example.ui.theme.CanaryYellow
import com.example.ui.theme.ChuteLime
import com.example.ui.theme.ChuteLimeStroke
import com.example.ui.theme.ControlCornerShape
import com.example.ui.theme.JetBrainsMonoFontFamily
import kotlin.math.abs
import kotlin.math.atan2
import kotlin.math.cos
import kotlin.math.hypot
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt
import kotlin.math.sin

@Composable
fun LiveCameraHero(
    config: CameraConfig,
    activeBatch: DocBatch?,
    liveFrame: LiveDetectionState?,
    displayBitmap: ImageBitmap?,
    streamSettings: StreamSettings,
    rtspStatus: RtspStatusState,
    rtspReloadNonce: Long,
    mqttStatus: MqttStatusState,
    clockSkewMs: Long,
    sessionCrossedCount: Int,
    wsConnected: Boolean,
    directWsConnected: Boolean,
    mjpegLoaded: Boolean,
    savingSnapshot: Boolean,
    onRtspStatusChange: (RtspStatusState) -> Unit,
    onSaveSnapshot: () -> Unit,
    onOpenCameraSetup: () -> Unit,
    onResetCounter: () -> Unit,
) {
    var gaugeCollapsed by remember { mutableStateOf(true) }

    val frameCount = liveFrame?.totalCount ?: 0
    val targetCapacity = activeBatch?.targetCount ?: config.targetBoxCapacity
    val fillPercent = if (targetCapacity > 0) {
        min(100, ((sessionCrossedCount.toDouble() / targetCapacity) * 100.0).roundToInt())
    } else 0

    val densityLabel = when {
        sessionCrossedCount == 0 && frameCount > 0 -> "Belum Lewat Garis"
        sessionCrossedCount == 0 -> "Menunggu Deteksi"
        sessionCrossedCount > targetCapacity -> "Melebihi Target"
        sessionCrossedCount >= targetCapacity -> "Target Tercapai"
        else -> "Menghitung DOC"
    }

    val useRtsp = streamSettings.isRtspEnabled && streamSettings.rtspUrl.isNotBlank()
    val hasAnyVideo = useRtsp && rtspStatus.status == RtspPlaybackStatus.PLAYING || displayBitmap != null
    val isStreamActive = when (streamSettings.sourceMode) {
        StreamSourceMode.RTSP_MQTT -> rtspStatus.status == RtspPlaybackStatus.PLAYING || mqttStatus.status == MqttConnectionStatus.CONNECTED
        StreamSourceMode.RTSP_WS -> rtspStatus.status == RtspPlaybackStatus.PLAYING || wsConnected
        StreamSourceMode.WS_LEGACY -> directWsConnected || mjpegLoaded || (wsConnected && liveFrame != null)
    }
    val effectiveDirection = remember(config.lineDirection, config.lineOrientation) {
        YoloParser.normalizeLineDirection(config.lineDirection, config.lineOrientation)
    }
    val configuredLine = remember(config.lineOrientation, config.linePosition, config.lineDirection) {
        YoloParser.configToCountingLine(config)
    }
    val isMqttStale = streamSettings.sourceMode == StreamSourceMode.RTSP_MQTT && mqttStatus.isStale
    val textMeasurer = rememberTextMeasurer()
    val boxLabelStyle = remember {
        TextStyle(
            color = Color(0xFF0A0A0A),
            fontSize = 10.sp,
            fontWeight = FontWeight.Bold,
            fontFamily = JetBrainsMonoFontFamily,
        )
    }
    val staleTag = stringResource(R.string.box_status_stale)

    val topBadgeText = when (streamSettings.sourceMode) {
        StreamSourceMode.RTSP_MQTT, StreamSourceMode.RTSP_WS -> {
            val resLabel = if (rtspStatus.videoHeight >= 1000) "1080p" else if (rtspStatus.videoHeight > 0) "${rtspStatus.videoHeight}p" else ""
            when (rtspStatus.status) {
                RtspPlaybackStatus.PLAYING -> {
                    val fpsPart = if (rtspStatus.fps > 0) "${rtspStatus.fps}fps" else "Live"
                    val videoText = if (resLabel.isNotEmpty()) "RTSP $resLabel · $fpsPart" else "RTSP · $fpsPart"
                    val boxPart = when {
                        isMqttStale -> " · $staleTag"
                        streamSettings.sourceMode == StreamSourceMode.RTSP_MQTT && mqttStatus.status == MqttConnectionStatus.CONNECTED -> {
                            if (mqttStatus.messagesPerSec > 0.0) " · Box %.1ffps".format(mqttStatus.messagesPerSec) else " · MQTT OK"
                        }
                        streamSettings.sourceMode == StreamSourceMode.RTSP_MQTT && mqttStatus.status == MqttConnectionStatus.CONNECTING -> " · MQTT..."
                        streamSettings.sourceMode == StreamSourceMode.RTSP_MQTT -> " · MQTT Off"
                        wsConnected -> " · WS OK"
                        else -> ""
                    }
                    videoText + boxPart
                }
                RtspPlaybackStatus.BUFFERING -> stringResource(R.string.rtsp_status_buffering)
                RtspPlaybackStatus.ERROR -> rtspStatus.errorMessage ?: stringResource(R.string.rtsp_status_error)
                RtspPlaybackStatus.IDLE -> stringResource(R.string.rtsp_status_idle)
            }
        }
        StreamSourceMode.WS_LEGACY -> when {
            directWsConnected || (wsConnected && liveFrame != null) -> "Kamera Terhubung"
            mjpegLoaded -> "Kamera Aktif"
            wsConnected -> "Kamera Offline · Server OK"
            else -> "${config.name} · Offline"
        }
    }

    Surface(
        modifier = Modifier
            .fillMaxWidth()
            .heightIn(min = 250.dp, max = 360.dp),
        shape = RoundedCornerShape(26.dp),
        color = CameraViewportBg,
        shadowElevation = 6.dp,
    ) {
        Box(modifier = Modifier.fillMaxSize()) {
            // 1. Live Video Feed (Media3 RTSP H264 30fps or Legacy Bitmap/MJPEG or Grid Fallback)
            when {
                useRtsp -> {
                    RtspVideoSurface(
                        rtspUrl = streamSettings.rtspUrl,
                        forceRtpTcp = streamSettings.forceRtpTcp,
                        reloadNonce = rtspReloadNonce,
                        modifier = Modifier.fillMaxSize(),
                        onStatusChange = onRtspStatusChange,
                    )
                    if (rtspStatus.status == RtspPlaybackStatus.BUFFERING) {
                        Box(
                            modifier = Modifier.fillMaxSize(),
                            contentAlignment = Alignment.Center,
                        ) {
                            CircularProgressIndicator(
                                color = CanaryYellow,
                                strokeWidth = 3.dp,
                                modifier = Modifier.size(34.dp),
                            )
                        }
                    }
                }
                displayBitmap != null -> {
                    Image(
                        bitmap = displayBitmap,
                        contentDescription = stringResource(R.string.cd_rtsp_video),
                        contentScale = ContentScale.Fit,
                        modifier = Modifier.fillMaxSize(),
                    )
                }
                else -> {
                    Canvas(modifier = Modifier.fillMaxSize()) {
                        drawRect(
                            brush = Brush.radialGradient(
                                colors = listOf(Color(0x18FACC15), Color.Transparent),
                                center = Offset(size.width * 0.5f, size.height * 0.25f),
                                radius = size.width * 0.65f,
                            )
                        )
                        val step = 32.dp.toPx()
                        var x = 0f
                        while (x < size.width) {
                            drawLine(
                                color = Color.White.copy(alpha = 0.04f),
                                start = Offset(x, 0f),
                                end = Offset(x, size.height),
                                strokeWidth = 1f,
                            )
                            x += step
                        }
                        var y = 0f
                        while (y < size.height) {
                            drawLine(
                                color = Color.White.copy(alpha = 0.04f),
                                start = Offset(0f, y),
                                end = Offset(size.width, y),
                                strokeWidth = 1f,
                            )
                            y += step
                        }
                    }
                }
            }

            // 2. Top/Bottom Scrims for readability
            Box(
                modifier = Modifier
                    .fillMaxSize()
                    .background(
                        Brush.verticalGradient(
                            colors = listOf(
                                Color.Black.copy(alpha = 0.58f),
                                Color.Transparent,
                                Color.Black.copy(alpha = 0.64f),
                            )
                        )
                    )
            )

            // 3. Precision Counting Line & Bounding Boxes Canvas (aligned strictly to actual video content bounds)
            Canvas(modifier = Modifier.fillMaxSize()) {
                val w = size.width
                val h = size.height
                val mediaW: Float
                val mediaH: Float
                val hasMediaRatio: Boolean
                when {
                    useRtsp && rtspStatus.videoWidth > 0 && rtspStatus.videoHeight > 0 -> {
                        val sar = rtspStatus.pixelWidthHeightRatio.coerceAtLeast(0.1f)
                        mediaW = rtspStatus.videoWidth.toFloat() * sar
                        mediaH = rtspStatus.videoHeight.toFloat()
                        hasMediaRatio = true
                    }
                    useRtsp -> {
                        mediaW = 1920f
                        mediaH = 1080f
                        hasMediaRatio = true
                    }
                    displayBitmap != null && displayBitmap.width > 0 && displayBitmap.height > 0 -> {
                        mediaW = displayBitmap.width.toFloat()
                        mediaH = displayBitmap.height.toFloat()
                        hasMediaRatio = true
                    }
                    liveFrame != null && liveFrame.frameWidth > 0 && liveFrame.frameHeight > 0 -> {
                        mediaW = liveFrame.frameWidth.toFloat()
                        mediaH = liveFrame.frameHeight.toFloat()
                        hasMediaRatio = true
                    }
                    else -> {
                        mediaW = w
                        mediaH = h
                        hasMediaRatio = false
                    }
                }

                val scale = if (hasMediaRatio) min(w / mediaW, h / mediaH) else 1f
                val drawW = if (hasMediaRatio) mediaW * scale else w
                val drawH = if (hasMediaRatio) mediaH * scale else h
                val offsetX = (w - drawW) / 2f
                val offsetY = (h - drawH) / 2f

                clipRect(offsetX, offsetY, offsetX + drawW, offsetY + drawH) {
                    val x1 = offsetX + configuredLine.x1.toFloat() * drawW
                    val y1 = offsetY + configuredLine.y1.toFloat() * drawH
                    val x2 = offsetX + configuredLine.x2.toFloat() * drawW
                    val y2 = offsetY + configuredLine.y2.toFloat() * drawH
                    val dx = x2 - x1
                    val dy = y2 - y1
                    val len = hypot(dx, dy)

                    if (len > 2f) {
                        val ux = dx / len
                        val uy = dy / len
                        val (nxD, nyD) = YoloParser.getLineCountingNormal(configuredLine, effectiveDirection)
                        val nx = nxD.toFloat()
                        val ny = nyD.toFloat()
                        val span = max(drawW, drawH) * 2.5f

                        val zonePath = Path().apply {
                            moveTo(x1 - ux * span, y1 - uy * span)
                            lineTo(x2 + ux * span, y2 + uy * span)
                            lineTo(x2 + ux * span + nx * span, y2 + uy * span + ny * span)
                            lineTo(x1 - ux * span + nx * span, y1 - uy * span + ny * span)
                            close()
                        }
                        drawPath(zonePath, color = ChuteLimeStroke.copy(alpha = 0.14f))

                        // Directional arrow across counting line
                        val mx = (x1 + x2) / 2f
                        val my = (y1 + y2) / 2f
                        val aStart = Offset(mx - nx * 20f, my - ny * 20f)
                        val aEnd = Offset(mx + nx * 30f, my + ny * 30f)
                        val headLen = 14f
                        val angle = atan2(aEnd.y - aStart.y, aEnd.x - aStart.x)
                        val wing1 = Offset(
                            aEnd.x - headLen * cos(angle - Math.PI / 6.0).toFloat(),
                            aEnd.y - headLen * sin(angle - Math.PI / 6.0).toFloat(),
                        )
                        val wing2 = Offset(
                            aEnd.x - headLen * cos(angle + Math.PI / 6.0).toFloat(),
                            aEnd.y - headLen * sin(angle + Math.PI / 6.0).toFloat(),
                        )
                        drawLine(Color(0xCC0F172A), aStart, aEnd, strokeWidth = 8f, cap = StrokeCap.Round)
                        drawLine(Color(0xCC0F172A), aEnd, wing1, strokeWidth = 8f, cap = StrokeCap.Round)
                        drawLine(Color(0xCC0F172A), aEnd, wing2, strokeWidth = 8f, cap = StrokeCap.Round)
                        drawLine(ChuteLime, aStart, aEnd, strokeWidth = 4f, cap = StrokeCap.Round)
                        drawLine(ChuteLime, aEnd, wing1, strokeWidth = 4f, cap = StrokeCap.Round)
                        drawLine(ChuteLime, aEnd, wing2, strokeWidth = 4f, cap = StrokeCap.Round)
                    }

                    // Counting Line
                    drawLine(Color(0xBF0F172A), Offset(x1, y1), Offset(x2, y2), strokeWidth = 9f)
                    drawLine(CanaryYellow, Offset(x1, y1), Offset(x2, y2), strokeWidth = 5f)

                    val c1 = Offset(
                        x1.coerceIn(offsetX + 8f, offsetX + drawW - 8f),
                        y1.coerceIn(offsetY + 8f, offsetY + drawH - 8f),
                    )
                    drawCircle(Color(0xFF18181B), radius = 9f, center = c1)
                    drawCircle(CanaryYellow, radius = 9f, center = c1, style = Stroke(width = 4f))
                    val c2 = Offset(
                        x2.coerceIn(offsetX + 8f, offsetX + drawW - 8f),
                        y2.coerceIn(offsetY + 8f, offsetY + drawH - 8f),
                    )
                    drawCircle(Color(0xFF18181B), radius = 9f, center = c2)
                    drawCircle(CanaryYellow, radius = 9f, center = c2, style = Stroke(width = 4f))

                    // Bounding Boxes & label/track/confidence pills (hidden when MQTT stream is stale)
                    if (!isMqttStale) liveFrame?.boxes?.forEach { box ->
                        val bx = offsetX + box.x.toFloat() * drawW
                        val by = offsetY + box.y.toFloat() * drawH
                        val bw = max(16f, box.w.toFloat() * drawW)
                        val bh = max(16f, box.h.toFloat() * drawH)
                        val strokeColor = if (box.pastLine) ChuteLime else CanaryYellow
                        val fillColor = if (box.pastLine) ChuteLimeStroke.copy(alpha = 0.16f) else CanaryYellow.copy(alpha = 0.10f)

                        drawRoundRect(
                            color = fillColor,
                            topLeft = Offset(bx, by),
                            size = Size(bw, bh),
                            cornerRadius = CornerRadius(8f, 8f),
                        )
                        drawRoundRect(
                            color = strokeColor,
                            topLeft = Offset(bx, by),
                            size = Size(bw, bh),
                            cornerRadius = CornerRadius(8f, 8f),
                            style = Stroke(width = if (box.pastLine) 5f else 4f),
                        )

                        if (bw >= 30f) {
                            val confPct = if (box.conf.isFinite()) (box.conf * 100.0).roundToInt().coerceIn(0, 100) else 0
                            val track = box.trackId?.trim().orEmpty()
                            val clsName = box.label.trim().take(10)
                            val label = when {
                                track.isNotEmpty() && clsName.isNotEmpty() -> "#$track $clsName ${confPct}%"
                                track.isNotEmpty() -> "#$track · ${confPct}%"
                                else -> "$clsName ${confPct}%".trim()
                            }
                            val measured = textMeasurer.measure(text = label, style = boxLabelStyle)
                            val pillW = measured.size.width + 12f
                            val pillH = measured.size.height + 6f
                            val pillX = bx.coerceIn(offsetX + 2f, max(offsetX + 2f, offsetX + drawW - pillW - 2f))
                            val pillY = if (by - pillH - 4f >= offsetY + 2f) by - pillH - 4f else by + 4f

                            drawRoundRect(
                                color = strokeColor,
                                topLeft = Offset(pillX, pillY),
                                size = Size(pillW, pillH),
                                cornerRadius = CornerRadius(6f, 6f),
                            )
                            drawText(
                                textLayoutResult = measured,
                                topLeft = Offset(pillX + 6f, pillY + 3f),
                            )
                        }
                    }
                }
            }

            // 4. Overlay Controls & Floating Gauge
            Column(
                modifier = Modifier
                    .fillMaxSize()
                    .padding(14.dp),
                verticalArrangement = Arrangement.SpaceBetween,
            ) {
                // Top Overlay Row
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Box(
                        modifier = Modifier
                            .weight(1f)
                            .padding(end = 8.dp),
                        contentAlignment = Alignment.CenterStart,
                    ) {
                        Surface(
                            shape = CircleShape,
                            color = Color.Black.copy(alpha = 0.62f),
                            modifier = Modifier
                                .height(36.dp)
                                .border(1.dp, Color.White.copy(alpha = 0.14f), CircleShape),
                        ) {
                            Row(
                                modifier = Modifier.padding(horizontal = 12.dp),
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(6.dp),
                            ) {
                                Icon(
                                    imageVector = when {
                                        useRtsp && rtspStatus.status == RtspPlaybackStatus.PLAYING -> Icons.Filled.Videocam
                                        isStreamActive -> Icons.Filled.Wifi
                                        else -> Icons.Filled.WifiOff
                                    },
                                    contentDescription = null,
                                    tint = if (isStreamActive) CanaryYellow else Color(0xFFA3A3A3),
                                    modifier = Modifier.size(14.dp),
                                )
                                Text(
                                    text = topBadgeText,
                                    style = MaterialTheme.typography.labelMedium.copy(
                                        fontFamily = if (useRtsp) JetBrainsMonoFontFamily else MaterialTheme.typography.labelMedium.fontFamily,
                                        fontSize = 11.sp,
                                    ),
                                    color = Color.White,
                                    maxLines = 1,
                                    overflow = TextOverflow.Ellipsis,
                                )
                            }
                        }
                    }

                    Row(
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        if (liveFrame != null) {
                            Surface(
                                shape = ControlCornerShape,
                                color = CanaryYellow,
                                modifier = Modifier
                                    .height(48.dp)
                                    .clip(ControlCornerShape)
                                    .clickable(enabled = !savingSnapshot) { onSaveSnapshot() }
                                    .testTag("hero_save_snapshot_button"),
                            ) {
                                Row(
                                    modifier = Modifier.padding(horizontal = 14.dp),
                                    verticalAlignment = Alignment.CenterVertically,
                                    horizontalArrangement = Arrangement.spacedBy(5.dp),
                                ) {
                                    Icon(
                                        Icons.Filled.Save,
                                        contentDescription = stringResource(R.string.cd_snapshot),
                                        tint = Color(0xFF0A0A0A),
                                        modifier = Modifier.size(15.dp),
                                    )
                                    Text(
                                        text = if (savingSnapshot) "Simpan..." else "Simpan",
                                        style = MaterialTheme.typography.labelMedium,
                                        fontWeight = FontWeight.Bold,
                                        color = Color(0xFF0A0A0A),
                                        maxLines = 1,
                                    )
                                }
                            }
                        }

                        Surface(
                            shape = ControlCornerShape,
                            color = Color.Black.copy(alpha = 0.60f),
                            modifier = Modifier
                                .size(48.dp)
                                .clip(ControlCornerShape)
                                .border(1.dp, Color.White.copy(alpha = 0.14f), ControlCornerShape)
                                .clickable { onOpenCameraSetup() }
                                .testTag("hero_open_camera_button"),
                        ) {
                            Box(contentAlignment = Alignment.Center) {
                                Icon(
                                    imageVector = Icons.Filled.CameraAlt,
                                    contentDescription = stringResource(R.string.cd_camera_settings),
                                    tint = CanaryYellow,
                                    modifier = Modifier.size(20.dp),
                                )
                            }
                        }

                        Surface(
                            shape = ControlCornerShape,
                            color = Color.Black.copy(alpha = 0.60f),
                            modifier = Modifier
                                .size(48.dp)
                                .clip(ControlCornerShape)
                                .border(1.dp, Color.White.copy(alpha = 0.14f), ControlCornerShape)
                                .clickable { onResetCounter() }
                                .testTag("hero_reset_counter_button"),
                        ) {
                            Box(contentAlignment = Alignment.Center) {
                                Icon(
                                    imageVector = Icons.Filled.RestartAlt,
                                    contentDescription = stringResource(R.string.cd_reset_counter),
                                    tint = CanaryYellow,
                                    modifier = Modifier.size(20.dp),
                                )
                            }
                        }
                    }
                }

                // Center area: expanded floating gauge only (collapsed by default so RTSP video stays unobstructed)
                Box(
                    modifier = Modifier
                        .fillMaxWidth()
                        .weight(1f),
                    contentAlignment = Alignment.Center,
                ) {
                    if (!gaugeCollapsed) {
                        Surface(
                            shape = RoundedCornerShape(22.dp),
                            color = MaterialTheme.colorScheme.surface.copy(alpha = 0.92f),
                            shadowElevation = 10.dp,
                            modifier = Modifier
                                .width(210.dp)
                                .border(1.dp, Color.White.copy(alpha = 0.25f), RoundedCornerShape(22.dp)),
                        ) {
                            Column(
                                modifier = Modifier.padding(16.dp),
                                horizontalAlignment = Alignment.CenterHorizontally,
                            ) {
                                Row(
                                    modifier = Modifier.fillMaxWidth(),
                                    horizontalArrangement = Arrangement.SpaceBetween,
                                    verticalAlignment = Alignment.CenterVertically,
                                ) {
                                    Row(
                                        verticalAlignment = Alignment.CenterVertically,
                                        horizontalArrangement = Arrangement.spacedBy(6.dp),
                                    ) {
                                        Icon(
                                            Icons.Filled.AutoAwesome,
                                            contentDescription = null,
                                            tint = CanaryAmber,
                                            modifier = Modifier.size(15.dp),
                                        )
                                        Text(
                                            text = "DOC Prosotan",
                                            style = MaterialTheme.typography.titleSmall,
                                            fontWeight = FontWeight.SemiBold,
                                        )
                                    }
                                    Box(
                                        modifier = Modifier
                                            .minimumInteractiveComponentSize()
                                            .size(30.dp)
                                            .clip(CircleShape)
                                            .background(MaterialTheme.colorScheme.surfaceVariant)
                                            .clickable { gaugeCollapsed = true }
                                            .testTag("hero_collapse_gauge_button"),
                                        contentAlignment = Alignment.Center,
                                    ) {
                                        Icon(
                                            Icons.Filled.CloseFullscreen,
                                            contentDescription = stringResource(R.string.cd_collapse_overlay),
                                            modifier = Modifier.size(14.dp),
                                            tint = MaterialTheme.colorScheme.onSurfaceVariant,
                                        )
                                    }
                                }

                                Spacer(modifier = Modifier.height(8.dp))

                                Box(
                                    modifier = Modifier.size(126.dp),
                                    contentAlignment = Alignment.Center,
                                ) {
                                    val trackColor = MaterialTheme.colorScheme.outline
                                    Canvas(modifier = Modifier.fillMaxSize()) {
                                        val strokePx = 10.dp.toPx()
                                        val arcSize = Size(size.width - strokePx, size.height - strokePx)
                                        val topLeft = Offset(strokePx / 2f, strokePx / 2f)
                                        drawArc(
                                            color = trackColor,
                                            startAngle = 140f,
                                            sweepAngle = 260f,
                                            useCenter = false,
                                            topLeft = topLeft,
                                            size = arcSize,
                                            style = Stroke(width = strokePx, cap = StrokeCap.Round),
                                        )
                                        drawArc(
                                            color = CanaryAmber,
                                            startAngle = 140f,
                                            sweepAngle = 260f * (fillPercent / 100f),
                                            useCenter = false,
                                            topLeft = topLeft,
                                            size = arcSize,
                                            style = Stroke(width = strokePx, cap = StrokeCap.Round),
                                        )
                                    }
                                    Column(horizontalAlignment = Alignment.CenterHorizontally) {
                                        Text(
                                            text = "$fillPercent%",
                                            style = MaterialTheme.typography.headlineMedium,
                                            fontWeight = FontWeight.Bold,
                                        )
                                        Text(
                                            text = densityLabel,
                                            style = MaterialTheme.typography.labelSmall,
                                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                                        )
                                        Text(
                                            text = "$sessionCrossedCount / $targetCapacity",
                                            style = MaterialTheme.typography.labelSmall.copy(
                                                fontFamily = JetBrainsMonoFontFamily,
                                                fontWeight = FontWeight.Bold,
                                                fontSize = 11.sp,
                                            ),
                                            color = CanaryGoldDark,
                                        )
                                    }
                                }
                            }
                        }
                    }
                }

                // Bottom Overlay Section
                Column(
                    modifier = Modifier.fillMaxWidth(),
                    verticalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    if (gaugeCollapsed) {
                        Box(
                            modifier = Modifier.fillMaxWidth(),
                            contentAlignment = Alignment.CenterEnd,
                        ) {
                            Surface(
                                shape = ControlCornerShape,
                                color = MaterialTheme.colorScheme.surface.copy(alpha = 0.92f),
                                shadowElevation = 6.dp,
                                modifier = Modifier
                                    .height(48.dp)
                                    .clip(ControlCornerShape)
                                    .clickable { gaugeCollapsed = false }
                                    .testTag("hero_expand_gauge_button"),
                            ) {
                                Row(
                                    modifier = Modifier.padding(horizontal = 14.dp),
                                    verticalAlignment = Alignment.CenterVertically,
                                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                                ) {
                                    Icon(Icons.Filled.AutoAwesome, contentDescription = null, tint = CanaryAmber, modifier = Modifier.size(16.dp))
                                    Text(
                                        text = "$sessionCrossedCount/$targetCapacity ($fillPercent%)",
                                        style = MaterialTheme.typography.labelLarge.copy(fontFamily = JetBrainsMonoFontFamily),
                                    )
                                    Icon(
                                        Icons.Filled.OpenInFull,
                                        contentDescription = stringResource(R.string.cd_expand_overlay),
                                        modifier = Modifier.size(15.dp),
                                    )
                                }
                            }
                        }
                    }

                    // Bottom Helper Bar
                    val scaleTag = if (streamSettings.boxScaleMode == BoxScaleMode.LETTERBOX) "Letterbox" else "Stretch"
                    val showSkew = abs(clockSkewMs) > 2_000L
                    when {
                        !useRtsp && !hasAnyVideo && liveFrame == null -> {
                            Text(
                                text = if (streamSettings.isRtspEnabled) {
                                    stringResource(R.string.camera_no_rtsp_video)
                                } else {
                                    "Kamera offline · Ketuk 'Kamera' untuk hubungkan."
                                },
                                style = MaterialTheme.typography.bodySmall,
                                color = Color(0xFFD4D4D8),
                            )
                        }
                        useRtsp -> {
                            val inferText = if ((liveFrame?.inferenceMs ?: 0.0) > 0.0) {
                                " · ${(liveFrame?.inferenceMs ?: 0.0).roundToInt()}ms"
                            } else ""
                            val skewText = if (showSkew) " · skew ${clockSkewMs}ms" else ""
                            val dropText = if (rtspStatus.droppedFrames > 0) " · drop ${rtspStatus.droppedFrames}" else ""
                            val errText = if (mqttStatus.parseErrors > 0L) " · err ${mqttStatus.parseErrors}" else ""
                            val staleHint = if (isMqttStale && mqttStatus.lastMessageAgeMs > 0L) {
                                " · ${staleTag} (${mqttStatus.lastMessageAgeMs / 1000L}s)"
                            } else ""
                            Row(
                                modifier = Modifier.fillMaxWidth(),
                                horizontalArrangement = Arrangement.SpaceBetween,
                                verticalAlignment = Alignment.CenterVertically,
                            ) {
                                Text(
                                    text = "$scaleTag$inferText$skewText$dropText$errText$staleHint",
                                    style = MaterialTheme.typography.labelSmall.copy(fontFamily = JetBrainsMonoFontFamily),
                                    color = if (isMqttStale || mqttStatus.parseErrors > 0L) CanaryYellow else Color(0xFFE4E4E7),
                                    maxLines = 1,
                                    overflow = TextOverflow.Ellipsis,
                                    modifier = Modifier
                                        .weight(1f)
                                        .padding(end = 8.dp),
                                )
                                Surface(
                                    shape = CircleShape,
                                    color = Color.Black.copy(alpha = 0.65f),
                                    modifier = Modifier.border(1.dp, Color.White.copy(alpha = 0.14f), CircleShape),
                                ) {
                                    Text(
                                        text = "Di layar: $frameCount",
                                        style = MaterialTheme.typography.labelSmall.copy(fontFamily = JetBrainsMonoFontFamily),
                                        fontWeight = FontWeight.SemiBold,
                                        color = CanaryYellow,
                                        maxLines = 1,
                                        modifier = Modifier.padding(horizontal = 10.dp, vertical = 5.dp),
                                    )
                                }
                            }
                        }
                        liveFrame?.missingImage == true -> {
                            Row(
                                modifier = Modifier.fillMaxWidth(),
                                horizontalArrangement = Arrangement.SpaceBetween,
                                verticalAlignment = Alignment.CenterVertically,
                            ) {
                                Text(
                                    text = "Mode cepat aktif (video mati).",
                                    style = MaterialTheme.typography.bodySmall,
                                    color = CanaryYellow.copy(alpha = 0.90f),
                                    maxLines = 1,
                                    overflow = TextOverflow.Ellipsis,
                                    modifier = Modifier
                                        .weight(1f)
                                        .padding(end = 8.dp),
                                )
                                Surface(
                                    shape = CircleShape,
                                    color = Color.Black.copy(alpha = 0.65f),
                                    modifier = Modifier.border(1.dp, Color.White.copy(alpha = 0.14f), CircleShape),
                                ) {
                                    Text(
                                        text = "Di layar: $frameCount",
                                        style = MaterialTheme.typography.labelSmall.copy(fontFamily = JetBrainsMonoFontFamily),
                                        fontWeight = FontWeight.SemiBold,
                                        color = CanaryYellow,
                                        maxLines = 1,
                                        modifier = Modifier.padding(horizontal = 10.dp, vertical = 5.dp),
                                    )
                                }
                            }
                        }
                        else -> {
                            val dirText = when (effectiveDirection) {
                                LineDirection.TOP_TO_BOTTOM -> "Atas → Bawah"
                                LineDirection.BOTTOM_TO_TOP -> "Bawah → Atas"
                                LineDirection.LEFT_TO_RIGHT -> "Kiri → Kanan"
                                LineDirection.RIGHT_TO_LEFT -> "Kanan → Kiri"
                            }
                            Row(
                                modifier = Modifier.fillMaxWidth(),
                                horizontalArrangement = Arrangement.SpaceBetween,
                                verticalAlignment = Alignment.CenterVertically,
                            ) {
                                Text(
                                    text = "${activeBatch?.batchCode ?: "Sesi Default"} · Garis $dirText",
                                    style = MaterialTheme.typography.labelSmall,
                                    color = Color(0xFFE4E4E7),
                                    maxLines = 1,
                                    overflow = TextOverflow.Ellipsis,
                                    modifier = Modifier
                                        .weight(1f)
                                        .padding(end = 8.dp),
                                )
                                if (liveFrame != null) {
                                    Surface(
                                        shape = CircleShape,
                                        color = Color.Black.copy(alpha = 0.65f),
                                        modifier = Modifier.border(1.dp, Color.White.copy(alpha = 0.14f), CircleShape),
                                    ) {
                                        Text(
                                            text = "Di layar: $frameCount",
                                            style = MaterialTheme.typography.labelSmall.copy(fontFamily = JetBrainsMonoFontFamily),
                                            fontWeight = FontWeight.SemiBold,
                                            color = CanaryYellow,
                                            maxLines = 1,
                                            modifier = Modifier.padding(horizontal = 10.dp, vertical = 5.dp),
                                        )
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
