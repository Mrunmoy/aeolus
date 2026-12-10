#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Build and execute the Zephyr native_sim/native/64 Aeolus sample app.
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
ZEPHYR_BASE="${ZEPHYR_BASE:-$HOME/ncs/v3.2.4/zephyr}"
BUILD_DIR="${ROOT_DIR}/build/zephyr-native-sim"

if [[ ! -d "${ZEPHYR_BASE}" ]]; then
    echo "ERROR: ZEPHYR_BASE not found at ${ZEPHYR_BASE}" >&2
    exit 1
fi

export ZEPHYR_BASE
export ZEPHYR_TOOLCHAIN_VARIANT="${ZEPHYR_TOOLCHAIN_VARIANT:-host}"
rm -rf "${BUILD_DIR}"

west build --no-sysbuild -b native_sim/native/64 \
    -d "${BUILD_DIR}" \
    "${ROOT_DIR}/examples/zephyr_native_sim" \
    -- -DEXTRA_ZEPHYR_MODULES="${ROOT_DIR}"

OUTPUT="$("${BUILD_DIR}/zephyr/zephyr.exe" -no-rt -stop_at=2 2>&1 || true)"
echo "${OUTPUT}"
if grep -q "AEOLUS_ZEPHYR:.*-> PASS" <<< "${OUTPUT}"; then
    exit 0
fi
echo "ERROR: Zephyr native_sim test did not report PASS" >&2
exit 1
