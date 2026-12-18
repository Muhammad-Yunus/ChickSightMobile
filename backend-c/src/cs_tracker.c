#include "cs_tracker.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static double clamp01(double v) {
    if (!isfinite(v)) return 0.0;
    if (v < 0.0) return 0.0;
    if (v > 1.0) return 1.0;
    return v;
}

static double round4(double v) {
    return floor(v * 10000.0 + 0.5) / 10000.0;
}

static double round1(double v) {
    return floor(v * 10.0 + 0.5) / 10.0;
}

static int safe_round_clamp(double v, int lo, int hi) {
    if (!isfinite(v)) return lo;
    if (v <= (double)lo) return lo;
    if (v >= (double)hi) return hi;
    return (int)llround(v);
}

static long long safe_llround(double v, long long defval) {
    if (!isfinite(v)) return defval;
    if (v < -1e15 || v > 1e15) return defval;
    return llround(v);
}

cs_coord_format_t cs_parse_coord_format(const char *wire) {
    if (wire && strcmp(wire, "topleft") == 0) return CS_COORD_TOPLEFT;
    return CS_COORD_CENTER;
}

const char *cs_coord_format_wire(cs_coord_format_t fmt) {
    return (fmt == CS_COORD_TOPLEFT) ? "topleft" : "center";
}

cs_line_orientation_t cs_parse_orientation(const char *wire) {
    if (wire && strcmp(wire, "vertical") == 0) return CS_ORIENT_VERTICAL;
    return CS_ORIENT_HORIZONTAL;
}

const char *cs_orientation_wire(cs_line_orientation_t orient) {
    return (orient == CS_ORIENT_VERTICAL) ? "vertical" : "horizontal";
}

cs_line_direction_t cs_parse_direction(const char *wire, cs_line_orientation_t fallback_orient) {
    if (wire) {
        if (strcmp(wire, "top_to_bottom") == 0) return CS_DIR_TOP_TO_BOTTOM;
        if (strcmp(wire, "bottom_to_top") == 0) return CS_DIR_BOTTOM_TO_TOP;
        if (strcmp(wire, "left_to_right") == 0) return CS_DIR_LEFT_TO_RIGHT;
        if (strcmp(wire, "right_to_left") == 0) return CS_DIR_RIGHT_TO_LEFT;
    }
    return (fallback_orient == CS_ORIENT_VERTICAL) ? CS_DIR_LEFT_TO_RIGHT : CS_DIR_TOP_TO_BOTTOM;
}

const char *cs_direction_wire(cs_line_direction_t dir) {
    switch (dir) {
        case CS_DIR_BOTTOM_TO_TOP: return "bottom_to_top";
        case CS_DIR_LEFT_TO_RIGHT: return "left_to_right";
        case CS_DIR_RIGHT_TO_LEFT: return "right_to_left";
        case CS_DIR_TOP_TO_BOTTOM:
        default: return "top_to_bottom";
    }
}

cs_line_orientation_t cs_orientation_for_direction(cs_line_direction_t dir) {
    if (dir == CS_DIR_LEFT_TO_RIGHT || dir == CS_DIR_RIGHT_TO_LEFT) {
        return CS_ORIENT_VERTICAL;
    }
    return CS_ORIENT_HORIZONTAL;
}

cs_counting_line_t cs_config_to_counting_line(double line_pos, cs_line_direction_t dir) {
    cs_counting_line_t line;
    double pos = isfinite(line_pos) ? line_pos : 0.55;
    if (pos < 0.1) pos = 0.1;
    if (pos > 0.9) pos = 0.9;
    pos = round4(pos);
    if (cs_orientation_for_direction(dir) == CS_ORIENT_VERTICAL) {
        line.x1 = pos; line.y1 = 0.0; line.x2 = pos; line.y2 = 1.0;
    } else {
        line.x1 = 0.0; line.y1 = pos; line.x2 = 1.0; line.y2 = pos;
    }
    return line;
}

static void get_line_normal(const cs_counting_line_t *line, cs_line_direction_t dir,
                            double *out_nx, double *out_ny) {
    double dx = line->x2 - line->x1;
    double dy = line->y2 - line->y1;
    double len = hypot(dx, dy);
    if (len < 1e-6) {
        *out_nx = 0.0;
        *out_ny = 1.0;
        return;
    }
    double nx = -dy / len;
    double ny = dx / len;
    double tx = 0.0, ty = 1.0;
    switch (dir) {
        case CS_DIR_BOTTOM_TO_TOP: tx = 0.0; ty = -1.0; break;
        case CS_DIR_LEFT_TO_RIGHT: tx = 1.0; ty = 0.0; break;
        case CS_DIR_RIGHT_TO_LEFT: tx = -1.0; ty = 0.0; break;
        case CS_DIR_TOP_TO_BOTTOM:
        default: tx = 0.0; ty = 1.0; break;
    }
    double dot = nx * tx + ny * ty;
    if (dot < -1e-6 || (fabs(dot) <= 1e-6 && (dx < -1e-6 || dy < -1e-6))) {
        nx = -nx;
        ny = -ny;
    }
    *out_nx = nx;
    *out_ny = ny;
}

double cs_signed_side_of_line(double px, double py, const cs_counting_line_t *line) {
    if (!line || !isfinite(px) || !isfinite(py) ||
        !isfinite(line->x1) || !isfinite(line->y1) ||
        !isfinite(line->x2) || !isfinite(line->y2)) {
        return 0.0;
    }
    double dx = line->x2 - line->x1;
    double dy = line->y2 - line->y1;
    double raw = dx * (py - line->y1) - dy * (px - line->x1);
    return (dx < -1e-6) ? -raw : raw;
}

double cs_signed_perp_distance(double px, double py, const cs_counting_line_t *line,
                               cs_line_direction_t dir) {
    if (!line || !isfinite(px) || !isfinite(py) ||
        !isfinite(line->x1) || !isfinite(line->y1) ||
        !isfinite(line->x2) || !isfinite(line->y2)) {
        return 0.0;
    }
    double nx = 0.0, ny = 0.0;
    get_line_normal(line, dir, &nx, &ny);
    return (px - line->x1) * nx + (py - line->y1) * ny;
}

bool cs_did_track_cross_line(double prev_x, double prev_y, double curr_x, double curr_y,
                             const cs_counting_line_t *line, cs_line_direction_t dir) {
    if (!line || !isfinite(prev_x) || !isfinite(prev_y) ||
        !isfinite(curr_x) || !isfinite(curr_y) ||
        !isfinite(line->x1) || !isfinite(line->y1) ||
        !isfinite(line->x2) || !isfinite(line->y2)) {
        return false;
    }
    double dx1 = curr_x - prev_x;
    double dy1 = curr_y - prev_y;
    double dx2 = line->x2 - line->x1;
    double dy2 = line->y2 - line->y1;
    if (fabs(dx2) < 1e-6 && fabs(dy2) < 1e-6) return false;
    double s1 = cs_signed_perp_distance(prev_x, prev_y, line, dir);
    double s2 = cs_signed_perp_distance(curr_x, curr_y, line, dir);
    if (s1 >= -1e-6 || s2 <= 1e-6) return false;
    double denom = dx1 * dy2 - dy1 * dx2;
    if (fabs(denom) < 1e-9) return false;
    double rx = line->x1 - prev_x;
    double ry = line->y1 - prev_y;
    double t = (rx * dy2 - ry * dx2) / denom;
    double u = (rx * dy1 - ry * dx1) / denom;
    return isfinite(t) && isfinite(u) &&
           t >= -0.001 && t <= 1.001 && u >= -0.05 && u <= 1.05;
}

static const cJSON *get_field2(const cJSON *primary, const cJSON *fallback, const char *key) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(primary, key);
    if (v) return v;
    return fallback ? cJSON_GetObjectItemCaseSensitive(fallback, key) : NULL;
}

static double json_num_or(const cJSON *item, double defval) {
    if (cJSON_IsNumber(item) && isfinite(item->valuedouble)) return item->valuedouble;
    return defval;
}

static void parse_lines(const cJSON *raw_lines, cs_parsed_frame_t *out) {
    out->lines_count = 0;
    if (!cJSON_IsArray(raw_lines)) return;
    int n = cJSON_GetArraySize(raw_lines);
    for (int i = 0; i < n && out->lines_count < CS_MAX_LINES; i++) {
        const cJSON *it = cJSON_GetArrayItem(raw_lines, i);
        if (cJSON_IsArray(it) && cJSON_GetArraySize(it) >= 4) {
            double x1 = clamp01(json_num_or(cJSON_GetArrayItem(it, 0), 0.0) * 0.01);
            double y1 = clamp01(json_num_or(cJSON_GetArrayItem(it, 1), 0.0) * 0.01);
            double x2 = clamp01(json_num_or(cJSON_GetArrayItem(it, 2), 0.0) * 0.01);
            double y2 = clamp01(json_num_or(cJSON_GetArrayItem(it, 3), 0.0) * 0.01);
            cs_counting_line_t *l = &out->lines[out->lines_count++];
            l->x1 = round4(x1); l->y1 = round4(y1); l->x2 = round4(x2); l->y2 = round4(y2);
        } else if (cJSON_IsObject(it)) {
            const cJSON *jx1 = cJSON_GetObjectItemCaseSensitive(it, "x1");
            const cJSON *jy1 = cJSON_GetObjectItemCaseSensitive(it, "y1");
            const cJSON *jx2 = cJSON_GetObjectItemCaseSensitive(it, "x2");
            const cJSON *jy2 = cJSON_GetObjectItemCaseSensitive(it, "y2");
            if (cJSON_IsNumber(jx1) && cJSON_IsNumber(jy1) &&
                cJSON_IsNumber(jx2) && cJSON_IsNumber(jy2)) {
                double rx1 = jx1->valuedouble, ry1 = jy1->valuedouble;
                double rx2 = jx2->valuedouble, ry2 = jy2->valuedouble;
                double scale = (rx1 > 1.05 || ry1 > 1.05 || rx2 > 1.05 || ry2 > 1.05) ? 0.01 : 1.0;
                cs_counting_line_t *l = &out->lines[out->lines_count++];
                l->x1 = round4(clamp01(rx1 * scale));
                l->y1 = round4(clamp01(ry1 * scale));
                l->x2 = round4(clamp01(rx2 * scale));
                l->y2 = round4(clamp01(ry2 * scale));
            }
        }
    }
}

static void parse_node_counts(const cJSON *data, const cJSON *root, cs_parsed_frame_t *out) {
    out->node_counts_len = 0;
    const cJSON *raw = get_field2(data, root, "counts");
    if (!raw) raw = get_field2(data, root, "count");
    if (!raw) return;
    if (cJSON_IsNumber(raw)) {
        out->node_counts[0] = safe_round_clamp(raw->valuedouble, 0, 10000000);
        out->node_counts_len = 1;
    } else if (cJSON_IsArray(raw)) {
        int n = cJSON_GetArraySize(raw);
        for (int i = 0; i < n && out->node_counts_len < CS_MAX_NODE_COUNTS; i++) {
            const cJSON *e = cJSON_GetArrayItem(raw, i);
            if (cJSON_IsNumber(e)) {
                out->node_counts[out->node_counts_len++] = safe_round_clamp(e->valuedouble, 0, 10000000);
            } else if (cJSON_IsArray(e)) {
                int sn = cJSON_GetArraySize(e);
                for (int j = 0; j < sn && out->node_counts_len < CS_MAX_NODE_COUNTS; j++) {
                    const cJSON *se = cJSON_GetArrayItem(e, j);
                    if (cJSON_IsNumber(se)) {
                        out->node_counts[out->node_counts_len++] = safe_round_clamp(se->valuedouble, 0, 10000000);
                    }
                }
            }
        }
    }
}

bool cs_parse_detection_json(const cJSON *root, double confidence_threshold,
                             cs_coord_format_t coord_format,
                             cs_parsed_frame_t *out_frame) {
    if (!root || !cJSON_IsObject(root) || !out_frame) return false;
    memset(out_frame, 0, sizeof(*out_frame));

    const cJSON *data = cJSON_GetObjectItemCaseSensitive(root, "data");
    if (!cJSON_IsObject(data)) data = root;

    double threshold = clamp01(confidence_threshold);
    const cJSON *res_arr = get_field2(data, root, "resolution");
    int fw = 640, fh = 480;
    if (cJSON_IsArray(res_arr) && cJSON_GetArraySize(res_arr) >= 2) {
        fw = safe_round_clamp(json_num_or(cJSON_GetArrayItem(res_arr, 0), 640.0), 1, 16384);
        fh = safe_round_clamp(json_num_or(cJSON_GetArrayItem(res_arr, 1), 480.0), 1, 16384);
    } else {
        const cJSON *jw = get_field2(data, root, "width");
        const cJSON *jh = get_field2(data, root, "height");
        if (cJSON_IsNumber(jw)) fw = safe_round_clamp(jw->valuedouble, 1, 16384);
        if (cJSON_IsNumber(jh)) fh = safe_round_clamp(jh->valuedouble, 1, 16384);
    }
    if (fw <= 0) fw = 640;
    if (fh <= 0) fh = 480;
    out_frame->frame_width = fw;
    out_frame->frame_height = fh;

    parse_lines(get_field2(data, root, "lines"), out_frame);
    parse_node_counts(data, root, out_frame);

    const cJSON *raw_list = NULL;
    cJSON *temp_unwrapped = NULL;
    const cJSON *cand = cJSON_GetObjectItemCaseSensitive(data, "boxes");
    if (cJSON_IsArray(cand) && cJSON_GetArraySize(cand) > 0) raw_list = cand;
    else if (cJSON_IsArray(cand = cJSON_GetObjectItemCaseSensitive(data, "detections")) && cJSON_GetArraySize(cand) > 0) raw_list = cand;
    else if (cJSON_IsArray(cand = cJSON_GetObjectItemCaseSensitive(data, "objects")) && cJSON_GetArraySize(cand) > 0) raw_list = cand;
    else if ((cJSON_IsArray(cand = cJSON_GetObjectItemCaseSensitive(data, "segments")) && cJSON_GetArraySize(cand) > 0) ||
             (cJSON_IsArray(cand = cJSON_GetObjectItemCaseSensitive(data, "keypoints")) && cJSON_GetArraySize(cand) > 0)) {
        temp_unwrapped = cJSON_CreateArray();
        if (temp_unwrapped) {
            int sn = cJSON_GetArraySize(cand);
            for (int i = 0; i < sn; i++) {
                const cJSON *entry = cJSON_GetArrayItem(cand, i);
                if (cJSON_IsArray(entry) && cJSON_GetArraySize(entry) > 0) {
                    const cJSON *box0 = cJSON_GetArrayItem(entry, 0);
                    if (box0) {
                        cJSON *dup = cJSON_Duplicate(box0, true);
                        if (dup) cJSON_AddItemToArray(temp_unwrapped, dup);
                    }
                }
            }
            raw_list = temp_unwrapped;
        }
    } else if (cJSON_IsArray(cand = cJSON_GetObjectItemCaseSensitive(root, "boxes"))) raw_list = cand;
    else if (cJSON_IsArray(cand = cJSON_GetObjectItemCaseSensitive(root, "detections"))) raw_list = cand;

    const cJSON *labels_arr = get_field2(data, root, "labels");
    const cJSON *tracks_arr = get_field2(data, root, "tracks");

    double inference_ms = 0.0;
    const cJSON *perf = get_field2(data, root, "perf");
    if (cJSON_IsArray(perf) && cJSON_GetArraySize(perf) >= 2) {
        double sum = 0.0;
        int pn = cJSON_GetArraySize(perf);
        for (int i = 0; i < pn; i++) sum += json_num_or(cJSON_GetArrayItem(perf, i), 0.0);
        inference_ms = round1(sum);
    } else {
        const cJSON *jm = get_field2(data, root, "inferenceMs");
        if (!cJSON_IsNumber(jm)) jm = get_field2(data, root, "inference_ms");
        if (cJSON_IsNumber(jm) && isfinite(jm->valuedouble)) inference_ms = jm->valuedouble;
    }

    double fps = json_num_or(get_field2(data, root, "fps"), 0.0);
    if (fps <= 0.0 && inference_ms > 0.0) {
        fps = round1(1000.0 / (inference_ms > 1.0 ? inference_ms : 1.0));
    }
    out_frame->inference_ms = inference_ms;
    out_frame->fps = fps;

    const cJSON *img = get_field2(data, root, "image");
    if (!cJSON_IsString(img)) img = get_field2(data, root, "frame");
    if (cJSON_IsString(img) && img->valuestring && strlen(img->valuestring) > 32) {
        const char *s = img->valuestring;
        if (strncmp(s, "data:image/", 11) == 0) {
            out_frame->image_base64 = strdup(s);
        } else {
            size_t len = strlen(s) + 32;
            out_frame->image_base64 = (char *)malloc(len);
            if (out_frame->image_base64) {
                snprintf(out_frame->image_base64, len, "data:image/jpeg;base64,%s", s);
            }
        }
    }
    out_frame->missing_image = (out_frame->image_base64 == NULL && res_arr != NULL);

    bool has_fraction_01 = false;
    bool has_score_gt_1 = false;
    int list_len = cJSON_IsArray(raw_list) ? cJSON_GetArraySize(raw_list) : 0;
    for (int i = 0; i < list_len; i++) {
        const cJSON *it = cJSON_GetArrayItem(raw_list, i);
        double sc = NAN;
        if (cJSON_IsArray(it) && cJSON_GetArraySize(it) >= 5) {
            sc = json_num_or(cJSON_GetArrayItem(it, 4), NAN);
        } else if (cJSON_IsObject(it)) {
            const cJSON *js = cJSON_GetObjectItemCaseSensitive(it, "conf");
            if (!js) js = cJSON_GetObjectItemCaseSensitive(it, "confidence");
            if (!js) js = cJSON_GetObjectItemCaseSensitive(it, "score");
            if (cJSON_IsNumber(js)) sc = js->valuedouble;
        }
        if (isfinite(sc)) {
            if (sc > 0.0 && sc < 1.0) has_fraction_01 = true;
            if (sc > 1.0) has_score_gt_1 = true;
        }
    }
    bool is_percent_scale = !has_fraction_01 && (has_score_gt_1 || res_arr != NULL);

    const cs_counting_line_t *primary_line = out_frame->lines_count > 0 ? &out_frame->lines[0] : NULL;
    double conf_sum = 0.0;
    int in_zone = 0;

    for (int i = 0; i < list_len && out_frame->boxes_count < CS_MAX_BOXES; i++) {
        const cJSON *it = cJSON_GetArrayItem(raw_list, i);
        double rx = 0.0, ry = 0.0, rw = 0.0, rh = 0.0, conf = 1.0;
        bool has_explicit_conf = true;
        char label[33] = "DOC";
        bool has_tid = false;
        char tid[64] = {0};

        if (cJSON_IsArray(it) && cJSON_GetArraySize(it) >= 5) {
            rx = json_num_or(cJSON_GetArrayItem(it, 0), NAN);
            ry = json_num_or(cJSON_GetArrayItem(it, 1), NAN);
            rw = json_num_or(cJSON_GetArrayItem(it, 2), NAN);
            rh = json_num_or(cJSON_GetArrayItem(it, 3), NAN);
            conf = json_num_or(cJSON_GetArrayItem(it, 4), NAN);
            const cJSON *la = cJSON_IsArray(labels_arr) ? cJSON_GetArrayItem(labels_arr, i) : NULL;
            if (cJSON_IsString(la) && la->valuestring && la->valuestring[0]) {
                cs_strlcpy(label, la->valuestring, sizeof(label));
            } else if (cJSON_GetArraySize(it) > 5) {
                const cJSON *cls = cJSON_GetArrayItem(it, 5);
                if (cJSON_IsString(cls) && cls->valuestring) cs_strlcpy(label, cls->valuestring, sizeof(label));
                else if (cJSON_IsNumber(cls) && isfinite(cls->valuedouble)) {
                    snprintf(label, sizeof(label), "DOC-%d", safe_round_clamp(cls->valuedouble, -10000, 10000));
                }
            }
            const cJSON *tr = cJSON_IsArray(tracks_arr) ? cJSON_GetArrayItem(tracks_arr, i) : NULL;
            if (cJSON_IsString(tr) && tr->valuestring) {
                has_tid = true; cs_strlcpy(tid, tr->valuestring, sizeof(tid));
            } else if (cJSON_IsNumber(tr) && isfinite(tr->valuedouble)) {
                has_tid = true; snprintf(tid, sizeof(tid), "%lld", safe_llround(tr->valuedouble, 0));
            }
        } else if (cJSON_IsObject(it)) {
            const cJSON *jx = cJSON_GetObjectItemCaseSensitive(it, "x");
            if (!cJSON_IsNumber(jx)) jx = cJSON_GetObjectItemCaseSensitive(it, "cx");
            if (!cJSON_IsNumber(jx)) jx = cJSON_GetObjectItemCaseSensitive(it, "left");
            const cJSON *jy = cJSON_GetObjectItemCaseSensitive(it, "y");
            if (!cJSON_IsNumber(jy)) jy = cJSON_GetObjectItemCaseSensitive(it, "cy");
            if (!cJSON_IsNumber(jy)) jy = cJSON_GetObjectItemCaseSensitive(it, "top");
            const cJSON *jw = cJSON_GetObjectItemCaseSensitive(it, "w");
            if (!cJSON_IsNumber(jw)) jw = cJSON_GetObjectItemCaseSensitive(it, "width");
            const cJSON *jh = cJSON_GetObjectItemCaseSensitive(it, "h");
            if (!cJSON_IsNumber(jh)) jh = cJSON_GetObjectItemCaseSensitive(it, "height");
            rx = json_num_or(jx, 0.0);
            ry = json_num_or(jy, 0.0);
            rw = json_num_or(jw, 0.0);
            rh = json_num_or(jh, 0.0);
            const cJSON *js = cJSON_GetObjectItemCaseSensitive(it, "conf");
            if (!js) js = cJSON_GetObjectItemCaseSensitive(it, "confidence");
            if (!js) js = cJSON_GetObjectItemCaseSensitive(it, "score");
            if (cJSON_IsNumber(js)) {
                conf = js->valuedouble;
            } else if (js) {
                conf = NAN;
            } else {
                has_explicit_conf = false;
                conf = 1.0;
            }
            const cJSON *jl = cJSON_GetObjectItemCaseSensitive(it, "label");
            if (!cJSON_IsString(jl)) jl = cJSON_GetObjectItemCaseSensitive(it, "class");
            if (cJSON_IsString(jl) && jl->valuestring && jl->valuestring[0]) {
                cs_strlcpy(label, jl->valuestring, sizeof(label));
            } else if (cJSON_IsArray(labels_arr)) {
                const cJSON *la = cJSON_GetArrayItem(labels_arr, i);
                if (cJSON_IsString(la) && la->valuestring && la->valuestring[0]) {
                    cs_strlcpy(label, la->valuestring, sizeof(label));
                }
            }
            const cJSON *jt = cJSON_GetObjectItemCaseSensitive(it, "trackId");
            if (cJSON_IsString(jt) && jt->valuestring) {
                has_tid = true; cs_strlcpy(tid, jt->valuestring, sizeof(tid));
            } else if (cJSON_IsNumber(jt) && isfinite(jt->valuedouble)) {
                has_tid = true; snprintf(tid, sizeof(tid), "%lld", safe_llround(jt->valuedouble, 0));
            } else if (cJSON_IsArray(tracks_arr)) {
                const cJSON *tr = cJSON_GetArrayItem(tracks_arr, i);
                if (cJSON_IsString(tr) && tr->valuestring) {
                    has_tid = true; cs_strlcpy(tid, tr->valuestring, sizeof(tid));
                } else if (cJSON_IsNumber(tr) && isfinite(tr->valuedouble)) {
                    has_tid = true; snprintf(tid, sizeof(tid), "%lld", safe_llround(tr->valuedouble, 0));
                }
            }
        } else {
            continue;
        }

        if (!isfinite(rx) || !isfinite(ry) || !isfinite(rw) || !isfinite(rh) || !isfinite(conf)) continue;
        if (has_explicit_conf && ((conf > 1.0 && conf <= 100.0) || (is_percent_scale && conf >= 0.0 && conf <= 100.0))) {
            conf /= 100.0;
        }
        if (conf < threshold) continue;

        bool is_pixel = (rx > 1.5 || ry > 1.5 || rw > 1.5 || rh > 1.5);
        double nx = is_pixel ? rx / (double)fw : rx;
        double ny = is_pixel ? ry / (double)fh : ry;
        double nw = clamp01(is_pixel ? rw / (double)fw : rw);
        double nh = clamp01(is_pixel ? rh / (double)fh : rh);

        double cx, cy, tlx, tly;
        if (coord_format == CS_COORD_CENTER) {
            cx = clamp01(nx); cy = clamp01(ny);
            tlx = clamp01(cx - nw / 2.0);
            tly = clamp01(cy - nh / 2.0);
        } else {
            tlx = clamp01(nx); tly = clamp01(ny);
            cx = clamp01(tlx + nw / 2.0);
            cy = clamp01(tly + nh / 2.0);
        }

        bool past_line = primary_line && cs_signed_side_of_line(cx, cy, primary_line) >= 0.0;
        if (past_line) in_zone++;
        conf_sum += conf;

        cs_detected_box_t *b = &out_frame->boxes[out_frame->boxes_count++];
        b->x = round4(tlx);
        b->y = round4(tly);
        b->w = round4(nw);
        b->h = round4(nh);
        b->conf = round4(conf);
        cs_strlcpy(b->label, label, sizeof(b->label));
        b->has_track_id = has_tid;
        cs_strlcpy(b->track_id, tid, sizeof(b->track_id));
        b->past_line = past_line;
    }

    out_frame->total_count = out_frame->boxes_count;
    out_frame->avg_confidence = out_frame->total_count > 0
        ? round1((conf_sum / out_frame->total_count) * 100.0) : 0.0;
    out_frame->in_zone_count = in_zone;
    cs_iso_utc_now(out_frame->timestamp, sizeof(out_frame->timestamp));
    cJSON_Delete(temp_unwrapped);
    return true;
}

void cs_finalize_native_boxes(cs_parsed_frame_t *frame, const cs_counting_line_t *line) {
    if (!frame) return;
    if (line) {
        frame->lines[0] = *line;
        frame->lines_count = 1;
    }
    double conf_sum = 0.0;
    int in_zone = 0;
    for (int i = 0; i < frame->boxes_count; i++) {
        cs_detected_box_t *b = &frame->boxes[i];
        b->x = round4(clamp01(b->x));
        b->y = round4(clamp01(b->y));
        b->w = round4(clamp01(b->w));
        b->h = round4(clamp01(b->h));
        b->conf = round4(clamp01(b->conf));
        double cx = b->x + b->w * 0.5;
        double cy = b->y + b->h * 0.5;
        b->past_line = line && cs_signed_side_of_line(cx, cy, line) >= 0.0;
        if (b->past_line) in_zone++;
        conf_sum += b->conf;
    }
    frame->total_count = frame->boxes_count;
    frame->in_zone_count = in_zone;
    frame->avg_confidence = frame->total_count > 0
        ? round1((conf_sum / frame->total_count) * 100.0) : 0.0;
    if (frame->timestamp[0] == '\0') {
        cs_iso_utc_now(frame->timestamp, sizeof(frame->timestamp));
    }
}

cJSON *cs_parsed_frame_to_json(const cs_parsed_frame_t *frame, bool include_image) {
    if (!frame) return NULL;
    cJSON *obj = cJSON_CreateObject();
    if (!obj) return NULL;
    cJSON *boxes = cJSON_AddArrayToObject(obj, "boxes");
    if (!boxes) { cJSON_Delete(obj); return NULL; }
    for (int i = 0; i < frame->boxes_count; i++) {
        const cs_detected_box_t *b = &frame->boxes[i];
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
        cJSON_AddItemToArray(boxes, jb);
    }
    cJSON *lines = cJSON_AddArrayToObject(obj, "lines");
    if (lines) {
        for (int i = 0; i < frame->lines_count; i++) {
            cJSON *jl = cJSON_CreateObject();
            if (!jl) continue;
            cJSON_AddNumberToObject(jl, "x1", frame->lines[i].x1);
            cJSON_AddNumberToObject(jl, "y1", frame->lines[i].y1);
            cJSON_AddNumberToObject(jl, "x2", frame->lines[i].x2);
            cJSON_AddNumberToObject(jl, "y2", frame->lines[i].y2);
            cJSON_AddItemToArray(lines, jl);
        }
    }
    if (frame->node_counts_len > 0) {
        cJSON *nc = cJSON_AddArrayToObject(obj, "nodeCounts");
        if (nc) {
            for (int i = 0; i < frame->node_counts_len; i++) {
                cJSON_AddItemToArray(nc, cJSON_CreateNumber(frame->node_counts[i]));
            }
        }
    } else {
        cJSON_AddNullToObject(obj, "nodeCounts");
    }
    cJSON_AddNumberToObject(obj, "totalCount", frame->total_count);
    cJSON_AddNumberToObject(obj, "inZoneCount", frame->in_zone_count);
    cJSON_AddNumberToObject(obj, "crossedDelta", frame->crossed_delta);
    cJSON_AddNumberToObject(obj, "avgConfidence", frame->avg_confidence);
    cJSON_AddNumberToObject(obj, "inferenceMs", frame->inference_ms);
    cJSON_AddNumberToObject(obj, "fps", frame->fps);
    if (include_image && frame->image_base64) {
        cJSON_AddStringToObject(obj, "imageBase64", frame->image_base64);
    }
    cJSON_AddBoolToObject(obj, "missingImage", frame->missing_image);
    cJSON_AddNumberToObject(obj, "frameWidth", frame->frame_width);
    cJSON_AddNumberToObject(obj, "frameHeight", frame->frame_height);
    cJSON_AddStringToObject(obj, "timestamp", frame->timestamp);
    return obj;
}

void cs_free_parsed_frame(cs_parsed_frame_t *frame) {
    if (!frame) return;
    free(frame->image_base64);
    frame->image_base64 = NULL;
}
