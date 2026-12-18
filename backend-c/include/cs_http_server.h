#ifndef CS_HTTP_SERVER_H
#define CS_HTTP_SERVER_H

#include "cs_common.h"
#include "cs_pipeline.h"
#include "cs_store.h"
#include "cs_ws_hub.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct cs_http_server cs_http_server_t;

/* Starts API server thread + worker pool on cfg->port (1880), plus optional
 * direct camera WS listener on cfg->camera_port (8090). */
cs_http_server_t *cs_http_server_start(const cs_config_t *cfg, cs_store_t *store,
                                       cs_ws_hub_t *ws_hub, cs_pipeline_t *pipeline);
bool cs_http_server_has_camera_ws(const cs_http_server_t *server);
void cs_http_server_stop(cs_http_server_t *server);

#ifdef __cplusplus
}
#endif

#endif /* CS_HTTP_SERVER_H */
