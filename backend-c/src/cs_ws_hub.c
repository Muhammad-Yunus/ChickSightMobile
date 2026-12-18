#include "cs_ws_hub.h"
#include "cs_common.h"

#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define MAX_WS_CLIENTS 64

typedef enum {
    WS_SLOT_FREE = 0,
    WS_SLOT_RESERVED = 1,
    WS_SLOT_ACTIVE = 2
} cs_ws_slot_state_t;

typedef struct {
    cs_ws_slot_state_t state;
    bool dead;
    int refcnt;
    uint64_t gen;
    int fd;
    int user_id;
    int channel; /* 0 = /ws/live (:1880), 1 = direct cam WS (:8090) */
    pthread_mutex_t write_lock;
} cs_ws_client_t;

struct cs_ws_hub {
    pthread_mutex_t lock;
    pthread_t poll_thread;
    bool poll_started;
    volatile int running;
    cs_ws_client_t clients[MAX_WS_CLIENTS];
};

static bool send_all_fd(int fd, const uint8_t *buf, size_t len) {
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

static bool write_ws_frame_locked(cs_ws_client_t *slot, int fd, uint8_t opcode,
                                  const uint8_t *payload, size_t len) {
    uint8_t header[10];
    size_t hlen = 0;
    header[0] = (uint8_t)(0x80 | (opcode & 0x0f));
    if (len <= 125) {
        header[1] = (uint8_t)len;
        hlen = 2;
    } else if (len <= 65535) {
        header[1] = 126;
        header[2] = (uint8_t)((len >> 8) & 0xffU);
        header[3] = (uint8_t)(len & 0xffU);
        hlen = 4;
    } else {
        header[1] = 127;
        uint64_t l64 = (uint64_t)len;
        for (int i = 0; i < 8; i++) {
            header[2 + i] = (uint8_t)((l64 >> ((7 - i) * 8)) & 0xffU);
        }
        hlen = 10;
    }
    pthread_mutex_lock(&slot->write_lock);
    bool ok = send_all_fd(fd, header, hlen);
    if (ok && len > 0) ok = send_all_fd(fd, payload, len);
    pthread_mutex_unlock(&slot->write_lock);
    return ok;
}

static void release_slot_ref(cs_ws_hub_t *hub, int idx, uint64_t gen, bool mark_dead,
                             const char *reason, int err_no) {
    int close_fd = -1;
    int close_ch = 0;
    int close_uid = 0;
    pthread_mutex_lock(&hub->lock);
    cs_ws_client_t *c = &hub->clients[idx];
    if (c->gen == gen) {
        if (mark_dead) c->dead = true;
        if (c->refcnt > 0) c->refcnt--;
        if (c->dead && c->refcnt == 0) {
            close_fd = c->fd;
            close_ch = c->channel;
            close_uid = c->user_id;
            c->fd = -1;
            c->dead = false;
            c->state = WS_SLOT_FREE;
            c->user_id = 0;
            c->channel = 0;
            c->gen++;
        }
    }
    pthread_mutex_unlock(&hub->lock);
    if (close_fd >= 0) {
        if (err_no != 0) {
            CS_LOGW("WS", "Client disconnected slot=%d fd=%d ch=%d user=%d reason=%s (%s)",
                    idx, close_fd, close_ch, close_uid, reason ? reason : "error", strerror(err_no));
        } else {
            CS_LOGI("WS", "Client disconnected slot=%d fd=%d ch=%d user=%d reason=%s",
                    idx, close_fd, close_ch, close_uid, reason ? reason : "closed");
        }
        shutdown(close_fd, SHUT_RDWR);
        close(close_fd);
    }
}

typedef struct {
    int slot;
    int fd;
    uint64_t gen;
} ws_poll_ref_t;

static void *ws_poll_thread_fn(void *arg) {
    cs_ws_hub_t *hub = (cs_ws_hub_t *)arg;
    struct pollfd pfds[MAX_WS_CLIENTS];
    ws_poll_ref_t refs[MAX_WS_CLIENTS];
    uint8_t buf[2048];

    while (__atomic_load_n(&hub->running, __ATOMIC_ACQUIRE)) {
        int nfds = 0;
        pthread_mutex_lock(&hub->lock);
        for (int i = 0; i < MAX_WS_CLIENTS; i++) {
            cs_ws_client_t *c = &hub->clients[i];
            if (c->state == WS_SLOT_ACTIVE && !c->dead && c->fd >= 0) {
                c->refcnt++;
                refs[nfds].slot = i;
                refs[nfds].fd = c->fd;
                refs[nfds].gen = c->gen;
                pfds[nfds].fd = c->fd;
                pfds[nfds].events = POLLIN;
                pfds[nfds].revents = 0;
                nfds++;
            }
        }
        pthread_mutex_unlock(&hub->lock);

        if (nfds == 0) {
            struct timespec ts = { .tv_sec = 0, .tv_nsec = 50000000L };
            nanosleep(&ts, NULL);
            continue;
        }

        int pr = poll(pfds, (nfds_t)nfds, 100);
        for (int i = 0; i < nfds; i++) {
            bool drop = false;
            const char *drop_reason = "closed";
            int drop_errno = 0;
            if (pr > 0 && pfds[i].revents != 0) {
                int fd = refs[i].fd;
                cs_ws_client_t *slot = &hub->clients[refs[i].slot];
                if (pfds[i].revents & (POLLERR | POLLHUP | POLLNVAL)) {
                    drop = true;
                    drop_reason = "poll_hup_err";
                } else if (pfds[i].revents & POLLIN) {
                    ssize_t r = recv(fd, buf, sizeof(buf), 0);
                    if (r < 0) {
                        if (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK) {
                            drop = true;
                            drop_reason = "recv_error";
                            drop_errno = errno;
                        }
                    } else if (r == 0) {
                        drop = true;
                        drop_reason = "eof";
                    } else if (r >= 2) {
                        uint8_t opcode = buf[0] & 0x0f;
                        if (opcode == 0x8) {
                            (void)write_ws_frame_locked(slot, fd, 0x8, NULL, 0);
                            drop = true;
                            drop_reason = "close_frame";
                        } else if (opcode == 0x9) {
                            bool masked = (buf[1] & 0x80) != 0;
                            uint64_t plen = buf[1] & 0x7f;
                            size_t hsz = 2 + (masked ? 4 : 0);
                            if (plen <= 125 && (size_t)r >= hsz + plen) {
                                uint8_t pong[125];
                                if (masked) {
                                    const uint8_t *m = buf + 2;
                                    const uint8_t *d = buf + 6;
                                    for (size_t k = 0; k < plen; k++) pong[k] = d[k] ^ m[k % 4];
                                } else {
                                    memcpy(pong, buf + 2, (size_t)plen);
                                }
                                if (!write_ws_frame_locked(slot, fd, 0xA, pong, (size_t)plen)) {
                                    drop = true;
                                    drop_reason = "pong_send_failed";
                                    drop_errno = errno;
                                }
                            }
                        }
                    }
                }
            }
            release_slot_ref(hub, refs[i].slot, refs[i].gen, drop, drop_reason, drop_errno);
        }
    }
    return NULL;
}

cs_ws_hub_t *cs_ws_hub_create(void) {
    cs_ws_hub_t *hub = (cs_ws_hub_t *)calloc(1, sizeof(cs_ws_hub_t));
    if (!hub) return NULL;
    pthread_mutex_init(&hub->lock, NULL);
    for (int i = 0; i < MAX_WS_CLIENTS; i++) {
        hub->clients[i].fd = -1;
        hub->clients[i].gen = 1;
        pthread_mutex_init(&hub->clients[i].write_lock, NULL);
    }
    hub->running = 1;
    if (pthread_create(&hub->poll_thread, NULL, ws_poll_thread_fn, hub) == 0) {
        hub->poll_started = true;
    } else {
        CS_LOGE("WS", "Failed creating WS poll thread (%s)", strerror(errno));
        cs_ws_hub_destroy(hub);
        return NULL;
    }
    return hub;
}

void cs_ws_hub_destroy(cs_ws_hub_t *hub) {
    if (!hub) return;
    __atomic_store_n(&hub->running, 0, __ATOMIC_RELEASE);
    if (hub->poll_started) pthread_join(hub->poll_thread, NULL);

    pthread_mutex_lock(&hub->lock);
    for (int i = 0; i < MAX_WS_CLIENTS; i++) {
        if (hub->clients[i].fd >= 0) {
            shutdown(hub->clients[i].fd, SHUT_RDWR);
            close(hub->clients[i].fd);
            hub->clients[i].fd = -1;
        }
        hub->clients[i].state = WS_SLOT_FREE;
        hub->clients[i].dead = false;
        hub->clients[i].refcnt = 0;
    }
    pthread_mutex_unlock(&hub->lock);
    for (int i = 0; i < MAX_WS_CLIENTS; i++) {
        pthread_mutex_destroy(&hub->clients[i].write_lock);
    }
    pthread_mutex_destroy(&hub->lock);
    free(hub);
}

int cs_ws_hub_reserve_slot(cs_ws_hub_t *hub) {
    if (!hub) return -1;
    int slot = -1;
    pthread_mutex_lock(&hub->lock);
    for (int i = 0; i < MAX_WS_CLIENTS; i++) {
        if (hub->clients[i].state == WS_SLOT_FREE && !hub->clients[i].dead &&
            hub->clients[i].refcnt == 0) {
            hub->clients[i].state = WS_SLOT_RESERVED;
            hub->clients[i].fd = -1;
            slot = i;
            break;
        }
    }
    pthread_mutex_unlock(&hub->lock);
    if (slot < 0) {
        CS_LOGW("WS", "WebSocket client slots exhausted (%d max)", MAX_WS_CLIENTS);
    }
    return slot;
}

void cs_ws_hub_activate_slot(cs_ws_hub_t *hub, int slot, int fd, int user_id, int channel) {
    if (!hub || slot < 0 || slot >= MAX_WS_CLIENTS || fd < 0) return;
    int nodelay = 1;
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
    struct timeval snd_tv = { .tv_sec = 0, .tv_usec = 500000 };
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &snd_tv, sizeof(snd_tv));

    bool activated = false;
    int active_ch = 0;
    pthread_mutex_lock(&hub->lock);
    cs_ws_client_t *c = &hub->clients[slot];
    if (c->state == WS_SLOT_RESERVED) {
        c->fd = fd;
        c->user_id = user_id;
        c->channel = channel;
        c->dead = false;
        c->refcnt = 0;
        c->gen++;
        c->state = WS_SLOT_ACTIVE;
        activated = true;
        for (int i = 0; i < MAX_WS_CLIENTS; i++) {
            if (hub->clients[i].state == WS_SLOT_ACTIVE && !hub->clients[i].dead &&
                hub->clients[i].channel == channel) {
                active_ch++;
            }
        }
    }
    pthread_mutex_unlock(&hub->lock);
    if (activated) {
        CS_LOGI("WS", "Client connected slot=%d fd=%d ch=%d user=%d active=%d",
                slot, fd, channel, user_id, active_ch);
    }
}

void cs_ws_hub_abort_slot(cs_ws_hub_t *hub, int slot) {
    if (!hub || slot < 0 || slot >= MAX_WS_CLIENTS) return;
    pthread_mutex_lock(&hub->lock);
    cs_ws_client_t *c = &hub->clients[slot];
    if (c->state == WS_SLOT_RESERVED) {
        c->state = WS_SLOT_FREE;
        c->fd = -1;
        c->dead = false;
        c->refcnt = 0;
        c->gen++;
    }
    pthread_mutex_unlock(&hub->lock);
}

int cs_ws_hub_add_client(cs_ws_hub_t *hub, int fd, int user_id, int channel) {
    if (!hub || fd < 0) return -1;
    int slot = cs_ws_hub_reserve_slot(hub);
    if (slot < 0) return -1;
    cs_ws_hub_activate_slot(hub, slot, fd, user_id, channel);
    return slot;
}

void cs_ws_hub_remove_fd(cs_ws_hub_t *hub, int fd) {
    if (!hub || fd < 0) return;
    int close_fd = -1;
    pthread_mutex_lock(&hub->lock);
    for (int i = 0; i < MAX_WS_CLIENTS; i++) {
        cs_ws_client_t *c = &hub->clients[i];
        if (c->state == WS_SLOT_ACTIVE && c->fd == fd) {
            c->dead = true;
            if (c->refcnt == 0) {
                close_fd = c->fd;
                c->fd = -1;
                c->dead = false;
                c->state = WS_SLOT_FREE;
                c->user_id = 0;
                c->channel = 0;
                c->gen++;
            }
            break;
        }
    }
    pthread_mutex_unlock(&hub->lock);
    if (close_fd >= 0) {
        shutdown(close_fd, SHUT_RDWR);
        close(close_fd);
    }
}

void cs_ws_hub_broadcast(cs_ws_hub_t *hub, int channel, int user_id, const char *text_json) {
    if (!hub || !text_json) return;
    size_t len = strlen(text_json);
    ws_poll_ref_t targets[MAX_WS_CLIENTS];
    int count = 0;

    pthread_mutex_lock(&hub->lock);
    for (int i = 0; i < MAX_WS_CLIENTS; i++) {
        cs_ws_client_t *c = &hub->clients[i];
        if (c->state == WS_SLOT_ACTIVE && !c->dead && c->fd >= 0 && c->channel == channel) {
            if (user_id <= 0 || c->user_id <= 0 || c->user_id == user_id) {
                c->refcnt++;
                targets[count].slot = i;
                targets[count].fd = c->fd;
                targets[count].gen = c->gen;
                count++;
            }
        }
    }
    pthread_mutex_unlock(&hub->lock);

    for (int i = 0; i < count; i++) {
        cs_ws_client_t *slot = &hub->clients[targets[i].slot];
        bool ok = write_ws_frame_locked(slot, targets[i].fd, 0x1,
                                        (const uint8_t *)text_json, len);
        int send_err = ok ? 0 : errno;
        release_slot_ref(hub, targets[i].slot, targets[i].gen, !ok,
                         ok ? NULL : "send_failed", send_err);
    }
}

int cs_ws_hub_client_count(cs_ws_hub_t *hub, int channel) {
    if (!hub) return 0;
    int count = 0;
    pthread_mutex_lock(&hub->lock);
    for (int i = 0; i < MAX_WS_CLIENTS; i++) {
        if (hub->clients[i].state == WS_SLOT_ACTIVE && !hub->clients[i].dead &&
            hub->clients[i].channel == channel) {
            count++;
        }
    }
    pthread_mutex_unlock(&hub->lock);
    return count;
}
