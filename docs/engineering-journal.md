# Aeolus Engineering Journal

## 2026-12-10 — Mission Initialization & Architectural Design

### Context & Baseline Audit
- Initialized fresh repository at `~/sandbox/cpp/aeolus` on branch `main`, remote `origin` set to `https://github.com/Mrunmoy/aeolus.git` (local-only until explicit publication authorization).
- Verified newly generated Aeolus artwork (`Aeolus and the Celestial Wind Vortex.png`, 1536×1024) and optimized to `assets/banner.png` (1280×853 PNG).
- Audited reference repository Vortex (`ms-runloop`, read-only) and ecosystem standards in Charon, Hephaestus, and Chronos (read-only).

### Completed Work & Verification Evidence
1. **Execution Core (`aeolus::core`) & C API (`aeolus::c_api`)**:
   - Zero dynamic allocation, exception-free, RTTI-free, freestanding C++20 `aeolus::executor` with caller-owned storage (`static_storage<S, W, T>` / `storage_requirements()`).
   - Three execution paths: `dispatch_direct()`, coalescing `notify()`/`notify_from_isr()`, and bounded `post()`/`post_from_isr()` with exact terminal outcomes (`accepted_work == executed_work + cancelled_work + current_pending_work`).
   - Earliest-deadline O(log N) binary min-heap timers with rollover-safe 64-bit comparisons, drift-free `periodic_skip` and `periodic_catch_up`, and missed-period accounting.
   - Type-safe C11 API (`aeolus_` prefix) using caller-owned trampoline storage (zero function-pointer `reinterpret_cast` UB).
   - Verified under GCC 11 Debug/Release, Clang 17, ASan+UBSan, TSan (0 data races, 0 suppressions), runtime zero-allocation test, stateful randomized model test, libFuzzer (244,440 executions with ASan+UBSan, 0 failures), and freestanding symbol audit.
2. **Platform & RTOS Adapters**:
   - Hosted (`steady_clock`, `mutex_sync`, `cv_waiter`, exception isolation), Linux (`epoll` + `eventfd` + userspace timer timeout), macOS (`kqueue` + `EVFILT_USER`), Windows (`IOCP`), Bare-Metal (Cortex-M0+/M3/M4/M7 PRIMASK+WFE/SEV, Cortex-A9 CPSR+WFE/SEV), Elysium boundary contract (`elysium_contract.hpp`).
   - Real RTOS runtime passes:
     - FreeRTOS-Kernel POSIX simulation port: `sensor=40 work=40 timers=3 wakeups=80 -> PASS`
     - Eclipse ThreadX Linux simulation port: `sensor=40 work=40 timers=3 wakeups=80 -> PASS`
     - Zephyr OS v4.2.99 (`native_sim/native/64` out-of-tree module): `sensor=13 work=13 timers=3 wakeups=26 -> PASS`
3. **Cross-Builds, Emulation & Installed Package**:
   - ARM Cortex-M0+ (5,304 B core), Cortex-M4 (5,130 B core), Cortex-M7 (5,126 B core), Cortex-A9 (8,168 B core), all 0 B `.data`/`.bss`, 0 forbidden symbols, 0 `libatomic` calls.
   - Bare-metal Cortex-M3 QEMU firmware (`mps2-an385`): 6,412 B Flash, 464 B static RAM, real SysTick + PendSV interrupts (`notify_from_isr` / `post_from_isr`) -> `PASS`.
   - AArch64 Linux (`qemu-aarch64`): 22/22 tests `PASS`.
   - 17 host examples (including 1 kHz DAQ with 2.5s non-blocking async storage stall) + `consume_package` on both host Linux and ARM Cortex-M4 -> `PASS`.
   - Release-candidate packaging (`./tools/release.sh check`) -> `PASS`.

### Discovered Defects & Corrections
1. **C API function pointer casts (`-Wcast-function-type`)**: Replaced `reinterpret_cast` of C callbacks with type-safe C-to-C++ trampolines stored in caller-owned backing storage (`c_api.cpp`).
2. **`NDEBUG` in C11 test**: Replaced `assert(...)` with `AEOLUS_CHECK(...)` in `c_api_test.c` so checks always execute in `Release` / `RelWithDebInfo` builds.
3. **ARM Cortex-M/A9 WFI-vs-SEV lost-wakeup window**: `WFI` ignores the ARM Event Register set by `SEV`; if an ISR fired between exiting the critical section and executing `WFI`, `WFI` could sleep until the next interrupt. Switched `cortex_m_wfi_wait` and `cortex_a_wfi_wait` to `WFE` paired with `SEV`.
4. **Bare-metal QEMU SysTick drain-stop**: Quiesced SysTick CSR before requesting `shutdown_mode::drain` so `drain` terminates boundedly instead of draining an infinite SysTick stream; added `-icount shift=3 -serial none < /dev/null` for deterministic non-TTY QEMU execution.
5. **ARM newlib `printf` portability**: Cast `uint32_t` to `unsigned` for `%u` in `examples/consume_package/main.cpp`.

### Endurance Qualification (Four Independent Continuous 8-Hour Campaigns)
- Launching four independent 28,800-second (8-hour) continuous campaigns pinned to the final release-candidate commit SHA (`daq`, `concurrent`, `timers`, `desktop-io`), running with `nice -n 10` so existing Clio endurance workloads remain undisturbed.
