// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#pragma once

#include "aeolus/core/clock.hpp"
#include "aeolus/core/executor.hpp"
#include "aeolus/core/status.hpp"
#include "aeolus/core/types.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>

namespace aeolus::linux_platform
{

struct fd_watch_id
{
    std::uint32_t index = 0U;
    std::uint32_t generation = 0U;

    [[nodiscard]] constexpr bool valid() const noexcept
    {
        return generation != 0U;
    }

    [[nodiscard]] constexpr bool operator==(const fd_watch_id& other) const noexcept = default;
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
struct static_epoll_storage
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

/// Monotonic CLOCK_MONOTONIC adapter (nanoseconds).
[[nodiscard]] clock_ops monotonic_clock_ops() noexcept;

/// Linux epoll + eventfd readiness and wakeup adapter for `aeolus::executor`.
///
/// Does not duplicate the execution engine: provides native fd readiness monitoring and
/// `wait_ops` (sleeping in `epoll_wait` with timeout derived from `executor::next_deadline()`).
class epoll_reactor
{
public:
    epoll_reactor() noexcept = default;
    ~epoll_reactor() noexcept;

    epoll_reactor(const epoll_reactor&) = delete;
    epoll_reactor& operator=(const epoll_reactor&) = delete;

    [[nodiscard]] status init(executor& exec, fd_watch_slot* slots,
                              std::uint32_t max_watches) noexcept;

    template <std::uint32_t MaxWatches>
    [[nodiscard]] status init(executor& exec, static_epoll_storage<MaxWatches>& storage) noexcept
    {
        return init(exec, storage.data(), storage.capacity());
    }

    status deinit() noexcept;

    [[nodiscard]] bool initialized() const noexcept;

    /// Wait operations to pass to `executor_config::wait` so `executor::run()` / `run_once()`
    /// sleep efficiently in `epoll_wait` and wake on `eventfd` or native fd readiness.
    [[nodiscard]] wait_ops ops() noexcept;

    /// Register a file descriptor for readiness notifications.
    [[nodiscard]] result<fd_watch_id> watch_fd(int fd, event_mask interest,
                                               source_callback callback,
                                               void* context = nullptr) noexcept;

    /// Update interest mask on an active fd watch.
    [[nodiscard]] status modify_fd(fd_watch_id id, event_mask interest) noexcept;

    /// Remove an active fd watch (safe to invoke from inside its own callback).
    [[nodiscard]] status unwatch_fd(fd_watch_id id) noexcept;

    /// Non-blocking poll of epoll readiness (timeout = 0), translating ready fds into
    /// coalesced notifications on the bound `aeolus::executor`.
    [[nodiscard]] status poll_ready_fds() noexcept;

    /// Native epoll descriptor (-1 when uninitialized).
    [[nodiscard]] int native_epoll_fd() const noexcept;

    /// Native eventfd wakeup descriptor (-1 when uninitialized).
    [[nodiscard]] int native_wakeup_fd() const noexcept;

    /// Current health of the eventfd wakeup channel (`status::ok` or `status::platform_error`).
    /// When a non-transient wakeup error occurs (e.g. EBADF/EIO), subsequent waits immediately
    /// return `status::platform_error` instead of blocking with a broken wakeup channel.
    [[nodiscard]] status wake_health() const noexcept;

    /// Last errno recorded on a genuine wakeup channel failure (0 if healthy).
    [[nodiscard]] int last_wake_errno() const noexcept;

    /// Total genuine wakeup channel errors observed since `init()`.
    [[nodiscard]] std::uint64_t wake_error_count() const noexcept;

    /// Total wakeup writes coalesced via non-blocking eventfd saturation (EAGAIN/EWOULDBLOCK).
    [[nodiscard]] std::uint64_t wake_coalesced_count() const noexcept;

private:
    static status wait_until_bridge(void* ctx, timestamp_ns deadline_ns,
                                    bool has_deadline) noexcept;
    static void wake_bridge(void* ctx) noexcept;

    status wait_until_internal(timestamp_ns deadline_ns, bool has_deadline,
                               bool nonblocking) noexcept;
    status drain_eventfd() noexcept;
    void record_wake_error(int err) noexcept;

    executor* m_exec = nullptr;
    fd_watch_slot* m_slots = nullptr;
    std::uint32_t m_max_watches = 0U;
    int m_epoll_fd = -1;
    std::atomic<int> m_event_fd{-1};
    std::atomic<bool> m_wake_failed{false};
    std::atomic<int> m_last_wake_errno{0};
    std::atomic<std::uint64_t> m_wake_error_count{0U};
    std::atomic<std::uint64_t> m_wake_coalesced_count{0U};
    mutable std::mutex m_mutex;
    bool m_initialized = false;
};

} // namespace aeolus::linux_platform
