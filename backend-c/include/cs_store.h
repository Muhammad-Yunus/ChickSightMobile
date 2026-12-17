#ifndef CS_STORE_H
#define CS_STORE_H

#include "cs_common.h"
#include "cs_tracker.h"
#include "cs_ws_hub.h"
#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct cs_store cs_store_t;

typedef struct {
    int id;
    char email[128];
    char name[96];
    char role[32];
} cs_user_info_t;

typedef struct {
    int user_id;
    double confidence_threshold;
    double line_position;
    cs_line_direction_t line_direction;
    cs_coord_format_t coord_format;
} cs_tpu_user_target_t;

cs_store_t *cs_store_create(const char *db_path);
void cs_store_destroy(cs_store_t *store);

const char *cs_store_db_path(cs_store_t *store);
bool cs_store_is_memory_only(cs_store_t *store);

/* Auth */
void cs_store_auth_status(cs_store_t *store, bool *out_has_users, int *out_user_count);
int cs_store_register(cs_store_t *store, const char *name, const char *email,
                      const char *password, char **out_json, char **out_err);
int cs_store_login(cs_store_t *store, const char *email, const char *password,
                   char **out_json, char **out_err);
int cs_store_logout(cs_store_t *store, const char *bearer_token,
                    char **out_json, char **out_err);
bool cs_store_authenticate_token(cs_store_t *store, const char *bearer_token,
                                 cs_user_info_t *out_user);

/* Camera Config / Scan Cache / Pair */
int cs_store_get_camera(cs_store_t *store, const char *token, char **out_json);
int cs_store_update_camera(cs_store_t *store, const char *token, const cJSON *body,
                           char **out_json, char **out_err);
int cs_store_save_scan_cache(cs_store_t *store, const char *token, const cJSON *devices_arr);
int cs_store_pair_camera(cs_store_t *store, const char *token, const char *device_id,
                         char **out_json, char **out_err);

/* Batches */
int cs_store_list_batches(cs_store_t *store, const char *token, char **out_json);
int cs_store_create_batch(cs_store_t *store, const char *token, const cJSON *body,
                          char **out_json);
int cs_store_update_batch(cs_store_t *store, const char *token, int batch_id,
                          const cJSON *body, char **out_json, char **out_err);
int cs_store_delete_batch(cs_store_t *store, const char *token, int batch_id,
                          char **out_json, char **out_err);

/* Dashboard / Snapshots / Alerts / Export */
int cs_store_get_dashboard(cs_store_t *store, const char *token, char **out_json);
int cs_store_list_snapshots(cs_store_t *store, const char *token, int limit, char **out_json);
int cs_store_export_csv(cs_store_t *store, const char *token, char **out_csv,
                        char *out_filename, size_t fn_cap);
int cs_store_list_alerts(cs_store_t *store, const char *token, char **out_json);
int cs_store_mark_all_alerts_read(cs_store_t *store, const char *token, char **out_json);

/* Detection processing (shared by /api/snapshots, /api/ingest/detections, and TPU inference thread) */
int cs_store_save_snapshot_http(cs_store_t *store, const char *token, const cJSON *body,
                                cs_ws_hub_t *ws_hub, char **out_json, char **out_err);
int cs_store_ingest_detections_http(cs_store_t *store, const char *opt_token, const cJSON *body,
                                    cs_ws_hub_t *ws_hub, char **out_json, char **out_err);

/* Native SG2002 TPU inference helper: gets primary user targets & pushes processed frame */
int cs_store_get_tpu_targets(cs_store_t *store, cs_tpu_user_target_t *out_targets, int max_targets);
void cs_store_publish_tpu_frame(cs_store_t *store, cs_ws_hub_t *ws_hub,
                                int user_id, cs_parsed_frame_t *frame, const char *source);

/* Build telemetry context JSON for /api/ai/analyze */
int cs_store_build_ai_context(cs_store_t *store, const char *token, const cJSON *body,
                              char **out_prompt_json, char **out_err);

#ifdef __cplusplus
}
#endif

#endif /* CS_STORE_H */
