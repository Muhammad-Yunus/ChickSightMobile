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
    printf("  --probe-http <h> <p> [path]     Verify HTTP 200 GET and print response\n");
    printf("  --probe-ws <h> <p> [path]       Verify WebSocket 101 Switching Protocols\n");
    printf("  --probe-ws-live <h> <p> [path]  Verify /ws/live WebSocket upgrade route\n");
    printf("  --help                Show this help\n");
}

static int parse_cli_int(const char *flag, const char *val, int *out) {
    if (!cs_parse_int_strict(val, out)) {
        fprintf(stderr, "Invalid integer for %s: '%s'\n", flag, val ? val : "");
        return -1;
    }
    return 0;
}

int main(int argc, char *argv[]) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);

    if (argc >= 2 && strcmp(argv[1], "--probe-http") == 0) {
        if (argc < 4) {
            fprintf(stderr, "Usage: %s --probe-http <host> <port> [path]\n", argv[0]);
            return 2;
        }
        const char *host = argv[2];
        int port = 0;
        if (!cs_parse_int_strict(argv[3], &port) || port <= 0 || port > 65535) {
            fprintf(stderr, "Invalid probe port: '%s'\n", argv[3]);
            return 2;
        }
        const char *path = argc >= 5 ? argv[4] : "/api/health";
        int st = 0;
        char body[16384];
        bool ok = cs_probe_http_get(host, port, path, 2000, &st, body, sizeof(body));
        if (body[0]) printf("%s\n", body);
        return ok ? 0 : 1;
    }
    if (argc >= 2 && (strcmp(argv[1], "--probe-ws") == 0 || strcmp(argv[1], "--probe-ws-live") == 0)) {
        if (argc < 4) {
            fprintf(stderr, "Usage: %s %s <host> <port> [path]\n", argv[0], argv[1]);
            return 2;
        }
        bool allow_401 = (strcmp(argv[1], "--probe-ws-live") == 0);
        const char *host = argv[2];
        int port = 0;
        if (!cs_parse_int_strict(argv[3], &port) || port <= 0 || port > 65535) {
            fprintf(stderr, "Invalid probe port: '%s'\n", argv[3]);
            return 2;
        }
        const char *path = argc >= 5 ? argv[4] : (allow_401 ? "/ws/live" : "/");
        int st = 0;
        bool ok = cs_probe_ws_handshake(host, port, path, 2000, allow_401, &st);
        printf("ws_probe status=%d ok=%s\n", st, ok ? "true" : "false");
        return ok ? 0 : 1;
    }

    cs_log_init_from_env();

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
    if (env_port && env_port[0]) {
        int ep = 0;
        if (cs_parse_int_strict(env_port, &ep) && ep > 0 && ep <= 65535) {
            cfg.port = ep;
        } else {
            CS_LOGW("MAIN", "Ignoring invalid CHICKSIGHT_PORT='%s'", env_port);
        }
    }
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
            case 'p': if (parse_cli_int("--port", optarg, &cfg.port) != 0) return 1; break;
            case 'c': if (parse_cli_int("--camera-port", optarg, &cfg.camera_port) != 0) return 1; break;
            case 'd': cs_strlcpy(cfg.db_path, optarg, sizeof(cfg.db_path)); break;
            case 'm': cs_strlcpy(cfg.model_path, optarg, sizeof(cfg.model_path)); break;
            case 't': cs_strlcpy(cfg.model_type, optarg, sizeof(cfg.model_type)); break;
            case 'j': cs_strlcpy(cfg.model_config_json, optarg, sizeof(cfg.model_config_json)); break;
            case 'g': if (parse_cli_int("--vpss-grp", optarg, &cfg.vpss_grp) != 0) return 1; break;
            case 'n': if (parse_cli_int("--vpss-chn", optarg, &cfg.vpss_chn) != 0) return 1; break;
            case 'v': if (parse_cli_int("--vpss-dev", optarg, &cfg.vpss_dev) != 0) return 1; break;
            case 'e': if (parse_cli_int("--venc-chn", optarg, &cfg.venc_chn) != 0) return 1; break;
            case 'q': if (parse_cli_int("--jpeg-vpss-chn", optarg, &cfg.jpeg_vpss_chn) != 0) return 1; break;
            case 'l': cs_strlcpy(cfg.labels_csv, optarg, sizeof(cfg.labels_csv)); break;
            case 'f': if (parse_cli_int("--sim-fps", optarg, &cfg.sim_fps) != 0) return 1; break;
            case 'k': if (parse_cli_int("--sim-chicks", optarg, &cfg.sim_chicks) != 0) return 1; break;
            case 'w': if (parse_cli_int("--workers", optarg, &cfg.worker_threads) != 0) return 1; break;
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
    if (cfg.worker_threads < 1) {
        CS_LOGW("MAIN", "Clamping --workers %d -> 1", cfg.worker_threads);
        cfg.worker_threads = 1;
    } else if (cfg.worker_threads > 16) {
        CS_LOGW("MAIN", "Clamping --workers %d -> 16", cfg.worker_threads);
        cfg.worker_threads = 16;
    }
    if (cfg.sim_fps < 1) {
        CS_LOGW("MAIN", "Clamping --sim-fps %d -> 1", cfg.sim_fps);
        cfg.sim_fps = 1;
    } else if (cfg.sim_fps > 120) {
        CS_LOGW("MAIN", "Clamping --sim-fps %d -> 120", cfg.sim_fps);
        cfg.sim_fps = 120;
    }
    if (cfg.sim_chicks < 0) cfg.sim_chicks = 0;
    if (cfg.sim_chicks > 32) {
        CS_LOGW("MAIN", "Clamping --sim-chicks %d -> 32", cfg.sim_chicks);
        cfg.sim_chicks = 32;
    }
    cfg.enable_jpeg_preview = (cfg.venc_chn >= 0) ? 1 : 0;

    signal(SIGPIPE, SIG_IGN);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

#if defined(CHICKSIGHT_USE_LIBCURL) && CHICKSIGHT_USE_LIBCURL
    curl_global_init(CURL_GLOBAL_DEFAULT);
#endif

    CS_LOGI("MAIN", "Starting ChickSight Pure-C backend logLevel=%s port=%d camPort=%d db=%s model=%s type=%s vpss=(%d,%d) venc=%d workers=%d",
            cs_log_level_name(cs_log_get_level()), cfg.port, cfg.camera_port,
            cfg.db_path, cfg.model_path[0] ? cfg.model_path : "<none>",
            cfg.model_type, cfg.vpss_grp, cfg.vpss_chn, cfg.venc_chn, cfg.worker_threads);

    cs_store_t *store = cs_store_create(cfg.db_path);
    cs_ws_hub_t *ws_hub = cs_ws_hub_create();
    cs_pipeline_t *pipeline = cs_pipeline_start(&cfg, store, ws_hub);
    cs_http_server_t *server = cs_http_server_start(&cfg, store, ws_hub, pipeline);
    if (!store || !ws_hub || !pipeline || !server) {
        CS_LOGE("MAIN", "Failed to initialize ChickSight C backend (store=%p ws=%p pipe=%p srv=%p)",
                (void *)store, (void *)ws_hub, (void *)pipeline, (void *)server);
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

    cs_pipeline_stats_t final_ps;
    cs_pipeline_get_stats(pipeline, &final_ps);
    CS_LOGI("MAIN", "Shutdown requested (captured=%llu inferred=%llu dropped=%llu)",
            (unsigned long long)final_ps.captured_frames,
            (unsigned long long)final_ps.inferred_frames,
            (unsigned long long)final_ps.dropped_frames);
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
