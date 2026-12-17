# ChickSight Pure-C SG2002 Backend

Implementasi backend **100% bahasa C (C11 + POSIX pthreads)** sebagai pengganti/opsi *drop-in* yang **interchangeable** dengan backend Node-RED (`flows.json`), sekaligus menjalankan inferensi model `.cvimodel` pada TPU Sophgo SG2002 melalui **TDL SDK** dan **CVI VPSS** dengan format stream `:8090` yang selaras dengan runner **SSCMA reCamera** Seeed Studio.

## Arsitektur Multi-Thread & Isolasi Kegagalan

1. **Thread 1 — `vpss_capture_thread` (`src/cs_pipeline.c`)**:
   - Mengambil frame video dari hardware VPSS SG2002 (`CVI_VPSS_GetChnFrame` -> `TDL_WrapFrame`) secara independen.
   - Opsional melakukan encoding preview JPEG (`TDL_EncodeFrameRaw`) hanya saat ada klien `:8090` aktif—mendukung *zero-copy* pada `--vpss-chn` atau channel NV21/NV12 terpisah via `--jpeg-vpss-chn <chn>` (bisa dimatikan via `--venc-chn -1`).
   - Memasukkan frame ke antrean ring terbatas 4-slot (*drop-oldest backpressure*) agar capture VPSS tidak pernah macet menunggu TPU, lalu melepas `TDLImage` dan frame VPSS (`CVI_VPSS_ReleaseChnFrame`) dengan aman.
2. **Thread 2 — `tpu_inference_thread` (`src/cs_pipeline.c`)**:
   - Berjalan pada thread terpisah penuh dari thread VPSS maupun worker HTTP API.
   - Membuka `.cvimodel` melalui `TDL_CreateHandle`, `TDL_OpenModel`, menjaga threshold tetap di `[0.05, 0.95]` agar tidak memicu singularitas logit `log(th / (1 - th))` di TDL YOLOv8, lalu menjalankan `TDL_Detection` + `TDL_Tracking` (dengan fallback IoU tracker C berprefiks `"fb-"` agar tidak bentrok dengan ID numerik SORT TDL).
   - Melakukan validasi `isfinite()` dan deteksi skala piksel vs ter-normalisasi **per frame** (`frame_is_norm` / `tracks_is_norm`), menghitung perpotongan garis (*line crossing*), memperbarui `chicksight-db.json` secara periodik (flush atomik), dan membroadcast frame ke `/ws/live` serta `:8090`.
3. **Thread 3+ — API Server & WebSocket Hub (`src/cs_http_server.c`, `src/cs_http_handlers.c`, `src/cs_ws_hub.c`)**:
   - Thread `accept` + worker pool `pthreads` melayani seluruh REST API (`/api/health`, `/api/auth/*`, `/api/dashboard`, `/api/batches/*`, `/api/snapshots`, `/api/snapshots/export`, `/api/camera/*`, `/api/alerts/*`, `/api/ingest/detections`, `/api/ai/analyze`) dengan skema JSON, HTTP status, CORS, dan token Bearer yang identik dengan Node-RED (`"backend": "nodered"`, `"engine": "chicksight-c-sg2002"`).
   - Setiap koneksi HTTP dilindungi `SO_RCVTIMEO` & `SO_SNDTIMEO` (5 detik), sedangkan klien WebSocket pada `ws_poll_thread` memakai `poll()` + `SO_SNDTIMEO` (1 detik) dan reference counting ber-generasi sehingga klien Wi-Fi yang terputus mendadak (*half-open*) otomatis dilepas tanpa memblokir thread TPU.

## Kompatibilitas SSCMA reCamera & `.cvimodel`

- **Resolusi Label Kelas (`<model>.json` & `--labels`)**: Karena `TDL_Detection` hanya mengisi `class_id`, backend otomatis membaca `<model>.json` (format SSCMA `"classes": [...]` dengan menjaga indeks array untuk entri kosong/`null` sebagai `"class_<idx>"`, serta `"tscore"` sebagai threshold default). Dapat ditimpa melalui `--labels DOC,Defect`.
- **Kontrak Frame `:8090` (`INVOKE`)**: Mengirimkan `data.timestamp`, `data.resolution`, `data.boxes` 6 elemen `[x, y, w, h, score_pct, class_id]`, `data.tracks`, `data.labels`, `data.perf`, `data.fps`, `data.coordFormat`, dan opsional `data.image` (dengan sengaja menghilangkan `data.count` agar tidak disalahartikan sebagai `nodeCounts`).

## Opsi CLI & Environment

| Flag / Env | Default | Keterangan |
| :--- | :--- | :--- |
| `--port <int>` / `CHICKSIGHT_PORT` | `1880` | Port HTTP REST API & `/ws/live` |
| `--camera-port <int>` | `8090` | Port stream WebSocket kompatibel reCamera (`0` = nonaktif) |
| `--db <path>` / `CHICKSIGHT_DB_PATH` | `chicksight-db.json` | File persistensi JSON |
| `--model <path>` / `CHICKSIGHT_MODEL_PATH` | *(kosong)* | Path ke model `.cvimodel` SG2002 |
| `--model-type <name>` | `yolov8` | `yolov8`, `yolov8_coco80`, `yolov5`, `yolov5_coco80`, `yolov6`, `yolov7`, `yolov10`, `yolox`, `ppyoloe` |
| `--model-config <json>` | *(kosong)* | String atau path JSON konfigurasi model TDL opsional |
| `--vpss-grp`, `--vpss-chn`, `--vpss-dev` | `0`, `0`, `0` | Grup, channel, dan device VPSS untuk capture & preprocess TDL |
| `--venc-chn <int>` | `1` | Channel VENC untuk JPEG preview (`-1` = matikan JPEG VENC) |
| `--jpeg-vpss-chn <int>` | `-1` | Channel VPSS NV21/NV12 terpisah untuk JPEG (`-1` = pakai `--vpss-chn`) |
| `--labels <csv>` | *(dari `<model>.json`)* | Daftar label kelas dipisahkan koma |
| `--sim-fps`, `--sim-chicks` | `10`, `0` | FPS simulator & jumlah objek uji di host non-SG2002 |
| `--workers <int>` | `4` | Jumlah thread worker HTTP (maks `16`) |
| `GEMINI_API_KEY` | *(kosong)* | API key untuk endpoint `POST /api/ai/analyze` (melalui libcurl) |

## Build & Pengujian di Host (x86_64)

```bash
cd backend-c
make test
```

`make test` menjalankan unit test C (`tests/test_unit.c`: kripto SHA-256/RFC6455, geometri garis & tracker, konkurensi `cs_ws_hub`, pipeline multi-thread + store persistence, serta parsing `<model>.json`/`--labels`) dan uji kontrak E2E HTTP+WS (`tests/test_e2e_contract.py`).

Menjalankan server mode simulasi di host:

```bash
./build/chicksight-backend --port 1880 --camera-port 8090 --db ./chicksight-db.json --sim-chicks 4
```

Verifikasi opsional dengan **AddressSanitizer + UBSan** dan **ThreadSanitizer**:

```bash
gcc -std=c11 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined -fno-omit-frame-pointer \
  -D_POSIX_C_SOURCE=200809L -DCHICKSIGHT_SG2002_TDL=0 -DCHICKSIGHT_USE_LIBCURL=1 \
  -Iinclude -Ithird_party/cjson src/*.c third_party/cjson/cJSON.c -o /tmp/chicksight_asan -lm -lpthread -lcurl
python3 tests/test_e2e_contract.py /tmp/chicksight_asan
```

## Build Target SG2002 (RISC-V + Sophgo TDL SDK)

Verifikasi kompilasi objek RISC-V SG2002 (`-Wall -Wextra`) terhadap header resmi `/opt/tdl_sdk` & `/opt/cvi_mpi`:

```bash
make sg2002-objs
```

Atau dengan CMake (`-Wall -Wextra -Wshadow`, mode objek tanpa link sysroot atau link penuh jika `SG2002_SYSROOT` tersedia):

```bash
cmake -B build-sg2002 \
  -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-sg2002-riscv64.cmake \
  -DCHICKSIGHT_SG2002_TDL=ON \
  -DTDL_SDK_ROOT=/opt/tdl_sdk \
  -DCVI_MPI_ROOT=/opt/cvi_mpi \
  -DSG2002_SYSROOT=/path/to/sg2002/sysroot
cmake --build build-sg2002
```

Menjalankan biner di board SG2002 (mis. reCamera / Milk-V Duo 256M):

```bash
./chicksight-backend --port 1880 --camera-port 8090 \
  --model /mnt/data/doc_yolov8.cvimodel --model-type yolov8 \
  --vpss-grp 0 --vpss-chn 0 --venc-chn 1 --db /mnt/data/chicksight-db.json
```

Catatan cakupan hardware:
- `cs_pipeline.c` menempel (*attach*) pada grup/channel VPSS SG2002 yang sudah aktif (`CVI_VPSS_GetChnFrame`) dan berfokus pada deteksi + tracking + server HTTP/WS aplikasi (tidak membundel server RTSP/ONVIF atau inisialisasi sensor VI/ISP mandiri).
