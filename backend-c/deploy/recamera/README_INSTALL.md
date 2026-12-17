# Panduan Instalasi ChickSight Pure-C Backend di Seeed reCamera (SG2002)

Paket ZIP ini berisi binary C kompilasi silang RISC-V (`riscv64-unknown-linux-musl`) yang siap dijalankan di **Seeed Studio reCamera (SG2002 / eMMC)** sebagai pengganti langsung Node-RED + runner `sscma-node`, lengkap dengan init script `/etc/init.d/S92chicksight` dan script instalasi.

## Isi Paket Bundle

- `chicksight-backend` — Binary ELF 64-bit RISC-V (`musl`) hasil kompilasi dengan dukungan `TDL SDK` + `CVI VPSS` (menggunakan dynamic runtime loader `dlopen` ke `libtdl_core.so` & `libvpss.so`).
- `init.d/S92chicksight` — Init script SysVinit/BusyBox untuk auto-start saat boot serta kontrol `start|stop|restart|status`.
- `chicksight.conf` — File konfigurasi port, path `.cvimodel`, channel VPSS/VENC, label kelas, dan path database.
- `install.sh` — Script instalasi otomatis (sekaligus menghentikan & mencadangkan `S03node-red`, `S91sscma-node`, dan `S93sscma-supervisor` agar tidak bentrok port `1880`/`8090` maupun akses hardware TPU/VPSS).
- `uninstall.sh` — Script rollback untuk menghapus service ChickSight dan memulihkan service bawaan reCamera.
- `SHA256SUMS.txt` — Checksum integritas file paket.

---

## 1. Salin & Ekstrak Paket ke reCamera

Dari komputer/laptop Anda, kirim file ZIP ke reCamera (ganti `192.168.42.1` sesuai IP hotspot atau LAN kamera):

```bash
scp chicksight-backend-recamera-sg2002-riscv64-musl.zip root@192.168.42.1:/tmp/
ssh root@192.168.42.1
```

Di terminal SSH reCamera:

```sh
cd /tmp
unzip -o chicksight-backend-recamera-sg2002-riscv64-musl.zip -d /tmp/chicksight-pkg
cd /tmp/chicksight-pkg
sha256sum -c SHA256SUMS.txt
```

---

## 2. Jalankan Installer

```sh
sh install.sh
```

Yang dilakukan `install.sh`:
1. Menyalin binary ke `/opt/chicksight/bin/chicksight-backend`.
2. Membuat konfigurasi `/opt/chicksight/chicksight.conf` (konfigurasi lama tidak akan tertimpa jika sudah ada).
3. Menghentikan & memindahkan sementara `/etc/init.d/S03node-red`, `S91sscma-node`, dan `S93sscma-supervisor` ke `/etc/init.d/disabled/` agar port `1880`, `8090`, dan TPU SG2002 tidak saling mengunci.
4. Memasang `/etc/init.d/S92chicksight` dan langsung menjalankan layanan.
5. Memeriksa status melalui `http://127.0.0.1:1880/api/health`.

---

## 3. Memasang Model `.cvimodel` & Library Runtime TDL/VPSS

1. Letakkan model YOLO DOC (`.cvimodel`) beserta file pendamping `<nama_model>.json` (format SSCMA berisi `"classes": [...]` dan `"tscore"`) ke:
   - `/mnt/data/chicksight/doc_yolov8.cvimodel`
   - `/mnt/data/chicksight/doc_yolov8.json`
2. Pastikan `libtdl_core.so` dan `libvpss.so` (serta library dependensi `cvi_mpi` / `cviruntime`) tersedia di salah satu path berikut di reCamera:
   - `/usr/lib/` atau `/mnt/system/lib/` atau `/mnt/system/usr/lib/`
   - Atau letakkan langsung di `/opt/chicksight/lib/`
   > Jika library `.so` TDL/VPSS belum tersedia saat boot, backend tetap berjalan normal untuk REST API (`:1880`), WebSocket `/ws/live`, dan HTTP ingest (`POST /api/ingest/detections`), dengan status detail tercatat di `/var/log/chicksight-backend.log` dan `/api/health`.
3. Sesuaikan pengaturan bila perlu di `/opt/chicksight/chicksight.conf` (misalnya `CHICKSIGHT_MODEL`, `CHICKSIGHT_VPSS_CHN`, `CHICKSIGHT_JPEG_VPSS_CHN`, `CHICKSIGHT_VENC_CHN`, atau `CHICKSIGHT_LABELS`), lalu restart:
   ```sh
   /etc/init.d/S92chicksight restart
   ```

---

## 4. Verifikasi & Hubungkan ChickSight Mobile

Cek layanan & log di reCamera:

```sh
/etc/init.d/S92chicksight status
tail -f /var/log/chicksight-backend.log
```

Pada aplikasi **ChickSight Mobile**:
- Hubungkan HP ke Wi-Fi / Hotspot reCamera (`192.168.42.1`).
- Di layar Login atau tab **Kamera**, masukkan URL server `http://192.168.42.1:1880` (atau tekan **Pindai**).
- Stream deteksi langsung pada port `8090` (`ws://192.168.42.1:8090`) juga tersedia otomatis.

---

## 5. Rollback ke Firmware Bawaan Node-RED / SSCMA

Jika ingin kembali ke service bawaan reCamera:

```sh
sh /tmp/chicksight-pkg/uninstall.sh
```
