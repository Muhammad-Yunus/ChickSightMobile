#ifndef CS_STORE_INTERNAL_H
#define CS_STORE_INTERNAL_H

#include "cs_store.h"
#include <math.h>
#include <pthread.h>

#define MAX_TRACK_ENTRIES 1024
#define MAX_USER_PERSIST 64

static inline const char *cs_jstr(const cJSON *obj, const char *key, const char *def) {
    if (!cJSON_IsObject(obj)) return def;
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, key);
    return (cJSON_IsString(it) && it->valuestring) ? it->valuestring : def;
}

static inline int cs_jint(const cJSON *obj, const char *key, int def) {
    if (!cJSON_IsObject(obj)) return def;
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, key);
    return (cJSON_IsNumber(it) && isfinite(it->valuedouble)) ? (int)it->valuedouble : def;
}

static inline double cs_jdbl(const cJSON *obj, const char *key, double def) {
    if (!cJSON_IsObject(obj)) return def;
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, key);
    return (cJSON_IsNumber(it) && isfinite(it->valuedouble)) ? it->valuedouble : def;
}

typedef struct {
    bool in_use;
    int user_id;
    int batch_id;
    char key[64];
    bool is_node_count;
    int node_count_sum;
    double prev_x;
    double prev_y;
    bool counted;
    int64_t seen_ms;
} cs_track_entry_t;

typedef struct {
    bool in_use;
    int user_id;
    int64_t last_persisted_ms;
} cs_persist_stamp_t;

struct cs_store {
    pthread_mutex_t lock;
    char db_path[512];
    bool memory_only;
    cJSON *db;
    cs_track_entry_t tracks[MAX_TRACK_ENTRIES];
    cs_persist_stamp_t last_persisted[MAX_USER_PERSIST];
};

int cs_next_seq_locked(struct cs_store *s, const char *key);
cJSON *cs_auth_user_locked(struct cs_store *s, const char *token, char *out_token_hash, size_t th_cap);
cJSON *cs_get_or_create_cam_cfg_locked(struct cs_store *s, int user_id, bool *out_created);
bool cs_save_db_locked(struct cs_store *s);
void cs_clear_batch_tracks_locked(struct cs_store *s, int user_id, int batch_id);

#endif /* CS_STORE_INTERNAL_H */
