#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "cs_common.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/time.h>
#include <unistd.h>

static int g_cs_log_level = (int)CS_LOG_INFO;

void cs_strlcpy(char *dst, const char *src, size_t dst_size) {
    if (!dst || dst_size == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t i = 0;
    while (i + 1 < dst_size && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

bool cs_parse_int_strict(const char *s, int *out_val) {
    if (!s || !s[0] || !out_val) return false;
    const char *p = s;
    if (*p == '+' || *p == '-') p++;
    if (!isdigit((unsigned char)*p)) return false;
    errno = 0;
    char *endp = NULL;
    long v = strtol(s, &endp, 10);
    if (errno == ERANGE || endp == s || *endp != '\0') return false;
    if (v < (long)INT_MIN || v > (long)INT_MAX) return false;
    *out_val = (int)v;
    return true;
}

const char *cs_strcasestr(const char *haystack, const char *needle) {
    if (!haystack || !needle) return NULL;
    if (!needle[0]) return haystack;
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; p++) {
        if (tolower((unsigned char)*p) == tolower((unsigned char)needle[0]) &&
            strncasecmp(p, needle, nlen) == 0) {
            return p;
        }
    }
    return NULL;
}

void cs_log_set_level(cs_log_level_t lvl) {
    int clamped = (int)lvl;
    if (clamped < (int)CS_LOG_ERROR) clamped = (int)CS_LOG_ERROR;
    if (clamped > (int)CS_LOG_DEBUG) clamped = (int)CS_LOG_DEBUG;
    __atomic_store_n(&g_cs_log_level, clamped, __ATOMIC_RELAXED);
}

cs_log_level_t cs_log_get_level(void) {
    return (cs_log_level_t)__atomic_load_n(&g_cs_log_level, __ATOMIC_RELAXED);
}

const char *cs_log_level_name(cs_log_level_t lvl) {
    switch (lvl) {
        case CS_LOG_ERROR: return "ERROR";
        case CS_LOG_WARN:  return "WARN";
        case CS_LOG_INFO:  return "INFO";
        case CS_LOG_DEBUG: return "DEBUG";
        default:           return "INFO";
    }
}

void cs_log_init_from_env(void) {
    const char *env = getenv("CHICKSIGHT_LOG_LEVEL");
    if (!env || !env[0]) env = getenv("CS_LOG_LEVEL");
    if (!env || !env[0]) return;
    if (strcasecmp(env, "error") == 0) cs_log_set_level(CS_LOG_ERROR);
    else if (strcasecmp(env, "warn") == 0 || strcasecmp(env, "warning") == 0) cs_log_set_level(CS_LOG_WARN);
    else if (strcasecmp(env, "info") == 0) cs_log_set_level(CS_LOG_INFO);
    else if (strcasecmp(env, "debug") == 0) cs_log_set_level(CS_LOG_DEBUG);
}

void cs_log_msg(cs_log_level_t level, const char *tag, const char *fmt, ...) {
    if ((int)level > __atomic_load_n(&g_cs_log_level, __ATOMIC_RELAXED) || !fmt) return;

    struct timeval tv;
    gettimeofday(&tv, NULL);
    time_t sec = tv.tv_sec;
    struct tm tm_loc;
    memset(&tm_loc, 0, sizeof(tm_loc));
    if (!localtime_r(&sec, &tm_loc)) {
        memset(&tm_loc, 0, sizeof(tm_loc));
        tm_loc.tm_year = 70;
        tm_loc.tm_mday = 1;
    }

    char line[1024];
    int ms = (int)(tv.tv_usec / 1000L);
    if (ms < 0) ms = 0;
    if (ms > 999) ms = 999;

    int hdr_len = snprintf(
        line, sizeof(line),
        "%04d-%02d-%02d %02d:%02d:%02d.%03d [%s] [%s] ",
        tm_loc.tm_year + 1900, tm_loc.tm_mon + 1, tm_loc.tm_mday,
        tm_loc.tm_hour, tm_loc.tm_min, tm_loc.tm_sec, ms,
        cs_log_level_name(level),
        (tag && tag[0]) ? tag : "core");
    if (hdr_len < 0) return;

    size_t pos = (size_t)hdr_len;
    if (pos >= sizeof(line) - 2) pos = sizeof(line) - 2;

    va_list ap;
    va_start(ap, fmt);
    int msg_len = vsnprintf(line + pos, sizeof(line) - 1 - pos, fmt, ap);
    va_end(ap);

    if (msg_len > 0) {
        size_t avail = sizeof(line) - 1 - pos;
        size_t add = ((size_t)msg_len < avail) ? (size_t)msg_len : (avail > 0 ? avail - 1 : 0);
        pos += add;
    }
    if (pos > 0 && line[pos - 1] == '\n') {
        /* Avoid double newline if caller included trailing \n */
    } else {
        line[pos++] = '\n';
    }
    line[pos] = '\0';

    /* Single atomic write to stderr avoids interleaved lines and requires zero heap memory */
    fwrite(line, 1, pos, stderr);
    fflush(stderr);
}

int64_t cs_now_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000LL + (int64_t)(tv.tv_usec / 1000LL);
}

uint64_t cs_monotonic_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)(ts.tv_nsec / 1000ULL);
}

static void format_iso_from_ms(int64_t ms, char *buf, size_t len) {
    if (!buf || len == 0) return;
    time_t sec = (time_t)(ms / 1000LL);
    int rem_ms = (int)(ms % 1000LL);
    if (rem_ms < 0) {
        rem_ms += 1000;
        sec -= 1;
    }
    struct tm tm_utc;
    memset(&tm_utc, 0, sizeof(tm_utc));
    if (!gmtime_r(&sec, &tm_utc)) {
        cs_strlcpy(buf, "1970-01-01T00:00:00.000Z", len);
        return;
    }
    snprintf(buf, len, "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ",
             tm_utc.tm_year + 1900, tm_utc.tm_mon + 1, tm_utc.tm_mday,
             tm_utc.tm_hour, tm_utc.tm_min, tm_utc.tm_sec, rem_ms);
}

void cs_iso_utc_now(char *buf, size_t len) {
    format_iso_from_ms(cs_now_ms(), buf, len);
}

void cs_iso_utc_offset(int64_t delta_sec, char *buf, size_t len) {
    format_iso_from_ms(cs_now_ms() + delta_sec * 1000LL, buf, len);
}

/* Portable UTC days since 1970-01-01 (Howard Hinnant civil algorithm) */
static int64_t days_from_civil(int64_t y, unsigned m, unsigned d) {
    y -= (m <= 2);
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? (unsigned)-3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

bool cs_parse_iso_ms(const char *iso, int64_t *out_ms) {
    if (!iso || !out_ms) return false;
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, s = 0, off = 0;
    int n = sscanf(iso, "%4d-%2d-%2dT%2d:%2d:%2d%n", &y, &mo, &d, &h, &mi, &s, &off);
    if (n < 3) return false;
    if (y < 1900 || y > 9999 || mo < 1 || mo > 12 || d < 1 || d > 31) return false;
    if (n < 6) {
        h = 0; mi = 0; s = 0;
    } else if (h < 0 || h > 23 || mi < 0 || mi > 59 || s < 0 || s > 60) {
        return false;
    }
    int ms = 0;
    const char *tail = (n >= 6 && off > 0) ? (iso + off) : (iso + strlen(iso));
    if (*tail == '.') {
        tail++;
        int mult = 100;
        while (*tail && isdigit((unsigned char)*tail)) {
            if (mult > 0) {
                ms += (*tail - '0') * mult;
                mult /= 10;
            }
            tail++;
        }
    }
    int64_t tz_offset_sec = 0;
    if (tail[0] == '+' || tail[0] == '-') {
        int sign = (tail[0] == '-') ? -1 : 1;
        int tzh = 0, tzm = 0;
        if (sscanf(tail + 1, "%2d:%2d", &tzh, &tzm) >= 1 ||
            sscanf(tail + 1, "%2d%2d", &tzh, &tzm) >= 1) {
            if (tzh < 0) tzh = 0;
            if (tzh > 23) tzh = 23;
            if (tzm < 0) tzm = 0;
            if (tzm > 59) tzm = 59;
            tz_offset_sec = (int64_t)sign * ((int64_t)tzh * 3600LL + (int64_t)tzm * 60LL);
        }
    }
    int64_t days = days_from_civil(y, (unsigned)mo, (unsigned)d);
    int64_t secs = days * 86400LL + (int64_t)h * 3600LL + (int64_t)mi * 60LL + (int64_t)s - tz_offset_sec;
    *out_ms = secs * 1000LL + ms;
    return true;
}

void cs_today_compact_utc(char *buf, size_t len) {
    if (!buf || len == 0) return;
    time_t now = time(NULL);
    struct tm tm_utc;
    memset(&tm_utc, 0, sizeof(tm_utc));
    if (!gmtime_r(&now, &tm_utc)) {
        cs_strlcpy(buf, "19700101", len);
        return;
    }
    snprintf(buf, len, "%04d%02d%02d",
             tm_utc.tm_year + 1900, tm_utc.tm_mon + 1, tm_utc.tm_mday);
}

void cs_local_date_key_from_ms(int64_t ms, char *buf, size_t len) {
    if (!buf || len == 0) return;
    time_t sec = (time_t)(ms / 1000LL);
    struct tm tm_loc;
    memset(&tm_loc, 0, sizeof(tm_loc));
    if (!localtime_r(&sec, &tm_loc)) {
        cs_strlcpy(buf, "1970-01-01", len);
        return;
    }
    snprintf(buf, len, "%04d-%02d-%02d",
             tm_loc.tm_year + 1900, tm_loc.tm_mon + 1, tm_loc.tm_mday);
}

void cs_local_date_key_offset(int day_offset, char *date_buf, size_t date_len,
                              char *label_buf, size_t label_len) {
    static const char *const ID_MONTHS[12] = {
        "Jan", "Feb", "Mar", "Apr", "Mei", "Jun",
        "Jul", "Agu", "Sep", "Okt", "Nov", "Des"
    };
    time_t now = time(NULL) + (time_t)day_offset * 86400;
    struct tm tm_loc;
    memset(&tm_loc, 0, sizeof(tm_loc));
    if (!localtime_r(&now, &tm_loc)) {
        if (date_buf && date_len > 0) cs_strlcpy(date_buf, "1970-01-01", date_len);
        if (label_buf && label_len > 0) cs_strlcpy(label_buf, "01 Jan", label_len);
        return;
    }
    if (date_buf && date_len > 0) {
        snprintf(date_buf, date_len, "%04d-%02d-%02d",
                 tm_loc.tm_year + 1900, tm_loc.tm_mon + 1, tm_loc.tm_mday);
    }
    if (label_buf && label_len > 0) {
        int m = tm_loc.tm_mon;
        if (m < 0 || m > 11) m = 0;
        snprintf(label_buf, label_len, "%02d %s", tm_loc.tm_mday, ID_MONTHS[m]);
    }
}

void cs_sleep_ms(int ms) {
    if (ms <= 0) return;
    struct timespec req;
    req.tv_sec = ms / 1000;
    req.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&req, NULL);
}
