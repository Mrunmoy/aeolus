#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
"""Audit compiled Aeolus core archives/objects for forbidden heap, RTTI, exception, or OS symbols."""

import argparse
import re
import subprocess
import sys
from pathlib import Path

FORBIDDEN_PATTERNS = [
    r"\bmalloc\b",
    r"\bcalloc\b",
    r"\brealloc\b",
    r"\bfree\b",
    r"\b_Znwm\b",       # operator new(size_t)
    r"\b_Znwj\b",       # operator new(unsigned int)
    r"\b_Znam\b",       # operator new[](size_t)
    r"\b_Znaj\b",       # operator new[](unsigned int)
    r"\b_ZdlPv\b",      # operator delete(void*)
    r"\b_ZdaPv\b",      # operator delete[](void*)
    r"\b__cxa_throw\b",
    r"\b__cxa_allocate_exception\b",
    r"\b__gxx_personality_v0\b",
    r"\b__cxa_begin_catch\b",
    r"\bpthread_create\b",
    r"\bpthread_mutex_lock\b",
]

ARM_LIBATOMIC_PATTERNS = [
    r"\b__atomic_load_\d+\b",
    r"\b__atomic_store_\d+\b",
    r"\b__atomic_fetch_\w+_\d+\b",
    r"\b__atomic_compare_exchange_\d+\b",
]


def check_file(nm_bin: str, path: Path, forbid_libatomic: bool) -> list[str]:
    proc = subprocess.run(
        [nm_bin, "-u", "--defined-only=no", str(path)]
        if False
        else [nm_bin, "-u", str(path)],
        capture_output=True,
        text=True,
        check=False,
    )
    if proc.returncode != 0:
        return [f"nm failed on {path}: {proc.stderr.strip()}"]

    patterns = list(FORBIDDEN_PATTERNS)
    if forbid_libatomic:
        patterns.extend(ARM_LIBATOMIC_PATTERNS)

    violations: list[str] = []
    for line in proc.stdout.splitlines():
        sym = line.strip()
        for pat in patterns:
            if re.search(pat, sym):
                violations.append(f"{path.name}: forbidden undefined symbol: {sym}")
                break
    return violations


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--nm", default="nm", help="nm executable (e.g. nm or arm-none-eabi-nm)")
    parser.add_argument(
        "--forbid-libatomic",
        action="store_true",
        help="Also forbid libatomic helper calls (important for Cortex-M0/M0+)",
    )
    parser.add_argument("files", nargs="+", type=Path, help="Object (.o) or archive (.a) files")
    args = parser.parse_args()

    all_violations: list[str] = []
    for path in args.files:
        if not path.exists():
            all_violations.append(f"Missing target file: {path}")
            continue
        all_violations.extend(check_file(args.nm, path, args.forbid_libatomic))

    if all_violations:
        for v in all_violations:
            print(f"FAIL: {v}", file=sys.stderr)
        return 1

    print(f"PASS: audited {len(args.files)} file(s) with {args.nm}; zero forbidden symbols.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
