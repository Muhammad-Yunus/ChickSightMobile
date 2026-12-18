#include "cs_store_internal.h"
#include "cs_crypto.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static cJSON *create_empty_db(void) {
    cJSON *db = cJSON_CreateObject();
    if (!db) return NULL;
    if (!cJSON_AddArrayToObject(db, "users") ||
        !cJSON_AddArrayToObject(db, "sessions") ||
        !cJSON_AddArrayToObject(db, "cameraConfigs") ||
        !cJSON_AddArrayToObject(db, "batches") ||
        !cJSON_AddArrayToObject(db, "detectionSnapshots") ||
        !cJSON_AddArrayToObject(db, "alerts") ||
        !cJSON_AddObjectToObject(db, "discoveredCamerasCache")) {
        cJSON_Delete(db);
        return NULL;
    }
    cJSON *seq = cJSON_AddObjectToObject(db, "seq");
    if (!seq) {
        cJSON_Delete(db);
        return NULL;
    }
    cJSON_AddNumberToObject(seq, "user", 1);
    cJSON_AddNumberToObject(seq, "session", 1);
    cJSON_AddNumberToObject(seq, "config", 1);
    cJSON_AddNumberToObject(seq, "batch", 1);
    cJSON_AddNumberToObject(seq, "snapshot", 1);
    cJSON_AddNumberToObject(seq, "alert", 1);
    return db;
}

static void ensure_db_shape(cJSON *db) {
    if (!cJSON_IsObject(db)) return;
    const char *arrs[] = {"users", "sessions", "cameraConfigs", "batches", "detectionSnapshots", "alerts"};
    for (int i = 0; i < 6; i++) {
        if (!cJSON_IsArray(cJSON_GetObjectItemCaseSensitive(db, arrs[i]))) {
            cJSON_DeleteItemFromObjectCaseSensitive(db, arrs[i]);
            cJSON_AddArrayToObject(db, arrs[i]);
        }
    }
    if (!cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(db, "discoveredCamerasCache"))) {
        cJSON_DeleteItemFromObjectCaseSensitive(db, "discoveredCamerasCache");
        cJSON_AddObjectToObject(db, "discoveredCamerasCache");
    }
    cJSON *seq = cJSON_GetObjectItemCaseSensitive(db, "seq");
    if (!cJSON_IsObject(seq)) {
        cJSON_DeleteItemFromObjectCaseSensitive(db, "seq");
        seq = cJSON_AddObjectToObject(db, "seq");
    }
    if (seq) {
        const char *seqs[] = {"user", "session", "config", "batch", "snapshot", "alert"};
        for (int i = 0; i < 6; i++) {
            cJSON *si = cJSON_GetObjectItemCaseSensitive(seq, seqs[i]);
            if (!cJSON_IsNumber(si) || !isfinite(si->valuedouble) || si->valuedouble < 1.0) {
                cJSON_DeleteItemFromObjectCaseSensitive(seq, seqs[i]);
                cJSON_AddNumberToObject(seq, seqs[i], 1);
            }
        }
    }
}

static char *read_entire_file(const char *path, int *out_errno) {
    if (out_errno) *out_errno = 0;
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        if (out_errno) *out_errno = errno;
        return NULL;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        if (out_errno) *out_errno = errno;
        fclose(fp);
        return NULL;
    }
    long sz = ftell(fp);
    if (sz < 0 || sz > 64 * 1024 * 1024) {
        if (out_errno) *out_errno = EFBIG;
        fclose(fp);
        return NULL;
    }
    rewind(fp);
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) {
        if (out_errno) *out_errno = ENOMEM;
        fclose(fp);
        return NULL;
    }
    size_t nr = fread(buf, 1, (size_t)sz, fp);
    buf[nr] = '\0';
    fclose(fp);
    return buf;
}

bool cs_save_db_locked(struct cs_store *s) {
    if (!s || s->memory_only || !s->db_path[0] || !s->db) return false;
    char *printed = cJSON_PrintUnformatted(s->db);
    if (!printed) {
        CS_LOGE("STORE", "Failed to serialize DB JSON (OOM)");
        return false;
    }
    char tmp_path[560];
    int pn = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%ld", s->db_path, (long)getpid());
    if (pn < 0 || (size_t)pn >= sizeof(tmp_path)) {
        free(printed);
        CS_LOGE("STORE", "DB path too long for temp write: %s", s->db_path);
        return false;
    }
    FILE *fp = fopen(tmp_path, "wb");
    if (!fp) {
        int err = errno;
        free(printed);
        if (err == EROFS || err == EACCES || err == EPERM || err == ENOENT) {
            s->memory_only = true;
            CS_LOGW("STORE", "Cannot write DB %s (%s); switching to memoryOnly mode",
                    s->db_path, strerror(err));
        } else {
            CS_LOGE("STORE", "Failed opening temp DB %s (%s)", tmp_path, strerror(err));
        }
        return false;
    }
    size_t len = strlen(printed);
    size_t nw = fwrite(printed, 1, len, fp);
    int ferr = ferror(fp);
    int flush_rc = fflush(fp);
    int close_rc = fclose(fp);
    int wr_err = errno;
    free(printed);
    if (nw != len || ferr != 0 || flush_rc != 0 || close_rc != 0) {
        unlink(tmp_path);
        CS_LOGE("STORE", "Failed writing temp DB %s (wrote %zu/%zu, err=%s)",
                tmp_path, nw, len, strerror(wr_err));
        return false;
    }
    if (rename(tmp_path, s->db_path) != 0) {
        int rerr = errno;
        unlink(tmp_path);
        if (rerr == EROFS || rerr == EACCES || rerr == EPERM) {
            s->memory_only = true;
            CS_LOGW("STORE", "Cannot replace DB %s (%s); switching to memoryOnly mode",
                    s->db_path, strerror(rerr));
        } else {
            CS_LOGE("STORE", "Failed renaming %s -> %s (%s)",
                    tmp_path, s->db_path, strerror(rerr));
        }
        return false;
    }
    return true;
}

cs_store_t *cs_store_create(const char *db_path) {
    cs_store_t *s = (cs_store_t *)calloc(1, sizeof(cs_store_t));
    if (!s) return NULL;
    pthread_mutex_init(&s->lock, NULL);
    cs_strlcpy(s->db_path, (db_path && db_path[0]) ? db_path : "chicksight-db.json", sizeof(s->db_path));

    int read_err = 0;
    char *raw = read_entire_file(s->db_path, &read_err);
    if (raw) {
        s->db = cJSON_Parse(raw);
        if (!s->db || !cJSON_IsObject(s->db)) {
            CS_LOGE("STORE", "Corrupt or invalid JSON DB at %s; reinitializing fresh DB", s->db_path);
        }
        free(raw);
    } else if (read_err != ENOENT) {
        CS_LOGW("STORE", "Could not read existing DB %s (%s)", s->db_path, strerror(read_err));
    }

    if (!s->db || !cJSON_IsObject(s->db)) {
        cJSON_Delete(s->db);
        s->db = create_empty_db();
        if (!s->db) {
            pthread_mutex_destroy(&s->lock);
            free(s);
            return NULL;
        }
        if (!cs_save_db_locked(s)) {
            s->memory_only = true;
            CS_LOGW("STORE", "Store initialized in memoryOnly mode (path=%s)", s->db_path);
        } else {
            CS_LOGI("STORE", "Created new DB at %s", s->db_path);
        }
    } else {
        ensure_db_shape(s->db);
        int nu = cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(s->db, "users"));
        int nb = cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(s->db, "batches"));
        int ns = cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(s->db, "detectionSnapshots"));
        CS_LOGI("STORE", "Loaded DB %s (users=%d batches=%d snapshots=%d)", s->db_path, nu, nb, ns);
    }
    return s;
}

void cs_store_destroy(cs_store_t *store) {
    if (!store) return;
    pthread_mutex_lock(&store->lock);
    cs_save_db_locked(store);
    cJSON_Delete(store->db);
    store->db = NULL;
    pthread_mutex_unlock(&store->lock);
    pthread_mutex_destroy(&store->lock);
    free(store);
}

const char *cs_store_db_path(cs_store_t *store) {
    return store ? store->db_path : "";
}

bool cs_store_is_memory_only(cs_store_t *store) {
    if (!store) return true;
    pthread_mutex_lock(&store->lock);
    bool m = store->memory_only;
    pthread_mutex_unlock(&store->lock);
    return m;
}

int cs_next_seq_locked(struct cs_store *s, const char *key) {
    if (!s || !s->db || !key) return 1;
    cJSON *seq = cJSON_GetObjectItemCaseSensitive(s->db, "seq");
    if (!cJSON_IsObject(seq)) {
        cJSON_DeleteItemFromObjectCaseSensitive(s->db, "seq");
        seq = cJSON_AddObjectToObject(s->db, "seq");
        if (!seq) return 1;
    }
    cJSON *item = cJSON_GetObjectItemCaseSensitive(seq, key);
    int cur = (cJSON_IsNumber(item) && isfinite(item->valuedouble)) ? (int)item->valuedouble : 1;
    if (cur < 1 || cur > 2000000000) cur = 1;
    if (item) {
        cJSON_SetNumberHelper(item, cur + 1);
    } else {
        cJSON_AddNumberToObject(seq, key, cur + 1);
    }
    return cur;
}

static void trim_str_copy(const char *src, char *dst, size_t cap, size_t max_chars, bool lowercase) {
    if (!dst || cap == 0) return;
    dst[0] = '\0';
    if (!src) return;
    while (*src && isspace((unsigned char)*src)) src++;
    size_t len = strlen(src);
    while (len > 0 && isspace((unsigned char)src[len - 1])) len--;
    if (len > max_chars) len = max_chars;
    if (len >= cap) len = cap - 1;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)src[i];
        dst[i] = lowercase ? (char)tolower(c) : (char)c;
    }
    dst[len] = '\0';
}

static bool is_valid_email(const char *email) {
    if (!email || !email[0]) return false;
    const char *at = NULL;
    for (const char *p = email; *p; p++) {
        if (isspace((unsigned char)*p)) return false;
        if (*p == '@') {
            if (at) return false;
            at = p;
        }
    }
    if (!at || at == email) return false;
    const char *dot = strchr(at + 1, '.');
    return dot && dot > at + 1 && dot[1] != '\0';
}

static void prune_expired_sessions_locked(struct cs_store *s) {
    if (!s || !s->db) return;
    int64_t now_ms = cs_now_ms();
    cJSON *sessions = cJSON_GetObjectItemCaseSensitive(s->db, "sessions");
    if (!cJSON_IsArray(sessions)) return;
    for (int i = cJSON_GetArraySize(sessions) - 1; i >= 0; i--) {
        cJSON *sess = cJSON_GetArrayItem(sessions, i);
        cJSON *exp = cJSON_GetObjectItemCaseSensitive(sess, "expiresAt");
        int64_t exp_ms = 0;
        if (!cJSON_IsString(exp) || !cs_parse_iso_ms(exp->valuestring, &exp_ms) || exp_ms <= now_ms) {
            cJSON_DeleteItemFromArray(sessions, i);
        }
    }
    while (cJSON_GetArraySize(sessions) > 64) {
        cJSON_DeleteItemFromArray(sessions, 0);
    }
}

cJSON *cs_auth_user_locked(struct cs_store *s, const char *token, char *out_token_hash, size_t th_cap) {
    if (!token || !token[0]) return NULL;
    char th[65];
    cs_sha256_hex(token, th);
    if (out_token_hash && th_cap > 0) cs_strlcpy(out_token_hash, th, th_cap);
    int64_t now_ms = cs_now_ms();
    cJSON *sessions = cJSON_GetObjectItemCaseSensitive(s->db, "sessions");
    int matched_uid = -1;
    cJSON *sess = NULL;
    cJSON_ArrayForEach(sess, sessions) {
        cJSON *sth = cJSON_GetObjectItemCaseSensitive(sess, "tokenHash");
        cJSON *exp = cJSON_GetObjectItemCaseSensitive(sess, "expiresAt");
        int64_t exp_ms = 0;
        if (cJSON_IsString(sth) && cs_constant_time_eq(sth->valuestring, th) &&
            cJSON_IsString(exp) && cs_parse_iso_ms(exp->valuestring, &exp_ms) && exp_ms > now_ms) {
            cJSON *uid = cJSON_GetObjectItemCaseSensitive(sess, "userId");
            matched_uid = cJSON_IsNumber(uid) ? (int)uid->valuedouble : -1;
            break;
        }
    }
    if (matched_uid < 0) return NULL;
    cJSON *users = cJSON_GetObjectItemCaseSensitive(s->db, "users");
    cJSON *u = NULL;
    cJSON_ArrayForEach(u, users) {
        cJSON *id = cJSON_GetObjectItemCaseSensitive(u, "id");
        if (cJSON_IsNumber(id) && (int)id->valuedouble == matched_uid) return u;
    }
    return NULL;
}

cJSON *cs_get_or_create_cam_cfg_locked(struct cs_store *s, int user_id, bool *out_created) {
    if (out_created) *out_created = false;
    cJSON *cfgs = cJSON_GetObjectItemCaseSensitive(s->db, "cameraConfigs");
    cJSON *c = NULL;
    cJSON_ArrayForEach(c, cfgs) {
        cJSON *uid = cJSON_GetObjectItemCaseSensitive(c, "userId");
        if (cJSON_IsNumber(uid) && (int)uid->valuedouble == user_id) {
            cJSON *j_ori = cJSON_GetObjectItemCaseSensitive(c, "lineOrientation");
            cJSON *j_dir = cJSON_GetObjectItemCaseSensitive(c, "lineDirection");
            cs_line_orientation_t ori = cs_parse_orientation(cJSON_IsString(j_ori) ? j_ori->valuestring : NULL);
            cs_line_direction_t dir = cs_parse_direction(cJSON_IsString(j_dir) ? j_dir->valuestring : NULL, ori);
            cs_line_orientation_t eff_ori = cs_orientation_for_direction(dir);
            if (!cJSON_IsString(j_ori)) cJSON_AddStringToObject(c, "lineOrientation", cs_orientation_wire(eff_ori));
            if (!cJSON_IsString(j_dir)) cJSON_AddStringToObject(c, "lineDirection", cs_direction_wire(dir));
            if (!cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(c, "linePosition"))) {
                cJSON_AddNumberToObject(c, "linePosition", 0.55);
            }
            return c;
        }
    }
    char now_iso[40];
    cs_iso_utc_now(now_iso, sizeof(now_iso));
    cJSON *created = cJSON_CreateObject();
    cJSON_AddNumberToObject(created, "id", cs_next_seq_locked(s, "config"));
    cJSON_AddNumberToObject(created, "userId", user_id);
    cJSON_AddStringToObject(created, "name", "Kamera Prosotan 01");
    cJSON_AddStringToObject(created, "wsUrl", "");
    cJSON_AddStringToObject(created, "mjpegUrl", "");
    cJSON_AddStringToObject(created, "modelName", "Deteksi DOC Prosotan");
    cJSON_AddStringToObject(created, "coordFormat", "center");
    cJSON_AddNumberToObject(created, "confidenceThreshold", 0.45);
    cJSON_AddNumberToObject(created, "targetBoxCapacity", 100);
    cJSON_AddStringToObject(created, "lineOrientation", "horizontal");
    cJSON_AddNumberToObject(created, "linePosition", 0.55);
    cJSON_AddStringToObject(created, "lineDirection", "top_to_bottom");
    cJSON_AddStringToObject(created, "updatedAt", now_iso);
    cJSON_AddItemToArray(cfgs, created);
    if (out_created) *out_created = true;
    return created;
}

static char *make_err_json(const char *msg) {
    cJSON *o = cJSON_CreateObject();
    if (!o) return strdup("{\"error\":\"Kesalahan memori\"}");
    cJSON_AddStringToObject(o, "error", msg ? msg : "Kesalahan internal");
    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return s ? s : strdup("{\"error\":\"Kesalahan memori\"}");
}

static cJSON *user_public_json(const cJSON *u) {
    cJSON *o = cJSON_CreateObject();
    if (!o) return NULL;
    cJSON_AddNumberToObject(o, "id", cs_jint(u, "id", 0));
    cJSON_AddStringToObject(o, "email", cs_jstr(u, "email", ""));
    cJSON_AddStringToObject(o, "name", cs_jstr(u, "name", ""));
    cJSON_AddStringToObject(o, "role", cs_jstr(u, "role", "operator"));
    return o;
}

void cs_store_auth_status(cs_store_t *store, bool *out_has_users, int *out_user_count) {
    if (!store) {
        if (out_has_users) *out_has_users = false;
        if (out_user_count) *out_user_count = 0;
        return;
    }
    pthread_mutex_lock(&store->lock);
    int n = cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(store->db, "users"));
    pthread_mutex_unlock(&store->lock);
    if (out_has_users) *out_has_users = n > 0;
    if (out_user_count) *out_user_count = n;
}

int cs_store_register(cs_store_t *store, const char *name, const char *email,
                      const char *password, char **out_json, char **out_err) {
    if (out_json) *out_json = NULL;
    if (out_err) *out_err = NULL;
    if (!store || !out_json || !out_err) return 500;
    char clean_email[128], clean_name[96];
    trim_str_copy(email, clean_email, sizeof(clean_email), 120, true);
    trim_str_copy(name, clean_name, sizeof(clean_name), 80, false);
    if (!is_valid_email(clean_email)) {
        *out_err = make_err_json("Email tidak valid");
        return 400;
    }
    size_t nlen = strlen(clean_name);
    if (nlen < 2 || nlen > 80) {
        *out_err = make_err_json("Nama harus antara 2 hingga 80 karakter");
        return 400;
    }
    size_t plen = password ? strlen(password) : 0;
    if (plen < 8 || plen > 128) {
        *out_err = make_err_json("Kata sandi minimal 8 karakter");
        return 400;
    }

    pthread_mutex_lock(&store->lock);
    cJSON *users = cJSON_GetObjectItemCaseSensitive(store->db, "users");
    cJSON *u = NULL;
    cJSON_ArrayForEach(u, users) {
        cJSON *ue = cJSON_GetObjectItemCaseSensitive(u, "email");
        if (cJSON_IsString(ue) && strcmp(ue->valuestring, clean_email) == 0) {
            pthread_mutex_unlock(&store->lock);
            *out_err = make_err_json("Email sudah terdaftar");
            return 409;
        }
    }

    char pw_hash[128];
    if (!cs_hash_password(password, pw_hash, sizeof(pw_hash))) {
        pthread_mutex_unlock(&store->lock);
        *out_err = make_err_json("Gagal memproses kata sandi");
        return 500;
    }
    const char *role = cJSON_GetArraySize(users) == 0 ? "admin" : "operator";
    int user_id = cs_next_seq_locked(store, "user");
    char now_iso[40], exp_iso[40];
    cs_iso_utc_now(now_iso, sizeof(now_iso));
    cs_iso_utc_offset(30LL * 86400LL, exp_iso, sizeof(exp_iso));

    cJSON *user_obj = cJSON_CreateObject();
    cJSON *sess = cJSON_CreateObject();
    cJSON *resp = cJSON_CreateObject();
    cJSON *pub = user_public_json(user_obj);
    if (!user_obj || !sess || !resp || !pub) {
        cJSON_Delete(user_obj);
        cJSON_Delete(sess);
        cJSON_Delete(resp);
        cJSON_Delete(pub);
        pthread_mutex_unlock(&store->lock);
        *out_err = make_err_json("Memori tidak cukup");
        return 500;
    }
    cJSON_AddNumberToObject(user_obj, "id", user_id);
    cJSON_AddStringToObject(user_obj, "email", clean_email);
    cJSON_AddStringToObject(user_obj, "name", clean_name);
    cJSON_AddStringToObject(user_obj, "passwordHash", pw_hash);
    cJSON_AddStringToObject(user_obj, "role", role);
    cJSON_AddStringToObject(user_obj, "createdAt", now_iso);
    cJSON_AddItemToArray(users, user_obj);

    cs_get_or_create_cam_cfg_locked(store, user_id, NULL);
    prune_expired_sessions_locked(store);

    char raw_token[65], token_hash[65];
    cs_random_hex(32, raw_token, sizeof(raw_token));
    cs_sha256_hex(raw_token, token_hash);
    cJSON_AddNumberToObject(sess, "id", cs_next_seq_locked(store, "session"));
    cJSON_AddNumberToObject(sess, "userId", user_id);
    cJSON_AddStringToObject(sess, "tokenHash", token_hash);
    cJSON_AddStringToObject(sess, "expiresAt", exp_iso);
    cJSON_AddStringToObject(sess, "createdAt", now_iso);
    cJSON_AddItemToArray(cJSON_GetObjectItemCaseSensitive(store->db, "sessions"), sess);

    cs_save_db_locked(store);
    cJSON_Delete(pub);
    pub = user_public_json(user_obj);
    cJSON_AddStringToObject(resp, "token", raw_token);
    cJSON_AddItemToObject(resp, "user", pub);
    *out_json = cJSON_PrintUnformatted(resp);
    cJSON_Delete(resp);
    pthread_mutex_unlock(&store->lock);
    CS_LOGI("AUTH", "Registered user id=%d role=%s", user_id, role);
    if (!*out_json) {
        *out_err = make_err_json("Memori tidak cukup");
        return 500;
    }
    return 201;
}

int cs_store_login(cs_store_t *store, const char *email, const char *password,
                   char **out_json, char **out_err) {
    if (out_json) *out_json = NULL;
    if (out_err) *out_err = NULL;
    if (!store || !out_json || !out_err) return 500;
    char clean_email[128];
    trim_str_copy(email, clean_email, sizeof(clean_email), 120, true);
    if (!clean_email[0] || !password || !password[0]) {
        *out_err = make_err_json("Email dan kata sandi wajib diisi");
        return 400;
    }

    pthread_mutex_lock(&store->lock);
    cJSON *users = cJSON_GetObjectItemCaseSensitive(store->db, "users");
    cJSON *found = NULL, *u = NULL;
    cJSON_ArrayForEach(u, users) {
        cJSON *ue = cJSON_GetObjectItemCaseSensitive(u, "email");
        if (cJSON_IsString(ue) && strcmp(ue->valuestring, clean_email) == 0) {
            found = u;
            break;
        }
    }
    cJSON *ph = found ? cJSON_GetObjectItemCaseSensitive(found, "passwordHash") : NULL;
    if (!found || !cJSON_IsString(ph) || !cs_verify_password(password, ph->valuestring)) {
        pthread_mutex_unlock(&store->lock);
        CS_LOGW("AUTH", "Rejected login attempt (invalid credentials)");
        *out_err = make_err_json("Email atau kata sandi salah");
        return 401;
    }
    int user_id = cs_jint(found, "id", 0);
    if (user_id <= 0) {
        pthread_mutex_unlock(&store->lock);
        *out_err = make_err_json("Data pengguna tidak valid");
        return 500;
    }
    cs_get_or_create_cam_cfg_locked(store, user_id, NULL);
    prune_expired_sessions_locked(store);

    char raw_token[65], token_hash[65], now_iso[40], exp_iso[40];
    cs_random_hex(32, raw_token, sizeof(raw_token));
    cs_sha256_hex(raw_token, token_hash);
    cs_iso_utc_now(now_iso, sizeof(now_iso));
    cs_iso_utc_offset(30LL * 86400LL, exp_iso, sizeof(exp_iso));

    cJSON *sess = cJSON_CreateObject();
    cJSON *resp = cJSON_CreateObject();
    cJSON *pub = user_public_json(found);
    if (!sess || !resp || !pub) {
        cJSON_Delete(sess);
        cJSON_Delete(resp);
        cJSON_Delete(pub);
        pthread_mutex_unlock(&store->lock);
        *out_err = make_err_json("Memori tidak cukup");
        return 500;
    }
    cJSON_AddNumberToObject(sess, "id", cs_next_seq_locked(store, "session"));
    cJSON_AddNumberToObject(sess, "userId", user_id);
    cJSON_AddStringToObject(sess, "tokenHash", token_hash);
    cJSON_AddStringToObject(sess, "expiresAt", exp_iso);
    cJSON_AddStringToObject(sess, "createdAt", now_iso);
    cJSON_AddItemToArray(cJSON_GetObjectItemCaseSensitive(store->db, "sessions"), sess);
    cs_save_db_locked(store);

    cJSON_AddStringToObject(resp, "token", raw_token);
    cJSON_AddItemToObject(resp, "user", pub);
    *out_json = cJSON_PrintUnformatted(resp);
    cJSON_Delete(resp);
    pthread_mutex_unlock(&store->lock);
    CS_LOGI("AUTH", "Login success user_id=%d", user_id);
    if (!*out_json) {
        *out_err = make_err_json("Memori tidak cukup");
        return 500;
    }
    return 200;
}

int cs_store_logout(cs_store_t *store, const char *bearer_token,
                    char **out_json, char **out_err) {
    if (out_json) *out_json = NULL;
    if (out_err) *out_err = NULL;
    if (!store || !out_json || !out_err) return 500;
    pthread_mutex_lock(&store->lock);
    char th[65];
    cJSON *u = cs_auth_user_locked(store, bearer_token, th, sizeof(th));
    if (!u) {
        pthread_mutex_unlock(&store->lock);
        *out_err = make_err_json("Sesi tidak valid");
        return 401;
    }
    int uid = cs_jint(u, "id", 0);
    cJSON *sessions = cJSON_GetObjectItemCaseSensitive(store->db, "sessions");
    for (int i = cJSON_GetArraySize(sessions) - 1; i >= 0; i--) {
        cJSON *s = cJSON_GetArrayItem(sessions, i);
        cJSON *sth = cJSON_GetObjectItemCaseSensitive(s, "tokenHash");
        if (cJSON_IsString(sth) && cs_constant_time_eq(sth->valuestring, th)) {
            cJSON_DeleteItemFromArray(sessions, i);
        }
    }
    cs_save_db_locked(store);
    pthread_mutex_unlock(&store->lock);
    CS_LOGI("AUTH", "Logout user_id=%d", uid);
    *out_json = strdup("{\"ok\":true}");
    return 200;
}

bool cs_store_authenticate_token(cs_store_t *store, const char *bearer_token,
                                 cs_user_info_t *out_user) {
    pthread_mutex_lock(&store->lock);
    cJSON *u = cs_auth_user_locked(store, bearer_token, NULL, 0);
    if (!u) {
        pthread_mutex_unlock(&store->lock);
        return false;
    }
    if (out_user) {
        out_user->id = cs_jint(u, "id", 0);
        cs_strlcpy(out_user->email, cs_jstr(u, "email", ""), sizeof(out_user->email));
        cs_strlcpy(out_user->name, cs_jstr(u, "name", ""), sizeof(out_user->name));
        cs_strlcpy(out_user->role, cs_jstr(u, "role", "operator"), sizeof(out_user->role));
    }
    pthread_mutex_unlock(&store->lock);
    return true;
}

int cs_store_get_camera(cs_store_t *store, const char *token, char **out_json) {
    pthread_mutex_lock(&store->lock);
    cJSON *u = cs_auth_user_locked(store, token, NULL, 0);
    if (!u) {
        pthread_mutex_unlock(&store->lock);
        *out_json = make_err_json("Autentikasi diperlukan");
        return 401;
    }
    bool created = false;
    cJSON *cfg = cs_get_or_create_cam_cfg_locked(store, cs_jint(u, "id", 0), &created);
    if (created) cs_save_db_locked(store);
    *out_json = cJSON_PrintUnformatted(cfg);
    pthread_mutex_unlock(&store->lock);
    return 200;
}

int cs_store_update_camera(cs_store_t *store, const char *token, const cJSON *body,
                           char **out_json, char **out_err) {
    (void)out_err;
    pthread_mutex_lock(&store->lock);
    cJSON *u = cs_auth_user_locked(store, token, NULL, 0);
    if (!u) {
        pthread_mutex_unlock(&store->lock);
        *out_json = make_err_json("Autentikasi diperlukan");
        return 401;
    }
    int uid = cs_jint(u, "id", 0);
    cJSON *cfg = cs_get_or_create_cam_cfg_locked(store, uid, NULL);
    if (cJSON_IsObject(body)) {
        char buf[512];
        cJSON *v = cJSON_GetObjectItemCaseSensitive(body, "name");
        if (cJSON_IsString(v)) {
            trim_str_copy(v->valuestring, buf, sizeof(buf), 80, false);
            if (buf[0]) cJSON_ReplaceItemInObjectCaseSensitive(cfg, "name", cJSON_CreateString(buf));
        }
        v = cJSON_GetObjectItemCaseSensitive(body, "wsUrl");
        if (cJSON_IsString(v)) {
            trim_str_copy(v->valuestring, buf, sizeof(buf), 500, false);
            cJSON_ReplaceItemInObjectCaseSensitive(cfg, "wsUrl", cJSON_CreateString(buf));
        }
        v = cJSON_GetObjectItemCaseSensitive(body, "mjpegUrl");
        if (cJSON_IsString(v)) {
            trim_str_copy(v->valuestring, buf, sizeof(buf), 500, false);
            cJSON_ReplaceItemInObjectCaseSensitive(cfg, "mjpegUrl", cJSON_CreateString(buf));
        }
        v = cJSON_GetObjectItemCaseSensitive(body, "modelName");
        if (cJSON_IsString(v)) {
            trim_str_copy(v->valuestring, buf, sizeof(buf), 80, false);
            if (buf[0]) cJSON_ReplaceItemInObjectCaseSensitive(cfg, "modelName", cJSON_CreateString(buf));
        }
        v = cJSON_GetObjectItemCaseSensitive(body, "coordFormat");
        if (cJSON_IsString(v)) {
            cJSON_ReplaceItemInObjectCaseSensitive(cfg, "coordFormat",
                cJSON_CreateString(cs_coord_format_wire(cs_parse_coord_format(v->valuestring))));
        }
        v = cJSON_GetObjectItemCaseSensitive(body, "confidenceThreshold");
        if (cJSON_IsNumber(v) && isfinite(v->valuedouble)) {
            double ct = v->valuedouble;
            if (ct < 0.1) ct = 0.1;
            if (ct > 0.99) ct = 0.99;
            cJSON_ReplaceItemInObjectCaseSensitive(cfg, "confidenceThreshold", cJSON_CreateNumber(ct));
        }
        v = cJSON_GetObjectItemCaseSensitive(body, "targetBoxCapacity");
        if (cJSON_IsNumber(v) && isfinite(v->valuedouble)) {
            int cap = (int)llround(v->valuedouble);
            if (cap < 1) cap = 1;
            if (cap > 2000) cap = 2000;
            cJSON_ReplaceItemInObjectCaseSensitive(cfg, "targetBoxCapacity", cJSON_CreateNumber(cap));
        }
        cJSON *jdir = cJSON_GetObjectItemCaseSensitive(body, "lineDirection");
        cJSON *jori = cJSON_GetObjectItemCaseSensitive(body, "lineOrientation");
        if (cJSON_IsString(jdir) && (
            strcmp(jdir->valuestring, "top_to_bottom") == 0 ||
            strcmp(jdir->valuestring, "bottom_to_top") == 0 ||
            strcmp(jdir->valuestring, "left_to_right") == 0 ||
            strcmp(jdir->valuestring, "right_to_left") == 0)) {
            cs_line_direction_t dir = cs_parse_direction(jdir->valuestring, CS_ORIENT_HORIZONTAL);
            cs_line_orientation_t ori = cs_orientation_for_direction(dir);
            cJSON_ReplaceItemInObjectCaseSensitive(cfg, "lineDirection", cJSON_CreateString(cs_direction_wire(dir)));
            cJSON_ReplaceItemInObjectCaseSensitive(cfg, "lineOrientation", cJSON_CreateString(cs_orientation_wire(ori)));
        } else if (cJSON_IsString(jori) && (
            strcmp(jori->valuestring, "vertical") == 0 || strcmp(jori->valuestring, "horizontal") == 0)) {
            cs_line_orientation_t ori = cs_parse_orientation(jori->valuestring);
            cs_line_direction_t dir = (ori == CS_ORIENT_VERTICAL) ? CS_DIR_LEFT_TO_RIGHT : CS_DIR_TOP_TO_BOTTOM;
            cJSON_ReplaceItemInObjectCaseSensitive(cfg, "lineOrientation", cJSON_CreateString(cs_orientation_wire(ori)));
            cJSON_ReplaceItemInObjectCaseSensitive(cfg, "lineDirection", cJSON_CreateString(cs_direction_wire(dir)));
        }
        v = cJSON_GetObjectItemCaseSensitive(body, "linePosition");
        if (cJSON_IsNumber(v) && isfinite(v->valuedouble)) {
            double lp = v->valuedouble;
            if (lp < 0.1) lp = 0.1;
            if (lp > 0.9) lp = 0.9;
            cJSON_ReplaceItemInObjectCaseSensitive(cfg, "linePosition", cJSON_CreateNumber(lp));
        }
        char now_iso[40];
        cs_iso_utc_now(now_iso, sizeof(now_iso));
        cJSON_ReplaceItemInObjectCaseSensitive(cfg, "updatedAt", cJSON_CreateString(now_iso));
    }
    cs_save_db_locked(store);
    *out_json = cJSON_PrintUnformatted(cfg);
    pthread_mutex_unlock(&store->lock);
    CS_LOGI("CAMERA", "Updated config user_id=%d", uid);
    if (!*out_json) {
        *out_json = make_err_json("Memori tidak cukup");
        return 500;
    }
    return 200;
}

int cs_store_save_scan_cache(cs_store_t *store, const char *token, const cJSON *devices_arr) {
    pthread_mutex_lock(&store->lock);
    cJSON *u = cs_auth_user_locked(store, token, NULL, 0);
    if (!u) {
        pthread_mutex_unlock(&store->lock);
        return 401;
    }
    int uid = cs_jint(u, "id", 0);
    char key[16];
    snprintf(key, sizeof(key), "%d", uid);
    cJSON *cache = cJSON_GetObjectItemCaseSensitive(store->db, "discoveredCamerasCache");
    cJSON *user_cache = cJSON_CreateObject();
    const cJSON *dev = NULL;
    cJSON_ArrayForEach(dev, devices_arr) {
        cJSON *did = cJSON_GetObjectItemCaseSensitive(dev, "deviceId");
        if (cJSON_IsString(did)) {
            cJSON_AddItemToObject(user_cache, did->valuestring, cJSON_Duplicate(dev, true));
        }
    }
    cJSON_DeleteItemFromObjectCaseSensitive(cache, key);
    cJSON_AddItemToObject(cache, key, user_cache);
    cs_save_db_locked(store);
    pthread_mutex_unlock(&store->lock);
    return 200;
}

int cs_store_pair_camera(cs_store_t *store, const char *token, const char *device_id,
                         char **out_json, char **out_err) {
    pthread_mutex_lock(&store->lock);
    cJSON *u = cs_auth_user_locked(store, token, NULL, 0);
    if (!u) {
        pthread_mutex_unlock(&store->lock);
        *out_err = make_err_json("Autentikasi diperlukan");
        return 401;
    }
    int uid = cs_jint(u, "id", 0);
    char key[16];
    snprintf(key, sizeof(key), "%d", uid);
    cJSON *cache = cJSON_GetObjectItemCaseSensitive(store->db, "discoveredCamerasCache");
    cJSON *uc = cJSON_GetObjectItemCaseSensitive(cache, key);
    cJSON *dev = (uc && device_id) ? cJSON_GetObjectItemCaseSensitive(uc, device_id) : NULL;
    if (!dev) {
        pthread_mutex_unlock(&store->lock);
        *out_err = make_err_json("Perangkat kamera tidak ditemukan. Silakan pindai ulang.");
        return 404;
    }
    cJSON *cfg = cs_get_or_create_cam_cfg_locked(store, uid, NULL);
    cJSON *dname = cJSON_GetObjectItemCaseSensitive(dev, "name");
    cJSON *dws = cJSON_GetObjectItemCaseSensitive(dev, "wsUrl");
    cJSON *dmj = cJSON_GetObjectItemCaseSensitive(dev, "mjpegUrl");
    if (cJSON_IsString(dname)) cJSON_ReplaceItemInObjectCaseSensitive(cfg, "name", cJSON_CreateString(dname->valuestring));
    if (cJSON_IsString(dws)) cJSON_ReplaceItemInObjectCaseSensitive(cfg, "wsUrl", cJSON_CreateString(dws->valuestring));
    cJSON_ReplaceItemInObjectCaseSensitive(cfg, "mjpegUrl", cJSON_CreateString(cJSON_IsString(dmj) ? dmj->valuestring : ""));
    cJSON_ReplaceItemInObjectCaseSensitive(cfg, "modelName", cJSON_CreateString("Deteksi DOC Prosotan"));
    char now_iso[40];
    cs_iso_utc_now(now_iso, sizeof(now_iso));
    cJSON_ReplaceItemInObjectCaseSensitive(cfg, "updatedAt", cJSON_CreateString(now_iso));
    cs_save_db_locked(store);
    *out_json = cJSON_PrintUnformatted(cfg);
    pthread_mutex_unlock(&store->lock);
    CS_LOGI("CAMERA", "Paired deviceId=%s user_id=%d", device_id, uid);
    return 200;
}

static int cmp_obj_desc_by_field(const void *a, const void *b, const char *field) {
    const cJSON *ja = *(const cJSON *const *)a;
    const cJSON *jb = *(const cJSON *const *)b;
    const cJSON *fa = cJSON_GetObjectItemCaseSensitive(ja, field);
    const cJSON *fb = cJSON_GetObjectItemCaseSensitive(jb, field);
    const char *sa = cJSON_IsString(fa) ? fa->valuestring : "";
    const char *sb = cJSON_IsString(fb) ? fb->valuestring : "";
    return strcmp(sb, sa);
}

static int cmp_batch_desc(const void *a, const void *b) { return cmp_obj_desc_by_field(a, b, "startedAt"); }
static int cmp_snap_desc(const void *a, const void *b) { return cmp_obj_desc_by_field(a, b, "recordedAt"); }
static int cmp_alert_desc(const void *a, const void *b) { return cmp_obj_desc_by_field(a, b, "createdAt"); }

int cs_store_list_batches(cs_store_t *store, const char *token, char **out_json) {
    pthread_mutex_lock(&store->lock);
    cJSON *u = cs_auth_user_locked(store, token, NULL, 0);
    if (!u) {
        pthread_mutex_unlock(&store->lock);
        *out_json = make_err_json("Autentikasi diperlukan");
        return 401;
    }
    int uid = cs_jint(u, "id", 0);
    cJSON *batches = cJSON_GetObjectItemCaseSensitive(store->db, "batches");
    int total = cJSON_GetArraySize(batches);
    cJSON **items = total > 0 ? (cJSON **)malloc((size_t)total * sizeof(cJSON *)) : NULL;
    if (total > 0 && !items) {
        pthread_mutex_unlock(&store->lock);
        *out_json = make_err_json("Memori tidak cukup");
        return 500;
    }
    int cnt = 0;
    cJSON *b = NULL;
    cJSON_ArrayForEach(b, batches) {
        if (cs_jint(b, "userId", -1) == uid) items[cnt++] = b;
    }
    if (cnt > 1) qsort(items, (size_t)cnt, sizeof(cJSON *), cmp_batch_desc);
    cJSON *arr = cJSON_CreateArray();
    if (!arr) {
        free(items);
        pthread_mutex_unlock(&store->lock);
        *out_json = make_err_json("Memori tidak cukup");
        return 500;
    }
    for (int i = 0; i < cnt && i < 100; i++) cJSON_AddItemToArray(arr, cJSON_Duplicate(items[i], true));
    free(items);
    *out_json = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    pthread_mutex_unlock(&store->lock);
    return 200;
}

int cs_store_create_batch(cs_store_t *store, const char *token, const cJSON *body, char **out_json) {
    pthread_mutex_lock(&store->lock);
    cJSON *u = cs_auth_user_locked(store, token, NULL, 0);
    if (!u) {
        pthread_mutex_unlock(&store->lock);
        *out_json = make_err_json("Autentikasi diperlukan");
        return 401;
    }
    int uid = cs_jint(u, "id", 0);
    char code[80], source[96], strain[96], notes[512];
    char today[16], randhex[8];
    cs_today_compact_utc(today, sizeof(today));
    cs_random_hex(2, randhex, sizeof(randhex));
    unsigned int rnum = (unsigned int)strtoul(randhex, NULL, 16) % 900U + 100U;

    cJSON *jbcode = cJSON_IsObject(body) ? cJSON_GetObjectItemCaseSensitive(body, "batchCode") : NULL;
    trim_str_copy(cJSON_IsString(jbcode) ? jbcode->valuestring : "", code, sizeof(code), 64, false);
    if (!code[0]) snprintf(code, sizeof(code), "SESI-%s-%u", today, rnum);

    cJSON *jsrc = cJSON_IsObject(body) ? cJSON_GetObjectItemCaseSensitive(body, "hatcherySource") : NULL;
    trim_str_copy(cJSON_IsString(jsrc) ? jsrc->valuestring : "", source, sizeof(source), 80, false);
    if (!source[0]) cs_strlcpy(source, "Prosotan Jalur 1", sizeof(source));

    cJSON *jstr = cJSON_IsObject(body) ? cJSON_GetObjectItemCaseSensitive(body, "strain") : NULL;
    trim_str_copy(cJSON_IsString(jstr) ? jstr->valuestring : "", strain, sizeof(strain), 80, false);
    if (!strain[0]) cs_strlcpy(strain, "Broiler Cobb 500", sizeof(strain));

    cJSON *jnotes = cJSON_IsObject(body) ? cJSON_GetObjectItemCaseSensitive(body, "notes") : NULL;
    trim_str_copy(cJSON_IsString(jnotes) ? jnotes->valuestring : "", notes, sizeof(notes), 500, false);

    cJSON *jtgt = cJSON_IsObject(body) ? cJSON_GetObjectItemCaseSensitive(body, "targetCount") : NULL;
    int target = cJSON_IsNumber(jtgt) && isfinite(jtgt->valuedouble) ? (int)llround(jtgt->valuedouble) : 100;
    if (target < 1) target = 1;
    if (target > 2000) target = 2000;

    cJSON *jact = cJSON_IsObject(body) ? cJSON_GetObjectItemCaseSensitive(body, "activate") : NULL;
    bool activate = !cJSON_IsFalse(jact);

    char now_iso[40];
    cs_iso_utc_now(now_iso, sizeof(now_iso));
    cJSON *batches = cJSON_GetObjectItemCaseSensitive(store->db, "batches");
    if (activate) {
        cJSON *b = NULL;
        cJSON_ArrayForEach(b, batches) {
            cJSON *buid = cJSON_GetObjectItemCaseSensitive(b, "userId");
            cJSON *bst = cJSON_GetObjectItemCaseSensitive(b, "status");
            if (cJSON_IsNumber(buid) && (int)buid->valuedouble == uid &&
                cJSON_IsString(bst) && strcmp(bst->valuestring, "active") == 0) {
                cJSON_ReplaceItemInObjectCaseSensitive(b, "status", cJSON_CreateString("completed"));
                cJSON_ReplaceItemInObjectCaseSensitive(b, "completedAt", cJSON_CreateString(now_iso));
            }
        }
    }

    int batch_id = cs_next_seq_locked(store, "batch");
    cJSON *created = cJSON_CreateObject();
    if (!created) {
        pthread_mutex_unlock(&store->lock);
        *out_json = make_err_json("Memori tidak cukup");
        return 500;
    }
    cJSON_AddNumberToObject(created, "id", batch_id);
    cJSON_AddNumberToObject(created, "userId", uid);
    cJSON_AddStringToObject(created, "batchCode", code);
    cJSON_AddStringToObject(created, "hatcherySource", source);
    cJSON_AddStringToObject(created, "strain", strain);
    cJSON_AddNumberToObject(created, "targetCount", target);
    cJSON_AddNumberToObject(created, "countedTotal", 0);
    cJSON_AddNumberToObject(created, "avgConfidence", 0.0);
    cJSON_AddStringToObject(created, "status", "active");
    cJSON_AddStringToObject(created, "notes", notes);
    cJSON_AddStringToObject(created, "startedAt", now_iso);
    cJSON_AddNullToObject(created, "completedAt");
    cJSON_AddItemToArray(batches, created);

    cs_save_db_locked(store);
    *out_json = cJSON_PrintUnformatted(created);
    pthread_mutex_unlock(&store->lock);
    CS_LOGI("BATCH", "Created batch id=%d user_id=%d target=%d code=%s", batch_id, uid, target, code);
    return 201;
}

int cs_store_update_batch(cs_store_t *store, const char *token, int batch_id,
                          const cJSON *body, char **out_json, char **out_err) {
    if (batch_id <= 0) {
        *out_err = make_err_json("ID batch tidak valid");
        return 400;
    }
    pthread_mutex_lock(&store->lock);
    cJSON *u = cs_auth_user_locked(store, token, NULL, 0);
    if (!u) {
        pthread_mutex_unlock(&store->lock);
        *out_err = make_err_json("Autentikasi diperlukan");
        return 401;
    }
    int uid = cs_jint(u, "id", 0);
    if (uid <= 0) {
        pthread_mutex_unlock(&store->lock);
        *out_err = make_err_json("Data pengguna tidak valid");
        return 500;
    }
    cJSON *batches = cJSON_GetObjectItemCaseSensitive(store->db, "batches");
    cJSON *found = NULL, *b = NULL;
    cJSON_ArrayForEach(b, batches) {
        cJSON *bid = cJSON_GetObjectItemCaseSensitive(b, "id");
        cJSON *buid = cJSON_GetObjectItemCaseSensitive(b, "userId");
        if (cJSON_IsNumber(bid) && (int)bid->valuedouble == batch_id &&
            cJSON_IsNumber(buid) && (int)buid->valuedouble == uid) {
            found = b;
            break;
        }
    }
    if (!found) {
        pthread_mutex_unlock(&store->lock);
        *out_err = make_err_json("Batch tidak ditemukan");
        return 404;
    }

    char now_iso[40];
    cs_iso_utc_now(now_iso, sizeof(now_iso));
    if (cJSON_IsObject(body)) {
        cJSON *jst = cJSON_GetObjectItemCaseSensitive(body, "status");
        if (cJSON_IsString(jst)) {
            const char *st = jst->valuestring;
            if (strcmp(st, "active") == 0) {
                cJSON_ArrayForEach(b, batches) {
                    cJSON *oid = cJSON_GetObjectItemCaseSensitive(b, "id");
                    cJSON *ouid = cJSON_GetObjectItemCaseSensitive(b, "userId");
                    cJSON *ost = cJSON_GetObjectItemCaseSensitive(b, "status");
                    if (cJSON_IsNumber(ouid) && (int)ouid->valuedouble == uid &&
                        cJSON_IsNumber(oid) && (int)oid->valuedouble != batch_id &&
                        cJSON_IsString(ost) && strcmp(ost->valuestring, "active") == 0) {
                        cJSON_ReplaceItemInObjectCaseSensitive(b, "status", cJSON_CreateString("completed"));
                        cJSON_ReplaceItemInObjectCaseSensitive(b, "completedAt", cJSON_CreateString(now_iso));
                    }
                }
                cJSON_ReplaceItemInObjectCaseSensitive(found, "status", cJSON_CreateString("active"));
                cJSON_ReplaceItemInObjectCaseSensitive(found, "completedAt", cJSON_CreateNull());
            } else if (strcmp(st, "completed") == 0 || strcmp(st, "flagged") == 0) {
                cJSON_ReplaceItemInObjectCaseSensitive(found, "status", cJSON_CreateString(st));
                cJSON *ca = cJSON_GetObjectItemCaseSensitive(found, "completedAt");
                if (strcmp(st, "completed") == 0 && (!ca || cJSON_IsNull(ca))) {
                    cJSON_ReplaceItemInObjectCaseSensitive(found, "completedAt", cJSON_CreateString(now_iso));
                }
            }
        }
        cJSON *jnotes = cJSON_GetObjectItemCaseSensitive(body, "notes");
        if (cJSON_IsString(jnotes)) {
            char notes[512];
            trim_str_copy(jnotes->valuestring, notes, sizeof(notes), 500, false);
            cJSON_ReplaceItemInObjectCaseSensitive(found, "notes", cJSON_CreateString(notes));
        }
        cJSON *jct = cJSON_GetObjectItemCaseSensitive(body, "countedTotal");
        if (cJSON_IsNumber(jct) && isfinite(jct->valuedouble)) {
            int val = (int)llround(jct->valuedouble);
            if (val < 0) val = 0;
            cJSON_ReplaceItemInObjectCaseSensitive(found, "countedTotal", cJSON_CreateNumber(val));
            if (val == 0) {
                cs_clear_batch_tracks_locked(store, uid, batch_id);
            }
        }
    }
    cs_save_db_locked(store);
    *out_json = cJSON_PrintUnformatted(found);
    pthread_mutex_unlock(&store->lock);
    CS_LOGI("BATCH", "Updated batch id=%d user_id=%d", batch_id, uid);
    return 200;
}

int cs_store_delete_batch(cs_store_t *store, const char *token, int batch_id,
                          char **out_json, char **out_err) {
    if (batch_id <= 0) {
        *out_err = make_err_json("ID batch tidak valid");
        return 400;
    }
    pthread_mutex_lock(&store->lock);
    cJSON *u = cs_auth_user_locked(store, token, NULL, 0);
    if (!u) {
        pthread_mutex_unlock(&store->lock);
        *out_err = make_err_json("Autentikasi diperlukan");
        return 401;
    }
    int uid = cs_jint(u, "id", 0);
    if (uid <= 0) {
        pthread_mutex_unlock(&store->lock);
        *out_err = make_err_json("Data pengguna tidak valid");
        return 500;
    }
    cJSON *batches = cJSON_GetObjectItemCaseSensitive(store->db, "batches");
    int deleted = 0;
    for (int i = cJSON_GetArraySize(batches) - 1; i >= 0; i--) {
        cJSON *b = cJSON_GetArrayItem(batches, i);
        cJSON *bid = cJSON_GetObjectItemCaseSensitive(b, "id");
        cJSON *buid = cJSON_GetObjectItemCaseSensitive(b, "userId");
        if (cJSON_IsNumber(bid) && (int)bid->valuedouble == batch_id &&
            cJSON_IsNumber(buid) && (int)buid->valuedouble == uid) {
            cJSON_DeleteItemFromArray(batches, i);
            deleted++;
        }
    }
    cs_clear_batch_tracks_locked(store, uid, batch_id);
    cs_save_db_locked(store);
    pthread_mutex_unlock(&store->lock);
    CS_LOGI("BATCH", "Deleted batch id=%d user_id=%d removed=%d", batch_id, uid, deleted);
    *out_json = strdup("{\"ok\":true}");
    return 200;
}

int cs_store_list_snapshots(cs_store_t *store, const char *token, int limit, char **out_json) {
    if (limit < 1) limit = 50;
    if (limit > 200) limit = 200;
    pthread_mutex_lock(&store->lock);
    cJSON *u = cs_auth_user_locked(store, token, NULL, 0);
    if (!u) {
        pthread_mutex_unlock(&store->lock);
        *out_json = make_err_json("Autentikasi diperlukan");
        return 401;
    }
    int uid = cs_jint(u, "id", 0);
    cJSON *snaps = cJSON_GetObjectItemCaseSensitive(store->db, "detectionSnapshots");
    int total = cJSON_GetArraySize(snaps);
    cJSON **items = total > 0 ? (cJSON **)malloc((size_t)total * sizeof(cJSON *)) : NULL;
    if (total > 0 && !items) {
        pthread_mutex_unlock(&store->lock);
        *out_json = make_err_json("Memori tidak cukup");
        return 500;
    }
    int cnt = 0;
    cJSON *s = NULL;
    cJSON_ArrayForEach(s, snaps) {
        if (cs_jint(s, "userId", -1) == uid) items[cnt++] = s;
    }
    if (cnt > 1) qsort(items, (size_t)cnt, sizeof(cJSON *), cmp_snap_desc);
    cJSON *arr = cJSON_CreateArray();
    if (!arr) {
        free(items);
        pthread_mutex_unlock(&store->lock);
        *out_json = make_err_json("Memori tidak cukup");
        return 500;
    }
    for (int i = 0; i < cnt && i < limit; i++) cJSON_AddItemToArray(arr, cJSON_Duplicate(items[i], true));
    free(items);
    *out_json = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    pthread_mutex_unlock(&store->lock);
    if (!*out_json) {
        *out_json = make_err_json("Memori tidak cukup");
        return 500;
    }
    return 200;
}

typedef struct {
    char *data;
    size_t len;
    size_t cap;
    bool oom;
} cs_csv_buf_t;

static void csv_ensure(cs_csv_buf_t *b, size_t extra) {
    if (b->oom) return;
    if (b->len + extra + 1 <= b->cap) return;
    size_t ncap = b->cap ? b->cap : 512;
    while (ncap < b->len + extra + 1) {
        if (ncap > (size_t)64 * 1024 * 1024) { b->oom = true; return; }
        ncap *= 2;
    }
    char *nd = (char *)realloc(b->data, ncap);
    if (!nd) { b->oom = true; return; }
    b->data = nd;
    b->cap = ncap;
}

static void csv_appendf(cs_csv_buf_t *b, const char *fmt, ...) {
    if (b->oom) return;
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int need = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (need < 0) { va_end(ap2); b->oom = true; return; }
    csv_ensure(b, (size_t)need);
    if (!b->oom) {
        vsnprintf(b->data + b->len, b->cap - b->len, fmt, ap2);
        b->len += (size_t)need;
    }
    va_end(ap2);
}

static void csv_append_field(cs_csv_buf_t *b, const char *val) {
    if (b->oom) return;
    const char *s = val ? val : "";
    bool needs_quote = false;
    for (const char *p = s; *p; p++) {
        if (*p == ',' || *p == '"' || *p == '\n' || *p == '\r') {
            needs_quote = true;
            break;
        }
    }
    if (!needs_quote) {
        csv_appendf(b, "%s", s);
        return;
    }
    csv_ensure(b, strlen(s) * 2 + 2);
    if (b->oom) return;
    b->data[b->len++] = '"';
    for (const char *p = s; *p; p++) {
        if (*p == '"') b->data[b->len++] = '"';
        b->data[b->len++] = *p;
    }
    b->data[b->len++] = '"';
    b->data[b->len] = '\0';
}

int cs_store_export_csv(cs_store_t *store, const char *token, char **out_csv,
                        char *out_filename, size_t fn_cap) {
    pthread_mutex_lock(&store->lock);
    cJSON *u = cs_auth_user_locked(store, token, NULL, 0);
    if (!u) {
        pthread_mutex_unlock(&store->lock);
        *out_csv = make_err_json("Autentikasi diperlukan");
        return 401;
    }
    int uid = cs_jint(u, "id", 0);
    cJSON *snaps = cJSON_GetObjectItemCaseSensitive(store->db, "detectionSnapshots");
    int total = cJSON_GetArraySize(snaps);
    cJSON **items = total > 0 ? (cJSON **)malloc((size_t)total * sizeof(cJSON *)) : NULL;
    if (total > 0 && !items) {
        pthread_mutex_unlock(&store->lock);
        *out_csv = make_err_json("Memori tidak cukup");
        return 500;
    }
    int cnt = 0;
    cJSON *s = NULL;
    cJSON_ArrayForEach(s, snaps) {
        if (cs_jint(s, "userId", -1) == uid) items[cnt++] = s;
    }
    if (cnt > 1) qsort(items, (size_t)cnt, sizeof(cJSON *), cmp_snap_desc);
    int rows = cnt < 1000 ? cnt : 1000;

    cs_csv_buf_t cb = {0};
    csv_appendf(&cb, "id,recorded_at,batch_id,total_count,avg_confidence_pct,inference_ms,fps,source\n");
    for (int i = 0; i < rows && !cb.oom; i++) {
        cJSON *r = items[i];
        int id = cs_jint(r, "id", 0);
        cJSON *bid = cJSON_GetObjectItemCaseSensitive(r, "batchId");
        char bid_str[24] = "";
        if (cJSON_IsNumber(bid) && isfinite(bid->valuedouble)) {
            snprintf(bid_str, sizeof(bid_str), "%d", (int)bid->valuedouble);
        }
        csv_appendf(&cb, "%s%d,", i > 0 ? "\n" : "", id);
        csv_append_field(&cb, cs_jstr(r, "recordedAt", ""));
        csv_appendf(&cb, ",%s,%d,%.1f,%.1f,%.1f,",
                    bid_str,
                    cs_jint(r, "totalCount", 0),
                    cs_jdbl(r, "avgConfidence", 0.0),
                    cs_jdbl(r, "inferenceMs", 0.0),
                    cs_jdbl(r, "fps", 0.0));
        csv_append_field(&cb, cs_jstr(r, "source", "recamera_ws"));
    }
    free(items);
    if (cb.oom || !cb.data) {
        free(cb.data);
        pthread_mutex_unlock(&store->lock);
        *out_csv = make_err_json("Gagal menyusun CSV");
        return 500;
    }
    if (out_filename && fn_cap > 0) {
        char today[16];
        cs_local_date_key_from_ms(cs_now_ms(), today, sizeof(today));
        snprintf(out_filename, fn_cap, "chicksight-doc-log-%s.csv", today);
    }
    *out_csv = cb.data;
    pthread_mutex_unlock(&store->lock);
    return 200;
}

int cs_store_list_alerts(cs_store_t *store, const char *token, char **out_json) {
    pthread_mutex_lock(&store->lock);
    cJSON *u = cs_auth_user_locked(store, token, NULL, 0);
    if (!u) {
        pthread_mutex_unlock(&store->lock);
        *out_json = make_err_json("Autentikasi diperlukan");
        return 401;
    }
    int uid = cs_jint(u, "id", 0);
    cJSON *alerts = cJSON_GetObjectItemCaseSensitive(store->db, "alerts");
    int total = cJSON_GetArraySize(alerts);
    cJSON **items = total > 0 ? (cJSON **)malloc((size_t)total * sizeof(cJSON *)) : NULL;
    if (total > 0 && !items) {
        pthread_mutex_unlock(&store->lock);
        *out_json = make_err_json("Memori tidak cukup");
        return 500;
    }
    int cnt = 0;
    cJSON *a = NULL;
    cJSON_ArrayForEach(a, alerts) {
        if (cs_jint(a, "userId", -1) == uid) items[cnt++] = a;
    }
    if (cnt > 1) qsort(items, (size_t)cnt, sizeof(cJSON *), cmp_alert_desc);
    cJSON *arr = cJSON_CreateArray();
    if (!arr) {
        free(items);
        pthread_mutex_unlock(&store->lock);
        *out_json = make_err_json("Memori tidak cukup");
        return 500;
    }
    for (int i = 0; i < cnt && i < 30; i++) cJSON_AddItemToArray(arr, cJSON_Duplicate(items[i], true));
    free(items);
    *out_json = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    pthread_mutex_unlock(&store->lock);
    if (!*out_json) {
        *out_json = make_err_json("Memori tidak cukup");
        return 500;
    }
    return 200;
}

int cs_store_mark_all_alerts_read(cs_store_t *store, const char *token, char **out_json) {
    pthread_mutex_lock(&store->lock);
    cJSON *u = cs_auth_user_locked(store, token, NULL, 0);
    if (!u) {
        pthread_mutex_unlock(&store->lock);
        *out_json = make_err_json("Autentikasi diperlukan");
        return 401;
    }
    int uid = cs_jint(u, "id", 0);
    cJSON *alerts = cJSON_GetObjectItemCaseSensitive(store->db, "alerts");
    cJSON *a = NULL;
    cJSON_ArrayForEach(a, alerts) {
        if (cs_jint(a, "userId", -1) == uid) {
            cJSON_ReplaceItemInObjectCaseSensitive(a, "isRead", cJSON_CreateBool(true));
        }
    }
    cs_save_db_locked(store);
    pthread_mutex_unlock(&store->lock);
    *out_json = strdup("{\"ok\":true}");
    return 200;
}

int cs_store_get_dashboard(cs_store_t *store, const char *token, char **out_json) {
    pthread_mutex_lock(&store->lock);
    cJSON *u = cs_auth_user_locked(store, token, NULL, 0);
    if (!u) {
        pthread_mutex_unlock(&store->lock);
        *out_json = make_err_json("Autentikasi diperlukan");
        return 401;
    }
    int uid = cs_jint(u, "id", 0);
    bool cfg_created = false;
    cJSON *cfg = cs_get_or_create_cam_cfg_locked(store, uid, &cfg_created);

    cJSON *batches = cJSON_GetObjectItemCaseSensitive(store->db, "batches");
    int nb_max = cJSON_GetArraySize(batches);
    cJSON **u_batches = nb_max > 0 ? (cJSON **)malloc((size_t)nb_max * sizeof(cJSON *)) : NULL;
    if (nb_max > 0 && !u_batches) {
        pthread_mutex_unlock(&store->lock);
        *out_json = make_err_json("Memori tidak cukup");
        return 500;
    }
    int nb = 0;
    cJSON *b = NULL;
    cJSON_ArrayForEach(b, batches) {
        if (cs_jint(b, "userId", -1) == uid) u_batches[nb++] = b;
    }
    if (nb > 1) qsort(u_batches, (size_t)nb, sizeof(cJSON *), cmp_batch_desc);
    cJSON *active_batch = NULL;
    for (int i = 0; i < nb; i++) {
        if (strcmp(cs_jstr(u_batches[i], "status", ""), "active") == 0) {
            active_batch = u_batches[i];
            break;
        }
    }

    cJSON *snaps = cJSON_GetObjectItemCaseSensitive(store->db, "detectionSnapshots");
    int ns_max = cJSON_GetArraySize(snaps);
    cJSON **u_snaps = ns_max > 0 ? (cJSON **)malloc((size_t)ns_max * sizeof(cJSON *)) : NULL;
    if (ns_max > 0 && !u_snaps) {
        free(u_batches);
        pthread_mutex_unlock(&store->lock);
        *out_json = make_err_json("Memori tidak cukup");
        return 500;
    }
    int ns = 0;
    cJSON *s = NULL;
    cJSON_ArrayForEach(s, snaps) {
        if (cs_jint(s, "userId", -1) == uid) u_snaps[ns++] = s;
    }
    if (ns > 1) qsort(u_snaps, (size_t)ns, sizeof(cJSON *), cmp_snap_desc);
    int lim_snaps = ns < 60 ? ns : 60;

    cJSON *alerts = cJSON_GetObjectItemCaseSensitive(store->db, "alerts");
    int na_max = cJSON_GetArraySize(alerts);
    cJSON **u_alerts = na_max > 0 ? (cJSON **)malloc((size_t)na_max * sizeof(cJSON *)) : NULL;
    if (na_max > 0 && !u_alerts) {
        free(u_batches);
        free(u_snaps);
        pthread_mutex_unlock(&store->lock);
        *out_json = make_err_json("Memori tidak cukup");
        return 500;
    }
    int na = 0;
    cJSON *a = NULL;
    cJSON_ArrayForEach(a, alerts) {
        if (cs_jint(a, "userId", -1) == uid) u_alerts[na++] = a;
    }
    if (na > 1) qsort(u_alerts, (size_t)na, sizeof(cJSON *), cmp_alert_desc);
    int lim_alerts = na < 20 ? na : 20;

    char today_key[16];
    cs_local_date_key_from_ms(cs_now_ms(), today_key, sizeof(today_key));
    int today_total = 0;

    char day_keys[7][16];
    char day_labels[7][24];
    int day_total[7] = {0}, day_batches[7] = {0}, day_samples[7] = {0};
    for (int i = 0; i < 7; i++) {
        cs_local_date_key_offset(i - 6, day_keys[i], sizeof(day_keys[i]),
                                  day_labels[i], sizeof(day_labels[i]));
    }
    for (int i = 0; i < nb; i++) {
        const char *sa = cs_jstr(u_batches[i], "startedAt", NULL);
        int cval = cs_jint(u_batches[i], "countedTotal", 0);
        int64_t ms = 0;
        if (sa && cs_parse_iso_ms(sa, &ms)) {
            char dk[16];
            cs_local_date_key_from_ms(ms, dk, sizeof(dk));
            if (strcmp(dk, today_key) == 0) today_total += cval;
            for (int d = 0; d < 7; d++) {
                if (strcmp(dk, day_keys[d]) == 0) {
                    day_total[d] += cval;
                    day_batches[d] += 1;
                    day_samples[d] += 1;
                }
            }
        }
    }
    if (nb == 0 && lim_snaps > 0) {
        for (int i = 0; i < lim_snaps; i++) {
            const char *ra = cs_jstr(u_snaps[i], "recordedAt", NULL);
            int tval = cs_jint(u_snaps[i], "totalCount", 0);
            int64_t ms = 0;
            if (ra && cs_parse_iso_ms(ra, &ms)) {
                char dk[16];
                cs_local_date_key_from_ms(ms, dk, sizeof(dk));
                for (int d = 0; d < 7; d++) {
                    if (strcmp(dk, day_keys[d]) == 0) {
                        if (tval > day_total[d]) day_total[d] = tval;
                        day_samples[d] += 1;
                    }
                }
            }
        }
    }

    cJSON *dash = cJSON_CreateObject();
    if (!dash) {
        free(u_batches);
        free(u_snaps);
        free(u_alerts);
        pthread_mutex_unlock(&store->lock);
        *out_json = make_err_json("Memori tidak cukup");
        return 500;
    }
    cJSON_AddItemToObject(dash, "cameraConfig", cJSON_Duplicate(cfg, true));
    cJSON_AddItemToObject(dash, "activeBatch", active_batch ? cJSON_Duplicate(active_batch, true) : cJSON_CreateNull());
    cJSON_AddItemToObject(dash, "latestSnapshot", lim_snaps > 0 ? cJSON_Duplicate(u_snaps[0], true) : cJSON_CreateNull());
    cJSON_AddNumberToObject(dash, "batchesCount", nb);
    cJSON_AddNumberToObject(dash, "todayTotalCounted", today_total);

    cJSON *trend = cJSON_AddArrayToObject(dash, "dailyTrend");
    if (trend) {
        for (int d = 0; d < 7; d++) {
            cJSON *item = cJSON_CreateObject();
            if (!item) continue;
            cJSON_AddStringToObject(item, "date", day_keys[d]);
            cJSON_AddStringToObject(item, "label", day_labels[d]);
            cJSON_AddNumberToObject(item, "total", day_total[d]);
            cJSON_AddNumberToObject(item, "batches", day_batches[d]);
            cJSON_AddNumberToObject(item, "samples", day_samples[d]);
            cJSON_AddItemToArray(trend, item);
        }
    }

    int recent_n = lim_snaps < 24 ? lim_snaps : 24;
    cJSON *recent = cJSON_AddArrayToObject(dash, "recentSnapshots");
    if (recent) {
        for (int i = recent_n - 1; i >= 0; i--) {
            cJSON_AddItemToArray(recent, cJSON_Duplicate(u_snaps[i], true));
        }
    }

    int unread = 0;
    cJSON *alerts_out = cJSON_AddArrayToObject(dash, "alerts");
    for (int i = 0; i < lim_alerts; i++) {
        cJSON *ir = cJSON_GetObjectItemCaseSensitive(u_alerts[i], "isRead");
        if (!cJSON_IsTrue(ir)) unread++;
        if (alerts_out) cJSON_AddItemToArray(alerts_out, cJSON_Duplicate(u_alerts[i], true));
    }
    cJSON_AddNumberToObject(dash, "unreadAlertsCount", unread);

    if (cfg_created) cs_save_db_locked(store);
    free(u_batches);
    free(u_snaps);
    free(u_alerts);
    *out_json = cJSON_PrintUnformatted(dash);
    cJSON_Delete(dash);
    pthread_mutex_unlock(&store->lock);
    if (!*out_json) {
        *out_json = make_err_json("Memori tidak cukup");
        return 500;
    }
    return 200;
}

int cs_store_build_ai_context(cs_store_t *store, const char *token, const cJSON *body,
                              char **out_prompt_json, char **out_err) {
    pthread_mutex_lock(&store->lock);
    cJSON *u = cs_auth_user_locked(store, token, NULL, 0);
    if (!u) {
        pthread_mutex_unlock(&store->lock);
        *out_err = make_err_json("Autentikasi diperlukan");
        return 401;
    }
    int uid = cs_jint(u, "id", 0);
    cJSON *cfg = cs_get_or_create_cam_cfg_locked(store, uid, NULL);
    cJSON *batches = cJSON_GetObjectItemCaseSensitive(store->db, "batches");
    cJSON *active_batch = NULL;
    for (int i = cJSON_GetArraySize(batches) - 1; i >= 0; i--) {
        cJSON *b = cJSON_GetArrayItem(batches, i);
        if (cs_jint(b, "userId", -1) == uid &&
            strcmp(cs_jstr(b, "status", ""), "active") == 0) {
            active_batch = b;
            break;
        }
    }
    cJSON *summary = cJSON_CreateObject();
    if (!summary) {
        pthread_mutex_unlock(&store->lock);
        *out_err = make_err_json("Memori tidak cukup");
        return 500;
    }
    cJSON_AddStringToObject(summary, "camera", cs_jstr(cfg, "name", "Kamera Prosotan 01"));
    cJSON_AddStringToObject(summary, "lineOrientation", cs_jstr(cfg, "lineOrientation", "horizontal"));
    cJSON_AddNumberToObject(summary, "linePosition", cs_jdbl(cfg, "linePosition", 0.55));
    cJSON_AddStringToObject(summary, "lineDirection", cs_jstr(cfg, "lineDirection", "top_to_bottom"));
    cJSON_AddNumberToObject(summary, "targetSessionCapacity", cs_jdbl(cfg, "targetBoxCapacity", 100.0));
    cJSON_AddNumberToObject(summary, "confidenceThreshold", cs_jdbl(cfg, "confidenceThreshold", 0.45));
    cJSON_AddItemToObject(summary, "activeBatch", active_batch ? cJSON_Duplicate(active_batch, true) : cJSON_CreateNull());
    cJSON *lc = cJSON_IsObject(body) ? cJSON_GetObjectItemCaseSensitive(body, "liveCounts") : NULL;
    cJSON_AddItemToObject(summary, "liveCounts", lc ? cJSON_Duplicate(lc, true) : cJSON_CreateNull());

    cJSON *snaps = cJSON_GetObjectItemCaseSensitive(store->db, "detectionSnapshots");
    cJSON *recent = cJSON_AddArrayToObject(summary, "recentSnapshots");
    int collected = 0;
    for (int i = cJSON_GetArraySize(snaps) - 1; i >= 0 && collected < 10 && recent; i--) {
        cJSON *s = cJSON_GetArrayItem(snaps, i);
        if (cs_jint(s, "userId", -1) == uid) {
            cJSON *item = cJSON_CreateObject();
            if (!item) continue;
            cJSON_AddStringToObject(item, "recordedAt", cs_jstr(s, "recordedAt", ""));
            cJSON_AddNumberToObject(item, "totalCount", cs_jint(s, "totalCount", 0));
            cJSON_AddNumberToObject(item, "avgConfidence", cs_jdbl(s, "avgConfidence", 0.0));
            cJSON_AddNumberToObject(item, "fps", cs_jdbl(s, "fps", 0.0));
            cJSON_AddItemToArray(recent, item);
            collected++;
        }
    }
    *out_prompt_json = cJSON_Print(summary);
    cJSON_Delete(summary);
    pthread_mutex_unlock(&store->lock);
    if (!*out_prompt_json) {
        *out_err = make_err_json("Memori tidak cukup");
        return 500;
    }
    return 200;
}
