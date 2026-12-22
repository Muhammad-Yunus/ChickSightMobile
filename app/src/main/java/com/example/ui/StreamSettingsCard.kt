package com.example.ui

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.BugReport
import androidx.compose.material.icons.filled.CheckCircle
import androidx.compose.material.icons.filled.ContentCopy
import androidx.compose.material.icons.filled.DeleteSweep
import androidx.compose.material.icons.filled.ErrorOutline
import androidx.compose.material.icons.filled.ExpandLess
import androidx.compose.material.icons.filled.ExpandMore
import androidx.compose.material.icons.filled.Info
import androidx.compose.material.icons.filled.NetworkCheck
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material.icons.filled.Router
import androidx.compose.material.icons.filled.Videocam
import androidx.compose.material.icons.filled.Visibility
import androidx.compose.material.icons.filled.VisibilityOff
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
import androidx.compose.material3.SwitchDefaults
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.text.input.VisualTransformation
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.example.R
import com.example.model.BoxScaleMode
import com.example.model.MqttConnectionStatus
import com.example.model.MqttStatusState
import com.example.model.RtspPlaybackStatus
import com.example.model.RtspStatusState
import com.example.model.StreamSettings
import com.example.model.StreamSourceMode
import com.example.ui.theme.CanaryAmber
import com.example.ui.theme.CanaryGoldDark
import com.example.ui.theme.CanaryYellow
import com.example.ui.theme.ChuteLime
import com.example.ui.theme.ControlCornerShape
import com.example.ui.theme.JetBrainsMonoFontFamily
import com.example.util.ChickSightLogger
import com.example.util.LogLevel
import com.example.util.NetworkProbe
import com.example.util.TcpProbeResult
import kotlinx.coroutines.async
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

@Composable
fun StreamSettingsCard(
    streamSettings: StreamSettings,
    rtspStatus: RtspStatusState,
    mqttStatus: MqttStatusState,
    cameraStatusMsg: String?,
    onSaveStreamSettings: (StreamSettings) -> Unit,
    onReconnect: () -> Unit,
) {
    var dirty by remember { mutableStateOf(false) }
    var mode by remember { mutableStateOf(streamSettings.sourceMode) }
    var rtspUrl by remember { mutableStateOf(streamSettings.rtspUrl) }
    var forceRtpTcp by remember { mutableStateOf(streamSettings.forceRtpTcp) }
    var mqttHost by remember { mutableStateOf(streamSettings.mqttHost) }
    var mqttPortText by remember { mutableStateOf(streamSettings.mqttPort.toString()) }
    var mqttTopic by remember { mutableStateOf(streamSettings.mqttTopic) }
    var mqttUsername by remember { mutableStateOf(streamSettings.mqttUsername) }
    var mqttPassword by remember { mutableStateOf(streamSettings.mqttPassword) }
    var boxScaleMode by remember { mutableStateOf(streamSettings.boxScaleMode) }
    var showCreds by remember { mutableStateOf(streamSettings.mqttUsername.isNotBlank()) }
    var showPassword by remember { mutableStateOf(false) }
    var probing by remember { mutableStateOf(false) }
    var probeResults by remember { mutableStateOf<List<TcpProbeResult>>(emptyList()) }
    val scope = rememberCoroutineScope()

    LaunchedEffect(streamSettings) {
        if (!dirty) {
            mode = streamSettings.sourceMode
            rtspUrl = streamSettings.rtspUrl
            forceRtpTcp = streamSettings.forceRtpTcp
            mqttHost = streamSettings.mqttHost
            mqttPortText = streamSettings.mqttPort.toString()
            mqttTopic = streamSettings.mqttTopic
            mqttUsername = streamSettings.mqttUsername
            mqttPassword = streamSettings.mqttPassword
            boxScaleMode = streamSettings.boxScaleMode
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
            // Header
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
                            .background(CanaryYellow),
                        contentAlignment = Alignment.Center,
                    ) {
                        Icon(
                            imageVector = Icons.Filled.Videocam,
                            contentDescription = null,
                            tint = Color(0xFF0A0A0A),
                            modifier = Modifier.size(20.dp),
                        )
                    }
                    Column {
                        Text(
                            text = stringResource(R.string.source_mode_title),
                            style = MaterialTheme.typography.titleMedium,
                        )
                        Text(
                            text = "reCamera 0.2.7 · H264 30fps",
                            style = MaterialTheme.typography.bodySmall,
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis,
                        )
                    }
                }
                OutlinedButton(
                    onClick = onReconnect,
                    shape = ControlCornerShape,
                    modifier = Modifier
                        .height(48.dp)
                        .testTag("stream_reconnect_button"),
                ) {
                    Icon(Icons.Filled.Refresh, contentDescription = null, modifier = Modifier.size(16.dp))
                    Spacer(modifier = Modifier.width(4.dp))
                    Text(
                        stringResource(R.string.reconnect_stream),
                        style = MaterialTheme.typography.labelMedium,
                    )
                }
            }

            // Live Status Pills
            if (streamSettings.isRtspEnabled) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    val rtspOk = rtspStatus.status == RtspPlaybackStatus.PLAYING
                    val rtspLabel = when (rtspStatus.status) {
                        RtspPlaybackStatus.PLAYING -> {
                            val res = if (rtspStatus.videoHeight > 0) "${rtspStatus.videoHeight}p" else "Live"
                            if (rtspStatus.fps > 0) "RTSP $res · ${rtspStatus.fps}fps" else "RTSP $res"
                        }
                        RtspPlaybackStatus.BUFFERING -> "RTSP Buffering"
                        RtspPlaybackStatus.ERROR -> "RTSP Error"
                        RtspPlaybackStatus.IDLE -> "RTSP Idle"
                    }
                    StatusChip(
                        text = rtspLabel,
                        active = rtspOk,
                        isError = rtspStatus.status == RtspPlaybackStatus.ERROR,
                        modifier = Modifier.weight(1f),
                    )

                    if (streamSettings.sourceMode == StreamSourceMode.RTSP_MQTT) {
                        val mqttOk = mqttStatus.status == MqttConnectionStatus.CONNECTED
                        val mqttLabel = when (mqttStatus.status) {
                            MqttConnectionStatus.CONNECTED -> {
                                if (mqttStatus.messagesPerSec > 0.0) {
                                    "MQTT %.1ffps".format(mqttStatus.messagesPerSec)
                                } else {
                                    "MQTT OK"
                                }
                            }
                            MqttConnectionStatus.CONNECTING -> "MQTT..."
                            MqttConnectionStatus.ERROR -> "MQTT Off"
                            MqttConnectionStatus.DISCONNECTED -> "MQTT Idle"
                        }
                        StatusChip(
                            text = mqttLabel,
                            active = mqttOk,
                            isError = mqttStatus.status == MqttConnectionStatus.ERROR,
                            modifier = Modifier.weight(1f),
                        )
                    }
                }

                // 1-tap TCP port diagnostic probe for RTSP (:554) and MQTT (:1883)
                OutlinedButton(
                    onClick = {
                        if (probing) return@OutlinedButton
                        probing = true
                        probeResults = emptyList()
                        scope.launch {
                            try {
                                val rtspTarget = NetworkProbe.parseRtspHostPort(rtspUrl)
                                val parsedPort = mqttPortText.toIntOrNull()?.coerceIn(1, 65535)
                                    ?: StreamSettings.DEFAULT_MQTT_PORT
                                val (mHost, mPort) = NetworkProbe.sanitizeMqttHostPort(mqttHost, parsedPort)

                                val rtspDeferred = rtspTarget?.let { (h, p) ->
                                    async { NetworkProbe.probeTcp("RTSP", h, p) }
                                }
                                val mqttDeferred = if (mode == StreamSourceMode.RTSP_MQTT && mHost.isNotBlank()) {
                                    async { NetworkProbe.probeTcp("MQTT", mHost, mPort) }
                                } else {
                                    null
                                }
                                val results = listOfNotNull(rtspDeferred?.await(), mqttDeferred?.await())
                                probeResults = results
                                results.forEach { res ->
                                    val msg = "${res.label} ${res.host}:${res.port} -> ${res.detail}"
                                    if (res.reachable) {
                                        ChickSightLogger.i(ChickSightLogger.TAG_PERF, "Probe OK: $msg")
                                    } else {
                                        ChickSightLogger.w(ChickSightLogger.TAG_PERF, "Probe FAIL: $msg")
                                    }
                                }
                            } finally {
                                probing = false
                            }
                        }
                    },
                    enabled = !probing,
                    shape = ControlCornerShape,
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(48.dp)
                        .testTag("network_probe_button"),
                ) {
                    if (probing) {
                        CircularProgressIndicator(
                            modifier = Modifier.size(16.dp),
                            strokeWidth = 2.dp,
                            color = CanaryGoldDark,
                        )
                    } else {
                        Icon(
                            imageVector = Icons.Filled.NetworkCheck,
                            contentDescription = null,
                            modifier = Modifier.size(16.dp),
                        )
                    }
                    Spacer(modifier = Modifier.width(6.dp))
                    Text(
                        text = if (probing) {
                            stringResource(R.string.probe_ports_running)
                        } else {
                            stringResource(R.string.probe_ports_button)
                        },
                        style = MaterialTheme.typography.labelMedium,
                    )
                }

                if (probeResults.isNotEmpty()) {
                    Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                        probeResults.forEach { res ->
                            Surface(
                                shape = RoundedCornerShape(10.dp),
                                color = if (res.reachable) {
                                    ChuteLime.copy(alpha = 0.14f)
                                } else {
                                    MaterialTheme.colorScheme.errorContainer.copy(alpha = 0.85f)
                                },
                                modifier = Modifier.fillMaxWidth(),
                            ) {
                                Row(
                                    modifier = Modifier.padding(horizontal = 10.dp, vertical = 8.dp),
                                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                                    verticalAlignment = Alignment.CenterVertically,
                                ) {
                                    Icon(
                                        imageVector = if (res.reachable) Icons.Filled.CheckCircle else Icons.Filled.ErrorOutline,
                                        contentDescription = null,
                                        tint = if (res.reachable) CanaryGoldDark else MaterialTheme.colorScheme.onErrorContainer,
                                        modifier = Modifier.size(15.dp),
                                    )
                                    Text(
                                        text = "${res.label} (${res.host}:${res.port}): ${res.detail}",
                                        style = MaterialTheme.typography.labelSmall.copy(
                                            fontFamily = JetBrainsMonoFontFamily,
                                            fontSize = 10.sp,
                                        ),
                                        color = if (res.reachable) {
                                            MaterialTheme.colorScheme.onSurface
                                        } else {
                                            MaterialTheme.colorScheme.onErrorContainer
                                        },
                                    )
                                }
                            }
                        }
                    }
                }
            }

            // Source Mode Selector
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(6.dp),
            ) {
                listOf(
                    StreamSourceMode.RTSP_MQTT to stringResource(R.string.source_mode_rtsp_mqtt),
                    StreamSourceMode.RTSP_WS to stringResource(R.string.source_mode_rtsp_ws),
                    StreamSourceMode.WS_LEGACY to stringResource(R.string.source_mode_ws_legacy),
                ).forEach { (option, label) ->
                    val selected = mode == option
                    Surface(
                        shape = ControlCornerShape,
                        color = if (selected) CanaryYellow else MaterialTheme.colorScheme.surfaceVariant,
                        modifier = Modifier
                            .weight(1f)
                            .height(48.dp)
                            .clip(ControlCornerShape)
                            .border(
                                1.dp,
                                if (selected) CanaryYellow else MaterialTheme.colorScheme.outline,
                                ControlCornerShape,
                            )
                            .clickable {
                                mode = option
                                dirty = true
                            }
                            .testTag("stream_mode_${option.wireValue}"),
                    ) {
                        Box(
                            contentAlignment = Alignment.Center,
                            modifier = Modifier.padding(horizontal = 4.dp),
                        ) {
                            Text(
                                text = label,
                                style = MaterialTheme.typography.labelSmall.copy(
                                    fontSize = 11.sp,
                                    fontWeight = if (selected) FontWeight.Bold else FontWeight.Medium,
                                ),
                                color = if (selected) Color(0xFF0A0A0A) else MaterialTheme.colorScheme.onSurface,
                                maxLines = 2,
                                overflow = TextOverflow.Ellipsis,
                            )
                        }
                    }
                }
            }

            // RTSP Config
            AnimatedVisibility(visible = mode == StreamSourceMode.RTSP_MQTT || mode == StreamSourceMode.RTSP_WS) {
                Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                    HorizontalDivider(color = MaterialTheme.colorScheme.outline)
                    Text(
                        text = stringResource(R.string.rtsp_section_title),
                        style = MaterialTheme.typography.titleSmall,
                    )
                    OutlinedTextField(
                        value = rtspUrl,
                        onValueChange = { rtspUrl = it; dirty = true },
                        label = { Text(stringResource(R.string.rtsp_url_label)) },
                        placeholder = { Text(stringResource(R.string.rtsp_url_placeholder)) },
                        singleLine = true,
                        textStyle = MaterialTheme.typography.bodySmall.copy(fontFamily = JetBrainsMonoFontFamily),
                        shape = ControlCornerShape,
                        modifier = Modifier
                            .fillMaxWidth()
                            .testTag("rtsp_url_input"),
                    )
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceBetween,
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        Text(
                            text = stringResource(R.string.rtsp_tcp_label),
                            style = MaterialTheme.typography.bodySmall,
                            modifier = Modifier.weight(1f),
                        )
                        Switch(
                            checked = forceRtpTcp,
                            onCheckedChange = { forceRtpTcp = it; dirty = true },
                            colors = SwitchDefaults.colors(
                                checkedThumbColor = Color(0xFF0A0A0A),
                                checkedTrackColor = CanaryYellow,
                            ),
                            modifier = Modifier.testTag("rtsp_tcp_switch"),
                        )
                    }

                    // Box Coordinate Mapping Selector (Letterbox 16:9 vs Stretch 1:1)
                    Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                        Text(
                            text = stringResource(R.string.scale_mode_title),
                            style = MaterialTheme.typography.labelLarge,
                        )
                        Row(
                            modifier = Modifier.fillMaxWidth(),
                            horizontalArrangement = Arrangement.spacedBy(8.dp),
                        ) {
                            listOf(
                                BoxScaleMode.LETTERBOX to stringResource(R.string.scale_mode_letterbox),
                                BoxScaleMode.STRETCH to stringResource(R.string.scale_mode_stretch),
                            ).forEach { (option, label) ->
                                val selected = boxScaleMode == option
                                Surface(
                                    shape = ControlCornerShape,
                                    color = if (selected) MaterialTheme.colorScheme.onSurface else MaterialTheme.colorScheme.surfaceVariant,
                                    modifier = Modifier
                                        .weight(1f)
                                        .height(48.dp)
                                        .clip(ControlCornerShape)
                                        .border(1.dp, MaterialTheme.colorScheme.outline, ControlCornerShape)
                                        .clickable {
                                            boxScaleMode = option
                                            dirty = true
                                        }
                                        .testTag("scale_mode_${option.wireValue}"),
                                ) {
                                    Box(contentAlignment = Alignment.Center) {
                                        Text(
                                            text = label,
                                            style = MaterialTheme.typography.labelMedium,
                                            fontWeight = FontWeight.SemiBold,
                                            color = if (selected) MaterialTheme.colorScheme.surface else MaterialTheme.colorScheme.onSurface,
                                        )
                                    }
                                }
                            }
                        }
                        Text(
                            text = if (boxScaleMode == BoxScaleMode.LETTERBOX) {
                                stringResource(R.string.scale_mode_letterbox_desc)
                            } else {
                                stringResource(R.string.scale_mode_stretch_desc)
                            },
                            style = MaterialTheme.typography.bodySmall,
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                        )
                    }

                    // Surface exact RTSP error cause instead of hiding behind generic "RTSP Error" chip
                    if (!rtspStatus.errorMessage.isNullOrBlank() && rtspStatus.status != RtspPlaybackStatus.PLAYING) {
                        Surface(
                            shape = RoundedCornerShape(12.dp),
                            color = MaterialTheme.colorScheme.errorContainer.copy(alpha = 0.85f),
                            modifier = Modifier
                                .fillMaxWidth()
                                .testTag("rtsp_error_banner"),
                        ) {
                            Row(
                                modifier = Modifier.padding(12.dp),
                                horizontalArrangement = Arrangement.spacedBy(8.dp),
                                verticalAlignment = Alignment.Top,
                            ) {
                                Icon(
                                    imageVector = Icons.Filled.ErrorOutline,
                                    contentDescription = null,
                                    tint = MaterialTheme.colorScheme.onErrorContainer,
                                    modifier = Modifier.size(18.dp),
                                )
                                Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
                                    Text(
                                        text = rtspStatus.errorMessage,
                                        style = MaterialTheme.typography.labelMedium.copy(
                                            fontFamily = JetBrainsMonoFontFamily,
                                            fontSize = 11.sp,
                                        ),
                                        fontWeight = FontWeight.SemiBold,
                                        color = MaterialTheme.colorScheme.onErrorContainer,
                                    )
                                    Text(
                                        text = stringResource(R.string.rtsp_error_hint),
                                        style = MaterialTheme.typography.bodySmall,
                                        color = MaterialTheme.colorScheme.onErrorContainer,
                                    )
                                }
                            }
                        }
                    }
                }
            }

            // MQTT Config
            AnimatedVisibility(visible = mode == StreamSourceMode.RTSP_MQTT) {
                Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                    HorizontalDivider(color = MaterialTheme.colorScheme.outline)
                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                    ) {
                        Icon(
                            imageVector = Icons.Filled.Router,
                            contentDescription = null,
                            tint = CanaryGoldDark,
                            modifier = Modifier.size(18.dp),
                        )
                        Text(
                            text = stringResource(R.string.mqtt_section_title),
                            style = MaterialTheme.typography.titleSmall,
                        )
                    }

                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                    ) {
                        OutlinedTextField(
                            value = mqttHost,
                            onValueChange = { mqttHost = it; dirty = true },
                            label = { Text(stringResource(R.string.mqtt_host_label)) },
                            placeholder = { Text(stringResource(R.string.mqtt_host_placeholder)) },
                            singleLine = true,
                            textStyle = MaterialTheme.typography.bodySmall.copy(fontFamily = JetBrainsMonoFontFamily),
                            shape = ControlCornerShape,
                            modifier = Modifier
                                .weight(1.7f)
                                .testTag("mqtt_host_input"),
                        )
                        OutlinedTextField(
                            value = mqttPortText,
                            onValueChange = { next ->
                                mqttPortText = next.filter { it.isDigit() }.take(5)
                                dirty = true
                            },
                            label = { Text(stringResource(R.string.mqtt_port_label)) },
                            singleLine = true,
                            keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number),
                            textStyle = MaterialTheme.typography.bodySmall.copy(fontFamily = JetBrainsMonoFontFamily),
                            shape = ControlCornerShape,
                            modifier = Modifier
                                .weight(0.8f)
                                .testTag("mqtt_port_input"),
                        )
                    }

                    OutlinedTextField(
                        value = mqttTopic,
                        onValueChange = { mqttTopic = it; dirty = true },
                        label = { Text(stringResource(R.string.mqtt_topic_label)) },
                        placeholder = { Text(stringResource(R.string.mqtt_topic_placeholder)) },
                        singleLine = true,
                        textStyle = MaterialTheme.typography.bodySmall.copy(fontFamily = JetBrainsMonoFontFamily),
                        shape = ControlCornerShape,
                        modifier = Modifier
                            .fillMaxWidth()
                            .testTag("mqtt_topic_input"),
                    )

                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .height(48.dp)
                            .clickable { showCreds = !showCreds }
                            .testTag("mqtt_creds_toggle"),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.SpaceBetween,
                    ) {
                        Text(
                            text = stringResource(R.string.show_optional_creds),
                            style = MaterialTheme.typography.bodySmall,
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                        )
                        Icon(
                            if (showCreds) Icons.Filled.ExpandLess else Icons.Filled.ExpandMore,
                            contentDescription = null,
                            tint = MaterialTheme.colorScheme.onSurfaceVariant,
                        )
                    }

                    AnimatedVisibility(visible = showCreds) {
                        Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                            OutlinedTextField(
                                value = mqttUsername,
                                onValueChange = { mqttUsername = it; dirty = true },
                                label = { Text(stringResource(R.string.mqtt_user_label)) },
                                singleLine = true,
                                shape = ControlCornerShape,
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .testTag("mqtt_username_input"),
                            )
                            OutlinedTextField(
                                value = mqttPassword,
                                onValueChange = { mqttPassword = it; dirty = true },
                                label = { Text(stringResource(R.string.mqtt_pass_label)) },
                                singleLine = true,
                                visualTransformation = if (showPassword) VisualTransformation.None else PasswordVisualTransformation(),
                                trailingIcon = {
                                    IconButton(onClick = { showPassword = !showPassword }) {
                                        Icon(
                                            imageVector = if (showPassword) Icons.Filled.VisibilityOff else Icons.Filled.Visibility,
                                            contentDescription = stringResource(R.string.cd_toggle_password),
                                        )
                                    }
                                },
                                shape = ControlCornerShape,
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .testTag("mqtt_password_input"),
                            )
                        }
                    }

                    // Helpful hint when mosquitto binds 127.0.0.1 only
                    if (mqttStatus.isConnectionRefused || mqttStatus.status == MqttConnectionStatus.ERROR) {
                        Surface(
                            shape = RoundedCornerShape(12.dp),
                            color = MaterialTheme.colorScheme.errorContainer.copy(alpha = 0.85f),
                            modifier = Modifier.fillMaxWidth(),
                        ) {
                            Row(
                                modifier = Modifier.padding(12.dp),
                                horizontalArrangement = Arrangement.spacedBy(8.dp),
                                verticalAlignment = Alignment.Top,
                            ) {
                                Icon(
                                    imageVector = Icons.Filled.Info,
                                    contentDescription = null,
                                    tint = MaterialTheme.colorScheme.onErrorContainer,
                                    modifier = Modifier.size(18.dp),
                                )
                                Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
                                    if (!mqttStatus.errorMessage.isNullOrBlank()) {
                                        Text(
                                            text = mqttStatus.errorMessage,
                                            style = MaterialTheme.typography.labelMedium,
                                            fontWeight = FontWeight.SemiBold,
                                            color = MaterialTheme.colorScheme.onErrorContainer,
                                        )
                                    }
                                    Text(
                                        text = stringResource(R.string.mqtt_localhost_hint),
                                        style = MaterialTheme.typography.bodySmall,
                                        color = MaterialTheme.colorScheme.onErrorContainer,
                                    )
                                }
                            }
                        }
                    }
                }
            }

            if (!cameraStatusMsg.isNullOrBlank() && cameraStatusMsg.contains("RTSP", ignoreCase = true)) {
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
                        Icon(
                            Icons.Filled.CheckCircle,
                            contentDescription = null,
                            tint = CanaryGoldDark,
                            modifier = Modifier.size(18.dp),
                        )
                        Text(
                            text = cameraStatusMsg,
                            style = MaterialTheme.typography.bodySmall,
                            color = MaterialTheme.colorScheme.onPrimaryContainer,
                        )
                    }
                }
            }

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                OutlinedButton(
                    onClick = {
                        val preset = StreamSettings.recameraPreset()
                        mode = preset.sourceMode
                        rtspUrl = preset.rtspUrl
                        forceRtpTcp = preset.forceRtpTcp
                        mqttHost = preset.mqttHost
                        mqttPortText = preset.mqttPort.toString()
                        mqttTopic = preset.mqttTopic
                        mqttUsername = preset.mqttUsername
                        mqttPassword = preset.mqttPassword
                        boxScaleMode = preset.boxScaleMode
                        dirty = true
                    },
                    shape = ControlCornerShape,
                    modifier = Modifier
                        .weight(1f)
                        .height(48.dp)
                        .testTag("stream_apply_preset_button"),
                ) {
                    Text(
                        text = "Preset 0.2.7",
                        style = MaterialTheme.typography.labelMedium,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                    )
                }
                Button(
                    onClick = {
                        val parsedPort = mqttPortText.toIntOrNull()?.coerceIn(1, 65535)
                            ?: StreamSettings.DEFAULT_MQTT_PORT
                        dirty = false
                        onSaveStreamSettings(
                            StreamSettings(
                                sourceMode = mode,
                                rtspUrl = rtspUrl.trim(),
                                forceRtpTcp = forceRtpTcp,
                                mqttHost = mqttHost.trim(),
                                mqttPort = parsedPort,
                                mqttTopic = mqttTopic.trim(),
                                mqttUsername = mqttUsername.trim(),
                                mqttPassword = mqttPassword,
                                boxScaleMode = boxScaleMode,
                            )
                        )
                    },
                    shape = ControlCornerShape,
                    colors = ButtonDefaults.buttonColors(
                        containerColor = CanaryYellow,
                        contentColor = Color(0xFF0A0A0A),
                    ),
                    modifier = Modifier
                        .weight(1.4f)
                        .height(48.dp)
                        .testTag("stream_save_settings_button"),
                ) {
                    Text(
                        text = stringResource(R.string.save_stream_settings),
                        style = MaterialTheme.typography.labelMedium,
                        fontWeight = FontWeight.Bold,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                    )
                }
            }

            // Collapsible Live Diagnostic Log Viewer
            HorizontalDivider(color = MaterialTheme.colorScheme.outline)
            DiagnosticLogPanel(
                rtspStatus = rtspStatus,
                mqttStatus = mqttStatus,
            )
        }
    }
}

@Composable
private fun DiagnosticLogPanel(
    rtspStatus: RtspStatusState,
    mqttStatus: MqttStatusState,
) {
    val context = LocalContext.current
    var expanded by remember { mutableStateOf(false) }
    var copiedFeedback by remember { mutableStateOf(false) }
    val entries by ChickSightLogger.entries.collectAsStateWithLifecycle()
    val listState = rememberLazyListState()

    val warnOrErrCount = remember(entries) {
        entries.count { it.level == LogLevel.WARN || it.level == LogLevel.ERROR }
    }

    LaunchedEffect(copiedFeedback) {
        if (copiedFeedback) {
            delay(1_800L)
            copiedFeedback = false
        }
    }

    LaunchedEffect(expanded, entries.size) {
        if (expanded && entries.isNotEmpty()) {
            listState.scrollToItem(entries.lastIndex)
        }
    }

    Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .height(48.dp)
                .clip(ControlCornerShape)
                .clickable { expanded = !expanded }
                .padding(horizontal = 4.dp)
                .testTag("diagnostic_log_toggle"),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                Icon(
                    imageVector = Icons.Filled.BugReport,
                    contentDescription = null,
                    tint = if (warnOrErrCount > 0) MaterialTheme.colorScheme.error else CanaryGoldDark,
                    modifier = Modifier.size(18.dp),
                )
                Text(
                    text = stringResource(R.string.diag_log_title),
                    style = MaterialTheme.typography.titleSmall,
                )
                Surface(
                    shape = CircleShape,
                    color = if (warnOrErrCount > 0) {
                        MaterialTheme.colorScheme.errorContainer
                    } else {
                        MaterialTheme.colorScheme.surfaceVariant
                    },
                ) {
                    Text(
                        text = if (warnOrErrCount > 0) "${entries.size} · $warnOrErrCount!" else "${entries.size}",
                        style = MaterialTheme.typography.labelSmall.copy(
                            fontFamily = JetBrainsMonoFontFamily,
                            fontSize = 10.sp,
                            fontWeight = FontWeight.Bold,
                        ),
                        color = if (warnOrErrCount > 0) {
                            MaterialTheme.colorScheme.onErrorContainer
                        } else {
                            MaterialTheme.colorScheme.onSurfaceVariant
                        },
                        modifier = Modifier.padding(horizontal = 8.dp, vertical = 2.dp),
                    )
                }
            }
            Icon(
                imageVector = if (expanded) Icons.Filled.ExpandLess else Icons.Filled.ExpandMore,
                contentDescription = stringResource(R.string.cd_diag_log_toggle),
                tint = MaterialTheme.colorScheme.onSurfaceVariant,
            )
        }

        AnimatedVisibility(visible = expanded) {
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                // Telemetry Summary Strip
                Surface(
                    shape = RoundedCornerShape(10.dp),
                    color = MaterialTheme.colorScheme.surfaceVariant,
                    modifier = Modifier.fillMaxWidth(),
                ) {
                    Column(
                        modifier = Modifier.padding(horizontal = 10.dp, vertical = 8.dp),
                        verticalArrangement = Arrangement.spacedBy(2.dp),
                    ) {
                        Text(
                            text = "RTSP: ${rtspStatus.videoWidth}x${rtspStatus.videoHeight} SAR=${"%.2f".format(rtspStatus.pixelWidthHeightRatio)} · drop=${rtspStatus.droppedFrames} · retry=${rtspStatus.reconnectCount}",
                            style = MaterialTheme.typography.labelSmall.copy(
                                fontFamily = JetBrainsMonoFontFamily,
                                fontSize = 10.sp,
                            ),
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis,
                        )
                        val staleStr = if (mqttStatus.isStale) " · STALE(${mqttStatus.lastMessageAgeMs / 1000L}s)" else ""
                        Text(
                            text = "MQTT: rx=${mqttStatus.totalMessages} · drop=${mqttStatus.droppedMessages} · err=${mqttStatus.parseErrors} · retry=${mqttStatus.reconnectCount}$staleStr",
                            style = MaterialTheme.typography.labelSmall.copy(
                                fontFamily = JetBrainsMonoFontFamily,
                                fontSize = 10.sp,
                            ),
                            color = if (mqttStatus.isStale || mqttStatus.parseErrors > 0L) {
                                MaterialTheme.colorScheme.error
                            } else {
                                MaterialTheme.colorScheme.onSurfaceVariant
                            },
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis,
                        )
                    }
                }

                // Actions: Copy & Clear
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    OutlinedButton(
                        onClick = {
                            val text = ChickSightLogger.exportText()
                            if (text.isNotEmpty()) {
                                val cm = context.getSystemService(Context.CLIPBOARD_SERVICE) as? ClipboardManager
                                cm?.setPrimaryClip(ClipData.newPlainText("ChickSight Logs", text))
                                copiedFeedback = true
                            }
                        },
                        enabled = entries.isNotEmpty(),
                        shape = ControlCornerShape,
                        modifier = Modifier
                            .weight(1f)
                            .height(48.dp)
                            .testTag("diagnostic_log_copy_button"),
                    ) {
                        Icon(
                            imageVector = Icons.Filled.ContentCopy,
                            contentDescription = stringResource(R.string.cd_diag_log_copy),
                            modifier = Modifier.size(15.dp),
                        )
                        Spacer(modifier = Modifier.width(6.dp))
                        Text(
                            text = if (copiedFeedback) {
                                stringResource(R.string.diag_log_copied)
                            } else {
                                stringResource(R.string.diag_log_copy)
                            },
                            style = MaterialTheme.typography.labelMedium,
                        )
                    }
                    OutlinedButton(
                        onClick = { ChickSightLogger.clear() },
                        enabled = entries.isNotEmpty(),
                        shape = ControlCornerShape,
                        modifier = Modifier
                            .weight(1f)
                            .height(48.dp)
                            .testTag("diagnostic_log_clear_button"),
                    ) {
                        Icon(
                            imageVector = Icons.Filled.DeleteSweep,
                            contentDescription = stringResource(R.string.cd_diag_log_clear),
                            modifier = Modifier.size(15.dp),
                        )
                        Spacer(modifier = Modifier.width(6.dp))
                        Text(
                            text = stringResource(R.string.diag_log_clear),
                            style = MaterialTheme.typography.labelMedium,
                        )
                    }
                }

                // Scrollable Monospace Log Console
                Surface(
                    shape = RoundedCornerShape(12.dp),
                    color = Color(0xFF0F172A),
                    modifier = Modifier
                        .fillMaxWidth()
                        .heightIn(min = 96.dp, max = 220.dp)
                        .border(1.dp, MaterialTheme.colorScheme.outline, RoundedCornerShape(12.dp)),
                ) {
                    if (entries.isEmpty()) {
                        Box(
                            modifier = Modifier
                                .fillMaxWidth()
                                .padding(14.dp),
                            contentAlignment = Alignment.CenterStart,
                        ) {
                            Text(
                                text = stringResource(R.string.diag_log_empty),
                                style = MaterialTheme.typography.bodySmall.copy(
                                    fontFamily = JetBrainsMonoFontFamily,
                                    fontSize = 11.sp,
                                ),
                                color = Color(0xFF94A3B8),
                            )
                        }
                    } else {
                        LazyColumn(
                            state = listState,
                            modifier = Modifier
                                .fillMaxWidth()
                                .padding(horizontal = 10.dp, vertical = 8.dp),
                            verticalArrangement = Arrangement.spacedBy(4.dp),
                        ) {
                            items(entries, key = { it.id }) { entry ->
                                val levelColor = when (entry.level) {
                                    LogLevel.DEBUG -> Color(0xFF94A3B8)
                                    LogLevel.INFO -> Color(0xFF38BDF8)
                                    LogLevel.WARN -> CanaryYellow
                                    LogLevel.ERROR -> Color(0xFFF87171)
                                }
                                Text(
                                    text = "${entry.timeLabel} [${entry.level.shortTag}] ${entry.tag}: ${entry.message}",
                                    style = MaterialTheme.typography.bodySmall.copy(
                                        fontFamily = JetBrainsMonoFontFamily,
                                        fontSize = 10.sp,
                                        lineHeight = 14.sp,
                                    ),
                                    color = levelColor,
                                )
                            }
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun StatusChip(
    text: String,
    active: Boolean,
    isError: Boolean,
    modifier: Modifier = Modifier,
) {
    val bg = when {
        active -> ChuteLime.copy(alpha = 0.16f)
        isError -> MaterialTheme.colorScheme.errorContainer
        else -> MaterialTheme.colorScheme.surfaceVariant
    }
    val fg = when {
        active -> CanaryGoldDark
        isError -> MaterialTheme.colorScheme.onErrorContainer
        else -> MaterialTheme.colorScheme.onSurfaceVariant
    }
    Surface(
        shape = RoundedCornerShape(10.dp),
        color = bg,
        modifier = modifier.border(
            1.dp,
            when {
                active -> ChuteLime.copy(alpha = 0.45f)
                isError -> MaterialTheme.colorScheme.error.copy(alpha = 0.35f)
                else -> MaterialTheme.colorScheme.outline
            },
            RoundedCornerShape(10.dp),
        ),
    ) {
        Row(
            modifier = Modifier.padding(horizontal = 10.dp, vertical = 8.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(6.dp),
        ) {
            Icon(
                imageVector = when {
                    active -> Icons.Filled.CheckCircle
                    isError -> Icons.Filled.ErrorOutline
                    else -> Icons.Filled.Info
                },
                contentDescription = null,
                tint = fg,
                modifier = Modifier.size(14.dp),
            )
            Text(
                text = text,
                style = MaterialTheme.typography.labelSmall.copy(
                    fontFamily = JetBrainsMonoFontFamily,
                    fontWeight = FontWeight.SemiBold,
                ),
                color = fg,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
            )
        }
    }
}
