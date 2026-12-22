#include "cs_store_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void cs_clear_batch_tracks_locked(struct cs_store *s, int user_id, int batch_id) {
    for (int i = 0; i < MAX_TRACK_ENTRIES; i++) {
        if (s->tracks[i].in_use && s->tracks[i].user_id == user_id &&
            (batch_id <= 0 || s->tracks[i].batch_id == batch_id)) {
            s->tracks[i].in_use = false;
        }
    }
}

static cs_track_entry_t *find_or_alloc_track_locked(struct cs_store *s, int user_id,
                                                    int batch_id, const char *key,
                                                    int64_t now_ms, bool *is_new) {
    *is_new = false;
    int free_idx = -1;
    int oldest_idx = -1;
    int64_t oldest_ms = now_ms + 1;
    for (int i = 0; i < MAX_TRACK_ENTRIES; i++) {
        if (s->tracks[i].in_use) {
            if (s->tracks[i].user_id == user_id && s->tracks[i].batch_id == batch_id &&
                strcmp(s->tracks[i].key, key) == 0) {
                return &s->tracks[i];
            }
            if (!s->tracks[i].is_node_count && s->tracks[i].seen_ms < oldest_ms) {
                oldest_ms = s->tracks[i].seen_ms;
                oldest_idx = i;
            }
        } else if (free_idx < 0) {
            free_idx = i;
        }
    }
    int idx = free_idx >= 0 ? free_idx : oldest_idx;
    if (idx < 0) idx = 0;
    memset(&s->tracks[idx], 0, sizeof(cs_track_entry_t));
    s->tracks[idx].in_use = true;
    s->tracks[idx].user_id = user_id;
    s->tracks[idx].batch_id = batch_id;
    cs_strlcpy(s->tracks[idx].key, key, sizeof(s->tracks[idx].key));
    s->tracks[idx].seen_ms = now_ms;
    *is_new = true;
    return &s->tracks[idx];
}

static int64_t get_last_persisted_ms_locked(struct cs_store *s, int user_id) {
    for (int i = 0; i < MAX_USER_PERSIST; i++) {
        if (s->last_persisted[i].in_use && s->last_persisted[i].user_id == user_id) {
            return s->last_persisted[i].last_persisted_ms;
        }
    }
    return 0;
}

static void set_last_persisted_ms_locked(struct cs_store *s, int user_id, int64_t ms) {
    int free_idx = -1;
    for (int i = 0; i < MAX_USER_PERSIST; i++) {
        if (s->last_persisted[i].in_use && s->last_persisted[i].user_id == user_id) {
            s->last_persisted[i].last_persisted_ms = ms;
            return;
        }
        if (!s->last_persisted[i].in_use && free_idx < 0) free_idx = i;
    }
    if (free_idx >= 0) {
        s->last_persisted[free_idx].in_use = true;
        s->last_persisted[free_idx].user_id = user_id;
        s->last_persisted[free_idx].last_persisted_ms = ms;
    }
}

typedef struct {
    int user_id;
    char *frame_ws_json;
    char *alert_ws_json[2];
    int alert_ws_count;
} cs_ws_emit_batch_t;

static void emit_ws_batch(cs_ws_hub_t *ws_hub, cs_ws_emit_batch_t *emit) {
    if (ws_hub) {
        if (emit->frame_ws_json) {
            cs_ws_hub_broadcast(ws_hub, 0, emit->user_id, emit->frame_ws_json);
        }
        for (int i = 0; i < emit->alert_ws_count; i++) {
            if (emit->alert_ws_json[i]) {
                cs_ws_hub_broadcast(ws_hub, 0, emit->user_id, emit->alert_ws_json[i]);
            }
        }
    }
    free(emit->frame_ws_json);
    for (int i = 0; i < emit->alert_ws_count; i++) free(emit->alert_ws_json[i]);
}

static void trim_json_array_tail(cJSON *arr, int max_items) {
    int sz = cJSON_GetArraySize(arr);
    int to_del = sz - max_items;
    while (to_del-- > 0) {
        cJSON_DeleteItemFromArray(arr, 0);
    }
}

static void apply_detection_locked(struct cs_store *s, int user_id, const cJSON *raw_payload,
                                   cs_parsed_frame_t *parsed, const char *source,
                                   bool force_persist, cJSON **out_saved_snap,
                                   bool *out_persisted, cs_ws_emit_batch_t *emit) {
    memset(emit, 0, sizeof(*emit));
    emit->user_id = user_id;
    *out_saved_snap = NULL;
    *out_persisted = false;

    cJSON *cfg = cs_get_or_create_cam_cfg_locked(s, user_id, NULL);
    cJSON *jdir = cJSON_GetObjectItemCaseSensitive(cfg, "lineDirection");
    cJSON *jori = cJSON_GetObjectItemCaseSensitive(cfg, "lineOrientation");
    cJSON *jpos = cJSON_GetObjectItemCaseSensitive(cfg, "linePosition");
    cJSON *jcap = cJSON_GetObjectItemCaseSensitive(cfg, "targetBoxCapacity");
    cs_line_orientation_t ori = cs_parse_orientation(cJSON_IsString(jori) ? jori->valuestring : NULL);
    cs_line_direction_t dir = cs_parse_direction(cJSON_IsString(jdir) ? jdir->valuestring : NULL, ori);
    double line_pos = (cJSON_IsNumber(jpos) && isfinite(jpos->valuedouble)) ? jpos->valuedouble : 0.55;
    if (line_pos < 0.1) line_pos = 0.1;
    if (line_pos > 0.9) line_pos = 0.9;
    int cfg_cap = (cJSON_IsNumber(jcap) && isfinite(jcap->valuedouble)) ? (int)llround(jcap->valuedouble) : 100;
    if (cfg_cap < 1) cfg_cap = 1;
    if (cfg_cap > 2000) cfg_cap = 2000;
    if (raw_payload == NULL && parsed->lines_count == 0) {
        cs_counting_line_t def_line = cs_config_to_counting_line(line_pos, dir);
        cs_finalize_native_boxes(parsed, &def_line);
    }

    cJSON *batches = cJSON_GetObjectItemCaseSensitive(s->db, "batches");
    cJSON *active_batch = NULL;
    for (int i = cJSON_GetArraySize(batches) - 1; i >= 0; i--) {
        cJSON *b = cJSON_GetArrayItem(batches, i);
        cJSON *buid = cJSON_GetObjectItemCaseSensitive(b, "userId");
        cJSON *bst = cJSON_GetObjectItemCaseSensitive(b, "status");
        if (cJSON_IsNumber(buid) && (int)buid->valuedouble == user_id &&
            cJSON_IsString(bst) && strcmp(bst->valuestring, "active") == 0) {
            active_batch = b;
            break;
        }
    }
    int active_bid = active_batch ? cs_jint(active_batch, "id", 0) : 0;

    int crossed_delta = 0;
    cJSON *jdelta = raw_payload ? cJSON_GetObjectItemCaseSensitive(raw_payload, "crossedDelta") : NULL;
    if (cJSON_IsNumber(jdelta) && isfinite(jdelta->valuedouble)) {
        crossed_delta = (int)llround(jdelta->valuedouble);
        if (crossed_delta < 0) crossed_delta = 0;
    } else {
        int64_t now_ms = cs_now_ms();
        bool has_track_ids = false;
        for (int i = 0; i < parsed->boxes_count; i++) {
            if (parsed->boxes[i].has_track_id) { has_track_ids = true; break; }
        }
        if (has_track_ids && parsed->lines_count > 0) {
            const cs_counting_line_t *pline = &parsed->lines[0];
            for (int i = 0; i < parsed->boxes_count; i++) {
                const cs_detected_box_t *b = &parsed->boxes[i];
                if (!b->has_track_id) continue;
                double cx = b->x + b->w * 0.5;
                double cy = b->y + b->h * 0.5;
                bool is_new = false;
                cs_track_entry_t *tr = find_or_alloc_track_locked(s, user_id, active_bid,
                                                                  b->track_id, now_ms, &is_new);
                if (is_new) {
                    tr->prev_x = cx;
                    tr->prev_y = cy;
                    tr->counted = false;
                } else {
                    bool crossed = false;
                    for (int li = 0; li < parsed->lines_count; li++) {
                        if (cs_did_track_cross_line(tr->prev_x, tr->prev_y, cx, cy,
                                                    &parsed->lines[li], dir)) {
                            crossed = true;
                            break;
                        }
                    }
                    if (!tr->counted && crossed) {
                        tr->counted = true;
                        crossed_delta += 1;
                    }
                    if (fabs(cs_signed_side_of_line(cx, cy, pline)) > 1e-6) {
                        tr->prev_x = cx;
                        tr->prev_y = cy;
                    }
                    tr->seen_ms = now_ms;
                }
            }
        } else if (parsed->lines_count == 0 && parsed->node_counts_len > 0) {
            int nc_sum = 0;
            for (int i = 0; i < parsed->node_counts_len; i++) nc_sum += parsed->node_counts[i];
            bool is_new = false;
            cs_track_entry_t *tr = find_or_alloc_track_locked(s, user_id, active_bid,
                                                              "__nodeCountSum__", now_ms, &is_new);
            tr->is_node_count = true;
            if (!is_new && nc_sum > tr->node_count_sum) {
                crossed_delta = nc_sum - tr->node_count_sum;
            }
            tr->node_count_sum = nc_sum;
            tr->seen_ms = now_ms;
        }
        /* Prune stale tracks older than 60s */
        for (int i = 0; i < MAX_TRACK_ENTRIES; i++) {
            if (s->tracks[i].in_use && !s->tracks[i].is_node_count &&
                now_ms - s->tracks[i].seen_ms > 60000) {
                s->tracks[i].in_use = false;
            }
        }
    }

    parsed->crossed_delta = crossed_delta;
    bool batch_updated = false;
    if (active_batch) {
        if (crossed_delta > 0) {
            cJSON *ct = cJSON_GetObjectItemCaseSensitive(active_batch, "countedTotal");
            int prev_ct = cJSON_IsNumber(ct) ? (int)ct->valuedouble : 0;
            cJSON_ReplaceItemInObjectCaseSensitive(active_batch, "countedTotal",
                                                   cJSON_CreateNumber(prev_ct + crossed_delta));
            batch_updated = true;
        }
        if (parsed->avg_confidence > 0.0) {
            cJSON_ReplaceItemInObjectCaseSensitive(active_batch, "avgConfidence",
                                                   cJSON_CreateNumber(parsed->avg_confidence));
        }
    }

    int64_t now_ms = cs_now_ms();
    int64_t prev_ms = get_last_persisted_ms_locked(s, user_id);
    bool should_persist = force_persist || (now_ms - prev_ms >= 5000);
    if (should_persist) {
        set_last_persisted_ms_locked(s, user_id, now_ms);
        cJSON *boxes_arr = cJSON_CreateArray();
        cJSON *snap = cJSON_CreateObject();
        if (boxes_arr && snap) {
            for (int i = 0; i < parsed->boxes_count; i++) {
                const cs_detected_box_t *b = &parsed->boxes[i];
                cJSON *jb = cJSON_CreateObject();
                if (!jb) continue;
                cJSON_AddNumberToObject(jb, "x", b->x);
                cJSON_AddNumberToObject(jb, "y", b->y);
                cJSON_AddNumberToObject(jb, "w", b->w);
                cJSON_AddNumberToObject(jb, "h", b->h);
                cJSON_AddNumberToObject(jb, "conf", b->conf);
                cJSON_AddStringToObject(jb, "label", b->label);
                if (b->has_track_id) cJSON_AddStringToObject(jb, "trackId", b->track_id);
                cJSON_AddBoolToObject(jb, "pastLine", b->past_line);
                cJSON_AddItemToArray(boxes_arr, jb);
            }
            char now_iso[40];
            cs_iso_utc_now(now_iso, sizeof(now_iso));
            int snap_id = cs_next_seq_locked(s, "snapshot");
            cJSON_AddNumberToObject(snap, "id", snap_id);
            cJSON_AddNumberToObject(snap, "userId", user_id);
            cJSON_AddItemToObject(snap, "batchId", active_bid > 0 ? cJSON_CreateNumber(active_bid) : cJSON_CreateNull());
            cJSON_AddNumberToObject(snap, "totalCount", parsed->total_count);
            cJSON_AddNumberToObject(snap, "avgConfidence", parsed->avg_confidence);
            cJSON_AddNumberToObject(snap, "inferenceMs", parsed->inference_ms);
            cJSON_AddNumberToObject(snap, "fps", parsed->fps);
            cJSON_AddStringToObject(snap, "source", source);
            cJSON_AddItemToObject(snap, "boxes", boxes_arr);
            cJSON_AddStringToObject(snap, "recordedAt", now_iso);

            cJSON *snaps = cJSON_GetObjectItemCaseSensitive(s->db, "detectionSnapshots");
            cJSON_AddItemToArray(snaps, snap);
            trim_json_array_tail(snaps, 500);
            *out_saved_snap = snap;
            *out_persisted = true;
            CS_LOGD("STORE", "Persisted snapshot id=%d user=%d total=%d src=%s",
                    snap_id, user_id, parsed->total_count, source);

            int target_cap = active_batch
                ? cs_jint(active_batch, "targetCount", cfg_cap)
                : cfg_cap;
            int eff_total = active_batch
                ? cs_jint(active_batch, "countedTotal", parsed->total_count)
                : parsed->total_count;
            cJSON *alerts = cJSON_GetObjectItemCaseSensitive(s->db, "alerts");

            if (eff_total > target_cap) {
                cJSON *a1 = cJSON_CreateObject();
                if (a1) {
                    cJSON_AddNumberToObject(a1, "id", cs_next_seq_locked(s, "alert"));
                    cJSON_AddNumberToObject(a1, "userId", user_id);
                    cJSON_AddStringToObject(a1, "severity", "critical");
                    cJSON_AddStringToObject(a1, "title", "Target Sesi DOC Terlampaui");
                    char msg[256];
                    snprintf(msg, sizeof(msg),
                             "Total hitungan mencapai %d ekor DOC (target %d ekor). Periksa arus prosotan.",
                             eff_total, target_cap);
                    cJSON_AddStringToObject(a1, "message", msg);
                    cJSON_AddBoolToObject(a1, "isRead", false);
                    cJSON_AddStringToObject(a1, "createdAt", now_iso);
                    cJSON_AddItemToArray(alerts, a1);
                    if (emit->alert_ws_count < 2) {
                        cJSON *ws_a = cJSON_CreateObject();
                        if (ws_a) {
                            cJSON_AddStringToObject(ws_a, "type", "alert:new");
                            cJSON_AddNumberToObject(ws_a, "userId", user_id);
                            cJSON_AddItemToObject(ws_a, "alert", cJSON_Duplicate(a1, true));
                            emit->alert_ws_json[emit->alert_ws_count++] = cJSON_PrintUnformatted(ws_a);
                            cJSON_Delete(ws_a);
                        }
                    }
                    CS_LOGW("ALERT", "Target exceeded user=%d eff_total=%d target=%d",
                            user_id, eff_total, target_cap);
                }
            } else if (parsed->total_count >= 10) {
                cJSON *a2 = cJSON_CreateObject();
                if (a2) {
                    cJSON_AddNumberToObject(a2, "id", cs_next_seq_locked(s, "alert"));
                    cJSON_AddNumberToObject(a2, "userId", user_id);
                    cJSON_AddStringToObject(a2, "severity", "warning");
                    cJSON_AddStringToObject(a2, "title", "Kepadatan Tinggi di Prosotan");
                    char msg[256];
                    snprintf(msg, sizeof(msg),
                             "Terdeteksi %d ekor sekaligus di jalur prosotan. Periksa kelancaran luncuran DOC.",
                             parsed->total_count);
                    cJSON_AddStringToObject(a2, "message", msg);
                    cJSON_AddBoolToObject(a2, "isRead", false);
                    cJSON_AddStringToObject(a2, "createdAt", now_iso);
                    cJSON_AddItemToArray(alerts, a2);
                    if (emit->alert_ws_count < 2) {
                        cJSON *ws_a = cJSON_CreateObject();
                        if (ws_a) {
                            cJSON_AddStringToObject(ws_a, "type", "alert:new");
                            cJSON_AddNumberToObject(ws_a, "userId", user_id);
                            cJSON_AddItemToObject(ws_a, "alert", cJSON_Duplicate(a2, true));
                            emit->alert_ws_json[emit->alert_ws_count++] = cJSON_PrintUnformatted(ws_a);
                            cJSON_Delete(ws_a);
                        }
                    }
                    CS_LOGW("ALERT", "High slide density user=%d totalCount=%d",
                            user_id, parsed->total_count);
                }
            }
            trim_json_array_tail(alerts, 200);
        } else {
            cJSON_Delete(boxes_arr);
            cJSON_Delete(snap);
            CS_LOGE("STORE", "Failed allocating snapshot JSON (OOM)");
        }
    }

    if (*out_persisted || batch_updated) {
        cs_save_db_locked(s);
    }

    cJSON *ws_msg = cJSON_CreateObject();
    if (ws_msg) {
        cJSON_AddStringToObject(ws_msg, "type", "detection:frame");
        cJSON_AddNumberToObject(ws_msg, "userId", user_id);
        cJSON_AddStringToObject(ws_msg, "source", source);
        cJSON_AddItemToObject(ws_msg, "frame",
                              cs_parsed_frame_to_json(parsed, parsed->image_base64 != NULL));
        emit->frame_ws_json = cJSON_PrintUnformatted(ws_msg);
        cJSON_Delete(ws_msg);
    }
}

int cs_store_save_snapshot_http(struct cs_store *store, const char *token, const cJSON *body,
                                cs_ws_hub_t *ws_hub, char **out_json, char **out_err) {
    pthread_mutex_lock(&store->lock);
    cJSON *u = cs_auth_user_locked(store, token, NULL, 0);
    if (!u) {
        pthread_mutex_unlock(&store->lock);
        *out_err = strdup("{\"error\":\"Autentikasi diperlukan\"}");
        return 401;
    }
    int uid = cs_jint(u, "id", 0);
    cJSON *cfg = cs_get_or_create_cam_cfg_locked(store, uid, NULL);
    double conf = cs_jdbl(cfg, "confidenceThreshold", 0.45);
    cJSON *jcf = cJSON_IsObject(body) ? cJSON_GetObjectItemCaseSensitive(body, "coordFormat") : NULL;
    cs_coord_format_t eff_fmt = (cJSON_IsString(jcf) && strcmp(jcf->valuestring, "topleft") == 0)
        ? CS_COORD_TOPLEFT
        : cs_parse_coord_format(cs_jstr(cfg, "coordFormat", "center"));

    cJSON *jsrc = cJSON_IsObject(body) ? cJSON_GetObjectItemCaseSensitive(body, "source") : NULL;
    const char *src = (cJSON_IsString(jsrc) && strcmp(jsrc->valuestring, "manual_snapshot") == 0)
        ? "manual_snapshot" : "recamera_ws";

    cs_parsed_frame_t parsed;
    if (!cs_parse_detection_json(body, conf, eff_fmt, &parsed)) {
        pthread_mutex_unlock(&store->lock);
        *out_err = strdup("{\"error\":\"Payload deteksi tidak valid\"}");
        return 400;
    }

    cJSON *saved = NULL;
    bool persisted = false;
    cs_ws_emit_batch_t emit;
    apply_detection_locked(store, uid, body, &parsed, src, true, &saved, &persisted, &emit);
    *out_json = saved ? cJSON_PrintUnformatted(saved) : strdup("{}");
    cs_free_parsed_frame(&parsed);
    pthread_mutex_unlock(&store->lock);

    emit_ws_batch(ws_hub, &emit);
    return 201;
}

int cs_store_ingest_detections_http(struct cs_store *store, const char *opt_token, const cJSON *body,
                                    cs_ws_hub_t *ws_hub, char **out_json, char **out_err) {
    pthread_mutex_lock(&store->lock);
    cJSON *u = (opt_token && opt_token[0]) ? cs_auth_user_locked(store, opt_token, NULL, 0) : NULL;
    if (!u) {
        cJSON *users = cJSON_GetObjectItemCaseSensitive(store->db, "users");
        u = cJSON_GetArrayItem(users, 0);
    }
    if (!u) {
        pthread_mutex_unlock(&store->lock);
        *out_err = strdup("{\"error\":\"Belum ada operator terdaftar\"}");
        return 400;
    }
    int uid = cs_jint(u, "id", 0);
    cJSON *cfg = cs_get_or_create_cam_cfg_locked(store, uid, NULL);
    double conf = cs_jdbl(cfg, "confidenceThreshold", 0.45);
    cJSON *jcf = cJSON_IsObject(body) ? cJSON_GetObjectItemCaseSensitive(body, "coordFormat") : NULL;
    cs_coord_format_t eff_fmt = (cJSON_IsString(jcf) && strcmp(jcf->valuestring, "topleft") == 0)
        ? CS_COORD_TOPLEFT
        : cs_parse_coord_format(cs_jstr(cfg, "coordFormat", "center"));
    cJSON *jfs = cJSON_IsObject(body) ? cJSON_GetObjectItemCaseSensitive(body, "forceSave") : NULL;
    bool force_persist = cJSON_IsTrue(jfs);

    cs_parsed_frame_t parsed;
    if (!cs_parse_detection_json(body, conf, eff_fmt, &parsed)) {
        pthread_mutex_unlock(&store->lock);
        *out_err = strdup("{\"error\":\"Payload deteksi tidak dikenali\"}");
        return 400;
    }

    cJSON *saved = NULL;
    bool persisted = false;
    cs_ws_emit_batch_t emit;
    apply_detection_locked(store, uid, body, &parsed, "recamera_http", force_persist,
                           &saved, &persisted, &emit);
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddBoolToObject(resp, "ok", true);
    cJSON_AddNumberToObject(resp, "totalCount", parsed.total_count);
    cJSON_AddNumberToObject(resp, "inZoneCount", parsed.in_zone_count);
    cJSON_AddNumberToObject(resp, "crossedDelta", parsed.crossed_delta);
    cJSON_AddBoolToObject(resp, "persisted", persisted);
    *out_json = cJSON_PrintUnformatted(resp);
    cJSON_Delete(resp);
    cs_free_parsed_frame(&parsed);
    pthread_mutex_unlock(&store->lock);

    emit_ws_batch(ws_hub, &emit);
    return 200;
}

int cs_store_get_tpu_targets(struct cs_store *store, cs_tpu_user_target_t *out_targets, int max_targets) {
    if (!store || !out_targets || max_targets <= 0) return 0;
    pthread_mutex_lock(&store->lock);
    cJSON *users = cJSON_GetObjectItemCaseSensitive(store->db, "users");
    int count = 0;
    cJSON *u = NULL;
    cJSON_ArrayForEach(u, users) {
        if (count >= max_targets) break;
        int uid = cs_jint(u, "id", 0);
        if (uid <= 0) continue;
        cJSON *cfg = cs_get_or_create_cam_cfg_locked(store, uid, NULL);
        cJSON *jct = cJSON_GetObjectItemCaseSensitive(cfg, "confidenceThreshold");
        cJSON *jlp = cJSON_GetObjectItemCaseSensitive(cfg, "linePosition");
        cJSON *jdir = cJSON_GetObjectItemCaseSensitive(cfg, "lineDirection");
        cJSON *jori = cJSON_GetObjectItemCaseSensitive(cfg, "lineOrientation");
        cJSON *jcf = cJSON_GetObjectItemCaseSensitive(cfg, "coordFormat");

        cs_tpu_user_target_t *t = &out_targets[count++];
        t->user_id = uid;
        double ct = (cJSON_IsNumber(jct) && isfinite(jct->valuedouble)) ? jct->valuedouble : 0.45;
        if (ct < 0.1) ct = 0.1;
        if (ct > 0.99) ct = 0.99;
        double lp = (cJSON_IsNumber(jlp) && isfinite(jlp->valuedouble)) ? jlp->valuedouble : 0.55;
        if (lp < 0.1) lp = 0.1;
        if (lp > 0.9) lp = 0.9;
        t->confidence_threshold = ct;
        t->line_position = lp;
        cs_line_orientation_t ori = cs_parse_orientation(cJSON_IsString(jori) ? jori->valuestring : NULL);
        t->line_direction = cs_parse_direction(cJSON_IsString(jdir) ? jdir->valuestring : NULL, ori);
        t->coord_format = cs_parse_coord_format(cJSON_IsString(jcf) ? jcf->valuestring : NULL);
    }
    pthread_mutex_unlock(&store->lock);
    return count;
}

void cs_store_publish_tpu_frame(struct cs_store *store, cs_ws_hub_t *ws_hub,
                                int user_id, cs_parsed_frame_t *frame, const char *source) {
    if (!store || !frame || user_id <= 0) return;
    pthread_mutex_lock(&store->lock);
    cJSON *saved = NULL;
    bool persisted = false;
    cs_ws_emit_batch_t emit;
    apply_detection_locked(store, user_id, NULL, frame, source ? source : "sg2002_tdl",
                           false, &saved, &persisted, &emit);
    pthread_mutex_unlock(&store->lock);
    emit_ws_batch(ws_hub, &emit);
}
