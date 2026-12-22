package com.example.util

import android.util.Log
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.concurrent.atomic.AtomicLong

enum class LogLevel(val shortTag: String) {
    DEBUG("D"),
    INFO("I"),
    WARN("W"),
    ERROR("E"),
}

data class DiagnosticLogEntry(
    val id: Long,
    val timestampMs: Long,
    val timeLabel: String,
    val level: LogLevel,
    val tag: String,
    val message: String,
)

/**
 * Thread-safe, bounded-memory structured logger that outputs both to Android Logcat
 * (`CS/RTSP`, `CS/MQTT`, `CS/YOLO`, `CS/SYNC`, `CS/PERF`) and an in-memory ring buffer
 * exposed as a StateFlow for in-app diagnostics without requiring adb.
 */
object ChickSightLogger {
    const val TAG_RTSP = "CS/RTSP"
    const val TAG_MQTT = "CS/MQTT"
    const val TAG_YOLO = "CS/YOLO"
    const val TAG_SYNC = "CS/SYNC"
    const val TAG_PERF = "CS/PERF"

    private const val MAX_ENTRIES = 160
    private val seq = AtomicLong(1L)
    private val lock = Any()
    private val buffer = ArrayDeque<DiagnosticLogEntry>(MAX_ENTRIES)
    private val timeFormatter = ThreadLocal.withInitial {
        SimpleDateFormat("HH:mm:ss.SSS", Locale.US)
    }

    private val _entries = MutableStateFlow<List<DiagnosticLogEntry>>(emptyList())
    val entries: StateFlow<List<DiagnosticLogEntry>> = _entries.asStateFlow()

    fun d(tag: String, message: String) {
        log(LogLevel.DEBUG, tag, message, null)
    }

    fun i(tag: String, message: String) {
        log(LogLevel.INFO, tag, message, null)
    }

    fun w(tag: String, message: String, throwable: Throwable? = null) {
        log(LogLevel.WARN, tag, message, throwable)
    }

    fun e(tag: String, message: String, throwable: Throwable? = null) {
        log(LogLevel.ERROR, tag, message, throwable)
    }

    private fun log(level: LogLevel, tag: String, message: String, throwable: Throwable?) {
        val fullMsg = if (throwable != null) {
            val reason = throwable.message?.take(120) ?: throwable::class.java.simpleName
            "$message | cause=$reason"
        } else {
            message
        }

        // Write to Android Logcat safely (no-op crash guard in local JVM unit tests)
        runCatching {
            when (level) {
                LogLevel.DEBUG -> Log.d(tag, fullMsg)
                LogLevel.INFO -> Log.i(tag, fullMsg)
                LogLevel.WARN -> if (throwable != null) Log.w(tag, fullMsg, throwable) else Log.w(tag, fullMsg)
                LogLevel.ERROR -> if (throwable != null) Log.e(tag, fullMsg, throwable) else Log.e(tag, fullMsg)
            }
        }

        val now = System.currentTimeMillis()
        val timeLabel = timeFormatter.get()?.format(Date(now)) ?: now.toString()
        val entry = DiagnosticLogEntry(
            id = seq.getAndIncrement(),
            timestampMs = now,
            timeLabel = timeLabel,
            level = level,
            tag = tag,
            message = fullMsg.take(280),
        )

        synchronized(lock) {
            if (buffer.size >= MAX_ENTRIES) {
                buffer.removeFirst()
            }
            buffer.addLast(entry)
            _entries.value = buffer.toList()
        }
    }

    fun clear() = synchronized(lock) {
        buffer.clear()
        _entries.value = emptyList()
    }

    fun exportText(): String = synchronized(lock) {
        buffer.joinToString("\n") { e ->
            "${e.timeLabel} [${e.level.shortTag}] ${e.tag}: ${e.message}"
        }
    }
}
