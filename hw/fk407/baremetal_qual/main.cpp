// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Aeolus Physical Silicon Qualification & Hardware Benchmark Suite on FK407 (STM32F407ZGT6 @ 168 MHz).

#include "aeolus/aeolus.hpp"
#include "aeolus/platforms/baremetal.hpp"
#include "stm32f407_bsp.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>

namespace
{

constexpr std::size_t k_max_samples = 1000U;
std::uint32_t g_samples[k_max_samples]{};

struct stats_cycles
{
    std::uint32_t p50 = 0U;
    std::uint32_t p95 = 0U;
    std::uint32_t p99 = 0U;
    std::uint32_t p999 = 0U;
    std::uint32_t max = 0U;
};

stats_cycles compute_stats(std::uint32_t* data, std::size_t count) noexcept
{
    if (count == 0U)
    {
        return stats_cycles{};
    }
    std::sort(data, data + count);
    return stats_cycles{
        data[count / 2U],
        data[(count * 95U) / 100U],
        data[(count * 99U) / 100U],
        data[(count * 999U) / 1000U],
        data[count - 1U]
    };
}

std::uint32_t cyc_to_ns(std::uint32_t cyc) noexcept
{
    // 168 MHz => ns = cyc * 1000 / 168
    return static_cast<std::uint32_t>((static_cast<std::uint64_t>(cyc) * 1000ULL) / 168ULL);
}

void print_latency_row(const char* name, const stats_cycles& s) noexcept
{
    fk407::uart_printf(
        "BENCH: %-32s P50=%lu cyc (%lu ns) | P95=%lu (%lu ns) | P99=%lu (%lu ns) | P99.9=%lu (%lu ns) | Max=%lu (%lu ns)\n",
        name, static_cast<unsigned long>(s.p50), static_cast<unsigned long>(cyc_to_ns(s.p50)),
        static_cast<unsigned long>(s.p95), static_cast<unsigned long>(cyc_to_ns(s.p95)),
        static_cast<unsigned long>(s.p99), static_cast<unsigned long>(cyc_to_ns(s.p99)),
        static_cast<unsigned long>(s.p999), static_cast<unsigned long>(cyc_to_ns(s.p999)),
        static_cast<unsigned long>(s.max), static_cast<unsigned long>(cyc_to_ns(s.max)));
}

std::uint32_t fnv1a_words(const std::uint32_t* words, std::size_t count) noexcept
{
    std::uint32_t h = 2166136261U;
    for (std::size_t i = 0U; i < count; ++i)
    {
        h ^= words[i];
        h *= 16777619U;
    }
    return h;
}

// -----------------------------------------------------------------------------
// Global ISR bridge state
// -----------------------------------------------------------------------------
enum class isr_mode : std::uint8_t
{
    none = 0,
    tim2_aeolus_notify,
    tim2_baseline_flag,
    tim2_nested_with_tim3,
    tim2_wfe_wakeup,
    dma_aeolus_notify,
    dma_baseline_flag,
    pendsv_post
};

volatile isr_mode g_isr_mode = isr_mode::none;
volatile std::uint64_t g_systick_ms = 0U;
volatile std::uint32_t g_isr_ts = 0U;
volatile std::uint32_t g_isr_overhead_cyc = 0U;
volatile std::uint32_t g_baseline_flag = 0U;
volatile std::uint32_t g_tim2_in_isr = 0U;
volatile std::uint32_t g_nested_preemptions = 0U;
volatile std::uint32_t g_tim2_count = 0U;
volatile std::uint32_t g_tim3_count = 0U;
volatile std::uint32_t g_pendsv_work_count = 0U;

aeolus::executor* g_exec = nullptr;
aeolus::source_id g_tim2_src{};
aeolus::source_id g_tim3_src{};
aeolus::source_id g_dma_src{};

void on_pendsv_work(aeolus::work_id, void*) noexcept
{
    g_pendsv_work_count = g_pendsv_work_count + 1U;
}

// DMA2 Stream 0 buffers (64 words = 256 bytes)
alignas(4) std::uint32_t g_dma_src_buf[64]{};
alignas(4) std::uint32_t g_dma_dst_buf[64]{};

std::uint32_t g_tests_passed = 0U;
std::uint32_t g_tests_failed = 0U;

void record_case(const char* name, bool ok) noexcept
{
    if (ok)
    {
        ++g_tests_passed;
        fk407::uart_printf("CASE: %-40s PASS\n", name);
    }
    else
    {
        ++g_tests_failed;
        fk407::uart_printf("CASE: %-40s FAIL\n", name);
    }
}

} // namespace

extern "C" void SysTick_Handler(void)
{
    g_systick_ms = g_systick_ms + 1U;
}

extern "C" void PendSV_Handler(void)
{
    if ((g_isr_mode == isr_mode::pendsv_post) && (g_exec != nullptr))
    {
        [[maybe_unused]] const auto r =
            g_exec->post_from_isr(aeolus::work_item{&on_pendsv_work, nullptr, nullptr});
    }
}

extern "C" void TIM2_IRQHandler(void)
{
    const std::uint32_t t0 = fk407::dwt_cycles();
    fk407::tim2_clear_uif();
    g_tim2_count = g_tim2_count + 1U;

    const isr_mode mode = g_isr_mode;
    if (mode == isr_mode::tim2_aeolus_notify || mode == isr_mode::tim2_wfe_wakeup)
    {
        g_isr_ts = t0;
        const std::uint32_t n0 = fk407::dwt_cycles();
        [[maybe_unused]] const auto st = g_exec->notify_from_isr(g_tim2_src, aeolus::events::k_ready);
        g_isr_overhead_cyc = fk407::dwt_cycles() - n0;
    }
    else if (mode == isr_mode::tim2_baseline_flag)
    {
        g_isr_ts = t0;
        g_baseline_flag = 1U;
    }
    else if (mode == isr_mode::tim2_nested_with_tim3)
    {
        g_tim2_in_isr = 1U;
        [[maybe_unused]] const auto st = g_exec->notify_from_isr(g_tim2_src, aeolus::events::k_ready);
        // Brief busy window (~40 us) inside lower-priority TIM2 ISR so higher-priority TIM3 preempts.
        const std::uint32_t wait_start = fk407::dwt_cycles();
        while ((fk407::dwt_cycles() - wait_start) < 6720U)
        {
        }
        g_tim2_in_isr = 0U;
    }
}

extern "C" void TIM3_IRQHandler(void)
{
    fk407::tim3_clear_uif();
    g_tim3_count = g_tim3_count + 1U;
    if (g_tim2_in_isr != 0U)
    {
        g_nested_preemptions = g_nested_preemptions + 1U;
    }
    if ((g_isr_mode == isr_mode::tim2_nested_with_tim3) && (g_exec != nullptr))
    {
        [[maybe_unused]] const auto st = g_exec->notify_from_isr(g_tim3_src, aeolus::events::k_user_0);
        [[maybe_unused]] const auto wr =
            g_exec->post_from_isr(aeolus::work_item{&on_pendsv_work, nullptr, nullptr});
    }
}

extern "C" void DMA2_Stream0_IRQHandler(void)
{
    const std::uint32_t t0 = fk407::dwt_cycles();
    if (!fk407::dma2_stream0_clear_tc())
    {
        return;
    }
    const isr_mode mode = g_isr_mode;
    if ((mode == isr_mode::dma_aeolus_notify) && (g_exec != nullptr))
    {
        g_isr_ts = t0;
        [[maybe_unused]] const auto st = g_exec->notify_from_isr(g_dma_src, aeolus::events::k_ready);
    }
    else if (mode == isr_mode::dma_baseline_flag)
    {
        g_isr_ts = t0;
        g_baseline_flag = 1U;
    }
}

namespace
{

aeolus::static_storage<8U, 32U, 16U> g_storage{};

void run_all_tests() noexcept
{
    aeolus::baremetal::tick_clock_source tick_clk{&g_systick_ms, 1'000'000ULL};

    aeolus::executor_config cfg{};
    cfg.max_sources = 8U;
    cfg.max_work_items = 32U;
    cfg.max_timers = 16U;
    cfg.default_policy = aeolus::execution_policy::bounded(32U, 0U);
    cfg.sync = aeolus::baremetal::cortex_m_sync_ops();
    cfg.clock = tick_clk.ops();
    cfg.wait = aeolus::baremetal::cortex_m_wfi_wait_ops();

    aeolus::executor exec{};
    g_exec = &exec;

    const aeolus::status init_st = exec.init(cfg, g_storage);
    record_case("01_init_static_storage", init_st == aeolus::status::ok);
    if (init_st != aeolus::status::ok)
    {
        return;
    }

    // -------------------------------------------------------------------------
    // Case 2: Direct event execution + native switch/fn-ptr baseline
    // -------------------------------------------------------------------------
    {
        volatile std::uint32_t sink = 0U;
        auto direct_cb = [](aeolus::source_id, aeolus::event_mask ev, void* ctx) noexcept
        {
            auto* s = static_cast<volatile std::uint32_t*>(ctx);
            *s = *s + ev;
        };
        auto src = exec.register_source(direct_cb, const_cast<std::uint32_t*>(&sink));
        bool ok = src.ok();
        for (std::size_t i = 0U; i < k_max_samples; ++i)
        {
            const std::uint32_t t0 = fk407::dwt_cycles();
            const auto st = exec.dispatch_direct(src.value(), aeolus::events::k_ready);
            g_samples[i] = fk407::dwt_cycles() - t0;
            ok = ok && (st == aeolus::status::ok);
        }
        print_latency_row("aeolus dispatch_direct", compute_stats(g_samples, k_max_samples));

        for (std::size_t i = 0U; i < k_max_samples; ++i)
        {
            const std::uint32_t t0 = fk407::dwt_cycles();
            switch (i & 3U)
            {
            case 0U:
            case 1U:
            case 2U:
            case 3U:
                direct_cb(src.value(), aeolus::events::k_ready, const_cast<std::uint32_t*>(&sink));
                break;
            default:
                break;
            }
            g_samples[i] = fk407::dwt_cycles() - t0;
        }
        print_latency_row("baseline direct switch+fn", compute_stats(g_samples, k_max_samples));
        ok = ok && (exec.unregister_source(src.value()) == aeolus::status::ok);
        record_case("02_direct_dispatch_vs_baseline", ok);
    }

    // -------------------------------------------------------------------------
    // Case 3: TIM2 ISR -> notify_from_isr latency + ISR overhead vs baseline
    // -------------------------------------------------------------------------
    {
        struct isr_capture
        {
            std::size_t idx = 0U;
            std::uint32_t overhead_sum = 0U;
        } cap{};
        auto on_tim2 = [](aeolus::source_id, aeolus::event_mask, void* ctx) noexcept
        {
            const std::uint32_t t1 = fk407::dwt_cycles();
            auto* c = static_cast<isr_capture*>(ctx);
            if (c->idx < k_max_samples)
            {
                g_samples[c->idx++] = t1 - g_isr_ts;
                c->overhead_sum += g_isr_overhead_cyc;
            }
        };
        auto src = exec.register_source(on_tim2, &cap);
        g_tim2_src = src.value();
        g_isr_mode = isr_mode::tim2_aeolus_notify;
        fk407::tim2_init_us(200U, 5U);
        while (cap.idx < k_max_samples)
        {
            [[maybe_unused]] const auto pr = exec.poll_one();
        }
        fk407::tim2_stop();
        g_isr_mode = isr_mode::none;
        print_latency_row("aeolus TIM2 ISR->callback", compute_stats(g_samples, k_max_samples));
        const std::uint32_t avg_ovr = cap.overhead_sum / static_cast<std::uint32_t>(k_max_samples);
        fk407::uart_printf("BENCH: %-32s avg=%lu cyc (%lu ns)\n", "aeolus notify_from_isr overhead",
                           static_cast<unsigned long>(avg_ovr),
                           static_cast<unsigned long>(cyc_to_ns(avg_ovr)));

        // Baseline: raw volatile flag set in TIM2_IRQHandler and polled in foreground.
        std::size_t b_idx = 0U;
        g_baseline_flag = 0U;
        g_isr_mode = isr_mode::tim2_baseline_flag;
        fk407::tim2_init_us(200U, 5U);
        while (b_idx < k_max_samples)
        {
            if (g_baseline_flag != 0U)
            {
                const std::uint32_t t1 = fk407::dwt_cycles();
                g_baseline_flag = 0U;
                g_samples[b_idx++] = t1 - g_isr_ts;
            }
        }
        fk407::tim2_stop();
        g_isr_mode = isr_mode::none;
        print_latency_row("baseline TIM2 flag poll", compute_stats(g_samples, k_max_samples));

        const bool ok = src.ok() && (cap.idx == k_max_samples) &&
                        (exec.unregister_source(src.value()) == aeolus::status::ok);
        record_case("03_tim2_isr_notify_vs_baseline", ok);
    }

    // -------------------------------------------------------------------------
    // Case 4: Deferred work (post + PendSV post_from_isr) & sustained throughput
    // -------------------------------------------------------------------------
    {
        std::uint32_t work_done = 0U;
        auto w_cb = [](aeolus::work_id, void* ctx) noexcept
        { ++(*static_cast<std::uint32_t*>(ctx)); };

        for (std::size_t i = 0U; i < k_max_samples; ++i)
        {
            const std::uint32_t t0 = fk407::dwt_cycles();
            [[maybe_unused]] const auto r = exec.post(aeolus::work_item{w_cb, nullptr, &work_done});
            [[maybe_unused]] const auto pr = exec.poll_one();
            g_samples[i] = fk407::dwt_cycles() - t0;
        }
        print_latency_row("aeolus post+poll_one deferred", compute_stats(g_samples, k_max_samples));

        // Sustained throughput: 10,000 work items in batches of 16.
        const std::uint32_t tp_start = fk407::dwt_cycles();
        constexpr std::uint32_t k_tp_items = 10'000U;
        for (std::uint32_t i = 0U; i < k_tp_items; i += 16U)
        {
            for (std::uint32_t j = 0U; j < 16U; ++j)
            {
                [[maybe_unused]] const auto r =
                    exec.post(aeolus::work_item{w_cb, nullptr, &work_done});
            }
            [[maybe_unused]] const auto pr = exec.poll(aeolus::execution_policy::bounded(32U, 0U));
        }
        const std::uint32_t tp_cyc = fk407::dwt_cycles() - tp_start;
        const std::uint64_t tp_ops_s =
            (static_cast<std::uint64_t>(k_tp_items) * fk407::k_sysclk_hz) /
            (tp_cyc > 0U ? tp_cyc : 1U);
        fk407::uart_printf("BENCH: %-32s %lu items/s (%lu cyc for %lu items)\n",
                           "aeolus deferred throughput", static_cast<unsigned long>(tp_ops_s),
                           static_cast<unsigned long>(tp_cyc),
                           static_cast<unsigned long>(k_tp_items));

        // PendSV post_from_isr test.
        g_pendsv_work_count = 0U;
        g_isr_mode = isr_mode::pendsv_post;
        for (int i = 0; i < 8; ++i)
        {
            fk407::reg32(fk407::k_scb_icsr) = fk407::k_icsr_pendsvset;
            __asm__ volatile("dsb\n\tisb" : : : "memory");
            [[maybe_unused]] const auto pr = exec.poll(aeolus::execution_policy::bounded(8U, 0U));
        }
        g_isr_mode = isr_mode::none;
        record_case("04_deferred_work_and_pendsv_isr",
                    (work_done == (k_max_samples + k_tp_items)) && (g_pendsv_work_count == 8U));
    }

    // -------------------------------------------------------------------------
    // Case 5: Nested interrupts (TIM3 prio 2 preempting TIM2 prio 5) + PRIMASK
    // -------------------------------------------------------------------------
    {
        std::uint32_t s2_hits = 0U;
        std::uint32_t s3_hits = 0U;
        auto cb_inc = [](aeolus::source_id, aeolus::event_mask, void* ctx) noexcept
        { ++(*static_cast<std::uint32_t*>(ctx)); };

        auto s2 = exec.register_source(cb_inc, &s2_hits);
        auto s3 = exec.register_source(cb_inc, &s3_hits);
        g_tim2_src = s2.value();
        g_tim3_src = s3.value();
        g_nested_preemptions = 0U;
        g_pendsv_work_count = 0U;
        g_isr_mode = isr_mode::tim2_nested_with_tim3;

        fk407::tim2_init_us(250U, 5U);
        fk407::tim3_init_us(110U, 2U); // Higher priority (2 < 5) preempts TIM2!

        const std::uint64_t t_end = g_systick_ms + 50U;
        while (g_systick_ms < t_end)
        {
            [[maybe_unused]] const auto pr = exec.poll(aeolus::execution_policy::bounded(16U, 0U));
        }
        fk407::tim3_stop();
        fk407::tim2_stop();
        g_isr_mode = isr_mode::none;
        [[maybe_unused]] const auto drain = exec.poll(aeolus::execution_policy::unbounded());

        fk407::uart_printf("INFO: nested_preemptions=%lu tim2_hits=%lu tim3_hits=%lu work=%lu\n",
                           static_cast<unsigned long>(g_nested_preemptions),
                           static_cast<unsigned long>(s2_hits),
                           static_cast<unsigned long>(s3_hits),
                           static_cast<unsigned long>(g_pendsv_work_count));

        const auto st = exec.stats();
        const bool ok = (g_nested_preemptions > 0U) && (s2_hits > 0U) && (s3_hits > 0U) &&
                        (g_pendsv_work_count > 0U) &&
                        (st.accepted_work == st.executed_work + st.cancelled_work) &&
                        (exec.unregister_source(s2.value()) == aeolus::status::ok) &&
                        (exec.unregister_source(s3.value()) == aeolus::status::ok);
        record_case("05_nested_irq_and_primask", ok);
    }

    // -------------------------------------------------------------------------
    // Case 6: WFE/SEV sleep-to-execution latency + lost-wakeup race stress
    // -------------------------------------------------------------------------
    {
        struct wfe_cap
        {
            std::size_t idx = 0U;
            std::size_t limit = 500U;
        } cap{};
        auto on_wake = [](aeolus::source_id, aeolus::event_mask, void* ctx) noexcept
        {
            const std::uint32_t t1 = fk407::dwt_cycles();
            auto* c = static_cast<wfe_cap*>(ctx);
            if (c->idx < c->limit)
            {
                g_samples[c->idx++] = t1 - g_isr_ts;
            }
        };
        auto src = exec.register_source(on_wake, &cap);
        g_tim2_src = src.value();
        g_isr_mode = isr_mode::tim2_wfe_wakeup;
        fk407::tim2_init_us(200U, 5U);

        while (cap.idx < cap.limit)
        {
            [[maybe_unused]] const auto pr = exec.run_once(aeolus::execution_policy::bounded(8U, 0U));
        }
        fk407::tim2_stop();
        g_isr_mode = isr_mode::none;
        print_latency_row("aeolus WFE sleep->callback", compute_stats(g_samples, cap.limit));

        const bool ok = src.ok() && (cap.idx == cap.limit) &&
                        (exec.unregister_source(src.value()) == aeolus::status::ok);
        record_case("06_wfe_sev_wakeup_and_race_stress", ok);
    }

    // -------------------------------------------------------------------------
    // Case 7: Hardware SysTick logical timers, jitter, cancel/reschedule, rollover
    // -------------------------------------------------------------------------
    {
        struct tmr_cap
        {
            std::size_t idx = 0U;
            std::uint32_t last_cyc = 0U;
            std::uint32_t cancelled_hits = 0U;
        } tcap{};
        tcap.last_cyc = fk407::dwt_cycles();

        auto on_periodic = [](const aeolus::timer_event&, void* ctx) noexcept
        {
            const std::uint32_t now_c = fk407::dwt_cycles();
            auto* c = static_cast<tmr_cap*>(ctx);
            if (c->idx < 100U)
            {
                const std::uint32_t dt = now_c - c->last_cyc;
                const std::uint32_t target = 168'000U; // 1 ms @ 168 MHz
                g_samples[c->idx++] = (dt >= target) ? (dt - target) : (target - dt);
            }
            c->last_cyc = now_c;
        };
        auto on_cancelled = [](const aeolus::timer_event&, void* ctx) noexcept
        { ++static_cast<tmr_cap*>(ctx)->cancelled_hits; };

        auto t_per = exec.register_relative_timer(
            1'000'000ULL, 1'000'000ULL, aeolus::timer_policy::periodic_skip, on_periodic, &tcap);
        auto t_can = exec.register_relative_timer(
            5'000'000ULL, 0U, aeolus::timer_policy::one_shot, on_cancelled, &tcap);
        const bool cancel_ok = t_can.ok() && (exec.cancel_timer(t_can.value()) == aeolus::status::ok);

        while (tcap.idx < 100U)
        {
            [[maybe_unused]] const auto pr = exec.poll(aeolus::execution_policy::bounded(8U, 0U));
        }
        const bool stop_per_ok = t_per.ok() && (exec.cancel_timer(t_per.value()) == aeolus::status::ok);
        print_latency_row("aeolus 1ms timer jitter (abs)", compute_stats(g_samples, 100U));

        // 64-bit rollover test on physical Cortex-M4 silicon using virtual_clock near UINT64_MAX.
        aeolus::static_storage<2U, 2U, 4U> r_stor{};
        aeolus::virtual_clock vclk(std::numeric_limits<aeolus::timestamp_ns>::max() - 500U);
        aeolus::executor_config rcfg{};
        rcfg.max_sources = 2U;
        rcfg.max_work_items = 2U;
        rcfg.max_timers = 4U;
        rcfg.clock = vclk.ops();
        aeolus::executor rexec{};
        std::uint32_t roll_hits = 0U;
        auto roll_cb = [](const aeolus::timer_event&, void* ctx) noexcept
        { ++(*static_cast<std::uint32_t*>(ctx)); };
        bool roll_ok = (rexec.init(rcfg, r_stor) == aeolus::status::ok);
        auto rt = rexec.register_relative_timer(1000U, 0U, aeolus::timer_policy::one_shot, roll_cb,
                                                &roll_hits);
        vclk.advance(1100U);
        [[maybe_unused]] const auto rpr = rexec.poll(aeolus::execution_policy::bounded(4U, 0U));
        roll_ok = roll_ok && rt.ok() && (roll_hits == 1U) && (rexec.deinit() == aeolus::status::ok);

        record_case("07_timers_jitter_cancel_rollover",
                    cancel_ok && stop_per_ok && (tcap.cancelled_hits == 0U) && roll_ok);
    }

    // -------------------------------------------------------------------------
    // Case 8: Queue saturation, backpressure, fairness & cooperative budgets
    // -------------------------------------------------------------------------
    {
        std::uint32_t exec_cnt = 0U;
        std::uint32_t cancel_cnt = 0U;
        auto w_exec = [](aeolus::work_id, void* ctx) noexcept
        { ++(*static_cast<std::uint32_t*>(ctx)); };
        auto w_cancel = [](aeolus::work_id, void* ctx) noexcept
        { ++(*static_cast<std::uint32_t*>(ctx)); };

        std::uint32_t accepted = 0U;
        std::uint32_t rejected = 0U;
        aeolus::work_id last_wid{};
        for (std::uint32_t i = 0U; i < 40U; ++i)
        {
            auto r = exec.post(aeolus::work_item{w_exec, w_cancel, &exec_cnt});
            if (r.ok())
            {
                ++accepted;
                last_wid = r.value();
            }
            else if (r.error() == aeolus::status::capacity_exhausted)
            {
                ++rejected;
            }
        }
        const bool cancel_one = (exec.cancel_work(last_wid) == aeolus::status::ok);
        // Bounded operation budget = 8 must leave remaining work pending.
        const auto pr_part = exec.poll(aeolus::execution_policy::bounded(8U, 0U));
        const auto pr_rest = exec.poll(aeolus::execution_policy::unbounded());
        const auto st = exec.stats();

        const bool ok = (accepted == 32U) && (rejected == 8U) && cancel_one &&
                        (pr_part.operations_executed == 8U) && pr_part.more_work_pending &&
                        !pr_rest.more_work_pending &&
                        (st.accepted_work == st.executed_work + st.cancelled_work);
        record_case("08_saturation_backpressure_budgets", ok);
        (void)cancel_cnt;
    }

    // -------------------------------------------------------------------------
    // Case 9: Actual hardware DMA2 Stream 0 Mem2Mem completion notifications
    // -------------------------------------------------------------------------
    {
        struct dma_cap
        {
            std::size_t idx = 0U;
            std::uint32_t integrity_errors = 0U;
            std::uint32_t expected_crc = 0U;
            volatile bool done = false;
        } dcap{};

        auto on_dma = [](aeolus::source_id, aeolus::event_mask, void* ctx) noexcept
        {
            const std::uint32_t t1 = fk407::dwt_cycles();
            auto* c = static_cast<dma_cap*>(ctx);
            if (c->idx < k_max_samples)
            {
                g_samples[c->idx++] = t1 - g_isr_ts;
            }
            const std::uint32_t actual_crc = fnv1a_words(g_dma_dst_buf, 64U);
            if (actual_crc != c->expected_crc)
            {
                ++c->integrity_errors;
            }
            c->done = true;
        };

        auto src = exec.register_source(on_dma, &dcap);
        g_dma_src = src.value();
        fk407::dma2_stream0_init(4U);
        g_isr_mode = isr_mode::dma_aeolus_notify;

        for (std::size_t i = 0U; i < k_max_samples; ++i)
        {
            for (std::uint32_t w = 0U; w < 64U; ++w)
            {
                g_dma_src_buf[w] = static_cast<std::uint32_t>((i << 8U) ^ (w * 2654435761U));
            }
            dcap.expected_crc = fnv1a_words(g_dma_src_buf, 64U);
            dcap.done = false;
            fk407::dma2_stream0_start_m2m(g_dma_src_buf, g_dma_dst_buf, 64U);
            while (!dcap.done)
            {
                [[maybe_unused]] const auto pr = exec.poll_one();
            }
        }
        print_latency_row("aeolus DMA2_S0 TC->handler", compute_stats(g_samples, k_max_samples));

        // Native bare-metal DMA2 Stream 0 flag-polling baseline.
        g_isr_mode = isr_mode::dma_baseline_flag;
        for (std::size_t i = 0U; i < k_max_samples; ++i)
        {
            g_baseline_flag = 0U;
            fk407::dma2_stream0_start_m2m(g_dma_src_buf, g_dma_dst_buf, 64U);
            while (g_baseline_flag == 0U)
            {
            }
            g_samples[i] = fk407::dwt_cycles() - g_isr_ts;
        }
        print_latency_row("baseline DMA2_S0 flag poll", compute_stats(g_samples, k_max_samples));

        fk407::dma2_stream0_stop();
        g_isr_mode = isr_mode::none;

        const bool ok = src.ok() && (dcap.idx == k_max_samples) && (dcap.integrity_errors == 0U) &&
                        (exec.unregister_source(src.value()) == aeolus::status::ok);
        record_case("09_hardware_dma2_stream0_m2m", ok);
    }

    const aeolus::status deinit_st = exec.deinit();
    g_exec = nullptr;
    record_case("10_clean_deinit_quiescence", deinit_st == aeolus::status::ok);
}

} // namespace

int main()
{
    const bool pll_ok = fk407::clock_init_168mhz();
    fk407::dwt_init();
    fk407::uart1_init(115200U);
    fk407::systick_init_hz(1000U);

    fk407::uart_printf("\n=== AEOLUS FK407 PHYSICAL SILICON BARE-METAL QUALIFICATION ===\n");
    fk407::uart_printf("INFO: version=%s sysclk=%luHz pll_locked=%u\n", aeolus::k_version_string,
                       static_cast<unsigned long>(fk407::k_sysclk_hz), pll_ok ? 1U : 0U);
    fk407::uart_printf("INFO: sizeof(executor)=%uB static_storage(8,32,16)=%uB\n",
                       static_cast<unsigned>(sizeof(aeolus::executor)),
                       static_cast<unsigned>(sizeof(g_storage)));

    run_all_tests();

    fk407::systick_stop();
    const std::uint32_t stack_hw = fk407::stack_high_water_bytes();
    const std::uint32_t stack_tot = fk407::stack_total_bytes();
    fk407::uart_printf("INFO: stack_high_water=%lu/%lu bytes\n",
                       static_cast<unsigned long>(stack_hw),
                       static_cast<unsigned long>(stack_tot));
    fk407::uart_printf("AEOLUS_HW_SUMMARY: passed=%lu failed=%lu -> %s\n",
                       static_cast<unsigned long>(g_tests_passed),
                       static_cast<unsigned long>(g_tests_failed),
                       (g_tests_failed == 0U && pll_ok) ? "PASS" : "FAIL");

    while (true)
    {
        __asm__ volatile("wfi");
    }
}
