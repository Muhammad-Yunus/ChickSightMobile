# ChickSight Pure-C SG2002 Backend

Implementasi backend **100% bahasa C (C11 + POSIX pthreads)** sebagai pengganti/opsi *drop-in* yang **interchangeable** dengan backend Node-RED (`nodered/flows.json`), sekaligus menjalankan inferensi model `.cvimodel` pada TPU Sophgo SG2002 melalui **TDL SDK** dan **CVI VPSS**.

## Arsitektur Multi-Thread

1. **Thread 1 — `vpss_capture_thread` (`src/cs_pipeline.c`)**:
   - Mengambil frame video dari hardware VPSS SG2002 (`CVI_VPSS_GetChnFrame` -> `TDL_WrapFrame`) secara independen.
   - Opsional melakukan encoding preview JPEG (`TDL_EncodeFrameRaw`) untuk klien `:8090`.
   - Mengirimkan frame ke antrean ring terbatas (*drop-oldest backpressure*) lalu melepas VPSS frame dengan aman (`CVI_VPSS_ReleaseChnFrame`).
2. **Thread 2 — `tpu_inference_thread` (`src/cs_pipeline.c`)**:
   - Terpisah penuh dari thread VPSS dan thread API HTTP.
   - Membuka `.cvimodel` melalui `TDL_CreateHandle`, `TDL_OpenModel`, `TDL_SetModelThreshold`, menjalankan `TDL_Detection` + `TDL_Tracking` (beserta fallback IoU tracker C), menghitung garis potong (*line crossing*), menyimpan snapshot periodik ke `chicksight-db.json`, dan membroadcast ke `/ws/live` serta `:8090`.
3. **Thread 3+ — API Server & WebSocket Hub (`src/cs_http_server.c`, `src/cs_ws_hub.c`)**:
   - Thread `accept` + worker pool `pthreads` melayani seluruh REST API (`/api/health`, `/api/auth/*`, `/api/dashboard`, `/api/batches/*`, `/api/snapshots`, `/api/snapshots/export`, `/api/camera/*`, `/api/alerts/*`, `/api/ingest/detections`, `/api/ai/analyze`) dengan format JSON, status code, CORS, dan token Bearer **identik** dengan Node-RED (`"backend": "nodered"`).
   - Thread `ws_poll_thread` khusus mengelola koneksi WebSocket `/ws/live` & `:8090` berbasis `poll()` agar worker HTTP tidak pernah terblokir oleh klien WebSocket yang aktif lama.

## Build & Uji di Host (x86_64)

```bash
cd backend-c
make test
```

Menjalankan server mode simulasi / ingest HTTP:

```bash
./build/chicksight-backend --port 1880 --camera-port 8090 --db ./chicksight-db.json --sim-chicks 4
```

## Build Target SG2002 (RISC-V + Sophgo TDL SDK)

Verifikasi kompilasi objek RISC-V SG2002 terhadap header resmi `/opt/tdl_sdk` & `/opt/cvi_mpi`:

```bash
make sg2002-objs
```

Untuk link penuh dengan sysroot SG2002 SDK (berisi `libtdl_core.so`, `libtdl_utils.so`, `libvpss.so`, `libsys.so`, `libvb.so`, `libcviruntime.so`, dll.):

```bash
cmake -B build-sg2002 \
  -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-sg2002-riscv64.cmake \
  -DCHICKSIGHT_SG2002_TDL=ON \
  -DTDL_SDK_ROOT=/opt/tdl_sdk \
  -DCVI_MPI_ROOT=/opt/cvi_mpi \
  -DSG2002_SYSROOT=/path/to/sg2002/sysroot
cmake --build build-sg2002
```

Jalankan di board SG2002 (mis. reCamera / Milk-V Duo 256M):

```bash
./chicksight-backend --port 1880 --camera-port 8090 \
  --model /mnt/data/doc_yolov8.cvimodel --model-type yolov8 \
  --vpss-grp 0 --vpss-chn 0 --venc-chn 1 --db /mnt/data/chicksight-db.json
```

Catatan integrasi SG2002 / reCamera:
- **Companion `<model>.json` & `--labels`**: Jika tersedia file pendamping `<model>.json` (format SSCMA `"classes": [...]` & `"tscore"`), label kelas dimuat otomatis karena `TDL_Detection` hanya mengisi `class_id`. Dapat ditimpa dengan `--labels DOC,Defect`.
- **Dual VPSS / JPEG Preview**: Secara default preview JPEG (`TDL_EncodeFrameRaw`, format NV21/NV12) diambil *zero-copy* dari `--vpss-chn`. Jika `--vpss-chn` menggunakan `RGB_888`, arahkan preview ke channel NV21 terpisah dengan `--jpeg-vpss-chn <chn>` atau matikan VENC via `--venc-chn -1`.
- **Cakupan VI/ISP**: `cs_pipeline.c` menempel (*attach*) pada grup/channel VPSS SG2002 yang sudah aktif (`CVI_VPSS_GetChnFrame`) dan berfokus pada deteksi + tracking + HTTP/WS app server (tanpa membundel server RTSP/ONVIF atau inisialisasi sensor ISP mandiri).

