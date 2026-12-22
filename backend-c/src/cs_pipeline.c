#include "cs_pipeline.h"
#include "cs_crypto.h"
#include "cs_tracker.h"
#include "cs_yolo_post.h"
#include "cJSON.h"

#if defined(CHICKSIGHT_SG2002_TDL) && CHICKSIGHT_SG2002_TDL
#include "cs_sg2002_cvi.h"
#endif

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define FRAME_QUEUE_CAP 1
#define MAX_SIM_CHICKS 32
#define MAX_IOU_TRACKS 64

typedef struct {
    bool valid;
    uint64_t frame_id;
    uint64_t capture_us;
    int width;
    int height;
    char *jpeg_b64;
#if defined(CHICKSIGHT_SG2002_TDL) && CHICKSIGHT_SG2002_TDL
    cs_sg2002_frame_t hw_frame;
#endif
} cs_queued_frame_t;

typedef struct {
    double cx, cy, w, h;
    int track_id;
    uint64_t last_seen_frame;
    bool active;
} cs_iou_track_t;

struct cs_pipeline {
    cs_config_t cfg;
    cs_store_t *store;
    cs_ws_hub_t *ws_hub;

    pthread_mutex_t stats_lock;
    volatile bool running;
    cs_pipeline_stats_t stats;

    /* Bounded producer-consumer queue between Thread 1 (VPSS) and Thread 2 (TPU) */
    pthread_mutex_t q_lock;
    pthread_cond_t q_not_empty;
    cs_queued_frame_t queue[FRAME_QUEUE_CAP];
    int q_head;
    int q_tail;
    int q_count;

    pthread_t vpss_thread;
    pthread_t tpu_thread;
    bool vpss_started;
    bool tpu_started;

    /* Lightweight C IoU tracker when detections lack a hardware/TDL track ID */
    cs_iou_track_t iou_tracks[MAX_IOU_TRACKS];
    int next_iou_id;

    /* Class labels resolved from --labels CSV or companion <model>.json */
    char class_labels[CS_MAX_CLASS_LABELS][33];
    int class_labels_count;
    cs_model_meta_t model_meta;

#if defined(CHICKSIGHT_SG2002_TDL) && CHICKSIGHT_SG2002_TDL
    cs_sg2002_ctx_t *hw_ctx;
#endif
};

static void trim_ws(char *s) {
    if (!s) return;
    size_t len = strlen(s);
    size_t start = 0;
    while (start < len && (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n')) {
        start++;
    }
    size_t end = len;
    while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r' || s[end - 1] == '\n')) {
        end--;
    }
    if (start > 0 && end > start) memmove(s, s + start, end - start);
    s[end - start] = '\0';
}

int cs_pipeline_load_class_labels(const cs_config_t *cfg, char labels[][33],
                                  int max_labels, double *out_default_tscore) {
    if (out_default_tscore) *out_default_tscore = 0.0;
    if (!cfg || !labels || max_labels <= 0) return 0;

    int count = 0;
    if (cfg->labels_csv[0]) {
        char buf[512];
        cs_strlcpy(buf, cfg->labels_csv, sizeof(buf));
        char *saveptr = NULL;
        for (char *tok = strtok_r(buf, ",", &saveptr);
             tok && count < max_labels;
             tok = strtok_r(NULL, ",", &saveptr)) {
            trim_ws(tok);
            if (tok[0]) {
                cs_strlcpy(labels[count++], tok, 33);
            }
        }
        return count;
    }

    if (!cfg->model_path[0]) return 0;

    char json_path[520];
    cs_strlcpy(json_path, cfg->model_path, sizeof(json_path));
    char *slash = strrchr(json_path, '/');
    char *dot = strrchr(json_path, '.');
    if (dot && (!slash || dot > slash) && (size_t)(dot - json_path) + 6 < sizeof(json_path)) {
        strcpy(dot, ".json");
    } else if (strlen(json_path) + 6 < sizeof(json_path)) {
        strcat(json_path, ".json");
    } else {
        return 0;
    }

    FILE *fp = fopen(json_path, "rb");
    if (!fp) return 0;
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return 0; }
    long sz = ftell(fp);
    if (sz <= 0 || sz > 262144) { fclose(fp); return 0; }
    rewind(fp);
    char *raw = (char *)malloc((size_t)sz + 1);
    if (!raw) { fclose(fp); return 0; }
    size_t rd = fread(raw, 1, (size_t)sz, fp);
    fclose(fp);
    raw[rd] = '\0';

    cJSON *root = cJSON_Parse(raw);
    free(raw);
    if (!root || !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return 0;
    }
    cJSON *classes = cJSON_GetObjectItemCaseSensitive(root, "classes");
    if (cJSON_IsArray(classes)) {
        cJSON *el = NULL;
        cJSON_ArrayForEach(el, classes) {
            if (count >= max_labels) break;
            if (cJSON_IsString(el) && el->valuestring && el->valuestring[0]) {
                cs_strlcpy(labels[count], el->valuestring, 33);
            } else {
                snprintf(labels[count], 33, "class_%d", count);
            }
            count++;
        }
    }
    if (out_default_tscore) {
        cJSON *ts = cJSON_GetObjectItemCaseSensitive(root, "tscore");
        if (!cJSON_IsNumber(ts)) ts = cJSON_GetObjectItemCaseSensitive(root, "threshold");
        if (cJSON_IsNumber(ts) && ts->valuedouble > 0.0 && ts->valuedouble < 1.0) {
            *out_default_tscore = ts->valuedouble;
        }
    }
    cJSON_Delete(root);
    return count;
}

static void free_queued_frame(cs_pipeline_t *p, cs_queued_frame_t *qf) {
    if (!qf) return;
    free(qf->jpeg_b64);
    qf->jpeg_b64 = NULL;
#if defined(CHICKSIGHT_SG2002_TDL) && CHICKSIGHT_SG2002_TDL
    if (p && p->hw_ctx && qf->hw_frame.has_vframe) {
        cs_sg2002_release_frame(p->hw_ctx, p->cfg.vpss_grp, p->cfg.vpss_chn, &qf->hw_frame);
    }
    memset(&qf->hw_frame, 0, sizeof(qf->hw_frame));
#else
    (void)p;
#endif
    qf->valid = false;
}

static void queue_push_drop_oldest(cs_pipeline_t *p, const cs_queued_frame_t *frame) {
    bool dropped = false;
    uint64_t drop_count = 0;
    pthread_mutex_lock(&p->q_lock);
    if (p->q_count == FRAME_QUEUE_CAP) {
        /* Drop oldest frame so VPSS pipeline never stalls waiting on TPU */
        free_queued_frame(p, &p->queue[p->q_head]);
        p->q_head = (p->q_head + 1) % FRAME_QUEUE_CAP;
        p->q_count--;
        pthread_mutex_lock(&p->stats_lock);
        p->stats.dropped_frames++;
        drop_count = p->stats.dropped_frames;
        pthread_mutex_unlock(&p->stats_lock);
        dropped = true;
    }
    p->queue[p->q_tail] = *frame;
    p->queue[p->q_tail].valid = true;
    p->q_tail = (p->q_tail + 1) % FRAME_QUEUE_CAP;
    p->q_count++;
    pthread_cond_signal(&p->q_not_empty);
    pthread_mutex_unlock(&p->q_lock);
    if (dropped && (drop_count == 1 || (drop_count % 100) == 0)) {
        CS_LOGW("PIPE", "TPU frame queue full (%d); dropped oldest frame (total dropped=%llu)",
                FRAME_QUEUE_CAP, (unsigned long long)drop_count);
    }
}

static bool queue_pop(cs_pipeline_t *p, cs_queued_frame_t *out) {
    pthread_mutex_lock(&p->q_lock);
    while (p->q_count == 0 && __atomic_load_n(&p->running, __ATOMIC_ACQUIRE)) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += 100000000L; /* 100ms */
        if (ts.tv_nsec >= 1000000000L) {
            ts.tv_sec += 1;
            ts.tv_nsec -= 1000000000L;
        }
        pthread_cond_timedwait(&p->q_not_empty, &p->q_lock, &ts);
    }
    if (!__atomic_load_n(&p->running, __ATOMIC_ACQUIRE) && p->q_count == 0) {
        pthread_mutex_unlock(&p->q_lock);
        return false;
    }
    *out = p->queue[p->q_head];
    memset(&p->queue[p->q_head], 0, sizeof(cs_queued_frame_t));
    p->q_head = (p->q_head + 1) % FRAME_QUEUE_CAP;
    p->q_count--;
    pthread_mutex_unlock(&p->q_lock);
    return true;
}

static double box_iou(double cx1, double cy1, double w1, double h1,
                      double cx2, double cy2, double w2, double h2) {
    double ax1 = cx1 - w1 * 0.5, ay1 = cy1 - h1 * 0.5;
    double ax2 = cx1 + w1 * 0.5, ay2 = cy1 + h1 * 0.5;
    double bx1 = cx2 - w2 * 0.5, by1 = cy2 - h2 * 0.5;
    double bx2 = cx2 + w2 * 0.5, by2 = cy2 + h2 * 0.5;
    double ix1 = ax1 > bx1 ? ax1 : bx1;
    double iy1 = ay1 > by1 ? ay1 : by1;
    double ix2 = ax2 < bx2 ? ax2 : bx2;
    double iy2 = ay2 < by2 ? ay2 : by2;
    double iw = ix2 - ix1, ih = iy2 - iy1;
    if (iw <= 0.0 || ih <= 0.0) return 0.0;
    double inter = iw * ih;
    double area = w1 * h1 + w2 * h2 - inter;
    return area > 1e-9 ? inter / area : 0.0;
}

static void assign_fallback_track_ids(cs_pipeline_t *p, cs_parsed_frame_t *frame, uint64_t fid) {
    if (p->next_iou_id <= 0 || p->next_iou_id >= 2000000000) p->next_iou_id = 1;
    for (int i = 0; i < MAX_IOU_TRACKS; i++) {
        if (p->iou_tracks[i].active && fid - p->iou_tracks[i].last_seen_frame > 15) {
            p->iou_tracks[i].active = false;
        }
    }
    for (int b = 0; b < frame->boxes_count; b++) {
        cs_detected_box_t *box = &frame->boxes[b];
        if (box->has_track_id) continue;
        double cx = box->x + box->w * 0.5;
        double cy = box->y + box->h * 0.5;
        int best_idx = -1;
        double best_score = 0.25;
        for (int t = 0; t < MAX_IOU_TRACKS; t++) {
            if (!p->iou_tracks[t].active) continue;
            double iou = box_iou(cx, cy, box->w, box->h,
                                 p->iou_tracks[t].cx, p->iou_tracks[t].cy,
                                 p->iou_tracks[t].w, p->iou_tracks[t].h);
            if (iou > best_score) {
                best_score = iou;
                best_idx = t;
            }
        }
        if (best_idx < 0) {
            int oldest_idx = 0;
            uint64_t oldest_fid = UINT64_MAX;
            for (int t = 0; t < MAX_IOU_TRACKS; t++) {
                if (!p->iou_tracks[t].active) { best_idx = t; break; }
                if (p->iou_tracks[t].last_seen_frame < oldest_fid) {
                    oldest_fid = p->iou_tracks[t].last_seen_frame;
                    oldest_idx = t;
                }
            }
            if (best_idx < 0) best_idx = oldest_idx;
            p->iou_tracks[best_idx].active = true;
            p->iou_tracks[best_idx].track_id = p->next_iou_id++;
        }
        if (best_idx >= 0) {
            p->iou_tracks[best_idx].cx = cx;
            p->iou_tracks[best_idx].cy = cy;
            p->iou_tracks[best_idx].w = box->w;
            p->iou_tracks[best_idx].h = box->h;
            p->iou_tracks[best_idx].last_seen_frame = fid;
            box->has_track_id = true;
            snprintf(box->track_id, sizeof(box->track_id), "fb-%d", p->iou_tracks[best_idx].track_id);
        }
    }
}

static void broadcast_camera_8090_frame(cs_ws_hub_t *ws_hub, const cs_parsed_frame_t *frame,
                                        const char *opt_jpeg_b64, cs_coord_format_t coord_fmt) {
    if (!ws_hub || cs_ws_hub_client_count(ws_hub, 1) <= 0) return;
    cJSON *root = cJSON_CreateObject();
    cJSON_AddNumberToObject(root, "type", 1);
    cJSON_AddStringToObject(root, "name", "INVOKE");
    cJSON_AddNumberToObject(root, "code", 0);
    cJSON *data = cJSON_AddObjectToObject(root, "data");
    cJSON_AddNumberToObject(data, "timestamp", (double)cs_now_ms());
    cJSON *res = cJSON_AddArrayToObject(data, "resolution");
    cJSON_AddItemToArray(res, cJSON_CreateNumber(frame->frame_width));
    cJSON_AddItemToArray(res, cJSON_CreateNumber(frame->frame_height));

    cJSON *boxes = cJSON_AddArrayToObject(data, "boxes");
    cJSON *tracks = cJSON_AddArrayToObject(data, "tracks");
    cJSON *labels = cJSON_AddArrayToObject(data, "labels");
    for (int i = 0; i < frame->boxes_count; i++) {
        const cs_detected_box_t *b = &frame->boxes[i];
        cJSON *arr = cJSON_CreateArray();
        double out_x = (coord_fmt == CS_COORD_CENTER) ? (b->x + b->w * 0.5) : b->x;
        double out_y = (coord_fmt == CS_COORD_CENTER) ? (b->y + b->h * 0.5) : b->y;
        cJSON_AddItemToArray(arr, cJSON_CreateNumber(out_x * frame->frame_width));
        cJSON_AddItemToArray(arr, cJSON_CreateNumber(out_y * frame->frame_height));
        cJSON_AddItemToArray(arr, cJSON_CreateNumber(b->w * frame->frame_width));
        cJSON_AddItemToArray(arr, cJSON_CreateNumber(b->h * frame->frame_height));
        cJSON_AddItemToArray(arr, cJSON_CreateNumber((int)llround(b->conf * 100.0)));
        cJSON_AddItemToArray(arr, cJSON_CreateNumber(b->class_id));
        cJSON_AddItemToArray(boxes, arr);
        cJSON_AddItemToArray(tracks, b->has_track_id ? cJSON_CreateString(b->track_id) : cJSON_CreateNull());
        cJSON_AddItemToArray(labels, cJSON_CreateString(b->label));
    }
    cJSON *perf = cJSON_AddArrayToObject(data, "perf");
    cJSON_AddItemToArray(perf, cJSON_CreateNumber(1.0));
    cJSON_AddItemToArray(perf, cJSON_CreateNumber(frame->inference_ms));
    cJSON_AddItemToArray(perf, cJSON_CreateNumber(1.0));
    cJSON_AddNumberToObject(data, "fps", frame->fps);
    cJSON_AddStringToObject(data, "coordFormat", cs_coord_format_wire(coord_fmt));
    if (opt_jpeg_b64 && opt_jpeg_b64[0]) {
        cJSON_AddStringToObject(data, "image", opt_jpeg_b64);
    }
    char *msg = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (msg) {
        cs_ws_hub_broadcast(ws_hub, 1, 0, msg);
        free(msg);
    }
}

/* Thread 1: VPSS Capture Producer Thread (strictly separate from TPU Inference Thread) */
static void *vpss_capture_thread_fn(void *arg) {
    cs_pipeline_t *p = (cs_pipeline_t *)arg;
    pthread_mutex_lock(&p->stats_lock);
    p->stats.vpss_running = true;
    pthread_mutex_unlock(&p->stats_lock);

    uint64_t frame_seq = 0;
#if defined(CHICKSIGHT_SG2002_TDL) && CHICKSIGHT_SG2002_TDL
    bool vpss_ready = false, cvi_ready = false, tdl_ready = false;
    cs_sg2002_get_caps(p->hw_ctx, &vpss_ready, &cvi_ready, &tdl_ready);
    if (!vpss_ready || (!cvi_ready && !tdl_ready)) {
        CS_LOGE("VPSS",
                "SG2002 runtime missing (vpss=%d cviruntime=%d tdl=%d). Verify LD_LIBRARY_PATH=/mnt/system/lib:/mnt/system/usr/lib:/opt/chicksight/lib",
                vpss_ready ? 1 : 0, cvi_ready ? 1 : 0, tdl_ready ? 1 : 0);
        pthread_mutex_lock(&p->stats_lock);
        p->stats.vpss_running = false;
        pthread_mutex_unlock(&p->stats_lock);
        while (__atomic_load_n(&p->running, __ATOMIC_ACQUIRE)) {
            cs_sleep_ms(100);
        }
        return NULL;
    }

    int enc_fail_streak = 0;
    uint64_t vpss_err_count = 0;
    int last_err_rc = 0;
    int cam_init_attempts = 0;
    uint64_t next_cam_try_us = 0;
    while (__atomic_load_n(&p->running, __ATOMIC_ACQUIRE)) {
        cs_sg2002_frame_t hw_frame;
        int err_rc = 0;
        if (!cs_sg2002_grab_frame(p->hw_ctx, p->cfg.vpss_grp, p->cfg.vpss_chn, 1000, &hw_frame, &err_rc)) {
            vpss_err_count++;
            bool vpss_unexist = ((unsigned)err_rc == 0xc0068005U);
            if (vpss_unexist) {
                uint64_t now_us = cs_monotonic_us();
                if (now_us >= next_cam_try_us) {
                    cam_init_attempts++;
                    CS_LOGI("VPSS", "VPSS group not created (rc=0xc0068005); attempting camera self-init #%d",
                            cam_init_attempts);
                    if (cs_sg2002_ensure_camera(p->hw_ctx)) {
                        next_cam_try_us = now_us + 5000000ULL;
                        last_err_rc = 0;
                        cs_sleep_ms(50);
                        continue;
                    } else {
                        uint64_t backoff_s = (cam_init_attempts < 3) ? 5ULL : 30ULL;
                        next_cam_try_us = now_us + backoff_s * 1000000ULL;
                    }
                }
            }
            if (vpss_err_count == 1 || err_rc != last_err_rc || (vpss_err_count % 30) == 0) {
                bool stale_vpss = ((unsigned)err_rc == 0xc006800eU && cam_init_attempts == 0);
                CS_LOGW("VPSS", "Waiting for VPSS frame (grp=%d chn=%d rc=0x%x%s count=%llu)",
                        p->cfg.vpss_grp, p->cfg.vpss_chn, (unsigned)err_rc,
                        vpss_unexist ? " VPSS_UNEXIST" : (stale_vpss ? " STALE_VPSS_REBOOT_HINT" : ""),
                        (unsigned long long)vpss_err_count);
                if (stale_vpss && vpss_err_count == 1) {
                    CS_LOGW("VPSS", "Stale VPSS group detected without self-init; reboot reCamera if no external camera app owns VPSS");
                }
                last_err_rc = err_rc;
            }
            cs_sleep_ms(50);
            continue;
        }
        last_err_rc = 0;
        if (vpss_err_count > 0 || frame_seq == 0) {
            CS_LOGI("VPSS", "Receiving VPSS frames (grp=%d chn=%d %dx%d after_wait=%llu)",
                    p->cfg.vpss_grp, p->cfg.vpss_chn, hw_frame.width, hw_frame.height,
                    (unsigned long long)vpss_err_count);
        }
        vpss_err_count = 0;

        cs_queued_frame_t qf;
        memset(&qf, 0, sizeof(qf));
        qf.valid = true;
        qf.frame_id = ++frame_seq;
        qf.capture_us = cs_monotonic_us();
        qf.width = hw_frame.width;
        qf.height = hw_frame.height;
        qf.hw_frame = hw_frame;

        bool has_preview_client = (cs_ws_hub_client_count(p->ws_hub, 0) > 0) ||
                                  (cs_ws_hub_client_count(p->ws_hub, 1) > 0);
        bool try_enc = p->cfg.enable_jpeg_preview && p->cfg.venc_chn >= 0 &&
                       has_preview_client &&
                       (enc_fail_streak < 5 || (frame_seq % 30) == 0);
        if (try_enc) {
            if (cs_sg2002_encode_jpeg_b64(p->hw_ctx, &qf.hw_frame,
                                           p->cfg.vpss_grp, p->cfg.jpeg_vpss_chn,
                                           p->cfg.vpss_chn, p->cfg.venc_chn, &qf.jpeg_b64)) {
                enc_fail_streak = 0;
            } else {
                enc_fail_streak++;
                if (enc_fail_streak == 5) {
                    CS_LOGW("JPEG", "JPEG preview encoding failed 5x consecutively; throttling attempts");
                }
            }
        }

        queue_push_drop_oldest(p, &qf);
        pthread_mutex_lock(&p->stats_lock);
        p->stats.captured_frames++;
        pthread_mutex_unlock(&p->stats_lock);
    }
#else
    int period_ms = p->cfg.sim_fps > 0 ? (1000 / p->cfg.sim_fps) : 100;
    if (period_ms < 10) period_ms = 10;
    while (__atomic_load_n(&p->running, __ATOMIC_ACQUIRE)) {
        if (p->cfg.sim_chicks > 0 || p->cfg.model_path[0] != '\0') {
            cs_queued_frame_t qf;
            memset(&qf, 0, sizeof(qf));
            qf.valid = true;
            qf.frame_id = ++frame_seq;
            qf.capture_us = cs_monotonic_us();
            qf.width = p->cfg.frame_width > 0 ? p->cfg.frame_width : 640;
            qf.height = p->cfg.frame_height > 0 ? p->cfg.frame_height : 480;
            queue_push_drop_oldest(p, &qf);
            pthread_mutex_lock(&p->stats_lock);
            p->stats.captured_frames++;
            pthread_mutex_unlock(&p->stats_lock);
        }
        cs_sleep_ms(period_ms);
    }
#endif

    pthread_mutex_lock(&p->stats_lock);
    p->stats.vpss_running = false;
    pthread_mutex_unlock(&p->stats_lock);
    return NULL;
}

static void filter_frame_by_conf(const cs_parsed_frame_t *src, double min_conf,
                                 cs_parsed_frame_t *dst) {
    memset(dst, 0, sizeof(*dst));
    dst->frame_width = src->frame_width;
    dst->frame_height = src->frame_height;
    dst->inference_ms = src->inference_ms;
    dst->fps = src->fps;
    cs_strlcpy(dst->timestamp, src->timestamp, sizeof(dst->timestamp));
    for (int i = 0; i < src->boxes_count && dst->boxes_count < CS_MAX_BOXES; i++) {
        if (src->boxes[i].conf >= min_conf) {
            dst->boxes[dst->boxes_count++] = src->boxes[i];
        }
    }
}

/* Thread 2: TPU Inference (libcviruntime.so / optional TDL) + Line-Crossing Tracker Worker Thread */
static void *tpu_inference_thread_fn(void *arg) {
    cs_pipeline_t *p = (cs_pipeline_t *)arg;
    pthread_mutex_lock(&p->stats_lock);
    p->stats.tpu_running = true;
    pthread_mutex_unlock(&p->stats_lock);

#if defined(CHICKSIGHT_SG2002_TDL) && CHICKSIGHT_SG2002_TDL
    bool model_ok = cs_sg2002_open_model(p->hw_ctx);
    pthread_mutex_lock(&p->stats_lock);
    p->stats.sg2002_tdl_compiled = true;
    p->stats.model_loaded = model_ok;
    pthread_mutex_unlock(&p->stats_lock);
#else
    pthread_mutex_lock(&p->stats_lock);
    p->stats.sg2002_tdl_compiled = false;
    p->stats.model_loaded = false;
    pthread_mutex_unlock(&p->stats_lock);
#endif

    uint64_t prev_done_us = cs_monotonic_us();
    uint64_t last_heartbeat_us = prev_done_us;
    cs_queued_frame_t slot;
    while (queue_pop(p, &slot)) {
        cs_tpu_user_target_t targets[16];
        int n_targets = cs_store_get_tpu_targets(p->store, targets, 16);
        double min_conf = p->model_meta.default_tscore > 0.0 ? p->model_meta.default_tscore : 0.45;
        if (n_targets > 0) {
            min_conf = targets[0].confidence_threshold;
            for (int u = 1; u < n_targets; u++) {
                if (targets[u].confidence_threshold < min_conf) {
                    min_conf = targets[u].confidence_threshold;
                }
            }
        }
        uint64_t t0 = cs_monotonic_us();

        cs_parsed_frame_t base_frame;
        memset(&base_frame, 0, sizeof(base_frame));
        base_frame.frame_width = slot.width > 0 ? slot.width : 640;
        base_frame.frame_height = slot.height > 0 ? slot.height : 480;

#if defined(CHICKSIGHT_SG2002_TDL) && CHICKSIGHT_SG2002_TDL
        if (model_ok) {
            (void)cs_sg2002_run_inference(p->hw_ctx, &slot.hw_frame, slot.frame_id,
                                          (float)min_conf, &base_frame);
        }
#else
        if (p->cfg.sim_chicks > 0 && 0.91 >= min_conf) {
            int count = p->cfg.sim_chicks < MAX_SIM_CHICKS ? p->cfg.sim_chicks : MAX_SIM_CHICKS;
            for (int i = 0; i < count; i++) {
                double phase = fmod((double)(slot.frame_id * 4 + (uint64_t)(i * 23)) / 100.0, 1.0);
                double x = 0.15 + ((double)(i % 4) * 0.2);
                double y = 0.08 + phase * 0.84;
                cs_detected_box_t *b = &base_frame.boxes[base_frame.boxes_count++];
                b->x = x;
                b->y = y;
                b->w = 0.07;
                b->h = 0.07;
                b->conf = 0.91;
                b->class_id = 0;
                cs_strlcpy(b->label, p->class_labels_count > 0 ? p->class_labels[0] : "DOC", sizeof(b->label));
                b->has_track_id = true;
                snprintf(b->track_id, sizeof(b->track_id), "sim-%d-%llu",
                         i, (unsigned long long)((slot.frame_id * 4 + (uint64_t)(i * 23)) / 100));
            }
        }
#endif
        assign_fallback_track_ids(p, &base_frame, slot.frame_id);

        uint64_t t1 = cs_monotonic_us();
        double infer_ms = (double)(t1 - t0) / 1000.0;
        double dt_s = (double)(t1 - prev_done_us) / 1000000.0;
        prev_done_us = t1;
        double fps = dt_s > 0.001 ? (1.0 / dt_s) : 0.0;
        base_frame.inference_ms = floor(infer_ms * 10.0 + 0.5) / 10.0;
        base_frame.fps = floor(fps * 10.0 + 0.5) / 10.0;

        char *live_img_uri = NULL;
        if (slot.jpeg_b64 && slot.jpeg_b64[0] && cs_ws_hub_client_count(p->ws_hub, 0) > 0) {
            if (strncmp(slot.jpeg_b64, "data:image/", 11) == 0) {
                live_img_uri = strdup(slot.jpeg_b64);
            } else {
                size_t uri_len = strlen(slot.jpeg_b64) + 32;
                live_img_uri = (char *)malloc(uri_len);
                if (live_img_uri) {
                    snprintf(live_img_uri, uri_len, "data:image/jpeg;base64,%s", slot.jpeg_b64);
                }
            }
        }
        for (int u = 0; u < n_targets; u++) {
            cs_parsed_frame_t per_user;
            filter_frame_by_conf(&base_frame, targets[u].confidence_threshold, &per_user);
            per_user.image_base64 = live_img_uri;
            per_user.missing_image = (live_img_uri == NULL);
            cs_counting_line_t line = cs_config_to_counting_line(
                targets[u].line_position, targets[u].line_direction);
            cs_finalize_native_boxes(&per_user, &line);
            cs_store_publish_tpu_frame(p->store, p->ws_hub, targets[u].user_id,
                                       &per_user, "sg2002_tdl");
        }
        free(live_img_uri);

        cs_parsed_frame_t cam_frame;
        double cam_conf = n_targets > 0 ? targets[0].confidence_threshold : 0.45;
        filter_frame_by_conf(&base_frame, cam_conf, &cam_frame);
        cs_counting_line_t cam_line = (n_targets > 0)
            ? cs_config_to_counting_line(targets[0].line_position, targets[0].line_direction)
            : cs_config_to_counting_line(0.55, CS_DIR_TOP_TO_BOTTOM);
        cs_finalize_native_boxes(&cam_frame, &cam_line);
        cs_coord_format_t cam_coord = n_targets > 0 ? targets[0].coord_format : CS_COORD_CENTER;
        broadcast_camera_8090_frame(p->ws_hub, &cam_frame, slot.jpeg_b64, cam_coord);

        uint64_t cap_n = 0, inf_n = 0, drop_n = 0;
        pthread_mutex_lock(&p->stats_lock);
        p->stats.inferred_frames++;
        p->stats.last_inference_ms = base_frame.inference_ms;
        p->stats.last_fps = base_frame.fps;
        cap_n = p->stats.captured_frames;
        inf_n = p->stats.inferred_frames;
        drop_n = p->stats.dropped_frames;
        pthread_mutex_unlock(&p->stats_lock);

        if (t1 - last_heartbeat_us >= 60000000ULL) {
            last_heartbeat_us = t1;
            CS_LOGI("PIPE", "Heartbeat: captured=%llu inferred=%llu dropped=%llu fps=%.1f inferMs=%.1f boxes=%d liveWs=%d camWs=%d",
                    (unsigned long long)cap_n, (unsigned long long)inf_n, (unsigned long long)drop_n,
                    base_frame.fps, base_frame.inference_ms, base_frame.boxes_count,
                    cs_ws_hub_client_count(p->ws_hub, 0),
                    cs_ws_hub_client_count(p->ws_hub, 1));
        }

        free_queued_frame(p, &slot);
    }

#if defined(CHICKSIGHT_SG2002_TDL) && CHICKSIGHT_SG2002_TDL
    cs_sg2002_close_model(p->hw_ctx);
#endif
    pthread_mutex_lock(&p->stats_lock);
    p->stats.tpu_running = false;
    pthread_mutex_unlock(&p->stats_lock);
    return NULL;
}

cs_pipeline_t *cs_pipeline_start(const cs_config_t *cfg, cs_store_t *store, cs_ws_hub_t *ws_hub) {
    if (!cfg || !store) return NULL;
    cs_pipeline_t *p = (cs_pipeline_t *)calloc(1, sizeof(cs_pipeline_t));
    if (!p) return NULL;
    p->cfg = *cfg;
    p->store = store;
    p->ws_hub = ws_hub;
    p->running = true;
    double unused_ts = 0.0;
    p->class_labels_count = cs_pipeline_load_class_labels(
        &p->cfg, p->class_labels, CS_MAX_CLASS_LABELS, &unused_ts);
    cs_yolo_parse_model_meta(&p->cfg, &p->model_meta);
    CS_LOGI("PIPE", "Model config meta: labels=%d net=%dx%d tiou=%.2f tscore=%.2f",
            p->class_labels_count, p->model_meta.input_w, p->model_meta.input_h,
            p->model_meta.default_tiou, p->model_meta.default_tscore);
#if defined(CHICKSIGHT_SG2002_TDL) && CHICKSIGHT_SG2002_TDL
    p->hw_ctx = cs_sg2002_init(&p->cfg, p->class_labels, p->class_labels_count, &p->model_meta);
#endif
    pthread_mutex_init(&p->stats_lock, NULL);
    pthread_mutex_init(&p->q_lock, NULL);
    pthread_cond_init(&p->q_not_empty, NULL);

    if (pthread_create(&p->vpss_thread, NULL, vpss_capture_thread_fn, p) == 0) {
        p->vpss_started = true;
    } else {
        CS_LOGE("PIPE", "Failed creating VPSS capture thread");
        cs_pipeline_stop(p);
        return NULL;
    }
    if (pthread_create(&p->tpu_thread, NULL, tpu_inference_thread_fn, p) == 0) {
        p->tpu_started = true;
    } else {
        CS_LOGE("PIPE", "Failed creating TPU inference thread");
        cs_pipeline_stop(p);
        return NULL;
    }
    return p;
}

void cs_pipeline_stop(cs_pipeline_t *p) {
    if (!p) return;
    pthread_mutex_lock(&p->q_lock);
    __atomic_store_n(&p->running, false, __ATOMIC_RELEASE);
    pthread_cond_broadcast(&p->q_not_empty);
    pthread_mutex_unlock(&p->q_lock);

    if (p->vpss_started) pthread_join(p->vpss_thread, NULL);
    if (p->tpu_started) pthread_join(p->tpu_thread, NULL);

    pthread_mutex_lock(&p->q_lock);
    while (p->q_count > 0) {
        free_queued_frame(p, &p->queue[p->q_head]);
        p->q_head = (p->q_head + 1) % FRAME_QUEUE_CAP;
        p->q_count--;
    }
    pthread_mutex_unlock(&p->q_lock);

#if defined(CHICKSIGHT_SG2002_TDL) && CHICKSIGHT_SG2002_TDL
    cs_sg2002_destroy(p->hw_ctx);
    p->hw_ctx = NULL;
#endif
    pthread_cond_destroy(&p->q_not_empty);
    pthread_mutex_destroy(&p->q_lock);
    pthread_mutex_destroy(&p->stats_lock);
    free(p);
}

void cs_pipeline_get_stats(cs_pipeline_t *p, cs_pipeline_stats_t *out_stats) {
    if (!out_stats) return;
    memset(out_stats, 0, sizeof(*out_stats));
    if (!p) return;
    pthread_mutex_lock(&p->stats_lock);
    *out_stats = p->stats;
    pthread_mutex_unlock(&p->stats_lock);
}
