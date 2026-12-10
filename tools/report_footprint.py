#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
"""Generate a Markdown footprint report from ELF or static library archives."""

import argparse
import subprocess
import sys
from pathlib import Path


def parse_size_output(size_bin: str, target: Path) -> list[tuple[str, int, int, int]]:
    proc = subprocess.run([size_bin, str(target)], capture_output=True, text=True, check=False)
    if proc.returncode != 0:
        raise RuntimeError(f"{size_bin} failed on {target}: {proc.stderr.strip()}")

    rows: list[tuple[str, int, int, int]] = []
    for line in proc.stdout.splitlines()[1:]:
        parts = line.split()
        if len(parts) >= 6:
            text_b = int(parts[0])
            data_b = int(parts[1])
            bss_b = int(parts[2])
            name = " ".join(parts[5:])
            rows.append((name, text_b, data_b, bss_b))
    return rows


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--size", default="size", help="size executable (size or arm-none-eabi-size)")
    parser.add_argument("--label", default="target", help="Target label for Markdown heading")
    parser.add_argument("--output", type=Path, default=None, help="Optional output Markdown path")
    parser.add_argument("files", nargs="+", type=Path)
    args = parser.parse_args()

    lines = [
        f"## Footprint Report — {args.label}",
        "",
        "| Object / Binary | `.text` (B) | `.data` (B) | `.bss` (B) | Flash (B) | Static RAM (B) |",
        "| --- | ---: | ---: | ---: | ---: | ---: |",
    ]

    total_text = 0
    total_data = 0
    total_bss = 0
    for f in args.files:
        for name, t, d, b in parse_size_output(args.size, f):
            total_text += t
            total_data += d
            total_bss += b
            lines.append(f"| `{name}` | {t} | {d} | {b} | {t + d} | {d + b} |")

    lines.append(
        f"| **Total** | **{total_text}** | **{total_data}** | **{total_bss}** "
        f"| **{total_text + total_data}** | **{total_data + total_bss}** |"
    )
    report = "\n".join(lines) + "\n"

    if args.output is not None:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(report, encoding="utf-8")
    else:
        print(report, end="")
    return 0


if __name__ == "__main__":
    sys.exit(main())
