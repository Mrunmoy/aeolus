#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Canonical release packaging, version resolution, gate verification, and guarded dispatch tool.
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "${ROOT_DIR}"

cmake_version() {
    grep -E 'VERSION [0-9]+\.[0-9]+\.[0-9]+' CMakeLists.txt | head -n 1 | awk '{print $2}'
}

cmd_help() {
    cat <<'EOF'
Usage: ./tools/release.sh <action> [args]

Actions:
  package [VERSION]  Build source archive and target-specific packages into dist/ with SHA256SUMS.txt
  next-version       Print current/next semantic version derived from CMakeLists.txt and git tags
  list               List existing local git tags and packaged archives in dist/
  trigger [VERSION]  Trigger GitHub release workflow (requires AEOLUS_RELEASE_PUBLISH=1)
  check              Run local release self-check (gate unit tests, version consistency, package verify)
  help               Show this message
EOF
}

cmd_next_version() {
    local ver
    ver="$(cmake_version)"
    echo "v${ver}"
}

cmd_list() {
    echo "=== Git tags ==="
    git tag -l 'v*' || true
    echo "=== dist/ packages ==="
    if [[ -d dist ]]; then
        ls -lh dist/
    else
        echo "(none)"
    fi
}

cmd_package() {
    local ver="${1:-$(cmake_version)}"
    ver="${ver#v}"
    local commit_sha
    commit_sha="$(git rev-parse HEAD)"

    rm -rf dist
    mkdir -p dist

    echo "=== Packaging Aeolus v${ver} @ ${commit_sha} ==="

    # 1. Commit-pinned source archive
    git archive --format=tar.gz --prefix="aeolus-${ver}/" -o "dist/aeolus-${ver}-src.tar.gz" HEAD

    # 2. Host Linux x86_64 MinSizeRel binary/header package
    cmake --preset host-minsizerel
    cmake --build --preset host-minsizerel
    python3 tools/check_no_alloc.py --nm nm \
        build/host-minsizerel/src/core/libaeolus_core.a \
        build/host-minsizerel/src/c_api/libaeolus_c_api.a
    local stage_host="dist/stage-linux-x86_64/aeolus-${ver}-linux-x86_64"
    mkdir -p "${stage_host}"
    cmake --install build/host-minsizerel --prefix "${ROOT_DIR}/${stage_host}"
    cp LICENSE NOTICE README.md "${stage_host}/" 2>/dev/null || cp LICENSE NOTICE "${stage_host}/"
    echo "${commit_sha}" > "${stage_host}/BUILD_COMMIT"
    python3 tools/report_footprint.py --size size --label "linux-x86_64" \
        --output "${stage_host}/footprint-linux-x86_64.md" \
        build/host-minsizerel/src/core/libaeolus_core.a \
        build/host-minsizerel/src/c_api/libaeolus_c_api.a
    python3 tools/generate_provenance.py \
        --mode package \
        --repo-root "${ROOT_DIR}" \
        --version "${ver}" \
        --commit "${commit_sha}" \
        --target "linux-x86_64" \
        --preset "host-minsizerel" \
        --build-type "MinSizeRel" \
        --compiler "${CXX:-c++}" \
        --dir "${ROOT_DIR}/${stage_host}" \
        --output "${ROOT_DIR}/${stage_host}/PROVENANCE.json"
    python3 tools/generate_provenance.py --verify "${ROOT_DIR}/${stage_host}/PROVENANCE.json" --dir "${ROOT_DIR}/${stage_host}"
    tar -C "dist/stage-linux-x86_64" -czf "dist/aeolus-${ver}-linux-x86_64.tar.gz" "aeolus-${ver}-linux-x86_64"
    rm -rf "dist/stage-linux-x86_64"

    # 3. ARM bare-metal Cortex-M4 MinSizeRel package (when arm-none-eabi or nix is available)
    if command -v arm-none-eabi-g++ >/dev/null 2>&1 || command -v nix >/dev/null 2>&1; then
        local arm_cmd="
            set -euo pipefail
            cmake --preset arm-cortex-m4
            cmake --build --preset arm-cortex-m4
            python3 tools/check_no_alloc.py --nm arm-none-eabi-nm --forbid-libatomic \
                build/arm-cortex-m4/src/core/libaeolus_core.a \
                build/arm-cortex-m4/src/c_api/libaeolus_c_api.a
            mkdir -p '${ROOT_DIR}/dist/stage-arm-m4/aeolus-${ver}-arm-cortex-m4'
            cmake --install build/arm-cortex-m4 --prefix '${ROOT_DIR}/dist/stage-arm-m4/aeolus-${ver}-arm-cortex-m4'
            cp LICENSE NOTICE '${ROOT_DIR}/dist/stage-arm-m4/aeolus-${ver}-arm-cortex-m4/'
            [ -f README.md ] && cp README.md '${ROOT_DIR}/dist/stage-arm-m4/aeolus-${ver}-arm-cortex-m4/' || true
            echo '${commit_sha}' > '${ROOT_DIR}/dist/stage-arm-m4/aeolus-${ver}-arm-cortex-m4/BUILD_COMMIT'
            python3 tools/report_footprint.py --size arm-none-eabi-size --label 'arm-cortex-m4' \
                --output '${ROOT_DIR}/dist/stage-arm-m4/aeolus-${ver}-arm-cortex-m4/footprint-arm-cortex-m4.md' \
                build/arm-cortex-m4/src/core/libaeolus_core.a \
                build/arm-cortex-m4/src/c_api/libaeolus_c_api.a
            python3 tools/generate_provenance.py \
                --mode package \
                --repo-root '${ROOT_DIR}' \
                --version '${ver}' \
                --commit '${commit_sha}' \
                --target 'arm-cortex-m4' \
                --preset 'arm-cortex-m4' \
                --build-type 'MinSizeRel' \
                --compiler 'arm-none-eabi-g++' \
                --dir '${ROOT_DIR}/dist/stage-arm-m4/aeolus-${ver}-arm-cortex-m4' \
                --output '${ROOT_DIR}/dist/stage-arm-m4/aeolus-${ver}-arm-cortex-m4/PROVENANCE.json'
            python3 tools/generate_provenance.py \
                --verify '${ROOT_DIR}/dist/stage-arm-m4/aeolus-${ver}-arm-cortex-m4/PROVENANCE.json' \
                --dir '${ROOT_DIR}/dist/stage-arm-m4/aeolus-${ver}-arm-cortex-m4'
        "
        if command -v arm-none-eabi-g++ >/dev/null 2>&1; then
            bash -c "${arm_cmd}"
        else
            nix develop .#arm --command bash -c "${arm_cmd}"
        fi
        tar -C "dist/stage-arm-m4" -czf "dist/aeolus-${ver}-arm-cortex-m4.tar.gz" "aeolus-${ver}-arm-cortex-m4"
        rm -rf "dist/stage-arm-m4"
    fi

    # 4. Release-level Provenance Manifest & SHA-256 checksums
    python3 tools/generate_provenance.py \
        --mode release \
        --repo-root "${ROOT_DIR}" \
        --version "${ver}" \
        --commit "${commit_sha}" \
        --target "release-bundle" \
        --preset "host-minsizerel+arm-cortex-m4" \
        --build-type "MinSizeRel" \
        --compiler "${CXX:-c++}" \
        --dir "${ROOT_DIR}/dist" \
        --output "${ROOT_DIR}/dist/PROVENANCE.json"
    python3 tools/generate_provenance.py --verify "${ROOT_DIR}/dist/PROVENANCE.json" --dir "${ROOT_DIR}/dist"
    (
        cd dist
        sha256sum *.tar.gz PROVENANCE.json > SHA256SUMS.txt
        sha256sum -c SHA256SUMS.txt
    )
    echo "=== Packaged release candidate in dist/ ==="
}

cmd_check() {
    echo "=== Running release gate unit tests ==="
    python3 -m unittest discover -s tools -p 'test_*.py'
    echo "=== Packaging and verifying checksums and provenance ==="
    cmd_package
    local ver
    ver="$(cmake_version)"
    if [[ ! -f "build/host-minsizerel/aeolusConfigVersion.cmake" ]]; then
        echo "ERROR: aeolusConfigVersion.cmake missing" >&2
        exit 1
    fi
    grep -q "PACKAGE_VERSION \"${ver}\"" build/host-minsizerel/aeolusConfigVersion.cmake
    python3 tools/generate_provenance.py --verify dist/PROVENANCE.json --dir dist
    echo "=== Release check PASSED for v${ver} ==="
}

cmd_trigger() {
    if [[ "${AEOLUS_RELEASE_PUBLISH:-0}" != "1" ]]; then
        echo "ERROR: Refusing to trigger release without explicit AEOLUS_RELEASE_PUBLISH=1 authorization." >&2
        exit 1
    fi
    local ver="${1:-$(cmd_next_version)}"
    local sha
    sha="$(git rev-parse HEAD)"
    gh workflow run release.yml \
        --repo Mrunmoy/aeolus \
        -f "version=${ver}" \
        -f "release_sha=${sha}" \
        -f "publish_authorized=true"
}

ACTION="${1:-help}"
shift || true

case "${ACTION}" in
    package) cmd_package "$@" ;;
    next-version) cmd_next_version ;;
    list) cmd_list ;;
    trigger) cmd_trigger "$@" ;;
    check) cmd_check ;;
    help|-h|--help) cmd_help ;;
    *)
        echo "Unknown action: ${ACTION}" >&2
        cmd_help >&2
        exit 1
        ;;
esac
