#ifndef CS_PIPELINE_H
#define CS_PIPELINE_H

#include "cs_common.h"
#include "cs_store.h"
#include "cs_ws_hub.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct cs_pipeline cs_pipeline_t;

typedef struct {
    bool sg2002_tdl_compiled;
    bool model_loaded;
    bool vpss_running;
    bool tpu_running;
    uint64_t captured_frames;
    uint64_t inferred_frames;
    uint64_t dropped_frames;
    double last_inference_ms;
    double last_fps;
} cs_pipeline_stats_t;

/* Starts two separate pthreads:
 *   1) vpss_capture_thread: captures frames from CVI_VPSS (or host simulator) & pushes to bounded queue
 *   2) tpu_inference_thread: pops frames, runs TDL SDK .cvimodel inference on SG2002 TPU,
 *      runs line-crossing tracker, saves periodic snapshots, and broadcasts /ws/live + :8090 frames.
 */
#define CS_MAX_CLASS_LABELS 128

cs_pipeline_t *cs_pipeline_start(const cs_config_t *cfg, cs_store_t *store, cs_ws_hub_t *ws_hub);
void cs_pipeline_stop(cs_pipeline_t *pipeline);
void cs_pipeline_get_stats(cs_pipeline_t *pipeline, cs_pipeline_stats_t *out_stats);
int cs_pipeline_load_class_labels(const cs_config_t *cfg, char labels[][33],
                                  int max_labels, double *out_default_tscore);

#ifdef __cplusplus
}
#endif

#endif /* CS_PIPELINE_H */
