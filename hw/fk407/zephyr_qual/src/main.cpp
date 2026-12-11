// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Physical STM32F407 (FK407) Zephyr RTOS qualification for Aeolus.
// Uses actual Zephyr kernel (zero heap, static threads) and production
// aeolus::zephyr::thread_adapter + aeolus::executor.

#include "aeolus/adapters/zephyr.hpp"
#include "aeolus/aeolus.hpp"

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include <algorithm>
#include <cstdint>

namespace
{

constexpr std::uint32_t k_sysclk_hz = 168'000'000U;
constexpr std::uint32_t k_bench_samples = 256U;

inline volatile std::uint32_t& reg32(std::uintptr_t addr) noexcept
{
    return *reinterpret_cast<volatile std::uint32_t*>(addr);
}

void dwt_init() noexcept
{
    reg32(0xE000EDFCU) |= (1U << 24); // CoreDebug->DEMCR TRCENA
    reg32(0xE0001004U) = 0U;          // DWT->CYCCNT = 0
    reg32(0xE0001000U) |= 1U;         // DWT->CTRL CYCCNTENA
}

inline std::uint32_t dwt_cycles() noexcept
{
    return reg32(0xE0001004U);
}

std::uint32_t cycles_to_ns(std::uint32_t cycles) noexcept
{
    return static_cast<std::uint32_t>(
        (static_cast<std::uint64_t>(cycles) * 1'000'000'000ULL) / k_sysclk_hz);
}

std::uint32_t g_passed = 0U;
std::uint32_t g_failed = 0U;

void report_case(const char* name, bool ok) noexcept
{
    if (ok)
    {
        ++g_passed;
    }
    else
    {
        ++g_failed;
    }
    printk("CASE: %-40s %s\n", name, ok ? "PASS" : "FAIL");
}

struct latency_stats
{
    std::uint32_t p50;
    std::uint32_t p95;
    std::uint32_t p99;
    std::uint32_t p999;
    std::uint32_t max;
};

latency_stats compute_stats(std::uint32_t* samples, std::uint32_t count) noexcept
{
    std::sort(samples, samples + count);
    auto pct = [&](std::uint32_t num, std::uint32_t den) -> std::uint32_t {
        std::uint32_t idx = (count * num) / den;
        if (idx >= count)
        {
            idx = count - 1U;
        }
        return samples[idx];
    };
    return latency_stats{
        pct(50U, 100U),
        pct(95U, 100U),
        pct(99U, 100U),
        pct(999U, 1000U),
        samples[count - 1U],
    };
}

void report_bench(const char* label, const latency_stats& s) noexcept
{
    printk("BENCH: %-36s P50=%lu cyc (%lu ns) | P95=%lu (%lu ns) | P99=%lu (%lu ns) | "
           "P99.9=%lu (%lu ns) | Max=%lu (%lu ns)\n",
           label,
           static_cast<unsigned long>(s.p50),
           static_cast<unsigned long>(cycles_to_ns(s.p50)),
           static_cast<unsigned long>(s.p95),
           static_cast<unsigned long>(cycles_to_ns(s.p95)),
           static_cast<unsigned long>(s.p99),
           static_cast<unsigned long>(cycles_to_ns(s.p99)),
           static_cast<unsigned long>(s.p999),
           static_cast<unsigned long>(cycles_to_ns(s.p999)),
           static_cast<unsigned long>(s.max),
           static_cast<unsigned long>(cycles_to_ns(s.max)));
}

// Static Aeolus objects.
aeolus::static_storage<8U, 32U, 16U> g_storage;
aeolus::zephyr::thread_adapter g_adapter;
aeolus::executor g_exec;

// Static Zephyr producer thread and sync primitives.
K_THREAD_STACK_DEFINE(g_prod_stack, 2048);
struct k_thread g_prod_thread;
K_SEM_DEFINE(g_prod_start_sem, 0, 1);
K_SEM_DEFINE(g_prod_done_sem, 0, 1);
K_SEM_DEFINE(g_native_sem, 0, 1);

std::uint32_t g_samples[k_bench_samples];
volatile std::uint32_t g_sample_idx = 0U;
volatile std::uint32_t g_task_t0 = 0U;
volatile std::uint32_t g_isr_t0 = 0U;

aeolus::source_id g_task_src{};
aeolus::source_id g_isr_src{};
volatile std::uint32_t g_task_cb_count = 0U;
volatile std::uint32_t g_isr_cb_count = 0U;
volatile std::uint32_t g_work_cb_count = 0U;
volatile std::uint32_t g_work_sum = 0U;

enum class prod_cmd : std::uint8_t
{
    none = 0U,
    aeolus_thread_bench = 1U,
    native_thread_bench = 2U,
    concurrent_burst = 3U,
};

volatile prod_cmd g_prod_cmd = prod_cmd::none;
volatile std::uint32_t g_prod_accepted = 0U;
volatile std::uint32_t g_prod_rejected = 0U;

enum class isr_mode : std::uint8_t
{
    none = 0U,
    aeolus_ktimer_isr = 1U,
    native_ktimer_isr = 2U,
};

volatile isr_mode g_isr_mode = isr_mode::none;

void work_fn(aeolus::work_id /*id*/, void* ctx) noexcept
{
    const auto val = reinterpret_cast<std::uintptr_t>(ctx);
    g_work_sum = g_work_sum + static_cast<std::uint32_t>(val);
    g_work_cb_count = g_work_cb_count + 1U;
}

void ktimer_isr_expiry(struct k_timer* /*t*/)
{
    g_isr_t0 = dwt_cycles();
    if (g_isr_mode == isr_mode::aeolus_ktimer_isr)
    {
        (void)g_exec.notify_from_isr(g_isr_src);
    }
    else if (g_isr_mode == isr_mode::native_ktimer_isr)
    {
        k_sem_give(&g_native_sem);
    }
}

K_TIMER_DEFINE(g_isr_timer, ktimer_isr_expiry, nullptr);

void producer_entry(void* /*p1*/, void* /*p2*/, void* /*p3*/)
{
    for (;;)
    {
        k_sem_take(&g_prod_start_sem, K_FOREVER);
        const prod_cmd cmd = g_prod_cmd;

        if (cmd == prod_cmd::aeolus_thread_bench)
        {
            for (std::uint32_t i = 0U; i < k_bench_samples; ++i)
            {
                k_msleep(1);
                g_task_t0 = dwt_cycles();
                (void)g_exec.notify(g_task_src);
            }
        }
        else if (cmd == prod_cmd::native_thread_bench)
        {
            for (std::uint32_t i = 0U; i < k_bench_samples; ++i)
            {
                k_msleep(1);
                g_task_t0 = dwt_cycles();
                k_sem_give(&g_native_sem);
            }
        }
        else if (cmd == prod_cmd::concurrent_burst)
        {
            std::uint32_t accepted = 0U;
            std::uint32_t rejected = 0U;
            for (std::uint32_t i = 1U; i <= 400U; ++i)
            {
                aeolus::work_item item{};
                item.execute = &work_fn;
                item.context = reinterpret_cast<void*>(static_cast<std::uintptr_t>(i));
                const auto res = g_exec.post(item);
                if (res.ok())
                {
                    ++accepted;
                }
                else
                {
                    ++rejected;
                    k_msleep(1);
                    const auto retry = g_exec.post(item);
                    if (retry.ok())
                    {
                        ++accepted;
                    }
                }
            }
            g_prod_accepted = accepted;
            g_prod_rejected = rejected;
        }

        k_sem_give(&g_prod_done_sem);
    }
}

} // namespace

int main()
{
    dwt_init();

    // Boost main thread priority above producer so executor wakes immediately on notify.
    k_thread_priority_set(k_current_get(), 2);
    k_thread_create(&g_prod_thread, g_prod_stack, K_THREAD_STACK_SIZEOF(g_prod_stack),
                    producer_entry, nullptr, nullptr, nullptr, 4, 0, K_NO_WAIT);

    printk("\r\n=== AEOLUS FK407 PHYSICAL SILICON ZEPHYR QUALIFICATION ===\r\n");
    printk("INFO: version=%s kernel=Zephyr_RTOS sysclk=%luHz tick=%dHz heap=0\n",
           aeolus::k_version_string,
           static_cast<unsigned long>(k_sysclk_hz),
           CONFIG_SYS_CLOCK_TICKS_PER_SEC);

    // Case 1: Init production aeolus::zephyr::thread_adapter & executor
    bool c1 = (g_adapter.init() == aeolus::status::ok);
    aeolus::executor_config cfg{};
    cfg.max_sources = 8U;
    cfg.max_work_items = 32U;
    cfg.max_timers = 16U;
    cfg.sync = g_adapter.sync();
    cfg.clock = g_adapter.clock();
    cfg.wait = g_adapter.wait();
    c1 = c1 && (g_exec.init(cfg, g_storage) == aeolus::status::ok);
    report_case("01_zephyr_adapter_init", c1);

    // Case 2: Thread->Thread wakeup latency (Aeolus vs Native k_sem)
    g_task_cb_count = 0U;
    g_sample_idx = 0U;
    auto reg_task_res = g_exec.register_source(
        [](aeolus::source_id /*id*/, aeolus::event_mask /*ev*/, void* /*ctx*/) noexcept {
            const std::uint32_t dt = dwt_cycles() - g_task_t0;
            if (g_sample_idx < k_bench_samples)
            {
                g_samples[g_sample_idx] = dt;
                g_sample_idx = g_sample_idx + 1U;
            }
            g_task_cb_count = g_task_cb_count + 1U;
            if (g_task_cb_count >= k_bench_samples)
            {
                (void)g_exec.stop();
            }
        },
        nullptr);
    bool c2 = reg_task_res.ok();
    if (c2)
    {
        g_task_src = reg_task_res.value();
        g_prod_cmd = prod_cmd::aeolus_thread_bench;
        k_sem_give(&g_prod_start_sem);
        const auto run_st = g_exec.run();
        k_sem_take(&g_prod_done_sem, K_FOREVER);
        c2 = (run_st == aeolus::status::ok) && (g_sample_idx == k_bench_samples);
        if (c2)
        {
            report_bench("aeolus thread->thread notify+cb", compute_stats(g_samples, k_bench_samples));
        }
        c2 = c2 && (g_exec.reset_stop() == aeolus::status::ok);
        c2 = c2 && (g_exec.unregister_source(g_task_src) == aeolus::status::ok);
    }

    g_prod_cmd = prod_cmd::native_thread_bench;
    k_sem_give(&g_prod_start_sem);
    for (std::uint32_t i = 0U; i < k_bench_samples; ++i)
    {
        k_sem_take(&g_native_sem, K_FOREVER);
        g_samples[i] = dwt_cycles() - g_task_t0;
    }
    k_sem_take(&g_prod_done_sem, K_FOREVER);
    report_bench("baseline Zephyr k_sem_give/take", compute_stats(g_samples, k_bench_samples));
    report_case("02_thread_wakeup_vs_native", c2);

    // Case 3: SysTick k_timer ISR -> Thread wakeup (Aeolus vs Native k_sem)
    g_isr_cb_count = 0U;
    g_sample_idx = 0U;
    auto reg_isr_res = g_exec.register_source(
        [](aeolus::source_id /*id*/, aeolus::event_mask /*ev*/, void* /*ctx*/) noexcept {
            const std::uint32_t dt = dwt_cycles() - g_isr_t0;
            if (g_sample_idx < k_bench_samples)
            {
                g_samples[g_sample_idx] = dt;
                g_sample_idx = g_sample_idx + 1U;
            }
            g_isr_cb_count = g_isr_cb_count + 1U;
            if (g_isr_cb_count >= k_bench_samples)
            {
                k_timer_stop(&g_isr_timer);
                (void)g_exec.stop();
            }
        },
        nullptr);
    bool c3 = reg_isr_res.ok();
    if (c3)
    {
        g_isr_src = reg_isr_res.value();
        g_isr_mode = isr_mode::aeolus_ktimer_isr;
        k_timer_start(&g_isr_timer, K_MSEC(1), K_MSEC(1));
        const auto run_st = g_exec.run();
        k_timer_stop(&g_isr_timer);
        g_isr_mode = isr_mode::none;
        c3 = (run_st == aeolus::status::ok) && (g_sample_idx == k_bench_samples);
        if (c3)
        {
            report_bench("aeolus k_timer ISR->thread cb", compute_stats(g_samples, k_bench_samples));
        }
        c3 = c3 && (g_exec.reset_stop() == aeolus::status::ok);
        c3 = c3 && (g_exec.unregister_source(g_isr_src) == aeolus::status::ok);
    }

    g_isr_mode = isr_mode::native_ktimer_isr;
    k_timer_start(&g_isr_timer, K_MSEC(1), K_MSEC(1));
    for (std::uint32_t i = 0U; i < k_bench_samples; ++i)
    {
        k_sem_take(&g_native_sem, K_FOREVER);
        g_samples[i] = dwt_cycles() - g_isr_t0;
    }
    k_timer_stop(&g_isr_timer);
    g_isr_mode = isr_mode::none;
    report_bench("baseline Zephyr ISR->k_sem", compute_stats(g_samples, k_bench_samples));
    report_case("03_ktimer_isr_wakeup_vs_native", c3);

    // Case 4: Concurrent producer burst + backpressure + recovery
    g_work_cb_count = 0U;
    g_work_sum = 0U;
    g_prod_accepted = 0U;
    g_prod_rejected = 0U;
    g_prod_cmd = prod_cmd::concurrent_burst;
    k_sem_give(&g_prod_start_sem);

    aeolus::execution_policy burst_pol{};
    burst_pol.max_operations = 16U;
    while (k_sem_take(&g_prod_done_sem, K_NO_WAIT) != 0)
    {
        (void)g_exec.poll(burst_pol);
        k_msleep(1);
    }
    while (g_exec.poll_one().operations_executed > 0U)
    {
    }
    const std::uint32_t expected_sum = (400U * 401U) / 2U;
    bool c4 = (g_prod_accepted == 400U) && (g_work_cb_count == 400U) && (g_work_sum == expected_sum);
    printk("INFO: burst accepted=%lu backpressure_retries=%lu executed=%lu sum=%lu\n",
           static_cast<unsigned long>(g_prod_accepted),
           static_cast<unsigned long>(g_prod_rejected),
           static_cast<unsigned long>(g_work_cb_count),
           static_cast<unsigned long>(g_work_sum));
    report_case("04_concurrent_producer_backpressure", c4);

    // Case 5: Zephyr-clock periodic & one-shot timers + cancellation
    struct timer_ctx
    {
        std::uint32_t periodic_fires = 0U;
        std::uint32_t oneshot_fires = 0U;
        std::uint32_t cancelled_fires = 0U;
    } tctx{};

    auto t_per = g_exec.register_relative_timer(
        5'000'000ULL,
        5'000'000ULL,
        aeolus::timer_policy::periodic_skip,
        [](const aeolus::timer_event& /*ev*/, void* ctx) noexcept {
            auto* t = static_cast<timer_ctx*>(ctx);
            t->periodic_fires += 1U;
            if (t->periodic_fires >= 10U)
            {
                (void)g_exec.stop();
            }
        },
        &tctx);

    auto t_one = g_exec.register_relative_timer(
        12'000'000ULL,
        0ULL,
        aeolus::timer_policy::one_shot,
        [](const aeolus::timer_event& /*ev*/, void* ctx) noexcept {
            static_cast<timer_ctx*>(ctx)->oneshot_fires += 1U;
        },
        &tctx);

    auto t_can = g_exec.register_relative_timer(
        8'000'000ULL,
        0ULL,
        aeolus::timer_policy::one_shot,
        [](const aeolus::timer_event& /*ev*/, void* ctx) noexcept {
            static_cast<timer_ctx*>(ctx)->cancelled_fires += 1U;
        },
        &tctx);

    bool c5 = t_per.ok() && t_one.ok() && t_can.ok();
    if (c5)
    {
        c5 = (g_exec.cancel_timer(t_can.value()) == aeolus::status::ok);
        c5 = c5 && (g_exec.run() == aeolus::status::ok);
        c5 = c5 && (tctx.periodic_fires == 10U) && (tctx.oneshot_fires == 1U) &&
             (tctx.cancelled_fires == 0U);
        (void)g_exec.cancel_timer(t_per.value());
        c5 = c5 && (g_exec.reset_stop() == aeolus::status::ok);
    }
    report_case("05_zephyr_timers_and_cancel", c5);

    // Case 6: Clean deinit & Zephyr stack usage
    bool c6 = (g_exec.deinit() == aeolus::status::ok);
    report_case("06_clean_deinit_quiescence", c6);

    std::size_t main_unused = 0U;
    std::size_t prod_unused = 0U;
    (void)k_thread_stack_space_get(k_current_get(), &main_unused);
    (void)k_thread_stack_space_get(&g_prod_thread, &prod_unused);
    printk("INFO: main_stack_used=%lu/%luB prod_stack_used=%lu/%luB\n",
           static_cast<unsigned long>(CONFIG_MAIN_STACK_SIZE - main_unused),
           static_cast<unsigned long>(CONFIG_MAIN_STACK_SIZE),
           static_cast<unsigned long>(2048U - prod_unused),
           static_cast<unsigned long>(2048U));

    printk("AEOLUS_HW_SUMMARY: passed=%lu failed=%lu -> %s\n",
           static_cast<unsigned long>(g_passed),
           static_cast<unsigned long>(g_failed),
           (g_failed == 0U) ? "PASS" : "FAIL");

    for (;;)
    {
        k_msleep(1000);
    }
}
