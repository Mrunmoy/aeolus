#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
"""Strict automatic and manual release eligibility gate for Aeolus."""

import argparse
import json
import re
import sys
from dataclasses import dataclass

SEMVER_RE = re.compile(r"^v?(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)(?:-[0-9A-Za-z.-]+)?$")
SHA_RE = re.compile(r"^[0-9a-f]{40}$")
EXPECTED_REPO = "Mrunmoy/aeolus"


@dataclass
class ReleaseGateInput:
    mode: str  # "auto" or "manual"
    repository: str
    target_branch: str
    release_sha: str
    version: str
    cmake_version: str
    ci_conclusion: str
    ci_head_sha: str
    ci_event: str
    pr_merged: bool
    pr_base_ref: str
    pr_merge_commit_sha: str
    existing_tags: list[str]
    publish_authorized: bool


def evaluate_release_gate(inp: ReleaseGateInput) -> tuple[bool, list[str]]:
    errors: list[str] = []

    if inp.repository != EXPECTED_REPO:
        errors.append(f"repository mismatch: got '{inp.repository}', expected '{EXPECTED_REPO}'")

    if inp.target_branch != "main":
        errors.append(f"target branch must be 'main', got '{inp.target_branch}'")

    if not SHA_RE.match(inp.release_sha):
        errors.append(f"invalid release SHA: '{inp.release_sha}'")

    if not SEMVER_RE.match(inp.version):
        errors.append(f"invalid semantic version: '{inp.version}'")

    norm_ver = inp.version.lstrip("v")
    norm_cmake = inp.cmake_version.lstrip("v")
    if norm_ver != norm_cmake:
        errors.append(f"version '{norm_ver}' does not match CMake project version '{norm_cmake}'")

    tag = f"v{norm_ver}"
    if tag in inp.existing_tags:
        errors.append(f"duplicate release prevented: tag '{tag}' already exists")

    if inp.ci_conclusion != "success":
        errors.append(f"main-push CI must succeed, got '{inp.ci_conclusion}'")

    if inp.ci_head_sha != inp.release_sha:
        errors.append(
            f"CI head SHA '{inp.ci_head_sha}' does not match release SHA '{inp.release_sha}'"
        )

    if inp.ci_event != "push":
        errors.append(f"release requires completed main-push CI, got event '{inp.ci_event}'")

    if inp.mode == "auto":
        if not inp.pr_merged:
            errors.append("automatic release requires a genuine merged pull request")
        if inp.pr_base_ref != "main":
            errors.append(f"PR base branch must be 'main', got '{inp.pr_base_ref}'")
        if inp.pr_merge_commit_sha != inp.release_sha:
            errors.append(
                f"PR merge_commit_sha '{inp.pr_merge_commit_sha}' does not match "
                f"release SHA '{inp.release_sha}'"
            )
    elif inp.mode != "manual":
        errors.append(f"unknown gate mode: '{inp.mode}'")

    if not inp.publish_authorized:
        errors.append("explicit publication authorization is required")

    return (len(errors) == 0, errors)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input-json", required=True, help="JSON payload with gate fields")
    args = parser.parse_args()

    with open(args.input_json, "r", encoding="utf-8") as fh:
        data = json.load(fh)

    inp = ReleaseGateInput(
        mode=data.get("mode", "auto"),
        repository=data.get("repository", ""),
        target_branch=data.get("target_branch", ""),
        release_sha=data.get("release_sha", ""),
        version=data.get("version", ""),
        cmake_version=data.get("cmake_version", ""),
        ci_conclusion=data.get("ci_conclusion", ""),
        ci_head_sha=data.get("ci_head_sha", ""),
        ci_event=data.get("ci_event", ""),
        pr_merged=bool(data.get("pr_merged", False)),
        pr_base_ref=data.get("pr_base_ref", ""),
        pr_merge_commit_sha=data.get("pr_merge_commit_sha", ""),
        existing_tags=list(data.get("existing_tags", [])),
        publish_authorized=bool(data.get("publish_authorized", False)),
    )

    ok, errors = evaluate_release_gate(inp)
    if not ok:
        for err in errors:
            print(f"GATE REJECT: {err}", file=sys.stderr)
        return 1

    print(f"GATE PASS: {inp.repository} {inp.version} @ {inp.release_sha} ({inp.mode})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
