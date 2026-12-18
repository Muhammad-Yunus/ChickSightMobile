# ChickSight Pure-C SG2002 Backend

Implementasi backend **100% bahasa C (C11 + POSIX pthreads)** sebagai pengganti/opsi *drop-in* yang **interchangeable** dengan backend Node-RED (`flows.json`), sekaligus menjalankan inferensi model `.cvimodel` (YOLOv11 / YOLOv8) pada TPU Sophgo SG2002 melalui **CVI Runtime (`libcviruntime.so` + `libcvikernel.so`)** dan **CVI VPSS (`libvpss.so`)** bawaan stock firmware reCamera (tanpa memerlukan `libtdl_core.so`, dengan fallback opsional bila `libtdl_core.so` tersedia), serta format stream `:8090` yang selaras dengan runner **SSCMA reCamera** Seeed Studio.

## Arsitektur Multi-Thread & Isolasi Kegagalan

1. **Thread 1 — `vpss_capture_thread` (`src/cs_pipeline.c` + `src/cs_sg2002_cvi.c`)**:
   - Mengambil frame video dari hardware VPSS SG2002 (`CVI_VPSS_GetChnFrame`) secara independen.
   - Opsional melakukan encoding preview JPEG (`CVI_VENC_SendFrame`/`GetStream` pada `libvenc.so`, `TDL_EncodeFrameRaw`, atau fallback software JPEG Pure-C `src/cs_jpeg_sw.c` bila VENC hardware belum aktif) hanya saat ada klien `:8090` aktif—mendukung *zero-copy* pada `--vpss-chn` atau channel NV21/NV12 terpisah via `--jpeg-vpss-chn <chn>` (bisa dimatikan via `--venc-chn -1`).
   - Memasukkan frame ke antrean ring terbatas 4-slot (*drop-oldest backpressure*) agar capture VPSS tidak pernah macet menunggu TPU, lalu melepas frame VPSS (`CVI_VPSS_ReleaseChnFrame`) dengan aman.
2. **Thread 2 — `tpu_inference_thread` (`src/cs_pipeline.c` + `src/cs_sg2002_cvi.c` + `src/cs_yolo_post.c`)**:
   - Berjalan pada thread terpisah penuh dari thread VPSS maupun worker HTTP API.
   - Memuat `.cvimodel` langsung via `CVI_NN_RegisterModel` (`libcviruntime.so`), melakukan *letterbox preprocessing* C murni (`RGB888`/`BGR888`/planar/`NV21`/`NV12`/`YUV420P` ke `UINT8`/`INT8`/`BF16`/`FP32` `NCHW`/`NHWC`), menjalankan `CVI_NN_Forward`, lalu mendekode head **YOLOv11 / YOLOv8** (split DFL 6-head, combined DFL 3-head, single tensor `[1, 4+nc, N]`, maupun post-NMS `[N, 6]`) + NMS + C IoU tracker. Jika `CHICKSIGHT_PREFER_TDL=1` diset dan `libtdl_core.so` tersedia, backend juga mendukung fallback TDL SDK.
   - Melakukan validasi `isfinite()`, menghitung perpotongan garis (*line crossing*), memperbarui `chicksight-db.json` secara periodik (flush atomik), dan membroadcast frame ke `/ws/live` serta `:8090`.
3. **Thread 3+ — API Server & WebSocket Hub (`src/cs_http_server.c`, `src/cs_http_handlers.c`, `src/cs_ws_hub.c`)**:
   - Thread `accept` + worker pool `pthreads` melayani seluruh REST API (`/api/health`, `/api/auth/*`, `/api/dashboard`, `/api/batches/*`, `/api/snapshots`, `/api/snapshots/export`, `/api/camera/*`, `/api/alerts/*`, `/api/ingest/detections`, `/api/ai/analyze`) dengan skema JSON, HTTP status, CORS, dan token Bearer yang identik dengan Node-RED (`"backend": "nodered"`, `"engine": "chicksight-c-sg2002"`).
   - Setiap koneksi HTTP dilindungi `SO_RCVTIMEO` & `SO_SNDTIMEO` (5 detik), sedangkan klien WebSocket pada `ws_poll_thread` memakai `poll()` + `SO_SNDTIMEO` (1 detik) dan reference counting ber-generasi sehingga klien Wi-Fi yang terputus mendadak (*half-open*) otomatis dilepas tanpa memblokir thread TPU.

## Kompatibilitas SSCMA reCamera & `.cvimodel`

- **Resolusi Label Kelas (`<model>.json` & `--labels`)**: Membaca `<model>.json` / `--model-config` (format SSCMA `"classes": [...]`, `"tscore"`, `"tiou"`, `"input_width"`, `"input_height"`, `"input_size"` dengan menjaga indeks array untuk entri kosong/`null` sebagai `"class_<idx>"`). Dapat ditimpa melalui `--labels DOC,Defect`.
- **Kontrak Frame `:8090` (`INVOKE`)**: Mengirimkan `data.timestamp`, `data.resolution`, `data.boxes` 6 elemen `[x, y, w, h, score_pct, class_id]`, `data.tracks`, `data.labels`, `data.perf`, `data.fps`, `data.coordFormat`, dan opsional `data.image` (tanpa `data.count` agar tidak disalahartikan sebagai `nodeCounts`).

## Opsi CLI & Environment

| Flag / Env | Default | Keterangan |
| :--- | :--- | :--- |
| `--port <int>` / `CHICKSIGHT_PORT` | `1880` | Port HTTP REST API & `/ws/live` |
| `--camera-port <int>` | `8090` | Port stream WebSocket kompatibel reCamera (`0` = nonaktif) |
| `--db <path>` / `CHICKSIGHT_DB_PATH` | `chicksight-db.json` | File persistensi JSON (disarankan `/userdata/chicksight/chicksight-db.json` di reCamera) |
| `--model <path>` / `CHICKSIGHT_MODEL_PATH` | *(kosong)* | Path ke model `.cvimodel` SG2002 (mis. `/userdata/Models/model.cvimodel`) |
| `--model-type <name>` | `yolov8` | `yolov11`, `yolov11_coco80`, `yolov8`, `yolov8_coco80`, `yolov5`, `yolov5_coco80`, `yolov6`, `yolov7`, `yolov10`, `yolox`, `ppyoloe`, `custom` |
| `--model-config <json>` | *(kosong)* | String atau path JSON konfigurasi model (mis. `/userdata/Models/model.json`) |
| `--vpss-grp`, `--vpss-chn`, `--vpss-dev` | `0`, `0`, `0` | Grup, channel, dan device VPSS untuk capture |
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

`make test` menjalankan unit test C (`tests/test_unit.c`: kripto SHA-256/RFC6455, geometri garis & tracker, preprocessing NV21 + dekoder DFL/raw YOLOv11/YOLOv8, software JPEG encoder, konkurensi `cs_ws_hub`, pipeline multi-thread + store persistence, serta parsing `<model>.json`/`--labels`) dan uji kontrak E2E HTTP+WS (`tests/test_e2e_contract.py`).

## Build Target SG2002 (RISC-V + CVI Runtime / VPSS)

```bash
cmake -B build-recamera \
  -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-sg2002-recamera-musl.cmake \
  -DCHICKSIGHT_SG2002_TDL=ON \
  -DCHICKSIGHT_TDL_DLOPEN=ON \
  -DCHICKSIGHT_USE_LIBCURL=OFF \
  -DCVIRUNTIME_ROOT=/opt/cviruntime \
  -DCVI_MPI_ROOT=/opt/cvi_mpi \
  -DTDL_SDK_ROOT=/opt/tdl_sdk
cmake --build build-recamera
```

Menjalankan biner secara manual di Seeed reCamera (atau otomatis via `/etc/init.d/S92chicksight` & `deploy/recamera/install.sh`):

```sh
LD_LIBRARY_PATH="/opt/chicksight/lib:/mnt/system/lib:/mnt/system/usr/lib:/mnt/system/usr/lib/3rd:/usr/lib" \
  /opt/chicksight/bin/chicksight-backend \
  --port 1880 --camera-port 8090 \
  --model /userdata/Models/model.cvimodel --model-type yolov11 \
  --model-config /userdata/Models/model.json \
  --vpss-grp 0 --vpss-chn 0 --venc-chn 1 \
  --db /userdata/chicksight/chicksight-db.json
```
