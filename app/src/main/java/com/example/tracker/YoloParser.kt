package com.example.tracker

import com.example.model.BoxScaleMode
import com.example.model.CameraConfig
import com.example.model.CoordFormat
import com.example.model.CountingLine
import com.example.model.DetectedBox
import com.example.model.LineDirection
import com.example.model.LineOrientation
import com.example.util.ChickSightLogger
import com.example.util.DateTimeCompat
import org.json.JSONArray
import org.json.JSONObject
import kotlin.math.abs
import kotlin.math.hypot
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

data class ParsedDetectionFrame(
    val boxes: List<DetectedBox>,
    val lines: List<CountingLine>,
    val nodeCounts: List<Int>?,
    val totalCount: Int,
    val inZoneCount: Int,
    val avgConfidence: Double,
    val inferenceMs: Double,
    val fps: Double,
    val imageBase64: String?,
    val missingImage: Boolean,
    val frameWidth: Int,
    val frameHeight: Int,
    val timestamp: String,
    val sourceEpochMs: Long = 0L,
    val droppedBoxes: Int = 0,
    val mappingSummary: String = "",
)

object YoloParser {
    @Volatile
    private var lastMappingLogKey: String = ""

    private fun clamp01(value: Double): Double {
        if (!value.isFinite()) return 0.0
        return max(0.0, min(1.0, value))
    }

    private fun round4(value: Double): Double = (value * 10000.0).roundToInt() / 10000.0
    private fun round1(value: Double): Double = (value * 10.0).roundToInt() / 10.0

    fun normalizeLineDirection(
        dir: LineDirection?,
        orientation: LineOrientation? = null,
    ): LineDirection {
        if (dir != null) return dir
        return if (orientation == LineOrientation.VERTICAL) {
            LineDirection.LEFT_TO_RIGHT
        } else {
            LineDirection.TOP_TO_BOTTOM
        }
    }

    fun getOrientationForDirection(direction: LineDirection): LineOrientation =
        if (direction == LineDirection.LEFT_TO_RIGHT || direction == LineDirection.RIGHT_TO_LEFT) {
            LineOrientation.VERTICAL
        } else {
            LineOrientation.HORIZONTAL
        }

    fun configToCountingLine(config: CameraConfig?): CountingLine {
        val dir = normalizeLineDirection(config?.lineDirection, config?.lineOrientation)
        val orientation = getOrientationForDirection(dir)
        val rawPos = config?.linePosition ?: 0.55
        val pos = round4(min(0.9, max(0.1, if (rawPos.isFinite()) rawPos else 0.55)))
        return if (orientation == LineOrientation.VERTICAL) {
            CountingLine(x1 = pos, y1 = 0.0, x2 = pos, y2 = 1.0)
        } else {
            CountingLine(x1 = 0.0, y1 = pos, x2 = 1.0, y2 = pos)
        }
    }

    fun configToCountingLine(
        orientation: LineOrientation,
        linePosition: Double,
        direction: LineDirection,
    ): CountingLine {
        val effectiveOrientation = getOrientationForDirection(direction)
        val pos = round4(min(0.9, max(0.1, if (linePosition.isFinite()) linePosition else 0.55)))
        return if (effectiveOrientation == LineOrientation.VERTICAL) {
            CountingLine(x1 = pos, y1 = 0.0, x2 = pos, y2 = 1.0)
        } else {
            CountingLine(x1 = 0.0, y1 = pos, x2 = 1.0, y2 = pos)
        }
    }

    fun getLineCountingNormal(
        line: CountingLine,
        direction: LineDirection = LineDirection.TOP_TO_BOTTOM,
    ): Pair<Double, Double> {
        val dx = line.x2 - line.x1
        val dy = line.y2 - line.y1
        val len = hypot(dx, dy)
        if (len < 1e-6) return 0.0 to 1.0

        var nx = -dy / len
        var ny = dx / len

        val (tx, ty) = when (direction) {
            LineDirection.TOP_TO_BOTTOM -> 0.0 to 1.0
            LineDirection.BOTTOM_TO_TOP -> 0.0 to -1.0
            LineDirection.LEFT_TO_RIGHT -> 1.0 to 0.0
            LineDirection.RIGHT_TO_LEFT -> -1.0 to 0.0
        }

        val dot = nx * tx + ny * ty
        if (dot < -1e-6 || (abs(dot) <= 1e-6 && (dx < -1e-6 || dy < -1e-6))) {
            nx = -nx
            ny = -ny
        }
        return nx to ny
    }

    fun signedPerpDistance(
        px: Double,
        py: Double,
        line: CountingLine,
        direction: LineDirection = LineDirection.TOP_TO_BOTTOM,
    ): Double {
        val (nx, ny) = getLineCountingNormal(line, direction)
        return (px - line.x1) * nx + (py - line.y1) * ny
    }

    fun signedSideOfLine(px: Double, py: Double, line: CountingLine): Double {
        val dx = line.x2 - line.x1
        val dy = line.y2 - line.y1
        val raw = dx * (py - line.y1) - dy * (px - line.x1)
        return if (dx < -1e-6) -raw else raw
    }

    fun didTrackCrossLine(
        prevX: Double,
        prevY: Double,
        currX: Double,
        currY: Double,
        line: CountingLine,
        direction: LineDirection = LineDirection.TOP_TO_BOTTOM,
    ): Boolean {
        val dx1 = currX - prevX
        val dy1 = currY - prevY
        val dx2 = line.x2 - line.x1
        val dy2 = line.y2 - line.y1

        if (abs(dx2) < 1e-6 && abs(dy2) < 1e-6) return false

        val s1 = signedPerpDistance(prevX, prevY, line, direction)
        val s2 = signedPerpDistance(currX, currY, line, direction)

        if (s1 >= -1e-6 || s2 <= 1e-6) return false

        val denom = dx1 * dy2 - dy1 * dx2
        if (abs(denom) < 1e-9) return false

        val rx = line.x1 - prevX
        val ry = line.y1 - prevY
        val t = (rx * dy2 - ry * dx2) / denom
        val u = (rx * dy1 - ry * dx1) / denom

        return t >= -0.001 && t <= 1.001 && u >= -0.05 && u <= 1.05
    }

    private fun parseLinesArray(rawLines: JSONArray?): List<CountingLine> {
        if (rawLines == null) return emptyList()
        val result = mutableListOf<CountingLine>()
        for (i in 0 until rawLines.length()) {
            val item = rawLines.opt(i)
            when (item) {
                is JSONArray -> if (item.length() >= 4) {
                    val x1 = clamp01(item.optDouble(0, Double.NaN) * 0.01)
                    val y1 = clamp01(item.optDouble(1, Double.NaN) * 0.01)
                    val x2 = clamp01(item.optDouble(2, Double.NaN) * 0.01)
                    val y2 = clamp01(item.optDouble(3, Double.NaN) * 0.01)
                    result.add(CountingLine(round4(x1), round4(y1), round4(x2), round4(y2)))
                }
                is JSONObject -> {
                    val rx1 = item.optDouble("x1", Double.NaN)
                    val ry1 = item.optDouble("y1", Double.NaN)
                    val rx2 = item.optDouble("x2", Double.NaN)
                    val ry2 = item.optDouble("y2", Double.NaN)
                    if (rx1.isFinite() && ry1.isFinite() && rx2.isFinite() && ry2.isFinite()) {
                        val isPct = rx1 > 1.05 || ry1 > 1.05 || rx2 > 1.05 || ry2 > 1.05
                        val scale = if (isPct) 0.01 else 1.0
                        result.add(
                            CountingLine(
                                round4(clamp01(rx1 * scale)),
                                round4(clamp01(ry1 * scale)),
                                round4(clamp01(rx2 * scale)),
                                round4(clamp01(ry2 * scale)),
                            )
                        )
                    }
                }
            }
        }
        return result
    }

    private fun parseNodeCounts(data: JSONObject, root: JSONObject): List<Int>? {
        val raw = data.opt("counts") ?: data.opt("count") ?: root.opt("counts") ?: root.opt("count")
        return when (raw) {
            is Number -> listOf(max(0, raw.toDouble().roundToInt()))
            is JSONArray -> {
                val flat = mutableListOf<Int>()
                for (i in 0 until raw.length()) {
                    when (val entry = raw.opt(i)) {
                        is Number -> flat.add(max(0, entry.toDouble().roundToInt()))
                        is JSONArray -> {
                            for (j in 0 until entry.length()) {
                                val sub = entry.opt(j)
                                if (sub is Number) flat.add(max(0, sub.toDouble().roundToInt()))
                            }
                        }
                    }
                }
                flat.takeIf { it.isNotEmpty() }
            }
            else -> null
        }
    }

    fun parseRecameraPayload(
        rawJson: String,
        confidenceThreshold: Double = 0.45,
        coordFormat: CoordFormat = CoordFormat.CENTER,
        defaultFrameWidth: Int = 640,
        defaultFrameHeight: Int = 480,
        boxScaleMode: BoxScaleMode = BoxScaleMode.STRETCH,
        videoWidth: Int = 1920,
        videoHeight: Int = 1080,
    ): ParsedDetectionFrame? {
        val trimmed = rawJson.trim()
        if (trimmed.isEmpty()) return null
        val root = try {
            when {
                trimmed.startsWith("{") -> JSONObject(trimmed)
                trimmed.startsWith("[") -> JSONObject().put("boxes", JSONArray(trimmed))
                else -> {
                    ChickSightLogger.d(ChickSightLogger.TAG_YOLO, "Non-JSON payload ignored (len=${trimmed.length})")
                    return null
                }
            }
        } catch (e: Exception) {
            ChickSightLogger.w(ChickSightLogger.TAG_YOLO, "JSON parse error (len=${trimmed.length})", e)
            return null
        }
        return parseRecameraPayload(
            root = root,
            confidenceThreshold = confidenceThreshold,
            coordFormat = coordFormat,
            defaultFrameWidth = defaultFrameWidth,
            defaultFrameHeight = defaultFrameHeight,
            boxScaleMode = boxScaleMode,
            videoWidth = videoWidth,
            videoHeight = videoHeight,
        )
    }

    fun parseRecameraPayload(
        root: JSONObject,
        confidenceThreshold: Double = 0.45,
        coordFormat: CoordFormat = CoordFormat.CENTER,
        defaultFrameWidth: Int = 640,
        defaultFrameHeight: Int = 480,
        boxScaleMode: BoxScaleMode = BoxScaleMode.LETTERBOX,
        videoWidth: Int = 1920,
        videoHeight: Int = 1080,
    ): ParsedDetectionFrame? {
        // Handle brokers that wrap payload JSON as a string under "data"
        val rawDataObj = root.optJSONObject("data")
        val data = if (rawDataObj != null) {
            rawDataObj
        } else {
            val dataStr = root.optString("data", "").trim()
            if (dataStr.startsWith("{")) {
                runCatching { JSONObject(dataStr) }.getOrNull() ?: root
            } else {
                root
            }
        }
        val threshold = clamp01(confidenceThreshold)

        val resArr = data.optJSONArray("resolution") ?: root.optJSONArray("resolution")
        var frameWidth = (resArr?.takeIf { it.length() >= 2 }?.optDouble(0, Double.NaN)
            ?: data.optDouble("width", Double.NaN)
                .takeIf { it.isFinite() }
            ?: root.optDouble("width", Double.NaN)
                .takeIf { it.isFinite() }
            ?: defaultFrameWidth.toDouble()).toInt()
        var frameHeight = (resArr?.takeIf { it.length() >= 2 }?.optDouble(1, Double.NaN)
            ?: data.optDouble("height", Double.NaN)
                .takeIf { it.isFinite() }
            ?: root.optDouble("height", Double.NaN)
                .takeIf { it.isFinite() }
            ?: defaultFrameHeight.toDouble()).toInt()

        if (frameWidth <= 0) frameWidth = 640
        if (frameHeight <= 0) frameHeight = 480

        val parsedLines = parseLinesArray(data.optJSONArray("lines") ?: root.optJSONArray("lines"))
        val nodeCounts = parseNodeCounts(data, root)
        val primaryLine = parsedLines.firstOrNull()

        val rawList: JSONArray = when {
            (data.optJSONArray("boxes")?.length() ?: 0) > 0 -> data.getJSONArray("boxes")
            (data.optJSONArray("detections")?.length() ?: 0) > 0 -> data.getJSONArray("detections")
            (data.optJSONArray("objects")?.length() ?: 0) > 0 -> data.getJSONArray("objects")
            (data.optJSONArray("segments")?.length() ?: 0) > 0 -> {
                val segs = data.getJSONArray("segments")
                JSONArray().apply {
                    for (i in 0 until segs.length()) {
                        segs.optJSONArray(i)?.opt(0)?.let { put(it) }
                    }
                }
            }
            (data.optJSONArray("keypoints")?.length() ?: 0) > 0 -> {
                val kps = data.getJSONArray("keypoints")
                JSONArray().apply {
                    for (i in 0 until kps.length()) {
                        kps.optJSONArray(i)?.opt(0)?.let { put(it) }
                    }
                }
            }
            root.optJSONArray("boxes") != null -> root.getJSONArray("boxes")
            root.optJSONArray("detections") != null -> root.getJSONArray("detections")
            else -> JSONArray()
        }

        val labelsArr = data.optJSONArray("labels") ?: root.optJSONArray("labels")
        val tracksArr = data.optJSONArray("tracks") ?: root.optJSONArray("tracks")

        var inferenceMs = 0.0
        val perf = data.optJSONArray("perf") ?: root.optJSONArray("perf")
        if (perf != null && perf.length() >= 2) {
            var sum = 0.0
            for (i in 0 until perf.length()) {
                val v = perf.optDouble(i, 0.0)
                if (v.isFinite()) sum += v
            }
            inferenceMs = round1(sum)
        } else {
            val ms = listOf(
                data.optDouble("inferenceMs", Double.NaN),
                data.optDouble("inference_ms", Double.NaN),
                root.optDouble("inferenceMs", Double.NaN),
                root.optDouble("inference_ms", Double.NaN),
            ).firstOrNull { it.isFinite() }
            if (ms != null) inferenceMs = ms
        }

        var fps = listOf(
            data.optDouble("fps", Double.NaN),
            root.optDouble("fps", Double.NaN),
        ).firstOrNull { it.isFinite() && it > 0.0 } ?: 0.0
        if (fps <= 0.0 && inferenceMs > 0.0) {
            fps = round1(1000.0 / max(1.0, inferenceMs))
        }

        val rawImage = listOf(
            data.optString("image", ""),
            data.optString("frame", ""),
            root.optString("image", ""),
            root.optString("frame", ""),
        ).firstOrNull { it.length > 32 }

        val imageBase64 = rawImage?.let {
            if (it.startsWith("data:image/")) it else "data:image/jpeg;base64,$it"
        }
        val missingImage = imageBase64 == null && resArr != null

        val rawScores = mutableListOf<Double>()
        for (i in 0 until rawList.length()) {
            when (val item = rawList.opt(i)) {
                is JSONArray -> if (item.length() >= 5) {
                    val s = item.optDouble(4, Double.NaN)
                    if (s.isFinite()) rawScores.add(s)
                }
                is JSONObject -> {
                    val s = when {
                        item.has("conf") -> item.optDouble("conf", Double.NaN)
                        item.has("confidence") -> item.optDouble("confidence", Double.NaN)
                        item.has("score") -> item.optDouble("score", Double.NaN)
                        else -> Double.NaN
                    }
                    if (s.isFinite()) rawScores.add(s)
                }
            }
        }
        val hasFractionIn01 = rawScores.any { it > 0.0 && it < 1.0 }
        val hasScoreOver1 = rawScores.any { it > 1.0 }
        val isPercentScale = !hasFractionIn01 && (hasScoreOver1 || resArr != null)

        val parsedBoxes = mutableListOf<DetectedBox>()
        var inZoneCount = 0
        var confSum = 0.0
        var droppedBoxes = 0

        // Precompute exact letterbox padding geometry for this frame once (zero per-box overhead)
        val useLetterbox = boxScaleMode == BoxScaleMode.LETTERBOX && videoWidth > 0 && videoHeight > 0
        val scale: Double
        val contentW: Double
        val contentH: Double
        val padX: Double
        val padY: Double
        if (useLetterbox) {
            scale = min(
                frameWidth.toDouble() / videoWidth.toDouble(),
                frameHeight.toDouble() / videoHeight.toDouble(),
            )
            contentW = max(1.0, videoWidth.toDouble() * scale)
            contentH = max(1.0, videoHeight.toDouble() * scale)
            padX = (frameWidth.toDouble() - contentW) / 2.0
            padY = (frameHeight.toDouble() - contentH) / 2.0
        } else {
            scale = 1.0
            contentW = frameWidth.toDouble()
            contentH = frameHeight.toDouble()
            padX = 0.0
            padY = 0.0
        }

        val mappingSummary = if (useLetterbox) {
            "letterbox ${videoWidth}x${videoHeight}->${frameWidth}x${frameHeight} pad=(${round1(padX)},${round1(padY)}) active=(${round1(contentW)}x${round1(contentH)})"
        } else {
            "stretch ${frameWidth}x${frameHeight}->${videoWidth}x${videoHeight}"
        }
        val mappingKey = "$mappingSummary|fmt=${coordFormat.wireValue}"
        if (mappingKey != lastMappingLogKey) {
            lastMappingLogKey = mappingKey
            ChickSightLogger.i(ChickSightLogger.TAG_YOLO, "Coord mapping updated: $mappingKey")
        }

        for (i in 0 until rawList.length()) {
            val item = rawList.opt(i)
            var rx = 0.0
            var ry = 0.0
            var rw = 0.0
            var rh = 0.0
            var conf = 0.0
            var hasExplicitConf = true
            var label = "DOC"
            var trackId: String? = null

            when (item) {
                is JSONArray -> if (item.length() >= 5) {
                    rx = item.optDouble(0, Double.NaN)
                    ry = item.optDouble(1, Double.NaN)
                    rw = item.optDouble(2, Double.NaN)
                    rh = item.optDouble(3, Double.NaN)
                    conf = item.optDouble(4, Double.NaN)

                    val clsRaw = if (item.length() > 5 && !item.isNull(5)) item.opt(5) else null
                    val clsIndex = when (clsRaw) {
                        is Number -> clsRaw.toInt()
                        is String -> clsRaw.toIntOrNull()
                        else -> null
                    }
                    val labelByClass = if (clsIndex != null && labelsArr != null && clsIndex in 0 until labelsArr.length()) {
                        labelsArr.optString(clsIndex, "").trim()
                    } else {
                        ""
                    }
                    val labelByIndex = labelsArr?.optString(i, "")?.trim().orEmpty()
                    label = when {
                        labelByClass.isNotEmpty() -> labelByClass
                        clsRaw is String && clsRaw.isNotBlank() -> clsRaw.trim()
                        labelByIndex.isNotEmpty() -> labelByIndex
                        clsRaw != null -> "DOC-$clsRaw"
                        else -> "DOC"
                    }

                    if (tracksArr != null && i < tracksArr.length() && !tracksArr.isNull(i)) {
                        trackId = tracksArr.opt(i)?.toString()
                    }
                } else {
                    droppedBoxes++
                    continue
                }

                is JSONObject -> {
                    rx = listOf(
                        item.optDouble("x", Double.NaN),
                        item.optDouble("cx", Double.NaN),
                        item.optDouble("left", Double.NaN),
                    ).firstOrNull { it.isFinite() } ?: Double.NaN
                    ry = listOf(
                        item.optDouble("y", Double.NaN),
                        item.optDouble("cy", Double.NaN),
                        item.optDouble("top", Double.NaN),
                    ).firstOrNull { it.isFinite() } ?: Double.NaN
                    rw = listOf(
                        item.optDouble("w", Double.NaN),
                        item.optDouble("width", Double.NaN),
                    ).firstOrNull { it.isFinite() } ?: Double.NaN
                    rh = listOf(
                        item.optDouble("h", Double.NaN),
                        item.optDouble("height", Double.NaN),
                    ).firstOrNull { it.isFinite() } ?: Double.NaN

                    val rawScore = when {
                        item.has("conf") -> item.optDouble("conf", Double.NaN)
                        item.has("confidence") -> item.optDouble("confidence", Double.NaN)
                        item.has("score") -> item.optDouble("score", Double.NaN)
                        else -> {
                            hasExplicitConf = false
                            1.0
                        }
                    }
                    conf = rawScore

                    val clsIdObj = when {
                        item.has("classId") -> item.optInt("classId", -1)
                        item.has("class_id") -> item.optInt("class_id", -1)
                        item.has("target") -> item.optInt("target", -1)
                        else -> -1
                    }
                    val labelByClassObj = if (clsIdObj >= 0 && labelsArr != null && clsIdObj < labelsArr.length()) {
                        labelsArr.optString(clsIdObj, "").trim()
                    } else {
                        ""
                    }
                    val lbl = item.optString("label", "").trim()
                        .ifEmpty { item.optString("class", "").trim() }
                        .ifEmpty { labelByClassObj }
                        .ifEmpty { labelsArr?.optString(i, "")?.trim().orEmpty() }
                    if (lbl.isNotEmpty()) label = lbl

                    if (item.has("trackId") && !item.isNull("trackId")) {
                        trackId = item.opt("trackId")?.toString()
                    } else if (tracksArr != null && i < tracksArr.length() && !tracksArr.isNull(i)) {
                        trackId = tracksArr.opt(i)?.toString()
                    }
                }
                else -> {
                    droppedBoxes++
                    continue
                }
            }

            if (!rx.isFinite() || !ry.isFinite() || !rw.isFinite() || !rh.isFinite() || !conf.isFinite() || rw <= 0.0 || rh <= 0.0) {
                droppedBoxes++
                continue
            }
            if (hasExplicitConf && ((conf > 1.0 && conf <= 100.0) || (isPercentScale && conf in 0.0..100.0))) {
                conf /= 100.0
            }
            if (conf < threshold) continue

            val isPixel = resArr != null || rx > 1.5 || ry > 1.5 || rw > 1.5 || rh > 1.5

            // Convert edges (x1,y1,x2,y2) to normalized [0..1] video-frame space BEFORE clamping,
            // so boxes partially touching top/bottom YOLO letterbox padding clip accurately.
            val rawX1: Double
            val rawY1: Double
            val rawX2: Double
            val rawY2: Double
            if (coordFormat == CoordFormat.CENTER) {
                rawX1 = rx - rw / 2.0
                rawY1 = ry - rh / 2.0
                rawX2 = rx + rw / 2.0
                rawY2 = ry + rh / 2.0
            } else {
                rawX1 = rx
                rawY1 = ry
                rawX2 = rx + rw
                rawY2 = ry + rh
            }

            val topLeftX: Double
            val topLeftY: Double
            val bottomRightX: Double
            val bottomRightY: Double
            if (isPixel) {
                topLeftX = clamp01((rawX1 - padX) / contentW)
                topLeftY = clamp01((rawY1 - padY) / contentH)
                bottomRightX = clamp01((rawX2 - padX) / contentW)
                bottomRightY = clamp01((rawY2 - padY) / contentH)
            } else {
                topLeftX = clamp01(rawX1)
                topLeftY = clamp01(rawY1)
                bottomRightX = clamp01(rawX2)
                bottomRightY = clamp01(rawY2)
            }

            val nw = bottomRightX - topLeftX
            val nh = bottomRightY - topLeftY
            // Discard boxes lying completely inside the black top/bottom letterbox padding bars
            if (nw <= 0.0005 || nh <= 0.0005) {
                droppedBoxes++
                continue
            }

            val cx = clamp01(topLeftX + nw / 2.0)
            val cy = clamp01(topLeftY + nh / 2.0)

            val pastLine = primaryLine != null && signedSideOfLine(cx, cy, primaryLine) >= 0.0
            if (pastLine) inZoneCount++

            confSum += conf
            parsedBoxes.add(
                DetectedBox(
                    x = round4(topLeftX),
                    y = round4(topLeftY),
                    w = round4(nw),
                    h = round4(nh),
                    conf = round4(conf),
                    label = label.take(32),
                    trackId = trackId,
                    pastLine = pastLine,
                )
            )
        }

        val totalCount = parsedBoxes.size
        val avgConfidence = if (totalCount > 0) round1((confSum / totalCount) * 100.0) else 0.0

        val rawEpoch = listOf(
            data.optLong("timestamp", 0L),
            root.optLong("timestamp", 0L),
        ).firstOrNull { it > 0L } ?: 0L
        val sourceEpochMs = if (rawEpoch in 1L..9_999_999_999L) rawEpoch * 1000L else rawEpoch

        return ParsedDetectionFrame(
            boxes = parsedBoxes,
            lines = parsedLines,
            nodeCounts = nodeCounts,
            totalCount = totalCount,
            inZoneCount = inZoneCount,
            avgConfidence = avgConfidence,
            inferenceMs = inferenceMs,
            fps = fps,
            imageBase64 = imageBase64,
            missingImage = missingImage,
            frameWidth = frameWidth,
            frameHeight = frameHeight,
            timestamp = DateTimeCompat.nowIsoUtc(),
            sourceEpochMs = sourceEpochMs,
            droppedBoxes = droppedBoxes,
            mappingSummary = mappingSummary,
        )
    }
}
