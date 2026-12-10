// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#pragma once

#include "aeolus/core/clock.hpp"
#include "aeolus/core/critical_section.hpp"
#include "aeolus/core/types.hpp"

#include <cstddef>
#include <cstdint>

namespace aeolus
{

namespace detail
{

struct source_slot
{
    source_callback callback = nullptr;
    void* context = nullptr;
    std::uint32_t generation = 1U;
    event_mask pending_events = events::k_none;
    bool active = false;
};

enum class work_slot_state : std::uint8_t
{
    empty = 0,
    queued,
    cancel_requested
};

struct work_slot
{
    work_callback execute = nullptr;
    work_cancel_callback on_cancel = nullptr;
    void* context = nullptr;
    std::uint32_t generation = 1U;
    work_slot_state state = work_slot_state::empty;
};

struct timer_slot
{
    timer_callback callback = nullptr;
    void* context = nullptr;
    timestamp_ns deadline_ns = 0U;
    duration_ns period_ns = 0U;
    std::uint32_t generation = 1U;
    std::uint32_t heap_pos = 0U;
    timer_policy policy = timer_policy::one_shot;
    bool active = false;
    bool in_heap = false;
};

[[nodiscard]] constexpr std::size_t align_up(std::size_t value, std::size_t alignment) noexcept
{
    if (alignment <= 1U)
    {
        return value;
    }
    const std::size_t mask = alignment - 1U;
    return (value + mask) & ~mask;
}

[[nodiscard]] constexpr std::size_t max_alignment() noexcept
{
    std::size_t a = alignof(source_slot);
    if (alignof(work_slot) > a)
    {
        a = alignof(work_slot);
    }
    if (alignof(timer_slot) > a)
    {
        a = alignof(timer_slot);
    }
    if (alignof(std::uint32_t) > a)
    {
        a = alignof(std::uint32_t);
    }
    return a;
}

[[nodiscard]] constexpr std::size_t compute_storage_bytes(std::uint32_t max_sources,
                                                          std::uint32_t max_work_items,
                                                          std::uint32_t max_timers) noexcept
{
    std::size_t offset = 0U;
    if (max_sources > 0U)
    {
        offset = align_up(offset, alignof(source_slot));
        offset += static_cast<std::size_t>(max_sources) * sizeof(source_slot);
    }
    if (max_work_items > 0U)
    {
        offset = align_up(offset, alignof(work_slot));
        offset += static_cast<std::size_t>(max_work_items) * sizeof(work_slot);
    }
    if (max_timers > 0U)
    {
        offset = align_up(offset, alignof(timer_slot));
        offset += static_cast<std::size_t>(max_timers) * sizeof(timer_slot);
        offset = align_up(offset, alignof(std::uint32_t));
        offset += static_cast<std::size_t>(max_timers) * sizeof(std::uint32_t);
    }
    return (offset == 0U) ? 1U : offset;
}

} // namespace detail

struct storage_layout
{
    std::size_t bytes = 0U;
    std::size_t alignment = 1U;
};

struct executor_config
{
    std::uint32_t max_sources = 16U;
    std::uint32_t max_work_items = 32U;
    std::uint32_t max_timers = 16U;
    execution_policy default_policy = execution_policy::bounded(64U, 0U);
    sync_ops sync = null_sync_ops();
    clock_ops clock{};
    wait_ops wait{};
};

/// Compute exact caller-owned storage requirements for a given executor configuration.
[[nodiscard]] constexpr storage_layout storage_requirements(const executor_config& cfg) noexcept
{
    return storage_layout{
        detail::compute_storage_bytes(cfg.max_sources, cfg.max_work_items, cfg.max_timers),
        detail::max_alignment()
    };
}

/// Compile-time statically sized, properly aligned caller-owned storage for `aeolus::executor`.
template <std::uint32_t MaxSources, std::uint32_t MaxWorkItems, std::uint32_t MaxTimers>
struct static_storage
{
    static constexpr std::size_t k_alignment = detail::max_alignment();
    static constexpr std::size_t k_bytes =
        detail::compute_storage_bytes(MaxSources, MaxWorkItems, MaxTimers);

    alignas(k_alignment) std::byte buffer[k_bytes]{};

    [[nodiscard]] std::byte* data() noexcept
    {
        return buffer;
    }

    [[nodiscard]] constexpr std::size_t size() const noexcept
    {
        return k_bytes;
    }
};

} // namespace aeolus
