#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
"""
Generate and verify structured release package provenance manifests (PROVENANCE.json)
for Aeolus source and target-specific binary packages.
"""

from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import os
import platform
import subprocess
import sys
from pathlib import Path


EMBEDDED_RUNTIME_PATHS = [
    "src/core/executor.cpp",
    "src/c_api/c_api.cpp",
    "src/platforms/baremetal",
    "src/adapters",
]


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def run_cmd(cmd: list[str]) -> str:
    try:
        out = subprocess.check_output(cmd, stderr=subprocess.STDOUT, text=True)
        return out.strip().splitlines()[0] if out.strip() else "unknown"
    except Exception:
        return "unknown"


def compute_embedded_runtime_sha256(repo_root: Path) -> str:
    """Deterministic SHA-256 over embedded runtime sources (excluding version header bump)."""
    files: list[Path] = []
    for rel in EMBEDDED_RUNTIME_PATHS:
        p = repo_root / rel
        if p.is_file():
            files.append(p)
        elif p.is_dir():
            for child in sorted(p.rglob("*")):
                if child.is_file() and "tests" not in child.parts:
                    files.append(child)
    h = hashlib.sha256()
    for f in sorted(set(files)):
        rel_str = f.relative_to(repo_root).as_posix()
        h.update(rel_str.encode("utf-8"))
        h.update(b"\0")
        h.update(sha256_file(f).encode("ascii"))
        h.update(b"\n")
    return h.hexdigest()


def collect_file_inventory(root: Path, exclude_names: set[str]) -> list[dict[str, object]]:
    inventory: list[dict[str, object]] = []
    for child in sorted(root.rglob("*")):
        if not child.is_file():
            continue
        rel = child.relative_to(root).as_posix()
        if child.name in exclude_names or rel in exclude_names:
            continue
        inventory.append(
            {
                "path": rel,
                "size_bytes": child.stat().st_size,
                "sha256": sha256_file(child),
            }
        )
    return inventory


def build_base_manifest(args: argparse.Namespace, repo_root: Path) -> dict[str, object]:
    commit_sha = args.commit or run_cmd(["git", "-C", str(repo_root), "rev-parse", "HEAD"])
    dirty_out = subprocess.run(
        ["git", "-C", str(repo_root), "status", "--porcelain"],
        capture_output=True,
        text=True,
        check=False,
    ).stdout.strip()
    git_dirty = bool(dirty_out)

    compiler_ver = run_cmd([args.compiler, "--version"]) if args.compiler else "n/a"
    cmake_ver = run_cmd(["cmake", "--version"])

    ci_run_id = os.environ.get("AEOLUS_CI_RUN_ID", os.environ.get("GITHUB_RUN_ID", "local"))
    ci_run_url = os.environ.get("AEOLUS_CI_RUN_URL", "")
    if not ci_run_url and os.environ.get("GITHUB_SERVER_URL") and os.environ.get("GITHUB_REPOSITORY") and ci_run_id != "local":
        ci_run_url = f"{os.environ['GITHUB_SERVER_URL']}/{os.environ['GITHUB_REPOSITORY']}/actions/runs/{ci_run_id}"
    ci_conclusion = os.environ.get("AEOLUS_CI_CONCLUSION", "local")
    ci_head_sha = os.environ.get("AEOLUS_CI_HEAD_SHA", commit_sha)

    return {
        "schema_version": "1.0",
        "package": "aeolus",
        "version": args.version.lstrip("v"),
        "repository": "Mrunmoy/aeolus",
        "source": {
            "commit_sha": commit_sha,
            "git_dirty": git_dirty,
            "embedded_runtime_sha256": compute_embedded_runtime_sha256(repo_root),
        },
        "build": {
            "target": args.target,
            "preset": args.preset,
            "build_type": args.build_type,
            "cxx_standard": "C++20",
            "cmake_version": cmake_ver,
            "built_utc": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        },
        "toolchain": {
            "compiler": args.compiler or "n/a",
            "compiler_version": compiler_ver,
            "host_os": platform.system(),
            "host_arch": platform.machine(),
        },
        "ci": {
            "workflow": "CI",
            "run_id": ci_run_id,
            "run_url": ci_run_url,
            "head_sha": ci_head_sha,
            "conclusion": ci_conclusion,
        },
        "qualification": {
            "physical_silicon_stm32f407": {
                "board": "FK407 (STM32F407ZGT6 @ 168 MHz)",
                "baremetal_tests": "10/10 PASS (DWT CYCCNT, real DMA2_Stream0, nested TIM3/TIM2 IRQs)",
                "freertos_tests": "7/7 PASS (ARM_CM4F static-only, real TIM2 + DMA2)",
                "threadx_tests": "7/7 PASS (cortex_m4/gnu static-only, real TIM2 + DMA2)",
                "zephyr_tests": "6/6 PASS (Zephyr v4.2.99, zero heap)",
                "baremetal_endurance_8h": "28800s PASS (28,799,999 DMA transfers, 12,708,483 work reconciled, 0 errors)",
                "report": "docs/QUALIFICATION_FK407.md",
            },
            "host_endurance": {
                "v0_1_0_campaigns": "4x8h PASS (daq, concurrent, timers, desktop-io)",
                "v0_1_1_targeted_linux_campaign": "8h linux-epoll-signal PASS (SIGUSR1 EINTR deadlines, eventfd wakeups, 0 errors)",
            },
        },
    }


def verify_manifest(manifest_path: Path, base_dir: Path) -> int:
    data = json.loads(manifest_path.read_text(encoding="utf-8"))
    if data.get("schema_version") != "1.0" or data.get("package") != "aeolus":
        print(f"ERROR: Invalid provenance schema in {manifest_path}", file=sys.stderr)
        return 1

    entries = data.get("files") or data.get("artifacts") or []
    if not entries:
        print(f"ERROR: No files or artifacts listed in {manifest_path}", file=sys.stderr)
        return 1

    for entry in entries:
        rel = entry["path"]
        target = base_dir / rel
        if not target.is_file():
            print(f"ERROR: Missing artifact listed in provenance: {target}", file=sys.stderr)
            return 1
        actual_size = target.stat().st_size
        actual_sha = sha256_file(target)
        if actual_size != entry["size_bytes"] or actual_sha != entry["sha256"]:
            print(
                f"ERROR: Checksum/size mismatch for {rel}: "
                f"expected ({entry['size_bytes']}, {entry['sha256']}), "
                f"got ({actual_size}, {actual_sha})",
                file=sys.stderr,
            )
            return 1

    print(
        f"PASS: Verified {len(entries)} item(s) in {manifest_path} "
        f"(aeolus v{data['version']} @ {data['source']['commit_sha'][:12]})"
    )
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Generate or verify Aeolus PROVENANCE.json")
    parser.add_argument("--verify", type=Path, help="Verify an existing PROVENANCE.json")
    parser.add_argument("--dir", type=Path, help="Directory of files/artifacts to inventory or verify")
    parser.add_argument("--output", type=Path, help="Output PROVENANCE.json path")
    parser.add_argument("--mode", choices=["package", "release"], default="package")
    parser.add_argument("--repo-root", type=Path, default=Path("."))
    parser.add_argument("--version", default="0.1.1")
    parser.add_argument("--commit", default="")
    parser.add_argument("--target", default="release")
    parser.add_argument("--preset", default="")
    parser.add_argument("--build-type", default="MinSizeRel")
    parser.add_argument("--compiler", default="")
    args = parser.parse_args()

    if args.verify:
        if not args.dir:
            parser.error("--dir is required with --verify")
        return verify_manifest(args.verify, args.dir)

    if not args.dir or not args.output:
        parser.error("--dir and --output are required when generating provenance")

    manifest = build_base_manifest(args, args.repo_root.resolve())
    if args.mode == "package":
        manifest["files"] = collect_file_inventory(args.dir, {"PROVENANCE.json"})
    else:
        artifacts = []
        for child in sorted(args.dir.glob("*.tar.gz")):
            artifacts.append(
                {
                    "path": child.name,
                    "size_bytes": child.stat().st_size,
                    "sha256": sha256_file(child),
                }
            )
        manifest["artifacts"] = artifacts

    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
