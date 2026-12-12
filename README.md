<p align="center">
  <img src="assets/banner.png" alt="Aeolus — Portable Event Execution Engine" width="820">
</p>

<p align="center">
  <a href="https://github.com/Mrunmoy/aeolus/actions/workflows/ci.yml"><img src="https://img.shields.io/badge/CI-GitHub%20Actions-blue" alt="CI"></a>
  <img src="https://img.shields.io/badge/C%2B%2B-20-blue" alt="C++20">
  <img src="https://img.shields.io/badge/version-0.1.1-informational" alt="Version 0.1.1">
  <img src="https://img.shields.io/badge/core%20heap%20alloc-0%20bytes-brightgreen" alt="Zero Heap Allocation">
  <img src="https://img.shields.io/badge/sanitizers-ASan%20%7C%20UBSan%20%7C%20TSan-brightgreen" alt="Sanitizers">
  <img src="https://img.shields.io/badge/STM32F407-physical%20silicon%20PASS-brightgreen" alt="STM32F407 Physical Silicon">
  <img src="https://img.shields.io/badge/license-MIT-green" alt="License: MIT">
</p>

**Aeolus** is a standalone C++20 event execution engine (`aeolus::executor`) designed for bare-metal
embedded firmware, RTOS tasks (FreeRTOS, Eclipse ThreadX, Zephyr), Elysium OS kernel and protected
application contexts, desktop applications (Linux, macOS, Windows), and deterministic host
simulations.

## Design Pillars

- **Zero dynamic allocation in `aeolus::core` and `aeolus::c_api`**: Caller-owned static or raw
  aligned storage (`aeolus::static_storage<S, W, T>` / `aeolus::storage_requirements()`).
- **Freestanding-capable**: Exception-free (`-fno-exceptions`), RTTI-free (`-fno-rtti`), zero
  `libatomic` calls on Cortex-M0+/M4/M7/A9, zero mandatory OS or ecosystem dependencies.
- **Three distinct execution paths**:
  1. **Direct execution** (`dispatch_direct`): O(1) generation-checked dispatch with zero queue,
     copy, or syscall.
  2. **Coalescing notifications** (`notify` / `notify_from_isr`): Allocation-free readiness bitmask
     coalescing with lost-wakeup prevention.
  3. **Individually queued deferred work** (`post` / `post_from_isr`): Bounded ring buffer with
     explicit `capacity_exhausted` backpressure and exact terminal outcomes (`executed` or
     `cancelled` via `on_cancel`).
- **Earliest-deadline logical timers**: O(log N) min-heap in caller-owned storage, rollover-safe
  64-bit monotonic comparisons, drift-free periodic scheduling (`periodic_skip`, `periodic_catch_up`),
  and missed-period accounting.
- **Bounded fairness**: Category round-robin + persistent source cursor + operation and cooperative
  time budgets (`execution_policy`).
- **Clean boundaries**: Aeolus executes local work and events; it does not implement an OS
  scheduler, thread pool, IPC transport, or hardware driver.

## Quick Start

```bash
# Build and run host debug suite (GCC)
./tools/build.sh debug

# Run sanitizers (ASan+UBSan and TSan) and Clang
./tools/build.sh sanitizers
./tools/build.sh tsan
./tools/build.sh clang

# Cross-build ARM Cortex-M0+/M4/M7/A9 with freestanding symbol audits & execute Cortex-M on QEMU
./tools/build.sh arm
./tools/build.sh emulate

# Run all host examples and installed-package consumer test
./tools/build.sh examples
./tools/build.sh consume
```

## Minimal C++20 Usage

```cpp
#include "aeolus/aeolus.hpp"

aeolus::static_storage<4, 8, 4> storage{};
aeolus::executor exec;

aeolus::executor_config cfg{};
cfg.max_sources = 4;
cfg.max_work_items = 8;
cfg.max_timers = 4;

if (exec.init(cfg, storage) == aeolus::status::ok)
{
    auto cb = [](aeolus::source_id, aeolus::event_mask, void*) noexcept {};
    if (auto src = exec.register_source(cb); src.ok())
    {
        (void)exec.notify(src.value(), aeolus::events::k_ready);
        auto res = exec.poll(aeolus::execution_policy::bounded(8));
    }
    (void)exec.deinit();
}
```

## CMake Package Consumption & Provenance

```cmake
find_package(aeolus 0.1 REQUIRED CONFIG)
target_link_libraries(my_app PRIVATE aeolus::core aeolus::c_api)
```

Optional targets: `aeolus::baremetal`, `aeolus::hosted`, `aeolus::linux`, `aeolus::macos`,
`aeolus::windows`, `aeolus::elysium`, `aeolus::freertos`, `aeolus::threadx`.

Release archives include a machine-readable `PROVENANCE.json` manifest (and top-level
`PROVENANCE.json` + `SHA256SUMS.txt` on GitHub Releases) recording the exact source commit,
embedded runtime hash, build configuration, toolchain identity, CI run link, qualification summary,
and per-file SHA-256 checksums.

## ARM Bare-Metal Footprint (`MinSizeRel`, `arm-none-eabi-g++ 12.3.1`)

| Target | `libaeolus_core.a` `.text` (B) | `libaeolus_c_api.a` `.text` (B) | `.data` / `.bss` (B) | Heap / `libatomic` |
| --- | ---: | ---: | ---: | --- |
| Cortex-M0+ | 5,304 | 2,953 | 0 / 0 | 0 / 0 |
| Cortex-M4 | 5,130 | 2,983 | 0 / 0 | 0 / 0 |
| Cortex-M7 | 5,126 | 2,983 | 0 / 0 | 0 / 0 |
| Cortex-A9 | 8,168 | 4,393 | 0 / 0 | 0 / 0 |

## Platform Support Matrix

| Target / Adapter | Implementation | Qualification Evidence |
| --- | --- | --- |
| Core (`aeolus::core`) & C API (`aeolus::c_api`) | Freestanding C++20 / C11 | GCC, Clang, ASan+UBSan, TSan, symbol audit, zero-alloc runtime test |
| STM32F407 Bare-Metal (`aeolus::baremetal`) | Cortex-M4F PRIMASK + WFE/SEV | **Physical silicon (FK407 @ 168 MHz)**: 10/10 PASS, DWT CYCCNT, real `DMA2_Stream0` + nested IRQs, **8h (28,800 s) continuous endurance PASS** |
| Other ARM Bare-Metal (`M0+/M7/A9`) | PRIMASK/CPSR + WFI/WFE | Cross-compiled + symbol audited + `qemu-system-arm` (`mps2-an385`) execution |
| FreeRTOS (`aeolus::freertos`) | Native task notifications + critical sections | **Physical silicon (FK407 `ARM_CM4F`, static-only)**: 7/7 PASS (finite suite + DWT vs native + real DMA2) + POSIX sim |
| Eclipse ThreadX (`aeolus::threadx`) | `TX_EVENT_FLAGS_GROUP` + `tx_interrupt_control` | **Physical silicon (FK407 `cortex_m4/gnu`, static-only)**: 7/7 PASS (finite suite + DWT vs native + real DMA2) + Linux sim |
| Zephyr (`aeolus::zephyr` + module) | `k_sem` + `irq_lock` + out-of-tree module | **Physical silicon (FK407, Zephyr v4.2.99, zero heap)**: 6/6 PASS (finite suite + DWT vs native) + `native_sim` |
| Linux (`aeolus::linux`) | `epoll` + `eventfd` + absolute deadline handling | Native x86_64 & AArch64 (`qemu-aarch64`), 4×8h + targeted 8h signal/deadline/wakeup endurance |
| macOS (`aeolus::macos`) | `kqueue` + `EVFILT_USER` | Native GitHub Actions `macos-15` CI build & runtime tests |
| Windows (`aeolus::windows`) | Win32 IOCP (`GetQueuedCompletionStatusEx`) | Native GitHub Actions `windows-2022` CI build & runtime tests |
| Elysium (`aeolus::elysium`) | Zero-dependency boundary contract | Native bypass & incremental kernel-step unit tests |

## Documentation

- [Physical Silicon Qualification Report (FK407 STM32F407)](docs/QUALIFICATION_FK407.md)
- [Architecture Guide](docs/architecture.md)
- [Elysium OS Integration Boundary](docs/elysium-integration.md)
- [Repository Configuration & Release Safeguards](docs/repository-configuration.md)

## License

Licensed under the [MIT License](LICENSE). See [NOTICE](NOTICE) for third-party non-vendored test
dependency notices.
