# Aeolus Engineering Journal

## 2026-12-10 — Mission Initialization & Architectural Design

### Context & Baseline Audit
- Initialized fresh repository at `~/sandbox/cpp/aeolus` on branch `main`, remote `origin` set to `https://github.com/Mrunmoy/aeolus.git` (local-only until explicit publication authorization).
- Verified newly generated Aeolus artwork (`Aeolus and the Celestial Wind Vortex.png`, 1536×1024) and optimized to `assets/banner.png` (1280×853 PNG).
- Audited reference repository Vortex (`ms-runloop`, read-only) and ecosystem standards in Charon, Hephaestus, and Chronos (read-only).
- Key design lessons carried over from Vortex audit:
  1. Keep public headers completely backend-agnostic (no OS `#ifdef` member layouts in core).
  2. Use a single userspace earliest-deadline timer heap driving the wait timeout instead of allocating one `timerfd` per timer.
  3. Coalesce wakeup signals via an atomic/critical-section sleep state machine to eliminate redundant wakeup syscalls.
  4. Provide explicit `drain` vs `cancel` shutdown, re-entrancy guards, generation-safe handles, and caller-owned static storage with zero dynamic allocation in `aeolus::core`.
  5. Keep Win32/macOS/Linux native event readiness adapters explicitly separated from the platform-independent execution core.
- Noted active Clio endurance workload (`clio-soak-c911e61aaa36` on `chrt -i 0`); will run Aeolus workloads with `nice -n 10` to avoid interference.

### Milestone Plan
1. Repository foundation, build presets, toolchains, and artwork.
2. Platform-independent `aeolus::core` + `aeolus::c_api` + unit tests + stateful model tests + freestanding symbol/allocation audits.
3. Platform backends: `hosted`, `linux` (`epoll`+`eventfd`), `macos` (`kqueue`), `windows` (`IOCP`), `baremetal` (Cortex-M0+/M4/M7 + Cortex-A9).
4. RTOS adapters (`freertos`, `threadx`, `zephyr`) with real POSIX/Linux/`native_sim` runtime verification + `elysium` adapter contract.
5. Cross-compilation (ARM Cortex-M0+/M4/M7/A9, AArch64) + QEMU bare-metal firmware execution + QEMU AArch64 test execution.
6. Representative workloads, 22+ examples, libFuzzer fuzzing, and benchmark suite.
7. Canonical tooling (`tools/build.sh`, `tools/release.sh`, `release_gate.py`, `check_no_alloc.py`, `report_footprint.py`), CI/release workflows, and documentation.
8. Four continuous 8-hour endurance campaigns + release-candidate packaging + recovery bundle.
