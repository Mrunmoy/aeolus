#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy Samal
"""
Flash and capture UART output from the allocated FK407 (STM32F407ZGT6) board.

STRICT HARDWARE BINDING:
  - Debug probe: Raspberry Pi Debugprobe Zero CMSIS-DAP, serial 0552
  - UART console: /dev/serial/by-id/usb-Raspberry_Pi_Debugprobe_Zero__CMSIS-DAP__0552-if01
  - Never touches any other probe or board.

Flashing uses the on-chip Cortex-M4 SRAM Flash programmer (sram_flasher.bin) so
that Flash sector erase, 32-bit word programming, and IEEE 802.3 CRC32
verification execute on-chip with zero SWD traffic during FLASH_SR.BSY.
"""

import argparse
import os
import re
import select
import shutil
import subprocess
import sys
import tempfile
import termios
import time
import zlib
from pathlib import Path

PROBE_SERIAL = "0552"
DEFAULT_UART = "/dev/serial/by-id/usb-Raspberry_Pi_Debugprobe_Zero__CMSIS-DAP__0552-if01"
DEFAULT_OPENOCD = "/nix/store/5s4vkiz7h58s25k2q89cp4hx067063yi-openocd-0.12.0/bin/openocd"

# STM32F407 Flash sector layout (base 0x08000000):
# Sectors 0..3: 16 KiB each, Sector 4: 64 KiB, Sectors 5..11: 128 KiB each.
STM32F407_SECTORS = [
    (0, 0x08000000, 16 * 1024),
    (1, 0x08004000, 16 * 1024),
    (2, 0x08008000, 16 * 1024),
    (3, 0x0800C000, 16 * 1024),
    (4, 0x08010000, 64 * 1024),
    (5, 0x08020000, 128 * 1024),
    (6, 0x08040000, 128 * 1024),
    (7, 0x08060000, 128 * 1024),
    (8, 0x08080000, 128 * 1024),
    (9, 0x080A0000, 128 * 1024),
    (10, 0x080C0000, 128 * 1024),
    (11, 0x080E0000, 128 * 1024),
]


def find_openocd() -> str:
    if os.path.isfile(DEFAULT_OPENOCD):
        return DEFAULT_OPENOCD
    found = shutil.which("openocd")
    if found:
        return found
    raise FileNotFoundError("openocd not found")


def find_objcopy() -> list[str]:
    if shutil.which("arm-none-eabi-objcopy"):
        return ["arm-none-eabi-objcopy"]
    return ["nix", "develop", ".#arm", "--command", "arm-none-eabi-objcopy"]


def sectors_for_range(base_addr: int, length: int) -> tuple[int, int]:
    end_addr = base_addr + length
    matched = [
        sec for sec, s_start, s_size in STM32F407_SECTORS
        if not (end_addr <= s_start or base_addr >= s_start + s_size)
    ]
    if not matched:
        raise ValueError(f"Address range {base_addr:#x}+{length} outside STM32F407 Flash")
    return matched[0], len(matched)


def open_uart(uart_path: str, baud: int = 115200) -> int:
    fd = os.open(uart_path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    attrs = termios.tcgetattr(fd)
    attrs[0] = 0
    attrs[1] = 0
    attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
    attrs[3] = 0
    baud_const = getattr(termios, f"B{baud}")
    attrs[4] = baud_const
    attrs[5] = baud_const
    termios.tcsetattr(fd, termios.TCSANOW, attrs)
    termios.tcflush(fd, termios.TCIOFLUSH)
    return fd


def flash_binary_sram(openocd: str, flasher_bin: Path, image_bin: Path, swd_khz: int = 100) -> None:
    data = image_bin.read_bytes()
    if not data:
        raise ValueError("Empty firmware image")

    first_sec, sec_count = sectors_for_range(0x08000000, len(data))
    max_sram_chunk = 96 * 1024  # Fits comfortably in 0x20001000..0x20019000 (stack at 0x20020000)

    for chunk_idx, img_off in enumerate(range(0, len(data), max_sram_chunk)):
        part = data[img_off : img_off + max_sram_chunk]
        part_crc = zlib.crc32(part) & 0xFFFFFFFF
        dst_addr = 0x08000000 + img_off
        erase_first = first_sec if chunk_idx == 0 else 0
        erase_count = sec_count if chunk_idx == 0 else 0
        # Generous on-chip wait: 800ms per erased sector + 1000ms for programming + CRC32.
        wait_ms = erase_count * 900 + 1500

        with tempfile.TemporaryDirectory() as td:
            cmds = [
                openocd,
                "-f", "interface/cmsis-dap.cfg",
                "-c", f"adapter serial {PROBE_SERIAL}",
                "-c", "transport select swd",
                "-f", "target/stm32f4x.cfg",
                "-c", f"adapter speed {swd_khz}",
                "-c", f"init; poll off; reset halt; adapter speed {swd_khz};",
                "-c", (
                    f"for {{set r 0}} {{$r < 5}} {{incr r}} {{ "
                    f"if {{![catch {{load_image {flasher_bin} 0x20000000 bin}}]}} {{ break }}; sleep 50; }}"
                ),
            ]
            for off in range(0, len(part), 4096):
                sub = part[off : off + 4096]
                sub_path = Path(td) / f"c_{off}.bin"
                sub_path.write_bytes(sub)
                cmds += [
                    "-c",
                    (
                        f"for {{set r 0}} {{$r < 8}} {{incr r}} {{ "
                        f"if {{![catch {{load_image {sub_path} {0x20001000 + off:#x} bin}}]}} {{ break }}; sleep 50; }}"
                    ),
                ]
            cmds += [
                "-c",
                (
                    f"mww 0x20000400 0xAE0105F1; "
                    f"mww 0x20000404 {dst_addr:#x}; "
                    f"mww 0x20000408 0x20001000; "
                    f"mww 0x2000040C {len(part)}; "
                    f"mww 0x20000410 {erase_first}; "
                    f"mww 0x20000414 {erase_count}; "
                    f"mww 0x20000418 0; mww 0x2000041C 0; mww 0x20000420 0;"
                ),
                "-c", "reg msp 0x20020000; reg xpsr 0x01000000; reg pc 0x20000000;",
                "-c", f"resume; sleep {wait_ms};",
                "-c", (
                    "for {set r 0} {$r < 5} {incr r} { "
                    "if {![catch {halt; set s0 [mrw 0x20000418]; set s1 [mrw 0x2000041C]; set s2 [mrw 0x20000420]}]} "
                    "{ echo [format \"FLASH_STATUS: %08x %08x %08x\" $s0 $s1 $s2]; break }; sleep 100; }"
                ),
                "-c", "shutdown",
            ]
            proc = subprocess.run(cmds, capture_output=True, text=True)
            out = proc.stdout + "\n" + proc.stderr
            m = re.search(
                r"FLASH_STATUS:\s+([0-9a-fA-F]{8})\s+([0-9a-fA-F]{8})\s+([0-9a-fA-F]{8})",
                out,
            )
            if not m:
                print(out, file=sys.stderr)
                raise RuntimeError("Failed to read on-chip SRAM flasher status")
            status = int(m.group(1), 16)
            mismatches = int(m.group(2), 16)
            flash_crc = int(m.group(3), 16)
            if status != 0xCAFE0000 or mismatches != 0 or flash_crc != part_crc:
                print(out, file=sys.stderr)
                raise RuntimeError(
                    f"Flash verify failed at {dst_addr:#x}: status={status:#x} "
                    f"mismatches={mismatches} flash_crc={flash_crc:#010x} expected={part_crc:#010x}"
                )
            print(
                f"[fk407] Flashed {len(part)} bytes @ {dst_addr:#x} "
                f"(sectors {erase_first}..{erase_first + erase_count - 1 if erase_count else erase_first}, "
                f"CRC32={flash_crc:#010x} OK)",
                flush=True,
            )


def reset_run(openocd: str, swd_khz: int = 100) -> None:
    cmds = [
        openocd,
        "-f", "interface/cmsis-dap.cfg",
        "-c", f"adapter serial {PROBE_SERIAL}",
        "-c", "transport select swd",
        "-f", "target/stm32f4x.cfg",
        "-c", f"adapter speed {swd_khz}",
        "-c", f"init; poll off; reset run; shutdown",
    ]
    subprocess.run(cmds, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)


def main() -> int:
    parser = argparse.ArgumentParser(description="Flash and capture UART from FK407 (probe 0552)")
    parser.add_argument("firmware", nargs="?", help="Path to .elf or .bin firmware")
    parser.add_argument("--flasher", default="build/fk407-hw/sram_flasher.bin", help="Path to sram_flasher.bin")
    parser.add_argument("--uart", default=DEFAULT_UART, help="UART device path")
    parser.add_argument("--log", required=True, help="Output UART log file path")
    parser.add_argument("--timeout", type=float, default=60.0, help="Capture timeout in seconds")
    parser.add_argument("--done-marker", default="AEOLUS_HW_SUMMARY:", help="Line substring marking completion")
    parser.add_argument("--no-flash", action="store_true", help="Skip flashing (capture only)")
    parser.add_argument("--no-reset", action="store_true", help="Do not reset board before capture")
    parser.add_argument("--quiet", action="store_true", help="Do not echo UART to stdout")
    args = parser.parse_args()

    openocd = find_openocd()
    log_path = Path(args.log)
    log_path.parent.mkdir(parents=True, exist_ok=True)

    if not args.no_flash:
        if not args.firmware:
            parser.error("firmware path required unless --no-flash is specified")
        fw = Path(args.firmware)
        if fw.suffix == ".elf":
            bin_path = fw.with_suffix(".bin")
            subprocess.run(find_objcopy() + ["-O", "binary", str(fw), str(bin_path)], check=True)
        else:
            bin_path = fw
        flash_binary_sram(openocd, Path(args.flasher), bin_path)

    fd = open_uart(args.uart, 115200)
    if not args.no_reset:
        reset_run(openocd)

    done_bytes = args.done_marker.encode("utf-8") if args.done_marker else b""
    buf = bytearray()
    deadline = time.monotonic() + args.timeout
    found_done = False

    with open(log_path, "wb") as logf:
        while time.monotonic() < deadline:
            r, _, _ = select.select([fd], [], [], 0.25)
            if r:
                try:
                    chunk = os.read(fd, 4096)
                    if chunk:
                        buf.extend(chunk)
                        logf.write(chunk)
                        logf.flush()
                        if not args.quiet:
                            sys.stdout.buffer.write(chunk)
                            sys.stdout.buffer.flush()
                        if done_bytes and done_bytes in buf:
                            # Drain trailing newline / summary line briefly.
                            time.sleep(0.15)
                            try:
                                tail = os.read(fd, 4096)
                                if tail:
                                    buf.extend(tail)
                                    logf.write(tail)
                                    logf.flush()
                                    if not args.quiet:
                                        sys.stdout.buffer.write(tail)
                                        sys.stdout.buffer.flush()
                            except BlockingIOError:
                                pass
                            found_done = True
                            break
                except BlockingIOError:
                    pass
    os.close(fd)

    if done_bytes and not found_done:
        print(f"[fk407] Timeout waiting for marker '{args.done_marker}' ({len(buf)} bytes captured)", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
