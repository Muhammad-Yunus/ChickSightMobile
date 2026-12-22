package com.example.model

enum class StreamSourceMode(val wireValue: String) {
    RTSP_MQTT("rtsp_mqtt"),
    RTSP_WS("rtsp_ws"),
    WS_LEGACY("ws_legacy");

    companion object {
        fun fromWire(value: String?): StreamSourceMode = when (value) {
            "rtsp_ws" -> RTSP_WS
            "ws_legacy" -> WS_LEGACY
            else -> RTSP_MQTT
        }
    }
}

enum class BoxScaleMode(val wireValue: String) {
    LETTERBOX("letterbox"),
    STRETCH("stretch");

    companion object {
        fun fromWire(value: String?): BoxScaleMode = when (value) {
            "stretch" -> STRETCH
            else -> LETTERBOX
        }
    }
}

data class StreamSettings(
    val sourceMode: StreamSourceMode = StreamSourceMode.RTSP_MQTT,
    val rtspUrl: String = DEFAULT_RTSP_URL,
    val forceRtpTcp: Boolean = true,
    val mqttHost: String = DEFAULT_MQTT_HOST,
    val mqttPort: Int = DEFAULT_MQTT_PORT,
    val mqttTopic: String = DEFAULT_MQTT_TOPIC,
    val mqttUsername: String = "",
    val mqttPassword: String = "",
    val boxScaleMode: BoxScaleMode = BoxScaleMode.LETTERBOX,
) {
    val isRtspEnabled: Boolean
        get() = sourceMode == StreamSourceMode.RTSP_MQTT || sourceMode == StreamSourceMode.RTSP_WS

    val isMqttEnabled: Boolean
        get() = sourceMode == StreamSourceMode.RTSP_MQTT &&
            mqttHost.isNotBlank() &&
            mqttTopic.isNotBlank()

    companion object {
        const val DEFAULT_RTSP_URL = "rtsp://admin:admin@192.168.1.113:554/live"
        const val DEFAULT_MQTT_HOST = "192.168.1.113"
        const val DEFAULT_MQTT_PORT = 1883
        const val DEFAULT_MQTT_TOPIC = "sscma/v0/recamera/node/out/c1d50b35660d60fa"

        fun recameraPreset(): StreamSettings = StreamSettings(
            sourceMode = StreamSourceMode.RTSP_MQTT,
            rtspUrl = DEFAULT_RTSP_URL,
            forceRtpTcp = true,
            mqttHost = DEFAULT_MQTT_HOST,
            mqttPort = DEFAULT_MQTT_PORT,
            mqttTopic = DEFAULT_MQTT_TOPIC,
            mqttUsername = "",
            mqttPassword = "",
            boxScaleMode = BoxScaleMode.LETTERBOX,
        )
    }
}

enum class MqttConnectionStatus {
    DISCONNECTED,
    CONNECTING,
    CONNECTED,
    ERROR,
}

data class MqttStatusState(
    val status: MqttConnectionStatus = MqttConnectionStatus.DISCONNECTED,
    val errorMessage: String? = null,
    val isConnectionRefused: Boolean = false,
    val messagesPerSec: Double = 0.0,
    val totalMessages: Long = 0L,
    val droppedMessages: Long = 0L,
    val parseErrors: Long = 0L,
    val reconnectCount: Int = 0,
    val isStale: Boolean = false,
    val lastMessageAgeMs: Long = -1L,
)

enum class RtspPlaybackStatus {
    IDLE,
    BUFFERING,
    PLAYING,
    ERROR,
}

data class RtspStatusState(
    val status: RtspPlaybackStatus = RtspPlaybackStatus.IDLE,
    val videoWidth: Int = 0,
    val videoHeight: Int = 0,
    val pixelWidthHeightRatio: Float = 1f,
    val fps: Int = 0,
    val droppedFrames: Int = 0,
    val reconnectCount: Int = 0,
    val errorMessage: String? = null,
)
