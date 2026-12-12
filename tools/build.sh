#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Canonical build, test, cross-compilation, emulation, benchmark, and validation entrypoint.
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "${ROOT_DIR}"

run_in_nix_if_needed() {
    local shell_attr="$1"
    local required_bin="$2"
    shift 2
    if command -v "${required_bin}" >/dev/null 2>&1; then
        "$@"
    elif command -v nix >/dev/null 2>&1; then
        nix develop ".#${shell_attr}" --command "$@"
    else
        echo "ERROR: required tool '${required_bin}' not found and nix is unavailable." >&2
        exit 1
    fi
}

cmd_help() {
    cat <<'EOF'
Usage: ./tools/build.sh <action>

Actions:
  all          Run format, tooling tests, host matrix (debug/release/sanitizers/tsan/clang),
               ARM bare-metal cross-builds, QEMU emulation, examples, and consume tests
  debug        Configure, build, and test host-debug preset
  release      Configure, build, and test host-release preset
  sanitizers   Configure, build, and test ASan + UBSan preset
  tsan         Configure, build, and test ThreadSanitizer preset
  clang        Configure, build, and test Clang preset
  arm          Cross-build and symbol-audit Cortex-M0+, M4, M7, and A9 targets
  arm64        Cross-build and execute AArch64 Linux tests under qemu-aarch64
  examples     Build and run all host examples
  emulate      Build and execute bare-metal Cortex-M firmware under qemu-system-arm
  consume      Install package and build/run independent find_package(aeolus) consumer
  benchmark    Build and run Aeolus performance benchmark suite
  soak         Run short smoke verification of all 4 endurance campaigns (use --seconds for full)
  format       Verify clang-format and static hygiene rules (no '..' includes, no '(void)' casts)
  format-fix   Apply clang-format in place to repository C/C++ sources
  validate     Full release-candidate validation suite (all + arm64 + release.sh check)
  clean        Remove local build/, install/, and dist/ directories
  help         Show this message
EOF
}

list_cpp_files() {
    find src examples benchmarks fuzz tests \
        -type f \( -name '*.hpp' -o -name '*.h' -o -name '*.cpp' -o -name '*.c' \) \
        ! -path '*/zephyr_native_sim/*' \
        ! -path '*/FreeRTOSConfig.h' \
        | sort
}

cmd_format() {
    echo "=== Checking static hygiene & formatting ==="
    if grep -rnE '#include\s+[<"]\.\.' src/ examples/ benchmarks/ fuzz/ tests/; then
        echo "ERROR: relative '..' include found." >&2
        exit 1
    fi
    if grep -rnE '^\s*\(void\)\s*[A-Za-z_]' src/core/ src/c_api/c_api.cpp src/platforms/ src/adapters/ --include='*.hpp' --include='*.cpp'; then
        echo "ERROR: C-style (void) cast found in C++ library sources." >&2
        exit 1
    fi
    if command -v clang-format >/dev/null 2>&1; then
        local files
        mapfile -t files < <(list_cpp_files)
        if [[ ${#files[@]} -gt 0 ]]; then
            clang-format --dry-run --Werror "${files[@]}"
        fi
    else
        echo "WARNING: clang-format not found; skipped format check." >&2
    fi
    python3 -m unittest discover -s tools -p 'test_*.py'
    echo "=== Format & hygiene check PASSED ==="
}

cmd_format_fix() {
    local files
    mapfile -t files < <(list_cpp_files)
    if [[ ${#files[@]} -gt 0 ]]; then
        clang-format -i "${files[@]}"
    fi
}

cmd_preset() {
    local preset="$1"
    echo "=== Preset: ${preset} ==="
    cmake --preset "${preset}"
    cmake --build --preset "${preset}"
    if [[ "${preset}" == "host-tsan" ]] && command -v setarch >/dev/null 2>&1; then
        setarch "$(uname -m)" -R ctest --preset "${preset}" --output-on-failure
    else
        ctest --preset "${preset}" --output-on-failure
    fi
}

cmd_clang() {
    echo "=== Preset: host-clang ==="
    if command -v nix >/dev/null 2>&1; then
        nix develop --command bash -c '
            set -euo pipefail
            cmake --preset host-clang
            cmake --build --preset host-clang
            ctest --preset host-clang --output-on-failure
        '
    else
        cmd_preset host-clang
    fi
}

cmd_arm() {
    echo "=== ARM Bare-Metal Cross-Builds & Symbol Audits ==="
    run_in_nix_if_needed arm arm-none-eabi-g++ bash -c '
        set -euo pipefail
        for p in arm-cortex-m0plus arm-cortex-m4 arm-cortex-m7 arm-cortex-a9; do
            echo "--- ${p} ---"
            cmake --preset "${p}"
            cmake --build --preset "${p}"
            python3 tools/check_no_alloc.py --nm arm-none-eabi-nm --forbid-libatomic \
                "build/${p}/src/core/libaeolus_core.a" \
                "build/${p}/src/c_api/libaeolus_c_api.a"
            python3 tools/report_footprint.py --size arm-none-eabi-size --label "${p}" \
                "build/${p}/src/core/libaeolus_core.a" \
                "build/${p}/src/c_api/libaeolus_c_api.a"
        done
    '
}

cmd_arm64() {
    echo "=== AArch64 Cross-Build & QEMU Execution ==="
    run_in_nix_if_needed aarch64 aarch64-unknown-linux-gnu-g++ bash -c '
        set -euo pipefail
        cmake --preset aarch64-linux -DAEOLUS_BUILD_EXAMPLES=OFF
        cmake --build --preset aarch64-linux
        ctest --preset aarch64-linux --output-on-failure
    '
}

cmd_emulate() {
    echo "=== Bare-Metal Cortex-M QEMU Emulation ==="
    run_in_nix_if_needed arm qemu-system-arm bash -c '
        set -euo pipefail
        cmake -S . -B build/arm-qemu-m3 -G Ninja \
            -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/arm-none-eabi.cmake \
            -DAEOLUS_ARM_CPU=cortex-m3 \
            -DCMAKE_BUILD_TYPE=MinSizeRel \
            -DAEOLUS_BUILD_QEMU_FIRMWARE=ON
        cmake --build build/arm-qemu-m3 --target aeolus_qemu_cortex_m.elf
        python3 tools/check_no_alloc.py --nm arm-none-eabi-nm --forbid-libatomic \
            build/arm-qemu-m3/src/core/libaeolus_core.a
        timeout 15s qemu-system-arm \
            -M mps2-an385 -nographic -monitor none -serial none \
            -icount shift=3 \
            -semihosting-config enable=on,target=native \
            -kernel build/arm-qemu-m3/examples/baremetal_qemu_cortex_m/aeolus_qemu_cortex_m.elf \
            < /dev/null
    '
}

cmd_examples() {
    echo "=== Building and Running Host Examples ==="
    cmake --preset host-release
    cmake --build --preset host-release
    ctest --preset host-release -R "^example_" --output-on-failure
}

cmd_consume() {
    echo "=== Installed-Package Consumer Verification (Host) ==="
    cmake --preset host-release
    cmake --build --preset host-release
    rm -rf install/host build/consume-host
    cmake --install build/host-release --prefix "${ROOT_DIR}/install/host"
    cmake -S examples/consume_package -B build/consume-host -G Ninja \
        -DCMAKE_PREFIX_PATH="${ROOT_DIR}/install/host"
    cmake --build build/consume-host
    ./build/consume-host/aeolus_consume_package
    if [[ -x build/consume-host/aeolus_consume_linux_epoll ]]; then
        ./build/consume-host/aeolus_consume_linux_epoll
    fi

    echo "=== Installed-Package Consumer Verification (ARM Cortex-M4) ==="
    run_in_nix_if_needed arm arm-none-eabi-g++ bash -c "
        set -euo pipefail
        cmake --preset arm-cortex-m4
        cmake --build --preset arm-cortex-m4
        rm -rf install/arm-m4 build/consume-arm-m4
        cmake --install build/arm-cortex-m4 --prefix '${ROOT_DIR}/install/arm-m4'
        cmake -S examples/consume_package -B build/consume-arm-m4 -G Ninja \
            -DCMAKE_TOOLCHAIN_FILE='${ROOT_DIR}/cmake/toolchains/arm-none-eabi.cmake' \
            -DAEOLUS_ARM_CPU=cortex-m4 \
            -DCMAKE_PREFIX_PATH='${ROOT_DIR}/install/arm-m4'
        cmake --build build/consume-arm-m4
    "
}

cmd_benchmark() {
    echo "=== Building and Running Benchmarks ==="
    cmake --preset host-release -DAEOLUS_BUILD_BENCHMARKS=ON
    cmake --build --preset host-release --target aeolus_bench
    ./build/host-release/benchmarks/aeolus_bench
}

cmd_soak() {
    local seconds="${1:-5}"
    echo "=== Running Endurance Harness Smoke (${seconds}s per campaign) ==="
    cmake --preset host-release -DAEOLUS_BUILD_BENCHMARKS=ON
    cmake --build --preset host-release --target aeolus_endurance
    local commit_sha
    commit_sha="$(git rev-parse --short=12 HEAD 2>/dev/null || echo uncommitted)"
    for c in daq concurrent timers desktop-io; do
        ./build/host-release/benchmarks/aeolus_endurance \
            --campaign "${c}" --seconds "${seconds}" --seed 20261210 \
            --checkpoint-interval 2 --commit "${commit_sha}"
    done
}

cmd_clean() {
    rm -rf build install dist
}

cmd_all() {
    cmd_format
    cmd_preset host-debug
    cmd_preset host-release
    cmd_preset host-sanitizers
    cmd_preset host-tsan
    cmd_clang
    cmd_arm
    cmd_emulate
    cmd_examples
    cmd_consume
}

cmd_validate() {
    cmd_all
    cmd_arm64
    ./tools/release.sh check
}

ACTION="${1:-all}"
shift || true

case "${ACTION}" in
    all) cmd_all ;;
    debug) cmd_preset host-debug ;;
    release) cmd_preset host-release ;;
    sanitizers) cmd_preset host-sanitizers ;;
    tsan) cmd_preset host-tsan ;;
    clang) cmd_clang ;;
    arm) cmd_arm ;;
    arm64) cmd_arm64 ;;
    examples) cmd_examples ;;
    emulate) cmd_emulate ;;
    consume) cmd_consume ;;
    benchmark) cmd_benchmark ;;
    soak) cmd_soak "$@" ;;
    format) cmd_format ;;
    format-fix) cmd_format_fix ;;
    validate) cmd_validate ;;
    clean) cmd_clean ;;
    help|-h|--help) cmd_help ;;
    *)
        echo "Unknown action: ${ACTION}" >&2
        cmd_help >&2
        exit 1
        ;;
esac
