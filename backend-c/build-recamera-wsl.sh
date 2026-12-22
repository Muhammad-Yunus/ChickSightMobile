#!/usr/bin/env bash
# ChickSight Pure-C SG2002 reCamera local build & bundle script for WSL2 / Ubuntu x86_64.
#
# Usage:
#   bash backend-c/build-recamera-wsl.sh
#
# Optional flags:
#   --skip-apt          Skip apt-get install step (when dependencies are already installed)
#   --skip-tests        Skip host unit & E2E tests
#   --with-sanitizers   Also run ASan+UBSan and TSan host tests
#   -h, --help          Show this help text
#
# Optional env overrides:
#   CVIRUNTIME_REF=master
#   CVI_MPI_REF=sg200x-dev
#   TDL_SDK_REF=master
#   DEPS_DIR=<path>     (default: <repo>/.ci-deps)
#   BUILD_DIR=<path>    (default: <repo>/build-recamera)
#   DIST_DIR=<path>     (default: <repo>/dist)

if [ -z "${BASH_VERSION:-}" ]; then
  exec bash "$0" "$@"
fi

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

DEPS_DIR="${DEPS_DIR:-${REPO_ROOT}/.ci-deps}"
BUILD_DIR="${BUILD_DIR:-${REPO_ROOT}/build-recamera}"
DIST_DIR="${DIST_DIR:-${REPO_ROOT}/dist}"

CVIRUNTIME_REF="${CVIRUNTIME_REF:-master}"
CVI_MPI_REF="${CVI_MPI_REF:-sg200x-dev}"
TDL_SDK_REF="${TDL_SDK_REF:-master}"

SKIP_APT=0
SKIP_TESTS=0
WITH_SANITIZERS=0

usage() {
  sed -n '2,19p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
}

while [ $# -gt 0 ]; do
  case "$1" in
    --skip-apt)
      SKIP_APT=1
      ;;
    --skip-tests)
      SKIP_TESTS=1
      ;;
    --with-sanitizers)
      WITH_SANITIZERS=1
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      echo "ERROR: Unknown option: $1" >&2
      usage >&2
      exit 1
      ;;
  esac
  shift
done

cd "${REPO_ROOT}"

echo "=== ChickSight Pure-C reCamera (SG2002) Local WSL2 Build ==="
echo "Repo:  ${REPO_ROOT}"
echo "Deps:  ${DEPS_DIR}"
echo "Build: ${BUILD_DIR}"
echo "Dist:  ${DIST_DIR}"

if [ "${SKIP_APT}" -eq 0 ]; then
  echo
  echo "[1/6] Installing host & cross-build dependencies..."
  sudo apt-get update
  sudo apt-get install -y --no-install-recommends \
    gcc make python3 libcurl4-openssl-dev \
    cmake ninja-build git zip unzip file binutils ca-certificates
else
  echo
  echo "[1/6] Skipping apt-get (--skip-apt)."
fi

if [ "${SKIP_TESTS}" -eq 0 ]; then
  echo
  echo "[2/6] Running host unit & E2E contract tests..."
  make -C backend-c clean test

  if [ "${WITH_SANITIZERS}" -eq 1 ]; then
    SRCS="backend-c/src/cs_common.c backend-c/src/cs_crypto.c backend-c/src/cs_tracker.c backend-c/src/cs_yolo_post.c backend-c/src/cs_store.c backend-c/src/cs_store_detect.c backend-c/src/cs_ws_hub.c backend-c/src/cs_pipeline.c backend-c/src/cs_jpeg_sw.c backend-c/src/cs_http_handlers.c backend-c/src/cs_http_server.c backend-c/third_party/cjson/cJSON.c"

    echo "  -> Running ASan + UBSan..."
    ASAN_FLAGS="-std=c11 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined -fno-omit-frame-pointer -D_POSIX_C_SOURCE=200809L -DCHICKSIGHT_SG2002_TDL=0 -DCHICKSIGHT_USE_LIBCURL=1 -Ibackend-c/include -Ibackend-c/third_party/cjson"
    # shellcheck disable=SC2086
    gcc ${ASAN_FLAGS} ${SRCS} backend-c/tests/test_unit.c -o /tmp/cs_unit_asan -lm -lpthread -lcurl
    # shellcheck disable=SC2086
    gcc ${ASAN_FLAGS} ${SRCS} backend-c/src/main.c -o /tmp/cs_bin_asan -lm -lpthread -lcurl
    /tmp/cs_unit_asan
    python3 backend-c/tests/test_e2e_contract.py /tmp/cs_bin_asan

    echo "  -> Running TSan..."
    TSAN_FLAGS="-std=c11 -O1 -g -Wall -Wextra -pthread -fsanitize=thread -D_POSIX_C_SOURCE=200809L -DCHICKSIGHT_SG2002_TDL=0 -DCHICKSIGHT_USE_LIBCURL=1 -Ibackend-c/include -Ibackend-c/third_party/cjson"
    # shellcheck disable=SC2086
    gcc ${TSAN_FLAGS} ${SRCS} backend-c/tests/test_unit.c -o /tmp/cs_unit_tsan -lm -lpthread -lcurl
    # shellcheck disable=SC2086
    gcc ${TSAN_FLAGS} ${SRCS} backend-c/src/main.c -o /tmp/cs_bin_tsan -lm -lpthread -lcurl
    /tmp/cs_unit_tsan
    python3 backend-c/tests/test_e2e_contract.py /tmp/cs_bin_tsan
  fi
else
  echo
  echo "[2/6] Skipping host tests (--skip-tests)."
fi

echo
echo "[3/6] Fetching/checking Sophgo RISC-V musl toolchain & SDK headers..."
mkdir -p "${DEPS_DIR}"

clone_hint() {
  echo "ERROR: Failed to clone $1 from GitHub." >&2
  echo "If github.com is blocked on this network, enable VPN/proxy or pre-populate ${DEPS_DIR}." >&2
  exit 1
}

if [ ! -x "${DEPS_DIR}/host-tools/gcc/riscv64-linux-musl-x86_64/bin/riscv64-unknown-linux-musl-gcc" ]; then
  rm -rf "${DEPS_DIR}/host-tools"
  git clone --depth=1 --filter=blob:none --sparse \
    https://github.com/sophgo/host-tools.git "${DEPS_DIR}/host-tools" || clone_hint "sophgo/host-tools"
  git -C "${DEPS_DIR}/host-tools" sparse-checkout set gcc/riscv64-linux-musl-x86_64
fi

if [ ! -f "${DEPS_DIR}/cviruntime/include/cviruntime.h" ]; then
  rm -rf "${DEPS_DIR}/cviruntime"
  git clone --depth=1 --filter=blob:none --sparse \
    --branch "${CVIRUNTIME_REF}" \
    https://github.com/sophgo/cviruntime.git "${DEPS_DIR}/cviruntime" || clone_hint "sophgo/cviruntime"
  git -C "${DEPS_DIR}/cviruntime" sparse-checkout set include
fi

ensure_cvi_mpi_headers() {
  local mpi_dir="${DEPS_DIR}/cvi_mpi"
  local req_headers="cvi_vpss.h cvi_vi.h cvi_isp.h cvi_sns_ctrl.h cvi_ae.h cvi_awb.h cvi_comm_isp.h"
  local missing=0
  local h
  if [ ! -d "${mpi_dir}/.git" ]; then
    missing=1
  else
    for h in ${req_headers}; do
      if [ -z "$(find "${mpi_dir}" -type f -name "${h}" 2>/dev/null | sed -n '1p')" ]; then
        missing=1
        break
      fi
    done
  fi

  if [ "${missing}" -eq 1 ]; then
    if [ ! -d "${mpi_dir}/.git" ]; then
      rm -rf "${mpi_dir}"
      git clone --depth=1 --filter=blob:none --sparse \
        --branch "${CVI_MPI_REF}" \
        https://github.com/sophgo/cvi_mpi.git "${mpi_dir}" || clone_hint "sophgo/cvi_mpi"
    fi
    local sparse_dirs
    sparse_dirs="$(
      git -C "${mpi_dir}" ls-tree -r --name-only HEAD | python3 -c '
import sys, os
targets = {
    "cvi_vpss.h", "cvi_vi.h", "cvi_isp.h", "cvi_sns_ctrl.h",
    "cvi_ae.h", "cvi_awb.h", "cvi_comm_isp.h", "cvi_comm_vi.h",
    "cvi_comm_vpss.h", "cvi_comm_sns.h", "cvi_comm_3a.h", "cvi_bin.h",
    "cvi_sys.h", "cvi_vb.h"
}
dirs = {"include"}
for raw in sys.stdin:
    p = raw.strip()
    if not p:
        continue
    name = os.path.basename(p)
    d = os.path.dirname(p)
    if any(skip in d for skip in ("cv180x", "cv182x", "cv183x", "mars", "athena")):
        continue
    if name in targets and d:
        dirs.add(d)
    elif p.startswith(("modules/isp/include/", "modules/bin/include/", "include/isp/")):
        dirs.add(d)
for d in sorted(dirs):
    print(d)
'
    )"
    echo "  -> Sparse-checking cvi_mpi dirs:"
    printf '%s\n' "${sparse_dirs}" | sed 's/^/     /'
    # shellcheck disable=SC2086
    git -C "${mpi_dir}" sparse-checkout set --cone ${sparse_dirs} || \
      git -C "${mpi_dir}" sparse-checkout set include modules/isp/include modules/bin/include
  fi

  echo "  -> Verified cvi_mpi headers:"
  for h in ${req_headers} cvi_bin.h; do
    local found
    found="$(find "${mpi_dir}" -type f -name "${h}" 2>/dev/null | sed -n '1p' || true)"
    echo "     ${h}: ${found:-MISSING}"
  done
}

ensure_cvi_mpi_headers

if [ ! -f "${DEPS_DIR}/tdl_sdk/include/c_apis/tdl_sdk.h" ]; then
  rm -rf "${DEPS_DIR}/tdl_sdk"
  git clone --depth=1 --filter=blob:none --sparse \
    --branch "${TDL_SDK_REF}" \
    https://github.com/sophgo/tdl_sdk.git "${DEPS_DIR}/tdl_sdk" || true
  if [ -d "${DEPS_DIR}/tdl_sdk/.git" ]; then
    git -C "${DEPS_DIR}/tdl_sdk" sparse-checkout set include || true
  fi
fi

export PATH="${DEPS_DIR}/host-tools/gcc/riscv64-linux-musl-x86_64/bin:${PATH}"
riscv64-unknown-linux-musl-gcc --version | head -n 1

echo
echo "[4/6] Cross-compiling chicksight-backend for reCamera (SG2002 RISC-V64 musl)..."
cmake -S backend-c -B "${BUILD_DIR}" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="${REPO_ROOT}/backend-c/cmake/toolchain-sg2002-recamera-musl.cmake" \
  -DCHICKSIGHT_SG2002_TDL=ON \
  -DCHICKSIGHT_TDL_DLOPEN=ON \
  -DCHICKSIGHT_REQUIRE_VI_ISP=ON \
  -DCHICKSIGHT_USE_LIBCURL=OFF \
  -DCHICKSIGHT_BUILD_TESTS=OFF \
  -DCVIRUNTIME_ROOT="${DEPS_DIR}/cviruntime" \
  -DCVI_MPI_ROOT="${DEPS_DIR}/cvi_mpi" \
  -DTDL_SDK_ROOT="${DEPS_DIR}/tdl_sdk"

cmake --build "${BUILD_DIR}" --target chicksight-backend
riscv64-unknown-linux-musl-strip --strip-unneeded "${BUILD_DIR}/chicksight-backend"

echo
echo "[5/6] Verifying ELF binary & deployment scripts..."
BIN="${BUILD_DIR}/chicksight-backend"
FILE_OUT="$(file "${BIN}")"
echo "${FILE_OUT}"
echo "${FILE_OUT}" | grep -q "ELF 64-bit LSB"
echo "${FILE_OUT}" | grep -qi "RISC-V"
riscv64-unknown-linux-musl-readelf -l "${BIN}" | grep -E "INTERP|interpreter" || true
DYNSYMS="$(riscv64-unknown-linux-musl-readelf -W --dyn-syms "${BIN}")"
for sym in __atomic_compare_exchange_1 memcpy memmove memset; do
  printf '%s\n' "${DYNSYMS}" | grep -qE "[[:space:]]${sym}$"
done
echo "  [OK] __atomic_compare_exchange_1 + safe memcpy/memmove/memset exported in .dynsym"

sh -n backend-c/deploy/recamera/init.d/S92chicksight
sh -n backend-c/deploy/recamera/install.sh
sh -n backend-c/deploy/recamera/uninstall.sh
if grep -q '/mnt/data/' \
  backend-c/deploy/recamera/install.sh \
  backend-c/deploy/recamera/chicksight.conf \
  backend-c/deploy/recamera/init.d/S92chicksight \
  backend-c/deploy/recamera/uninstall.sh; then
  echo "ERROR: Legacy /mnt/data/ path found in deployment config/scripts" >&2
  exit 1
fi

echo
echo "[6/6] Packaging deployment ZIP..."
STAGE="${DIST_DIR}/chicksight-backend-recamera-sg2002"
ZIP_NAME="chicksight-backend-recamera-sg2002-riscv64-musl.zip"
rm -rf "${DIST_DIR}"
mkdir -p "${STAGE}/init.d"

cp "${BIN}" "${STAGE}/chicksight-backend"
cp backend-c/deploy/recamera/init.d/S92chicksight "${STAGE}/init.d/S92chicksight"
cp backend-c/deploy/recamera/chicksight.conf "${STAGE}/chicksight.conf"
cp backend-c/deploy/recamera/install.sh "${STAGE}/install.sh"
cp backend-c/deploy/recamera/uninstall.sh "${STAGE}/uninstall.sh"
cp backend-c/deploy/recamera/README_INSTALL.md "${STAGE}/README_INSTALL.md"

chmod 0755 \
  "${STAGE}/chicksight-backend" \
  "${STAGE}/init.d/S92chicksight" \
  "${STAGE}/install.sh" \
  "${STAGE}/uninstall.sh"
chmod 0644 \
  "${STAGE}/chicksight.conf" \
  "${STAGE}/README_INSTALL.md"

{
  echo "ChickSight Pure-C SG2002 reCamera Build (WSL2/Local)"
  echo "Commit: $(git rev-parse --short HEAD 2>/dev/null || echo local)"
  echo "Ref: $(git rev-parse --abbrev-ref HEAD 2>/dev/null || echo local)"
  echo "Built-At: $(date -u +%Y-%m-%dT%H:%M:%SZ)"
  echo "Compiler: $(riscv64-unknown-linux-musl-gcc --version | head -n 1)"
  echo "CVIRuntime-Ref: $(git -C "${DEPS_DIR}/cviruntime" rev-parse --short HEAD 2>/dev/null || echo unknown)"
  echo "CVI-MPI-Ref: $(git -C "${DEPS_DIR}/cvi_mpi" rev-parse --short HEAD 2>/dev/null || echo unknown)"
  echo "TDL-SDK-Ref: $(git -C "${DEPS_DIR}/tdl_sdk" rev-parse --short HEAD 2>/dev/null || echo optional-none)"
  echo "Flags: CHICKSIGHT_SG2002_TDL=ON CHICKSIGHT_TDL_DLOPEN=ON CHICKSIGHT_USE_LIBCURL=OFF"
} > "${STAGE}/BUILD_INFO.txt"

(
  cd "${STAGE}"
  sha256sum \
    chicksight-backend \
    init.d/S92chicksight \
    chicksight.conf \
    install.sh \
    uninstall.sh \
    README_INSTALL.md \
    BUILD_INFO.txt > SHA256SUMS.txt
  zip -r -9 "../${ZIP_NAME}" .
)

unzip -t "${DIST_DIR}/${ZIP_NAME}" >/dev/null
echo
echo "=== DONE ==="
ls -lh "${DIST_DIR}/${ZIP_NAME}"
echo "Upload ke reCamera:"
echo "  scp ${DIST_DIR}/${ZIP_NAME} root@192.168.42.1:/tmp/"
