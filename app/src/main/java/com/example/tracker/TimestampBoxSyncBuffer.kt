package com.example.tracker

import com.example.model.LiveDetectionState
import com.example.util.ChickSightLogger
import kotlin.math.abs

data class SyncedBoxMatch(
    val state: LiveDetectionState,
    val syncDeltaMs: Long,
    val clockSkewMs: Long,
    val droppedOutOfOrder: Long = 0L,
)

/**
 * Bounded, monotonic timestamp ring buffer that aligns SSCMA MQTT bounding-box payloads
 * against the active RTSP video display timeline (~100 ms buffer offset compensation).
 * Handles clock skew, out-of-order packets, duplicate timestamps, and NTP clock jumps safely.
 */
class TimestampBoxSyncBuffer(
    private val maxEntries: Int = 48,
    private val maxToleranceMs: Long = 250L,
) {
    private data class Entry(
        val rawSourceEpochMs: Long,
        val alignedEpochMs: Long,
        val receivedEpochMs: Long,
        val state: LiveDetectionState,
    )

    private val lock = Any()
    private val entries = ArrayDeque<Entry>(maxEntries)
    private var smoothedClockOffsetMs: Long? = null
    private var lastClockSkewMs: Long = 0L
    private var lastRawSourceEpochMs: Long = 0L
    private var droppedOutOfOrder: Long = 0L
    private var lastSkewLogMs: Long = 0L

    fun reset() = synchronized(lock) {
        entries.clear()
        smoothedClockOffsetMs = null
        lastClockSkewMs = 0L
        lastRawSourceEpochMs = 0L
        droppedOutOfOrder = 0L
        lastSkewLogMs = 0L
    }

    fun push(
        state: LiveDetectionState,
        receivedEpochMs: Long = System.currentTimeMillis(),
        targetDisplayDelayMs: Long = 100L,
    ): SyncedBoxMatch = synchronized(lock) {
        val rawTs = state.sourceEpochMs

        // Detect & drop out-of-order / replayed stale packets (unless clock jumped backward > 30s)
        if (rawTs > 0L && lastRawSourceEpochMs > 0L) {
            val rawDiff = rawTs - lastRawSourceEpochMs
            if (rawDiff < -30_000L) {
                ChickSightLogger.w(
                    ChickSightLogger.TAG_SYNC,
                    "Device clock jumped backward by ${rawDiff}ms — resetting sync buffer",
                )
                entries.clear()
                smoothedClockOffsetMs = null
            } else if (rawDiff < -50L) {
                droppedOutOfOrder++
                ChickSightLogger.d(
                    ChickSightLogger.TAG_SYNC,
                    "Dropped out-of-order MQTT frame (delta=${rawDiff}ms, total=$droppedOutOfOrder)",
                )
                val fallback = entries.lastOrNull()?.state ?: state
                return@synchronized SyncedBoxMatch(
                    state = fallback.copy(syncDeltaMs = abs(rawDiff)),
                    syncDeltaMs = abs(rawDiff),
                    clockSkewMs = lastClockSkewMs,
                    droppedOutOfOrder = droppedOutOfOrder,
                )
            }
        }
        if (rawTs > 0L) {
            lastRawSourceEpochMs = rawTs
        }

        val alignedTs: Long
        if (rawTs > 0L) {
            val instantOffset = receivedEpochMs - rawTs
            val prevOffset = smoothedClockOffsetMs
            val useOffset = if (abs(instantOffset) > 2_000L) {
                val updated = if (prevOffset == null || abs(instantOffset - prevOffset) > 30_000L) {
                    instantOffset
                } else {
                    ((prevOffset * 8L) + (instantOffset * 2L)) / 10L
                }
                smoothedClockOffsetMs = updated
                lastClockSkewMs = updated
                if (receivedEpochMs - lastSkewLogMs >= 10_000L) {
                    lastSkewLogMs = receivedEpochMs
                    ChickSightLogger.i(
                        ChickSightLogger.TAG_SYNC,
                        "Auto-compensating clock skew: ${updated}ms (targetDelay=${targetDisplayDelayMs}ms)",
                    )
                }
                updated
            } else {
                smoothedClockOffsetMs = null
                lastClockSkewMs = instantOffset
                0L
            }
            alignedTs = rawTs + useOffset
        } else {
            alignedTs = receivedEpochMs
        }

        if (entries.size >= maxEntries) {
            entries.removeFirst()
        }
        entries.addLast(
            Entry(
                rawSourceEpochMs = rawTs,
                alignedEpochMs = alignedTs,
                receivedEpochMs = receivedEpochMs,
                state = state,
            )
        )

        // Match latest box payload with alignedEpochMs <= (receivedEpochMs - targetDisplayDelayMs)
        val targetTime = receivedEpochMs - targetDisplayDelayMs.coerceIn(0L, 400L)
        var chosen: Entry? = null
        for (i in entries.lastIndex downTo 0) {
            val e = entries[i]
            if (e.alignedEpochMs <= targetTime) {
                chosen = e
                break
            }
        }
        val effective = if (chosen != null && (targetTime - chosen.alignedEpochMs) <= maxToleranceMs * 3L) {
            chosen
        } else {
            entries.last()
        }
        val syncDelta = abs(targetTime - effective.alignedEpochMs)

        SyncedBoxMatch(
            state = effective.state.copy(syncDeltaMs = syncDelta),
            syncDeltaMs = syncDelta,
            clockSkewMs = lastClockSkewMs,
            droppedOutOfOrder = droppedOutOfOrder,
        )
    }

    fun resolveForDisplayTime(
        targetDisplayTimeMs: Long,
        toleranceMs: Long = maxToleranceMs,
    ): SyncedBoxMatch? = synchronized(lock) {
        if (entries.isEmpty()) return null
        var candidate: Entry? = null
        for (i in entries.lastIndex downTo 0) {
            val entry = entries[i]
            if (entry.alignedEpochMs <= targetDisplayTimeMs) {
                candidate = entry
                break
            }
        }
        val chosen = candidate ?: entries.last()
        val delta = targetDisplayTimeMs - chosen.alignedEpochMs
        val effective = if (abs(delta) <= toleranceMs * 4L) chosen else entries.last()
        val effectiveDelta = abs(targetDisplayTimeMs - effective.alignedEpochMs)
        SyncedBoxMatch(
            state = effective.state.copy(syncDeltaMs = effectiveDelta),
            syncDeltaMs = effectiveDelta,
            clockSkewMs = lastClockSkewMs,
            droppedOutOfOrder = droppedOutOfOrder,
        )
    }
}
