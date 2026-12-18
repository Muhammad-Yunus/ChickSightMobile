#include "cs_http_internal.h"
#include "cs_crypto.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define MAX_CONN_QUEUE 128
#define MAX_WORKERS 16
#define MAX_HTTP_BODY (8 * 1024 * 1024)

typedef struct {
    int fd;
    int listener_channel; /* 0 = API/WS :1880, 1 = Direct Cam WS :8090 */
} cs_conn_task_t;

struct cs_http_server {
    cs_config_t cfg;
    cs_store_t *store;
    cs_ws_hub_t *ws_hub;
    cs_pipeline_t *pipeline;

    int api_listen_fd;
    int cam_listen_fd;
    volatile bool running;

    pthread_mutex_t q_lock;
    pthread_cond_t q_cond;
    cs_conn_task_t q[MAX_CONN_QUEUE];
    int q_head;
    int q_tail;
    int q_count;

    pthread_t accept_thread;
    pthread_t workers[MAX_WORKERS];
    int worker_count;
    bool accept_started;
    uint64_t dropped_conns;
};

static const char *http_status_text(int code) {
    switch (code) {
        case 101: return "Switching Protocols";
        case 200: return "OK";
        case 201: return "Created";
        case 204: return "No Content";
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 404: return "Not Found";
        case 409: return "Conflict";
        case 413: return "Payload Too Large";
        case 414: return "URI Too Long";
        case 500: return "Internal Server Error";
        case 501: return "Not Implemented";
        case 502: return "Bad Gateway";
        case 503: return "Service Unavailable";
        default: return "OK";
    }
}

static bool send_all(int fd, const char *buf, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, buf + sent, len - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        sent += (size_t)n;
    }
    return true;
}

void cs_send_http_response(int fd, int status, const char *content_type,
                           const char *extra_header_line, const char *body, size_t body_len) {
    char hdr[1024];
    int n = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Access-Control-Allow-Methods: GET, POST, PUT, PATCH, DELETE, OPTIONS\r\n"
        "Access-Control-Allow-Headers: Content-Type, Authorization\r\n"
        "Access-Control-Max-Age: 86400\r\n"
        "%s\r\n",
        status, http_status_text(status),
        content_type ? content_type : "application/json; charset=utf-8",
        body_len,
        extra_header_line ? extra_header_line : "");
    if (n > 0) send_all(fd, hdr, (size_t)n);
    if (body && body_len > 0) send_all(fd, body, body_len);
}

static const char *find_header_value(const char *headers_start, const char *headers_end,
                                     const char *name, char *out_buf, size_t out_cap) {
    size_t nlen = strlen(name);
    const char *line = headers_start;
    while (line < headers_end) {
        const char *eol = strstr(line, "\r\n");
        if (!eol || eol > headers_end) break;
        size_t llen = (size_t)(eol - line);
        if (llen > nlen + 1 && strncasecmp(line, name, nlen) == 0 && line[nlen] == ':') {
            const char *val = line + nlen + 1;
            while (val < eol && (*val == ' ' || *val == '\t')) val++;
            const char *end = eol;
            while (end > val && (end[-1] == ' ' || end[-1] == '\t')) end--;
            size_t vlen = (size_t)(end - val);
            if (vlen >= out_cap) vlen = out_cap - 1;
            memcpy(out_buf, val, vlen);
            out_buf[vlen] = '\0';
            return out_buf;
        }
        line = eol + 2;
    }
    out_buf[0] = '\0';
    return NULL;
}

static bool parse_strict_content_length(const char *s, size_t *out_len) {
    if (!s || !s[0]) { *out_len = 0; return true; }
    if (!isdigit((unsigned char)s[0])) return false;
    errno = 0;
    char *endp = NULL;
    unsigned long long v = strtoull(s, &endp, 10);
    if (errno == ERANGE || endp == s || *endp != '\0') return false;
    if (v > (unsigned long long)SIZE_MAX) return false;
    *out_len = (size_t)v;
    return true;
}

static bool upgrade_and_register_ws(cs_http_server_t *srv, int fd, int user_id,
                                    int channel, const char *ws_key) {
    int slot = cs_ws_hub_reserve_slot(srv->ws_hub);
    if (slot < 0) {
        cs_send_http_response(fd, 503, "application/json; charset=utf-8", NULL,
                              "{\"error\":\"Kapasitas WebSocket penuh\"}", 37);
        return false;
    }

    static const char *WS_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    char concat[256];
    snprintf(concat, sizeof(concat), "%s%s", ws_key, WS_GUID);
    uint8_t sha1[20];
    cs_sha1_bytes((const uint8_t *)concat, strlen(concat), sha1);
    char accept_key[64];
    cs_base64_encode(sha1, 20, accept_key, sizeof(accept_key));

    char hs[512];
    int hlen = snprintf(hs, sizeof(hs),
        "HTTP/1.1 101 Switching Protocols\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Accept: %s\r\n"
        "\r\n",
        accept_key);
    if (hlen <= 0 || !send_all(fd, hs, (size_t)hlen)) {
        cs_ws_hub_abort_slot(srv->ws_hub, slot);
        return false;
    }

    struct timeval tv_none = { .tv_sec = 0, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv_none, sizeof(tv_none));
    cs_ws_hub_activate_slot(srv->ws_hub, slot, fd, user_id, channel);
    return true;
}

static void handle_client_connection(cs_http_server_t *srv, int fd, int listener_channel) {
    struct timeval tv = { .tv_sec = 5, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    size_t cap = 8192, used = 0;
    char *raw = (char *)malloc(cap);
    if (!raw) { close(fd); return; }

    char *hdr_end = NULL;
    while (used < 65536) {
        if (used + 1024 >= cap) {
            cap *= 2;
            char *n = (char *)realloc(raw, cap);
            if (!n) { free(raw); close(fd); return; }
            raw = n;
        }
        ssize_t r = recv(fd, raw + used, cap - used - 1, 0);
        if (r < 0) {
            if (errno == EINTR) continue;
            free(raw); close(fd); return;
        }
        if (r == 0) { free(raw); close(fd); return; }
        used += (size_t)r;
        raw[used] = '\0';
        hdr_end = strstr(raw, "\r\n\r\n");
        if (hdr_end) break;
    }
    if (!hdr_end) {
        CS_LOGW("HTTP", "Malformed or oversized HTTP header (used=%zu) on ch=%d", used, listener_channel);
        cs_send_http_response(fd, 400, "application/json; charset=utf-8", NULL, "{\"error\":\"Bad HTTP header\"}", 27);
        free(raw);
        close(fd);
        return;
    }

    char *req_line_end = strstr(raw, "\r\n");
    if (!req_line_end) { free(raw); close(fd); return; }
    *req_line_end = '\0';

    cs_http_req_t req;
    memset(&req, 0, sizeof(req));
    const char *p = raw;
    while (*p == ' ' || *p == '\t') p++;
    const char *sp1 = strchr(p, ' ');
    if (!sp1 || sp1 == p || (size_t)(sp1 - p) >= sizeof(req.method)) {
        cs_send_http_response(fd, 400, "application/json; charset=utf-8", NULL, "{\"error\":\"Invalid request line\"}", 32);
        free(raw); close(fd); return;
    }
    memcpy(req.method, p, (size_t)(sp1 - p));
    req.method[sp1 - p] = '\0';

    const char *tstart = sp1 + 1;
    while (*tstart == ' ') tstart++;
    const char *tend = tstart;
    while (*tend && *tend != ' ' && *tend != '\t') tend++;
    size_t tlen = (size_t)(tend - tstart);
    if (tlen == 0) {
        cs_send_http_response(fd, 400, "application/json; charset=utf-8", NULL, "{\"error\":\"Invalid request target\"}", 34);
        free(raw); close(fd); return;
    }
    if (tlen >= 1024) {
        CS_LOGW("HTTP", "Request target too long (%zu bytes) method=%s", tlen, req.method);
        cs_send_http_response(fd, 414, "application/json; charset=utf-8", NULL,
                              "{\"error\":\"URI terlalu panjang\"}", 31);
        free(raw); close(fd); return;
    }

    char target[1024];
    memcpy(target, tstart, tlen);
    target[tlen] = '\0';
    char *qmark = strchr(target, '?');
    if (qmark) {
        *qmark = '\0';
        cs_strlcpy(req.query, qmark + 1, sizeof(req.query));
    }
    cs_strlcpy(req.path, target, sizeof(req.path));

    const char *hstart = req_line_end + 2;
    char upgrade_hdr[64], ws_key[128], cl_hdr[32], auth_hdr[300], te_hdr[64];
    find_header_value(hstart, hdr_end, "Host", req.host, sizeof(req.host));
    find_header_value(hstart, hdr_end, "Upgrade", upgrade_hdr, sizeof(upgrade_hdr));
    find_header_value(hstart, hdr_end, "Sec-WebSocket-Key", ws_key, sizeof(ws_key));
    find_header_value(hstart, hdr_end, "Authorization", auth_hdr, sizeof(auth_hdr));
    find_header_value(hstart, hdr_end, "Content-Length", cl_hdr, sizeof(cl_hdr));
    find_header_value(hstart, hdr_end, "Transfer-Encoding", te_hdr, sizeof(te_hdr));

    if (strncasecmp(auth_hdr, "Bearer ", 7) == 0) {
        const char *tk = auth_hdr + 7;
        while (*tk == ' ') tk++;
        cs_strlcpy(req.auth_token, tk, sizeof(req.auth_token));
    }

    if (strcasecmp(upgrade_hdr, "websocket") == 0) {
        if (strlen(ws_key) < 16) {
            CS_LOGW("WS", "Rejected WebSocket handshake: invalid Sec-WebSocket-Key on path=%s ch=%d",
                    req.path, listener_channel);
            cs_send_http_response(fd, 400, "application/json; charset=utf-8", NULL,
                                  "{\"error\":\"Sec-WebSocket-Key tidak valid\"}", 41);
            free(raw);
            close(fd);
            return;
        }
        bool upgraded = false;
        if (listener_channel == 1) {
            upgraded = upgrade_and_register_ws(srv, fd, 0, 1, ws_key);
        } else if (strcmp(req.path, "/ws/live") == 0) {
            char tok[256] = {0};
            if (req.auth_token[0]) cs_strlcpy(tok, req.auth_token, sizeof(tok));
            else cs_url_query_param(req.query, "token", tok, sizeof(tok));
            cs_user_info_t ui;
            if (!cs_store_authenticate_token(srv->store, tok, &ui)) {
                CS_LOGW("WS", "Rejected /ws/live upgrade: invalid or missing token");
                cs_send_http_response(fd, 401, "application/json; charset=utf-8", NULL,
                                      "{\"error\":\"Token WebSocket tidak valid\"}", 41);
            } else {
                upgraded = upgrade_and_register_ws(srv, fd, ui.id, 0, ws_key);
            }
        } else {
            CS_LOGW("WS", "Rejected WebSocket upgrade on unknown path=%s", req.path);
            cs_send_http_response(fd, 404, "application/json; charset=utf-8", NULL,
                                  "{\"error\":\"WebSocket endpoint tidak ditemukan\"}", 47);
        }
        free(raw);
        if (!upgraded) close(fd);
        return;
    }

    if (listener_channel == 1) {
        cs_send_http_response(fd, 200, "application/json; charset=utf-8", NULL,
                              "{\"ok\":true,\"stream\":\"chicksight-camera-ws\"}", 44);
        free(raw);
        close(fd);
        return;
    }

    if (te_hdr[0] && cs_strcasestr(te_hdr, "chunked")) {
        CS_LOGW("HTTP", "Rejected chunked request %s %s", req.method, req.path);
        cs_send_http_response(fd, 501, "application/json; charset=utf-8", NULL,
                              "{\"error\":\"Transfer-Encoding chunked tidak didukung\"}", 52);
        free(raw);
        close(fd);
        return;
    }

    size_t hdr_bytes = (size_t)((hdr_end + 4) - raw);
    size_t content_len = 0;
    if (!parse_strict_content_length(cl_hdr, &content_len)) {
        CS_LOGW("HTTP", "Rejected invalid Content-Length='%s' on %s %s", cl_hdr, req.method, req.path);
        cs_send_http_response(fd, 400, "application/json; charset=utf-8", NULL,
                              "{\"error\":\"Content-Length tidak valid\"}", 38);
        free(raw);
        close(fd);
        return;
    }
    if (content_len > MAX_HTTP_BODY) {
        CS_LOGW("HTTP", "Rejected oversized body (%zu bytes) on %s %s", content_len, req.method, req.path);
        cs_send_http_response(fd, 413, "application/json; charset=utf-8", NULL,
                              "{\"error\":\"Payload terlalu besar\"}", 33);
        free(raw);
        close(fd);
        return;
    }

    if (content_len > 0) {
        size_t have = used - hdr_bytes;
        req.body = (char *)malloc(content_len + 1);
        if (!req.body) { free(raw); close(fd); return; }
        if (have > 0) {
            size_t cp = have < content_len ? have : content_len;
            memcpy(req.body, hdr_end + 4, cp);
            have = cp;
        }
        while (have < content_len) {
            ssize_t r = recv(fd, req.body + have, content_len - have, 0);
            if (r < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (r == 0) break;
            have += (size_t)r;
        }
        if (have < content_len) {
            cs_send_http_response(fd, 400, "application/json; charset=utf-8", NULL,
                                  "{\"error\":\"Body permintaan tidak lengkap\"}", 41);
            free(raw);
            free(req.body);
            close(fd);
            return;
        }
        req.body[have] = '\0';
        req.body_len = have;
    }
    free(raw);

    cs_handle_http_api_request(fd, &srv->cfg, srv->store, srv->ws_hub, srv->pipeline,
                               srv->cam_listen_fd >= 0, &req);
    free(req.body);
    close(fd);
}

static void *worker_thread_fn(void *arg) {
    cs_http_server_t *srv = (cs_http_server_t *)arg;
    while (__atomic_load_n(&srv->running, __ATOMIC_ACQUIRE)) {
        cs_conn_task_t task = { .fd = -1, .listener_channel = 0 };
        pthread_mutex_lock(&srv->q_lock);
        while (srv->q_count == 0 && __atomic_load_n(&srv->running, __ATOMIC_ACQUIRE)) {
            pthread_cond_wait(&srv->q_cond, &srv->q_lock);
        }
        if (!__atomic_load_n(&srv->running, __ATOMIC_ACQUIRE) && srv->q_count == 0) {
            pthread_mutex_unlock(&srv->q_lock);
            break;
        }
        task = srv->q[srv->q_head];
        srv->q_head = (srv->q_head + 1) % MAX_CONN_QUEUE;
        srv->q_count--;
        pthread_mutex_unlock(&srv->q_lock);

        if (task.fd >= 0) {
            handle_client_connection(srv, task.fd, task.listener_channel);
        }
    }
    return NULL;
}

static void enqueue_conn(cs_http_server_t *srv, int cfd, int channel) {
    bool dropped = false;
    uint64_t drop_n = 0;
    pthread_mutex_lock(&srv->q_lock);
    if (srv->q_count == MAX_CONN_QUEUE) {
        srv->dropped_conns++;
        drop_n = srv->dropped_conns;
        dropped = true;
    } else {
        srv->q[srv->q_tail].fd = cfd;
        srv->q[srv->q_tail].listener_channel = channel;
        srv->q_tail = (srv->q_tail + 1) % MAX_CONN_QUEUE;
        srv->q_count++;
        pthread_cond_signal(&srv->q_cond);
    }
    pthread_mutex_unlock(&srv->q_lock);
    if (dropped) {
        close(cfd);
        if (drop_n == 1 || (drop_n % 50) == 0) {
            CS_LOGW("HTTP", "Connection queue full (%d), dropped fd on ch=%d (total dropped=%llu)",
                    MAX_CONN_QUEUE, channel, (unsigned long long)drop_n);
        }
    }
}

static void *accept_thread_fn(void *arg) {
    cs_http_server_t *srv = (cs_http_server_t *)arg;
    uint64_t accept_err_cnt = 0;
    while (__atomic_load_n(&srv->running, __ATOMIC_ACQUIRE)) {
        struct pollfd pfds[2];
        int nfds = 0;
        pfds[nfds].fd = srv->api_listen_fd;
        pfds[nfds].events = POLLIN;
        pfds[nfds].revents = 0;
        nfds++;
        if (srv->cam_listen_fd >= 0) {
            pfds[nfds].fd = srv->cam_listen_fd;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            nfds++;
        }
        int pr = poll(pfds, (nfds_t)nfds, 250);
        if (pr <= 0) continue;
        for (int i = 0; i < nfds; i++) {
            if (!(pfds[i].revents & POLLIN)) continue;
            int cfd = accept(pfds[i].fd, NULL, NULL);
            if (cfd >= 0) {
                (void)fcntl(cfd, F_SETFD, FD_CLOEXEC);
                accept_err_cnt = 0;
                enqueue_conn(srv, cfd, i);
            } else if (__atomic_load_n(&srv->running, __ATOMIC_ACQUIRE)) {
                int err = errno;
                if (err != EINTR && err != EAGAIN && err != EWOULDBLOCK) {
                    accept_err_cnt++;
                    if (accept_err_cnt == 1 || (accept_err_cnt % 50) == 0) {
                        CS_LOGE("HTTP", "accept() failed on ch=%d (%s, count=%llu)",
                                i, strerror(err), (unsigned long long)accept_err_cnt);
                    }
                    cs_sleep_ms(20);
                }
            }
        }
    }
    return NULL;
}

static int create_listener(const char *host, int port, int *out_errno) {
    if (out_errno) *out_errno = 0;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        if (out_errno) *out_errno = errno;
        return -1;
    }
    (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    if (!host || !host[0] || strcmp(host, "0.0.0.0") == 0) {
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
    } else {
        if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) {
            if (out_errno) *out_errno = EINVAL;
            close(fd);
            return -1;
        }
    }
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(fd, 64) != 0) {
        if (out_errno) *out_errno = errno;
        close(fd);
        return -1;
    }
    return fd;
}

cs_http_server_t *cs_http_server_start(const cs_config_t *cfg, cs_store_t *store,
                                       cs_ws_hub_t *ws_hub, cs_pipeline_t *pipeline) {
    if (!cfg || !store || !ws_hub) return NULL;
    cs_http_server_t *srv = (cs_http_server_t *)calloc(1, sizeof(cs_http_server_t));
    if (!srv) return NULL;
    srv->cfg = *cfg;
    srv->store = store;
    srv->ws_hub = ws_hub;
    srv->pipeline = pipeline;
    srv->api_listen_fd = -1;
    srv->cam_listen_fd = -1;

    int bind_err = 0;
    srv->api_listen_fd = create_listener(cfg->bind_host, cfg->port, &bind_err);
    if (srv->api_listen_fd < 0) {
        CS_LOGE("HTTP", "Bind API %s:%d failed (%s)", cfg->bind_host, cfg->port, strerror(bind_err));
        free(srv);
        return NULL;
    }

    if (cfg->camera_port > 0) {
        for (int attempt = 0; attempt < 5; attempt++) {
            srv->cam_listen_fd = create_listener(cfg->bind_host, cfg->camera_port, &bind_err);
            if (srv->cam_listen_fd >= 0) break;
            if (attempt < 4) cs_sleep_ms(200);
        }
        if (srv->cam_listen_fd < 0) {
            CS_LOGW("HTTP",
                    "Could not bind camera WS port %d (%s) — stop sscma-node/sscma-supervisor first",
                    cfg->camera_port, strerror(bind_err));
        }
    }

    srv->running = true;
    pthread_mutex_init(&srv->q_lock, NULL);
    pthread_cond_init(&srv->q_cond, NULL);

    int nw = cfg->worker_threads > 0 ? cfg->worker_threads : 4;
    if (nw > MAX_WORKERS) nw = MAX_WORKERS;
    for (int i = 0; i < nw; i++) {
        if (pthread_create(&srv->workers[i], NULL, worker_thread_fn, srv) == 0) {
            srv->worker_count++;
        } else {
            CS_LOGW("HTTP", "Failed creating HTTP worker thread %d", i);
        }
    }
    if (srv->worker_count == 0) {
        CS_LOGE("HTTP", "Failed creating any HTTP worker threads");
        cs_http_server_stop(srv);
        return NULL;
    }
    if (pthread_create(&srv->accept_thread, NULL, accept_thread_fn, srv) == 0) {
        srv->accept_started = true;
    } else {
        CS_LOGE("HTTP", "Failed creating HTTP accept thread");
        cs_http_server_stop(srv);
        return NULL;
    }
    CS_LOGI("HTTP", "Server ready (apiPort=%d camPort=%d camBound=%d workers=%d)",
            cfg->port, cfg->camera_port, srv->cam_listen_fd >= 0 ? 1 : 0, srv->worker_count);
    return srv;
}

bool cs_http_server_has_camera_ws(const cs_http_server_t *srv) {
    return srv && srv->cam_listen_fd >= 0;
}

void cs_http_server_stop(cs_http_server_t *srv) {
    if (!srv) return;
    pthread_mutex_lock(&srv->q_lock);
    __atomic_store_n(&srv->running, false, __ATOMIC_RELEASE);
    pthread_cond_broadcast(&srv->q_cond);
    pthread_mutex_unlock(&srv->q_lock);

    if (srv->api_listen_fd >= 0) { shutdown(srv->api_listen_fd, SHUT_RDWR); close(srv->api_listen_fd); }
    if (srv->cam_listen_fd >= 0) { shutdown(srv->cam_listen_fd, SHUT_RDWR); close(srv->cam_listen_fd); }
    if (srv->accept_started) pthread_join(srv->accept_thread, NULL);
    for (int i = 0; i < srv->worker_count; i++) pthread_join(srv->workers[i], NULL);

    pthread_mutex_lock(&srv->q_lock);
    while (srv->q_count > 0) {
        close(srv->q[srv->q_head].fd);
        srv->q_head = (srv->q_head + 1) % MAX_CONN_QUEUE;
        srv->q_count--;
    }
    pthread_mutex_unlock(&srv->q_lock);
    pthread_cond_destroy(&srv->q_cond);
    pthread_mutex_destroy(&srv->q_lock);
    free(srv);
}
