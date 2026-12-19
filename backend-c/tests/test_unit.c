#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "cs_common.h"
#include "cs_crypto.h"
#include "cs_jpeg_sw.h"
#include "cs_pipeline.h"
#include "cs_store.h"
#include "cs_tracker.h"
#include "cs_ws_hub.h"
#include "cJSON.h"

#include <assert.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static void test_crypto_and_rfc6455(void) {
    char hex[65];
    cs_sha256_hex("abc", hex);
    assert(strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0);

    const char *ws_concat = "dGhlIHNhbXBsZSBub25jZQ==258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    uint8_t sha1[20];
    cs_sha1_bytes((const uint8_t *)ws_concat, strlen(ws_concat), sha1);
    char b64[64];
    cs_base64_encode(sha1, 20, b64, sizeof(b64));
    assert(strcmp(b64, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") == 0);

    char stored[128];
    assert(cs_hash_password("RahasiaDOC123!", stored, sizeof(stored)));
    assert(cs_verify_password("RahasiaDOC123!", stored));
    assert(!cs_verify_password("SalahBanget", stored));

    /* ISO-8601 UTC and +/-HH:MM timezone parsing */
    int64_t ms_utc = 0, ms_wib = 0, ms_neg = 0;
    assert(cs_parse_iso_ms("2026-01-15T10:00:00.000Z", &ms_utc));
    assert(cs_parse_iso_ms("2026-01-15T17:00:00+07:00", &ms_wib));
    assert(cs_parse_iso_ms("2026-01-15T04:30:00-05:30", &ms_neg));
    assert(ms_utc == ms_wib);
    assert(ms_utc == ms_neg);
    printf("[PASS] test_crypto_and_rfc6455\n");
}

static void test_tracker_geometry(void) {
    cs_counting_line_t hline = cs_config_to_counting_line(0.55, CS_DIR_TOP_TO_BOTTOM);
    assert(fabs(hline.y1 - 0.55) < 1e-4 && fabs(hline.x2 - 1.0) < 1e-4);
    assert(cs_did_track_cross_line(0.5, 0.45, 0.5, 0.65, &hline, CS_DIR_TOP_TO_BOTTOM));
    assert(!cs_did_track_cross_line(0.5, 0.65, 0.5, 0.45, &hline, CS_DIR_TOP_TO_BOTTOM));
    assert(cs_did_track_cross_line(0.5, 0.65, 0.5, 0.45, &hline, CS_DIR_BOTTOM_TO_TOP));

    cs_counting_line_t vline = cs_config_to_counting_line(0.40, CS_DIR_LEFT_TO_RIGHT);
    assert(fabs(vline.x1 - 0.40) < 1e-4 && fabs(vline.y2 - 1.0) < 1e-4);
    assert(cs_did_track_cross_line(0.30, 0.5, 0.50, 0.5, &vline, CS_DIR_LEFT_TO_RIGHT));
    assert(!cs_did_track_cross_line(0.50, 0.5, 0.30, 0.5, &vline, CS_DIR_LEFT_TO_RIGHT));
    assert(cs_did_track_cross_line(0.50, 0.5, 0.30, 0.5, &vline, CS_DIR_RIGHT_TO_LEFT));

    const char *raw =
        "{\"data\":{\"resolution\":[640,480],\"boxes\":[[320,240,64,48,88,\"DOC\"],"
        "[100,100,40,40,30,\"DOC\"]],\"tracks\":[7,8],\"perf\":[2.5,14.0,1.5],"
        "\"lines\":[[0,55,100,55]]}}";
    cJSON *root = cJSON_Parse(raw);
    assert(root != NULL);
    cs_parsed_frame_t frame;
    assert(cs_parse_detection_json(root, 0.45, CS_COORD_CENTER, &frame));
    assert(frame.total_count == 1); /* second box filtered below 0.45 */
    assert(fabs(frame.boxes[0].x - 0.45) < 1e-3);
    assert(fabs(frame.boxes[0].y - 0.45) < 1e-3);
    assert(strcmp(frame.boxes[0].track_id, "7") == 0);
    assert(fabs(frame.inference_ms - 18.0) < 0.2);
    cs_free_parsed_frame(&frame);
    cJSON_Delete(root);

    /* SSCMA segments fallback box extraction */
    const char *seg_raw =
        "{\"data\":{\"resolution\":[640,480],\"segments\":[[[320,240,64,48,85,\"DOC\"]],[0,0]]}}";
    cJSON *seg_root = cJSON_Parse(seg_raw);
    assert(seg_root != NULL);
    cs_parsed_frame_t seg_frame;
    assert(cs_parse_detection_json(seg_root, 0.45, CS_COORD_CENTER, &seg_frame));
    assert(seg_frame.total_count == 1);
    assert(fabs(seg_frame.boxes[0].x - 0.45) < 1e-3);
    cs_free_parsed_frame(&seg_frame);
    cJSON_Delete(seg_root);
    printf("[PASS] test_tracker_geometry\n");
}

typedef struct {
    cs_ws_hub_t *hub;
    int worker_id;
} ws_stress_arg_t;

static void *ws_stress_worker(void *arg) {
    ws_stress_arg_t *wa = (ws_stress_arg_t *)arg;
    char msg[256];
    snprintf(msg, sizeof(msg), "{\"worker\":%d,\"payload\":\"concurrent-frame\"}", wa->worker_id);
    for (int i = 0; i < 40; i++) {
        cs_ws_hub_broadcast(wa->hub, 0, 1, msg);
    }
    return NULL;
}

static void test_ws_hub_concurrent_safety(void) {
    cs_ws_hub_t *hub = cs_ws_hub_create();
    assert(hub != NULL);
    int sp0[2], sp1[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sp0) == 0);
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sp1) == 0);

    int s0 = cs_ws_hub_reserve_slot(hub);
    int s1 = cs_ws_hub_reserve_slot(hub);
    assert(s0 >= 0 && s1 >= 0);
    cs_ws_hub_activate_slot(hub, s0, sp0[0], 1, 0);
    cs_ws_hub_activate_slot(hub, s1, sp1[0], 1, 0);

    pthread_t th[4];
    ws_stress_arg_t args[4];
    for (int i = 0; i < 4; i++) {
        args[i].hub = hub;
        args[i].worker_id = i;
        assert(pthread_create(&th[i], NULL, ws_stress_worker, &args[i]) == 0);
    }
    /* Close peer of sp1 mid-broadcast to exercise concurrent drop & single close */
    close(sp1[1]);
    cs_sleep_ms(10);
    cs_ws_hub_remove_fd(hub, sp1[0]);
    for (int i = 0; i < 4; i++) pthread_join(th[i], NULL);

    close(sp0[1]);
    cs_ws_hub_destroy(hub);
    printf("[PASS] test_ws_hub_concurrent_safety\n");
}

static void test_store_and_multithread_pipeline(void) {
    char db_path[] = "/tmp/cs_unit_db_XXXXXX";
    int fd = mkstemp(db_path);
    assert(fd >= 0);
    close(fd);
    unlink(db_path);

    cs_store_t *store = cs_store_create(db_path);
    assert(store != NULL);

    bool has_users = true;
    int ucnt = -1;
    cs_store_auth_status(store, &has_users, &ucnt);
    assert(!has_users && ucnt == 0);

    char *out = NULL, *err = NULL;
    int rc = cs_store_register(store, "Budi Peternak", "budi@hatchery.id", "Password123", &out, &err);
    assert(rc == 201 && out != NULL);
    cJSON *reg = cJSON_Parse(out);
    char token[128];
    cs_strlcpy(token, cJSON_GetObjectItemCaseSensitive(reg, "token")->valuestring, sizeof(token));
    assert(strcmp(cJSON_GetObjectItemCaseSensitive(
        cJSON_GetObjectItemCaseSensitive(reg, "user"), "role")->valuestring, "admin") == 0);
    cJSON_Delete(reg);
    free(out); out = NULL;

    /* Duplicate register returns 409 */
    rc = cs_store_register(store, "Budi 2", "budi@hatchery.id", "Password123", &out, &err);
    assert(rc == 409 && err != NULL);
    free(err); err = NULL;

    /* Create batch */
    cJSON *bbody = cJSON_Parse("{\"batchCode\":\"B-001\",\"targetCount\":50}");
    rc = cs_store_create_batch(store, token, bbody, &out);
    cJSON_Delete(bbody);
    assert(rc == 201);
    cJSON *bobj = cJSON_Parse(out);
    int bid = (int)cJSON_GetObjectItemCaseSensitive(bobj, "id")->valuedouble;
    cJSON_Delete(bobj);
    free(out); out = NULL;

    /* Two ingest frames crossing default line [0, 55, 100, 55] top_to_bottom */
    cJSON *f1 = cJSON_Parse("{\"boxes\":[{\"x\":0.5,\"y\":0.4,\"w\":0.1,\"h\":0.1,\"conf\":0.9,\"trackId\":\"c1\"}],\"lines\":[[0,55,100,55]]}");
    cJSON *f2 = cJSON_Parse("{\"boxes\":[{\"x\":0.5,\"y\":0.7,\"w\":0.1,\"h\":0.1,\"conf\":0.92,\"trackId\":\"c1\"}],\"lines\":[[0,55,100,55]]}");
    rc = cs_store_ingest_detections_http(store, token, f1, NULL, &out, &err);
    assert(rc == 200); free(out); out = NULL;
    rc = cs_store_ingest_detections_http(store, token, f2, NULL, &out, &err);
    assert(rc == 200);
    cJSON *ing = cJSON_Parse(out);
    assert((int)cJSON_GetObjectItemCaseSensitive(ing, "crossedDelta")->valuedouble == 1);
    cJSON_Delete(ing); free(out); out = NULL;
    cJSON_Delete(f1); cJSON_Delete(f2);

    /* Reset countedTotal via PATCH /api/batches/:id */
    cJSON *rst = cJSON_Parse("{\"countedTotal\":0}");
    rc = cs_store_update_batch(store, token, bid, rst, &out, &err);
    cJSON_Delete(rst);
    assert(rc == 200);
    cJSON *upd = cJSON_Parse(out);
    assert((int)cJSON_GetObjectItemCaseSensitive(upd, "countedTotal")->valuedouble == 0);
    cJSON_Delete(upd); free(out); out = NULL;

    /* Save multiple snapshots and verify dynamic CSV export growth */
    for (int i = 0; i < 12; i++) {
        cJSON *sn = cJSON_Parse("{\"boxes\":[{\"x\":0.3,\"y\":0.3,\"w\":0.1,\"h\":0.1,\"conf\":0.85}],\"source\":\"manual_snapshot\"}");
        rc = cs_store_save_snapshot_http(store, token, sn, NULL, &out, &err);
        cJSON_Delete(sn);
        assert(rc == 201);
        free(out); out = NULL;
    }
    char csv_fn[64];
    rc = cs_store_export_csv(store, token, &out, csv_fn, sizeof(csv_fn));
    assert(rc == 200 && strncmp(out, "id,recorded_at,", 15) == 0);
    int lines = 0;
    for (const char *p = out; *p; p++) if (*p == '\n') lines++;
    assert(lines >= 12);
    free(out); out = NULL;

    /* Run multi-threaded VPSS + TPU pipeline briefly */
    cs_ws_hub_t *hub = cs_ws_hub_create();
    cs_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.venc_chn = 1;
    cfg.frame_width = 640;
    cfg.frame_height = 480;
    cfg.sim_fps = 30;
    cfg.sim_chicks = 3;
    cs_pipeline_t *pipe = cs_pipeline_start(&cfg, store, hub);
    cs_sleep_ms(350);
    cs_pipeline_stats_t ps;
    cs_pipeline_get_stats(pipe, &ps);
    assert(ps.captured_frames >= 3 && ps.inferred_frames >= 3);
    cs_pipeline_stop(pipe);
    cs_ws_hub_destroy(hub);

    /* Verify disk reload preserves user */
    cs_store_destroy(store);
    cs_store_t *reloaded = cs_store_create(db_path);
    cs_store_auth_status(reloaded, &has_users, &ucnt);
    assert(has_users && ucnt == 1);
    cs_user_info_t ui;
    assert(cs_store_authenticate_token(reloaded, token, &ui));
    assert(ui.id == 1);
    cs_store_destroy(reloaded);
    unlink(db_path);
    printf("[PASS] test_store_and_multithread_pipeline (captured=%llu inferred=%llu)\n",
           (unsigned long long)ps.captured_frames, (unsigned long long)ps.inferred_frames);
}

static void test_companion_model_json_labels(void) {
    char tmp_dir[] = "/tmp/cs_model_XXXXXX";
    assert(mkdtemp(tmp_dir) != NULL);
    char model_path[256], json_path[256];
    snprintf(model_path, sizeof(model_path), "%s/doc_yolov8.cvimodel", tmp_dir);
    snprintf(json_path, sizeof(json_path), "%s/doc_yolov8.json", tmp_dir);

    FILE *fp = fopen(json_path, "wb");
    assert(fp != NULL);
    fputs("{\"classes\":[\"\",\"DOC\",null,\"Other\"],\"tscore\":0.52}", fp);
    fclose(fp);

    cs_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cs_strlcpy(cfg.model_path, model_path, sizeof(cfg.model_path));

    char labels[CS_MAX_CLASS_LABELS][33];
    double def_th = 0.0;
    int n = cs_pipeline_load_class_labels(&cfg, labels, CS_MAX_CLASS_LABELS, &def_th);
    assert(n == 4);
    assert(strcmp(labels[0], "class_0") == 0);
    assert(strcmp(labels[1], "DOC") == 0);
    assert(strcmp(labels[2], "class_2") == 0);
    assert(strcmp(labels[3], "Other") == 0);
    assert(fabs(def_th - 0.52) < 1e-6);

    cs_strlcpy(cfg.labels_csv, "ChickA, ChickB", sizeof(cfg.labels_csv));
    n = cs_pipeline_load_class_labels(&cfg, labels, CS_MAX_CLASS_LABELS, &def_th);
    assert(n == 2);
    assert(strcmp(labels[0], "ChickA") == 0);
    assert(strcmp(labels[1], "ChickB") == 0);

    unlink(json_path);
    rmdir(tmp_dir);
    printf("[PASS] test_companion_model_json_labels\n");
}

#include "cs_yolo_post.h"

static void test_yolo_post_pipeline(void) {
    /* 1. Test NV21 -> INT8 NCHW letterbox preprocessing (640x480 -> 640x640) */
    int src_w = 640, src_h = 480;
    uint8_t *nv21_y = (uint8_t *)malloc((size_t)(src_w * src_h));
    uint8_t *nv21_uv = (uint8_t *)malloc((size_t)(src_w * src_h / 2));
    assert(nv21_y && nv21_uv);
    memset(nv21_y, 200, (size_t)(src_w * src_h));
    memset(nv21_uv, 128, (size_t)(src_w * src_h / 2));

    cs_raw_image_t img;
    memset(&img, 0, sizeof(img));
    img.width = src_w;
    img.height = src_h;
    img.fmt = CS_PIX_NV21;
    img.planes[0] = nv21_y;
    img.planes[1] = nv21_uv;
    img.strides[0] = (uint32_t)src_w;
    img.strides[1] = (uint32_t)src_w;

    int net_w = 640, net_h = 640;
    int8_t *in_int8 = (int8_t *)malloc((size_t)(3 * net_w * net_h));
    assert(in_int8 != NULL);
    cs_letterbox_t lb;
    assert(cs_yolo_preprocess_image(&img, net_w, net_h, false, false,
                                    CS_TENSOR_INT8, 127.0f, 0,
                                    in_int8, (size_t)(3 * net_w * net_h), &lb));
    assert(fabsf(lb.scale - 1.0f) < 1e-4f);
    assert(fabsf(lb.pad_x - 0.0f) < 1e-4f);
    assert(fabsf(lb.pad_y - 80.0f) < 1e-4f);
    /* Top border row (y=10) should be letterbox gray 114 -> round(114/255 * 127) = 57 */
    assert(abs((int)in_int8[10 * net_w + 100] - 57) <= 1);
    free(nv21_y);
    free(nv21_uv);
    free(in_int8);

    /* 2. Test 6-tensor split DFL head decoding (YOLOv11 / YOLOv8 SSCMA layout, INT8 quantized) */
    const int gh = 20, gw = 20; /* stride = 32 on 640x640 */
    int8_t *box20 = (int8_t *)calloc((size_t)(64 * gh * gw), sizeof(int8_t));
    int8_t *cls20 = (int8_t *)malloc((size_t)(2 * gh * gw));
    assert(box20 && cls20);
    memset(cls20, -40, (size_t)(2 * gh * gw)); /* -4.0 logit -> ~0.018 score */

    /* Place a high-confidence class 0 ("DOC") detection at grid (gx=10, gy=10) with DFL dist = 2.0 */
    int gx = 10, gy = 10;
    cls20[0 * gh * gw + gy * gw + gx] = 30; /* 30 / 10.0 = +3.0 logit -> sigmoid ~ 0.952 */
    for (int side = 0; side < 4; side++) {
        box20[(side * 16 + 2) * gh * gw + gy * gw + gx] = 80; /* sharp peak at bin 2 => dist ~ 2.0 */
    }

    cs_yolo_tensor_view_t outs6[6];
    memset(outs6, 0, sizeof(outs6));
    /* Stride 32 split DFL head (box[64] + cls[2]) */
    outs6[0].data = box20; outs6[0].fmt = CS_TENSOR_INT8; outs6[0].qscale = 10.0f;
    outs6[0].dim_count = 4; outs6[0].dims[0] = 1; outs6[0].dims[1] = 64; outs6[0].dims[2] = gh; outs6[0].dims[3] = gw;
    outs6[1].data = cls20; outs6[1].fmt = CS_TENSOR_INT8; outs6[1].qscale = 10.0f;
    outs6[1].dim_count = 4; outs6[1].dims[0] = 1; outs6[1].dims[1] = 2; outs6[1].dims[2] = gh; outs6[1].dims[3] = gw;

    char labels[2][33] = {"DOC", "Defect"};
    cs_detected_box_t dets[16];
    int n_det = cs_yolo_decode_outputs(outs6, 2, &lb, 0.50f, 0.45f, labels, 2, dets, 16);
    assert(n_det == 1);
    assert(strcmp(dets[0].label, "DOC") == 0);
    assert(dets[0].conf > 0.90);
    /* Box centered near (10.5*32 / 640 = 0.525), width = 4*32/640 = 0.20 */
    assert(fabs((dets[0].x + dets[0].w * 0.5) - 0.525) < 0.02);
    assert(fabs(dets[0].w - 0.20) < 0.02);
    free(box20);
    free(cls20);

    /* 3. Test 1-tensor raw Ultralytics output [1, 5, 3] with NMS suppression */
    float raw1[5 * 3] = {
        /* cx */ 320.0f, 324.0f, 100.0f,
        /* cy */ 320.0f, 322.0f, 100.0f,
        /* w  */  80.0f,  80.0f,  60.0f,
        /* h  */  80.0f,  80.0f,  60.0f,
        /* sc */  0.92f,  0.80f,  0.20f
    };
    cs_yolo_tensor_view_t out1;
    memset(&out1, 0, sizeof(out1));
    out1.data = raw1; out1.fmt = CS_TENSOR_FP32; out1.qscale = 1.0f;
    out1.dim_count = 3; out1.dims[0] = 1; out1.dims[1] = 5; out1.dims[2] = 3;
    int n1 = cs_yolo_decode_outputs(&out1, 1, &lb, 0.45f, 0.45f, labels, 2, dets, 16);
    assert(n1 == 1); /* second overlapping box suppressed by NMS; third below conf */
    assert(fabs(dets[0].conf - 0.92) < 1e-4);

    /* 4. Test post-NMS [1, 2, 6] output format */
    float post2[2 * 6] = {
        280.0f, 280.0f, 360.0f, 360.0f, 0.88f, 1.0f,
        100.0f, 100.0f, 140.0f, 140.0f, 0.20f, 0.0f
    };
    cs_yolo_tensor_view_t out_post;
    memset(&out_post, 0, sizeof(out_post));
    out_post.data = post2; out_post.fmt = CS_TENSOR_FP32; out_post.qscale = 1.0f;
    out_post.dim_count = 3; out_post.dims[0] = 1; out_post.dims[1] = 2; out_post.dims[2] = 6;
    int n_post = cs_yolo_decode_outputs(&out_post, 1, &lb, 0.45f, 0.45f, labels, 2, dets, 16);
    assert(n_post == 1);
    assert(strcmp(dets[0].label, "Defect") == 0);
    assert(fabs(dets[0].conf - 0.88) < 1e-4);

    printf("[PASS] test_yolo_post_pipeline\n");
}

static void test_sw_jpeg_encoder(void) {
    /* 1. NV21 32x32 */
    uint8_t y_plane[32 * 32];
    uint8_t uv_plane[32 * 16];
    for (int i = 0; i < 32 * 32; i++) y_plane[i] = (uint8_t)((i * 7) & 0xff);
    for (int i = 0; i < 32 * 16; i++) uv_plane[i] = (uint8_t)(100 + (i % 50));

    cs_raw_image_t nv21;
    memset(&nv21, 0, sizeof(nv21));
    nv21.fmt = CS_PIX_NV21;
    nv21.width = 32;
    nv21.height = 32;
    nv21.planes[0] = y_plane;
    nv21.planes[1] = uv_plane;
    nv21.strides[0] = 32;
    nv21.strides[1] = 32;

    uint8_t *jpg = NULL;
    size_t jpg_len = 0;
    assert(cs_jpeg_encode_raw(&nv21, 75, &jpg, &jpg_len));
    assert(jpg != NULL && jpg_len > 200);
    assert(jpg[0] == 0xFF && jpg[1] == 0xD8);
    assert(jpg[jpg_len - 2] == 0xFF && jpg[jpg_len - 1] == 0xD9);
    free(jpg);

    /* 2. Non-16-aligned RGB888 50x34 */
    uint8_t rgb[50 * 34 * 3];
    for (int i = 0; i < 50 * 34 * 3; i++) rgb[i] = (uint8_t)((i * 13) & 0xff);
    cs_raw_image_t raw_rgb;
    memset(&raw_rgb, 0, sizeof(raw_rgb));
    raw_rgb.fmt = CS_PIX_RGB888;
    raw_rgb.width = 50;
    raw_rgb.height = 34;
    raw_rgb.planes[0] = rgb;
    raw_rgb.strides[0] = 50 * 3;

    jpg = NULL;
    jpg_len = 0;
    assert(cs_jpeg_encode_raw(&raw_rgb, 80, &jpg, &jpg_len));
    assert(jpg != NULL && jpg_len > 250);
    assert(jpg[0] == 0xFF && jpg[1] == 0xD8);
    assert(jpg[jpg_len - 2] == 0xFF && jpg[jpg_len - 1] == 0xD9);
    free(jpg);

    printf("[PASS] test_sw_jpeg_encoder\n");
}

static void test_hardening_edge_cases(void) {
    /* 1. Strict integer parser */
    int v = 0;
    assert(cs_parse_int_strict("0", &v) && v == 0);
    assert(cs_parse_int_strict("1880", &v) && v == 1880);
    assert(cs_parse_int_strict("-42", &v) && v == -42);
    assert(!cs_parse_int_strict(NULL, &v));
    assert(!cs_parse_int_strict("", &v));
    assert(!cs_parse_int_strict("  12", &v));
    assert(!cs_parse_int_strict("12abc", &v));
    assert(!cs_parse_int_strict("99999999999999999", &v));
    assert(!cs_parse_int_strict("12", NULL));

    /* 2. Portable case-insensitive substring & invalid ISO dates */
    assert(cs_strcasestr("Transfer-Encoding: Chunked", "chunked") != NULL);
    assert(cs_strcasestr("hello", "") != NULL);
    assert(cs_strcasestr("hello", "world") == NULL);
    assert(cs_strcasestr(NULL, "a") == NULL);

    int64_t ms = 0;
    assert(!cs_parse_iso_ms("", &ms));
    assert(!cs_parse_iso_ms("2026-13-01T00:00:00Z", &ms));
    assert(!cs_parse_iso_ms("2026-01-32T00:00:00Z", &ms));
    assert(!cs_parse_iso_ms("2026-01-15T25:00:00Z", &ms));

    /* 3. Logger level setter/getter */
    cs_log_level_t prev_lvl = cs_log_get_level();
    cs_log_set_level(CS_LOG_DEBUG);
    assert(cs_log_get_level() == CS_LOG_DEBUG);
    assert(strcmp(cs_log_level_name(CS_LOG_ERROR), "ERROR") == 0);
    assert(strcmp(cs_log_level_name(CS_LOG_WARN), "WARN") == 0);
    cs_log_set_level(prev_lvl);

    /* 4. Tracker NaN / NULL line safety */
    cs_counting_line_t line = cs_config_to_counting_line(0.5, CS_DIR_TOP_TO_BOTTOM);
    assert(!cs_did_track_cross_line(0.5, 0.4, 0.5, 0.6, NULL, CS_DIR_TOP_TO_BOTTOM));
    assert(!cs_did_track_cross_line(NAN, 0.4, 0.5, 0.6, &line, CS_DIR_TOP_TO_BOTTOM));
    assert(!cs_did_track_cross_line(0.5, 0.4, INFINITY, 0.6, &line, CS_DIR_TOP_TO_BOTTOM));
    assert(cs_signed_perp_distance(0.5, 0.5, NULL, CS_DIR_TOP_TO_BOTTOM) == 0.0);
    assert(cs_signed_perp_distance(NAN, 0.5, &line, CS_DIR_TOP_TO_BOTTOM) == 0.0);

    /* 5. YOLO preprocess & decode invalid/NaN/bounds safety */
    uint8_t dummy_rgb[64 * 64 * 3];
    memset(dummy_rgb, 128, sizeof(dummy_rgb));
    cs_raw_image_t bad_img;
    memset(&bad_img, 0, sizeof(bad_img));
    bad_img.width = 64;
    bad_img.height = 64;
    bad_img.fmt = CS_PIX_RGB888;
    bad_img.planes[0] = dummy_rgb;
    bad_img.strides[0] = 64 * 3;
    float in_fp[3 * 32 * 32];
    cs_letterbox_t lb_bad;
    assert(!cs_yolo_preprocess_image(&bad_img, 3000, 3000, false, false,
                                     CS_TENSOR_FP32, 1.0f, 0, in_fp, sizeof(in_fp), &lb_bad));
    assert(!cs_yolo_preprocess_image(&bad_img, 32, 32, false, false,
                                     CS_TENSOR_FP32, 1.0f, 0, in_fp, 16, &lb_bad));

    cs_letterbox_t lb_ok;
    assert(cs_yolo_preprocess_image(&bad_img, 32, 32, false, false,
                                    CS_TENSOR_FP32, 1.0f, 0, in_fp, sizeof(in_fp), &lb_ok));

    float nan_raw[5 * 2] = {
        NAN, 16.0f,
        16.0f, NAN,
        10.0f, 10.0f,
        10.0f, 10.0f,
        0.95f, 0.95f
    };
    cs_yolo_tensor_view_t tv_nan;
    memset(&tv_nan, 0, sizeof(tv_nan));
    tv_nan.data = nan_raw;
    tv_nan.fmt = CS_TENSOR_FP32;
    tv_nan.qscale = 1.0f;
    tv_nan.dim_count = 3;
    tv_nan.dims[0] = 1;
    tv_nan.dims[1] = 5;
    tv_nan.dims[2] = 2;
    char lbls[1][33] = {"DOC"};
    cs_detected_box_t out_b[4];
    int n_nan = cs_yolo_decode_outputs(&tv_nan, 1, &lb_ok, 0.5f, 0.45f, lbls, 1, out_b, 4);
    assert(n_nan == 0);

    /* 6. Software JPEG odd & out-of-range dimensions safety */
    uint8_t *jpg = NULL;
    size_t jpg_len = 0;
    bad_img.width = 9000;
    bad_img.height = 64;
    assert(!cs_jpeg_encode_raw(&bad_img, 75, &jpg, &jpg_len));
    assert(jpg == NULL);

    uint8_t y_odd[33 * 31];
    uint8_t uv_odd[34 * 16];
    memset(y_odd, 160, sizeof(y_odd));
    memset(uv_odd, 128, sizeof(uv_odd));
    cs_raw_image_t odd_nv12;
    memset(&odd_nv12, 0, sizeof(odd_nv12));
    odd_nv12.fmt = CS_PIX_NV12;
    odd_nv12.width = 33;
    odd_nv12.height = 31;
    odd_nv12.planes[0] = y_odd;
    odd_nv12.planes[1] = uv_odd;
    odd_nv12.strides[0] = 33;
    odd_nv12.strides[1] = 34;
    assert(cs_jpeg_encode_raw(&odd_nv12, 70, &jpg, &jpg_len));
    assert(jpg != NULL && jpg_len > 150);
    free(jpg);

    /* 7. Store corrupt JSON DB recovery */
    char corrupt_db[] = "/tmp/cs_corrupt_db_XXXXXX";
    int cfd = mkstemp(corrupt_db);
    assert(cfd >= 0);
    const char *garbage = "{corrupt-not-json!!!";
    ssize_t wn = write(cfd, garbage, strlen(garbage));
    assert(wn == (ssize_t)strlen(garbage));
    (void)wn;
    close(cfd);

    cs_store_t *recovered = cs_store_create(corrupt_db);
    assert(recovered != NULL);
    bool has_u = true;
    int cnt_u = -1;
    cs_store_auth_status(recovered, &has_u, &cnt_u);
    assert(!has_u && cnt_u == 0);
    cs_store_destroy(recovered);
    unlink(corrupt_db);

    printf("[PASS] test_hardening_edge_cases\n");
}

int main(void) {
    test_crypto_and_rfc6455();
    test_tracker_geometry();
    test_ws_hub_concurrent_safety();
    test_store_and_multithread_pipeline();
    test_companion_model_json_labels();
    test_yolo_post_pipeline();
    test_sw_jpeg_encoder();
    test_hardening_edge_cases();
    printf("ALL PURE-C UNIT TESTS PASSED!\n");
    return 0;
}
