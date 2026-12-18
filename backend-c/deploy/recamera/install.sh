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

# Hentikan service lama jika sedang berjalan
if [ -x "$INIT_DST" ]; then
    "$INIT_DST" stop >/dev/null 2>&1 || true
fi

# Nonaktifkan service bawaan reCamera yang memakai port 1880 / 8090 / TPU agar tidak bentrok
for SVC in S03node-red S91sscma-node S93sscma-supervisor; do
    SVC_PATH="/etc/init.d/${SVC}"
    if [ -e "$SVC_PATH" ]; then
        echo "Menghentikan & mencadangkan service bawaan: ${SVC} -> ${DISABLED_INIT_DIR}/${SVC}"
        "$SVC_PATH" stop >/dev/null 2>&1 || true
        mv "$SVC_PATH" "${DISABLED_INIT_DIR}/${SVC}"
    fi
done

cp "$BIN_SRC" "${INSTALL_ROOT}/bin/chicksight-backend"
chmod 0755 "${INSTALL_ROOT}/bin/chicksight-backend"

# Salin library .so tambahan bila dibundel dalam paket
if [ -d "$LIB_SRC_DIR" ]; then
    for SO_FILE in "$LIB_SRC_DIR"/*.so*; do
        if [ -f "$SO_FILE" ]; then
            cp "$SO_FILE" "${INSTALL_ROOT}/lib/"
        fi
    done
fi

# Buat symlink library SG2002 bawaan reCamera (/mnt/system/...) ke /opt/chicksight/lib/
for LIB_ENTRY in \
    "libvpss.so:/mnt/system/usr/lib/libvpss.so:/mnt/system/lib/libvpss.so" \
    "libsys.so:/mnt/system/usr/lib/libsys.so:/mnt/system/lib/libsys.so" \
    "libcvi_sys.so:/mnt/system/usr/lib/libcvi_sys.so:/mnt/system/lib/libcvi_sys.so" \
    "libvenc.so:/mnt/system/usr/lib/libvenc.so:/mnt/system/lib/libvenc.so" \
    "libcvikernel.so:/mnt/system/lib/libcvikernel.so:/mnt/system/usr/lib/libcvikernel.so" \
    "libcviruntime.so:/mnt/system/lib/libcviruntime.so:/mnt/system/usr/lib/libcviruntime.so" \
    "libtdl_core.so:/mnt/system/usr/lib/libtdl_core.so:/mnt/system/lib/libtdl_core.so"
do
    LIB_NAME=${LIB_ENTRY%%:*}
    REST=${LIB_ENTRY#*:}
    CAND1=${REST%%:*}
    CAND2=${REST#*:}
    DST_SO="${INSTALL_ROOT}/lib/${LIB_NAME}"
    if [ ! -e "$DST_SO" ]; then
        if [ -e "$CAND1" ]; then
            ln -sf "$CAND1" "$DST_SO"
        elif [ -e "$CAND2" ]; then
            ln -sf "$CAND2" "$DST_SO"
        fi
    fi
done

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

cp "$INIT_SRC" "$INIT_DST"
chmod 0755 "$INIT_DST"

"$INIT_DST" start
sleep 1

echo ""
echo "Memeriksa endpoint /api/health..."
if command -v wget >/dev/null 2>&1; then
    wget -q -O - http://127.0.0.1:1880/api/health || true
    echo ""
elif command -v curl >/dev/null 2>&1; then
    curl -s http://127.0.0.1:1880/api/health || true
    echo ""
fi

echo "Instalasi selesai!"
echo "- Binary : ${INSTALL_ROOT}/bin/chicksight-backend"
echo "- Config : ${INSTALL_ROOT}/chicksight.conf"
echo "- Data   : ${DATA_DIR}"
echo "- Init   : ${INIT_DST} {start|stop|restart|status}"
echo "- Log    : /var/log/chicksight-backend.log"
