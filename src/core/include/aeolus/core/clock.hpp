// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#pragma once

#include "aeolus/core/status.hpp"
#include "aeolus/core/types.hpp"

namespace aeolus
{

/// Injected monotonic clock contract.
/// Aeolus does not own hardware clock drivers, wall-clock time, or RTC synchronisation.
struct clock_ops
{
    timestamp_ns (*now_ns)(void* context) noexcept = nullptr;
    void* context = nullptr;

    [[nodiscard]] constexpr bool valid() const noexcept
    {
        return now_ns != nullptr;
    }
};

/// Injected platform wait/wakeup mechanism contract.
/// Used by `run_once()` and `run()` when no work is immediately ready.
struct wait_ops
{
    /// Block until woken or until `deadline_ns` is reached (if `has_deadline` is true).
    /// Returns status::ok when woken or deadline reached, or status::platform_error on failure.
    status (*wait_until)(void* context, timestamp_ns deadline_ns,
                         bool has_deadline) noexcept = nullptr;
    /// Wake a sleeping executor from task/thread context.
    void (*wake)(void* context) noexcept = nullptr;
    /// Wake a sleeping executor from ISR context (optional; nullptr if unsupported).
    void (*wake_from_isr)(void* context) noexcept = nullptr;
    void* context = nullptr;

    [[nodiscard]] constexpr bool valid() const noexcept
    {
        return (wait_until != nullptr) && (wake != nullptr);
    }

    [[nodiscard]] constexpr bool isr_wake_supported() const noexcept
    {
        return wake_from_isr != nullptr;
    }
};

/// Deterministic virtual monotonic clock for host simulation, unit tests, and rollover testing.
class virtual_clock
{
public:
    constexpr explicit virtual_clock(timestamp_ns initial_ns = 0U) noexcept
        : m_now_ns(initial_ns)
    {
    }

    [[nodiscard]] constexpr timestamp_ns now() const noexcept
    {
        return m_now_ns;
    }

    constexpr void set(timestamp_ns new_ns) noexcept
    {
        m_now_ns = new_ns;
    }

    constexpr void advance(duration_ns delta_ns) noexcept
    {
        m_now_ns += delta_ns;
    }

    [[nodiscard]] clock_ops ops() noexcept
    {
        return clock_ops{&virtual_clock::read_now, this};
    }

private:
    static timestamp_ns read_now(void* ctx) noexcept
    {
        return static_cast<const virtual_clock*>(ctx)->m_now_ns;
    }

    timestamp_ns m_now_ns;
};

} // namespace aeolus
