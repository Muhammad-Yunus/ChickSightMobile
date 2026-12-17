#include "cs_pipeline.h"
#include "cs_crypto.h"
#include "cs_tracker.h"
#include "cJSON.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if defined(CHICKSIGHT_SG2002_TDL) && CHICKSIGHT_SG2002_TDL
#include "cvi_comm_video.h"
#include "cvi_sys.h"
#include "cvi_vb.h"
#include "cvi_vpss.h"
#include "tdl_sdk.h"
#include "tdl_utils.h"
#if defined(CHICKSIGHT_TDL_DLOPEN) && CHICKSIGHT_TDL_DLOPEN
#include <dlfcn.h>
#endif
#endif

#define FRAME_QUEUE_CAP 4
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
    VIDEO_FRAME_INFO_S vframe;
    TDLImage tdl_image;
    bool has_vframe;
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

    /* Fallback lightweight C IoU tracker when .cvimodel detection has track_id == 0 */
    cs_iou_track_t iou_tracks[MAX_IOU_TRACKS];
    int next_iou_id;

    /* Class labels resolved from --labels CSV or companion <model>.json */
    char class_labels[CS_MAX_CLASS_LABELS][33];
    int class_labels_count;
    double model_default_tscore;

#if defined(CHICKSIGHT_SG2002_TDL) && CHICKSIGHT_SG2002_TDL && defined(CHICKSIGHT_TDL_DLOPEN) && CHICKSIGHT_TDL_DLOPEN
    struct {
        void *vpss_so;
        void *tdl_so;
        bool vpss_ready;
        bool tdl_ready;
        CVI_S32 (*vpss_get_chn_frame)(VPSS_GRP, VPSS_CHN, VIDEO_FRAME_INFO_S *, CVI_S32);
        CVI_S32 (*vpss_release_chn_frame)(VPSS_GRP, VPSS_CHN, const VIDEO_FRAME_INFO_S *);
        TDLHandle (*tdl_create_handle)(int32_t);
        int32_t (*tdl_destroy_handle)(TDLHandle);
        TDLImage (*tdl_wrap_frame)(void *, bool, bool);
        int32_t (*tdl_destroy_image)(TDLImage);
        int32_t (*tdl_open_model)(TDLHandle, TDLModel, const char *, const char *, int);
        int32_t (*tdl_close_model)(TDLHandle, TDLModel);
        int32_t (*tdl_set_threshold)(TDLHandle, TDLModel, float);
        int32_t (*tdl_detection)(TDLHandle, TDLModel, TDLImage, TDLObject *);
        int32_t (*tdl_tracking)(TDLHandle, uint64_t, TDLObject *, TDLTracker *);
        int32_t (*tdl_release_obj_meta)(TDLObject *);
        int32_t (*tdl_release_track_meta)(TDLTracker *);
        int32_t (*tdl_encode_frame_raw)(TDLHandle, TDLImage, int, uint8_t **, uint32_t *);
    } dyn;
#endif
};

#if defined(CHICKSIGHT_SG2002_TDL) && CHICKSIGHT_SG2002_TDL
#if defined(CHICKSIGHT_TDL_DLOPEN) && CHICKSIGHT_TDL_DLOPEN
static void *dlopen_probe_paths(const char *env_var, const char *const *candidates, int count) {
    const char *override = env_var ? getenv(env_var) : NULL;
    if (override && override[0]) {
        void *h = dlopen(override, RTLD_NOW | RTLD_LOCAL);
        if (h) return h;
    }
    for (int i = 0; i < count; i++) {
        void *h = dlopen(candidates[i], RTLD_NOW | RTLD_LOCAL);
        if (h) return h;
    }
    return NULL;
}

static void tdl_dyn_init(cs_pipeline_t *p) {
    static const char *const vpss_paths[] = {
        "/opt/chicksight/lib/libvpss.so",
        "/mnt/data/chicksight/lib/libvpss.so",
        "/mnt/system/lib/libvpss.so",
        "/mnt/system/usr/lib/libvpss.so",
        "/usr/lib/libvpss.so",
        "/usr/local/lib/libvpss.so",
        "libvpss.so"
    };
    static const char *const tdl_paths[] = {
        "/opt/chicksight/lib/libtdl_core.so",
        "/mnt/data/chicksight/lib/libtdl_core.so",
        "/mnt/system/lib/libtdl_core.so",
        "/mnt/system/usr/lib/libtdl_core.so",
        "/usr/lib/libtdl_core.so",
        "/usr/local/lib/libtdl_core.so",
        "libtdl_core.so"
    };

    p->dyn.vpss_so = dlopen_probe_paths("CHICKSIGHT_VPSS_LIB", vpss_paths, (int)(sizeof(vpss_paths) / sizeof(vpss_paths[0])));
    if (p->dyn.vpss_so) {
        p->dyn.vpss_get_chn_frame = (CVI_S32 (*)(VPSS_GRP, VPSS_CHN, VIDEO_FRAME_INFO_S *, CVI_S32))dlsym(p->dyn.vpss_so, "CVI_VPSS_GetChnFrame");
        p->dyn.vpss_release_chn_frame = (CVI_S32 (*)(VPSS_GRP, VPSS_CHN, const VIDEO_FRAME_INFO_S *))dlsym(p->dyn.vpss_so, "CVI_VPSS_ReleaseChnFrame");
        p->dyn.vpss_ready = (p->dyn.vpss_get_chn_frame != NULL && p->dyn.vpss_release_chn_frame != NULL);
    }

    p->dyn.tdl_so = dlopen_probe_paths("CHICKSIGHT_TDL_LIB", tdl_paths, (int)(sizeof(tdl_paths) / sizeof(tdl_paths[0])));
    if (p->dyn.tdl_so) {
        p->dyn.tdl_create_handle = (TDLHandle (*)(int32_t))dlsym(p->dyn.tdl_so, "TDL_CreateHandle");
        p->dyn.tdl_destroy_handle = (int32_t (*)(TDLHandle))dlsym(p->dyn.tdl_so, "TDL_DestroyHandle");
        p->dyn.tdl_wrap_frame = (TDLImage (*)(void *, bool, bool))dlsym(p->dyn.tdl_so, "TDL_WrapFrame");
        p->dyn.tdl_destroy_image = (int32_t (*)(TDLImage))dlsym(p->dyn.tdl_so, "TDL_DestroyImage");
        p->dyn.tdl_open_model = (int32_t (*)(TDLHandle, TDLModel, const char *, const char *, int))dlsym(p->dyn.tdl_so, "TDL_OpenModel");
        p->dyn.tdl_close_model = (int32_t (*)(TDLHandle, TDLModel))dlsym(p->dyn.tdl_so, "TDL_CloseModel");
        p->dyn.tdl_set_threshold = (int32_t (*)(TDLHandle, TDLModel, float))dlsym(p->dyn.tdl_so, "TDL_SetModelThreshold");
        p->dyn.tdl_detection = (int32_t (*)(TDLHandle, TDLModel, TDLImage, TDLObject *))dlsym(p->dyn.tdl_so, "TDL_Detection");
        p->dyn.tdl_tracking = (int32_t (*)(TDLHandle, uint64_t, TDLObject *, TDLTracker *))dlsym(p->dyn.tdl_so, "TDL_Tracking");
        p->dyn.tdl_release_obj_meta = (int32_t (*)(TDLObject *))dlsym(p->dyn.tdl_so, "TDL_ReleaseObjectMeta");
        p->dyn.tdl_release_track_meta = (int32_t (*)(TDLTracker *))dlsym(p->dyn.tdl_so, "TDL_ReleaseTrackMeta");
        p->dyn.tdl_encode_frame_raw = (int32_t (*)(TDLHandle, TDLImage, int, uint8_t **, uint32_t *))dlsym(p->dyn.tdl_so, "TDL_EncodeFrameRaw");
        p->dyn.tdl_ready = (p->dyn.tdl_create_handle && p->dyn.tdl_destroy_handle &&
                            p->dyn.tdl_wrap_frame && p->dyn.tdl_destroy_image &&
                            p->dyn.tdl_open_model && p->dyn.tdl_close_model &&
                            p->dyn.tdl_detection && p->dyn.tdl_release_obj_meta);
    }
}

static void tdl_dyn_shutdown(cs_pipeline_t *p) {
    if (p->dyn.tdl_so) { dlclose(p->dyn.tdl_so); p->dyn.tdl_so = NULL; }
    if (p->dyn.vpss_so) { dlclose(p->dyn.vpss_so); p->dyn.vpss_so = NULL; }
    p->dyn.tdl_ready = false;
    p->dyn.vpss_ready = false;
}

#define CS_VPSS_GetChnFrame(p, g, c, vf, ms)     ((p)->dyn.vpss_get_chn_frame ? (p)->dyn.vpss_get_chn_frame((g), (c), (vf), (ms)) : -1)
#define CS_VPSS_ReleaseChnFrame(p, g, c, vf)     ((p)->dyn.vpss_release_chn_frame ? (p)->dyn.vpss_release_chn_frame((g), (c), (vf)) : -1)
#define CS_TDL_CreateHandle(p, dev)              ((p)->dyn.tdl_create_handle ? (p)->dyn.tdl_create_handle((dev)) : NULL)
#define CS_TDL_DestroyHandle(p, h)               ((p)->dyn.tdl_destroy_handle ? (p)->dyn.tdl_destroy_handle((h)) : -1)
#define CS_TDL_WrapFrame(p, f, own, pre)         ((p)->dyn.tdl_wrap_frame ? (p)->dyn.tdl_wrap_frame((f), (own), (pre)) : NULL)
#define CS_TDL_DestroyImage(p, img)              ((p)->dyn.tdl_destroy_image ? (p)->dyn.tdl_destroy_image((img)) : -1)
#define CS_TDL_OpenModel(p, h, m, mp, cfg, dev)  ((p)->dyn.tdl_open_model ? (p)->dyn.tdl_open_model((h), (m), (mp), (cfg), (dev)) : -1)
#define CS_TDL_CloseModel(p, h, m)               ((p)->dyn.tdl_close_model ? (p)->dyn.tdl_close_model((h), (m)) : -1)
#define CS_TDL_SetModelThreshold(p, h, m, th)    ((p)->dyn.tdl_set_threshold ? (p)->dyn.tdl_set_threshold((h), (m), (th)) : 0)
#define CS_TDL_Detection(p, h, m, img, meta)     ((p)->dyn.tdl_detection ? (p)->dyn.tdl_detection((h), (m), (img), (meta)) : -1)
#define CS_TDL_Tracking(p, h, fid, om, tm)       ((p)->dyn.tdl_tracking ? (p)->dyn.tdl_tracking((h), (fid), (om), (tm)) : -1)
#define CS_TDL_ReleaseObjectMeta(p, om)          ((p)->dyn.tdl_release_obj_meta ? (p)->dyn.tdl_release_obj_meta((om)) : -1)
#define CS_TDL_ReleaseTrackMeta(p, tm)           ((p)->dyn.tdl_release_track_meta ? (p)->dyn.tdl_release_track_meta((tm)) : -1)
#define CS_TDL_EncodeFrameRaw(p, h, img, c, b, s) ((p)->dyn.tdl_encode_frame_raw ? (p)->dyn.tdl_encode_frame_raw((h), (img), (c), (b), (s)) : -1)
#else
#define CS_VPSS_GetChnFrame(p, g, c, vf, ms)     CVI_VPSS_GetChnFrame((g), (c), (vf), (ms))
#define CS_VPSS_ReleaseChnFrame(p, g, c, vf)     CVI_VPSS_ReleaseChnFrame((g), (c), (vf))
#define CS_TDL_CreateHandle(p, dev)              TDL_CreateHandle((dev))
#define CS_TDL_DestroyHandle(p, h)               TDL_DestroyHandle((h))
#define CS_TDL_WrapFrame(p, f, own, pre)         TDL_WrapFrame((f), (own), (pre))
#define CS_TDL_DestroyImage(p, img)              TDL_DestroyImage((img))
#define CS_TDL_OpenModel(p, h, m, mp, cfg, dev)  TDL_OpenModel((h), (m), (mp), (cfg), (dev))
#define CS_TDL_CloseModel(p, h, m)               TDL_CloseModel((h), (m))
#define CS_TDL_SetModelThreshold(p, h, m, th)    TDL_SetModelThreshold((h), (m), (th))
#define CS_TDL_Detection(p, h, m, img, meta)     TDL_Detection((h), (m), (img), (meta))
#define CS_TDL_Tracking(p, h, fid, om, tm)       TDL_Tracking((h), (fid), (om), (tm))
#define CS_TDL_ReleaseObjectMeta(p, om)          TDL_ReleaseObjectMeta((om))
#define CS_TDL_ReleaseTrackMeta(p, tm)           TDL_ReleaseTrackMeta((tm))
#define CS_TDL_EncodeFrameRaw(p, h, img, c, b, s) TDL_EncodeFrameRaw((h), (img), (c), (b), (s))
#endif
#endif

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
    if (qf->tdl_image) {
        CS_TDL_DestroyImage(p, qf->tdl_image);
        qf->tdl_image = NULL;
    }
    if (qf->has_vframe) {
        CS_VPSS_ReleaseChnFrame(p, p->cfg.vpss_grp, p->cfg.vpss_chn, &qf->vframe);
        qf->has_vframe = false;
    }
#else
    (void)p;
#endif
    qf->valid = false;
}

static void queue_push_drop_oldest(cs_pipeline_t *p, const cs_queued_frame_t *frame) {
    pthread_mutex_lock(&p->q_lock);
    if (p->q_count == FRAME_QUEUE_CAP) {
        /* Drop oldest frame so VPSS pipeline never stalls waiting on TPU */
        free_queued_frame(p, &p->queue[p->q_head]);
        p->q_head = (p->q_head + 1) % FRAME_QUEUE_CAP;
        p->q_count--;
        pthread_mutex_lock(&p->stats_lock);
        p->stats.dropped_frames++;
        pthread_mutex_unlock(&p->stats_lock);
    }
    p->queue[p->q_tail] = *frame;
    p->queue[p->q_tail].valid = true;
    p->q_tail = (p->q_tail + 1) % FRAME_QUEUE_CAP;
    p->q_count++;
    pthread_cond_signal(&p->q_not_empty);
    pthread_mutex_unlock(&p->q_lock);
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
    if (p->next_iou_id <= 0) p->next_iou_id = 1;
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
            for (int t = 0; t < MAX_IOU_TRACKS; t++) {
                if (!p->iou_tracks[t].active) { best_idx = t; break; }
            }
            if (best_idx >= 0) {
                p->iou_tracks[best_idx].active = true;
                p->iou_tracks[best_idx].track_id = p->next_iou_id++;
            }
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

#if defined(CHICKSIGHT_SG2002_TDL) && CHICKSIGHT_SG2002_TDL
static TDLModel resolve_tdl_model(const char *model_type, const char *model_path) {
    if (model_type && model_type[0]) {
        if (strcmp(model_type, "yolov8") == 0) return TDL_MODEL_YOLOV8;
        if (strcmp(model_type, "yolov8_coco80") == 0) return TDL_MODEL_YOLOV8_DET_COCO80;
        if (strcmp(model_type, "yolov5") == 0) return TDL_MODEL_YOLOV5;
        if (strcmp(model_type, "yolov5_coco80") == 0) return TDL_MODEL_YOLOV5_DET_COCO80;
        if (strcmp(model_type, "yolov6") == 0) return TDL_MODEL_YOLOV6;
        if (strcmp(model_type, "yolov7") == 0) return TDL_MODEL_YOLOV7;
        if (strcmp(model_type, "yolov10") == 0) return TDL_MODEL_YOLOV10;
        if (strcmp(model_type, "yolox") == 0) return TDL_MODEL_YOLOX;
        if (strcmp(model_type, "ppyoloe") == 0) return TDL_MODEL_PPYOLOE;
    }
    if (model_path) {
        if (strstr(model_path, "coco80") && strstr(model_path, "yolov8")) return TDL_MODEL_YOLOV8_DET_COCO80;
        if (strstr(model_path, "coco80") && strstr(model_path, "yolov5")) return TDL_MODEL_YOLOV5_DET_COCO80;
        if (strstr(model_path, "yolov5")) return TDL_MODEL_YOLOV5;
        if (strstr(model_path, "yolov10")) return TDL_MODEL_YOLOV10;
        if (strstr(model_path, "yolox")) return TDL_MODEL_YOLOX;
    }
    return TDL_MODEL_YOLOV8;
}
#endif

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
#if defined(CHICKSIGHT_TDL_DLOPEN) && CHICKSIGHT_TDL_DLOPEN
    if (!p->dyn.vpss_ready || !p->dyn.tdl_ready) {
        fprintf(stderr,
                "[ChickSight] SG2002 runtime missing (vpss_ready=%d, tdl_ready=%d). "
                "Place libvpss.so/libtdl_core.so in /opt/chicksight/lib or /usr/lib for hardware capture; "
                "HTTP/WS API remains active.\n",
                p->dyn.vpss_ready ? 1 : 0, p->dyn.tdl_ready ? 1 : 0);
        pthread_mutex_lock(&p->stats_lock);
        p->stats.vpss_running = false;
        pthread_mutex_unlock(&p->stats_lock);
        while (__atomic_load_n(&p->running, __ATOMIC_ACQUIRE)) {
            cs_sleep_ms(100);
        }
        return NULL;
    }
#endif
    TDLHandle vpss_enc_handle = NULL;
    if (p->cfg.enable_jpeg_preview) {
        vpss_enc_handle = CS_TDL_CreateHandle(p, 0);
    }
    int enc_fail_streak = 0;
    while (__atomic_load_n(&p->running, __ATOMIC_ACQUIRE)) {
        VIDEO_FRAME_INFO_S vframe;
        memset(&vframe, 0, sizeof(vframe));
        CVI_S32 ret = CS_VPSS_GetChnFrame(p, p->cfg.vpss_grp, p->cfg.vpss_chn, &vframe, 1000);
        if (ret != 0 || vframe.stVFrame.u32Width == 0 || vframe.stVFrame.u32Height == 0) {
            if (ret == 0) {
                CS_VPSS_ReleaseChnFrame(p, p->cfg.vpss_grp, p->cfg.vpss_chn, &vframe);
            }
            cs_sleep_ms(10);
            continue;
        }
        TDLImage wrapped = CS_TDL_WrapFrame(p, &vframe, false, false);
        if (!wrapped) {
            CS_VPSS_ReleaseChnFrame(p, p->cfg.vpss_grp, p->cfg.vpss_chn, &vframe);
            cs_sleep_ms(5);
            continue;
        }
        cs_queued_frame_t qf;
        memset(&qf, 0, sizeof(qf));
        qf.valid = true;
        qf.frame_id = ++frame_seq;
        qf.capture_us = cs_monotonic_us();
        qf.width = (int)vframe.stVFrame.u32Width;
        qf.height = (int)vframe.stVFrame.u32Height;
        qf.vframe = vframe;
        qf.tdl_image = wrapped;
        qf.has_vframe = true;

        bool try_enc = vpss_enc_handle && p->cfg.enable_jpeg_preview && p->cfg.venc_chn >= 0 &&
                       cs_ws_hub_client_count(p->ws_hub, 1) > 0 &&
                       (enc_fail_streak < 5 || (frame_seq % 30) == 0);
        if (try_enc) {
            uint8_t *enc_buf = NULL;
            uint32_t enc_sz = 0;
            int enc_rc = -1;
            if (p->cfg.jpeg_vpss_chn >= 0 && p->cfg.jpeg_vpss_chn != p->cfg.vpss_chn) {
                VIDEO_FRAME_INFO_S jframe;
                memset(&jframe, 0, sizeof(jframe));
                if (CS_VPSS_GetChnFrame(p, p->cfg.vpss_grp, p->cfg.jpeg_vpss_chn, &jframe, 200) == 0) {
                    TDLImage jwrapped = CS_TDL_WrapFrame(p, &jframe, false, false);
                    if (jwrapped) {
                        enc_rc = CS_TDL_EncodeFrameRaw(p, vpss_enc_handle, jwrapped, p->cfg.venc_chn,
                                                       &enc_buf, &enc_sz);
                        CS_TDL_DestroyImage(p, jwrapped);
                    }
                    CS_VPSS_ReleaseChnFrame(p, p->cfg.vpss_grp, p->cfg.jpeg_vpss_chn, &jframe);
                }
            } else {
                enc_rc = CS_TDL_EncodeFrameRaw(p, vpss_enc_handle, wrapped, p->cfg.venc_chn,
                                               &enc_buf, &enc_sz);
            }
            if (enc_rc == 0 && enc_buf && enc_sz > 0) {
                enc_fail_streak = 0;
                size_t b64_cap = ((enc_sz + 2) / 3) * 4 + 32;
                qf.jpeg_b64 = (char *)malloc(b64_cap);
                if (qf.jpeg_b64) {
                    cs_base64_encode(enc_buf, enc_sz, qf.jpeg_b64, b64_cap);
                }
                free(enc_buf);
            } else {
                free(enc_buf);
                enc_fail_streak++;
            }
        }

        queue_push_drop_oldest(p, &qf);
        pthread_mutex_lock(&p->stats_lock);
        p->stats.captured_frames++;
        pthread_mutex_unlock(&p->stats_lock);
    }
    if (vpss_enc_handle) CS_TDL_DestroyHandle(p, vpss_enc_handle);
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

/* Thread 2: TPU TDL Inference + Line-Crossing Tracker Worker Thread */
static void *tpu_inference_thread_fn(void *arg) {
    cs_pipeline_t *p = (cs_pipeline_t *)arg;
    pthread_mutex_lock(&p->stats_lock);
    p->stats.tpu_running = true;
    pthread_mutex_unlock(&p->stats_lock);

#if defined(CHICKSIGHT_SG2002_TDL) && CHICKSIGHT_SG2002_TDL
    TDLHandle tdl_handle = CS_TDL_CreateHandle(p, 0);
    TDLModel model_id = resolve_tdl_model(p->cfg.model_type, p->cfg.model_path);
    bool model_ok = false;
    if (tdl_handle && p->cfg.model_path[0]) {
        const char *mcfg = p->cfg.model_config_json[0] ? p->cfg.model_config_json : NULL;
        if (CS_TDL_OpenModel(p, tdl_handle, model_id, p->cfg.model_path, mcfg, p->cfg.vpss_dev) == 0) {
            model_ok = true;
        }
    }
    pthread_mutex_lock(&p->stats_lock);
    p->stats.sg2002_tdl_compiled = true;
    p->stats.model_loaded = model_ok;
    pthread_mutex_unlock(&p->stats_lock);
    double last_set_thresh = -1.0;
#else
    pthread_mutex_lock(&p->stats_lock);
    p->stats.sg2002_tdl_compiled = false;
    p->stats.model_loaded = false;
    pthread_mutex_unlock(&p->stats_lock);
#endif

    uint64_t prev_done_us = cs_monotonic_us();
    cs_queued_frame_t slot;
    while (queue_pop(p, &slot)) {
        cs_tpu_user_target_t targets[16];
        int n_targets = cs_store_get_tpu_targets(p->store, targets, 16);
        double min_conf = p->model_default_tscore > 0.0 ? p->model_default_tscore : 0.45;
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
        if (model_ok && slot.tdl_image) {
            /* Sophgo yolov8.cpp computes log(th / (1 - th)); clamp strictly inside (0, 1) */
            double tdl_thresh = min_conf;
            if (tdl_thresh < 0.05) tdl_thresh = 0.05;
            if (tdl_thresh > 0.95) tdl_thresh = 0.95;
            if (fabs(tdl_thresh - last_set_thresh) > 0.01) {
                CS_TDL_SetModelThreshold(p, tdl_handle, model_id, (float)tdl_thresh);
                last_set_thresh = tdl_thresh;
            }
            TDLObject obj_meta;
            memset(&obj_meta, 0, sizeof(obj_meta));
            if (CS_TDL_Detection(p, tdl_handle, model_id, slot.tdl_image, &obj_meta) == 0) {
                TDLTracker track_meta;
                memset(&track_meta, 0, sizeof(track_meta));
                (void)CS_TDL_Tracking(p, tdl_handle, slot.frame_id, &obj_meta, &track_meta);
                double fw = (double)(base_frame.frame_width > 0 ? base_frame.frame_width : 1);
                double fh = (double)(base_frame.frame_height > 0 ? base_frame.frame_height : 1);
                bool track_claimed[CS_MAX_BOXES];
                memset(track_claimed, 0, sizeof(track_claimed));
                int n_tracks = (track_meta.info && track_meta.out_num > 0) ? track_meta.out_num : 0;
                if (n_tracks > CS_MAX_BOXES) n_tracks = CS_MAX_BOXES;

                bool frame_is_norm = true;
                for (uint32_t i = 0; i < obj_meta.size; i++) {
                    const TDLBox *ob = &obj_meta.info[i].box;
                    if (ob->x1 > 1.5f || ob->y1 > 1.5f || ob->x2 > 1.5f || ob->y2 > 1.5f) {
                        frame_is_norm = false;
                        break;
                    }
                }
                bool tracks_is_norm = frame_is_norm;
                for (int ti = 0; ti < n_tracks; ti++) {
                    const TDLBox *tb = &track_meta.info[ti].bbox;
                    if (tb->x1 > 1.5f || tb->y1 > 1.5f || tb->x2 > 1.5f || tb->y2 > 1.5f) {
                        tracks_is_norm = false;
                        break;
                    }
                }

                for (uint32_t i = 0; i < obj_meta.size && base_frame.boxes_count < CS_MAX_BOXES; i++) {
                    const TDLObjectInfo *oi = &obj_meta.info[i];
                    if (!isfinite(oi->score) || (double)oi->score < min_conf) continue;
                    if (!isfinite(oi->box.x1) || !isfinite(oi->box.y1) ||
                        !isfinite(oi->box.x2) || !isfinite(oi->box.y2)) continue;
                    double x1 = frame_is_norm ? oi->box.x1 : (oi->box.x1 / fw);
                    double y1 = frame_is_norm ? oi->box.y1 : (oi->box.y1 / fh);
                    double x2 = frame_is_norm ? oi->box.x2 : (oi->box.x2 / fw);
                    double y2 = frame_is_norm ? oi->box.y2 : (oi->box.y2 / fh);
                    cs_detected_box_t *b = &base_frame.boxes[base_frame.boxes_count++];
                    b->x = x1;
                    b->y = y1;
                    b->w = x2 > x1 ? (x2 - x1) : 0.0;
                    b->h = y2 > y1 ? (y2 - y1) : 0.0;
                    b->conf = oi->score;
                    b->class_id = oi->class_id;
                    if (oi->name[0]) {
                        cs_strlcpy(b->label, oi->name, sizeof(b->label));
                    } else if (oi->class_id >= 0 && oi->class_id < p->class_labels_count) {
                        cs_strlcpy(b->label, p->class_labels[oi->class_id], sizeof(b->label));
                    } else if (oi->class_id > 0) {
                        snprintf(b->label, sizeof(b->label), "class_%d", oi->class_id);
                    } else {
                        cs_strlcpy(b->label, "DOC", sizeof(b->label));
                    }

                    /* Sophgo TDL_Tracking() populates track_meta.info[ti].id (not obj_meta.info[i].track_id).
                     * Match the SORT tracker result back to each detected box by highest IoU. */
                    int best_ti = -1;
                    double best_iou = 0.30;
                    double bcx = b->x + b->w * 0.5;
                    double bcy = b->y + b->h * 0.5;
                    for (int ti = 0; ti < n_tracks; ti++) {
                        if (track_claimed[ti] || track_meta.info[ti].id == 0) continue;
                        const TDLBox *tb = &track_meta.info[ti].bbox;
                        double tx1 = tracks_is_norm ? tb->x1 : (tb->x1 / fw);
                        double ty1 = tracks_is_norm ? tb->y1 : (tb->y1 / fh);
                        double tx2 = tracks_is_norm ? tb->x2 : (tb->x2 / fw);
                        double ty2 = tracks_is_norm ? tb->y2 : (tb->y2 / fh);
                        double tw = tx2 > tx1 ? (tx2 - tx1) : 0.0;
                        double th = ty2 > ty1 ? (ty2 - ty1) : 0.0;
                        double iou = box_iou(bcx, bcy, b->w, b->h,
                                             tx1 + tw * 0.5, ty1 + th * 0.5, tw, th);
                        if (iou > best_iou) {
                            best_iou = iou;
                            best_ti = ti;
                        }
                    }
                    if (best_ti >= 0) {
                        track_claimed[best_ti] = true;
                        b->has_track_id = true;
                        snprintf(b->track_id, sizeof(b->track_id), "%llu",
                                 (unsigned long long)track_meta.info[best_ti].id);
                    } else if (oi->track_id > 0) {
                        b->has_track_id = true;
                        snprintf(b->track_id, sizeof(b->track_id), "%llu",
                                 (unsigned long long)oi->track_id);
                    }
                }
                CS_TDL_ReleaseTrackMeta(p, &track_meta);
                CS_TDL_ReleaseObjectMeta(p, &obj_meta);
            }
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

        for (int u = 0; u < n_targets; u++) {
            cs_parsed_frame_t per_user;
            filter_frame_by_conf(&base_frame, targets[u].confidence_threshold, &per_user);
            cs_counting_line_t line = cs_config_to_counting_line(
                targets[u].line_position, targets[u].line_direction);
            cs_finalize_native_boxes(&per_user, &line);
            cs_store_publish_tpu_frame(p->store, p->ws_hub, targets[u].user_id,
                                       &per_user, "sg2002_tdl");
        }

        cs_parsed_frame_t cam_frame;
        double cam_conf = n_targets > 0 ? targets[0].confidence_threshold : 0.45;
        filter_frame_by_conf(&base_frame, cam_conf, &cam_frame);
        cs_counting_line_t cam_line = (n_targets > 0)
            ? cs_config_to_counting_line(targets[0].line_position, targets[0].line_direction)
            : cs_config_to_counting_line(0.55, CS_DIR_TOP_TO_BOTTOM);
        cs_finalize_native_boxes(&cam_frame, &cam_line);
        cs_coord_format_t cam_coord = n_targets > 0 ? targets[0].coord_format : CS_COORD_CENTER;
        broadcast_camera_8090_frame(p->ws_hub, &cam_frame, slot.jpeg_b64, cam_coord);

        pthread_mutex_lock(&p->stats_lock);
        p->stats.inferred_frames++;
        p->stats.last_inference_ms = base_frame.inference_ms;
        p->stats.last_fps = base_frame.fps;
        pthread_mutex_unlock(&p->stats_lock);

        free_queued_frame(p, &slot);
    }

#if defined(CHICKSIGHT_SG2002_TDL) && CHICKSIGHT_SG2002_TDL
    if (tdl_handle) {
        if (model_ok) CS_TDL_CloseModel(p, tdl_handle, model_id);
        CS_TDL_DestroyHandle(p, tdl_handle);
    }
#endif
    pthread_mutex_lock(&p->stats_lock);
    p->stats.tpu_running = false;
    pthread_mutex_unlock(&p->stats_lock);
    return NULL;
}

cs_pipeline_t *cs_pipeline_start(const cs_config_t *cfg, cs_store_t *store, cs_ws_hub_t *ws_hub) {
    cs_pipeline_t *p = (cs_pipeline_t *)calloc(1, sizeof(cs_pipeline_t));
    if (!p) return NULL;
    p->cfg = *cfg;
    p->store = store;
    p->ws_hub = ws_hub;
    p->running = true;
    p->class_labels_count = cs_pipeline_load_class_labels(
        &p->cfg, p->class_labels, CS_MAX_CLASS_LABELS, &p->model_default_tscore);
#if defined(CHICKSIGHT_SG2002_TDL) && CHICKSIGHT_SG2002_TDL && defined(CHICKSIGHT_TDL_DLOPEN) && CHICKSIGHT_TDL_DLOPEN
    tdl_dyn_init(p);
#endif
    pthread_mutex_init(&p->stats_lock, NULL);
    pthread_mutex_init(&p->q_lock, NULL);
    pthread_cond_init(&p->q_not_empty, NULL);

    if (pthread_create(&p->vpss_thread, NULL, vpss_capture_thread_fn, p) == 0) {
        p->vpss_started = true;
    }
    if (pthread_create(&p->tpu_thread, NULL, tpu_inference_thread_fn, p) == 0) {
        p->tpu_started = true;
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

#if defined(CHICKSIGHT_SG2002_TDL) && CHICKSIGHT_SG2002_TDL && defined(CHICKSIGHT_TDL_DLOPEN) && CHICKSIGHT_TDL_DLOPEN
    tdl_dyn_shutdown(p);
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
