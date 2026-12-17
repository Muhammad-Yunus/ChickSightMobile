#ifndef CS_WS_HUB_H
#define CS_WS_HUB_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct cs_ws_hub cs_ws_hub_t;

cs_ws_hub_t *cs_ws_hub_create(void);
void cs_ws_hub_destroy(cs_ws_hub_t *hub);

/* Register an upgraded client socket fd for /ws/live (channel=0, scoped by user_id)
 * or direct camera WS :8090 (channel=1, user_id=0 for broadcast).
 * Prefer reserve_slot -> send HTTP 101 -> activate_slot (or abort_slot on failure). */
int cs_ws_hub_reserve_slot(cs_ws_hub_t *hub);
void cs_ws_hub_activate_slot(cs_ws_hub_t *hub, int slot, int fd, int user_id, int channel);
void cs_ws_hub_abort_slot(cs_ws_hub_t *hub, int slot);

int cs_ws_hub_add_client(cs_ws_hub_t *hub, int fd, int user_id, int channel);
void cs_ws_hub_remove_fd(cs_ws_hub_t *hub, int fd);

/* Broadcast a UTF-8 JSON text message to matching clients (user_id <= 0 matches all on channel) */
void cs_ws_hub_broadcast(cs_ws_hub_t *hub, int channel, int user_id, const char *text_json);

int cs_ws_hub_client_count(cs_ws_hub_t *hub, int channel);

#ifdef __cplusplus
}
#endif

#endif /* CS_WS_HUB_H */
