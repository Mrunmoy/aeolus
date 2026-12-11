// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Physical STM32F407 (FK407) Eclipse ThreadX (cortex_m4/gnu) qualification for Aeolus.
// Uses actual ThreadX kernel (static thread stacks, zero heap) and production
// aeolus::threadx::thread_adapter + aeolus::executor.

#include "aeolus/adapters/threadx.hpp"
#include "aeolus/aeolus.hpp"
#include "stm32f407_bsp.hpp"

#include <tx_api.h>

#include <algorithm>
#include <cstdint>

extern "C"
{
extern std::uint32_t _estack;
extern std::uint32_t _ebss;
extern VOID* _tx_initialize_unused_memory;
extern VOID* _tx_thread_system_stack_ptr;
extern VOID _tx_timer_interrupt(VOID);
extern VOID _tx_thread_context_save(VOID);
extern VOID _tx_thread_context_restore(VOID);

VOID _tx_initialize_low_level(VOID)
{
    __asm__ volatile("cpsid i" ::: "memory");
    _tx_thread_system_stack_ptr = &_estack;
    _tx_initialize_unused_memory = &_ebss;

    // Configure SysTick for 1000 Hz at 168 MHz SYSCLK.
    fk407::reg32(fk407::k_systick_csr) = 0U;
    fk407::reg32(fk407::k_systick_cvr) = 0U;
    fk407::reg32(fk407::k_systick_rvr) = (fk407::k_sysclk_hz / TX_TIMER_TICKS_PER_SECOND) - 1U;
    fk407::reg32(fk407::k_systick_csr) = 0x7U;

    // Handler priorities: MemManage/BusFault/UsageFault=0, SVC=0xFF, SysTick=0x40, PendSV=0xFF.
    fk407::reg32(0xE000ED18U) = 0x00000000U;
    fk407::reg32(0xE000ED1CU) = 0xFF000000U;
    fk407::reg32(0xE000ED20U) = 0x40FF0000U;
}

void SysTick_Handler() noexcept
{
    _tx_timer_interrupt();
}

} // extern "C"

namespace
{

constexpr std::uint32_t k_bench_samples = 256U;
constexpr std::uint8_t k_safe_isr_prio = 6U;

std::uint32_t g_passed = 0U;
std::uint32_t g_failed = 0U;

std::uint32_t cycles_to_ns(std::uint32_t cycles) noexcept
{
    return static_cast<std::uint32_t>(
        (static_cast<std::uint64_t>(cycles) * 1'000'000'000ULL) / fk407::k_sysclk_hz);
}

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
    fk407::uart_printf("CASE: %-40s %s\n", name, ok ? "PASS" : "FAIL");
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
    fk407::uart_printf(
        "BENCH: %-36s P50=%lu cyc (%lu ns) | P95=%lu (%lu ns) | P99=%lu (%lu ns) | "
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

// Static ThreadX objects (zero heap).
TX_THREAD g_exec_thread;
alignas(8) std::uint8_t g_exec_stack[4096];

TX_THREAD g_prod_thread;
alignas(8) std::uint8_t g_prod_stack[2048];

TX_SEMAPHORE g_prod_start_sem;
TX_SEMAPHORE g_prod_done_sem;
TX_EVENT_FLAGS_GROUP g_native_flags;

// Static Aeolus executor & storage.
aeolus::static_storage<8U, 32U, 16U> g_storage;
aeolus::threadx::thread_adapter g_adapter;
aeolus::executor g_exec;

std::uint32_t g_samples[k_bench_samples];
volatile std::uint32_t g_sample_idx = 0U;
volatile std::uint32_t g_isr_t0 = 0U;
volatile std::uint32_t g_task_t0 = 0U;

enum class isr_mode : std::uint8_t
{
    none = 0U,
    aeolus_tim2_bench = 1U,
    native_tim2_bench = 2U,
    aeolus_dma_qual = 3U,
};

volatile isr_mode g_isr_mode = isr_mode::none;
aeolus::source_id g_tim2_src{};
aeolus::source_id g_dma_src_id{};
aeolus::source_id g_task_src{};

volatile std::uint32_t g_tim2_cb_count = 0U;
volatile std::uint32_t g_dma_cb_count = 0U;
volatile std::uint32_t g_task_cb_count = 0U;
volatile std::uint32_t g_work_cb_count = 0U;
volatile std::uint32_t g_work_sum = 0U;

alignas(4) std::uint32_t g_dma_src[64];
alignas(4) std::uint32_t g_dma_dst[64];

enum class prod_cmd : std::uint8_t
{
    none = 0U,
    aeolus_task_bench = 1U,
    native_task_bench = 2U,
    concurrent_burst = 3U,
};

volatile prod_cmd g_prod_cmd = prod_cmd::none;
volatile std::uint32_t g_prod_accepted = 0U;
volatile std::uint32_t g_prod_rejected = 0U;

void work_fn(aeolus::work_id /*id*/, void* ctx) noexcept
{
    const auto val = reinterpret_cast<std::uintptr_t>(ctx);
    g_work_sum = g_work_sum + static_cast<std::uint32_t>(val);
    g_work_cb_count = g_work_cb_count + 1U;
}

void producer_entry(ULONG /*arg*/)
{
    for (;;)
    {
        tx_semaphore_get(&g_prod_start_sem, TX_WAIT_FOREVER);
        const prod_cmd cmd = g_prod_cmd;

        if (cmd == prod_cmd::aeolus_task_bench)
        {
            for (std::uint32_t i = 0U; i < k_bench_samples; ++i)
            {
                tx_thread_sleep(1U);
                g_task_t0 = fk407::dwt_cycles();
                (void)g_exec.notify(g_task_src);
            }
        }
        else if (cmd == prod_cmd::native_task_bench)
        {
            for (std::uint32_t i = 0U; i < k_bench_samples; ++i)
            {
                tx_thread_sleep(1U);
                g_task_t0 = fk407::dwt_cycles();
                tx_event_flags_set(&g_native_flags, 0x1UL, TX_OR);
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
                    tx_thread_sleep(1U);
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

        tx_semaphore_put(&g_prod_done_sem);
    }
}

void exec_entry(ULONG /*arg*/)
{
    fk407::uart_puts("\r\n=== AEOLUS FK407 PHYSICAL SILICON THREADX QUALIFICATION ===\r\n");
    fk407::uart_printf(
        "INFO: version=%s kernel=Eclipse_ThreadX_CM4 sysclk=%luHz tick=%luHz static_only=1\n",
        aeolus::k_version_string,
        static_cast<unsigned long>(fk407::k_sysclk_hz),
        static_cast<unsigned long>(TX_TIMER_TICKS_PER_SECOND));

    // Case 1: Init production aeolus::threadx::thread_adapter & executor
    bool c1 = (g_adapter.init(1'000'000ULL) == aeolus::status::ok); // 1 ms per tick
    aeolus::executor_config cfg{};
    cfg.max_sources = 8U;
    cfg.max_work_items = 32U;
    cfg.max_timers = 16U;
    cfg.sync = g_adapter.sync();
    cfg.clock = g_adapter.clock();
    cfg.wait = g_adapter.wait();
    c1 = c1 && (g_exec.init(cfg, g_storage) == aeolus::status::ok);
    report_case("01_threadx_adapter_init", c1);

    // Case 2: Thread->Thread wakeup latency (Aeolus vs Native tx_event_flags)
    g_task_cb_count = 0U;
    g_sample_idx = 0U;
    auto reg_task_res = g_exec.register_source(
        [](aeolus::source_id /*id*/, aeolus::event_mask /*ev*/, void* /*ctx*/) noexcept {
            const std::uint32_t dt = fk407::dwt_cycles() - g_task_t0;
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
        g_prod_cmd = prod_cmd::aeolus_task_bench;
        tx_semaphore_put(&g_prod_start_sem);
        const auto run_st = g_exec.run();
        tx_semaphore_get(&g_prod_done_sem, TX_WAIT_FOREVER);
        c2 = (run_st == aeolus::status::ok) && (g_sample_idx == k_bench_samples);
        if (c2)
        {
            report_bench("aeolus thread->thread notify+cb", compute_stats(g_samples, k_bench_samples));
        }
        c2 = c2 && (g_exec.reset_stop() == aeolus::status::ok);
        c2 = c2 && (g_exec.unregister_source(g_task_src) == aeolus::status::ok);
    }

    // Native ThreadX event flags baseline
    g_prod_cmd = prod_cmd::native_task_bench;
    tx_semaphore_put(&g_prod_start_sem);
    for (std::uint32_t i = 0U; i < k_bench_samples; ++i)
    {
        ULONG actual = 0UL;
        tx_event_flags_get(&g_native_flags, 0x1UL, TX_OR_CLEAR, &actual, TX_WAIT_FOREVER);
        g_samples[i] = fk407::dwt_cycles() - g_task_t0;
    }
    tx_semaphore_get(&g_prod_done_sem, TX_WAIT_FOREVER);
    report_bench("baseline ThreadX event_flags", compute_stats(g_samples, k_bench_samples));
    report_case("02_thread_wakeup_vs_native", c2);

    // Case 3: Hardware TIM2 ISR -> Thread wakeup (Aeolus vs Native)
    g_tim2_cb_count = 0U;
    g_sample_idx = 0U;
    auto reg_tim2_res = g_exec.register_source(
        [](aeolus::source_id /*id*/, aeolus::event_mask /*ev*/, void* /*ctx*/) noexcept {
            const std::uint32_t dt = fk407::dwt_cycles() - g_isr_t0;
            if (g_sample_idx < k_bench_samples)
            {
                g_samples[g_sample_idx] = dt;
                g_sample_idx = g_sample_idx + 1U;
            }
            g_tim2_cb_count = g_tim2_cb_count + 1U;
            if (g_tim2_cb_count >= k_bench_samples)
            {
                fk407::tim2_stop();
                (void)g_exec.stop();
            }
        },
        nullptr);
    bool c3 = reg_tim2_res.ok();
    if (c3)
    {
        g_tim2_src = reg_tim2_res.value();
        g_isr_mode = isr_mode::aeolus_tim2_bench;
        fk407::tim2_init_us(500U, k_safe_isr_prio);
        const auto run_st = g_exec.run();
        fk407::tim2_stop();
        g_isr_mode = isr_mode::none;
        c3 = (run_st == aeolus::status::ok) && (g_sample_idx == k_bench_samples);
        if (c3)
        {
            report_bench("aeolus TIM2 ISR->thread cb", compute_stats(g_samples, k_bench_samples));
        }
        c3 = c3 && (g_exec.reset_stop() == aeolus::status::ok);
        c3 = c3 && (g_exec.unregister_source(g_tim2_src) == aeolus::status::ok);
    }

    // Native ThreadX TIM2 ISR -> tx_event_flags_set baseline
    g_isr_mode = isr_mode::native_tim2_bench;
    fk407::tim2_init_us(500U, k_safe_isr_prio);
    for (std::uint32_t i = 0U; i < k_bench_samples; ++i)
    {
        ULONG actual = 0UL;
        tx_event_flags_get(&g_native_flags, 0x1UL, TX_OR_CLEAR, &actual, TX_WAIT_FOREVER);
        g_samples[i] = fk407::dwt_cycles() - g_isr_t0;
    }
    fk407::tim2_stop();
    g_isr_mode = isr_mode::none;
    report_bench("baseline ThreadX ISR->event_flags", compute_stats(g_samples, k_bench_samples));
    report_case("03_tim2_isr_wakeup_vs_native", c3);

    // Case 4: Real Hardware DMA2_Stream0 M2M ISR in ThreadX
    for (std::uint32_t i = 0U; i < 64U; ++i)
    {
        g_dma_src[i] = 0x7EAD0000U ^ (i * 0x01010101U);
        g_dma_dst[i] = 0U;
    }
    fk407::dma2_stream0_init(k_safe_isr_prio);
    g_dma_cb_count = 0U;
    auto reg_dma_res = g_exec.register_source(
        [](aeolus::source_id /*id*/, aeolus::event_mask /*ev*/, void* /*ctx*/) noexcept {
            g_dma_cb_count = g_dma_cb_count + 1U;
            if (g_dma_cb_count >= 32U)
            {
                (void)g_exec.stop();
            }
            else
            {
                fk407::dma2_stream0_start_m2m(g_dma_src, g_dma_dst, 64U);
            }
        },
        nullptr);
    bool c4 = reg_dma_res.ok();
    if (c4)
    {
        g_dma_src_id = reg_dma_res.value();
        g_isr_mode = isr_mode::aeolus_dma_qual;
        fk407::dma2_stream0_start_m2m(g_dma_src, g_dma_dst, 64U);
        const auto run_st = g_exec.run();
        g_isr_mode = isr_mode::none;
        bool mem_ok = true;
        for (std::uint32_t i = 0U; i < 64U; ++i)
        {
            if (g_dma_dst[i] != g_dma_src[i])
            {
                mem_ok = false;
                break;
            }
        }
        c4 = (run_st == aeolus::status::ok) && (g_dma_cb_count == 32U) && mem_ok;
        c4 = c4 && (g_exec.reset_stop() == aeolus::status::ok);
        c4 = c4 && (g_exec.unregister_source(g_dma_src_id) == aeolus::status::ok);
    }
    report_case("04_dma2_stream0_isr_in_threadx", c4);

    // Case 5: Concurrent producer burst + backpressure + recovery
    g_work_cb_count = 0U;
    g_work_sum = 0U;
    g_prod_accepted = 0U;
    g_prod_rejected = 0U;
    g_prod_cmd = prod_cmd::concurrent_burst;
    tx_semaphore_put(&g_prod_start_sem);

    aeolus::execution_policy burst_pol{};
    burst_pol.max_operations = 16U;
    while (tx_semaphore_get(&g_prod_done_sem, TX_NO_WAIT) != TX_SUCCESS)
    {
        (void)g_exec.poll(burst_pol);
        tx_thread_sleep(1U);
    }
    while (g_exec.poll_one().operations_executed > 0U)
    {
    }
    const std::uint32_t expected_sum = (400U * 401U) / 2U;
    bool c5 = (g_prod_accepted == 400U) && (g_work_cb_count == 400U) && (g_work_sum == expected_sum);
    fk407::uart_printf(
        "INFO: burst accepted=%lu backpressure_retries=%lu executed=%lu sum=%lu\n",
        static_cast<unsigned long>(g_prod_accepted),
        static_cast<unsigned long>(g_prod_rejected),
        static_cast<unsigned long>(g_work_cb_count),
        static_cast<unsigned long>(g_work_sum));
    report_case("05_concurrent_producer_backpressure", c5);

    // Case 6: ThreadX-clock periodic & one-shot timers + cancellation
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

    bool c6 = t_per.ok() && t_one.ok() && t_can.ok();
    if (c6)
    {
        c6 = (g_exec.cancel_timer(t_can.value()) == aeolus::status::ok);
        c6 = c6 && (g_exec.run() == aeolus::status::ok);
        c6 = c6 && (tctx.periodic_fires == 10U) && (tctx.oneshot_fires == 1U) &&
             (tctx.cancelled_fires == 0U);
        (void)g_exec.cancel_timer(t_per.value());
        c6 = c6 && (g_exec.reset_stop() == aeolus::status::ok);
    }
    report_case("06_threadx_timers_and_cancel", c6);

    // Case 7: Clean deinit & ThreadX stack high-water marks
    bool c7 = (g_exec.deinit() == aeolus::status::ok);
    g_adapter.deinit();
    report_case("07_clean_deinit_quiescence", c7);

    // ThreadX fills stacks with 0xEF; measure actual peak usage.
    auto measure_tx_stack = [](const std::uint8_t* base, std::size_t size) -> std::size_t {
        std::size_t free_bytes = 0U;
        while (free_bytes < size && base[free_bytes] == 0xEFU)
        {
            ++free_bytes;
        }
        return size - free_bytes;
    };
    fk407::uart_printf(
        "INFO: exec_stack_used=%lu/%luB prod_stack_used=%lu/%luB msp_used=%lu/%luB\n",
        static_cast<unsigned long>(measure_tx_stack(g_exec_stack, sizeof(g_exec_stack))),
        static_cast<unsigned long>(sizeof(g_exec_stack)),
        static_cast<unsigned long>(measure_tx_stack(g_prod_stack, sizeof(g_prod_stack))),
        static_cast<unsigned long>(sizeof(g_prod_stack)),
        static_cast<unsigned long>(fk407::stack_high_water_bytes()),
        static_cast<unsigned long>(fk407::stack_total_bytes()));

    fk407::uart_printf("AEOLUS_HW_SUMMARY: passed=%lu failed=%lu -> %s\n",
                       static_cast<unsigned long>(g_passed),
                       static_cast<unsigned long>(g_failed),
                       (g_failed == 0U) ? "PASS" : "FAIL");

    for (;;)
    {
        tx_thread_sleep(1000U);
    }
}

} // namespace

extern "C" void TIM2_IRQHandler() noexcept
{
    _tx_thread_context_save();
    fk407::tim2_clear_uif();
    g_isr_t0 = fk407::dwt_cycles();
    if (g_isr_mode == isr_mode::aeolus_tim2_bench)
    {
        (void)g_exec.notify_from_isr(g_tim2_src);
    }
    else if (g_isr_mode == isr_mode::native_tim2_bench)
    {
        tx_event_flags_set(&g_native_flags, 0x1UL, TX_OR);
    }
    _tx_thread_context_restore();
}

extern "C" void DMA2_Stream0_IRQHandler() noexcept
{
    _tx_thread_context_save();
    if (fk407::dma2_stream0_clear_tc())
    {
        if (g_isr_mode == isr_mode::aeolus_dma_qual)
        {
            (void)g_exec.notify_from_isr(g_dma_src_id);
        }
    }
    _tx_thread_context_restore();
}

extern "C" void tx_application_define(void* /*first_unused_memory*/)
{
    char n_start[] = "prod_start";
    char n_done[] = "prod_done";
    char n_flags[] = "native_flags";
    char n_exec[] = "aeolus_exec";
    char n_prod[] = "aeolus_prod";

    tx_semaphore_create(&g_prod_start_sem, n_start, 0UL);
    tx_semaphore_create(&g_prod_done_sem, n_done, 0UL);
    tx_event_flags_create(&g_native_flags, n_flags);

    tx_thread_create(&g_exec_thread, n_exec, exec_entry, 0UL, g_exec_stack, sizeof(g_exec_stack),
                     2U, 2U, TX_NO_TIME_SLICE, TX_AUTO_START);
    tx_thread_create(&g_prod_thread, n_prod, producer_entry, 0UL, g_prod_stack, sizeof(g_prod_stack),
                     4U, 4U, TX_NO_TIME_SLICE, TX_AUTO_START);
}

int main()
{
    (void)fk407::clock_init_168mhz();
    fk407::dwt_init();
    fk407::uart1_init(115200U);

    tx_kernel_enter();

    for (;;)
    {
    }
}
