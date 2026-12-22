package com.example.ui

import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.detectDragGestures
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.automirrored.filled.ArrowForward
import androidx.compose.material.icons.filled.Add
import androidx.compose.material.icons.filled.ArrowDownward
import androidx.compose.material.icons.filled.ArrowUpward
import androidx.compose.material.icons.filled.CameraAlt
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.CheckCircle
import androidx.compose.material.icons.filled.Delete
import androidx.compose.material.icons.filled.Dns
import androidx.compose.material.icons.filled.Download
import androidx.compose.material.icons.filled.ExpandLess
import androidx.compose.material.icons.filled.ExpandMore
import androidx.compose.material.icons.filled.LinearScale
import androidx.compose.material.icons.filled.Radar
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material.icons.filled.RestartAlt
import androidx.compose.material.icons.filled.Wifi
import androidx.compose.material.icons.filled.WifiOff
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Slider
import androidx.compose.material3.SliderDefaults
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableDoubleStateOf
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.scale
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.clipRect
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.example.model.BackendMode
import com.example.model.BatchStatus
import com.example.model.CameraConfig
import com.example.model.DetectionSnapshot
import com.example.model.DiscoveredCameraClient
import com.example.model.DocBatch
import com.example.model.LineDirection
import com.example.model.LineOrientation
import com.example.model.LiveDetectionState
import com.example.model.MqttStatusState
import com.example.model.RtspStatusState
import com.example.model.StreamSettings
import com.example.tracker.YoloParser
import com.example.ui.theme.CameraViewportBg
import com.example.ui.theme.CanaryAmber
import com.example.ui.theme.CanaryGoldDark
import com.example.ui.theme.CanaryYellow
import com.example.ui.theme.ChuteLime
import com.example.ui.theme.ChuteLimeStroke
import com.example.ui.theme.ControlCornerShape
import com.example.ui.theme.JetBrainsMonoFontFamily
import com.example.util.DateTimeCompat
import java.util.Locale
import kotlin.math.atan2
import kotlin.math.cos
import kotlin.math.hypot
import kotlin.math.max
import kotlin.math.roundToInt
import kotlin.math.sin

@Composable
fun CameraCalibrationView(
    config: CameraConfig,
    liveFrame: LiveDetectionState?,
    displayBitmap: ImageBitmap?,
    streamSettings: StreamSettings,
    rtspStatus: RtspStatusState,
    rtspReloadNonce: Long,
    mqttStatus: MqttStatusState,
    directWsConnected: Boolean,
    directWsError: String?,
    scanningCameras: Boolean,
    hasScannedCameras: Boolean,
    discoveredCameras: List<DiscoveredCameraClient>,
    pairingCameraId: String?,
    cameraStatusMsg: String?,
    cameraErrorMsg: String?,
    backendMode: BackendMode,
    nodeRedUrl: String,
    scanningServers: Boolean,
    connectingServer: Boolean,
    foundServers: List<String>,
    serverError: String?,
    onRtspStatusChange: (RtspStatusState) -> Unit,
    onSaveStreamSettings: (StreamSettings) -> Unit,
    onScanCameras: () -> Unit,
    onPairCamera: (DiscoveredCameraClient) -> Unit,
    onReconnectDirectWs: () -> Unit,
    onSaveManualCamera: (String, String, String) -> Unit,
    onSaveLineConfig: (LineOrientation, Double, LineDirection, (String) -> Unit) -> Unit,
    onScanNodeRed: () -> Unit,
    onConnectNodeRed: (String, () -> Unit) -> Unit,
    onDisconnectNodeRed: () -> Unit,
) {
    var showManual by remember { mutableStateOf(false) }
    var manualDirty by remember { mutableStateOf(false) }
    var camName by remember { mutableStateOf(config.name) }
    var wsUrl by remember { mutableStateOf(config.wsUrl) }
    var mjpegUrl by remember { mutableStateOf(config.mjpegUrl) }

    LaunchedEffect(config.name, config.wsUrl, config.mjpegUrl) {
        if (!manualDirty) {
            camName = config.name
            wsUrl = config.wsUrl
            mjpegUrl = config.mjpegUrl
        }
    }

    var serverInputDirty by remember { mutableStateOf(false) }
    var serverInput by remember { mutableStateOf(nodeRedUrl.ifBlank { "http://192.168.42.1:1880" }) }
    LaunchedEffect(nodeRedUrl) {
        if (!serverInputDirty && nodeRedUrl.isNotBlank()) {
            serverInput = nodeRedUrl
        }
    }

    val initialDir = YoloParser.normalizeLineDirection(config.lineDirection, config.lineOrientation)
    var lineDirty by remember(config.id) { mutableStateOf(false) }
    var lineOrientation by remember { mutableStateOf(YoloParser.getOrientationForDirection(initialDir)) }
    var lineDirection by remember { mutableStateOf(initialDir) }
    var linePosition by remember { mutableDoubleStateOf(config.linePosition.coerceIn(0.1, 0.9)) }
    var lineSavedMsg by remember { mutableStateOf<String?>(null) }

    LaunchedEffect(config.lineOrientation, config.lineDirection, config.linePosition) {
        if (!lineDirty) {
            val normalizedDir = YoloParser.normalizeLineDirection(config.lineDirection, config.lineOrientation)
            lineOrientation = YoloParser.getOrientationForDirection(normalizedDir)
            lineDirection = normalizedDir
            linePosition = config.linePosition.coerceIn(0.1, 0.9)
        }
    }

    LaunchedEffect(Unit) {
        if (!hasScannedCameras && !scanningCameras) {
            onScanCameras()
        }
    }

    val pulseTransition = rememberInfiniteTransition(label = "radarPulse")
    val pulseScale by pulseTransition.animateFloat(
        initialValue = 0.85f,
        targetValue = 1.25f,
        animationSpec = infiniteRepeatable(tween(1100), RepeatMode.Reverse),
        label = "pulseScale",
    )

    Column(verticalArrangement = Arrangement.spacedBy(16.dp)) {
        // 0. RTSP 30fps + MQTT Stream Configuration Card
        StreamSettingsCard(
            streamSettings = streamSettings,
            rtspStatus = rtspStatus,
            mqttStatus = mqttStatus,
            cameraStatusMsg = cameraStatusMsg,
            onSaveStreamSettings = onSaveStreamSettings,
            onReconnect = onReconnectDirectWs,
        )

        // 1. Camera Discovery & Pairing Card
        Surface(
            shape = RoundedCornerShape(24.dp),
            color = MaterialTheme.colorScheme.surface,
            shadowElevation = 2.dp,
            modifier = Modifier.fillMaxWidth(),
        ) {
            Column(
                modifier = Modifier.padding(18.dp),
                verticalArrangement = Arrangement.spacedBy(14.dp),
            ) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Column(modifier = Modifier.weight(1f)) {
                        Text("Kamera Prosotan", style = MaterialTheme.typography.titleLarge)
                        Text(
                            "Pindai di Wi-Fi atau Hotspot.",
                            style = MaterialTheme.typography.bodySmall,
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                        )
                    }
                    Spacer(modifier = Modifier.width(8.dp))
                    Button(
                        onClick = onScanCameras,
                        enabled = !scanningCameras,
                        shape = ControlCornerShape,
                        colors = ButtonDefaults.buttonColors(
                            containerColor = CanaryYellow,
                            contentColor = Color(0xFF0A0A0A),
                        ),
                        modifier = Modifier
                            .height(48.dp)
                            .testTag("camera_scan_button"),
                    ) {
                        Icon(Icons.Filled.Refresh, contentDescription = null, modifier = Modifier.size(16.dp))
                        Spacer(modifier = Modifier.width(6.dp))
                        Text(if (scanningCameras) "Memindai..." else "Pindai", style = MaterialTheme.typography.labelMedium)
                    }
                }

                if (!cameraStatusMsg.isNullOrBlank() && (directWsConnected || directWsError.isNullOrBlank())) {
                    Surface(
                        shape = RoundedCornerShape(12.dp),
                        color = MaterialTheme.colorScheme.primaryContainer,
                        modifier = Modifier.fillMaxWidth(),
                    ) {
                        Row(
                            modifier = Modifier.padding(12.dp),
                            verticalAlignment = Alignment.CenterVertically,
                            horizontalArrangement = Arrangement.spacedBy(8.dp),
                        ) {
                            Icon(Icons.Filled.CheckCircle, contentDescription = null, tint = CanaryGoldDark, modifier = Modifier.size(18.dp))
                            Text(cameraStatusMsg, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onPrimaryContainer)
                        }
                    }
                }

                if (!cameraErrorMsg.isNullOrBlank()) {
                    Surface(
                        shape = RoundedCornerShape(12.dp),
                        color = MaterialTheme.colorScheme.errorContainer,
                        modifier = Modifier.fillMaxWidth(),
                    ) {
                        Text(
                            cameraErrorMsg,
                            style = MaterialTheme.typography.bodySmall,
                            color = MaterialTheme.colorScheme.onErrorContainer,
                            modifier = Modifier.padding(12.dp),
                        )
                    }
                }

                // Radar Visual (shown while scanning, when cameras are found, or when offline)
                if (scanningCameras || discoveredCameras.isNotEmpty() || !directWsConnected) {
                    Surface(
                        shape = RoundedCornerShape(18.dp),
                        color = MaterialTheme.colorScheme.surfaceVariant,
                        modifier = Modifier
                            .fillMaxWidth()
                            .border(1.dp, MaterialTheme.colorScheme.outline, RoundedCornerShape(18.dp)),
                    ) {
                        Row(
                            modifier = Modifier.padding(14.dp),
                            verticalAlignment = Alignment.CenterVertically,
                            horizontalArrangement = Arrangement.spacedBy(14.dp),
                        ) {
                            Box(
                                modifier = Modifier.size(60.dp),
                                contentAlignment = Alignment.Center,
                            ) {
                                if (scanningCameras) {
                                    Box(
                                        modifier = Modifier
                                            .size(56.dp)
                                            .scale(pulseScale)
                                            .alpha(0.35f)
                                            .clip(CircleShape)
                                            .background(CanaryYellow)
                                    )
                                }
                                Box(
                                    modifier = Modifier
                                        .size(48.dp)
                                        .clip(CircleShape)
                                        .background(
                                            when {
                                                scanningCameras -> CanaryYellow.copy(alpha = 0.2f)
                                                discoveredCameras.isNotEmpty() -> CanaryYellow
                                                else -> MaterialTheme.colorScheme.surface
                                            }
                                        )
                                        .border(
                                            2.dp,
                                            if (scanningCameras || discoveredCameras.isNotEmpty()) CanaryYellow else MaterialTheme.colorScheme.outline,
                                            CircleShape,
                                        ),
                                    contentAlignment = Alignment.Center,
                                ) {
                                    Icon(
                                        imageVector = if (scanningCameras) Icons.Filled.Radar else Icons.Filled.CameraAlt,
                                        contentDescription = null,
                                        tint = if (discoveredCameras.isNotEmpty() && !scanningCameras) Color(0xFF0A0A0A) else CanaryGoldDark,
                                    )
                                }
                            }

                            Column(modifier = Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(2.dp)) {
                                Text(
                                    text = when {
                                        scanningCameras -> "Memindai kamera..."
                                        discoveredCameras.isNotEmpty() -> "${discoveredCameras.size} kamera ditemukan"
                                        else -> "Kamera belum ditemukan"
                                    },
                                    style = MaterialTheme.typography.titleSmall,
                                )
                                Text(
                                    text = when {
                                        scanningCameras -> "Mencari di Wi-Fi & Hotspot."
                                        discoveredCameras.isNotEmpty() -> "Ketuk perangkat untuk hubungkan."
                                        else -> "Samakan Wi-Fi / Hotspot, atau isi manual."
                                    },
                                    style = MaterialTheme.typography.bodySmall,
                                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                                )
                            }
                        }
                    }
                }

                // Discovered devices
                if (discoveredCameras.isNotEmpty()) {
                    discoveredCameras.forEach { dev ->
                        val isPaired = (config.wsUrl.isNotBlank() && config.wsUrl == dev.wsUrl) ||
                            (config.mjpegUrl.isNotBlank() && config.mjpegUrl == dev.mjpegUrl)
                        val isPairedLive = isPaired && directWsConnected
                        val isPairedPending = isPaired && !directWsConnected && directWsError.isNullOrBlank()
                        val isPairing = pairingCameraId == dev.deviceId

                        Surface(
                            shape = RoundedCornerShape(16.dp),
                            color = if (isPairedLive) MaterialTheme.colorScheme.primaryContainer.copy(alpha = 0.45f) else MaterialTheme.colorScheme.surfaceVariant,
                            modifier = Modifier
                                .fillMaxWidth()
                                .border(
                                    1.dp,
                                    when {
                                        isPairedLive -> CanaryYellow
                                        isPaired -> MaterialTheme.colorScheme.error.copy(alpha = 0.45f)
                                        else -> MaterialTheme.colorScheme.outline
                                    },
                                    RoundedCornerShape(16.dp),
                                )
                                .clickable(enabled = pairingCameraId == null) { onPairCamera(dev) }
                                .testTag("discovered_camera_${dev.ip}"),
                        ) {
                            Row(
                                modifier = Modifier.padding(14.dp),
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.SpaceBetween,
                            ) {
                                Row(
                                    verticalAlignment = Alignment.CenterVertically,
                                    horizontalArrangement = Arrangement.spacedBy(12.dp),
                                    modifier = Modifier.weight(1f),
                                ) {
                                    Box(
                                        modifier = Modifier
                                            .size(42.dp)
                                            .clip(RoundedCornerShape(12.dp))
                                            .background(CanaryYellow.copy(alpha = 0.18f)),
                                        contentAlignment = Alignment.Center,
                                    ) {
                                        Icon(Icons.Filled.CameraAlt, contentDescription = null, tint = CanaryGoldDark)
                                    }
                                    Column {
                                        Text(dev.name, style = MaterialTheme.typography.titleSmall, maxLines = 1, overflow = TextOverflow.Ellipsis)
                                        Text(
                                            text = "${if (dev.mode == "ap") "Hotspot Kamera" else "Wi-Fi Lokal"} · ${dev.ip}",
                                            style = MaterialTheme.typography.bodySmall,
                                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                                        )
                                    }
                                }
                                Surface(
                                    shape = ControlCornerShape,
                                    color = when {
                                        isPairedLive -> CanaryYellow
                                        isPaired && !isPairedPending -> MaterialTheme.colorScheme.errorContainer
                                        else -> MaterialTheme.colorScheme.onSurface
                                    },
                                ) {
                                    Row(
                                        modifier = Modifier.padding(horizontal = 12.dp, vertical = 8.dp),
                                        verticalAlignment = Alignment.CenterVertically,
                                        horizontalArrangement = Arrangement.spacedBy(4.dp),
                                    ) {
                                        if (isPairing) {
                                            CircularProgressIndicator(modifier = Modifier.size(14.dp), strokeWidth = 2.dp)
                                        } else if (isPairedLive) {
                                            Icon(Icons.Filled.Check, contentDescription = null, tint = Color(0xFF0A0A0A), modifier = Modifier.size(14.dp))
                                        } else if (isPaired && !isPairedPending) {
                                            Icon(Icons.Filled.WifiOff, contentDescription = null, tint = MaterialTheme.colorScheme.onErrorContainer, modifier = Modifier.size(14.dp))
                                        }
                                        Text(
                                            text = when {
                                                isPairing -> "Proses..."
                                                isPairedLive -> "Terhubung"
                                                isPairedPending -> "Menghubungkan..."
                                                isPaired -> "Offline"
                                                else -> "Hubungkan"
                                            },
                                            style = MaterialTheme.typography.labelMedium,
                                            color = when {
                                                isPairedLive -> Color(0xFF0A0A0A)
                                                isPaired && !isPairedPending -> MaterialTheme.colorScheme.onErrorContainer
                                                else -> MaterialTheme.colorScheme.surface
                                            },
                                        )
                                    }
                                }
                            }
                        }
                    }
                }

                // Current Camera Status Bar
                Surface(
                    shape = RoundedCornerShape(16.dp),
                    color = MaterialTheme.colorScheme.surfaceVariant,
                    modifier = Modifier.fillMaxWidth(),
                ) {
                    Row(
                        modifier = Modifier.padding(14.dp),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.SpaceBetween,
                    ) {
                        Row(
                            verticalAlignment = Alignment.CenterVertically,
                            horizontalArrangement = Arrangement.spacedBy(10.dp),
                            modifier = Modifier.weight(1f),
                        ) {
                            Box(
                                modifier = Modifier
                                    .size(38.dp)
                                    .clip(CircleShape)
                                    .background(if (directWsConnected) CanaryYellow else MaterialTheme.colorScheme.outline),
                                contentAlignment = Alignment.Center,
                            ) {
                                Icon(
                                    imageVector = if (directWsConnected) Icons.Filled.Wifi else Icons.Filled.WifiOff,
                                    contentDescription = null,
                                    tint = if (directWsConnected) Color(0xFF0A0A0A) else MaterialTheme.colorScheme.onSurfaceVariant,
                                    modifier = Modifier.size(18.dp),
                                )
                            }
                            Column {
                                Text(config.name, style = MaterialTheme.typography.titleSmall)
                                Text(
                                    text = when {
                                        directWsConnected -> "Aktif · Terhubung"
                                        config.wsUrl.isNotBlank() || config.mjpegUrl.isNotBlank() -> directWsError ?: "Menunggu sinyal kamera"
                                        else -> "Belum terpasang"
                                    },
                                    style = MaterialTheme.typography.bodySmall,
                                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                                    maxLines = 1,
                                    overflow = TextOverflow.Ellipsis,
                                )
                            }
                        }
                        if (config.wsUrl.isNotBlank() || config.mjpegUrl.isNotBlank()) {
                            OutlinedButton(
                                onClick = onReconnectDirectWs,
                                shape = ControlCornerShape,
                                modifier = Modifier
                                    .height(48.dp)
                                    .testTag("camera_refresh_ws_button"),
                            ) {
                                Text("Segarkan", style = MaterialTheme.typography.labelMedium)
                            }
                        }
                    }
                }

                HorizontalDivider(color = MaterialTheme.colorScheme.outline)

                // Manual Address Accordion
                Row(
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(48.dp)
                        .clickable { showManual = !showManual }
                        .testTag("camera_manual_toggle"),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.SpaceBetween,
                ) {
                    Text(
                        "Alamat Manual (Opsional)",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                    Icon(
                        if (showManual) Icons.Filled.ExpandLess else Icons.Filled.ExpandMore,
                        contentDescription = null,
                        tint = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                }

                AnimatedVisibility(visible = showManual) {
                    Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                        OutlinedTextField(
                            value = camName,
                            onValueChange = { camName = it; manualDirty = true },
                            label = { Text("Nama Kamera") },
                            singleLine = true,
                            shape = ControlCornerShape,
                            modifier = Modifier
                                .fillMaxWidth()
                                .testTag("camera_manual_name_input"),
                        )
                        OutlinedTextField(
                            value = wsUrl,
                            onValueChange = { wsUrl = it; manualDirty = true },
                            label = { Text("Alamat WebSocket Kamera") },
                            placeholder = { Text("ws://192.168.42.1:8090") },
                            singleLine = true,
                            textStyle = MaterialTheme.typography.bodySmall.copy(fontFamily = JetBrainsMonoFontFamily),
                            shape = ControlCornerShape,
                            modifier = Modifier
                                .fillMaxWidth()
                                .testTag("camera_manual_ws_input"),
                        )
                        OutlinedTextField(
                            value = mjpegUrl,
                            onValueChange = { mjpegUrl = it; manualDirty = true },
                            label = { Text("Alamat Video MJPEG (Opsional)") },
                            placeholder = { Text("http://192.168.42.1:8080/?action=stream") },
                            singleLine = true,
                            textStyle = MaterialTheme.typography.bodySmall.copy(fontFamily = JetBrainsMonoFontFamily),
                            shape = ControlCornerShape,
                            modifier = Modifier
                                .fillMaxWidth()
                                .testTag("camera_manual_mjpeg_input"),
                        )
                        Button(
                            onClick = {
                                manualDirty = false
                                onSaveManualCamera(camName, wsUrl, mjpegUrl)
                            },
                            shape = ControlCornerShape,
                            colors = ButtonDefaults.buttonColors(containerColor = CanaryYellow, contentColor = Color(0xFF0A0A0A)),
                            modifier = Modifier
                                .align(Alignment.End)
                                .height(48.dp)
                                .testTag("camera_manual_save_button"),
                        ) {
                            Text("Simpan Alamat Manual", style = MaterialTheme.typography.labelLarge)
                        }
                    }
                }
            }
        }

        // 2. Interactive Chute Counting Line & Direction Calibration Card
        Surface(
            shape = RoundedCornerShape(24.dp),
            color = MaterialTheme.colorScheme.surface,
            shadowElevation = 2.dp,
            modifier = Modifier.fillMaxWidth(),
        ) {
            Column(
                modifier = Modifier.padding(18.dp),
                verticalArrangement = Arrangement.spacedBy(14.dp),
            ) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Column(modifier = Modifier.weight(1f)) {
                        Text("Garis Hitung", style = MaterialTheme.typography.titleLarge)
                        Text(
                            "Geser garis pada pratinjau.",
                            style = MaterialTheme.typography.bodySmall,
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                        )
                    }
                    Box(
                        modifier = Modifier
                            .size(40.dp)
                            .clip(CircleShape)
                            .background(CanaryYellow),
                        contentAlignment = Alignment.Center,
                    ) {
                        Icon(Icons.Filled.LinearScale, contentDescription = null, tint = Color(0xFF0A0A0A))
                    }
                }

                // Touch-draggable Calibration Canvas
                val previewLine = YoloParser.configToCountingLine(lineOrientation, linePosition, lineDirection)
                val useRtspPreview = streamSettings.isRtspEnabled && streamSettings.rtspUrl.isNotBlank()
                val aspectRatio = when {
                    useRtspPreview && rtspStatus.videoWidth > 0 && rtspStatus.videoHeight > 0 ->
                        (rtspStatus.videoWidth.toFloat() / rtspStatus.videoHeight.toFloat()).coerceIn(0.6f, 2.0f)
                    useRtspPreview -> 16f / 9f
                    displayBitmap != null && displayBitmap.width > 0 && displayBitmap.height > 0 ->
                        (displayBitmap.width.toFloat() / displayBitmap.height.toFloat()).coerceIn(0.6f, 2.0f)
                    liveFrame != null && liveFrame.frameWidth > 0 && liveFrame.frameHeight > 0 ->
                        (liveFrame.frameWidth.toFloat() / liveFrame.frameHeight.toFloat()).coerceIn(0.6f, 2.0f)
                    else -> 4f / 3f
                }

                Box(
                    modifier = Modifier
                        .fillMaxWidth()
                        .aspectRatio(aspectRatio)
                        .clip(RoundedCornerShape(18.dp))
                        .background(CameraViewportBg)
                        .border(1.dp, MaterialTheme.colorScheme.outline, RoundedCornerShape(18.dp))
                        .pointerInput(lineOrientation) {
                            detectTapGestures { offset ->
                                val raw = if (lineOrientation == LineOrientation.VERTICAL) {
                                    offset.x / size.width.toFloat().coerceAtLeast(1f)
                                } else {
                                    offset.y / size.height.toFloat().coerceAtLeast(1f)
                                }
                                linePosition = ((raw.toDouble().coerceIn(0.1, 0.9)) * 100.0).roundToInt() / 100.0
                                lineDirty = true
                                lineSavedMsg = null
                            }
                        }
                        .pointerInput(lineOrientation) {
                            detectDragGestures { change, _ ->
                                change.consume()
                                val raw = if (lineOrientation == LineOrientation.VERTICAL) {
                                    change.position.x / size.width.toFloat().coerceAtLeast(1f)
                                } else {
                                    change.position.y / size.height.toFloat().coerceAtLeast(1f)
                                }
                                linePosition = ((raw.toDouble().coerceIn(0.1, 0.9)) * 100.0).roundToInt() / 100.0
                                lineDirty = true
                                lineSavedMsg = null
                            }
                        },
                ) {
                    when {
                        useRtspPreview -> {
                            RtspVideoSurface(
                                rtspUrl = streamSettings.rtspUrl,
                                forceRtpTcp = streamSettings.forceRtpTcp,
                                reloadNonce = rtspReloadNonce,
                                modifier = Modifier.fillMaxSize().alpha(0.85f),
                                onStatusChange = onRtspStatusChange,
                            )
                        }
                        displayBitmap != null -> {
                            Image(
                                bitmap = displayBitmap,
                                contentDescription = "Preview Prosotan",
                                contentScale = ContentScale.FillBounds,
                                modifier = Modifier
                                    .fillMaxSize()
                                    .alpha(0.80f),
                            )
                        }
                    }

                    Canvas(modifier = Modifier.fillMaxSize()) {
                        val w = size.width
                        val h = size.height
                        // Alignment grid
                        listOf(0.25f, 0.50f, 0.75f).forEach { frac ->
                            drawLine(Color.White.copy(alpha = 0.08f), Offset(w * frac, 0f), Offset(w * frac, h), strokeWidth = 1.5f)
                            drawLine(Color.White.copy(alpha = 0.08f), Offset(0f, h * frac), Offset(w, h * frac), strokeWidth = 1.5f)
                        }

                        val x1 = previewLine.x1.toFloat() * w
                        val y1 = previewLine.y1.toFloat() * h
                        val x2 = previewLine.x2.toFloat() * w
                        val y2 = previewLine.y2.toFloat() * h
                        val dx = x2 - x1
                        val dy = y2 - y1
                        val len = hypot(dx, dy)
                        clipRect(0f, 0f, w, h) {
                            if (len > 2f) {
                                val ux = dx / len
                                val uy = dy / len
                                val (nxD, nyD) = YoloParser.getLineCountingNormal(previewLine, lineDirection)
                                val nx = nxD.toFloat()
                                val ny = nyD.toFloat()
                                val span = max(w, h) * 2.5f
                                val zonePath = Path().apply {
                                    moveTo(x1 - ux * span, y1 - uy * span)
                                    lineTo(x2 + ux * span, y2 + uy * span)
                                    lineTo(x2 + ux * span + nx * span, y2 + uy * span + ny * span)
                                    lineTo(x1 - ux * span + nx * span, y1 - uy * span + ny * span)
                                    close()
                                }
                                drawPath(zonePath, ChuteLimeStroke.copy(alpha = 0.20f))

                                val mx = (x1 + x2) / 2f
                                val my = (y1 + y2) / 2f
                                val aStart = Offset(mx - nx * 18f, my - ny * 18f)
                                val aEnd = Offset(mx + nx * 28f, my + ny * 28f)
                                val headLen = 12f
                                val angle = atan2(aEnd.y - aStart.y, aEnd.x - aStart.x)
                                val w1 = Offset(
                                    aEnd.x - headLen * cos(angle - Math.PI / 6.0).toFloat(),
                                    aEnd.y - headLen * sin(angle - Math.PI / 6.0).toFloat(),
                                )
                                val w2 = Offset(
                                    aEnd.x - headLen * cos(angle + Math.PI / 6.0).toFloat(),
                                    aEnd.y - headLen * sin(angle + Math.PI / 6.0).toFloat(),
                                )
                                drawLine(ChuteLime, aStart, aEnd, strokeWidth = 5f, cap = StrokeCap.Round)
                                drawLine(ChuteLime, aEnd, w1, strokeWidth = 5f, cap = StrokeCap.Round)
                                drawLine(ChuteLime, aEnd, w2, strokeWidth = 5f, cap = StrokeCap.Round)
                            }
                            drawLine(CanaryYellow, Offset(x1, y1), Offset(x2, y2), strokeWidth = 6f)
                        }

                        liveFrame?.boxes?.forEach { box ->
                            drawRoundRect(
                                color = if (box.pastLine) ChuteLime else CanaryYellow,
                                topLeft = Offset(box.x.toFloat() * w, box.y.toFloat() * h),
                                size = Size(max(12f, box.w.toFloat() * w), max(12f, box.h.toFloat() * h)),
                                cornerRadius = CornerRadius(6f, 6f),
                                style = Stroke(width = 3f),
                            )
                        }
                    }

                    Surface(
                        shape = RoundedCornerShape(8.dp),
                        color = Color.Black.copy(alpha = 0.72f),
                        modifier = Modifier
                            .align(Alignment.TopStart)
                            .padding(10.dp),
                    ) {
                        Text(
                            text = "Geser garis · ${if (lineOrientation == LineOrientation.VERTICAL) "X" else "Y"} = ${(linePosition * 100).roundToInt()}%",
                            style = MaterialTheme.typography.labelSmall,
                            color = CanaryYellow,
                            modifier = Modifier.padding(horizontal = 8.dp, vertical = 4.dp),
                        )
                    }
                }

                // Orientation buttons
                Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    Text("Orientasi Garis", style = MaterialTheme.typography.labelLarge)
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        val horizSelected = lineOrientation == LineOrientation.HORIZONTAL
                        Surface(
                            shape = ControlCornerShape,
                            color = if (horizSelected) CanaryYellow else MaterialTheme.colorScheme.surfaceVariant,
                            modifier = Modifier
                                .weight(1f)
                                .height(48.dp)
                                .clip(ControlCornerShape)
                                .border(1.dp, if (horizSelected) CanaryYellow else MaterialTheme.colorScheme.outline, ControlCornerShape)
                                .clickable {
                                    lineOrientation = LineOrientation.HORIZONTAL
                                    lineDirection = LineDirection.TOP_TO_BOTTOM
                                    lineDirty = true
                                    lineSavedMsg = null
                                }
                                .testTag("line_orient_horizontal"),
                        ) {
                            Box(contentAlignment = Alignment.Center) {
                                Text(
                                    "Horizontal",
                                    style = MaterialTheme.typography.labelMedium,
                                    fontWeight = FontWeight.SemiBold,
                                    color = if (horizSelected) Color(0xFF0A0A0A) else MaterialTheme.colorScheme.onSurface,
                                )
                            }
                        }
                        Surface(
                            shape = ControlCornerShape,
                            color = if (!horizSelected) CanaryYellow else MaterialTheme.colorScheme.surfaceVariant,
                            modifier = Modifier
                                .weight(1f)
                                .height(48.dp)
                                .clip(ControlCornerShape)
                                .border(1.dp, if (!horizSelected) CanaryYellow else MaterialTheme.colorScheme.outline, ControlCornerShape)
                                .clickable {
                                    lineOrientation = LineOrientation.VERTICAL
                                    lineDirection = LineDirection.LEFT_TO_RIGHT
                                    lineDirty = true
                                    lineSavedMsg = null
                                }
                                .testTag("line_orient_vertical"),
                        ) {
                            Box(contentAlignment = Alignment.Center) {
                                Text(
                                    "Vertical",
                                    style = MaterialTheme.typography.labelMedium,
                                    fontWeight = FontWeight.SemiBold,
                                    color = if (!horizSelected) Color(0xFF0A0A0A) else MaterialTheme.colorScheme.onSurface,
                                )
                            }
                        }
                    }
                }

                // Direction buttons
                Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    Text("Arah Luncur Hitung DOC", style = MaterialTheme.typography.labelLarge)
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        val firstDir = if (lineOrientation == LineOrientation.HORIZONTAL) LineDirection.TOP_TO_BOTTOM else LineDirection.LEFT_TO_RIGHT
                        val secondDir = if (lineOrientation == LineOrientation.HORIZONTAL) LineDirection.BOTTOM_TO_TOP else LineDirection.RIGHT_TO_LEFT

                        listOf(firstDir, secondDir).forEach { dir ->
                            val selected = lineDirection == dir
                            val label = when (dir) {
                                LineDirection.TOP_TO_BOTTOM -> "Atas → Bawah"
                                LineDirection.BOTTOM_TO_TOP -> "Bawah → Atas"
                                LineDirection.LEFT_TO_RIGHT -> "Kiri → Kanan"
                                LineDirection.RIGHT_TO_LEFT -> "Kanan → Kiri"
                            }
                            val icon = when (dir) {
                                LineDirection.TOP_TO_BOTTOM -> Icons.Filled.ArrowDownward
                                LineDirection.BOTTOM_TO_TOP -> Icons.Filled.ArrowUpward
                                LineDirection.LEFT_TO_RIGHT -> Icons.AutoMirrored.Filled.ArrowForward
                                LineDirection.RIGHT_TO_LEFT -> Icons.AutoMirrored.Filled.ArrowBack
                            }
                            Surface(
                                shape = ControlCornerShape,
                                color = if (selected) MaterialTheme.colorScheme.onSurface else MaterialTheme.colorScheme.surfaceVariant,
                                modifier = Modifier
                                    .weight(1f)
                                    .height(48.dp)
                                    .clip(ControlCornerShape)
                                    .border(1.dp, MaterialTheme.colorScheme.outline, ControlCornerShape)
                                    .clickable {
                                        lineDirection = dir
                                        lineDirty = true
                                        lineSavedMsg = null
                                    }
                                    .testTag("line_dir_${dir.wireValue}"),
                            ) {
                                Row(
                                    horizontalArrangement = Arrangement.Center,
                                    verticalAlignment = Alignment.CenterVertically,
                                    modifier = Modifier.padding(horizontal = 8.dp),
                                ) {
                                    Icon(
                                        icon,
                                        contentDescription = null,
                                        tint = if (selected) MaterialTheme.colorScheme.surface else MaterialTheme.colorScheme.onSurface,
                                        modifier = Modifier.size(16.dp),
                                    )
                                    Spacer(modifier = Modifier.width(6.dp))
                                    Text(
                                        label,
                                        style = MaterialTheme.typography.labelMedium,
                                        color = if (selected) MaterialTheme.colorScheme.surface else MaterialTheme.colorScheme.onSurface,
                                    )
                                }
                            }
                        }
                    }
                }

                // Slider
                Column {
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceBetween,
                    ) {
                        Text(
                            "Posisi Garis (${if (lineOrientation == LineOrientation.VERTICAL) "X" else "Y"})",
                            style = MaterialTheme.typography.bodySmall,
                            fontWeight = FontWeight.Medium,
                        )
                        Text(
                            "${(linePosition * 100).roundToInt()}%",
                            style = MaterialTheme.typography.labelLarge.copy(fontFamily = JetBrainsMonoFontFamily),
                            color = CanaryGoldDark,
                        )
                    }
                    Slider(
                        value = linePosition.toFloat(),
                        onValueChange = {
                            linePosition = ((it.toDouble().coerceIn(0.1, 0.9)) * 100.0).roundToInt() / 100.0
                            lineDirty = true
                            lineSavedMsg = null
                        },
                        valueRange = 0.1f..0.9f,
                        colors = SliderDefaults.colors(
                            thumbColor = CanaryAmber,
                            activeTrackColor = CanaryYellow,
                        ),
                        modifier = Modifier.testTag("line_position_slider"),
                    )
                }

                if (!lineSavedMsg.isNullOrBlank()) {
                    Surface(
                        shape = RoundedCornerShape(12.dp),
                        color = MaterialTheme.colorScheme.primaryContainer,
                        modifier = Modifier.fillMaxWidth(),
                    ) {
                        Text(
                            lineSavedMsg!!,
                            style = MaterialTheme.typography.bodySmall,
                            color = MaterialTheme.colorScheme.onPrimaryContainer,
                            modifier = Modifier.padding(12.dp),
                        )
                    }
                }

                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    Button(
                        onClick = {
                            lineDirty = false
                            onSaveLineConfig(lineOrientation, linePosition, lineDirection) { msg ->
                                lineSavedMsg = msg
                            }
                        },
                        shape = ControlCornerShape,
                        colors = ButtonDefaults.buttonColors(containerColor = CanaryYellow, contentColor = Color(0xFF0A0A0A)),
                        modifier = Modifier
                            .weight(1f)
                            .height(48.dp)
                            .testTag("save_line_config_button"),
                    ) {
                        Text("Simpan Garis & Arah", style = MaterialTheme.typography.labelLarge)
                    }
                    OutlinedButton(
                        onClick = {
                            lineOrientation = LineOrientation.HORIZONTAL
                            lineDirection = LineDirection.TOP_TO_BOTTOM
                            linePosition = 0.55
                            lineDirty = true
                            lineSavedMsg = null
                        },
                        shape = ControlCornerShape,
                        modifier = Modifier
                            .height(48.dp)
                            .testTag("reset_line_config_button"),
                    ) {
                        Icon(Icons.Filled.RestartAlt, contentDescription = null, modifier = Modifier.size(16.dp))
                        Spacer(modifier = Modifier.width(4.dp))
                        Text("Default", style = MaterialTheme.typography.labelMedium)
                    }
                }
            }
        }

        // 3. Node-RED Backend Connection Card
        Surface(
            shape = RoundedCornerShape(24.dp),
            color = MaterialTheme.colorScheme.surface,
            shadowElevation = 2.dp,
            modifier = Modifier.fillMaxWidth(),
        ) {
            Column(
                modifier = Modifier.padding(18.dp),
                verticalArrangement = Arrangement.spacedBy(12.dp),
            ) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(10.dp),
                        modifier = Modifier.weight(1f),
                    ) {
                        Box(
                            modifier = Modifier
                                .size(40.dp)
                                .clip(CircleShape)
                                .background(if (backendMode == BackendMode.NODERED) CanaryYellow else MaterialTheme.colorScheme.surfaceVariant),
                            contentAlignment = Alignment.Center,
                        ) {
                            Icon(
                                Icons.Filled.Dns,
                                contentDescription = null,
                                tint = if (backendMode == BackendMode.NODERED) Color(0xFF0A0A0A) else MaterialTheme.colorScheme.onSurfaceVariant,
                            )
                        }
                        Column {
                            Text(
                                text = if (backendMode == BackendMode.NODERED) "Node-RED Terhubung" else "Mode Lokal",
                                style = MaterialTheme.typography.titleSmall,
                            )
                            Text(
                                text = if (backendMode == BackendMode.NODERED) nodeRedUrl else "Opsional · Server :1880",
                                style = MaterialTheme.typography.bodySmall,
                                color = MaterialTheme.colorScheme.onSurfaceVariant,
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis,
                            )
                        }
                    }

                    OutlinedButton(
                        onClick = onScanNodeRed,
                        enabled = !scanningServers,
                        shape = ControlCornerShape,
                        modifier = Modifier
                            .height(48.dp)
                            .testTag("camera_scan_nodered_button"),
                    ) {
                        if (scanningServers) {
                            CircularProgressIndicator(modifier = Modifier.size(14.dp), strokeWidth = 2.dp)
                        } else {
                            Icon(Icons.Filled.Radar, contentDescription = null, modifier = Modifier.size(16.dp))
                        }
                        Spacer(modifier = Modifier.width(4.dp))
                        Text("Pindai", style = MaterialTheme.typography.labelMedium)
                    }
                }

                foundServers.forEach { url ->
                    Surface(
                        shape = RoundedCornerShape(12.dp),
                        color = MaterialTheme.colorScheme.primaryContainer,
                        modifier = Modifier
                            .fillMaxWidth()
                            .height(48.dp)
                            .clickable { onConnectNodeRed(url) {} },
                    ) {
                        Row(
                            modifier = Modifier.padding(horizontal = 14.dp),
                            verticalAlignment = Alignment.CenterVertically,
                            horizontalArrangement = Arrangement.SpaceBetween,
                        ) {
                            Text(url, style = MaterialTheme.typography.bodySmall.copy(fontFamily = JetBrainsMonoFontFamily))
                            Text("Hubungkan", style = MaterialTheme.typography.labelMedium, fontWeight = FontWeight.Bold)
                        }
                    }
                }

                OutlinedTextField(
                    value = serverInput,
                    onValueChange = { serverInput = it; serverInputDirty = true },
                    placeholder = { Text("http://192.168.1.50:1880") },
                    singleLine = true,
                    textStyle = MaterialTheme.typography.bodySmall.copy(fontFamily = JetBrainsMonoFontFamily),
                    shape = ControlCornerShape,
                    modifier = Modifier
                        .fillMaxWidth()
                        .testTag("camera_nodered_url_input"),
                )

                if (!serverError.isNullOrBlank()) {
                    Text(serverError, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.error)
                }

                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.End,
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    if (backendMode == BackendMode.NODERED) {
                        TextButton(
                            onClick = {
                                serverInputDirty = false
                                onDisconnectNodeRed()
                            },
                            shape = ControlCornerShape,
                            modifier = Modifier
                                .height(48.dp)
                                .testTag("camera_nodered_disconnect_button"),
                        ) {
                            Text("Putuskan")
                        }
                        Spacer(modifier = Modifier.width(8.dp))
                    }
                    Button(
                        onClick = {
                            serverInputDirty = false
                            onConnectNodeRed(serverInput) {}
                        },
                        enabled = !connectingServer && serverInput.isNotBlank(),
                        shape = ControlCornerShape,
                        colors = ButtonDefaults.buttonColors(containerColor = CanaryYellow, contentColor = Color(0xFF0A0A0A)),
                        modifier = Modifier
                            .height(48.dp)
                            .testTag("camera_nodered_connect_button"),
                    ) {
                        Text(if (connectingServer) "Menghubungkan..." else "Simpan & Hubungkan", style = MaterialTheme.typography.labelMedium)
                    }
                }
            }
        }
    }
}

@Composable
fun BatchesView(
    batches: List<DocBatch>,
    searchQuery: String,
    defaultCapacity: Int,
    onCreateBatch: (String, String, String, Int) -> Unit,
    onUpdateStatus: (Int, BatchStatus) -> Unit,
    onDeleteBatch: (Int) -> Unit,
) {
    var batchCode by remember { mutableStateOf("") }
    var hatcherySource by remember { mutableStateOf("Prosotan Jalur 1") }
    var strain by remember { mutableStateOf("Broiler Cobb 500") }
    var targetDirty by remember { mutableStateOf(false) }
    var targetText by remember { mutableStateOf(defaultCapacity.toString()) }

    LaunchedEffect(defaultCapacity) {
        if (!targetDirty) {
            targetText = defaultCapacity.toString()
        }
    }

    val filtered = remember(batches, searchQuery) {
        val q = searchQuery.trim().lowercase(Locale.ROOT)
        if (q.isEmpty()) batches
        else batches.filter {
            it.batchCode.lowercase(Locale.ROOT).contains(q) ||
                it.hatcherySource.lowercase(Locale.ROOT).contains(q) ||
                it.strain.lowercase(Locale.ROOT).contains(q)
        }
    }

    Column(verticalArrangement = Arrangement.spacedBy(16.dp)) {
        // New Session Form Card
        Surface(
            shape = RoundedCornerShape(24.dp),
            color = MaterialTheme.colorScheme.surface,
            shadowElevation = 2.dp,
            modifier = Modifier.fillMaxWidth(),
        ) {
            Column(
                modifier = Modifier.padding(18.dp),
                verticalArrangement = Arrangement.spacedBy(12.dp),
            ) {
                Text("Sesi DOC Baru", style = MaterialTheme.typography.titleMedium)

                OutlinedTextField(
                    value = batchCode,
                    onValueChange = { batchCode = it },
                    label = { Text("Kode Sesi") },
                    placeholder = { Text("Otomatis jika kosong") },
                    singleLine = true,
                    shape = ControlCornerShape,
                    modifier = Modifier
                        .fillMaxWidth()
                        .testTag("batch_code_input"),
                )

                Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                    OutlinedTextField(
                        value = hatcherySource,
                        onValueChange = { hatcherySource = it },
                        label = { Text("Jalur Prosotan") },
                        singleLine = true,
                        shape = ControlCornerShape,
                        modifier = Modifier
                            .weight(1f)
                            .testTag("batch_source_input"),
                    )
                    OutlinedTextField(
                        value = strain,
                        onValueChange = { strain = it },
                        label = { Text("Jenis Ayam") },
                        singleLine = true,
                        shape = ControlCornerShape,
                        modifier = Modifier
                            .weight(1f)
                            .testTag("batch_strain_input"),
                    )
                }

                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(10.dp),
                ) {
                    OutlinedTextField(
                        value = targetText,
                        onValueChange = {
                            targetText = it.filter { ch -> ch.isDigit() }
                            targetDirty = true
                        },
                        label = { Text("Target Ekor") },
                        singleLine = true,
                        keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number),
                        shape = ControlCornerShape,
                        modifier = Modifier
                            .weight(1f)
                            .testTag("batch_target_input"),
                    )
                    Button(
                        onClick = {
                            val target = targetText.toIntOrNull()?.coerceIn(1, 2000) ?: defaultCapacity
                            targetDirty = false
                            onCreateBatch(batchCode, hatcherySource, strain, target)
                            batchCode = ""
                        },
                        shape = ControlCornerShape,
                        colors = ButtonDefaults.buttonColors(containerColor = CanaryYellow, contentColor = Color(0xFF0A0A0A)),
                        modifier = Modifier
                            .padding(top = 6.dp)
                            .height(54.dp)
                            .testTag("batch_create_button"),
                    ) {
                        Icon(Icons.Filled.Add, contentDescription = null, modifier = Modifier.size(18.dp))
                        Spacer(modifier = Modifier.width(6.dp))
                        Text("Mulai Sesi Baru", style = MaterialTheme.typography.labelLarge)
                    }
                }
            }
        }

        // Session List Card
        Surface(
            shape = RoundedCornerShape(24.dp),
            color = MaterialTheme.colorScheme.surface,
            shadowElevation = 2.dp,
            modifier = Modifier.fillMaxWidth(),
        ) {
            Column(
                modifier = Modifier.padding(18.dp),
                verticalArrangement = Arrangement.spacedBy(12.dp),
            ) {
                Text("Riwayat Sesi", style = MaterialTheme.typography.titleMedium)

                if (filtered.isEmpty()) {
                    Text(
                        text = "Belum ada sesi tercatat.",
                        style = MaterialTheme.typography.bodyMedium,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                        modifier = Modifier.padding(vertical = 12.dp),
                    )
                } else {
                    filtered.forEach { batch ->
                        Surface(
                            shape = RoundedCornerShape(16.dp),
                            color = MaterialTheme.colorScheme.surfaceVariant,
                            modifier = Modifier
                                .fillMaxWidth()
                                .border(1.dp, MaterialTheme.colorScheme.outline, RoundedCornerShape(16.dp)),
                        ) {
                            Column(
                                modifier = Modifier.padding(14.dp),
                                verticalArrangement = Arrangement.spacedBy(8.dp),
                            ) {
                                Row(
                                    modifier = Modifier.fillMaxWidth(),
                                    horizontalArrangement = Arrangement.SpaceBetween,
                                    verticalAlignment = Alignment.Top,
                                ) {
                                    Column(modifier = Modifier.weight(1f)) {
                                        Text(
                                            text = batch.batchCode,
                                            style = MaterialTheme.typography.titleSmall.copy(fontFamily = JetBrainsMonoFontFamily),
                                        )
                                        Text(
                                            text = "${batch.hatcherySource} · ${batch.strain}",
                                            style = MaterialTheme.typography.bodySmall,
                                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                                        )
                                    }
                                    Text(
                                        text = batch.status.labelId,
                                        style = MaterialTheme.typography.labelMedium,
                                        fontWeight = FontWeight.Bold,
                                        color = when (batch.status) {
                                            BatchStatus.ACTIVE -> CanaryGoldDark
                                            BatchStatus.FLAGGED -> MaterialTheme.colorScheme.error
                                            BatchStatus.COMPLETED -> MaterialTheme.colorScheme.onSurfaceVariant
                                        },
                                    )
                                }

                                HorizontalDivider(color = MaterialTheme.colorScheme.outline)

                                Row(
                                    modifier = Modifier.fillMaxWidth(),
                                    horizontalArrangement = Arrangement.SpaceBetween,
                                    verticalAlignment = Alignment.CenterVertically,
                                ) {
                                    Text(
                                        text = "Total: ${batch.countedTotal} / ${batch.targetCount} ekor",
                                        style = MaterialTheme.typography.labelLarge.copy(fontFamily = JetBrainsMonoFontFamily),
                                    )
                                    Row(verticalAlignment = Alignment.CenterVertically) {
                                        if (batch.status == BatchStatus.ACTIVE) {
                                            IconButton(
                                                onClick = { onUpdateStatus(batch.id, BatchStatus.COMPLETED) },
                                                modifier = Modifier.testTag("batch_complete_${batch.id}"),
                                            ) {
                                                Icon(
                                                    Icons.Filled.CheckCircle,
                                                    contentDescription = "Selesaikan Sesi",
                                                    tint = MaterialTheme.colorScheme.onSurfaceVariant,
                                                )
                                            }
                                        } else {
                                            IconButton(
                                                onClick = { onUpdateStatus(batch.id, BatchStatus.ACTIVE) },
                                                modifier = Modifier.testTag("batch_activate_${batch.id}"),
                                            ) {
                                                Icon(
                                                    Icons.Filled.Check,
                                                    contentDescription = "Aktifkan Kembali",
                                                    tint = CanaryGoldDark,
                                                )
                                            }
                                        }
                                        IconButton(
                                            onClick = { onDeleteBatch(batch.id) },
                                            modifier = Modifier.testTag("batch_delete_${batch.id}"),
                                        ) {
                                            Icon(
                                                Icons.Filled.Delete,
                                                contentDescription = "Hapus Sesi",
                                                tint = MaterialTheme.colorScheme.error,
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
}

@Composable
fun ThresholdsView(
    config: CameraConfig,
    onSaveThresholds: (Double, Int, (String) -> Unit) -> Unit,
) {
    var dirty by remember(config.id) { mutableStateOf(false) }
    var conf by remember { mutableFloatStateOf(config.confidenceThreshold.toFloat()) }
    var capacityText by remember { mutableStateOf(config.targetBoxCapacity.toString()) }
    var savedMsg by remember { mutableStateOf<String?>(null) }

    LaunchedEffect(config.confidenceThreshold, config.targetBoxCapacity) {
        if (!dirty) {
            conf = config.confidenceThreshold.toFloat()
            capacityText = config.targetBoxCapacity.toString()
        }
    }

    Surface(
        shape = RoundedCornerShape(24.dp),
        color = MaterialTheme.colorScheme.surface,
        shadowElevation = 2.dp,
        modifier = Modifier.fillMaxWidth(),
    ) {
        Column(
            modifier = Modifier.padding(20.dp),
            verticalArrangement = Arrangement.spacedBy(18.dp),
        ) {
            Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
                Text("Target & Sensitivitas", style = MaterialTheme.typography.titleLarge)
                Text(
                    "Atur sensitivitas deteksi & target ekor per sesi.",
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }

            if (!savedMsg.isNullOrBlank()) {
                Surface(
                    shape = RoundedCornerShape(12.dp),
                    color = MaterialTheme.colorScheme.primaryContainer,
                    modifier = Modifier.fillMaxWidth(),
                ) {
                    Text(
                        savedMsg!!,
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onPrimaryContainer,
                        modifier = Modifier.padding(12.dp),
                    )
                }
            }

            Column {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                ) {
                    Text("Sensitivitas Deteksi Anak Ayam", style = MaterialTheme.typography.titleSmall)
                    Text(
                        "${(conf * 100f).roundToInt()}%",
                        style = MaterialTheme.typography.titleSmall.copy(fontFamily = JetBrainsMonoFontFamily),
                        color = CanaryGoldDark,
                    )
                }
                Slider(
                    value = conf,
                    onValueChange = { conf = it; dirty = true; savedMsg = null },
                    valueRange = 0.15f..0.95f,
                    colors = SliderDefaults.colors(
                        thumbColor = CanaryAmber,
                        activeTrackColor = CanaryYellow,
                    ),
                    modifier = Modifier.testTag("thresholds_conf_slider"),
                )
            }

            Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                OutlinedTextField(
                    value = capacityText,
                    onValueChange = { capacityText = it.filter { ch -> ch.isDigit() }; dirty = true; savedMsg = null },
                    label = { Text("Target Ekor per Sesi") },
                    singleLine = true,
                    keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number),
                    textStyle = MaterialTheme.typography.bodyLarge.copy(fontFamily = JetBrainsMonoFontFamily),
                    shape = ControlCornerShape,
                    modifier = Modifier
                        .fillMaxWidth()
                        .testTag("thresholds_capacity_input"),
                )
                Text(
                    "Notifikasi aktif saat hitungan melewati target.",
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }

            Button(
                onClick = {
                    val cap = capacityText.toIntOrNull()?.coerceIn(1, 2000) ?: config.targetBoxCapacity
                    dirty = false
                    onSaveThresholds(conf.toDouble(), cap) { msg ->
                        savedMsg = msg
                    }
                },
                shape = ControlCornerShape,
                colors = ButtonDefaults.buttonColors(containerColor = CanaryYellow, contentColor = Color(0xFF0A0A0A)),
                modifier = Modifier
                    .height(48.dp)
                    .testTag("thresholds_save_button"),
            ) {
                Text("Simpan Pengaturan", style = MaterialTheme.typography.labelLarge)
            }
        }
    }
}

@Composable
fun DetectionLogsView(
    snapshots: List<DetectionSnapshot>,
    searchQuery: String,
    onExportCsv: () -> Unit,
) {

    val filtered = remember(snapshots, searchQuery) {
        val q = searchQuery.trim().lowercase(Locale.ROOT)
        if (q.isEmpty()) snapshots
        else snapshots.filter {
            it.source.lowercase(Locale.ROOT).contains(q) ||
                it.totalCount.toString().contains(q) ||
                it.recordedAt.lowercase(Locale.ROOT).contains(q)
        }
    }

    Surface(
        shape = RoundedCornerShape(24.dp),
        color = MaterialTheme.colorScheme.surface,
        shadowElevation = 2.dp,
        modifier = Modifier.fillMaxWidth(),
    ) {
        Column(
            modifier = Modifier.padding(18.dp),
            verticalArrangement = Arrangement.spacedBy(14.dp),
        ) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Text("Riwayat Hitungan", style = MaterialTheme.typography.titleLarge)
                    Text(
                        "Rekaman otomatis & snapshot.",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                }
                Spacer(modifier = Modifier.width(8.dp))
                Button(
                    onClick = onExportCsv,
                    shape = ControlCornerShape,
                    colors = ButtonDefaults.buttonColors(containerColor = CanaryYellow, contentColor = Color(0xFF0A0A0A)),
                    modifier = Modifier
                        .height(48.dp)
                        .testTag("logs_export_csv_button"),
                ) {
                    Icon(Icons.Filled.Download, contentDescription = null, modifier = Modifier.size(16.dp))
                    Spacer(modifier = Modifier.width(6.dp))
                    Text("CSV", style = MaterialTheme.typography.labelMedium)
                }
            }

            if (filtered.isEmpty()) {
                Text(
                    text = "Belum ada riwayat hitungan.",
                    style = MaterialTheme.typography.bodyMedium,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                    modifier = Modifier.padding(vertical = 12.dp),
                )
            } else {
                filtered.forEach { snap ->
                    val timeStr = DateTimeCompat.formatLogTimestamp(snap.recordedAt)
                    val srcStr = if (snap.source == "manual_snapshot") "Simpan Operator" else "Kamera Otomatis"
                    val safeConf = if (snap.avgConfidence.isFinite()) snap.avgConfidence.roundToInt() else 0
                    val safeMs = if (snap.inferenceMs.isFinite()) snap.inferenceMs.roundToInt() else 0

                    Surface(
                        shape = RoundedCornerShape(14.dp),
                        color = MaterialTheme.colorScheme.surfaceVariant,
                        modifier = Modifier
                            .fillMaxWidth()
                            .border(1.dp, MaterialTheme.colorScheme.outline, RoundedCornerShape(14.dp)),
                    ) {
                        Column(
                            modifier = Modifier.padding(14.dp),
                            verticalArrangement = Arrangement.spacedBy(6.dp),
                        ) {
                            Row(
                                modifier = Modifier.fillMaxWidth(),
                                horizontalArrangement = Arrangement.SpaceBetween,
                            ) {
                                Text(
                                    text = timeStr,
                                    style = MaterialTheme.typography.labelMedium.copy(fontFamily = JetBrainsMonoFontFamily),
                                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                                )
                                Text(
                                    text = "${snap.totalCount} ekor",
                                    style = MaterialTheme.typography.titleSmall.copy(fontFamily = JetBrainsMonoFontFamily),
                                )
                            }
                            Row(
                                modifier = Modifier.fillMaxWidth(),
                                horizontalArrangement = Arrangement.SpaceBetween,
                            ) {
                                Text(
                                    text = srcStr,
                                    style = MaterialTheme.typography.bodySmall,
                                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                                )
                                Text(
                                    text = "Akurasi $safeConf% · ${safeMs}ms",
                                    style = MaterialTheme.typography.labelSmall,
                                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                                )
                            }
                        }
                    }
                }
            }
        }
    }
}
