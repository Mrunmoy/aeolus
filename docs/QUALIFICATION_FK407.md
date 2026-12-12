# Aeolus Physical Silicon Qualification — FK407 (STM32F407ZGT6)

This document records the physical silicon qualification of **Aeolus** (`aeolus::executor`, `aeolus::core`, `aeolus::c_api`, `aeolus::baremetal`, `aeolus::freertos`, `aeolus::threadx`, and `aeolus::zephyr`) executed on an **FK407 (`STM32F407ZGT6`)** microcontroller.

## 1. Hardware & Build Configuration

| Parameter | Configuration |
| --- | --- |
| **Board / MCU** | FK407 (`STM32F407ZGT6`, ARM Cortex-M4F r0p1, 1024 KiB Flash, 128 KiB SRAM) |
| **Silicon Identity** | `DBGMCU_IDCODE = 0x10076413`, UID `00440056-5333500A-20353630` |
| **Clock Tree** | 8 MHz HSE crystal -> PLL (`PLLM=8, PLLN=336, PLLP=/2, PLLQ=7`) = **168 MHz SYSCLK** (5.952 ns/cycle); APB1 = 42 MHz (TIM2/TIM3 = 84 MHz); APB2 = 84 MHz; 5 Flash wait states; I/D-cache and prefetch enabled |
| **Console UART** | `USART1` (`PA9` TX / `PA10` RX, AF7, `115200 8N1`) |
| **Toolchains** | `arm-none-eabi-g++ 12.3.1` (`-std=c++20 -O3 -fno-exceptions -fno-rtti -fno-threadsafe-statics`, bare-metal/FreeRTOS/ThreadX/endurance); `arm-zephyr-eabi-g++ 12.2.0` (Zephyr SDK `0.17.0`, `-std=c++20 -Os -fno-exceptions -fno-rtti`) |
| **Core Runtime Identity** | Physically qualified on `v0.1.0` (`212694b61a9f4e907b4080623481369169eb6dd3`); `v0.1.1` maintenance fixes are confined to `src/platforms/linux/` (embedded runtime logic in `src/core/executor.cpp`, `src/c_api/c_api.cpp`, `src/platforms/baremetal/`, and `src/adapters/` is unchanged) |

> **Qualification Tooling Note (`sram_flasher.cpp`):** OpenOCD 0.12.0's built-in `stm32f2x` async flash algorithm encountered CMSIS-DAPv2 SWD `WAIT` errors with Raspberry Pi Debugprobe Zero FW `2.0.0` during `FLASH_SR.BSY`. The qualification harness therefore uses [`hw/fk407/common/sram_flasher.cpp`](../hw/fk407/common/sram_flasher.cpp) and [`tools/hw/fk407_flash_and_run.py`](../tools/hw/fk407_flash_and_run.py) to perform on-chip SRAM sector erase, 32-bit Flash programming, and bit-for-bit IEEE 802.3 CRC32 verification. This SRAM flasher is **strictly hardware-qualification tooling** and is not an Aeolus production dependency.

---

## 2. Qualification Summary

| Suite | Scope | Verdict | Duration / Scale |
| --- | --- | --- | --- |
| **Bare-Metal STM32F407** | [`hw/fk407/baremetal_qual/main.cpp`](../hw/fk407/baremetal_qual/main.cpp) | **10/10 PASS** | Finite functional + DWT benchmark suite |
| **Physical FreeRTOS (`ARM_CM4F`, static-only)** | [`hw/fk407/freertos_qual/main.cpp`](../hw/fk407/freertos_qual/main.cpp) | **7/7 PASS** | Finite physical RTOS qualification + DWT benchmarks |
| **Physical Eclipse ThreadX (`cortex_m4/gnu`, static-only)** | [`hw/fk407/threadx_qual/main.cpp`](../hw/fk407/threadx_qual/main.cpp) | **7/7 PASS** | Finite physical RTOS qualification + DWT benchmarks |
| **Physical Zephyr RTOS (`v4.2.99`, zero heap)** | [`hw/fk407/zephyr_qual/src/main.cpp`](../hw/fk407/zephyr_qual/src/main.cpp) | **6/6 PASS** | Finite physical RTOS qualification + DWT benchmarks |
| **Bare-Metal 8-Hour Physical Endurance** | [`hw/fk407/endurance/main.cpp`](../hw/fk407/endurance/main.cpp) | **PASS** | Continuous **28,800 s (8.000 h)** mixed DAQ campaign |

> **Scope Distinction:** The continuous 8-hour (`28,800 s`) physical silicon endurance campaign ran on the **bare-metal STM32F407** configuration. The physical **FreeRTOS**, **ThreadX**, and **Zephyr** runs on FK407 were finite functional, interrupt/DMA, backpressure, timer, and DWT latency qualification suites (not 8-hour RTOS endurance campaigns).

---

## 3. Bare-Metal Physical Qualification & DWT Latency Benchmarks

- `sizeof(aeolus::executor)` = **256 B**; `aeolus::static_storage<8, 32, 16>` = **1,504 B**.
- Zero dynamic allocation and zero `libatomic` calls (`tools/check_no_alloc.py --forbid-libatomic` PASS).
- Nested hardware interrupts verified: `88` real `TIM3` (higher priority) preemptions of `TIM2` (`tim2_hits=197`, `tim3_hits=449`, `work=449`).
- Real hardware `DMA2 Stream 0` Mem2Mem transfer-complete IRQ notifications verified bit-for-bit.
- Stack high-water mark: `2,080 / 8,192 B` (`0xA5A5A5A5` startup paint).

> **Important:** Latency maxima below are **observed maxima** under the specified workload, compiler optimization (`-O3`), and interrupt priorities, not formal worst-case execution time (WCET) architectural guarantees.

| Operation (168 MHz, `-O3`) | P50 | P95 | P99 | P99.9 | Observed Max |
| --- | ---: | ---: | ---: | ---: | ---: |
| **Aeolus `dispatch_direct`** | 141 cyc (839 ns) | 141 cyc (839 ns) | 141 cyc (839 ns) | 180 cyc (1,071 ns) | 180 cyc (1,071 ns) |
| *Baseline: direct `switch` + fn* | 9 cyc (53 ns) | 9 cyc (53 ns) | 9 cyc (53 ns) | 9 cyc (53 ns) | 9 cyc (53 ns) |
| **Aeolus `TIM2` ISR -> callback** | 916 cyc (5,452 ns) | 1,208 cyc (7,190 ns) | 1,210 cyc (7,202 ns) | 1,210 cyc (7,202 ns) | 1,210 cyc (7,202 ns) |
| **Aeolus `notify_from_isr` overhead** | avg 156 cyc (928 ns) | — | — | — | — |
| *Baseline: `TIM2` flag poll* | 58 cyc (345 ns) | 58 cyc (345 ns) | 58 cyc (345 ns) | 84 cyc (500 ns) | 84 cyc (500 ns) |
| **Aeolus `DMA2_Stream0` TC -> handler** | 896 cyc (5,333 ns) | 896 cyc (5,333 ns) | 896 cyc (5,333 ns) | 948 cyc (5,642 ns) | 948 cyc (5,642 ns) |
| *Baseline: `DMA2_Stream0` flag poll* | 58 cyc (345 ns) | 58 cyc (345 ns) | 58 cyc (345 ns) | 88 cyc (523 ns) | 88 cyc (523 ns) |
| **Aeolus `WFE` sleep -> callback** | 1,319 cyc (7,851 ns) | 1,319 cyc (7,851 ns) | 1,319 cyc (7,851 ns) | 1,319 cyc (7,851 ns) | 1,319 cyc (7,851 ns) |
| **Aeolus `post` + `poll_one` deferred** | 1,005 cyc (5,982 ns) | 1,005 cyc (5,982 ns) | 1,009 cyc (6,005 ns) | 1,054 cyc (6,273 ns) | 1,054 cyc (6,273 ns) |
| **Aeolus 1 ms timer jitter (1 kHz SysTick)**\* | 854 cyc (5,083 ns) | 854 cyc (5,083 ns) | 158,963 cyc (946 µs)\* | 158,963 cyc (946 µs)\* | 158,963 cyc (946 µs)\* |

- **Sustained deferred-work throughput:** `187,962 items/s` (`8,937,969` cycles for `10,000` items).
- \*The observed `158,963`-cycle (`946 µs`) P99/Max outlier on the 1 ms timer jitter benchmark is the initial phase-quantization alignment of a 1 kHz SysTick clock source (`<= 1 ms` initial tick boundary); all steady-state ticks measured `854` cycles (`5.08 µs`).

---

## 4. Physical RTOS Qualification & Native Baseline Comparisons

| Kernel & Path (168 MHz) | Aeolus P50 / Observed Max | Native Baseline P50 / Observed Max | Aeolus Overhead | Stack High-Water |
| --- | --- | --- | --- | --- |
| **FreeRTOS** Task -> Task wakeup (`-O3`) | 2,040 / 2,040 cyc (12.14 µs) | `xTaskNotifyGive`: 521 / 531 cyc (3.10 µs) | +1,519 cyc (+9.04 µs) | exec `1,068/4,096 B`, prod `240/2,048 B`, MSP `124/8,192 B` |
| **FreeRTOS** `TIM2` ISR -> Task (`-O3`) | 2,153 / 2,153 cyc (12.82 µs) | `vTaskNotifyGiveFromISR`: 564 / 564 cyc (3.36 µs) | +1,589 cyc (+9.46 µs) | — |
| **ThreadX** Thread -> Thread (`-O3`) | 1,641 / 1,641 cyc (9.77 µs) | `tx_event_flags`: 339 / 339 cyc (2.02 µs) | +1,302 cyc (+7.75 µs) | exec `1,080/4,096 B`, prod `276/2,048 B`, MSP `184/8,192 B` |
| **ThreadX** `TIM2` ISR -> Thread (`-O3`) | 1,771 / 1,781 cyc (10.54 µs) | `ISR->event_flags`: 454 / 465 cyc (2.70 µs) | +1,317 cyc (+7.84 µs) | — |
| **Zephyr** Thread -> Thread (`-Os`) | 3,698 / 3,698 cyc (22.01 µs) | `k_sem_give/take`: 1,758 / 1,758 cyc (10.46 µs) | +1,940 cyc (+11.55 µs) | main `680/4,096 B`, prod `288/2,048 B` |
| **Zephyr** `k_timer` ISR -> Thread (`-Os`) | 3,436 / 3,436 cyc (20.45 µs) | `ISR->k_sem`: 1,470 / 1,470 cyc (8.75 µs) | +1,966 cyc (+11.70 µs) | — |

All three RTOS suites additionally verified concurrent producer bursts (`400/400` accepted with `23` backpressure retries cleanly recovered, exact sum `80200`), RTOS-clock periodic and one-shot timers with cancellation, and clean deinitialization. FreeRTOS and ThreadX also exercised real `DMA2_Stream0` M2M completion ISRs (`32/32` transfers verified bit-for-bit).

---

## 5. Eight-Hour Continuous Physical Endurance (Bare-Metal STM32F407)

Commit-pinned firmware: `aeolus_fk407_endurance.elf` (commit `10ee9e801fcfd7480017d59de8522ad4db101985`, ELF SHA-256 `9bc2eaed41eea1f19987c335983942b30dda7d4e6fe9093b6db69ee3311feeb5`).

| Metric | 8-Hour Observed Result |
| --- | ---: |
| **Continuous Duration** | `28,800 s` (480 / 480 periodic 60 s checkpoints) |
| **Hardware `TIM2` 1 kHz Interrupts (prio 5)** | `28,799,999` |
| **Real `DMA2_Stream0` 256 B M2M Transfers** | `28,799,999` (~7.37 GB verified via FNV-1a) |
| **DMA Callbacks / Coalesced Notifications / Last Seq** | `28,793,571` / `6,428` lawfully coalesced / `28,799,999` |
| **Nested `TIM3` 333 Hz IRQs (prio 3) -> `post_from_isr`** | `9,599,999` accepted, `0` rejected |
| **Foreground Deferred Work Accepted / Overload Rejected** | `3,108,484` accepted / `232,316` deliberate `capacity_exhausted` |
| **Exact Work Reconciliation (`accepted == exec + cancel`)** | `12,708,483 == 12,525,631 + 182,852` (`reconciled=1`) |
| **Periodic 50 ms Timers / Missed Periods** | `576,000` fires / `0` missed |
| **Dynamic One-Shot Timers (Scheduled / Fired / Cancelled)** | `576,000` / `287,999` / `288,000` (`1` drained at stop) |
| **WFE/SEV Sleep-Wakeup Transitions** | `85,487,427` (zero lost wakeups) |
| **Integrity / Timer / Memory Errors** | `0` (`dma_err=0, work_err=0, tmr_err=0`) |
| **Stack High-Water Mark (`t=60s` -> `t=28,800s`)** | `944 / 8,192 B` (0 B drift) |

---

## 6. Firmware Footprint & Remaining Platform Limitations

| Firmware ELF | `.text` (B) | `.data` (B) | `.bss` (B) |
| --- | ---: | ---: | ---: |
| `aeolus_fk407_baremetal_qual.elf` | 17,440 | 80 | 14,312 |
| `aeolus_fk407_freertos_qual.elf` | 22,188 | 344 | 19,184 |
| `aeolus_fk407_threadx_qual.elf` | 20,216 | 396 | 19,552 |
| `zephyr.elf` (FK407 Zephyr v4.2.99) | 27,040 | 464 | 12,343 |
| `aeolus_fk407_endurance.elf` | 16,144 | 344 | 10,712 |

### Remaining Limitations
- Physical silicon execution has been qualified on **STM32F407 (Cortex-M4F)**; **Cortex-M0/M0+**, **Cortex-M7**, and **Cortex-A9** remain cross-compiled and/or QEMU-emulated.
- Continuous 8-hour physical endurance was executed on bare-metal STM32F407; physical RTOS runs on STM32F407 were finite qualification suites.
- Elysium OS kernel/application integration is verified at the adapter boundary contract only until Elysium OS integration begins.
