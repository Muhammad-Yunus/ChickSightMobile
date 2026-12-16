package com.example.tracker

import com.example.model.CountingLine
import com.example.model.DetectedBox
import com.example.model.LineDirection
import kotlin.math.abs
import kotlin.math.hypot
import kotlin.math.ln
import kotlin.math.max
import kotlin.math.min

data class TrackerFrameResult(
    val boxes: List<DetectedBox>,
    val newlyCrossed: Int,
    val inZoneCount: Int,
    val activeTrackCount: Int,
    val line: CountingLine,
    val direction: LineDirection,
)

class ChuteObjectTracker(
    private val hysteresisBand: Double = 0.018,
    private val maxMissedFrames: Int = 6,
    private val duplicateNmsIou: Double = 0.72,
) {
    private enum class Side { BEFORE, AFTER, UNKNOWN }

    private data class InternalTrack(
        val id: Int,
        var externalId: String?,
        var cx: Double,
        var cy: Double,
        var w: Double,
        var h: Double,
        var vx: Double,
        var vy: Double,
        var conf: Double,
        var label: String,
        var hits: Int,
        var missed: Int,
        var confirmedSide: Side,
        val initialDist: Double,
        var anchorX: Double,
        var anchorY: Double,
        var counted: Boolean,
    )

    private data class Prediction(
        val predCx: Double,
        val predCy: Double,
        val usedPrior: Boolean,
    )

    private data class Candidate(
        val trackIdx: Int,
        val detIdx: Int,
        val cost: Double,
    )

    private val trackerLock = Any()
    private var nextId = 1
    private val tracks = mutableListOf<InternalTrack>()
    private var chuteSpeed = 0.0

    fun reset() = synchronized(trackerLock) {
        tracks.clear()
        nextId = 1
        chuteSpeed = 0.0
    }

    private fun boxIou(
        ax: Double,
        ay: Double,
        aw: Double,
        ah: Double,
        bx: Double,
        by: Double,
        bw: Double,
        bh: Double,
    ): Double {
        val x1 = max(ax, bx)
        val y1 = max(ay, by)
        val x2 = min(ax + aw, bx + bw)
        val y2 = min(ay + ah, by + bh)
        val interW = max(0.0, x2 - x1)
        val interH = max(0.0, y2 - y1)
        val inter = interW * interH
        if (inter <= 0.0) return 0.0
        val areaA = max(1e-6, aw * ah)
        val areaB = max(1e-6, bw * bh)
        return inter / (areaA + areaB - inter)
    }

    private fun suppressDuplicateBoxes(boxes: List<DetectedBox>, iouThreshold: Double): List<DetectedBox> {
        if (boxes.size <= 1) return boxes
        val sorted = boxes.sortedByDescending { it.conf }
        val kept = mutableListOf<DetectedBox>()
        for (cand in sorted) {
            val isDuplicate = kept.any { prev ->
                boxIou(cand.x, cand.y, cand.w, cand.h, prev.x, prev.y, prev.w, prev.h) >= iouThreshold
            }
            if (!isDuplicate) kept.add(cand)
        }
        return kept
    }

    fun update(
        rawBoxes: List<DetectedBox>,
        line: CountingLine,
        direction: LineDirection = LineDirection.TOP_TO_BOTTOM,
    ): TrackerFrameResult = synchronized(trackerLock) {
        val validBoxes = rawBoxes.filter { b ->
            b.x.isFinite() && b.y.isFinite() && b.w.isFinite() && b.h.isFinite() && b.conf.isFinite()
        }
        val detections = suppressDuplicateBoxes(validBoxes, duplicateNmsIou)
        val band = hysteresisBand

        val (flowTx, flowTy) = when (direction) {
            LineDirection.TOP_TO_BOTTOM -> 0.0 to 1.0
            LineDirection.BOTTOM_TO_TOP -> 0.0 to -1.0
            LineDirection.LEFT_TO_RIGHT -> 1.0 to 0.0
            LineDirection.RIGHT_TO_LEFT -> -1.0 to 0.0
        }

        val priorSpeed = chuteSpeed * 0.85

        val predictions = tracks.map { tr ->
            if (tr.hits == 1 && priorSpeed > 0.04) {
                Prediction(
                    predCx = max(-0.15, min(1.15, tr.cx + flowTx * priorSpeed)),
                    predCy = max(-0.15, min(1.15, tr.cy + flowTy * priorSpeed)),
                    usedPrior = true,
                )
            } else {
                val damping = if (tr.missed > 0) 0.9 else 1.0
                Prediction(
                    predCx = max(-0.15, min(1.15, tr.cx + tr.vx * damping)),
                    predCy = max(-0.15, min(1.15, tr.cy + tr.vy * damping)),
                    usedPrior = false,
                )
            }
        }

        val candidates = mutableListOf<Candidate>()
        for (t in tracks.indices) {
            val tr = tracks[t]
            val pred = predictions[t]
            val predTopLeftX = pred.predCx - tr.w / 2.0
            val predTopLeftY = pred.predCy - tr.h / 2.0
            val lastTopLeftX = tr.cx - tr.w / 2.0
            val lastTopLeftY = tr.cy - tr.h / 2.0

            for (d in detections.indices) {
                val det = detections[d]
                val detCx = det.x + det.w / 2.0
                val detCy = det.y + det.h / 2.0

                val extMatch = det.trackId != null && tr.externalId != null && det.trackId == tr.externalId
                if (extMatch) {
                    candidates.add(Candidate(t, d, -1.0))
                    continue
                }

                val avgDiag = max(0.05, hypot((tr.w + det.w) * 0.5, (tr.h + det.h) * 0.5))
                val rx = detCx - pred.predCx
                val ry = detCy - pred.predCy

                val along = rx * flowTx + ry * flowTy
                val lateral = abs(rx * -flowTy + ry * flowTx)

                val measuredFlowSpeed = max(0.0, tr.vx * flowTx + tr.vy * flowTy)
                val hasFastVelocity = tr.hits >= 2 && measuredFlowSpeed >= 0.08
                val forwardGate = if (hasFastVelocity || pred.usedPrior) {
                    min(0.42, max(0.26, avgDiag * 2.4) + tr.missed * 0.06)
                } else {
                    min(0.58, max(0.44, avgDiag * 3.6) + tr.missed * 0.08)
                }
                val backwardGate = when {
                    hasFastVelocity -> min(0.18, max(0.11, avgDiag * 1.1) + tr.missed * 0.03)
                    pred.usedPrior -> min(0.38, max(0.12, priorSpeed + 0.08) + tr.missed * 0.03)
                    else -> min(0.10, max(0.06, avgDiag * 0.7) + tr.missed * 0.02)
                }
                val lateralGate = min(0.15, max(0.085, avgDiag * 1.0) + tr.missed * 0.02)

                val normLong = if (along >= 0.0) along / forwardGate else abs(along) / backwardGate
                val normLat = lateral / lateralGate
                val ellipDist = hypot(normLong, normLat)
                if (ellipDist > 1.0) continue

                val predIou = boxIou(predTopLeftX, predTopLeftY, tr.w, tr.h, det.x, det.y, det.w, det.h)
                val rawIou = boxIou(lastTopLeftX, lastTopLeftY, tr.w, tr.h, det.x, det.y, det.w, det.h)
                val bestIou = max(predIou, rawIou)

                val areaRatio = max(tr.w * tr.h, 1e-6) / max(det.w * det.h, 1e-6)
                val sizePenalty = min(1.0, abs(ln(areaRatio)) * 0.35)
                val cost = ellipDist * 0.62 + normLat * 0.16 + (1.0 - bestIou) * 0.14 + sizePenalty * 0.08
                if (cost.isFinite()) {
                    candidates.add(Candidate(t, d, cost))
                }
            }
        }

        candidates.sortBy { it.cost }
        val matchedTracks = mutableSetOf<Int>()
        val matchedDets = mutableSetOf<Int>()
        val detToTrack = mutableMapOf<Int, InternalTrack>()

        var newlyCrossed = 0
        var frameSpeedSum = 0.0
        var frameSpeedCount = 0

        for (c in candidates) {
            if (c.trackIdx in matchedTracks || c.detIdx in matchedDets) continue
            matchedTracks.add(c.trackIdx)
            matchedDets.add(c.detIdx)

            val tr = tracks[c.trackIdx]
            val det = detections[c.detIdx]
            val detCx = det.x + det.w / 2.0
            val detCy = det.y + det.h / 2.0

            val dt = tr.missed + 1
            val instVx = (detCx - tr.cx) / dt
            val instVy = (detCy - tr.cy) / dt
            val instFlow = instVx * flowTx + instVy * flowTy
            if (instFlow > 0.02 && instFlow < 0.45) {
                frameSpeedSum += instFlow
                frameSpeedCount += 1
            }

            if (tr.hits == 1) {
                tr.vx = instVx
                tr.vy = instVy
            } else {
                tr.vx = tr.vx * 0.45 + instVx * 0.55
                tr.vy = tr.vy * 0.45 + instVy * 0.55
            }
            tr.cx = detCx
            tr.cy = detCy
            tr.w = tr.w * 0.4 + det.w * 0.6
            tr.h = tr.h * 0.4 + det.h * 0.6
            tr.conf = det.conf
            tr.label = det.label
            tr.missed = 0
            tr.hits += 1
            if (det.trackId != null) tr.externalId = det.trackId

            val dist = YoloParser.signedPerpDistance(detCx, detCy, line, direction)
            if (!tr.counted) {
                val crossedFromBefore = tr.confirmedSide == Side.BEFORE &&
                    dist > band &&
                    YoloParser.didTrackCrossLine(tr.anchorX, tr.anchorY, detCx, detCy, line, direction)

                val crossedFromDeadbandStart = tr.confirmedSide == Side.UNKNOWN &&
                    tr.initialDist < -0.004 &&
                    dist > band &&
                    YoloParser.didTrackCrossLine(tr.anchorX, tr.anchorY, detCx, detCy, line, direction)

                if (crossedFromBefore || crossedFromDeadbandStart) {
                    tr.counted = true
                    tr.confirmedSide = Side.AFTER
                    tr.anchorX = detCx
                    tr.anchorY = detCy
                    newlyCrossed += 1
                } else if (dist < -band) {
                    tr.confirmedSide = Side.BEFORE
                    tr.anchorX = detCx
                    tr.anchorY = detCy
                } else if (dist > band && tr.confirmedSide == Side.UNKNOWN) {
                    tr.confirmedSide = Side.AFTER
                    tr.anchorX = detCx
                    tr.anchorY = detCy
                }
            }
            detToTrack[c.detIdx] = tr
        }

        val survivingTracks = mutableListOf<InternalTrack>()
        for (t in tracks.indices) {
            val tr = tracks[t]
            if (t in matchedTracks) {
                survivingTracks.add(tr)
                continue
            }
            tr.missed += 1
            tr.cx += tr.vx * 0.9
            tr.cy += tr.vy * 0.9
            tr.vx *= 0.85
            tr.vy *= 0.85

            val maxCoast = when {
                tr.counted || tr.confirmedSide == Side.AFTER -> min(2, maxMissedFrames)
                tr.hits <= 1 -> min(2, maxMissedFrames)
                else -> maxMissedFrames
            }
            val inBounds = tr.cx in -0.08..1.08 && tr.cy in -0.08..1.08
            if (tr.missed <= maxCoast && inBounds) {
                survivingTracks.add(tr)
            }
        }

        for (d in detections.indices) {
            if (d in matchedDets) continue
            val det = detections[d]
            val detCx = det.x + det.w / 2.0
            val detCy = det.y + det.h / 2.0
            val dist = YoloParser.signedPerpDistance(detCx, detCy, line, direction)
            val side = when {
                dist < -band -> Side.BEFORE
                dist > band -> Side.AFTER
                else -> Side.UNKNOWN
            }
            val newTrack = InternalTrack(
                id = nextId++,
                externalId = det.trackId,
                cx = detCx,
                cy = detCy,
                w = det.w,
                h = det.h,
                vx = 0.0,
                vy = 0.0,
                conf = det.conf,
                label = det.label,
                hits = 1,
                missed = 0,
                confirmedSide = side,
                initialDist = dist,
                anchorX = detCx,
                anchorY = detCy,
                counted = false,
            )
            survivingTracks.add(newTrack)
            detToTrack[d] = newTrack
        }

        if (frameSpeedCount > 0) {
            val avgSpeed = frameSpeedSum / frameSpeedCount
            chuteSpeed = if (chuteSpeed == 0.0) avgSpeed else chuteSpeed * 0.6 + avgSpeed * 0.4
        } else if (detections.isEmpty()) {
            chuteSpeed *= 0.94
        }

        tracks.clear()
        tracks.addAll(survivingTracks)

        var inZoneCount = 0
        val outBoxes = detections.mapIndexed { idx, det ->
            val tr = detToTrack[idx]
            val detCx = det.x + det.w / 2.0
            val detCy = det.y + det.h / 2.0
            val dist = YoloParser.signedPerpDistance(detCx, detCy, line, direction)
            val pastLine = (tr?.counted == true) || dist >= 0.0
            if (pastLine) inZoneCount += 1
            det.copy(
                trackId = tr?.id?.toString() ?: det.trackId,
                pastLine = pastLine,
            )
        }

        return TrackerFrameResult(
            boxes = outBoxes,
            newlyCrossed = newlyCrossed,
            inZoneCount = inZoneCount,
            activeTrackCount = tracks.size,
            line = line,
            direction = direction,
        )
    }
}
