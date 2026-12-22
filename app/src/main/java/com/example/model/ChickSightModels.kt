package com.example.model

enum class LineOrientation(val wireValue: String) {
    HORIZONTAL("horizontal"),
    VERTICAL("vertical");

    companion object {
        fun fromWire(value: String?): LineOrientation =
            if (value == "vertical") VERTICAL else HORIZONTAL
    }
}

enum class LineDirection(val wireValue: String) {
    TOP_TO_BOTTOM("top_to_bottom"),
    BOTTOM_TO_TOP("bottom_to_top"),
    LEFT_TO_RIGHT("left_to_right"),
    RIGHT_TO_LEFT("right_to_left");

    companion object {
        fun fromWire(value: String?, orientation: LineOrientation = LineOrientation.HORIZONTAL): LineDirection =
            when (value) {
                "top_to_bottom" -> TOP_TO_BOTTOM
                "bottom_to_top" -> BOTTOM_TO_TOP
                "left_to_right" -> LEFT_TO_RIGHT
                "right_to_left" -> RIGHT_TO_LEFT
                else -> if (orientation == LineOrientation.VERTICAL) LEFT_TO_RIGHT else TOP_TO_BOTTOM
            }
    }
}

enum class CoordFormat(val wireValue: String) {
    CENTER("center"),
    TOPLEFT("topleft");

    companion object {
        fun fromWire(value: String?): CoordFormat =
            if (value == "topleft") TOPLEFT else CENTER
    }
}

enum class BatchStatus(val wireValue: String, val labelId: String) {
    ACTIVE("active", "Aktif"),
    COMPLETED("completed", "Selesai"),
    FLAGGED("flagged", "Perlu Cek");

    companion object {
        fun fromWire(value: String?): BatchStatus =
            when (value) {
                "active" -> ACTIVE
                "flagged" -> FLAGGED
                else -> COMPLETED
            }
    }
}

enum class AlertSeverity(val wireValue: String) {
    INFO("info"),
    WARNING("warning"),
    CRITICAL("critical");

    companion object {
        fun fromWire(value: String?): AlertSeverity =
            when (value) {
                "critical" -> CRITICAL
                "warning" -> WARNING
                else -> INFO
            }
    }
}

enum class BackendMode {
    NODERED,
    LOCAL,
}

enum class NavSection(val label: String, val shortLabel: String) {
    OVERVIEW("Beranda", "Beranda"),
    CAMERA("Kamera & Garis", "Kamera"),
    BATCHES("Sesi DOC", "Sesi"),
    THRESHOLDS("Pengaturan Hitungan", "Atur"),
    LOGS("Riwayat Hitungan", "Riwayat"),
}

data class UserProfile(
    val id: Int,
    val email: String,
    val name: String,
    val role: String,
)

data class CountingLine(
    val x1: Double,
    val y1: Double,
    val x2: Double,
    val y2: Double,
)

data class CameraConfig(
    val id: Int,
    val userId: Int,
    val name: String,
    val wsUrl: String,
    val mjpegUrl: String,
    val modelName: String,
    val coordFormat: CoordFormat,
    val confidenceThreshold: Double,
    val targetBoxCapacity: Int,
    val lineOrientation: LineOrientation,
    val linePosition: Double,
    val lineDirection: LineDirection,
    val updatedAt: String,
)

data class DetectedBox(
    val x: Double,
    val y: Double,
    val w: Double,
    val h: Double,
    val conf: Double,
    val label: String,
    val trackId: String? = null,
    val pastLine: Boolean = false,
)

data class LiveDetectionState(
    val boxes: List<DetectedBox>,
    val lines: List<CountingLine> = emptyList(),
    val lineDirection: LineDirection = LineDirection.TOP_TO_BOTTOM,
    val nodeCounts: List<Int>? = null,
    val totalCount: Int,
    val inZoneCount: Int = 0,
    val crossedDelta: Int = 0,
    val avgConfidence: Double,
    val inferenceMs: Double,
    val fps: Double,
    val imageBase64: String? = null,
    val missingImage: Boolean = false,
    val frameWidth: Int = 640,
    val frameHeight: Int = 480,
    val timestamp: String,
    val source: String,
    val sourceEpochMs: Long = 0L,
    val syncDeltaMs: Long? = null,
)

data class DocBatch(
    val id: Int,
    val userId: Int,
    val batchCode: String,
    val hatcherySource: String,
    val strain: String,
    val targetCount: Int,
    val countedTotal: Int,
    val avgConfidence: Double,
    val status: BatchStatus,
    val notes: String,
    val startedAt: String,
    val completedAt: String?,
)

data class DetectionSnapshot(
    val id: Int,
    val userId: Int,
    val batchId: Int?,
    val totalCount: Int,
    val avgConfidence: Double,
    val inferenceMs: Double,
    val fps: Double,
    val source: String,
    val boxes: List<DetectedBox>,
    val recordedAt: String,
)

data class DailyTrendItem(
    val date: String,
    val label: String,
    val total: Int,
    val batches: Int,
    val samples: Int,
)

data class AlertItem(
    val id: Int,
    val userId: Int,
    val severity: AlertSeverity,
    val title: String,
    val message: String,
    val isRead: Boolean,
    val createdAt: String,
)

data class DashboardPayload(
    val cameraConfig: CameraConfig,
    val activeBatch: DocBatch?,
    val latestSnapshot: DetectionSnapshot?,
    val batchesCount: Int,
    val todayTotalCounted: Int,
    val dailyTrend: List<DailyTrendItem>,
    val recentSnapshots: List<DetectionSnapshot>,
    val alerts: List<AlertItem>,
    val unreadAlertsCount: Int,
)

data class DiscoveredCameraClient(
    val deviceId: String,
    val ip: String,
    val name: String,
    val mode: String, // "ap" or "lan"
    val wsUrl: String,
    val mjpegUrl: String,
    val openPorts: List<Int>,
    val signalNote: String,
)

data class ChatMessage(
    val id: String,
    val isUser: Boolean,
    val text: String,
    val timestamp: String,
    val attachedFrame: Boolean = false,
    val isPlaceholderNotice: Boolean = false,
)
