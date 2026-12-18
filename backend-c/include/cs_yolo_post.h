#ifndef CS_YOLO_POST_H
#define CS_YOLO_POST_H

#include "cs_common.h"
#include "cs_tracker.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    CS_PIX_RGB888 = 0,
    CS_PIX_BGR888,
    CS_PIX_RGB888_PLANAR,
    CS_PIX_BGR888_PLANAR,
    CS_PIX_NV21,
    CS_PIX_NV12,
    CS_PIX_YUV420P
} cs_pix_fmt_t;

typedef enum {
    CS_TENSOR_FP32 = 0,
    CS_TENSOR_INT8 = 1,
    CS_TENSOR_UINT8 = 2,
    CS_TENSOR_BF16 = 3
} cs_tensor_fmt_t;

typedef struct {
    int width;
    int height;
    cs_pix_fmt_t fmt;
    const uint8_t *planes[3];
    uint32_t strides[3];
} cs_raw_image_t;

typedef struct {
    float scale;
    float pad_x;
    float pad_y;
    int net_w;
    int net_h;
    int src_w;
    int src_h;
} cs_letterbox_t;

typedef struct {
    const void *data;
    cs_tensor_fmt_t fmt;
    int dims[4];       /* e.g. [N, C, H, W] or [1, 4+nc, 8400] or [N, 6] */
    int dim_count;
    float qscale;
    int32_t zero_point;
} cs_yolo_tensor_view_t;

typedef struct {
    int input_w;
    int input_h;
    double default_tscore;
    double default_tiou;
    char algorithm[64];
} cs_model_meta_t;

void cs_yolo_parse_model_meta(const cs_config_t *cfg, cs_model_meta_t *out_meta);

bool cs_yolo_preprocess_image(const cs_raw_image_t *img,
                              int net_w, int net_h,
                              bool is_nhwc, bool is_bgr,
                              cs_tensor_fmt_t dst_fmt,
                              float qscale, int32_t zero_point,
                              void *dst_buf, size_t dst_bytes,
                              cs_letterbox_t *out_lb);

int cs_yolo_decode_outputs(const cs_yolo_tensor_view_t *outputs, int output_num,
                           const cs_letterbox_t *lb,
                           float conf_thresh, float iou_thresh,
                           const char labels[][33], int labels_count,
                           cs_detected_box_t *out_boxes, int max_boxes);

#ifdef __cplusplus
}
#endif

#endif /* CS_YOLO_POST_H */
