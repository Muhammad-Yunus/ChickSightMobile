package com.example

import com.example.data.NodeRedApiClient
import com.example.model.CameraConfig
import com.example.model.CoordFormat
import com.example.model.CountingLine
import com.example.model.DetectedBox
import com.example.model.LineDirection
import com.example.model.LineOrientation
import com.example.tracker.ChuteObjectTracker
import com.example.tracker.YoloParser
import com.example.util.DateTimeCompat
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Test

class ChickSightCoreTest {

    @Test
    fun tracker_countsForwardCrossingOnce_topToBottom() {
        val tracker = ChuteObjectTracker()
        val line = CountingLine(x1 = 0.0, y1 = 0.55, x2 = 1.0, y2 = 0.55)

        val frame1 = listOf(DetectedBox(x = 0.45, y = 0.25, w = 0.08, h = 0.08, conf = 0.92, label = "DOC"))
        val res1 = tracker.update(frame1, line, LineDirection.TOP_TO_BOTTOM)
        assertEquals(0, res1.newlyCrossed)
        assertEquals(1, res1.boxes.size)
        assertFalse(res1.boxes.first().pastLine)

        val frame2 = listOf(DetectedBox(x = 0.45, y = 0.42, w = 0.08, h = 0.08, conf = 0.91, label = "DOC"))
        val res2 = tracker.update(frame2, line, LineDirection.TOP_TO_BOTTOM)
        assertEquals(0, res2.newlyCrossed)

        val frame3 = listOf(DetectedBox(x = 0.45, y = 0.62, w = 0.08, h = 0.08, conf = 0.94, label = "DOC"))
        val res3 = tracker.update(frame3, line, LineDirection.TOP_TO_BOTTOM)
        assertEquals(1, res3.newlyCrossed)
        assertTrue(res3.boxes.first().pastLine)

        // Continuing further past line must NOT recount same chick
        val frame4 = listOf(DetectedBox(x = 0.45, y = 0.78, w = 0.08, h = 0.08, conf = 0.93, label = "DOC"))
        val res4 = tracker.update(frame4, line, LineDirection.TOP_TO_BOTTOM)
        assertEquals(0, res4.newlyCrossed)
        assertEquals(res3.boxes.first().trackId, res4.boxes.first().trackId)
    }

    @Test
    fun tracker_ignoresWrongDirectionCrossing_andVerticalChuteWorks() {
        val tracker = ChuteObjectTracker()
        val verticalLine = YoloParser.configToCountingLine(
            orientation = LineOrientation.VERTICAL,
            linePosition = 0.50,
            direction = LineDirection.LEFT_TO_RIGHT,
        )

        // Chick enters on RIGHT (after) and moves LEFT (wrong direction for LEFT_TO_RIGHT)
        tracker.update(
            listOf(DetectedBox(x = 0.70, y = 0.45, w = 0.08, h = 0.08, conf = 0.9, label = "DOC")),
            verticalLine,
            LineDirection.LEFT_TO_RIGHT,
        )
        val reverseRes = tracker.update(
            listOf(DetectedBox(x = 0.30, y = 0.45, w = 0.08, h = 0.08, conf = 0.9, label = "DOC")),
            verticalLine,
            LineDirection.LEFT_TO_RIGHT,
        )
        assertEquals(0, reverseRes.newlyCrossed)

        tracker.reset()

        // Forward LEFT -> RIGHT
        tracker.update(
            listOf(DetectedBox(x = 0.25, y = 0.45, w = 0.08, h = 0.08, conf = 0.9, label = "DOC")),
            verticalLine,
            LineDirection.LEFT_TO_RIGHT,
        )
        val forwardRes = tracker.update(
            listOf(DetectedBox(x = 0.65, y = 0.45, w = 0.08, h = 0.08, conf = 0.9, label = "DOC")),
            verticalLine,
            LineDirection.LEFT_TO_RIGHT,
        )
        assertEquals(1, forwardRes.newlyCrossed)
    }

    @Test
    fun tracker_handlesNaNAndDuplicateBoxesSafely() {
        val tracker = ChuteObjectTracker()
        val line = CountingLine(x1 = 0.0, y1 = 0.55, x2 = 1.0, y2 = 0.55)

        val noisy = listOf(
            DetectedBox(x = Double.NaN, y = 0.2, w = 0.1, h = 0.1, conf = 0.9, label = "DOC"),
            DetectedBox(x = 0.30, y = 0.30, w = 0.12, h = 0.12, conf = 0.95, label = "DOC"),
            // Duplicate overlapping box (> 0.72 IoU)
            DetectedBox(x = 0.31, y = 0.31, w = 0.12, h = 0.12, conf = 0.65, label = "DOC"),
        )
        val res = tracker.update(noisy, line, LineDirection.TOP_TO_BOTTOM)
        assertEquals(1, res.boxes.size)
        assertEquals(0.95, res.boxes.first().conf, 1e-4)
    }

    @Test
    fun yoloParser_lineHelpersClampAndOrientCorrectly() {
        val cfg = CameraConfig(
            id = 1,
            userId = 1,
            name = "Cam",
            wsUrl = "",
            mjpegUrl = "",
            modelName = "DOC",
            coordFormat = CoordFormat.CENTER,
            confidenceThreshold = 0.45,
            targetBoxCapacity = 100,
            lineOrientation = LineOrientation.HORIZONTAL,
            linePosition = 0.99,
            lineDirection = LineDirection.RIGHT_TO_LEFT,
            updatedAt = "",
        )
        val line = YoloParser.configToCountingLine(cfg)
        // Direction RIGHT_TO_LEFT forces vertical orientation, clamped to 0.9
        assertEquals(0.9, line.x1, 1e-4)
        assertEquals(0.0, line.y1, 1e-4)
        assertEquals(0.9, line.x2, 1e-4)
        assertEquals(1.0, line.y2, 1e-4)

        assertTrue(
            YoloParser.didTrackCrossLine(
                prevX = 0.95,
                prevY = 0.5,
                currX = 0.80,
                currY = 0.5,
                line = line,
                direction = LineDirection.RIGHT_TO_LEFT,
            )
        )
    }

    @Test
    fun dateTimeCompat_formatsAndParsesIsoSafely() {
        val iso = DateTimeCompat.nowIsoUtc()
        assertNotNull(DateTimeCompat.parseIsoMillis(iso))
        assertNotNull(DateTimeCompat.localDateKeyFromIso(iso))
        assertNotNull(DateTimeCompat.formatLocalTimeHHmm(iso))
        assertEquals(7, DateTimeCompat.last7DaysBuckets().size)

        assertNotNull(DateTimeCompat.parseIsoMillis("2026-05-10T08:15:30Z"))
        assertNotNull(DateTimeCompat.parseIsoMillis("2026-05-10T08:15:30.123+07:00"))
    }

    @Test
    fun nodeRedClient_normalizesUrlsCleanly() {
        val client = NodeRedApiClient()
        assertEquals("http://192.168.42.1:1880", client.normalizeUrl("192.168.42.1:1880/"))
        assertEquals("https://hatchery.local", client.normalizeUrl("https://hatchery.local///"))
        assertEquals("", client.normalizeUrl("   "))
    }

    @Test
    fun rtspSdpSanitizer_fixesEmptySessionNameAndControlUrl() {
        val brokenSdp = listOf(
            "v=0",
            "o=- 0 0 IN IP4 192.168.1.113",
            "s=",
            "i=   ",
            "t=0 0",
            "m=video 0 RTP/AVP 96",
            "a=rtpmap:96 H264/90000",
            "a=control:rtsp://192.168.1.113:554/live/track0",
            "",
        ).joinToString("\r\n")

        val upRegex = Regex("rtsp://192\\.168\\.1\\.113(?::554)?", RegexOption.IGNORE_CASE)
        val (fixed, patchedCount) = com.example.data.RtspSdpSanitizingProxy.sanitizeSdp(
            rawSdp = brokenSdp,
            upstreamRtspRegex = upRegex,
            proxyBase = "rtsp://127.0.0.1:45123",
        )

        assertEquals(2, patchedCount)
        assertTrue(fixed.contains("s=reCamera\r\n"))
        assertTrue(fixed.contains("i=stream\r\n"))
        assertTrue(fixed.contains("a=control:rtsp://127.0.0.1:45123/live/track0\r\n"))
        assertFalse(fixed.contains("\r\ns=\r\n"))
    }

    @androidx.annotation.OptIn(androidx.media3.common.util.UnstableApi::class)
    @Test
    fun h264SdpSanitizer_repairsTruncatedSps_andPassesMedia3Parser() {
        // 1. Truncated High-profile SPS triggers IllegalStateException in Media3 ParsableNalUnitBitArray -> must be repaired
        val truncatedLine = "a=fmtp:96 packetization-mode=1; sprop-parameter-sets=Z2QAKKzZQHg=,aO4xsg=="
        val (repairedLine, reason) = com.example.data.H264SdpSanitizer.sanitizeFmtpLine(truncatedLine)
        assertNotNull("Expected truncated SPS to be repaired", reason)
        assertTrue("Expected real camera PPS to be preserved in repair reason: $reason", reason!!.contains("keptPps=true"))
        assertTrue(repairedLine.contains("sprop-parameter-sets="))

        // 2. Verify repaired SPS parses cleanly with Media3's REAL NalUnitUtil.parseSpsNalUnit at offset 4
        val spropPart = repairedLine.substringAfter("sprop-parameter-sets=").substringBefore(";")
        val spsB64 = spropPart.substringBefore(",")
        val ppsB64 = spropPart.substringAfter(",")
        assertEquals("aO4xsg==", ppsB64)
        val spsRaw = java.util.Base64.getDecoder().decode(spsB64)
        val withStart = ByteArray(4 + spsRaw.size)
        withStart[3] = 1
        System.arraycopy(spsRaw, 0, withStart, 4, spsRaw.size)
        val parsed = androidx.media3.container.NalUnitUtil.parseSpsNalUnit(withStart, 4, withStart.size)
        assertEquals(1920, parsed.width)
        assertEquals(1080, parsed.height)

        // 3. Also verify baseline minimal SPS parses cleanly with exact 1920x1080
        val baselineSps = com.example.data.H264SdpSanitizer.buildMinimalSps(66, 0xE0, 40, 1920, 1080)
        val baseWithStart = ByteArray(4 + baselineSps.size)
        baseWithStart[3] = 1
        System.arraycopy(baselineSps, 0, baseWithStart, 4, baselineSps.size)
        val parsedBase = androidx.media3.container.NalUnitUtil.parseSpsNalUnit(baseWithStart, 4, baseWithStart.size)
        assertEquals(1920, parsedBase.width)
        assertEquals(1080, parsedBase.height)

        // 4. Valid camera High-profile 1920x1080 SPS must remain completely untouched
        val validLine = "a=fmtp:96 packetization-mode=1; sprop-parameter-sets=Z2QAKKzZQHgCJ+XARAAAAwAEAAADAPA8YMqA,aO4xsg=="
        val (unchangedLine, unchangedReason) = com.example.data.H264SdpSanitizer.sanitizeFmtpLine(validLine)
        assertEquals(validLine, unchangedLine)
        assertEquals(null, unchangedReason)
    }
}
