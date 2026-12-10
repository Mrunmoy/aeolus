// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#pragma once

#include "aeolus/core/clock.hpp"
#include "aeolus/core/executor.hpp"
#include "aeolus/core/status.hpp"
#include "aeolus/core/types.hpp"

#include <cstdint>
#include <mutex>

namespace aeolus::macos_platform
{

struct fd_watch_id
{
    std::uint32_t index = 0U;
    std::uint32_t generation = 0U;

    [[nodiscard]] constexpr bool valid() const noexcept
    {
        return generation != 0U;
    }
};

struct fd_watch_slot
{
    int fd = -1;
    source_id source{};
    event_mask interest = events::k_none;
    std::uint32_t generation = 1U;
    bool active = false;
};

template <std::uint32_t MaxWatches>
struct static_kqueue_storage
{
    fd_watch_slot slots[MaxWatches > 0U ? MaxWatches : 1U]{};

    [[nodiscard]] fd_watch_slot* data() noexcept
    {
        return slots;
    }

    [[nodiscard]] constexpr std::uint32_t capacity() const noexcept
    {
        return MaxWatches;
    }
};

[[nodiscard]] clock_ops monotonic_clock_ops() noexcept;

/// macOS kqueue + EVFILT_USER readiness and wakeup adapter for `aeolus::executor`.
class kqueue_reactor
{
public:
    kqueue_reactor() noexcept = default;
    ~kqueue_reactor() noexcept;

    kqueue_reactor(const kqueue_reactor&) = delete;
    kqueue_reactor& operator=(const kqueue_reactor&) = delete;

    [[nodiscard]] status init(executor& exec,
                              fd_watch_slot* slots,
                              std::uint32_t max_watches) noexcept;

    template <std::uint32_t MaxWatches>
    [[nodiscard]] status init(executor& exec, static_kqueue_storage<MaxWatches>& storage) noexcept
    {
        return init(exec, storage.data(), storage.capacity());
    }

    status deinit() noexcept;

    [[nodiscard]] wait_ops ops() noexcept;

    [[nodiscard]] result<fd_watch_id> watch_fd(int fd,
                                               event_mask interest,
                                               source_callback callback,
                                               void* context = nullptr) noexcept;
    [[nodiscard]] status unwatch_fd(fd_watch_id id) noexcept;

private:
    static status wait_until_bridge(void* ctx, timestamp_ns deadline_ns, bool has_deadline) noexcept;
    static void wake_bridge(void* ctx) noexcept;

    executor* m_exec = nullptr;
    fd_watch_slot* m_slots = nullptr;
    std::uint32_t m_max_watches = 0U;
    int m_kq_fd = -1;
    mutable std::mutex m_mutex;
    bool m_initialized = false;
};

} // namespace aeolus::macos_platform
