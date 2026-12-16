package com.example.util

import java.text.SimpleDateFormat
import java.util.Calendar
import java.util.Date
import java.util.Locale
import java.util.TimeZone

/**
 * API-24+ safe date/time helpers (avoids java.time.* which requires API 26+ or coreLibraryDesugaring).
 */
object DateTimeCompat {

    private val utcZone: TimeZone = TimeZone.getTimeZone("UTC")
    private val idLocale: Locale = Locale.forLanguageTag("id-ID")

    private fun utcIsoMillisFmt(): SimpleDateFormat =
        SimpleDateFormat("yyyy-MM-dd'T'HH:mm:ss.SSS'Z'", Locale.US).apply {
            timeZone = utcZone
        }

    private fun utcIsoSecFmt(): SimpleDateFormat =
        SimpleDateFormat("yyyy-MM-dd'T'HH:mm:ss'Z'", Locale.US).apply {
            timeZone = utcZone
        }

    private fun utcIsoOffsetFmt(): SimpleDateFormat =
        SimpleDateFormat("yyyy-MM-dd'T'HH:mm:ssXXX", Locale.US).apply {
            timeZone = utcZone
        }

    private fun localDayKeyFmt(): SimpleDateFormat =
        SimpleDateFormat("yyyy-MM-dd", Locale.US)

    private fun compactDateFmt(): SimpleDateFormat =
        SimpleDateFormat("yyyyMMdd", Locale.US)

    private fun trendLabelFmt(): SimpleDateFormat =
        SimpleDateFormat("dd MMM", idLocale)

    private fun hhmmFmt(): SimpleDateFormat =
        SimpleDateFormat("HH:mm", Locale.US)

    private fun logTimestampFmt(): SimpleDateFormat =
        SimpleDateFormat("dd MMM HH:mm:ss", idLocale)

    @Synchronized
    fun nowIsoUtc(): String = utcIsoMillisFmt().format(Date())

    @Synchronized
    fun plusSecondsIsoUtc(seconds: Long): String =
        utcIsoMillisFmt().format(Date(System.currentTimeMillis() + seconds * 1000L))

    @Synchronized
    fun todayCompactDate(): String = compactDateFmt().format(Date())

    @Synchronized
    fun parseIsoMillis(iso: String?): Long? {
        if (iso.isNullOrBlank()) return null
        val trimmed = iso.trim()
        val formats = listOf(utcIsoMillisFmt(), utcIsoSecFmt(), utcIsoOffsetFmt(), localDayKeyFmt())
        for (fmt in formats) {
            try {
                val parsed = fmt.parse(trimmed)
                if (parsed != null) return parsed.time
            } catch (_: Exception) {
                // try next format
            }
        }
        // Fallback for timestamps with fractional seconds & timezone offset e.g. 2026-01-01T12:00:00.123+07:00
        return try {
            val cleaned = trimmed.replace(Regex("\\.\\d+"), "")
            utcIsoOffsetFmt().parse(cleaned)?.time ?: utcIsoSecFmt().parse(cleaned)?.time
        } catch (_: Exception) {
            null
        }
    }

    @Synchronized
    fun localDateKeyFromIso(iso: String?): String? {
        val ms = parseIsoMillis(iso) ?: return iso?.take(10)?.takeIf { Regex("\\d{4}-\\d{2}-\\d{2}").matches(it) }
        return localDayKeyFmt().format(Date(ms))
    }

    @Synchronized
    fun todayLocalDateKey(): String = localDayKeyFmt().format(Date())

    @Synchronized
    fun last7DaysBuckets(): List<Pair<String, String>> {
        val cal = Calendar.getInstance()
        cal.set(Calendar.HOUR_OF_DAY, 0)
        cal.set(Calendar.MINUTE, 0)
        cal.set(Calendar.SECOND, 0)
        cal.set(Calendar.MILLISECOND, 0)
        val dayFmt = localDayKeyFmt()
        val lblFmt = trendLabelFmt()
        val out = ArrayList<Pair<String, String>>(7)
        for (offset in 6 downTo 0) {
            val c = (cal.clone() as Calendar).apply { add(Calendar.DAY_OF_YEAR, -offset) }
            val d = c.time
            out.add(dayFmt.format(d) to lblFmt.format(d))
        }
        return out
    }

    @Synchronized
    fun formatLocalTimeHHmm(iso: String?): String? {
        val ms = parseIsoMillis(iso) ?: return null
        return hhmmFmt().format(Date(ms))
    }

    @Synchronized
    fun formatNowHHmm(): String = hhmmFmt().format(Date())

    @Synchronized
    fun formatLogTimestamp(iso: String?): String {
        val ms = parseIsoMillis(iso) ?: return iso.orEmpty()
        return logTimestampFmt().format(Date(ms))
    }
}
