package com.example.data

import android.content.Context
import com.example.model.BoxScaleMode
import com.example.model.StreamSettings
import com.example.model.StreamSourceMode

class StreamSettingsStore(context: Context) {
    private val prefs = context.getSharedPreferences("chicksight_stream_prefs", Context.MODE_PRIVATE)

    fun load(): StreamSettings {
        val sourceMode = StreamSourceMode.fromWire(
            prefs.getString(KEY_SOURCE_MODE, StreamSourceMode.RTSP_MQTT.wireValue)
        )
        val rtspUrl = prefs.getString(KEY_RTSP_URL, StreamSettings.DEFAULT_RTSP_URL)
            ?.trim()
            .orEmpty()
        val forceRtpTcp = prefs.getBoolean(KEY_FORCE_RTP_TCP, true)
        val mqttHost = prefs.getString(KEY_MQTT_HOST, StreamSettings.DEFAULT_MQTT_HOST)
            ?.trim()
            .orEmpty()
        val mqttPort = prefs.getInt(KEY_MQTT_PORT, StreamSettings.DEFAULT_MQTT_PORT)
            .coerceIn(1, 65535)
        val mqttTopic = prefs.getString(KEY_MQTT_TOPIC, StreamSettings.DEFAULT_MQTT_TOPIC)
            ?.trim()
            .orEmpty()
        val mqttUsername = prefs.getString(KEY_MQTT_USERNAME, "").orEmpty()
        val mqttPassword = prefs.getString(KEY_MQTT_PASSWORD, "").orEmpty()
        val boxScaleMode = BoxScaleMode.fromWire(
            prefs.getString(KEY_BOX_SCALE_MODE, BoxScaleMode.LETTERBOX.wireValue)
        )

        return StreamSettings(
            sourceMode = sourceMode,
            rtspUrl = rtspUrl,
            forceRtpTcp = forceRtpTcp,
            mqttHost = mqttHost,
            mqttPort = mqttPort,
            mqttTopic = mqttTopic,
            mqttUsername = mqttUsername,
            mqttPassword = mqttPassword,
            boxScaleMode = boxScaleMode,
        )
    }

    fun save(settings: StreamSettings) {
        prefs.edit()
            .putString(KEY_SOURCE_MODE, settings.sourceMode.wireValue)
            .putString(KEY_RTSP_URL, settings.rtspUrl.trim())
            .putBoolean(KEY_FORCE_RTP_TCP, settings.forceRtpTcp)
            .putString(KEY_MQTT_HOST, settings.mqttHost.trim())
            .putInt(KEY_MQTT_PORT, settings.mqttPort.coerceIn(1, 65535))
            .putString(KEY_MQTT_TOPIC, settings.mqttTopic.trim())
            .putString(KEY_MQTT_USERNAME, settings.mqttUsername.trim())
            .putString(KEY_MQTT_PASSWORD, settings.mqttPassword)
            .putString(KEY_BOX_SCALE_MODE, settings.boxScaleMode.wireValue)
            .apply()
    }

    companion object {
        private const val KEY_SOURCE_MODE = "source_mode"
        private const val KEY_RTSP_URL = "rtsp_url"
        private const val KEY_FORCE_RTP_TCP = "force_rtp_tcp"
        private const val KEY_MQTT_HOST = "mqtt_host"
        private const val KEY_MQTT_PORT = "mqtt_port"
        private const val KEY_MQTT_TOPIC = "mqtt_topic"
        private const val KEY_MQTT_USERNAME = "mqtt_username"
        private const val KEY_MQTT_PASSWORD = "mqtt_password"
        private const val KEY_BOX_SCALE_MODE = "box_scale_mode"
    }
}
