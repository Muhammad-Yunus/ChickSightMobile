#ifndef CS_JPEG_SW_H
#define CS_JPEG_SW_H

#include "cs_yolo_post.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Encodes a raw image (NV12/NV21/YUV420P/RGB888/BGR888/planar) into a baseline
 * JFIF JPEG buffer. Caller must free(*out_jpeg). */
bool cs_jpeg_encode_raw(const cs_raw_image_t *img, int quality,
                        uint8_t **out_jpeg, size_t *out_len);

#ifdef __cplusplus
}
#endif

#endif /* CS_JPEG_SW_H */
