#!/bin/sh
set -eu

INIT_DST="/etc/init.d/S92chicksight"
DISABLED_INIT_DIR="/etc/init.d/disabled"
INSTALL_ROOT="/opt/chicksight"

if [ "$(id -u)" -ne 0 ]; then
    echo "ERROR: Jalankan uninstaller sebagai root."
    exit 1
fi

if [ -x "$INIT_DST" ]; then
    "$INIT_DST" stop || true
    rm -f "$INIT_DST"
fi

echo "Menghapus binary & init script ChickSight (data di /mnt/data/chicksight tetap aman)..."
rm -rf "${INSTALL_ROOT}/bin" "${INSTALL_ROOT}/chicksight.conf.default"
rm -f /var/run/chicksight-backend.pid

for SVC in S03node-red S91sscma-node S93sscma-supervisor; do
    if [ -e "${DISABLED_INIT_DIR}/${SVC}" ]; then
        echo "Mengembalikan service bawaan: ${SVC}"
        mv "${DISABLED_INIT_DIR}/${SVC}" "/etc/init.d/${SVC}"
        chmod 0755 "/etc/init.d/${SVC}"
        "/etc/init.d/${SVC}" start >/dev/null 2>&1 || true
    fi
done

echo "Rollback selesai."
