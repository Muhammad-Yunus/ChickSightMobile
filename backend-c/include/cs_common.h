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

#ifdef __cplusplus
}
#endif

#endif /* CS_COMMON_H */
