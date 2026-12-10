// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Bare-metal ARM Cortex-M firmware exercising Aeolus under QEMU (mps2-an385):
// - Real SysTick hardware timer interrupt calling notify_from_isr()
// - Real PendSV software-triggered interrupt calling post_from_isr()
// - Multiple registered sources, periodic timer, bounded execution, shutdown + reinit
// - Static storage, zero heap, zero exceptions, zero RTTI

#include "aeolus/aeolus.hpp"
#include "aeolus/platforms/baremetal.hpp"

#include <cstdint>

namespace
{

// ARMv7-M System Control Space registers (SysTick + ICSR for PendSV trigger).
constexpr std::uintptr_t k_systick_csr = 0xE000E010U;
constexpr std::uintptr_t k_systick_rvr = 0xE000E014U;
constexpr std::uintptr_t k_systick_cvr = 0xE000E018U;
constexpr std::uintptr_t k_scb_icsr = 0xE000ED04U;
constexpr std::uint32_t k_icsr_pendsvset = 1U << 28U;

inline void mmio_write32(std::uintptr_t addr, std::uint32_t val) noexcept
{
    *reinterpret_cast<volatile std::uint32_t*>(addr) = val;
}

// ARM semihosting helpers (SYS_WRITE0 = 0x04, SYS_EXIT = 0x18).
void semihost_puts(const char* str) noexcept
{
    register std::uint32_t r0 __asm__("r0") = 0x04U;
    register const char* r1 __asm__("r1") = str;
    __asm__ volatile("bkpt 0xAB" : : "r"(r0), "r"(r1) : "memory");
}

[[noreturn]] void semihost_exit(bool success) noexcept
{
    register std::uint32_t r0 __asm__("r0") = 0x18U;
    register std::uint32_t r1 __asm__("r1") = success ? 0x20026U : 0x20023U;
    __asm__ volatile("bkpt 0xAB" : : "r"(r0), "r"(r1) : "memory");
    while (true)
    {
    }
}

aeolus::static_storage<4U, 8U, 4U> g_storage{};
aeolus::executor* g_exec_ptr = nullptr;
volatile std::uint64_t g_ticks = 0U;
aeolus::source_id g_dma_src{};
aeolus::source_id g_aux_src{};

volatile std::uint32_t g_dma_hits = 0U;
volatile std::uint32_t g_aux_hits = 0U;
volatile std::uint32_t g_work_hits = 0U;
volatile std::uint32_t g_timer_hits = 0U;

void on_dma_source(aeolus::source_id, aeolus::event_mask, void*) noexcept
{
    g_dma_hits = g_dma_hits + 1U;
}

void on_aux_source(aeolus::source_id, aeolus::event_mask, void*) noexcept
{
    g_aux_hits = g_aux_hits + 1U;
}

void on_isr_work(aeolus::work_id, void*) noexcept
{
    g_work_hits = g_work_hits + 1U;
}

void on_timer(const aeolus::timer_event&, void*) noexcept
{
    g_timer_hits = g_timer_hits + 1U;
    if ((g_timer_hits >= 4U) && (g_exec_ptr != nullptr))
    {
        // Quiesce the periodic SysTick source before requesting drain-stop.
        mmio_write32(k_systick_csr, 0U);
        [[maybe_unused]] const auto st = g_exec_ptr->stop();
    }
}

} // namespace

extern "C" void SysTick_Handler(void)
{
    g_ticks = g_ticks + 1U;
    if ((g_exec_ptr != nullptr) && g_exec_ptr->initialized())
    {
        [[maybe_unused]] const auto st1 =
            g_exec_ptr->notify_from_isr(g_dma_src, aeolus::events::k_ready);
        if ((g_ticks % 2U) == 0U)
        {
            [[maybe_unused]] const auto st2 =
                g_exec_ptr->notify_from_isr(g_aux_src, aeolus::events::k_user_0);
            // Trigger real PendSV interrupt to exercise post_from_isr from another exception.
            mmio_write32(k_scb_icsr, k_icsr_pendsvset);
        }
    }
}

extern "C" void PendSV_Handler(void)
{
    if ((g_exec_ptr != nullptr) && g_exec_ptr->initialized())
    {
        [[maybe_unused]] const auto w =
            g_exec_ptr->post_from_isr(aeolus::work_item{&on_isr_work, nullptr, nullptr});
    }
}

int main()
{
    semihost_puts("AEOLUS_QEMU_CORTEX_M: starting\n");

    aeolus::executor exec{};
    g_exec_ptr = &exec;
    aeolus::baremetal::tick_clock_source tick_clock{&g_ticks, 1'000'000ULL};

    aeolus::executor_config cfg{};
    cfg.max_sources = 4U;
    cfg.max_work_items = 8U;
    cfg.max_timers = 4U;
    cfg.default_policy = aeolus::execution_policy::bounded(8U, 0U);
    cfg.sync = aeolus::baremetal::cortex_m_sync_ops();
    cfg.clock = tick_clock.ops();
    cfg.wait = aeolus::baremetal::cortex_m_wfi_wait_ops();

    if (exec.init(cfg, g_storage) != aeolus::status::ok)
    {
        semihost_puts("AEOLUS_QEMU_CORTEX_M: FAIL init\n");
        semihost_exit(false);
    }

    auto s1 = exec.register_source(&on_dma_source, nullptr);
    auto s2 = exec.register_source(&on_aux_source, nullptr);
    if (!s1.ok() || !s2.ok())
    {
        semihost_puts("AEOLUS_QEMU_CORTEX_M: FAIL register_source\n");
        semihost_exit(false);
    }
    g_dma_src = s1.value();
    g_aux_src = s2.value();

    auto t1 = exec.register_relative_timer(3'000'000ULL, 3'000'000ULL,
                                           aeolus::timer_policy::periodic_skip, &on_timer, nullptr);
    if (!t1.ok())
    {
        semihost_puts("AEOLUS_QEMU_CORTEX_M: FAIL register_timer\n");
        semihost_exit(false);
    }

    // Configure SysTick (mps2-an385 runs at 25 MHz -> 25000 ticks = 1 ms).
    mmio_write32(k_systick_rvr, 25000U - 1U);
    mmio_write32(k_systick_cvr, 0U);
    mmio_write32(k_systick_csr, 0x07U); // ENABLE | TICKINT | CLKSOURCE

    const aeolus::status run_st = exec.run();

    // Disable SysTick before shutdown/reinit check.
    mmio_write32(k_systick_csr, 0U);
    g_exec_ptr = nullptr;

    const aeolus::executor_stats st = exec.stats();
    const aeolus::status deinit_st = exec.deinit();

    // Verify clean reinitialization on the same static storage.
    const aeolus::status reinit_st = exec.init(cfg, g_storage);
    const aeolus::status deinit2_st = exec.deinit();

    const bool ok = (run_st == aeolus::status::ok) && (deinit_st == aeolus::status::ok) &&
                    (reinit_st == aeolus::status::ok) && (deinit2_st == aeolus::status::ok) &&
                    (g_dma_hits > 0U) && (g_aux_hits > 0U) && (g_work_hits > 0U) &&
                    (g_timer_hits >= 4U) &&
                    (st.accepted_work == st.executed_work + st.cancelled_work);

    if (ok)
    {
        semihost_puts("AEOLUS_QEMU_CORTEX_M: PASS\n");
    }
    else
    {
        semihost_puts("AEOLUS_QEMU_CORTEX_M: FAIL invariants\n");
    }
    semihost_exit(ok);
}
