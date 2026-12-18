#include "cs_yolo_post.h"
#include "cJSON.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CS_YOLO_MAX_CANDIDATES 512

typedef struct {
    float x1, y1, x2, y2;
    float score;
    int class_id;
} cs_cand_box_t;

static float clampf_val(float v, float lo, float hi) {
    if (!isfinite(v)) return lo;
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static uint8_t clamp_u8(int v) {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return (uint8_t)v;
}

static float bf16_to_f32(uint16_t b) {
    uint32_t u = ((uint32_t)b) << 16;
    float f = 0.0f;
    memcpy(&f, &u, sizeof(f));
    return isfinite(f) ? f : 0.0f;
}

static uint16_t f32_to_bf16(float f) {
    uint32_t u = 0;
    memcpy(&u, &f, sizeof(u));
    return (uint16_t)(u >> 16);
}

static float read_tensor_elem(const cs_yolo_tensor_view_t *t, size_t idx) {
    if (!t || !t->data) return 0.0f;
    float scale = (fabsf(t->qscale) > 1e-12f) ? t->qscale : 1.0f;
    switch (t->fmt) {
        case CS_TENSOR_FP32:
            return ((const float *)t->data)[idx];
        case CS_TENSOR_BF16:
            return bf16_to_f32(((const uint16_t *)t->data)[idx]);
        case CS_TENSOR_INT8:
            return ((float)((const int8_t *)t->data)[idx] - (float)t->zero_point) / scale;
        case CS_TENSOR_UINT8:
            return ((float)((const uint8_t *)t->data)[idx] - (float)t->zero_point) / scale;
        default:
            return 0.0f;
    }
}

static float safe_sigmoid(float x) {
    if (!isfinite(x)) return 0.0f;
    if (x > 40.0f) return 1.0f;
    if (x < -40.0f) return 0.0f;
    return 1.0f / (1.0f + expf(-x));
}

static void write_quant_pixel(cs_tensor_fmt_t fmt, float qscale, int32_t zero_point,
                              void *dst_buf, size_t idx, uint8_t pix_u8) {
    switch (fmt) {
        case CS_TENSOR_UINT8:
            ((uint8_t *)dst_buf)[idx] = pix_u8;
            break;
        case CS_TENSOR_INT8: {
            float scale = (isfinite(qscale) && fabsf(qscale) > 1e-12f && fabsf(qscale) < 1e6f) ? qscale : 1.0f;
            float norm = (float)pix_u8 / 255.0f;
            int q = (int)lrintf(norm * scale) + (int)zero_point;
            if (q < -128) q = -128;
            if (q > 127) q = 127;
            ((int8_t *)dst_buf)[idx] = (int8_t)q;
            break;
        }
        case CS_TENSOR_FP32:
            ((float *)dst_buf)[idx] = (float)pix_u8 / 255.0f;
            break;
        case CS_TENSOR_BF16:
            ((uint16_t *)dst_buf)[idx] = f32_to_bf16((float)pix_u8 / 255.0f);
            break;
    }
}

static char *read_small_json_file(const char *path) {
    if (!path || !path[0]) return NULL;
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return NULL; }
    long sz = ftell(fp);
    if (sz <= 0 || sz > 262144) { fclose(fp); return NULL; }
    rewind(fp);
    char *raw = (char *)malloc((size_t)sz + 1);
    if (!raw) { fclose(fp); return NULL; }
    size_t rd = fread(raw, 1, (size_t)sz, fp);
    fclose(fp);
    raw[rd] = '\0';
    return raw;
}

void cs_yolo_parse_model_meta(const cs_config_t *cfg, cs_model_meta_t *out_meta) {
    if (!out_meta) return;
    memset(out_meta, 0, sizeof(*out_meta));
    out_meta->input_w = 640;
    out_meta->input_h = 640;
    out_meta->default_tscore = 0.0;
    out_meta->default_tiou = 0.45;
    if (!cfg) return;

    char *raw = NULL;
    if (cfg->model_config_json[0]) {
        const char *s = cfg->model_config_json;
        if (s[0] == '{') {
            raw = strdup(s);
        } else {
            raw = read_small_json_file(s);
        }
    }
    if (!raw && cfg->model_path[0]) {
        char jp[520];
        cs_strlcpy(jp, cfg->model_path, sizeof(jp));
        char *slash = strrchr(jp, '/');
        char *dot = strrchr(jp, '.');
        if (dot && (!slash || dot > slash) && (size_t)(dot - jp) + 6 < sizeof(jp)) {
            strcpy(dot, ".json");
        } else if (strlen(jp) + 6 < sizeof(jp)) {
            strcat(jp, ".json");
        } else {
            jp[0] = '\0';
        }
        if (jp[0]) raw = read_small_json_file(jp);
    }
    if (!raw) return;

    cJSON *root = cJSON_Parse(raw);
    free(raw);
    if (!root || !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return;
    }

    cJSON *ts = cJSON_GetObjectItemCaseSensitive(root, "tscore");
    if (!cJSON_IsNumber(ts)) ts = cJSON_GetObjectItemCaseSensitive(root, "threshold");
    if (cJSON_IsNumber(ts) && ts->valuedouble > 0.0 && ts->valuedouble < 1.0) {
        out_meta->default_tscore = ts->valuedouble;
    }
    cJSON *tiou = cJSON_GetObjectItemCaseSensitive(root, "tiou");
    if (cJSON_IsNumber(tiou) && tiou->valuedouble >= 0.1 && tiou->valuedouble <= 0.95) {
        out_meta->default_tiou = tiou->valuedouble;
    }
    cJSON *iw = cJSON_GetObjectItemCaseSensitive(root, "input_width");
    cJSON *ih = cJSON_GetObjectItemCaseSensitive(root, "input_height");
    if (cJSON_IsNumber(iw) && iw->valueint >= 64 && iw->valueint <= 2048) out_meta->input_w = iw->valueint;
    if (cJSON_IsNumber(ih) && ih->valueint >= 64 && ih->valueint <= 2048) out_meta->input_h = ih->valueint;
    cJSON *isz = cJSON_GetObjectItemCaseSensitive(root, "input_size");
    if (cJSON_IsArray(isz) && cJSON_GetArraySize(isz) >= 2) {
        cJSON *w0 = cJSON_GetArrayItem(isz, 0);
        cJSON *h0 = cJSON_GetArrayItem(isz, 1);
        if (cJSON_IsNumber(w0) && cJSON_IsNumber(h0) && w0->valueint >= 64 && h0->valueint >= 64) {
            out_meta->input_w = w0->valueint;
            out_meta->input_h = h0->valueint;
        }
    }
    cJSON *alg = cJSON_GetObjectItemCaseSensitive(root, "algorithm");
    if (cJSON_IsString(alg) && alg->valuestring) {
        cs_strlcpy(out_meta->algorithm, alg->valuestring, sizeof(out_meta->algorithm));
    }
    cJSON_Delete(root);
}

static void fetch_rgb_pixel(const cs_raw_image_t *img, int sx, int sy,
                            uint8_t *r, uint8_t *g, uint8_t *b) {
    if (sx < 0) sx = 0;
    if (sy < 0) sy = 0;
    if (sx >= img->width) sx = img->width - 1;
    if (sy >= img->height) sy = img->height - 1;

    switch (img->fmt) {
        case CS_PIX_RGB888: {
            uint32_t stride = img->strides[0] ? img->strides[0] : (uint32_t)(img->width * 3);
            const uint8_t *row = img->planes[0] + (size_t)sy * stride + (size_t)sx * 3;
            *r = row[0]; *g = row[1]; *b = row[2];
            break;
        }
        case CS_PIX_BGR888: {
            uint32_t stride = img->strides[0] ? img->strides[0] : (uint32_t)(img->width * 3);
            const uint8_t *row = img->planes[0] + (size_t)sy * stride + (size_t)sx * 3;
            *b = row[0]; *g = row[1]; *r = row[2];
            break;
        }
        case CS_PIX_RGB888_PLANAR: {
            uint32_t s0 = img->strides[0] ? img->strides[0] : (uint32_t)img->width;
            uint32_t s1 = img->strides[1] ? img->strides[1] : s0;
            uint32_t s2 = img->strides[2] ? img->strides[2] : s0;
            *r = img->planes[0][(size_t)sy * s0 + (size_t)sx];
            *g = img->planes[1][(size_t)sy * s1 + (size_t)sx];
            *b = img->planes[2][(size_t)sy * s2 + (size_t)sx];
            break;
        }
        case CS_PIX_BGR888_PLANAR: {
            uint32_t s0 = img->strides[0] ? img->strides[0] : (uint32_t)img->width;
            uint32_t s1 = img->strides[1] ? img->strides[1] : s0;
            uint32_t s2 = img->strides[2] ? img->strides[2] : s0;
            *b = img->planes[0][(size_t)sy * s0 + (size_t)sx];
            *g = img->planes[1][(size_t)sy * s1 + (size_t)sx];
            *r = img->planes[2][(size_t)sy * s2 + (size_t)sx];
            break;
        }
        case CS_PIX_NV21:
        case CS_PIX_NV12: {
            uint32_t sy_stride = img->strides[0] ? img->strides[0] : (uint32_t)img->width;
            uint32_t suv_stride = img->strides[1] ? img->strides[1] : sy_stride;
            int y = (int)img->planes[0][(size_t)sy * sy_stride + (size_t)sx];
            const uint8_t *uv = img->planes[1] + (size_t)(sy >> 1) * suv_stride + (size_t)((sx >> 1) * 2);
            int u = (img->fmt == CS_PIX_NV12) ? (int)uv[0] - 128 : (int)uv[1] - 128;
            int v = (img->fmt == CS_PIX_NV12) ? (int)uv[1] - 128 : (int)uv[0] - 128;
            int c = y - 16;
            if (c < 0) c = 0;
            *r = clamp_u8((298 * c + 409 * v + 128) >> 8);
            *g = clamp_u8((298 * c - 100 * u - 208 * v + 128) >> 8);
            *b = clamp_u8((298 * c + 516 * u + 128) >> 8);
            break;
        }
        case CS_PIX_YUV420P: {
            uint32_t sy_stride = img->strides[0] ? img->strides[0] : (uint32_t)img->width;
            uint32_t su_stride = img->strides[1] ? img->strides[1] : (sy_stride >> 1);
            uint32_t sv_stride = img->strides[2] ? img->strides[2] : (sy_stride >> 1);
            int y = (int)img->planes[0][(size_t)sy * sy_stride + (size_t)sx];
            int u = (int)img->planes[1][(size_t)(sy >> 1) * su_stride + (size_t)(sx >> 1)] - 128;
            int v = (int)img->planes[2][(size_t)(sy >> 1) * sv_stride + (size_t)(sx >> 1)] - 128;
            int c = y - 16;
            if (c < 0) c = 0;
            *r = clamp_u8((298 * c + 409 * v + 128) >> 8);
            *g = clamp_u8((298 * c - 100 * u - 208 * v + 128) >> 8);
            *b = clamp_u8((298 * c + 516 * u + 128) >> 8);
            break;
        }
    }
}

bool cs_yolo_preprocess_image(const cs_raw_image_t *img,
                              int net_w, int net_h,
                              bool is_nhwc, bool is_bgr,
                              cs_tensor_fmt_t dst_fmt,
                              float qscale, int32_t zero_point,
                              void *dst_buf, size_t dst_bytes,
                              cs_letterbox_t *out_lb) {
    if (!img || !dst_buf || !img->planes[0] || img->width <= 0 || img->height <= 0 ||
        net_w <= 0 || net_h <= 0 || net_w > 2048 || net_h > 2048) {
        return false;
    }
    if ((img->fmt == CS_PIX_NV21 || img->fmt == CS_PIX_NV12) && !img->planes[1]) return false;
    if ((img->fmt == CS_PIX_RGB888_PLANAR || img->fmt == CS_PIX_BGR888_PLANAR ||
         img->fmt == CS_PIX_YUV420P) && (!img->planes[1] || !img->planes[2])) {
        return false;
    }

    size_t elem_sz = 1;
    if (dst_fmt == CS_TENSOR_FP32) elem_sz = 4;
    else if (dst_fmt == CS_TENSOR_BF16) elem_sz = 2;
    size_t plane_sz = (size_t)net_w * (size_t)net_h;
    if (dst_bytes < plane_sz * 3 * elem_sz) return false;

    float sx_ratio = (float)net_w / (float)img->width;
    float sy_ratio = (float)net_h / (float)img->height;
    float scale = sx_ratio < sy_ratio ? sx_ratio : sy_ratio;
    int new_w = (int)floorf((float)img->width * scale + 0.5f);
    int new_h = (int)floorf((float)img->height * scale + 0.5f);
    if (new_w < 1) new_w = 1;
    if (new_h < 1) new_h = 1;
    if (new_w > net_w) new_w = net_w;
    if (new_h > net_h) new_h = net_h;
    int pad_x = (net_w - new_w) / 2;
    int pad_y = (net_h - new_h) / 2;

    if (out_lb) {
        out_lb->scale = scale;
        out_lb->pad_x = (float)pad_x;
        out_lb->pad_y = (float)pad_y;
        out_lb->net_w = net_w;
        out_lb->net_h = net_h;
        out_lb->src_w = img->width;
        out_lb->src_h = img->height;
    }

    int sx_lut[2048];
    for (int dx = 0; dx < new_w; dx++) {
        int sx = (int)(((float)dx + 0.5f) / scale);
        if (sx < 0) sx = 0;
        if (sx >= img->width) sx = img->width - 1;
        sx_lut[dx] = sx;
    }

    for (int dy = 0; dy < net_h; dy++) {
        bool in_y = (dy >= pad_y && dy < pad_y + new_h);
        size_t row_base = (size_t)dy * (size_t)net_w;
        if (!in_y) {
            for (int dx = 0; dx < net_w; dx++) {
                size_t p_idx = row_base + (size_t)dx;
                if (is_nhwc) {
                    size_t base = p_idx * 3;
                    write_quant_pixel(dst_fmt, qscale, zero_point, dst_buf, base + 0, 114);
                    write_quant_pixel(dst_fmt, qscale, zero_point, dst_buf, base + 1, 114);
                    write_quant_pixel(dst_fmt, qscale, zero_point, dst_buf, base + 2, 114);
                } else {
                    write_quant_pixel(dst_fmt, qscale, zero_point, dst_buf, p_idx, 114);
                    write_quant_pixel(dst_fmt, qscale, zero_point, dst_buf, plane_sz + p_idx, 114);
                    write_quant_pixel(dst_fmt, qscale, zero_point, dst_buf, plane_sz * 2 + p_idx, 114);
                }
            }
            continue;
        }

        int sy = (int)(((float)(dy - pad_y) + 0.5f) / scale);
        if (sy < 0) sy = 0;
        if (sy >= img->height) sy = img->height - 1;

        for (int dx = 0; dx < pad_x; dx++) {
            size_t p_idx = row_base + (size_t)dx;
            if (is_nhwc) {
                size_t base = p_idx * 3;
                write_quant_pixel(dst_fmt, qscale, zero_point, dst_buf, base + 0, 114);
                write_quant_pixel(dst_fmt, qscale, zero_point, dst_buf, base + 1, 114);
                write_quant_pixel(dst_fmt, qscale, zero_point, dst_buf, base + 2, 114);
            } else {
                write_quant_pixel(dst_fmt, qscale, zero_point, dst_buf, p_idx, 114);
                write_quant_pixel(dst_fmt, qscale, zero_point, dst_buf, plane_sz + p_idx, 114);
                write_quant_pixel(dst_fmt, qscale, zero_point, dst_buf, plane_sz * 2 + p_idx, 114);
            }
        }
        for (int dx = 0; dx < new_w; dx++) {
            uint8_t r = 114, g = 114, b = 114;
            fetch_rgb_pixel(img, sx_lut[dx], sy, &r, &g, &b);
            uint8_t c0 = is_bgr ? b : r;
            uint8_t c1 = g;
            uint8_t c2 = is_bgr ? r : b;
            size_t p_idx = row_base + (size_t)(pad_x + dx);
            if (is_nhwc) {
                size_t base = p_idx * 3;
                write_quant_pixel(dst_fmt, qscale, zero_point, dst_buf, base + 0, c0);
                write_quant_pixel(dst_fmt, qscale, zero_point, dst_buf, base + 1, c1);
                write_quant_pixel(dst_fmt, qscale, zero_point, dst_buf, base + 2, c2);
            } else {
                write_quant_pixel(dst_fmt, qscale, zero_point, dst_buf, p_idx, c0);
                write_quant_pixel(dst_fmt, qscale, zero_point, dst_buf, plane_sz + p_idx, c1);
                write_quant_pixel(dst_fmt, qscale, zero_point, dst_buf, plane_sz * 2 + p_idx, c2);
            }
        }
        for (int dx = pad_x + new_w; dx < net_w; dx++) {
            size_t p_idx = row_base + (size_t)dx;
            if (is_nhwc) {
                size_t base = p_idx * 3;
                write_quant_pixel(dst_fmt, qscale, zero_point, dst_buf, base + 0, 114);
                write_quant_pixel(dst_fmt, qscale, zero_point, dst_buf, base + 1, 114);
                write_quant_pixel(dst_fmt, qscale, zero_point, dst_buf, base + 2, 114);
            } else {
                write_quant_pixel(dst_fmt, qscale, zero_point, dst_buf, p_idx, 114);
                write_quant_pixel(dst_fmt, qscale, zero_point, dst_buf, plane_sz + p_idx, 114);
                write_quant_pixel(dst_fmt, qscale, zero_point, dst_buf, plane_sz * 2 + p_idx, 114);
            }
        }
    }
    return true;
}

static int cmp_cand_desc(const void *a, const void *b) {
    const cs_cand_box_t *ca = (const cs_cand_box_t *)a;
    const cs_cand_box_t *cb = (const cs_cand_box_t *)b;
    if (cb->score > ca->score) return 1;
    if (cb->score < ca->score) return -1;
    return 0;
}

static float cand_iou(const cs_cand_box_t *a, const cs_cand_box_t *b) {
    float ix1 = a->x1 > b->x1 ? a->x1 : b->x1;
    float iy1 = a->y1 > b->y1 ? a->y1 : b->y1;
    float ix2 = a->x2 < b->x2 ? a->x2 : b->x2;
    float iy2 = a->y2 < b->y2 ? a->y2 : b->y2;
    float iw = ix2 - ix1;
    float ih = iy2 - iy1;
    if (iw <= 0.0f || ih <= 0.0f) return 0.0f;
    float inter = iw * ih;
    float area_a = (a->x2 - a->x1) * (a->y2 - a->y1);
    float area_b = (b->x2 - b->x1) * (b->y2 - b->y1);
    float u = area_a + area_b - inter;
    return u > 1e-6f ? (inter / u) : 0.0f;
}

static void push_cand(cs_cand_box_t *cands, int *cnt, float x1, float y1,
                      float x2, float y2, float score, int cls_id) {
    if (*cnt >= CS_YOLO_MAX_CANDIDATES) return;
    if (!isfinite(x1) || !isfinite(y1) || !isfinite(x2) || !isfinite(y2) || !isfinite(score)) return;
    if (x2 <= x1 || y2 <= y1) return;
    cands[*cnt].x1 = x1;
    cands[*cnt].y1 = y1;
    cands[*cnt].x2 = x2;
    cands[*cnt].y2 = y2;
    cands[*cnt].score = score;
    cands[*cnt].class_id = cls_id;
    (*cnt)++;
}

static float dfl_dist16(const float *bins) {
    float maxv = -1e30f;
    for (int i = 0; i < 16; i++) {
        if (isfinite(bins[i]) && bins[i] > maxv) maxv = bins[i];
    }
    if (maxv < -1e20f) return 0.0f;
    float exps[16];
    float sum = 0.0f;
    for (int i = 0; i < 16; i++) {
        float diff = isfinite(bins[i]) ? (bins[i] - maxv) : -40.0f;
        if (diff < -40.0f) diff = -40.0f;
        exps[i] = expf(diff);
        sum += exps[i];
    }
    if (sum <= 1e-9f) return 0.0f;
    float acc = 0.0f;
    for (int i = 0; i < 16; i++) {
        acc += ((float)i) * (exps[i] / sum);
    }
    return acc;
}

static float read_grid_ch(const cs_yolo_tensor_view_t *t, bool nhwc, int c, int gh, int gw, int gy, int gx, int ch_count) {
    size_t idx = nhwc
        ? ((size_t)gy * (size_t)gw + (size_t)gx) * (size_t)ch_count + (size_t)c
        : ((size_t)c * (size_t)gh * (size_t)gw) + (size_t)gy * (size_t)gw + (size_t)gx;
    return read_tensor_elem(t, idx);
}

static bool extract_4d_grid(const cs_yolo_tensor_view_t *t, int *out_c, int *out_h, int *out_w, bool *out_nhwc) {
    if (!t || !t->data || t->dim_count != 4) return false;
    int d0 = t->dims[0], d1 = t->dims[1], d2 = t->dims[2], d3 = t->dims[3];
    if (d0 != 1 || d1 <= 0 || d2 <= 0 || d3 <= 0) return false;
    if (d1 == d2 || (d3 <= 256 && d1 > d3 && d2 > d3)) {
        *out_h = d1; *out_w = d2; *out_c = d3; *out_nhwc = true;
        return (*out_h <= 1024 && *out_w <= 1024 && *out_c <= 1024);
    }
    *out_c = d1; *out_h = d2; *out_w = d3; *out_nhwc = false;
    return (*out_h <= 1024 && *out_w <= 1024 && *out_c <= 1024);
}

static void decode_dfl_heads(const cs_yolo_tensor_view_t *outputs, int output_num,
                             const cs_letterbox_t *lb, float conf_thresh,
                             cs_cand_box_t *cands, int *cand_cnt) {
    float th_clamped = clampf_val(conf_thresh, 0.01f, 0.99f);
    float logit_thresh = logf(th_clamped / (1.0f - th_clamped));
    bool used[16] = {0};

    for (int i = 0; i < output_num && i < 16; i++) {
        if (used[i]) continue;
        int c0 = 0, gh0 = 0, gw0 = 0;
        bool nhwc0 = false;
        if (!extract_4d_grid(&outputs[i], &c0, &gh0, &gw0, &nhwc0)) continue;

        float stride_x = (float)lb->net_w / (float)gw0;
        float stride_y = (float)lb->net_h / (float)gh0;

        /* Case A: single combined tensor per stride: c0 >= 65 (64 DFL + nc) */
        if (output_num <= 4 && c0 >= 65) {
            used[i] = true;
            int nc = c0 - 64;
            for (int gy = 0; gy < gh0; gy++) {
                for (int gx = 0; gx < gw0; gx++) {
                    int best_cls = -1;
                    float best_logit = logit_thresh;
                    for (int k = 0; k < nc; k++) {
                        float lg = read_grid_ch(&outputs[i], nhwc0, 64 + k, gh0, gw0, gy, gx, c0);
                        if (isfinite(lg) && lg > best_logit) {
                            best_logit = lg;
                            best_cls = k;
                        }
                    }
                    if (best_cls < 0) continue;
                    float score = safe_sigmoid(best_logit);
                    float dists[4];
                    for (int side = 0; side < 4; side++) {
                        float bins[16];
                        for (int b = 0; b < 16; b++) {
                            bins[b] = read_grid_ch(&outputs[i], nhwc0, side * 16 + b, gh0, gw0, gy, gx, c0);
                        }
                        dists[side] = dfl_dist16(bins);
                    }
                    float cx = (float)gx + 0.5f;
                    float cy = (float)gy + 0.5f;
                    float x1 = (cx - dists[0]) * stride_x;
                    float y1 = (cy - dists[1]) * stride_y;
                    float x2 = (cx + dists[2]) * stride_x;
                    float y2 = (cy + dists[3]) * stride_y;
                    push_cand(cands, cand_cnt, x1, y1, x2, y2, score, best_cls);
                }
            }
            continue;
        }

        /* Case B: split box(64) + cls(nc) tensors at matching (gh, gw) */
        const cs_yolo_tensor_view_t *box_t = NULL, *cls_t = NULL;
        bool box_nhwc = false, cls_nhwc = false;
        int nc = 0;
        for (int j = i; j < output_num && j < 16; j++) {
            if (used[j]) continue;
            int cj = 0, ghj = 0, gwj = 0;
            bool nhwcj = false;
            if (!extract_4d_grid(&outputs[j], &cj, &ghj, &gwj, &nhwcj)) continue;
            if (ghj != gh0 || gwj != gw0) continue;
            if (cj == 64 && !box_t) {
                box_t = &outputs[j]; box_nhwc = nhwcj; used[j] = true;
            } else if (cj >= 1 && cj != 64 && (!cls_t || nc == 1)) {
                /* Skip 1-channel confidence sum head if a wider multi-class head exists */
                cls_t = &outputs[j]; cls_nhwc = nhwcj; nc = cj; used[j] = true;
            }
        }
        if (!box_t || !cls_t || nc <= 0) continue;

        for (int gy = 0; gy < gh0; gy++) {
            for (int gx = 0; gx < gw0; gx++) {
                int best_cls = -1;
                float best_logit = logit_thresh;
                for (int k = 0; k < nc; k++) {
                    float lg = read_grid_ch(cls_t, cls_nhwc, k, gh0, gw0, gy, gx, nc);
                    if (isfinite(lg) && lg > best_logit) {
                        best_logit = lg;
                        best_cls = k;
                    }
                }
                if (best_cls < 0) continue;
                float score = safe_sigmoid(best_logit);
                float dists[4];
                for (int side = 0; side < 4; side++) {
                    float bins[16];
                    for (int b = 0; b < 16; b++) {
                        bins[b] = read_grid_ch(box_t, box_nhwc, side * 16 + b, gh0, gw0, gy, gx, 64);
                    }
                    dists[side] = dfl_dist16(bins);
                }
                float cx = (float)gx + 0.5f;
                float cy = (float)gy + 0.5f;
                float x1 = (cx - dists[0]) * stride_x;
                float y1 = (cy - dists[1]) * stride_y;
                float x2 = (cx + dists[2]) * stride_x;
                float y2 = (cy + dists[3]) * stride_y;
                push_cand(cands, cand_cnt, x1, y1, x2, y2, score, best_cls);
            }
        }
    }
}

static void decode_single_head(const cs_yolo_tensor_view_t *t,
                               const cs_letterbox_t *lb, float conf_thresh,
                               cs_cand_box_t *cands, int *cand_cnt) {
    if (!t || !t->data) return;
    int rows = 0, cols = 0;
    bool ch_first = false;

    if (t->dim_count == 3 && t->dims[0] == 1) {
        if (t->dims[1] >= 5 && t->dims[1] <= 256 &&
            (t->dims[2] < 5 || t->dims[2] > 300 ||
             (t->dims[1] < t->dims[2] && t->dims[2] != 6))) {
            /* [1, 4+nc, N] (standard Ultralytics ONNX output) */
            cols = t->dims[1];
            rows = t->dims[2];
            ch_first = true;
        } else {
            /* [1, N, 4+nc] or [1, N, 6] */
            rows = t->dims[1];
            cols = t->dims[2];
            ch_first = false;
        }
    } else if (t->dim_count == 2) {
        rows = t->dims[0];
        cols = t->dims[1];
        ch_first = false;
    } else {
        return;
    }

    if (rows <= 0 || rows > 100000 || cols < 5 || cols > 1024) return;

    /* Detect post-NMS [N, 6]: x1, y1, x2, y2, score, class_id */
    if (!ch_first && cols == 6) {
        for (int r = 0; r < rows; r++) {
            float x1 = read_tensor_elem(t, (size_t)r * 6 + 0);
            float y1 = read_tensor_elem(t, (size_t)r * 6 + 1);
            float x2 = read_tensor_elem(t, (size_t)r * 6 + 2);
            float y2 = read_tensor_elem(t, (size_t)r * 6 + 3);
            float sc = read_tensor_elem(t, (size_t)r * 6 + 4);
            float clsf = read_tensor_elem(t, (size_t)r * 6 + 5);
            if (!isfinite(sc) || !isfinite(clsf) || sc < conf_thresh) continue;
            int cls = (int)lrintf(clampf_val(clsf, -10000.0f, 10000.0f));
            if (x2 <= 1.5f && y2 <= 1.5f) {
                x1 *= (float)lb->net_w; x2 *= (float)lb->net_w;
                y1 *= (float)lb->net_h; y2 *= (float)lb->net_h;
            }
            push_cand(cands, cand_cnt, x1, y1, x2, y2, sc, cls);
        }
        return;
    }

    int nc = cols - 4;
    for (int r = 0; r < rows; r++) {
        int best_cls = -1;
        float best_sc = conf_thresh;
        for (int k = 0; k < nc; k++) {
            size_t idx = ch_first ? ((size_t)(4 + k) * (size_t)rows + (size_t)r)
                                  : ((size_t)r * (size_t)cols + (size_t)(4 + k));
            float raw = read_tensor_elem(t, idx);
            if (!isfinite(raw)) continue;
            float sc = (raw < 0.0f || raw > 1.0f) ? safe_sigmoid(raw) : raw;
            if (sc >= best_sc) {
                best_sc = sc;
                best_cls = k;
            }
        }
        if (best_cls < 0) continue;
        float cx = read_tensor_elem(t, ch_first ? (0 * (size_t)rows + (size_t)r) : ((size_t)r * (size_t)cols + 0));
        float cy = read_tensor_elem(t, ch_first ? (1 * (size_t)rows + (size_t)r) : ((size_t)r * (size_t)cols + 1));
        float bw = read_tensor_elem(t, ch_first ? (2 * (size_t)rows + (size_t)r) : ((size_t)r * (size_t)cols + 2));
        float bh = read_tensor_elem(t, ch_first ? (3 * (size_t)rows + (size_t)r) : ((size_t)r * (size_t)cols + 3));
        if (!isfinite(cx) || !isfinite(cy) || !isfinite(bw) || !isfinite(bh)) continue;
        if (cx <= 1.5f && cy <= 1.5f && bw <= 1.5f && bh <= 1.5f) {
            cx *= (float)lb->net_w; bw *= (float)lb->net_w;
            cy *= (float)lb->net_h; bh *= (float)lb->net_h;
        }
        push_cand(cands, cand_cnt, cx - bw * 0.5f, cy - bh * 0.5f,
                  cx + bw * 0.5f, cy + bh * 0.5f, best_sc, best_cls);
    }
}

int cs_yolo_decode_outputs(const cs_yolo_tensor_view_t *outputs, int output_num,
                           const cs_letterbox_t *lb,
                           float conf_thresh, float iou_thresh,
                           const char labels[][33], int labels_count,
                           cs_detected_box_t *out_boxes, int max_boxes) {
    if (!outputs || output_num <= 0 || !lb || !out_boxes || max_boxes <= 0 ||
        lb->net_w <= 0 || lb->net_h <= 0 || lb->src_w <= 0 || lb->src_h <= 0 || lb->scale <= 1e-6f) {
        return 0;
    }

    cs_cand_box_t *cands = (cs_cand_box_t *)calloc(CS_YOLO_MAX_CANDIDATES, sizeof(cs_cand_box_t));
    if (!cands) return 0;
    int cand_cnt = 0;

    if (output_num == 1) {
        decode_single_head(&outputs[0], lb, conf_thresh, cands, &cand_cnt);
    } else {
        decode_dfl_heads(outputs, output_num, lb, conf_thresh, cands, &cand_cnt);
    }

    if (cand_cnt > 1) {
        qsort(cands, (size_t)cand_cnt, sizeof(cs_cand_box_t), cmp_cand_desc);
    }

    bool suppressed[CS_YOLO_MAX_CANDIDATES];
    if (cand_cnt > 0) memset(suppressed, 0, (size_t)cand_cnt * sizeof(bool));
    float iou_lim = clampf_val(iou_thresh, 0.1f, 0.95f);

    int out_count = 0;
    for (int i = 0; i < cand_cnt && out_count < max_boxes; i++) {
        if (suppressed[i]) continue;
        for (int j = i + 1; j < cand_cnt; j++) {
            if (!suppressed[j] && cands[i].class_id == cands[j].class_id) {
                if (cand_iou(&cands[i], &cands[j]) > iou_lim) {
                    suppressed[j] = true;
                }
            }
        }
        /* Un-letterbox from network pixel coordinates back to normalized [0..1] source image */
        float sx1 = (cands[i].x1 - lb->pad_x) / lb->scale / (float)lb->src_w;
        float sy1 = (cands[i].y1 - lb->pad_y) / lb->scale / (float)lb->src_h;
        float sx2 = (cands[i].x2 - lb->pad_x) / lb->scale / (float)lb->src_w;
        float sy2 = (cands[i].y2 - lb->pad_y) / lb->scale / (float)lb->src_h;
        sx1 = clampf_val(sx1, 0.0f, 1.0f);
        sy1 = clampf_val(sy1, 0.0f, 1.0f);
        sx2 = clampf_val(sx2, 0.0f, 1.0f);
        sy2 = clampf_val(sy2, 0.0f, 1.0f);
        if (sx2 <= sx1 || sy2 <= sy1) continue;

        cs_detected_box_t *b = &out_boxes[out_count++];
        memset(b, 0, sizeof(*b));
        b->x = sx1;
        b->y = sy1;
        b->w = sx2 - sx1;
        b->h = sy2 - sy1;
        b->conf = cands[i].score;
        b->class_id = cands[i].class_id;
        if (labels && b->class_id >= 0 && b->class_id < labels_count && labels[b->class_id][0]) {
            cs_strlcpy(b->label, labels[b->class_id], sizeof(b->label));
        } else if (b->class_id > 0) {
            snprintf(b->label, sizeof(b->label), "class_%d", b->class_id);
        } else {
            cs_strlcpy(b->label, "DOC", sizeof(b->label));
        }
    }

    free(cands);
    return out_count;
}
