#include "cs_common.h"
#include "cs_http_server.h"
#include "cs_pipeline.h"
#include "cs_store.h"
#include "cs_ws_hub.h"

#include <getopt.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(CHICKSIGHT_USE_LIBCURL) && CHICKSIGHT_USE_LIBCURL
#include <curl/curl.h>
#endif

static volatile sig_atomic_t g_stop_requested = 0;

static void on_signal(int sig) {
    (void)sig;
    g_stop_requested = 1;
}

static void print_usage(const char *prog) {
    printf("ChickSight Pure-C SG2002 Backend (Node-RED Contract Compatible)\n");
    printf("Usage: %s [options]\n", prog);
    printf("  --port <int>          HTTP & /ws/live API port (default: 1880)\n");
    printf("  --camera-port <int>   Direct reCamera WS stream port (default: 8090, 0=off)\n");
    printf("  --db <path>           JSON DB path (default: ./chicksight-db.json)\n");
    printf("  --model <path>        Path to SG2002 .cvimodel file\n");
    printf("  --model-type <name>   yolov8|yolov11|yolov8_coco80|yolov5|yolov10|yolox (default: yolov8)\n");
    printf("  --model-config <json> Optional TDL model config JSON string/path\n");
    printf("  --vpss-grp <int>      SG2002 VPSS group ID (default: 0)\n");
    printf("  --vpss-chn <int>      SG2002 VPSS channel ID (default: 0)\n");
    printf("  --vpss-dev <int>      SG2002 VPSS dev for TDL preprocess (default: 0)\n");
    printf("  --venc-chn <int>      SG2002 VENC channel for JPEG preview (default: 1, -1=off)\n");
    printf("  --jpeg-vpss-chn <int> Optional NV21 VPSS channel for JPEG (-1=reuse vpss-chn)\n");
    printf("  --labels <csv>        Comma-separated class labels (else reads <model>.json)\n");
    printf("  --sim-fps <int>       Host VPSS simulation FPS (default: 10)\n");
    printf("  --sim-chicks <int>    Host synthetic chick count for tests (default: 0)\n");
    printf("  --workers <int>       API worker threads (default: 4)\n");
    printf("  --help                Show this help\n");
}

int main(int argc, char *argv[]) {
    cs_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.port = 1880;
    cfg.camera_port = 8090;
    cs_strlcpy(cfg.bind_host, "0.0.0.0", sizeof(cfg.bind_host));
    cs_strlcpy(cfg.db_path, "chicksight-db.json", sizeof(cfg.db_path));
    cs_strlcpy(cfg.model_type, "yolov8", sizeof(cfg.model_type));
    cfg.venc_chn = 1;
    cfg.jpeg_vpss_chn = -1;
    cfg.frame_width = 640;
    cfg.frame_height = 480;
    cfg.sim_fps = 10;
    cfg.worker_threads = 4;
    cfg.enable_jpeg_preview = 1;

    const char *env_port = getenv("CHICKSIGHT_PORT");
    if (env_port && atoi(env_port) > 0) cfg.port = atoi(env_port);
    const char *env_db = getenv("CHICKSIGHT_DB_PATH");
    if (env_db && env_db[0]) cs_strlcpy(cfg.db_path, env_db, sizeof(cfg.db_path));
    const char *env_model = getenv("CHICKSIGHT_MODEL_PATH");
    if (env_model && env_model[0]) cs_strlcpy(cfg.model_path, env_model, sizeof(cfg.model_path));
    const char *env_key = getenv("GEMINI_API_KEY");
    if (env_key && env_key[0]) cs_strlcpy(cfg.gemini_api_key, env_key, sizeof(cfg.gemini_api_key));

    static struct option long_opts[] = {
        {"port", required_argument, 0, 'p'},
        {"camera-port", required_argument, 0, 'c'},
        {"db", required_argument, 0, 'd'},
        {"model", required_argument, 0, 'm'},
        {"model-type", required_argument, 0, 't'},
        {"model-config", required_argument, 0, 'j'},
        {"vpss-grp", required_argument, 0, 'g'},
        {"vpss-chn", required_argument, 0, 'n'},
        {"vpss-dev", required_argument, 0, 'v'},
        {"venc-chn", required_argument, 0, 'e'},
        {"jpeg-vpss-chn", required_argument, 0, 'q'},
        {"labels", required_argument, 0, 'l'},
        {"sim-fps", required_argument, 0, 'f'},
        {"sim-chicks", required_argument, 0, 'k'},
        {"workers", required_argument, 0, 'w'},
        {"help", no_argument, 0, 'h'},
        {0, 0, 0, 0}
    };

    int opt;
    while ((opt = getopt_long(argc, argv, "p:c:d:m:t:j:g:n:v:e:q:l:f:k:w:h", long_opts, NULL)) != -1) {
        switch (opt) {
            case 'p': cfg.port = atoi(optarg); break;
            case 'c': cfg.camera_port = atoi(optarg); break;
            case 'd': cs_strlcpy(cfg.db_path, optarg, sizeof(cfg.db_path)); break;
            case 'm': cs_strlcpy(cfg.model_path, optarg, sizeof(cfg.model_path)); break;
            case 't': cs_strlcpy(cfg.model_type, optarg, sizeof(cfg.model_type)); break;
            case 'j': cs_strlcpy(cfg.model_config_json, optarg, sizeof(cfg.model_config_json)); break;
            case 'g': cfg.vpss_grp = atoi(optarg); break;
            case 'n': cfg.vpss_chn = atoi(optarg); break;
            case 'v': cfg.vpss_dev = atoi(optarg); break;
            case 'e': cfg.venc_chn = atoi(optarg); break;
            case 'q': cfg.jpeg_vpss_chn = atoi(optarg); break;
            case 'l': cs_strlcpy(cfg.labels_csv, optarg, sizeof(cfg.labels_csv)); break;
            case 'f': cfg.sim_fps = atoi(optarg); break;
            case 'k': cfg.sim_chicks = atoi(optarg); break;
            case 'w': cfg.worker_threads = atoi(optarg); break;
            case 'h': print_usage(argv[0]); return 0;
            default: print_usage(argv[0]); return 1;
        }
    }

    if (cfg.port <= 0 || cfg.port > 65535) {
        fprintf(stderr, "Invalid --port: %d\n", cfg.port);
        return 1;
    }
    if (cfg.camera_port < 0 || cfg.camera_port > 65535) {
        fprintf(stderr, "Invalid --camera-port: %d\n", cfg.camera_port);
        return 1;
    }
    cfg.enable_jpeg_preview = (cfg.venc_chn >= 0) ? 1 : 0;

    signal(SIGPIPE, SIG_IGN);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

#if defined(CHICKSIGHT_USE_LIBCURL) && CHICKSIGHT_USE_LIBCURL
    curl_global_init(CURL_GLOBAL_DEFAULT);
#endif

    cs_store_t *store = cs_store_create(cfg.db_path);
    cs_ws_hub_t *ws_hub = cs_ws_hub_create();
    cs_pipeline_t *pipeline = cs_pipeline_start(&cfg, store, ws_hub);
    cs_http_server_t *server = cs_http_server_start(&cfg, store, ws_hub, pipeline);
    if (!store || !ws_hub || !pipeline || !server) {
        fprintf(stderr, "Failed to initialize ChickSight C backend\n");
        cs_http_server_stop(server);
        cs_pipeline_stop(pipeline);
        cs_ws_hub_destroy(ws_hub);
        cs_store_destroy(store);
#if defined(CHICKSIGHT_USE_LIBCURL) && CHICKSIGHT_USE_LIBCURL
        curl_global_cleanup();
#endif
        return 1;
    }

    printf("ChickSight C Backend listening on http://%s:%d (ws://%s:%d/ws/live)\n",
           cfg.bind_host, cfg.port, cfg.bind_host, cfg.port);
    if (cs_http_server_has_camera_ws(server)) {
        printf("Direct reCamera-compatible WS stream listening on ws://%s:%d\n",
               cfg.bind_host, cfg.camera_port);
    } else if (cfg.camera_port > 0) {
        printf("Direct camera WS stream on port %d NOT bound (check warning above)\n",
               cfg.camera_port);
    }
    fflush(stdout);

    while (!g_stop_requested) {
        cs_sleep_ms(200);
    }

    printf("Shutting down ChickSight C Backend...\n");
    cs_http_server_stop(server);
    cs_pipeline_stop(pipeline);
    cs_ws_hub_destroy(ws_hub);
    cs_store_destroy(store);
#if defined(CHICKSIGHT_USE_LIBCURL) && CHICKSIGHT_USE_LIBCURL
    curl_global_cleanup();
#endif
    return 0;
}
