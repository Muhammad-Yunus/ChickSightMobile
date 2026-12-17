#define _POSIX_C_SOURCE 200809L
#include "cs_common.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>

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
    gmtime_r(&sec, &tm_utc);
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
    if (mo < 1 || mo > 12 || d < 1 || d > 31) return false;
    if (n < 6) {
        h = 0; mi = 0; s = 0;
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
    gmtime_r(&now, &tm_utc);
    snprintf(buf, len, "%04d%02d%02d",
             tm_utc.tm_year + 1900, tm_utc.tm_mon + 1, tm_utc.tm_mday);
}

void cs_local_date_key_from_ms(int64_t ms, char *buf, size_t len) {
    if (!buf || len == 0) return;
    time_t sec = (time_t)(ms / 1000LL);
    struct tm tm_loc;
    memset(&tm_loc, 0, sizeof(tm_loc));
    localtime_r(&sec, &tm_loc);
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
    localtime_r(&now, &tm_loc);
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
