// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#pragma once

#include "aeolus/core/clock.hpp"
#include "aeolus/core/critical_section.hpp"

#include <cstdint>

namespace aeolus::baremetal
{

#if defined(__ARM_ARCH_6M__) || defined(__ARM_ARCH_7M__) || defined(__ARM_ARCH_7EM__) ||           \
    defined(__ARM_ARCH_8M_BASE__) || defined(__ARM_ARCH_8M_MAIN__)

inline std::uintptr_t cortex_m_enter_critical(void* /*ctx*/) noexcept
{
    std::uint32_t primask = 0U;
    __asm__ volatile("mrs %0, primask\n\tcpsid i" : "=r"(primask) : : "memory");
    return static_cast<std::uintptr_t>(primask);
}

inline void cortex_m_exit_critical(void* /*ctx*/, std::uintptr_t saved_state) noexcept
{
    const auto primask = static_cast<std::uint32_t>(saved_state);
    __asm__ volatile("msr primask, %0" : : "r"(primask) : "memory");
}

inline status cortex_m_wfi_wait(void* /*ctx*/, timestamp_ns /*deadline_ns*/,
                                bool /*has_deadline*/) noexcept
{
    // Pair WFE with SEV so an ISR firing after critical-section exit latches the Event Register.
    __asm__ volatile("dsb\n\twfe" : : : "memory");
    return status::ok;
}

inline void cortex_m_sev_wake(void* /*ctx*/) noexcept
{
    __asm__ volatile("dsb\n\tsev" : : : "memory");
}

/// Cortex-M0/M0+/M3/M4/M7 PRIMASK-based critical section (task and ISR safe, zero libatomic).
[[nodiscard]] inline constexpr sync_ops cortex_m_sync_ops() noexcept
{
    return sync_ops{&cortex_m_enter_critical, &cortex_m_exit_critical, &cortex_m_enter_critical,
                    &cortex_m_exit_critical, nullptr};
}

/// Cortex-M WFI/SEV low-power wait/wake contract.
[[nodiscard]] inline constexpr wait_ops cortex_m_wfi_wait_ops() noexcept
{
    return wait_ops{&cortex_m_wfi_wait, &cortex_m_sev_wake, &cortex_m_sev_wake, nullptr};
}

#elif defined(__ARM_ARCH_7A__) || defined(__ARM_ARCH_7R__)

inline std::uintptr_t cortex_a_enter_critical(void* /*ctx*/) noexcept
{
    std::uint32_t cpsr = 0U;
    __asm__ volatile("mrs %0, cpsr\n\tcpsid i" : "=r"(cpsr) : : "memory");
    return static_cast<std::uintptr_t>(cpsr);
}

inline void cortex_a_exit_critical(void* /*ctx*/, std::uintptr_t saved_state) noexcept
{
    const auto cpsr = static_cast<std::uint32_t>(saved_state);
    __asm__ volatile("msr cpsr_c, %0" : : "r"(cpsr) : "memory");
}

inline status cortex_a_wfi_wait(void* /*ctx*/, timestamp_ns /*deadline_ns*/,
                                bool /*has_deadline*/) noexcept
{
    // Pair WFE with SEV so an IRQ firing after critical-section exit latches the Event Register.
    __asm__ volatile("dsb\n\twfe" : : : "memory");
    return status::ok;
}

inline void cortex_a_sev_wake(void* /*ctx*/) noexcept
{
    __asm__ volatile("dsb\n\tsev" : : : "memory");
}

/// Cortex-A9 CPSR IRQ-mask critical section (privileged task and ISR safe).
[[nodiscard]] inline constexpr sync_ops cortex_a_sync_ops() noexcept
{
    return sync_ops{&cortex_a_enter_critical, &cortex_a_exit_critical, &cortex_a_enter_critical,
                    &cortex_a_exit_critical, nullptr};
}

[[nodiscard]] inline constexpr wait_ops cortex_a_wfi_wait_ops() noexcept
{
    return wait_ops{&cortex_a_wfi_wait, &cortex_a_sev_wake, &cortex_a_sev_wake, nullptr};
}

#endif

/// Monotonic tick-counter clock helper for bare-metal targets (e.g. SysTick or hardware timer).
struct tick_clock_source
{
    volatile std::uint64_t* tick_counter = nullptr;
    duration_ns ns_per_tick = 1'000'000U; // Default 1 ms tick

    static timestamp_ns read_now(void* ctx) noexcept
    {
        const auto* self = static_cast<const tick_clock_source*>(ctx);
        if (self->tick_counter == nullptr)
        {
            return 0U;
        }
        return (*self->tick_counter) * self->ns_per_tick;
    }

    [[nodiscard]] clock_ops ops() noexcept
    {
        return clock_ops{&read_now, this};
    }
};

} // namespace aeolus::baremetal
