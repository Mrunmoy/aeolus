// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#pragma once

#include "aeolus/core/clock.hpp"
#include "aeolus/core/executor.hpp"
#include "aeolus/core/status.hpp"
#include "aeolus/core/types.hpp"

#include <cstdint>
#include <mutex>

namespace aeolus::win32_platform
{

struct completion_watch_id
{
    std::uint32_t index = 0U;
    std::uint32_t generation = 0U;

    [[nodiscard]] constexpr bool valid() const noexcept
    {
        return generation != 0U;
    }
};

struct completion_watch_slot
{
    void* native_handle = nullptr;
    source_id source{};
    std::uint32_t generation = 1U;
    bool active = false;
};

template <std::uint32_t MaxWatches>
struct static_iocp_storage
{
    completion_watch_slot slots[MaxWatches > 0U ? MaxWatches : 1U]{};

    [[nodiscard]] completion_watch_slot* data() noexcept
    {
        return slots;
    }

    [[nodiscard]] constexpr std::uint32_t capacity() const noexcept
    {
        return MaxWatches;
    }
};

[[nodiscard]] clock_ops qpc_clock_ops() noexcept;

/// Windows I/O Completion Port (IOCP) adapter for `aeolus::executor`.
///
/// Explicitly models IOCP completion keys and native overlapped handles rather than
/// pretending Windows handles behave like POSIX file descriptors.
class iocp_reactor
{
public:
    iocp_reactor() noexcept = default;
    ~iocp_reactor() noexcept;

    iocp_reactor(const iocp_reactor&) = delete;
    iocp_reactor& operator=(const iocp_reactor&) = delete;

    [[nodiscard]] status init(executor& exec, completion_watch_slot* slots,
                              std::uint32_t max_watches) noexcept;

    template <std::uint32_t MaxWatches>
    [[nodiscard]] status init(executor& exec, static_iocp_storage<MaxWatches>& storage) noexcept
    {
        return init(exec, storage.data(), storage.capacity());
    }

    status deinit() noexcept;
    [[nodiscard]] wait_ops ops() noexcept;

    /// Associate a Win32 overlapped I/O HANDLE with this IOCP and bind it to an executor source.
    [[nodiscard]] result<completion_watch_id> associate_handle(void* native_handle,
                                                               source_callback callback,
                                                               void* context = nullptr) noexcept;

    /// Post an explicit completion notification for an associated watch (safe from any thread).
    [[nodiscard]] status post_completion(completion_watch_id id, event_mask events) noexcept;

    /// Detach a watch slot (generation bump prevents stale completion packet delivery).
    [[nodiscard]] status unwatch(completion_watch_id id) noexcept;

private:
    static status wait_until_bridge(void* ctx, timestamp_ns deadline_ns,
                                    bool has_deadline) noexcept;
    static void wake_bridge(void* ctx) noexcept;

    executor* m_exec = nullptr;
    completion_watch_slot* m_slots = nullptr;
    std::uint32_t m_max_watches = 0U;
    void* m_iocp = nullptr;
    mutable std::mutex m_mutex;
    bool m_initialized = false;
};

} // namespace aeolus::win32_platform
