#!/bin/sh
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
BIN_SRC="${SCRIPT_DIR}/chicksight-backend"
INIT_SRC="${SCRIPT_DIR}/init.d/S92chicksight"
CONF_SRC="${SCRIPT_DIR}/chicksight.conf"

INSTALL_ROOT="/opt/chicksight"
DATA_DIR="/mnt/data/chicksight"
INIT_DST="/etc/init.d/S92chicksight"
DISABLED_INIT_DIR="/etc/init.d/disabled"

echo "=== ChickSight Pure-C Backend Installer for reCamera (SG2002) ==="

if [ "$(id -u)" -ne 0 ]; then
    echo "ERROR: Jalankan installer sebagai root (mis. sudo sh install.sh atau SSH root)."
    exit 1
fi

if [ ! -f "$BIN_SRC" ]; then
    echo "ERROR: File binary '$BIN_SRC' tidak ditemukan di dalam paket."
    exit 1
fi

mkdir -p "${INSTALL_ROOT}/bin" "${INSTALL_ROOT}/lib" "${DATA_DIR}" "${DISABLED_INIT_DIR}"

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

if [ -f "${INSTALL_ROOT}/chicksight.conf" ]; then
    cp "$CONF_SRC" "${INSTALL_ROOT}/chicksight.conf.default"
    echo "Konfigurasi lama dipertahankan di ${INSTALL_ROOT}/chicksight.conf"
    echo "Template konfigurasi terbaru disimpan ke ${INSTALL_ROOT}/chicksight.conf.default"
else
    cp "$CONF_SRC" "${INSTALL_ROOT}/chicksight.conf"
    chmod 0644 "${INSTALL_ROOT}/chicksight.conf"
    echo "Konfigurasi dibuat di ${INSTALL_ROOT}/chicksight.conf"
fi

cp "$INIT_SRC" "$INIT_DST"
chmod 0755 "$INIT_DST"

"$INIT_DST" start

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
echo "- Init   : ${INIT_DST} {start|stop|restart|status}"
echo "- Log    : /var/log/chicksight-backend.log"
