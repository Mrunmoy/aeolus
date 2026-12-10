// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#pragma once

#include <cstdint>

namespace aeolus
{

/// Platform-provided critical-section operations for protecting shared executor state
/// between the owner context, concurrent producers, and interrupt handlers.
///
/// Implementations must NOT substitute blocking mutexes into ISR paths.
/// On Cortex-M0/M0+, provide a PRIMASK save/restore implementation rather than assuming
/// lock-free C++ atomics.
struct sync_ops
{
    /// Enter critical section from normal (task/thread) context; returns saved state.
    std::uintptr_t (*enter_critical)(void* context) noexcept = nullptr;
    /// Exit critical section from normal context, restoring `saved_state`.
    void (*exit_critical)(void* context, std::uintptr_t saved_state) noexcept = nullptr;
    /// Enter critical section from ISR context (optional; if nullptr, *_from_isr APIs
    /// return status::unsupported unless isr_safe is explicitly configured).
    std::uintptr_t (*enter_critical_from_isr)(void* context) noexcept = nullptr;
    /// Exit critical section from ISR context.
    void (*exit_critical_from_isr)(void* context, std::uintptr_t saved_state) noexcept = nullptr;
    void* context = nullptr;

    [[nodiscard]] constexpr bool valid() const noexcept
    {
        return (enter_critical != nullptr) && (exit_critical != nullptr);
    }

    [[nodiscard]] constexpr bool isr_supported() const noexcept
    {
        return (enter_critical_from_isr != nullptr) && (exit_critical_from_isr != nullptr);
    }
};

namespace detail
{
inline std::uintptr_t null_enter(void* /*context*/) noexcept
{
    return 0U;
}

inline void null_exit(void* /*context*/, std::uintptr_t /*saved_state*/) noexcept
{
}
} // namespace detail

/// No-op critical section for strictly single-context bare-metal superloops or deterministic
/// single-threaded simulations without ISR contention.
[[nodiscard]] inline constexpr sync_ops null_sync_ops() noexcept
{
    return sync_ops{
        &detail::null_enter,
        &detail::null_exit,
        nullptr,
        nullptr,
        nullptr
    };
}

/// Single-context sync_ops that also permits simulated ISR entry in deterministic host tests.
[[nodiscard]] inline constexpr sync_ops simulated_isr_sync_ops() noexcept
{
    return sync_ops{
        &detail::null_enter,
        &detail::null_exit,
        &detail::null_enter,
        &detail::null_exit,
        nullptr
    };
}

} // namespace aeolus
