#ifndef CS_HTTP_INTERNAL_H
#define CS_HTTP_INTERNAL_H

#include "cs_http_server.h"
#include "cJSON.h"

typedef struct {
    char method[16];
    char path[512];
    char query[512];
    char host[128];
    char auth_token[256];
    char *body;
    size_t body_len;
} cs_http_req_t;

void cs_send_http_response(int fd, int status, const char *content_type,
                           const char *extra_header_line, const char *body, size_t body_len);
void cs_handle_http_api_request(int fd, const cs_config_t *cfg, cs_store_t *store,
                                cs_ws_hub_t *ws_hub, cs_pipeline_t *pipeline,
                                bool camera_ws_listening, const cs_http_req_t *req);
bool cs_url_query_param(const char *query, const char *key, char *out_val, size_t out_cap);

#endif /* CS_HTTP_INTERNAL_H */
