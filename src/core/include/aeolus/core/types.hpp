// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#pragma once

#include "aeolus/core/status.hpp"

#include <cstddef>
#include <cstdint>

namespace aeolus
{

inline constexpr std::uint32_t k_version_major = 0;
inline constexpr std::uint32_t k_version_minor = 1;
inline constexpr std::uint32_t k_version_patch = 0;
inline constexpr const char* k_version_string = "0.1.0";

using timestamp_ns = std::uint64_t;
using duration_ns = std::uint64_t;
using event_mask = std::uint32_t;

namespace events
{
inline constexpr event_mask k_none = 0U;
inline constexpr event_mask k_readable = 1U << 0U;
inline constexpr event_mask k_writable = 1U << 1U;
inline constexpr event_mask k_error = 1U << 2U;
inline constexpr event_mask k_hangup = 1U << 3U;
inline constexpr event_mask k_ready = 1U << 4U;
inline constexpr event_mask k_user_0 = 1U << 8U;
inline constexpr event_mask k_user_1 = 1U << 9U;
inline constexpr event_mask k_user_2 = 1U << 10U;
inline constexpr event_mask k_user_3 = 1U << 11U;
inline constexpr event_mask k_user_4 = 1U << 12U;
inline constexpr event_mask k_user_5 = 1U << 13U;
inline constexpr event_mask k_user_6 = 1U << 14U;
inline constexpr event_mask k_user_7 = 1U << 15U;
} // namespace events

/// Rollover-safe modular comparison: returns true if `now` is at or past `deadline`
/// in 64-bit monotonic nanosecond space (valid for spans up to ~292 years).
[[nodiscard]] constexpr bool deadline_reached(timestamp_ns now, timestamp_ns deadline) noexcept
{
    return static_cast<std::int64_t>(now - deadline) >= 0;
}

/// Rollover-safe modular ordering: returns true if `lhs` is strictly earlier than `rhs`.
[[nodiscard]] constexpr bool deadline_before(timestamp_ns lhs, timestamp_ns rhs) noexcept
{
    return static_cast<std::int64_t>(lhs - rhs) < 0;
}

/// Advance a generation counter, skipping 0 so generation 0 always denotes an invalid handle.
[[nodiscard]] constexpr std::uint32_t next_generation(std::uint32_t current) noexcept
{
    const std::uint32_t next = current + 1U;
    return (next == 0U) ? 1U : next;
}

struct source_id
{
    std::uint32_t index = 0U;
    std::uint32_t generation = 0U;

    [[nodiscard]] constexpr bool valid() const noexcept
    {
        return generation != 0U;
    }

    [[nodiscard]] constexpr bool operator==(const source_id& other) const noexcept = default;
};

struct timer_id
{
    std::uint32_t index = 0U;
    std::uint32_t generation = 0U;

    [[nodiscard]] constexpr bool valid() const noexcept
    {
        return generation != 0U;
    }

    [[nodiscard]] constexpr bool operator==(const timer_id& other) const noexcept = default;
};

struct work_id
{
    std::uint32_t index = 0U;
    std::uint32_t generation = 0U;

    [[nodiscard]] constexpr bool valid() const noexcept
    {
        return generation != 0U;
    }

    [[nodiscard]] constexpr bool operator==(const work_id& other) const noexcept = default;
};

struct timer_event
{
    timer_id id{};
    timestamp_ns scheduled_ns = 0U;
    timestamp_ns actual_ns = 0U;
    std::uint64_t missed_periods = 0U;
};

using source_callback = void (*)(source_id id, event_mask events, void* context) noexcept;
using work_callback = void (*)(work_id id, void* context) noexcept;
using work_cancel_callback = void (*)(work_id id, void* context) noexcept;
using timer_callback = void (*)(const timer_event& event, void* context) noexcept;

struct work_item
{
    work_callback execute = nullptr;
    work_cancel_callback on_cancel = nullptr;
    void* context = nullptr;
};

enum class timer_policy : std::uint8_t
{
    one_shot = 0,
    periodic_skip,
    periodic_catch_up
};

enum class shutdown_mode : std::uint8_t
{
    drain = 0,
    cancel
};

struct execution_policy
{
    /// Maximum operations to execute in a single poll/run_once pass (0 = unlimited).
    std::uint32_t max_operations = 0U;
    /// Optional cooperative time budget in nanoseconds (0 = unlimited).
    /// Checked between callbacks; Aeolus never preempts a running callback.
    duration_ns max_duration_ns = 0U;

    [[nodiscard]] static constexpr execution_policy unbounded() noexcept
    {
        return execution_policy{0U, 0U};
    }

    [[nodiscard]] static constexpr execution_policy bounded(std::uint32_t max_ops,
                                                            duration_ns max_dur_ns = 0U) noexcept
    {
        return execution_policy{max_ops, max_dur_ns};
    }
};

struct poll_result
{
    status code = status::ok;
    std::uint32_t operations_executed = 0U;
    bool more_work_pending = false;
};

struct executor_stats
{
    std::uint64_t direct_dispatches = 0U;
    std::uint64_t notifications_posted = 0U;
    std::uint64_t notifications_coalesced = 0U;
    std::uint64_t notifications_dispatched = 0U;
    std::uint64_t accepted_work = 0U;
    std::uint64_t executed_work = 0U;
    std::uint64_t cancelled_work = 0U;
    std::uint64_t rejected_work = 0U;
    std::uint64_t timers_fired = 0U;
    std::uint64_t timers_missed_periods = 0U;
    std::uint64_t wakeups_issued = 0U;
    std::uint64_t wakeups_elided = 0U;
    std::uint64_t poll_cycles = 0U;
    std::uint32_t current_sources = 0U;
    std::uint32_t current_pending_work = 0U;
    std::uint32_t current_timers = 0U;
};

} // namespace aeolus
