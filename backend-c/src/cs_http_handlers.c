#include "cs_http_internal.h"
#include "cs_common.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#if defined(CHICKSIGHT_USE_LIBCURL) && CHICKSIGHT_USE_LIBCURL
#include <curl/curl.h>
#endif

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void url_decode(const char *src, size_t len, char *dst, size_t cap) {
    size_t oi = 0;
    for (size_t i = 0; i < len && oi + 1 < cap; i++) {
        if (src[i] == '+') {
            dst[oi++] = ' ';
        } else if (src[i] == '%' && i + 2 < len) {
            int h1 = hex_val(src[i + 1]);
            int h2 = hex_val(src[i + 2]);
            if (h1 >= 0 && h2 >= 0) {
                dst[oi++] = (char)((h1 << 4) | h2);
                i += 2;
                continue;
            }
            dst[oi++] = src[i];
        } else {
            dst[oi++] = src[i];
        }
    }
    dst[oi] = '\0';
}

bool cs_url_query_param(const char *query, const char *key, char *out_val, size_t out_cap) {
    if (!query || !key || !out_val || out_cap == 0) return false;
    out_val[0] = '\0';
    size_t klen = strlen(key);
    const char *p = query;
    while (*p) {
        const char *amp = strchr(p, '&');
        size_t seg_len = amp ? (size_t)(amp - p) : strlen(p);
        const char *eq = memchr(p, '=', seg_len);
        if (eq) {
            size_t pklen = (size_t)(eq - p);
            if (pklen == klen && strncmp(p, key, klen) == 0) {
                url_decode(eq + 1, seg_len - pklen - 1, out_val, out_cap);
                return true;
            }
        }
        if (!amp) break;
        p = amp + 1;
    }
    return false;
}

static void send_json_str(int fd, int status, const char *json) {
    const char *body = json ? json : "{}";
    cs_send_http_response(fd, status, "application/json; charset=utf-8", NULL, body, strlen(body));
}

static int connect_nonblock(const char *ip, int port, int timeout_ms) {
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%d", port);
    if (getaddrinfo(ip, port_str, &hints, &res) != 0 || !res) return -1;

    int sock = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (sock < 0) { freeaddrinfo(res); return -1; }

    int flags = fcntl(sock, F_GETFL, 0);
    if (flags >= 0) (void)fcntl(sock, F_SETFL, flags | O_NONBLOCK);
    int r = connect(sock, res->ai_addr, res->ai_addrlen);
    freeaddrinfo(res);

    if (r == 0) return sock;
    if (errno == EINPROGRESS) {
        struct pollfd pfd = { .fd = sock, .events = POLLOUT };
        if (poll(&pfd, 1, timeout_ms) > 0) {
            int err = 0;
            socklen_t elen = sizeof(err);
            if (getsockopt(sock, SOL_SOCKET, SO_ERROR, &err, &elen) == 0 && err == 0) {
                return sock;
            }
        }
    }
    close(sock);
    return -1;
}

static bool send_all_nonblock(int sock, const char *buf, size_t len, int timeout_ms) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = send(sock, buf + off, len - off, MSG_NOSIGNAL);
        if (n > 0) {
            off += (size_t)n;
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            struct pollfd pfd = { .fd = sock, .events = POLLOUT };
            if (poll(&pfd, 1, timeout_ms) > 0 && (pfd.revents & POLLOUT)) continue;
        }
        return false;
    }
    return true;
}

bool cs_probe_ws_handshake(const char *host, int port, const char *path, int timeout_ms,
                           bool allow_ws_auth_401, int *out_status) {
    if (out_status) *out_status = 0;
    if (!host || !host[0] || port <= 0 || port > 65535) return false;
    if (timeout_ms <= 0) timeout_ms = 250;
    const char *ws_path = (path && path[0]) ? path : "/";

    int sock = connect_nonblock(host, port, timeout_ms);
    if (sock < 0) return false;

    char req_buf[512];
    int req_len = snprintf(req_buf, sizeof(req_buf),
        "GET %s HTTP/1.1\r\n"
        "Host: %s:%d\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
        "Sec-WebSocket-Version: 13\r\n\r\n",
        ws_path, host, port);
    if (req_len <= 0 || (size_t)req_len >= sizeof(req_buf) ||
        !send_all_nonblock(sock, req_buf, (size_t)req_len, timeout_ms)) {
        close(sock);
        return false;
    }

    char resp_buf[1024];
    size_t used = 0;
    int status = 0;
    const char *hdr_end = NULL;
    size_t expected_total = 0;
    while (used + 1 < sizeof(resp_buf)) {
        struct pollfd rpfd = { .fd = sock, .events = POLLIN };
        int pr = poll(&rpfd, 1, timeout_ms);
        if (pr <= 0 || !(rpfd.revents & (POLLIN | POLLHUP | POLLERR))) break;
        ssize_t n = recv(sock, resp_buf + used, sizeof(resp_buf) - 1 - used, 0);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            break;
        }
        if (n == 0) break;
        used += (size_t)n;
        resp_buf[used] = '\0';
        if (!hdr_end) {
            hdr_end = strstr(resp_buf, "\r\n\r\n");
            if (hdr_end) {
                (void)sscanf(resp_buf, "HTTP/%*d.%*d %d", &status);
                /* 101 has no HTTP body; only wait for body when verifying /ws/live 401 auth text */
                if (!allow_ws_auth_401 || status != 401) break;
                const char *cl = cs_strcasestr(resp_buf, "\r\nContent-Length:");
                if (cl && cl < hdr_end) {
                    size_t hdr_bytes = (size_t)((hdr_end + 4) - resp_buf);
                    cl += 17;
                    while (*cl == ' ' || *cl == '\t') cl++;
                    char *endp = NULL;
                    unsigned long body_len = strtoul(cl, &endp, 10);
                    if (endp != cl) {
                        size_t avail = sizeof(resp_buf) - 1 - hdr_bytes;
                        expected_total = hdr_bytes + (body_len < avail ? (size_t)body_len : avail);
                    }
                }
            }
        }
        if (hdr_end && expected_total > 0 && used >= expected_total) break;
    }

    if (status == 0 && used > 0) {
        (void)sscanf(resp_buf, "HTTP/%*d.%*d %d", &status);
    }
    if (out_status) *out_status = status;

    bool ok = false;
    if (status == 101) {
        ok = true;
        static const unsigned char ws_close[6] = {0x88, 0x80, 0x00, 0x00, 0x00, 0x00};
        (void)send(sock, ws_close, sizeof(ws_close), MSG_NOSIGNAL);
    } else if (allow_ws_auth_401 && status == 401 && strstr(resp_buf, "Token WebSocket") != NULL) {
        ok = true;
    }
    close(sock);
    return ok;
}

bool cs_probe_http_get(const char *host, int port, const char *path, int timeout_ms,
                       int *out_status, char *out_body, size_t out_cap) {
    if (out_status) *out_status = 0;
    if (out_body && out_cap > 0) out_body[0] = '\0';
    if (!host || !host[0] || port <= 0 || port > 65535) return false;
    if (timeout_ms <= 0) timeout_ms = 250;
    const char *req_path = (path && path[0]) ? path : "/";

    int sock = connect_nonblock(host, port, timeout_ms);
    if (sock < 0) return false;

    char req_buf[512];
    int req_len = snprintf(req_buf, sizeof(req_buf),
        "GET %s HTTP/1.1\r\n"
        "Host: %s:%d\r\n"
        "Connection: close\r\n\r\n",
        req_path, host, port);
    if (req_len <= 0 || (size_t)req_len >= sizeof(req_buf) ||
        !send_all_nonblock(sock, req_buf, (size_t)req_len, timeout_ms)) {
        close(sock);
        return false;
    }

    char raw[16384];
    size_t used = 0;
    while (used + 1 < sizeof(raw)) {
        struct pollfd rpfd = { .fd = sock, .events = POLLIN };
        int pr = poll(&rpfd, 1, timeout_ms);
        if (pr <= 0) break;
        ssize_t n = recv(sock, raw + used, sizeof(raw) - 1 - used, 0);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            break;
        }
        if (n == 0) break;
        used += (size_t)n;
    }
    raw[used] = '\0';
    close(sock);

    int status = 0;
    if (used > 0) {
        (void)sscanf(raw, "HTTP/%*d.%*d %d", &status);
    }
    if (out_status) *out_status = status;

    const char *hdr_end = strstr(raw, "\r\n\r\n");
    if (hdr_end && out_body && out_cap > 0) {
        cs_strlcpy(out_body, hdr_end + 4, out_cap);
    }
    return status == 200;
}

#if defined(CHICKSIGHT_USE_LIBCURL) && CHICKSIGHT_USE_LIBCURL
typedef struct {
    char *data;
    size_t len;
    size_t cap;
} curl_buf_t;

static size_t curl_write_cb(void *ptr, size_t size, size_t nmemb, void *userdata) {
    if (size > 0 && nmemb > SIZE_MAX / size) return 0;
    size_t add = size * nmemb;
    if (add > 4 * 1024 * 1024) return 0;
    curl_buf_t *b = (curl_buf_t *)userdata;
    if (b->len + add + 1 > 4 * 1024 * 1024) return 0;
    if (b->len + add + 1 > b->cap) {
        size_t ncap = (b->cap == 0 ? 4096 : b->cap * 2);
        while (ncap < b->len + add + 1) ncap *= 2;
        if (ncap > 4 * 1024 * 1024) ncap = 4 * 1024 * 1024;
        char *nb = (char *)realloc(b->data, ncap);
        if (!nb) return 0;
        b->data = nb;
        b->cap = ncap;
    }
    memcpy(b->data + b->len, ptr, add);
    b->len += add;
    b->data[b->len] = '\0';
    return add;
}
#endif

static void handle_ai_analyze(int fd, const cs_config_t *cfg, cs_store_t *store,
                              const cs_http_req_t *req, const cJSON *body) {
    char *err = NULL;
    char *summary_json = NULL;
    int rc = cs_store_build_ai_context(store, req->auth_token, body, &summary_json, &err);
    if (rc != 200) {
        send_json_str(fd, rc, err ? err : "{\"error\":\"Autentikasi diperlukan\"}");
        free(err);
        return;
    }
    if (!cfg->gemini_api_key[0] || strcmp(cfg->gemini_api_key, "MY_GEMINI_API_KEY") == 0) {
        free(summary_json);
        send_json_str(fd, 503, "{\"error\":\"GEMINI_API_KEY belum diset di environment server.\"}");
        return;
    }

    const char *def_q = "Evaluasi arus luncur dan kepadatan anak ayam DOC di jalur prosotan saat ini.";
    char question[604];
    cJSON *jq = cJSON_IsObject(body) ? cJSON_GetObjectItemCaseSensitive(body, "question") : NULL;
    if (cJSON_IsString(jq) && jq->valuestring && jq->valuestring[0]) {
        cs_strlcpy(question, jq->valuestring, sizeof(question));
    } else {
        cs_strlcpy(question, def_q, sizeof(question));
    }

    size_t plen = strlen(summary_json) + strlen(question) + 1024;
    char *prompt_text = (char *)malloc(plen);
    if (!prompt_text) {
        free(summary_json);
        send_json_str(fd, 500, "{\"error\":\"Memori tidak mencukupi untuk prompt AI\"}");
        return;
    }
    snprintf(prompt_text, plen,
        "Anda adalah AI Inspector ahli hatchery & pemeliharaan anak ayam untuk sistem penghitung DOC "
        "(Day-Old Chick) di jalur prosotan berbasis kamera.\n"
        "Jawablah dalam Bahasa Indonesia yang ringkas, mudah dipahami peternak/operator, dan "
        "berbasis data nyata di bawah ini. Jangan pernah mengarang angka yang tidak ada di data.\n\n"
        "Data Telemetri Kamera Prosotan Nyata:\n%s\n\nPertanyaan Operator:\n%s",
        summary_json, question);
    free(summary_json);

    cJSON *gem_req = cJSON_CreateObject();
    cJSON *contents = gem_req ? cJSON_AddArrayToObject(gem_req, "contents") : NULL;
    cJSON *msg_obj = cJSON_CreateObject();
    cJSON *parts = msg_obj ? cJSON_AddArrayToObject(msg_obj, "parts") : NULL;
    cJSON *p_text = cJSON_CreateObject();
    if (!gem_req || !contents || !msg_obj || !parts || !p_text) {
        free(prompt_text);
        cJSON_Delete(p_text);
        cJSON_Delete(msg_obj);
        cJSON_Delete(gem_req);
        send_json_str(fd, 500, "{\"error\":\"Memori tidak mencukupi untuk payload AI\"}");
        return;
    }
    cJSON_AddStringToObject(msg_obj, "role", "user");
    cJSON_AddStringToObject(p_text, "text", prompt_text);
    cJSON_AddItemToArray(parts, p_text);
    free(prompt_text);

    cJSON *jfb = cJSON_IsObject(body) ? cJSON_GetObjectItemCaseSensitive(body, "frameBase64") : NULL;
    if (cJSON_IsString(jfb) && strncmp(jfb->valuestring, "data:image/jpeg;base64,", 23) == 0) {
        const char *raw_b64 = jfb->valuestring + 23;
        if (strlen(raw_b64) < 4000000) {
            cJSON *p_img = cJSON_CreateObject();
            cJSON *inline_data = p_img ? cJSON_AddObjectToObject(p_img, "inlineData") : NULL;
            if (inline_data) {
                cJSON_AddStringToObject(inline_data, "mimeType", "image/jpeg");
                cJSON_AddStringToObject(inline_data, "data", raw_b64);
                cJSON_AddItemToArray(parts, p_img);
            } else {
                cJSON_Delete(p_img);
            }
        }
    }
    cJSON_AddItemToArray(contents, msg_obj);
    char *gem_payload = cJSON_PrintUnformatted(gem_req);
    cJSON_Delete(gem_req);
    if (!gem_payload) {
        send_json_str(fd, 500, "{\"error\":\"Gagal menyusun payload AI\"}");
        return;
    }

#if defined(CHICKSIGHT_USE_LIBCURL) && CHICKSIGHT_USE_LIBCURL
    CURL *curl = curl_easy_init();
    if (!curl) {
        free(gem_payload);
        CS_LOGE("AI", "curl_easy_init() failed");
        send_json_str(fd, 502, "{\"error\":\"Gagal menginisialisasi HTTP client Gemini\"}");
        return;
    }
    char url[512];
    char *esc_key = curl_easy_escape(curl, cfg->gemini_api_key, 0);
    snprintf(url, sizeof(url),
             "https://generativelanguage.googleapis.com/v1beta/models/gemini-2.5-flash:generateContent?key=%s",
             esc_key ? esc_key : cfg->gemini_api_key);
    if (esc_key) curl_free(esc_key);

    curl_buf_t resp_buf = {0};
    struct curl_slist *hdrs = curl_slist_append(NULL, "Content-Type: application/json");
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, gem_payload);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp_buf);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 20L);
    CURLcode cres = curl_easy_perform(curl);
    curl_slist_free_all(hdrs);
    curl_easy_cleanup(curl);
    free(gem_payload);

    if (cres != CURLE_OK || !resp_buf.data) {
        CS_LOGE("AI", "Gemini API request failed: %s", curl_easy_strerror(cres));
        free(resp_buf.data);
        send_json_str(fd, 502, "{\"error\":\"Gagal menghubungi layanan AI Gemini\"}");
        return;
    }

    cJSON *gres = cJSON_Parse(resp_buf.data);
    free(resp_buf.data);
    const char *answer = NULL;
    if (gres) {
        cJSON *cands = cJSON_GetObjectItemCaseSensitive(gres, "candidates");
        cJSON *c0 = cJSON_IsArray(cands) ? cJSON_GetArrayItem(cands, 0) : NULL;
        cJSON *cnt = c0 ? cJSON_GetObjectItemCaseSensitive(c0, "content") : NULL;
        cJSON *rparts = cnt ? cJSON_GetObjectItemCaseSensitive(cnt, "parts") : NULL;
        cJSON *rp0 = cJSON_IsArray(rparts) ? cJSON_GetArrayItem(rparts, 0) : NULL;
        cJSON *rt = rp0 ? cJSON_GetObjectItemCaseSensitive(rp0, "text") : NULL;
        if (cJSON_IsString(rt)) answer = rt->valuestring;
    }
    if (answer && answer[0]) {
        cJSON *ok_out = cJSON_CreateObject();
        if (ok_out) {
            cJSON_AddStringToObject(ok_out, "analysis", answer);
            char *out_str = cJSON_PrintUnformatted(ok_out);
            cJSON_Delete(ok_out);
            send_json_str(fd, 200, out_str ? out_str : "{\"error\":\"Memori tidak cukup\"}");
            free(out_str);
            CS_LOGI("AI", "Gemini analysis completed (%zu bytes)", strlen(answer));
        } else {
            send_json_str(fd, 500, "{\"error\":\"Memori tidak cukup\"}");
        }
    } else {
        cJSON *gerr = gres ? cJSON_GetObjectItemCaseSensitive(gres, "error") : NULL;
        cJSON *gms = gerr ? cJSON_GetObjectItemCaseSensitive(gerr, "message") : NULL;
        CS_LOGW("AI", "Gemini API returned error: %s",
                cJSON_IsString(gms) ? gms->valuestring : "unknown");
        cJSON *err_out = cJSON_CreateObject();
        if (err_out) {
            cJSON_AddStringToObject(err_out, "error", cJSON_IsString(gms) ? gms->valuestring : "Gagal menjalankan analisis AI");
            char *es = cJSON_PrintUnformatted(err_out);
            cJSON_Delete(err_out);
            send_json_str(fd, 502, es ? es : "{\"error\":\"Gagal menjalankan analisis AI\"}");
            free(es);
        } else {
            send_json_str(fd, 502, "{\"error\":\"Gagal menjalankan analisis AI\"}");
        }
    }
    cJSON_Delete(gres);
#else
    free(gem_payload);
    send_json_str(fd, 503, "{\"error\":\"Build ini dikompilasi tanpa libcurl HTTPS untuk Gemini AI.\"}");
#endif
}

static bool parse_batch_id_path(const char *path, int *out_id) {
    if (strncmp(path, "/api/batches/", 13) != 0) return false;
    const char *p = path + 13;
    if (!*p) return false;
    for (const char *q = p; *q; q++) {
        if (!isdigit((unsigned char)*q)) return false;
    }
    long v = strtol(p, NULL, 10);
    if (v <= 0 || v > 1000000000L) return false;
    *out_id = (int)v;
    return true;
}

void cs_handle_http_api_request(int fd, const cs_config_t *cfg, cs_store_t *store,
                                cs_ws_hub_t *ws_hub, cs_pipeline_t *pipeline,
                                bool camera_ws_listening, const cs_http_req_t *req) {
    if (!req || !cfg || !store) return;
    if (strcmp(req->method, "OPTIONS") == 0) {
        cs_send_http_response(fd, 204, "text/plain; charset=utf-8", NULL, "", 0);
        return;
    }

    if (strcmp(req->method, "GET") == 0 && strcmp(req->path, "/api/health") == 0) {
        cs_pipeline_stats_t ps;
        cs_pipeline_get_stats(pipeline, &ps);
        int live_clients = cs_ws_hub_client_count(ws_hub, 0);
        int cam_clients = cs_ws_hub_client_count(ws_hub, 1);
        bool stream_ready = ps.vpss_running && ps.tpu_running && ps.captured_frames > 0;
        cJSON *o = cJSON_CreateObject();
        if (!o) {
            send_json_str(fd, 500, "{\"error\":\"Memori tidak cukup\"}");
            return;
        }
        cJSON_AddBoolToObject(o, "ok", true);
        cJSON_AddStringToObject(o, "backend", "nodered"); /* Preserved for ChickSight Mobile compatibility */
        cJSON_AddStringToObject(o, "engine", "chicksight-c-sg2002");
        cJSON_AddStringToObject(o, "database", "nodered-file");
        cJSON_AddStringToObject(o, "dbPath", cs_store_db_path(store));
        cJSON_AddBoolToObject(o, "memoryOnly", cs_store_is_memory_only(store));
        cJSON *tpu = cJSON_AddObjectToObject(o, "tpu");
        if (tpu) {
            cJSON_AddBoolToObject(tpu, "sg2002Tdl", ps.sg2002_tdl_compiled);
            cJSON_AddBoolToObject(tpu, "modelLoaded", ps.model_loaded);
            cJSON_AddStringToObject(tpu, "modelPath", cfg->model_path);
            cJSON_AddNumberToObject(tpu, "fps", ps.last_fps);
            cJSON_AddNumberToObject(tpu, "inferenceMs", ps.last_inference_ms);
        }
        cJSON *thr = cJSON_AddObjectToObject(o, "threads");
        if (thr) {
            cJSON_AddBoolToObject(thr, "vpssRunning", ps.vpss_running);
            cJSON_AddBoolToObject(thr, "tpuRunning", ps.tpu_running);
            cJSON_AddNumberToObject(thr, "capturedFrames", (double)ps.captured_frames);
            cJSON_AddNumberToObject(thr, "inferredFrames", (double)ps.inferred_frames);
            cJSON_AddNumberToObject(thr, "droppedFrames", (double)ps.dropped_frames);
        }
        cJSON *ports = cJSON_AddObjectToObject(o, "ports");
        if (ports) {
            cJSON_AddNumberToObject(ports, "apiPort", cfg->port);
            cJSON_AddBoolToObject(ports, "apiListening", true);
            cJSON_AddNumberToObject(ports, "cameraWsPort", cfg->camera_port);
            cJSON_AddBoolToObject(ports, "cameraWsListening", camera_ws_listening);
        }
        cJSON *wsj = cJSON_AddObjectToObject(o, "websocket");
        if (wsj) {
            cJSON_AddStringToObject(wsj, "liveWsPath", "/ws/live");
            cJSON_AddBoolToObject(wsj, "liveWsReady", true);
            cJSON_AddBoolToObject(wsj, "cameraWsReady", camera_ws_listening);
            cJSON_AddNumberToObject(wsj, "liveClients", live_clients);
            cJSON_AddNumberToObject(wsj, "cameraClients", cam_clients);
        }
        cJSON_AddBoolToObject(o, "streamReady", stream_ready);
        char *s = cJSON_PrintUnformatted(o);
        cJSON_Delete(o);
        send_json_str(fd, 200, s ? s : "{\"ok\":true}");
        free(s);
        return;
    }

    if (strcmp(req->method, "GET") == 0 && strcmp(req->path, "/api/auth/status") == 0) {
        bool has_users = false;
        int ucnt = 0;
        cs_store_auth_status(store, &has_users, &ucnt);
        cJSON *o = cJSON_CreateObject();
        if (!o) {
            send_json_str(fd, 500, "{\"error\":\"Memori tidak cukup\"}");
            return;
        }
        cJSON_AddBoolToObject(o, "hasUsers", has_users);
        cJSON_AddNumberToObject(o, "userCount", ucnt);
        char *s = cJSON_PrintUnformatted(o);
        cJSON_Delete(o);
        send_json_str(fd, 200, s ? s : "{\"hasUsers\":false,\"userCount\":0}");
        free(s);
        return;
    }

    cJSON *body = NULL;
    if (req->body && req->body_len > 0) {
        bool has_non_ws = false;
        for (size_t i = 0; i < req->body_len; i++) {
            if (!isspace((unsigned char)req->body[i])) {
                has_non_ws = true;
                break;
            }
        }
        if (has_non_ws) {
            body = cJSON_Parse(req->body);
            if (!body) {
                CS_LOGW("HTTP", "Rejected invalid JSON body on %s %s (%zu bytes)",
                        req->method, req->path, req->body_len);
                send_json_str(fd, 400, "{\"error\":\"Format JSON tidak valid\"}");
                return;
            }
        }
    }
    char *out = NULL, *err = NULL;

    if (strcmp(req->method, "POST") == 0 && strcmp(req->path, "/api/auth/register") == 0) {
        cJSON *jn = body ? cJSON_GetObjectItemCaseSensitive(body, "name") : NULL;
        cJSON *je = body ? cJSON_GetObjectItemCaseSensitive(body, "email") : NULL;
        cJSON *jp = body ? cJSON_GetObjectItemCaseSensitive(body, "password") : NULL;
        int rc = cs_store_register(store,
            cJSON_IsString(jn) ? jn->valuestring : "",
            cJSON_IsString(je) ? je->valuestring : "",
            cJSON_IsString(jp) ? jp->valuestring : "",
            &out, &err);
        send_json_str(fd, rc, out ? out : err);
    } else if (strcmp(req->method, "POST") == 0 && strcmp(req->path, "/api/auth/login") == 0) {
        cJSON *je = body ? cJSON_GetObjectItemCaseSensitive(body, "email") : NULL;
        cJSON *jp = body ? cJSON_GetObjectItemCaseSensitive(body, "password") : NULL;
        int rc = cs_store_login(store,
            cJSON_IsString(je) ? je->valuestring : "",
            cJSON_IsString(jp) ? jp->valuestring : "",
            &out, &err);
        send_json_str(fd, rc, out ? out : err);
    } else if (strcmp(req->method, "POST") == 0 && strcmp(req->path, "/api/auth/logout") == 0) {
        int rc = cs_store_logout(store, req->auth_token, &out, &err);
        send_json_str(fd, rc, out ? out : err);
    } else if (strcmp(req->method, "GET") == 0 && strcmp(req->path, "/api/auth/me") == 0) {
        cs_user_info_t ui;
        if (!cs_store_authenticate_token(store, req->auth_token, &ui)) {
            send_json_str(fd, 401, "{\"error\":\"Sesi berakhir\"}");
        } else {
            cJSON *o = cJSON_CreateObject();
            cJSON *u = o ? cJSON_AddObjectToObject(o, "user") : NULL;
            if (!o || !u) {
                cJSON_Delete(o);
                send_json_str(fd, 500, "{\"error\":\"Memori tidak cukup\"}");
            } else {
                cJSON_AddNumberToObject(u, "id", ui.id);
                cJSON_AddStringToObject(u, "email", ui.email);
                cJSON_AddStringToObject(u, "name", ui.name);
                cJSON_AddStringToObject(u, "role", ui.role);
                out = cJSON_PrintUnformatted(o);
                cJSON_Delete(o);
                send_json_str(fd, out ? 200 : 500, out ? out : "{\"error\":\"Memori tidak cukup\"}");
            }
        }
    } else if (strcmp(req->method, "GET") == 0 && strcmp(req->path, "/api/camera") == 0) {
        int rc = cs_store_get_camera(store, req->auth_token, &out);
        send_json_str(fd, rc, out);
    } else if (strcmp(req->method, "PUT") == 0 && strcmp(req->path, "/api/camera") == 0) {
        int rc = cs_store_update_camera(store, req->auth_token, body, &out, &err);
        send_json_str(fd, rc, out ? out : err);
    } else if (strcmp(req->method, "POST") == 0 && strcmp(req->path, "/api/camera/scan") == 0) {
        cs_user_info_t ui;
        if (!cs_store_authenticate_token(store, req->auth_token, &ui)) {
            send_json_str(fd, 401, "{\"error\":\"Autentikasi diperlukan\"}");
        } else {
            char req_host[128] = "127.0.0.1";
            if (req->host[0]) {
                char tmp_host[128];
                cs_strlcpy(tmp_host, req->host, sizeof(tmp_host));
                char *colon = strchr(tmp_host, ':');
                if (colon) *colon = '\0';
                bool safe_host = tmp_host[0] != '\0';
                for (const char *hp = tmp_host; *hp; hp++) {
                    unsigned char ch = (unsigned char)*hp;
                    if (!isalnum(ch) && ch != '.' && ch != '-') {
                        safe_host = false;
                        break;
                    }
                }
                if (safe_host) cs_strlcpy(req_host, tmp_host, sizeof(req_host));
            }
            const char *cands[2] = {"192.168.42.1", req_host};
            int nc = strcmp(req_host, "192.168.42.1") == 0 ? 1 : 2;
            cJSON *devices = cJSON_CreateArray();
            cJSON *resp = cJSON_CreateObject();
            if (!devices || !resp) {
                cJSON_Delete(devices);
                cJSON_Delete(resp);
                send_json_str(fd, 500, "{\"error\":\"Memori tidak cukup\"}");
            } else {
                for (int i = 0; i < nc; i++) {
                    int cam_p = cfg->camera_port > 0 ? cfg->camera_port : 8090;
                    if (cs_probe_ws_handshake(cands[i], cam_p, "/", 250, false, NULL)) {
                        cJSON *dev = cJSON_CreateObject();
                        if (!dev) continue;
                        char did[96], name[128], ws[160], note[192];
                        snprintf(did, sizeof(did), "cam_%s", cands[i]);
                        for (char *p = did; *p; p++) if (*p == '.') *p = '_';
                        if (i == 0) {
                            cs_strlcpy(name, "Kamera Prosotan (Hotspot Kamera)", sizeof(name));
                            cs_strlcpy(note, "Terhubung langsung ke Hotspot Kamera (AP)", sizeof(note));
                        } else {
                            snprintf(name, sizeof(name), "Kamera Prosotan (%s)", cands[i]);
                            snprintf(note, sizeof(note), "Kamera terdeteksi satu jaringan (%s)", cands[i]);
                        }
                        snprintf(ws, sizeof(ws), "ws://%s:%d", cands[i], cam_p);
                        cJSON_AddStringToObject(dev, "deviceId", did);
                        cJSON_AddStringToObject(dev, "ip", cands[i]);
                        cJSON_AddStringToObject(dev, "name", name);
                        cJSON_AddStringToObject(dev, "mode", i == 0 ? "ap" : "lan");
                        cJSON_AddStringToObject(dev, "wsUrl", ws);
                        cJSON_AddStringToObject(dev, "mjpegUrl", "");
                        cJSON *ports = cJSON_AddArrayToObject(dev, "openPorts");
                        if (ports) cJSON_AddItemToArray(ports, cJSON_CreateNumber(cam_p));
                        cJSON_AddStringToObject(dev, "signalNote", note);
                        cJSON_AddItemToArray(devices, dev);
                    }
                }
                CS_LOGI("SCAN", "Camera scan user=%d found=%d", ui.id, cJSON_GetArraySize(devices));
                cs_store_save_scan_cache(store, req->auth_token, devices);
                cJSON_AddItemToObject(resp, "devices", devices);
                out = cJSON_PrintUnformatted(resp);
                cJSON_Delete(resp);
                send_json_str(fd, out ? 200 : 500, out ? out : "{\"error\":\"Memori tidak cukup\"}");
            }
        }
    } else if (strcmp(req->method, "POST") == 0 && strcmp(req->path, "/api/camera/pair") == 0) {
        cJSON *jdid = body ? cJSON_GetObjectItemCaseSensitive(body, "deviceId") : NULL;
        int rc = cs_store_pair_camera(store, req->auth_token,
            cJSON_IsString(jdid) ? jdid->valuestring : "", &out, &err);
        send_json_str(fd, rc, out ? out : err);
    } else if (strcmp(req->method, "GET") == 0 && strcmp(req->path, "/api/batches") == 0) {
        int rc = cs_store_list_batches(store, req->auth_token, &out);
        send_json_str(fd, rc, out);
    } else if (strcmp(req->method, "POST") == 0 && strcmp(req->path, "/api/batches") == 0) {
        int rc = cs_store_create_batch(store, req->auth_token, body, &out);
        send_json_str(fd, rc, out);
    } else if (strcmp(req->method, "PATCH") == 0 && strncmp(req->path, "/api/batches/", 13) == 0) {
        int bid = 0;
        if (!parse_batch_id_path(req->path, &bid)) {
            send_json_str(fd, 400, "{\"error\":\"ID batch tidak valid\"}");
        } else {
            int rc = cs_store_update_batch(store, req->auth_token, bid, body, &out, &err);
            send_json_str(fd, rc, out ? out : err);
        }
    } else if (strcmp(req->method, "DELETE") == 0 && strncmp(req->path, "/api/batches/", 13) == 0) {
        int bid = 0;
        if (!parse_batch_id_path(req->path, &bid)) {
            send_json_str(fd, 400, "{\"error\":\"ID batch tidak valid\"}");
        } else {
            int rc = cs_store_delete_batch(store, req->auth_token, bid, &out, &err);
            send_json_str(fd, rc, out ? out : err);
        }
    } else if (strcmp(req->method, "GET") == 0 && strcmp(req->path, "/api/dashboard") == 0) {
        int rc = cs_store_get_dashboard(store, req->auth_token, &out);
        send_json_str(fd, rc, out);
    } else if (strcmp(req->method, "POST") == 0 && strcmp(req->path, "/api/snapshots") == 0) {
        int rc = cs_store_save_snapshot_http(store, req->auth_token, body, ws_hub, &out, &err);
        send_json_str(fd, rc, out ? out : err);
    } else if (strcmp(req->method, "GET") == 0 && strcmp(req->path, "/api/snapshots") == 0) {
        char lim_buf[16];
        int lim = 50;
        if (cs_url_query_param(req->query, "limit", lim_buf, sizeof(lim_buf))) {
            int parsed_lim = 50;
            if (cs_parse_int_strict(lim_buf, &parsed_lim)) lim = parsed_lim;
        }
        int rc = cs_store_list_snapshots(store, req->auth_token, lim, &out);
        send_json_str(fd, rc, out);
    } else if (strcmp(req->method, "GET") == 0 && strcmp(req->path, "/api/snapshots/export") == 0) {
        char fn[64];
        int rc = cs_store_export_csv(store, req->auth_token, &out, fn, sizeof(fn));
        if (rc != 200) {
            send_json_str(fd, rc, out);
        } else {
            char hdr[160];
            snprintf(hdr, sizeof(hdr), "Content-Disposition: attachment; filename=\"%s\"\r\n", fn);
            cs_send_http_response(fd, 200, "text/csv; charset=utf-8", hdr, out, strlen(out));
        }
    } else if (strcmp(req->method, "GET") == 0 && strcmp(req->path, "/api/alerts") == 0) {
        int rc = cs_store_list_alerts(store, req->auth_token, &out);
        send_json_str(fd, rc, out);
    } else if (strcmp(req->method, "PATCH") == 0 && strcmp(req->path, "/api/alerts/read-all") == 0) {
        int rc = cs_store_mark_all_alerts_read(store, req->auth_token, &out);
        send_json_str(fd, rc, out);
    } else if (strcmp(req->method, "POST") == 0 && strcmp(req->path, "/api/ingest/detections") == 0) {
        int rc = cs_store_ingest_detections_http(store, req->auth_token, body, ws_hub, &out, &err);
        send_json_str(fd, rc, out ? out : err);
    } else if (strcmp(req->method, "POST") == 0 && strcmp(req->path, "/api/ai/analyze") == 0) {
        handle_ai_analyze(fd, cfg, store, req, body);
    } else {
        send_json_str(fd, 404, "{\"error\":\"Endpoint tidak ditemukan\"}");
    }

    cJSON_Delete(body);
    free(out);
    free(err);
}
