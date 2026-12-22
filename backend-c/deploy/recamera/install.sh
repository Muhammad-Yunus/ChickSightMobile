#!/bin/sh
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
BIN_SRC="${SCRIPT_DIR}/chicksight-backend"
INIT_SRC="${SCRIPT_DIR}/init.d/S92chicksight"
CONF_SRC="${SCRIPT_DIR}/chicksight.conf"
LIB_SRC_DIR="${SCRIPT_DIR}/lib"

INSTALL_ROOT="/opt/chicksight"
DATA_DIR="/userdata/chicksight"
INIT_DST="/etc/init.d/S92chicksight"
DISABLED_INIT_DIR="/etc/init.d/disabled"
LOGFILE="/var/log/chicksight-backend.log"

ALLOW_NO_CAMERA="${CHICKSIGHT_ALLOW_NO_CAMERA:-0}"
for ARG in "$@"; do
    case "$ARG" in
        --allow-no-camera) ALLOW_NO_CAMERA=1 ;;
    esac
done

echo "=== ChickSight Pure-C Backend Installer for reCamera (SG2002) ==="

if [ "$(id -u)" -ne 0 ]; then
    echo "ERROR: Jalankan installer sebagai root (mis. sudo sh install.sh atau SSH root)." >&2
    exit 1
fi

if [ ! -f "$BIN_SRC" ]; then
    echo "ERROR: File binary '$BIN_SRC' tidak ditemukan di dalam paket." >&2
    exit 1
fi

if [ ! -s "$INIT_SRC" ]; then
    echo "ERROR: Init script '$INIT_SRC' kosong (0 byte) atau tidak ditemukan." >&2
    exit 1
fi

if ! sh -n "$INIT_SRC" 2>/dev/null; then
    echo "ERROR: Init script '$INIT_SRC' gagal validasi sintaks sh -n." >&2
    exit 1
fi

# Pastikan partisi rootfs bisa ditulis jika stok OS reCamera mem-mount / secara read-only
if ! mkdir -p "${INSTALL_ROOT}/bin" "${INSTALL_ROOT}/lib" "${DISABLED_INIT_DIR}" 2>/dev/null || [ ! -w /etc/init.d ]; then
    echo "Filesystem / dalam mode read-only, mencoba remount read-write..."
    if ! mount -o remount,rw / 2>/dev/null; then
        echo "ERROR: Gagal remount '/' sebagai read-write. Jalankan 'mount -o remount,rw /' lalu ulangi." >&2
        exit 1
    fi
    mkdir -p "${INSTALL_ROOT}/bin" "${INSTALL_ROOT}/lib" "${DISABLED_INIT_DIR}"
fi

mkdir -p "${DATA_DIR}" "${DATA_DIR}/lib"

# Cari proses pengganggu lewat argv0 / exe / script target di /proc/*/cmdline
# (menghindari batas 15 char Linux comm serta tidak salah cocok dengan nama folder)
find_blocking_pids() {
    for CMD_FILE in /proc/[0-9]*/cmdline; do
        [ -r "$CMD_FILE" ] || continue
        PID="${CMD_FILE#/proc/}"
        PID="${PID%/cmdline}"
        [ "$PID" = "$$" ] && continue
        CMD_CONTENT=$( { tr '\0' '\n' < "$CMD_FILE"; } 2>/dev/null || true )
        [ -z "$CMD_CONTENT" ] && continue
        ARGV0=$(printf '%s\n' "$CMD_CONTENT" | sed -n '1p')
        ARGV1=$(printf '%s\n' "$CMD_CONTENT" | sed -n '2p')
        [ -z "$ARGV0" ] && continue
        ARGV0_BASE=$(basename "$ARGV0" 2>/dev/null || true)
        ARGV1_BASE=$(basename "$ARGV1" 2>/dev/null || true)
        EXE_PATH=$(readlink "/proc/${PID}/exe" 2>/dev/null || true)
        EXE_BASE=$(basename "$EXE_PATH" 2>/dev/null || true)
        MATCH=0
        case "$ARGV0_BASE" in
            sscma-supervisor|sscma-superviso|sscma-node|sscma_node|node-red|cvi_camera|cvi-camera|camera-daemon|chicksight-backend)
                MATCH=1 ;;
        esac
        case "$EXE_BASE" in
            sscma-supervisor|sscma-superviso|sscma-node|sscma_node|node-red|cvi_camera|cvi-camera|camera-daemon|chicksight-backend)
                MATCH=1 ;;
        esac
        case "$ARGV0_BASE" in
            sh|ash|bash|dash|node|python|python3)
                case "$ARGV1_BASE" in
                    *install.sh*|*uninstall.sh*|S92chicksight) ;;
                    *sscma*|*node-red*|*nodered*|*cvi_camera*|*cvi-camera*) MATCH=1 ;;
                esac
                ;;
        esac
        if [ "$MATCH" -eq 1 ]; then
            CMDLINE=$(tr '\0' ' ' < "$CMD_FILE" 2>/dev/null || true)
            echo "${PID}:${CMDLINE}"
        fi
    done
}

# Cek port TCP LISTEN murni dari /proc/net/tcp & /proc/net/tcp6
port_is_listening() {
    TARGET_PORT="$1"
    [ "$TARGET_PORT" -gt 0 ] 2>/dev/null || return 1
    HEX_PORT=$(printf '%04X' "$TARGET_PORT")
    for TCP_FILE in /proc/net/tcp /proc/net/tcp6; do
        [ -r "$TCP_FILE" ] || continue
        if awk -v hp=":${HEX_PORT}" 'NR > 1 { if ($4 == "0A" && substr($2, length($2) - 4) == hp) { found=1; exit 0 } } END { exit !found }' "$TCP_FILE" 2>/dev/null; then
            return 0
        fi
    done
    return 1
}

find_port_holder_info() {
    TARGET_PORT="$1"
    HEX_PORT=$(printf '%04X' "$TARGET_PORT")
    INODES=""
    for TCP_FILE in /proc/net/tcp /proc/net/tcp6; do
        [ -r "$TCP_FILE" ] || continue
        FOUND_INO=$(awk -v hp=":${HEX_PORT}" 'NR > 1 { if ($4 == "0A" && substr($2, length($2) - 4) == hp) print $10 }' "$TCP_FILE" 2>/dev/null || true)
        INODES="${INODES}${INODES:+ }${FOUND_INO}"
    done
    [ -z "$INODES" ] && return 0
    for INO in $INODES; do
        for FD_LINK in /proc/[0-9]*/fd/*; do
            [ -e "$FD_LINK" ] 2>/dev/null || continue
            TARGET=$(readlink "$FD_LINK" 2>/dev/null || ls -l "$FD_LINK" 2>/dev/null || true)
            case "$TARGET" in
                *"socket:[$INO]"*)
                    P="${FD_LINK#/proc/}"
                    P="${P%%/*}"
                    CMD=$(tr '\0' ' ' < "/proc/${P}/cmdline" 2>/dev/null || echo "unknown")
                    echo "PID ${P}: ${CMD}"
                    ;;
            esac
        done
    done
}

# Ekstrak angka field JSON sederhana secara portabel di BusyBox sh
extract_json_int() {
    JSON_STR="$1"
    KEY="$2"
    VAL=$(printf '%s' "$JSON_STR" | sed -n "s/.*\"${KEY}\":\([0-9][0-9]*\).*/\1/p" | head -n 1)
    echo "${VAL:-0}"
}

extract_json_bool() {
    JSON_STR="$1"
    KEY="$2"
    if printf '%s' "$JSON_STR" | grep -q "\"${KEY}\":true"; then
        echo "true"
    else
        echo "false"
    fi
}

# 1. Hentikan service lama ChickSight
echo ""
echo "[Pra-Instalasi] Menghentikan dan memvalidasi service pengganggu..."
if [ -x "$INIT_DST" ]; then
    "$INIT_DST" stop >/dev/null 2>&1 || true
fi

# 2. Hentikan & nonaktifkan semua service bawaan reCamera (supervisor dulu baru node-red & sscma)
KNOWN_BLOCKERS="S93sscma-supervisor S91sscma-node S03node-red"
DISCOVERED_BLOCKERS=""
for S_PATH in /etc/init.d/S*; do
    [ -e "$S_PATH" ] || continue
    S_BASE=$(basename "$S_PATH")
    [ "$S_BASE" = "S92chicksight" ] && continue
    case "$S_BASE" in
        *sscma*|*node-red*|*nodered*|*supervisor*|*cvi_camera*|*cvi-camera*|*camera-daemon*)
            DISCOVERED_BLOCKERS="${DISCOVERED_BLOCKERS} ${S_BASE}"
            ;;
    esac
done

for SVC in $KNOWN_BLOCKERS $DISCOVERED_BLOCKERS; do
    SVC_PATH="/etc/init.d/${SVC}"
    if [ -e "$SVC_PATH" ]; then
        echo "  -> Menghentikan & memindahkan: ${SVC} -> ${DISABLED_INIT_DIR}/${SVC}"
        "$SVC_PATH" stop >/dev/null 2>&1 || true
        mv "$SVC_PATH" "${DISABLED_INIT_DIR}/${SVC}"
    elif [ -x "${DISABLED_INIT_DIR}/${SVC}" ]; then
        "${DISABLED_INIT_DIR}/${SVC}" stop >/dev/null 2>&1 || true
    fi
done

if [ -f /etc/inittab ] && grep -E '^[^#].*(sscma|node-red)' /etc/inittab >/dev/null 2>&1; then
    echo "PERINGATAN: Ditemukan entri aktif sscma/node-red di /etc/inittab yang dapat melakukan auto-respawn:" >&2
    grep -E '^[^#].*(sscma|node-red)' /etc/inittab >&2 || true
fi

# Paksa hentikan sisa proses (termasuk sscma-superviso yang terpotong 15 char di BusyBox killall)
for PROC_NAME in sscma-supervisor sscma-superviso sscma-node node-red cvi_camera cvi-camera; do
    if command -v killall >/dev/null 2>&1; then
        killall -TERM "$PROC_NAME" 2>/dev/null || true
    fi
done

BLK_LIST=$(find_blocking_pids || true)
if [ -n "$BLK_LIST" ]; then
    echo "  -> Mengirim SIGTERM ke proses pengganggu yang tersisa..."
    printf '%s\n' "$BLK_LIST" | while IFS=: read -r BPID BCMD; do
        [ -n "$BPID" ] && kill -TERM "$BPID" 2>/dev/null || true
    done
fi

# Tunggu & verifikasi hingga benar-benar 0 proses pengganggu yang aktif (maks 10 detik)
STOP_WAIT=0
while [ "$STOP_WAIT" -lt 10 ]; do
    BLK_LIST=$(find_blocking_pids || true)
    [ -z "$BLK_LIST" ] && break
    if [ "$STOP_WAIT" -ge 3 ]; then
        printf '%s\n' "$BLK_LIST" | while IFS=: read -r BPID BCMD; do
            [ -n "$BPID" ] && kill -KILL "$BPID" 2>/dev/null || true
        done
        for PROC_NAME in sscma-supervisor sscma-superviso sscma-node node-red cvi_camera cvi-camera; do
            command -v killall >/dev/null 2>&1 && killall -KILL "$PROC_NAME" 2>/dev/null || true
        done
    fi
    sleep 1
    STOP_WAIT=$((STOP_WAIT + 1))
done

REMAINING_BLK=$(find_blocking_pids || true)
if [ -n "$REMAINING_BLK" ]; then
    echo "ERROR: Service/proses pengganggu belum berhenti penuh dan masih aktif:" >&2
    printf '%s\n' "$REMAINING_BLK" >&2
    echo "Hentikan proses tersebut secara manual (atau cek respawn di /etc/inittab), lalu jalankan ulang install.sh." >&2
    exit 1
fi
echo "  [OK] Semua proses sscma / node-red / kamera lama sudah berhenti penuh."

# Salin binary, library, dan konfigurasi sebelum cek port konfigurasi aktif
cp "$BIN_SRC" "${INSTALL_ROOT}/bin/chicksight-backend"
chmod 0755 "${INSTALL_ROOT}/bin/chicksight-backend"

# Bersihkan symlink terisolasi lama agar resolver library menggunakan /mnt/system/* beserta $ORIGIN/3rd asli
for OLD_LINK in "${INSTALL_ROOT}/lib/"*.so*; do
    if [ -L "$OLD_LINK" ]; then
        rm -f "$OLD_LINK"
    fi
done

if [ -d "$LIB_SRC_DIR" ]; then
    for SO_FILE in "$LIB_SRC_DIR"/*.so*; do
        if [ -f "$SO_FILE" ]; then
            cp "$SO_FILE" "${INSTALL_ROOT}/lib/"
        fi
    done
fi

rewrite_legacy_paths() {
    TARGET_CONF="$1"
    LEGACY_DIR="/mnt""/data/chicksight"
    if grep -q "$LEGACY_DIR" "$TARGET_CONF" 2>/dev/null; then
        TMP_CONF="${TARGET_CONF}.tmp"
        sed "s|${LEGACY_DIR}|/userdata/chicksight|g" "$TARGET_CONF" > "$TMP_CONF"
        mv "$TMP_CONF" "$TARGET_CONF"
    fi
}

if [ -f "${INSTALL_ROOT}/chicksight.conf" ]; then
    rewrite_legacy_paths "${INSTALL_ROOT}/chicksight.conf"
    cp "$CONF_SRC" "${INSTALL_ROOT}/chicksight.conf.default"
    rewrite_legacy_paths "${INSTALL_ROOT}/chicksight.conf.default"
    chmod 0644 "${INSTALL_ROOT}/chicksight.conf.default"
    echo "Konfigurasi lama dipertahankan & dimigrasikan ke /userdata di ${INSTALL_ROOT}/chicksight.conf"
    echo "Template konfigurasi terbaru disimpan ke ${INSTALL_ROOT}/chicksight.conf.default"
else
    cp "$CONF_SRC" "${INSTALL_ROOT}/chicksight.conf"
    rewrite_legacy_paths "${INSTALL_ROOT}/chicksight.conf"
    chmod 0644 "${INSTALL_ROOT}/chicksight.conf"
    echo "Konfigurasi dibuat di ${INSTALL_ROOT}/chicksight.conf"
fi

CHICKSIGHT_PORT="1880"
CHICKSIGHT_CAMERA_PORT="8090"
CHICKSIGHT_MODEL="/userdata/Models/model.cvimodel"
# shellcheck disable=SC1090
. "${INSTALL_ROOT}/chicksight.conf"

# 3. Verifikasi port target benar-benar bebas sebelum service dijalankan
PORT_WAIT=0
while [ "$PORT_WAIT" -lt 6 ]; do
    BUSY=""
    port_is_listening "$CHICKSIGHT_PORT" && BUSY="${BUSY} ${CHICKSIGHT_PORT}"
    if [ "${CHICKSIGHT_CAMERA_PORT:-0}" -gt 0 ] && port_is_listening "$CHICKSIGHT_CAMERA_PORT"; then
        BUSY="${BUSY} ${CHICKSIGHT_CAMERA_PORT}"
    fi
    [ -z "$BUSY" ] && break
    sleep 1
    PORT_WAIT=$((PORT_WAIT + 1))
done

BLOCKED_PORTS=""
port_is_listening "$CHICKSIGHT_PORT" && BLOCKED_PORTS="${BLOCKED_PORTS} ${CHICKSIGHT_PORT}"
if [ "${CHICKSIGHT_CAMERA_PORT:-0}" -gt 0 ] && port_is_listening "$CHICKSIGHT_CAMERA_PORT"; then
    BLOCKED_PORTS="${BLOCKED_PORTS} ${CHICKSIGHT_CAMERA_PORT}"
fi

if [ -n "$BLOCKED_PORTS" ]; then
    echo "ERROR: Port berikut masih terkunci oleh proses lain sebelum ChickSight dijalankan:${BLOCKED_PORTS}" >&2
    for BP in $BLOCKED_PORTS; do
        echo "  Pemegang port ${BP}:" >&2
        find_port_holder_info "$BP" >&2 || true
    done
    command -v netstat >/dev/null 2>&1 && netstat -tln 2>/dev/null | grep -E ':1880|:8090' >&2 || true
    exit 1
fi
echo "  [OK] Port ${CHICKSIGHT_PORT} (API/WS) dan ${CHICKSIGHT_CAMERA_PORT} (Kamera WS) bebas & siap digunakan."

cp "$INIT_SRC" "$INIT_DST"
chmod 0755 "$INIT_DST"

echo ""
echo "[Aktivasi] Menjalankan service ChickSight & memverifikasi kesiapan penuh..."
if ! "$INIT_DST" start; then
    echo "" >&2
    echo "--- Log Terakhir (${LOGFILE}) ---" >&2
    [ -f "$LOGFILE" ] && tail -n 60 "$LOGFILE" >&2 || echo "<log belum ada>" >&2
    echo "--- dmesg (tail -n 20) ---" >&2
    command -v dmesg >/dev/null 2>&1 && dmesg | tail -n 20 >&2 || true
    exit 1
fi

# 4. Tunggu & pastikan semua lapisan hidup penuh sebelum install.sh keluar:
#    (1) Proses aktif, (2) Backend HTTP /api/health, (3) WS /ws/live & :8090 handshake 101,
#    (4) Model TPU siap, (5) Stream VPSS kamera aktif (capturedFrames > 0)
BACKEND_BIN="${INSTALL_ROOT}/bin/chicksight-backend"
MAX_WAIT_SECS=35
ELAPSED=0

OK_PROC=0
OK_HTTP=0
OK_WS_LIVE=0
OK_WS_CAM=0
OK_MODEL=0
OK_STREAM=0
LAST_HEALTH=""

while [ "$ELAPSED" -lt "$MAX_WAIT_SECS" ]; do
    if ! "$INIT_DST" status >/dev/null 2>&1; then
        echo "ERROR: Proses chicksight-backend berhenti mendadak saat startup (detik ke-${ELAPSED})." >&2
        OK_PROC=0
        break
    fi
    if [ "$OK_PROC" -eq 0 ]; then
        OK_PROC=1
        echo "  [OK] Proses chicksight-backend aktif."
    fi

    HEALTH_JSON=$("$BACKEND_BIN" --probe-http 127.0.0.1 "$CHICKSIGHT_PORT" /api/health 2>/dev/null || true)
    if [ -n "$HEALTH_JSON" ] && printf '%s' "$HEALTH_JSON" | grep -q '"ok":true'; then
        LAST_HEALTH="$HEALTH_JSON"
        if [ "$OK_HTTP" -eq 0 ]; then
            OK_HTTP=1
            echo "  [OK] Backend HTTP API aktif di :${CHICKSIGHT_PORT}/api/health."
        fi

        if [ "$OK_WS_LIVE" -eq 0 ]; then
            if port_is_listening "$CHICKSIGHT_PORT" && \
               "$BACKEND_BIN" --probe-ws-live 127.0.0.1 "$CHICKSIGHT_PORT" /ws/live >/dev/null 2>&1; then
                OK_WS_LIVE=1
                echo "  [OK] WebSocket API (/ws/live di :${CHICKSIGHT_PORT}) aktif."
            fi
        fi

        if [ "$OK_WS_CAM" -eq 0 ]; then
            if [ "${CHICKSIGHT_CAMERA_PORT:-0}" -le 0 ]; then
                OK_WS_CAM=1
            elif port_is_listening "$CHICKSIGHT_CAMERA_PORT" && \
                 "$BACKEND_BIN" --probe-ws 127.0.0.1 "$CHICKSIGHT_CAMERA_PORT" / >/dev/null 2>&1; then
                OK_WS_CAM=1
                echo "  [OK] Direct Camera WebSocket :${CHICKSIGHT_CAMERA_PORT} merespons 101 Switching Protocols."
            fi
        fi

        MODEL_LOADED=$(extract_json_bool "$HEALTH_JSON" "modelLoaded")
        TPU_RUNNING=$(extract_json_bool "$HEALTH_JSON" "tpuRunning")
        VPSS_RUNNING=$(extract_json_bool "$HEALTH_JSON" "vpssRunning")
        CAPTURED=$(extract_json_int "$HEALTH_JSON" "capturedFrames")
        INFERRED=$(extract_json_int "$HEALTH_JSON" "inferredFrames")

        if [ "$OK_MODEL" -eq 0 ]; then
            if [ -z "${CHICKSIGHT_MODEL:-}" ] || [ ! -f "${CHICKSIGHT_MODEL}" ]; then
                if [ "$TPU_RUNNING" = "true" ]; then
                    OK_MODEL=1
                    echo "  [WARN] File model '${CHICKSIGHT_MODEL:-kosong}' tidak ditemukan; worker TPU berjalan tanpa model."
                fi
            elif [ "$MODEL_LOADED" = "true" ] && [ "$TPU_RUNNING" = "true" ]; then
                OK_MODEL=1
                echo "  [OK] TPU & model '${CHICKSIGHT_MODEL}' berhasil dimuat."
            fi
        fi

        if [ "$OK_STREAM" -eq 0 ]; then
            if [ "$VPSS_RUNNING" = "true" ] && [ "$CAPTURED" -gt 0 ]; then
                OK_STREAM=1
                echo "  [OK] Stream kamera VPSS aktif (capturedFrames=${CAPTURED}, inferredFrames=${INFERRED})."
            fi
        fi

        if [ "$OK_PROC" -eq 1 ] && [ "$OK_HTTP" -eq 1 ] && [ "$OK_WS_LIVE" -eq 1 ] && \
           [ "$OK_WS_CAM" -eq 1 ] && [ "$OK_MODEL" -eq 1 ] && [ "$OK_STREAM" -eq 1 ]; then
            break
        fi
    fi

    if [ $((ELAPSED % 5)) -eq 4 ]; then
        echo "  [..] Menunggu seluruh layanan siap (${ELAPSED}/${MAX_WAIT_SECS}s): http=${OK_HTTP} ws_live=${OK_WS_LIVE} ws_cam=${OK_WS_CAM} model=${OK_MODEL} stream=${OK_STREAM}..."
    fi
    sleep 1
    ELAPSED=$((ELAPSED + 1))
done

print_diagnostics() {
    echo ""
    echo "--- Ringkasan Status Verifikasi ---"
    echo "  Proses backend       : $([ "$OK_PROC" -eq 1 ] && echo OK || echo GAGAL)"
    echo "  HTTP API :${CHICKSIGHT_PORT}       : $([ "$OK_HTTP" -eq 1 ] && echo OK || echo GAGAL)"
    echo "  WebSocket /ws/live   : $([ "$OK_WS_LIVE" -eq 1 ] && echo OK || echo GAGAL)"
    echo "  Camera WS :${CHICKSIGHT_CAMERA_PORT}      : $([ "$OK_WS_CAM" -eq 1 ] && echo OK || echo GAGAL)"
    echo "  TPU & Model          : $([ "$OK_MODEL" -eq 1 ] && echo OK || echo GAGAL)"
    echo "  Kamera VPSS Stream   : $([ "$OK_STREAM" -eq 1 ] && echo OK || echo BELUM_AKTIF)"
    echo ""
    echo "--- /api/health ---"
    echo "${LAST_HEALTH:-<tidak ada respons>}"
    echo ""
    echo "--- Port Listening ---"
    if command -v netstat >/dev/null 2>&1; then
        netstat -tln 2>/dev/null | grep -E ":${CHICKSIGHT_PORT}|:${CHICKSIGHT_CAMERA_PORT}" || true
    fi
    echo ""
    echo "--- Library SG2002 ---"
    ls -la /mnt/system/lib/libcviruntime.so /mnt/system/lib/libcvikernel.so /mnt/system/usr/lib/libvpss.so 2>/dev/null || true
    echo ""
    echo "--- Log Terakhir (${LOGFILE}) ---"
    if [ -f "$LOGFILE" ]; then
        tail -n 50 "$LOGFILE" || true
    else
        echo "<log belum ada>"
    fi
}

FAIL_CORE=0
if [ "$OK_PROC" -eq 0 ] || [ "$OK_HTTP" -eq 0 ] || [ "$OK_WS_LIVE" -eq 0 ] || [ "$OK_WS_CAM" -eq 0 ]; then
    FAIL_CORE=1
fi

if [ "$FAIL_CORE" -eq 1 ]; then
    echo "" >&2
    echo "ERROR: Backend atau WebSocket belum berjalan penuh setelah ${MAX_WAIT_SECS} detik!" >&2
    print_diagnostics >&2
    exit 1
fi

if [ "$OK_MODEL" -eq 0 ] || [ "$OK_STREAM" -eq 0 ]; then
    print_diagnostics
    if [ "$ALLOW_NO_CAMERA" -eq 1 ]; then
        echo ""
        echo "PERINGATAN: Stream kamera/model belum aktif, melanjutkan karena --allow-no-camera diset."
    else
        echo "" >&2
        echo "ERROR: Backend & WebSocket (:1880/:8090) aktif, tetapi stream kamera / TPU belum mengalirkan frame dalam ${MAX_WAIT_SECS} detik." >&2
        echo "Pastikan sensor kamera & pipeline VI/VPSS siap, atau jalankan 'sh install.sh --allow-no-camera' untuk instalasi tanpa sensor." >&2
        exit 1
    fi
fi

echo ""
echo "=== Instalasi & Verifikasi Penuh Selesai! Semua service berjalan normal ==="
echo "- Binary : ${INSTALL_ROOT}/bin/chicksight-backend"
echo "- Config : ${INSTALL_ROOT}/chicksight.conf"
echo "- Data   : ${DATA_DIR}"
echo "- Init   : ${INIT_DST} {start|stop|restart|status}"
echo "- Health : ${LAST_HEALTH}"
echo "- Log    : ${LOGFILE}"
