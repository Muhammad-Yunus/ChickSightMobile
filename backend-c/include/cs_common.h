#ifndef CS_COMMON_H
#define CS_COMMON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CS_MAX_BOXES 128
#define CS_MAX_LINES 8
#define CS_MAX_NODE_COUNTS 16

typedef struct {
    int port;                   /* HTTP + /ws/live API port (default 1880) */
    int camera_port;            /* Optional direct reCamera-style WS port (default 8090, 0 disables) */
    char bind_host[64];         /* Default 0.0.0.0 */
    char db_path[512];          /* Path to chicksight-db.json */
    char model_path[512];       /* Path to .cvimodel (empty = simulation on host / wait for model) */
    char model_type[64];        /* yolov8 | yolov8_coco80 | yolov5 | yolov10 | custom */
    char model_config_json[512];/* Optional TDL model config path or inline */
    int vpss_grp;               /* SG2002 VPSS group (default 0) */
    int vpss_chn;               /* SG2002 VPSS channel (default 0) */
    int vpss_dev;               /* SG2002 VPSS dev for TDL preprocess (default 0) */
    int venc_chn;               /* SG2002 VENC channel for JPEG preview (default 1, -1 disables) */
    int jpeg_vpss_chn;          /* Optional separate VPSS chn (NV21/NV12) for JPEG preview (-1 = reuse vpss_chn) */
    int frame_width;            /* Expected capture width (default 640) */
    int frame_height;           /* Expected capture height (default 480) */
    int sim_fps;                /* Host simulator capture FPS when SG2002 HW absent (default 10) */
    int sim_chicks;             /* Host simulator mock DOC count (default 0; >0 enables synthetic moving chicks) */
    int worker_threads;         /* HTTP API worker thread count (default 4) */
    int enable_jpeg_preview;    /* Encode/emit JPEG preview on :8090 if available */
    char labels_csv[512];       /* Optional comma-separated class labels (overrides <model>.json) */
    char gemini_api_key[256];   /* GEMINI_API_KEY env var */
} cs_config_t;

int64_t cs_now_ms(void);
uint64_t cs_monotonic_us(void);
void cs_iso_utc_now(char *buf, size_t len);
void cs_iso_utc_offset(int64_t delta_sec, char *buf, size_t len);
bool cs_parse_iso_ms(const char *iso, int64_t *out_ms);
void cs_today_compact_utc(char *buf, size_t len);
void cs_local_date_key_from_ms(int64_t ms, char *buf, size_t len);
void cs_local_date_key_offset(int day_offset, char *date_buf, size_t date_len,
                              char *label_buf, size_t label_len);
void cs_sleep_ms(int ms);
void cs_strlcpy(char *dst, const char *src, size_t dst_size);
bool cs_parse_int_strict(const char *s, int *out_val);
const char *cs_strcasestr(const char *haystack, const char *needle);

typedef enum {
    CS_LOG_ERROR = 0,
    CS_LOG_WARN  = 1,
    CS_LOG_INFO  = 2,
    CS_LOG_DEBUG = 3
} cs_log_level_t;

void cs_log_init_from_env(void);
void cs_log_set_level(cs_log_level_t lvl);
cs_log_level_t cs_log_get_level(void);
const char *cs_log_level_name(cs_log_level_t lvl);
void cs_log_msg(cs_log_level_t level, const char *tag, const char *fmt, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 3, 4)))
#endif
    ;

#define CS_LOG_CHECK(lvl) ((int)(lvl) <= (int)cs_log_get_level())
#define CS_LOGE(tag, ...) do { if (CS_LOG_CHECK(CS_LOG_ERROR)) cs_log_msg(CS_LOG_ERROR, (tag), __VA_ARGS__); } while (0)
#define CS_LOGW(tag, ...) do { if (CS_LOG_CHECK(CS_LOG_WARN))  cs_log_msg(CS_LOG_WARN,  (tag), __VA_ARGS__); } while (0)
#define CS_LOGI(tag, ...) do { if (CS_LOG_CHECK(CS_LOG_INFO))  cs_log_msg(CS_LOG_INFO,  (tag), __VA_ARGS__); } while (0)
#define CS_LOGD(tag, ...) do { if (CS_LOG_CHECK(CS_LOG_DEBUG)) cs_log_msg(CS_LOG_DEBUG, (tag), __VA_ARGS__); } while (0)

#ifdef __cplusplus
}
#endif

#endif /* CS_COMMON_H */
