#ifndef CS_SG2002_CVI_H
#define CS_SG2002_CVI_H

#include "cs_common.h"
#include "cs_pipeline.h"
#include "cs_tracker.h"
#include "cs_yolo_post.h"

#if defined(CHICKSIGHT_SG2002_TDL) && CHICKSIGHT_SG2002_TDL

#include "cvi_comm_video.h"
#include "cvi_sys.h"
#include "cvi_vb.h"
#include "cvi_venc.h"
#include "cvi_vpss.h"

#if defined(CHICKSIGHT_HAS_CVIRUNTIME) && CHICKSIGHT_HAS_CVIRUNTIME
#include "cviruntime.h"
#endif

#if defined(CHICKSIGHT_HAS_TDL) && CHICKSIGHT_HAS_TDL
#include "tdl_sdk.h"
#include "tdl_utils.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    VIDEO_FRAME_INFO_S vframe;
    bool has_vframe;
    bool from_vi;
    int width;
    int height;
} cs_sg2002_frame_t;

typedef struct cs_sg2002_ctx cs_sg2002_ctx_t;
typedef struct cs_sg2002_cam cs_sg2002_cam_t;

cs_sg2002_cam_t *cs_sg2002_cam_start(const cs_config_t *cfg,
                                     void *const *preloaded_sos, int preloaded_count);
void cs_sg2002_cam_stop(cs_sg2002_cam_t *cam);
bool cs_sg2002_cam_is_direct_vi(const cs_sg2002_cam_t *cam);
CVI_S32 cs_sg2002_cam_get_frame(cs_sg2002_cam_t *cam, VIDEO_FRAME_INFO_S *vf, CVI_S32 timeout_ms);
CVI_S32 cs_sg2002_cam_release_frame(cs_sg2002_cam_t *cam, const VIDEO_FRAME_INFO_S *vf);

cs_sg2002_ctx_t *cs_sg2002_init(const cs_config_t *cfg,
                                const char labels[][33], int labels_count,
                                const cs_model_meta_t *meta);
void cs_sg2002_destroy(cs_sg2002_ctx_t *ctx);
void cs_sg2002_get_caps(const cs_sg2002_ctx_t *ctx,
                        bool *vpss_ready, bool *cvi_ready, bool *tdl_ready);
bool cs_sg2002_ensure_camera(cs_sg2002_ctx_t *ctx);

bool cs_sg2002_open_model(cs_sg2002_ctx_t *ctx);
void cs_sg2002_close_model(cs_sg2002_ctx_t *ctx);

bool cs_sg2002_grab_frame(cs_sg2002_ctx_t *ctx, int vpss_grp, int vpss_chn,
                          int timeout_ms, cs_sg2002_frame_t *out_frame,
                          int *out_err_rc);
void cs_sg2002_release_frame(cs_sg2002_ctx_t *ctx, int vpss_grp, int vpss_chn,
                             cs_sg2002_frame_t *frame);

bool cs_sg2002_encode_jpeg_b64(cs_sg2002_ctx_t *ctx, cs_sg2002_frame_t *frame,
                               int vpss_grp, int jpeg_vpss_chn, int vpss_chn,
                               int venc_chn, char **out_b64);

bool cs_sg2002_run_inference(cs_sg2002_ctx_t *ctx, cs_sg2002_frame_t *frame,
                             uint64_t frame_id, float conf_thresh,
                             cs_parsed_frame_t *out_parsed);

#ifdef __cplusplus
}
#endif

#endif /* CHICKSIGHT_SG2002_TDL */

#endif /* CS_SG2002_CVI_H */
