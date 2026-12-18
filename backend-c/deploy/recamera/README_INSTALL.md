# Panduan Instalasi ChickSight Pure-C Backend di Seeed reCamera (SG2002)

Paket ZIP ini berisi binary C kompilasi silang RISC-V (`riscv64-unknown-linux-musl`) yang siap dijalankan di **Seeed Studio reCamera (SG2002 / eMMC)** sebagai pengganti langsung Node-RED + runner `sscma-node`, lengkap dengan init script `/etc/init.d/S92chicksight` dan script instalasi.

Backend Pure-C ini menjalankan inferensi `.cvimodel` (YOLOv11 / YOLOv8) secara langsung ke TPU SG2002 menggunakan **library bawaan reCamera OS** (`/mnt/system/lib/libcviruntime.so`, `/mnt/system/lib/libcvikernel.so`, dan `/mnt/system/usr/lib/libvpss.so`) — **tanpa memerlukan `libtdl_core.so`**.

## Isi Paket Bundle

- `chicksight-backend` — Binary ELF 64-bit RISC-V (`musl`) dengan dukungan `CVI Runtime` + `CVI VPSS` (+ fallback opsional `libtdl_core.so` bila tersedia).
- `init.d/S92chicksight` — Init script SysVinit/BusyBox untuk auto-start saat boot serta kontrol `start|stop|restart|status`.
- `chicksight.conf` — File konfigurasi port, path `.cvimodel` (`/userdata/Models/model.cvimodel`), database (`/userdata/chicksight/chicksight-db.json`), channel VPSS/VENC, dan library path.
- `install.sh` — Script instalasi otomatis (remount `/` bila *read-only*, menyalin binary & init script, membersihkan symlink lama di `/opt/chicksight/lib/` agar library `/mnt/system/...` resolve langsung beserta `$ORIGIN/3rd`, memigrasikan config lama dari `/mnt/data/chicksight` ke `/userdata/chicksight`, serta menghentikan & mencadangkan `S93sscma-supervisor`, `S91sscma-node`, dan `S03node-red`).
- `uninstall.sh` — Script rollback untuk menghapus service ChickSight dan memulihkan service bawaan reCamera (data di `/userdata/chicksight` tetap aman).
- `SHA256SUMS.txt` — Checksum integritas file paket.

---

## 1. Salin & Ekstrak Paket ke reCamera

Dari komputer/laptop Anda, kirim file ZIP ke reCamera (ganti `192.168.42.1` sesuai IP hotspot atau LAN kamera):

```bash
scp chicksight-backend-recamera-sg2002-riscv64-musl.zip root@192.168.42.1:/userdata/
ssh root@192.168.42.1
```

Di terminal SSH reCamera (partisi `/userdata` bersifat read-write dengan kapasitas besar):

```sh
unzip -o /userdata/chicksight-backend-recamera-sg2002-riscv64-musl.zip -d /tmp/chicksight-pkg
cd /tmp/chicksight-pkg
sha256sum -c SHA256SUMS.txt
```

---

## 2. Jalankan Installer

```sh
sh install.sh
```

Yang dilakukan `install.sh`:
1. Memastikan init script `init.d/S92chicksight` valid & tidak kosong, serta melakukan `mount -o remount,rw /` otomatis jika rootfs `/` berstatus *read-only*.
2. Menghentikan & memindahkan sementara service pengganggu (`/etc/init.d/S93sscma-supervisor`, `S91sscma-node`, `S03node-red`, serta script `S*sscma*`/`S*node-red*` lainnya) ke `/etc/init.d/disabled/`, memverifikasi via `/proc/*/cmdline` bahwa **0 proses pengganggu** tersisa, dan memastikan port `1880` serta `8090` benar-benar bebas sebelum service baru dimulai.
3. Menyalin binary ke `/opt/chicksight/bin/chicksight-backend`.
4. Membuat direktori data persistensi pada partisi *read-write* `/userdata/chicksight/`.
5. Membersihkan symlink terisolasi lama di `/opt/chicksight/lib/` sehingga binary memuat langsung library bawaan reCamera (`/mnt/system/lib`, `/mnt/system/usr/lib`, `/mnt/system/usr/lib/3rd`).
6. Membuat `/opt/chicksight/chicksight.conf` dengan default `/userdata/Models/model.cvimodel` & `CHICKSIGHT_MODEL_TYPE="yolov11"` (konfigurasi lama tetap dipertahankan & path `/mnt/data/chicksight` dimigrasikan otomatis).
7. Memasang `/etc/init.d/S92chicksight`, menjalankan layanan, lalu **menunggu & memverifikasi hingga seluruh lapisan aktif penuh** (proses backend hidup, HTTP `:1880/api/health`, WebSocket `/ws/live`, WebSocket kamera `:8090` handshake `101`, model TPU termuat, serta stream kamera `capturedFrames > 0`) sebelum keluar. Gunakan `sh install.sh --allow-no-camera` bila menguji sementara tanpa sensor kamera.

---

## 3. Model `.cvimodel` & Konfigurasi Opsional

Secara bawaan `chicksight.conf` sudah mengarah ke model stok reCamera pada partisi `/userdata`:
- `/userdata/Models/model.cvimodel`
- `/userdata/Models/model.json` (berisi `"classes"`, `"tscore"`, `"tiou"`, dan ukuran input bila ada)

Jika Anda ingin mengganti model, tipe model (`yolov11`, `yolov8`, dll.), atau parameter VPSS/VENC:
1. Edit `/opt/chicksight/chicksight.conf`
2. Restart layanan:
   ```sh
   /etc/init.d/S92chicksight restart
   ```

---

## 4. Verifikasi & Hubungkan ChickSight Mobile

Cek layanan, `/api/health`, dan log di reCamera:

```sh
/etc/init.d/S92chicksight status
wget -q -O - http://127.0.0.1:1880/api/health
tail -f /var/log/chicksight-backend.log
```

Pada aplikasi **ChickSight Mobile**:
- Hubungkan HP ke Wi-Fi / Hotspot reCamera (`192.168.42.1` atau IP LAN kamera).
- Di layar Login atau tab **Kamera**, masukkan URL server `http://<IP_KAMERA>:1880` (atau tekan **Pindai**).
- Stream deteksi langsung pada port `8090` (`ws://<IP_KAMERA>:8090`) juga tersedia otomatis.

---

## 5. Rollback ke Firmware Bawaan Node-RED / SSCMA

Jika ingin kembali ke service bawaan reCamera:

```sh
sh /tmp/chicksight-pkg/uninstall.sh
```
