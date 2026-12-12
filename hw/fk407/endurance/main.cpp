// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Physical STM32F407 (FK407 @ 168 MHz) Continuous 8-Hour (28,800 s) Endurance Firmware.
//
// Mixed DAQ-style workload on a single persistent aeolus::executor instance:
//   - Hardware TIM2 (1 kHz, NVIC prio 5) triggers real DMA2_Stream0 M2M 256-byte frame transfer
//     with monotonic sequence + FNV-1a checksum; DMA2_Stream0_IRQHandler notifies Aeolus via
//     notify_from_isr().
//   - Nested higher-priority TIM3 (333 Hz, NVIC prio 3) posts deferred work via post_from_isr()
//     with sequence + payload checksum verification and exact rejection accounting.
//   - Foreground producer performs periodic work bursts + deliberate controlled overload bursts
//     to continuously exercise backpressure and recovery.
//   - Periodic (50 ms, 1000 ms) and dynamically cancelled/rescheduled one-shot timers.
//   - Continuous WFE/SEV idle sleep/wakeup transitions via aeolus::baremetal::wfe_wait_ops().
//   - Zero dynamic allocation, no exceptions, no RTTI.

#include "aeolus/aeolus.hpp"
#include "aeolus/platforms/baremetal.hpp"
#include "stm32f407_bsp.hpp"

#include <cstdint>
#include <cstring>

#ifndef FK407_ENDURANCE_SECONDS
#define FK407_ENDURANCE_SECONDS 28800ULL
#endif

#ifndef FK407_CHECKPOINT_INTERVAL_S
#define FK407_CHECKPOINT_INTERVAL_S 60ULL
#endif

namespace
{

constexpr std::uint64_t k_target_duration_s = static_cast<std::uint64_t>(FK407_ENDURANCE_SECONDS);
constexpr std::uint64_t k_checkpoint_interval_s = static_cast<std::uint64_t>(FK407_CHECKPOINT_INTERVAL_S);
constexpr std::uint32_t k_dma_words = 64U; // 256 bytes per DMA frame

// 1 ms monotonic SysTick counter (64-bit, never rolls over in centuries).
volatile std::uint64_t g_systick_ms = 0U;

aeolus::timestamp_ns systick_now_ns(void* /*ctx*/) noexcept
{
    std::uint64_t ms1 = 0U;
    std::uint64_t ms2 = 0U;
    do
    {
        ms1 = g_systick_ms;
        ms2 = g_systick_ms;
    } while (ms1 != ms2);
    return ms1 * 1'000'000ULL;
}

std::uint32_t fnv1a_words(const std::uint32_t* data, std::uint32_t count) noexcept
{
    std::uint32_t h = 2166136261U;
    for (std::uint32_t i = 0U; i < count; ++i)
    {
        const std::uint32_t w = data[i];
        h ^= (w & 0xFFU);
        h *= 16777619U;
        h ^= ((w >> 8) & 0xFFU);
        h *= 16777619U;
        h ^= ((w >> 16) & 0xFFU);
        h *= 16777619U;
        h ^= ((w >> 24) & 0xFFU);
        h *= 16777619U;
    }
    return h;
}

// Persistent static executor & caller-owned storage.
aeolus::static_storage<8U, 32U, 16U> g_storage;
aeolus::executor g_exec;
aeolus::source_id g_dma_src{};

// Double-buffered DMA frame storage (producer fills inactive buffer, DMA copies to active dst).
struct alignas(4) dma_frame
{
    std::uint32_t seq_lo;
    std::uint32_t seq_hi;
    std::uint32_t payload[k_dma_words - 3U];
    std::uint32_t checksum;
};
static_assert(sizeof(dma_frame) == k_dma_words * 4U);

dma_frame g_dma_tx_buf{};
dma_frame g_dma_rx_buf[2]{};
volatile std::uint32_t g_dma_write_idx = 0U;
volatile std::uint32_t g_dma_ready_idx = 0U;
volatile bool g_dma_busy = false;

// Counters (all 64-bit to prevent any 32-bit overflow over 8 hours).
volatile std::uint64_t g_tim2_irqs = 0U;
volatile std::uint64_t g_dma_started = 0U;
volatile std::uint64_t g_dma_tc_irqs = 0U;
std::uint64_t g_dma_callbacks = 0U;
std::uint64_t g_dma_last_seq = 0U;
std::uint64_t g_dma_integrity_errors = 0U;

volatile std::uint64_t g_tim3_irqs = 0U;
volatile std::uint64_t g_isr_work_accepted = 0U;
volatile std::uint64_t g_isr_work_rejected = 0U;
volatile std::uint64_t g_isr_work_seq = 0U;

std::uint64_t g_fg_work_accepted = 0U;
std::uint64_t g_fg_work_rejected = 0U;
std::uint64_t g_work_executed = 0U;
std::uint64_t g_work_cancelled = 0U;
std::uint64_t g_work_integrity_errors = 0U;

std::uint64_t g_maint_timer_fires = 0U;
std::uint64_t g_maint_missed_periods = 0U;
std::uint64_t g_oneshot_scheduled = 0U;
std::uint64_t g_oneshot_fired = 0U;
std::uint64_t g_oneshot_cancelled = 0U;
std::uint64_t g_timer_errors = 0U;

std::uint64_t g_wfe_sleeps = 0U;
std::uint64_t g_last_heartbeat_ms = 0U;
std::uint64_t g_next_checkpoint_s = k_checkpoint_interval_s;
aeolus::timer_id g_dynamic_oneshot{};
bool g_dynamic_oneshot_active = false;
volatile bool g_campaign_stopping = false;

// Encode a 16-bit tag + 16-bit checksum into void* context (zero allocation).
void* pack_work_ctx(std::uint16_t seq16) noexcept
{
    const std::uint16_t check16 = static_cast<std::uint16_t>((seq16 * 0x9E37U) ^ 0xA55AU);
    const std::uint32_t packed = (static_cast<std::uint32_t>(seq16) << 16) | check16;
    return reinterpret_cast<void*>(static_cast<std::uintptr_t>(packed));
}

bool verify_work_ctx(void* ctx) noexcept
{
    const auto packed = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(ctx));
    const auto seq16 = static_cast<std::uint16_t>(packed >> 16);
    const auto check16 = static_cast<std::uint16_t>(packed & 0xFFFFU);
    const std::uint16_t expected = static_cast<std::uint16_t>((seq16 * 0x9E37U) ^ 0xA55AU);
    return check16 == expected;
}

void work_execute_cb(aeolus::work_id /*id*/, void* ctx) noexcept
{
    if (!verify_work_ctx(ctx))
    {
        ++g_work_integrity_errors;
    }
    ++g_work_executed;
}

void work_cancel_cb(aeolus::work_id /*id*/, void* ctx) noexcept
{
    if (!verify_work_ctx(ctx))
    {
        ++g_work_integrity_errors;
    }
    ++g_work_cancelled;
}

void dma_source_cb(aeolus::source_id /*id*/, aeolus::event_mask /*ev*/, void* /*ctx*/) noexcept
{
    ++g_dma_callbacks;

    // Snapshot the most recently completed DMA RX buffer under brief PRIMASK critical section.
    dma_frame snap{};
    {
        std::uint32_t primask = 0U;
        __asm__ volatile("mrs %0, primask; cpsid i" : "=r"(primask)::"memory");
        const std::uint32_t idx = g_dma_ready_idx;
        std::memcpy(&snap, &g_dma_rx_buf[idx], sizeof(snap));
        __asm__ volatile("msr primask, %0" ::"r"(primask) : "memory");
    }

    const std::uint32_t computed =
        fnv1a_words(reinterpret_cast<const std::uint32_t*>(&snap), k_dma_words - 1U);
    const std::uint64_t seq =
        (static_cast<std::uint64_t>(snap.seq_hi) << 32) | static_cast<std::uint64_t>(snap.seq_lo);

    if (computed != snap.checksum || seq == 0U || seq < g_dma_last_seq)
    {
        ++g_dma_integrity_errors;
    }
    g_dma_last_seq = seq;
}

void dynamic_oneshot_cb(const aeolus::timer_event& /*ev*/, void* /*ctx*/) noexcept
{
    ++g_oneshot_fired;
    g_dynamic_oneshot_active = false;
}

void maintenance_timer_cb(const aeolus::timer_event& ev, void* /*ctx*/) noexcept
{
    ++g_maint_timer_fires;
    g_maint_missed_periods += ev.missed_periods;

    // Alternate between cancelling a pending one-shot and letting one fire.
    if (g_dynamic_oneshot_active)
    {
        const auto st = g_exec.cancel_timer(g_dynamic_oneshot);
        if (st == aeolus::status::ok)
        {
            ++g_oneshot_cancelled;
        }
        g_dynamic_oneshot_active = false;
    }

    const aeolus::duration_ns delay =
        ((g_maint_timer_fires & 1U) == 0U) ? 20'000'000ULL : 120'000'000ULL;
    const auto res = g_exec.register_relative_timer(
        delay, 0ULL, aeolus::timer_policy::one_shot, &dynamic_oneshot_cb, nullptr);
    if (res.ok())
    {
        g_dynamic_oneshot = res.value();
        g_dynamic_oneshot_active = true;
        ++g_oneshot_scheduled;
    }
    else
    {
        ++g_timer_errors;
    }

    // Foreground producer burst: every 20th tick (1 s), submit a deliberate controlled overload
    // burst of 40 items (queue capacity is 32) to verify explicit capacity_exhausted & recovery.
    const std::uint32_t burst_count = ((g_maint_timer_fires % 20U) == 0U) ? 40U : 4U;
    for (std::uint32_t i = 0U; i < burst_count; ++i)
    {
        aeolus::work_item item{};
        item.execute = &work_execute_cb;
        item.on_cancel = &work_cancel_cb;
        item.context = pack_work_ctx(static_cast<std::uint16_t>((g_fg_work_accepted + i) & 0xFFFFU));
        const auto post_res = g_exec.post(item);
        if (post_res.ok())
        {
            ++g_fg_work_accepted;
            // Cancel every 17th accepted foreground item to exercise work cancellation reconciliation.
            if ((g_fg_work_accepted % 17U) == 0U)
            {
                (void)g_exec.cancel_work(post_res.value());
            }
        }
        else if (post_res.error() == aeolus::status::capacity_exhausted)
        {
            ++g_fg_work_rejected;
        }
        else
        {
            ++g_work_integrity_errors;
        }
    }
}

void print_u64(std::uint64_t v) noexcept
{
    char buf[24];
    std::size_t idx = sizeof(buf) - 1U;
    buf[idx] = '\0';
    do
    {
        --idx;
        buf[idx] = static_cast<char>('0' + (v % 10ULL));
        v /= 10ULL;
    } while (v != 0ULL && idx > 0U);
    fk407::uart_puts(&buf[idx]);
}

void print_kv(const char* key, std::uint64_t val) noexcept
{
    fk407::uart_puts(key);
    print_u64(val);
}

void print_checkpoint(std::uint64_t elapsed_s) noexcept
{
    const std::uint64_t total_accepted = g_isr_work_accepted + g_fg_work_accepted;
    const std::uint64_t total_rejected = g_isr_work_rejected + g_fg_work_rejected;
    const std::uint64_t total_errors =
        g_dma_integrity_errors + g_work_integrity_errors + g_timer_errors;
    fk407::uart_puts("CKPT t=");
    print_u64(elapsed_s);
    fk407::uart_puts("s/");
    print_u64(k_target_duration_s);
    fk407::uart_puts("s");
    print_kv(" dma_tc=", g_dma_tc_irqs);
    print_kv(" dma_cb=", g_dma_callbacks);
    print_kv(" work_acc=", total_accepted);
    print_kv(" work_exec=", g_work_executed);
    print_kv(" work_can=", g_work_cancelled);
    print_kv(" work_rej=", total_rejected);
    print_kv(" tmr_fires=", g_maint_timer_fires);
    print_kv(" wfe=", g_wfe_sleeps);
    print_kv(" err=", total_errors);
    print_kv(" stk=", fk407::stack_high_water_bytes());
    fk407::uart_puts("B\n");
}

void heartbeat_timer_cb(const aeolus::timer_event& /*ev*/, void* /*ctx*/) noexcept
{
    const std::uint64_t now_ms = systick_now_ns(nullptr) / 1'000'000ULL;
    g_last_heartbeat_ms = now_ms;
    const std::uint64_t elapsed_s = now_ms / 1000ULL;

    if (elapsed_s >= g_next_checkpoint_s && elapsed_s < k_target_duration_s)
    {
        print_checkpoint(elapsed_s);
        g_next_checkpoint_s += k_checkpoint_interval_s;
    }

    if (elapsed_s >= k_target_duration_s && !g_campaign_stopping)
    {
        g_campaign_stopping = true;
        fk407::tim2_stop();
        fk407::tim3_stop();
        fk407::dma2_stream0_stop();
        (void)g_exec.shutdown(aeolus::shutdown_mode::drain);
    }
}

} // namespace

extern "C" void SysTick_Handler() noexcept
{
    g_systick_ms = g_systick_ms + 1U;
    __asm__ volatile("sev" ::: "memory");
}

extern "C" void TIM2_IRQHandler() noexcept
{
    fk407::tim2_clear_uif();
    g_tim2_irqs = g_tim2_irqs + 1U;
    if (g_campaign_stopping || g_dma_busy)
    {
        return;
    }

    const std::uint64_t seq = g_dma_started + 1U;
    g_dma_started = seq;
    g_dma_tx_buf.seq_lo = static_cast<std::uint32_t>(seq & 0xFFFFFFFFULL);
    g_dma_tx_buf.seq_hi = static_cast<std::uint32_t>(seq >> 32);
    const std::uint32_t seed = static_cast<std::uint32_t>(seq) * 0x27D4EB2DU;
    for (std::uint32_t i = 0U; i < (k_dma_words - 3U); ++i)
    {
        g_dma_tx_buf.payload[i] = seed ^ (i * 0x01010101U);
    }
    g_dma_tx_buf.checksum =
        fnv1a_words(reinterpret_cast<const std::uint32_t*>(&g_dma_tx_buf), k_dma_words - 1U);

    g_dma_busy = true;
    const std::uint32_t widx = g_dma_write_idx;
    fk407::dma2_stream0_start_m2m(&g_dma_tx_buf, &g_dma_rx_buf[widx], static_cast<std::uint16_t>(k_dma_words));
}

extern "C" void DMA2_Stream0_IRQHandler() noexcept
{
    if (!fk407::dma2_stream0_clear_tc())
    {
        return;
    }
    g_dma_tc_irqs = g_dma_tc_irqs + 1U;
    g_dma_ready_idx = g_dma_write_idx;
    g_dma_write_idx = g_dma_write_idx ^ 1U;
    g_dma_busy = false;
    (void)g_exec.notify_from_isr(g_dma_src);
}

extern "C" void TIM3_IRQHandler() noexcept
{
    fk407::tim3_clear_uif();
    g_tim3_irqs = g_tim3_irqs + 1U;
    if (g_campaign_stopping)
    {
        return;
    }

    g_isr_work_seq = g_isr_work_seq + 1U;
    aeolus::work_item item{};
    item.execute = &work_execute_cb;
    item.on_cancel = &work_cancel_cb;
    item.context = pack_work_ctx(static_cast<std::uint16_t>(g_isr_work_seq & 0xFFFFU));
    const auto res = g_exec.post_from_isr(item);
    if (res.ok())
    {
        g_isr_work_accepted = g_isr_work_accepted + 1U;
    }
    else
    {
        g_isr_work_rejected = g_isr_work_rejected + 1U;
    }
}

int main()
{
    const bool pll_ok = fk407::clock_init_168mhz();
    fk407::dwt_init();
    fk407::uart1_init(115200U);
    fk407::systick_init_hz(1000U);

    fk407::uart_puts("\r\n=== AEOLUS FK407 PHYSICAL SILICON ENDURANCE CAMPAIGN ===\r\n");
    fk407::uart_printf(
        "INFO: version=%s sysclk=%luHz pll_locked=%u target_s=%lu ckpt_s=%lu\n",
        aeolus::k_version_string,
        static_cast<unsigned long>(fk407::k_sysclk_hz),
        pll_ok ? 1U : 0U,
        static_cast<unsigned long>(k_target_duration_s),
        static_cast<unsigned long>(k_checkpoint_interval_s));

    aeolus::executor_config cfg{};
    cfg.max_sources = 8U;
    cfg.max_work_items = 32U;
    cfg.max_timers = 16U;
    cfg.sync = aeolus::baremetal::cortex_m_sync_ops();
    cfg.clock = aeolus::clock_ops{&systick_now_ns, nullptr};
    cfg.wait = aeolus::baremetal::cortex_m_wfi_wait_ops();

    if (g_exec.init(cfg, g_storage) != aeolus::status::ok)
    {
        fk407::uart_puts("FATAL: executor init failed\r\n");
        for (;;)
        {
        }
    }

    auto dma_res = g_exec.register_source(&dma_source_cb, nullptr);
    auto maint_res = g_exec.register_relative_timer(
        50'000'000ULL, 50'000'000ULL, aeolus::timer_policy::periodic_skip, &maintenance_timer_cb,
        nullptr);
    auto hb_res = g_exec.register_relative_timer(
        1'000'000'000ULL, 1'000'000'000ULL, aeolus::timer_policy::periodic_skip,
        &heartbeat_timer_cb, nullptr);

    if (!dma_res.ok() || !maint_res.ok() || !hb_res.ok())
    {
        fk407::uart_puts("FATAL: registration failed\r\n");
        for (;;)
        {
        }
    }
    g_dma_src = dma_res.value();

    // Start hardware peripherals:
    //   DMA2_Stream0 (prio 5) + TIM2 1 kHz (prio 5)
    //   TIM3 333 Hz (prio 3 — preempts TIM2 & DMA2!)
    fk407::dma2_stream0_init(5U);
    fk407::tim2_init_us(1000U, 5U);
    fk407::tim3_init_us(3000U, 3U);

    aeolus::execution_policy pol{};
    pol.max_operations = 16U;

    while (!g_exec.stop_requested())
    {
        const auto pr = g_exec.run_once(pol);
        if (pr.operations_executed == 0U)
        {
            ++g_wfe_sleeps;
        }
    }

    // Drain all remaining accepted work items after hardware IRQs are stopped.
    while (g_exec.poll(pol).operations_executed > 0U)
    {
    }
    (void)g_exec.deinit();

    const std::uint64_t elapsed_s = (systick_now_ns(nullptr) / 1'000'000ULL) / 1000ULL;
    const std::uint64_t total_accepted = g_isr_work_accepted + g_fg_work_accepted;
    const bool work_exact = (total_accepted == (g_work_executed + g_work_cancelled));
    const bool dma_ok = (g_dma_tc_irqs > 0U) && (g_dma_callbacks > 0U) && (g_dma_integrity_errors == 0U);
    const bool timers_ok = (g_maint_timer_fires > 0U) && (g_timer_errors == 0U);
    const bool no_errors = (g_dma_integrity_errors == 0U) && (g_work_integrity_errors == 0U) &&
                           (g_timer_errors == 0U);
    const bool overall_pass = work_exact && dma_ok && timers_ok && no_errors;

    print_checkpoint(elapsed_s);

    fk407::uart_puts("FINAL:");
    print_kv(" elapsed_s=", elapsed_s);
    print_kv(" tim2_irqs=", g_tim2_irqs);
    print_kv(" tim3_irqs=", g_tim3_irqs);
    print_kv(" dma_tc=", g_dma_tc_irqs);
    print_kv(" dma_cb=", g_dma_callbacks);
    print_kv(" dma_last_seq=", g_dma_last_seq);
    fk407::uart_puts("\nFINAL:");
    print_kv(" isr_acc=", g_isr_work_accepted);
    print_kv(" isr_rej=", g_isr_work_rejected);
    print_kv(" fg_acc=", g_fg_work_accepted);
    print_kv(" fg_rej=", g_fg_work_rejected);
    print_kv(" exec=", g_work_executed);
    print_kv(" can=", g_work_cancelled);
    print_kv(" reconciled=", work_exact ? 1U : 0U);
    fk407::uart_puts("\nFINAL:");
    print_kv(" maint_fires=", g_maint_timer_fires);
    print_kv(" missed=", g_maint_missed_periods);
    print_kv(" oneshot_sched=", g_oneshot_scheduled);
    print_kv(" oneshot_fired=", g_oneshot_fired);
    print_kv(" oneshot_can=", g_oneshot_cancelled);
    print_kv(" wfe_sleeps=", g_wfe_sleeps);
    fk407::uart_puts("\nFINAL:");
    print_kv(" dma_err=", g_dma_integrity_errors);
    print_kv(" work_err=", g_work_integrity_errors);
    print_kv(" tmr_err=", g_timer_errors);
    fk407::uart_printf(" stack_hwm=%lu/%luB\n",
                       static_cast<unsigned long>(fk407::stack_high_water_bytes()),
                       static_cast<unsigned long>(fk407::stack_total_bytes()));

    fk407::uart_puts("AEOLUS_HW_SUMMARY:");
    print_kv(" endurance_s=", elapsed_s);
    print_kv(" work_reconciled=", work_exact ? 1U : 0U);
    print_kv(" errors=", g_dma_integrity_errors + g_work_integrity_errors + g_timer_errors);
    fk407::uart_puts(overall_pass ? " -> PASS\n" : " -> FAIL\n");

    for (;;)
    {
        __asm__ volatile("wfe");
    }
}
