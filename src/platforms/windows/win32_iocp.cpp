// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/platforms/win32_iocp.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <limits>

namespace aeolus::win32_platform
{

namespace
{

constexpr ULONG_PTR k_wakeup_key = static_cast<ULONG_PTR>(~static_cast<std::uintptr_t>(0U));
constexpr ULONG k_max_iocp_batch = 32U;

timestamp_ns qpc_now_ns(void* /*ctx*/) noexcept
{
    static LARGE_INTEGER freq = []() noexcept
    {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER counter{};
    QueryPerformanceCounter(&counter);
    if (freq.QuadPart <= 0)
    {
        return 0U;
    }
    const std::uint64_t ticks = static_cast<std::uint64_t>(counter.QuadPart);
    const std::uint64_t f = static_cast<std::uint64_t>(freq.QuadPart);
    const std::uint64_t sec = ticks / f;
    const std::uint64_t rem = ticks % f;
    return (sec * 1'000'000'000ULL) + ((rem * 1'000'000'000ULL) / f);
}

ULONG_PTR pack_key(std::uint32_t index, std::uint32_t generation) noexcept
{
    return static_cast<ULONG_PTR>((static_cast<std::uint64_t>(generation) << 32U) |
                                  static_cast<std::uint64_t>(index));
}

} // namespace

clock_ops qpc_clock_ops() noexcept
{
    return clock_ops{&qpc_now_ns, nullptr};
}

iocp_reactor::~iocp_reactor() noexcept
{
    if (m_initialized)
    {
        [[maybe_unused]] const status st = deinit();
    }
}

status iocp_reactor::init(executor& exec,
                          completion_watch_slot* slots,
                          std::uint32_t max_watches) noexcept
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_initialized)
    {
        return status::already_initialized;
    }
    if ((max_watches > 0U) && (slots == nullptr))
    {
        return status::invalid_argument;
    }

    HANDLE iocp = CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0U, 1U);
    if (iocp == nullptr)
    {
        return status::platform_error;
    }

    for (std::uint32_t i = 0U; i < max_watches; ++i)
    {
        slots[i] = completion_watch_slot{};
    }

    m_exec = &exec;
    m_slots = slots;
    m_max_watches = max_watches;
    m_iocp = iocp;
    m_initialized = true;
    return status::ok;
}

status iocp_reactor::deinit() noexcept
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_initialized)
    {
        return status::not_initialized;
    }
    for (std::uint32_t i = 0U; i < m_max_watches; ++i)
    {
        if (m_slots[i].active)
        {
            if ((m_exec != nullptr) && m_exec->initialized())
            {
                [[maybe_unused]] const status st = m_exec->unregister_source(m_slots[i].source);
            }
            m_slots[i].active = false;
            m_slots[i].native_handle = nullptr;
            m_slots[i].generation = next_generation(m_slots[i].generation);
        }
    }
    if (m_iocp != nullptr)
    {
        CloseHandle(static_cast<HANDLE>(m_iocp));
        m_iocp = nullptr;
    }
    m_exec = nullptr;
    m_slots = nullptr;
    m_max_watches = 0U;
    m_initialized = false;
    return status::ok;
}

wait_ops iocp_reactor::ops() noexcept
{
    return wait_ops{&wait_until_bridge, &wake_bridge, nullptr, this};
}

result<completion_watch_id> iocp_reactor::associate_handle(void* native_handle,
                                                           source_callback callback,
                                                           void* context) noexcept
{
    if (callback == nullptr)
    {
        return status::invalid_argument;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_initialized || (m_exec == nullptr))
    {
        return status::not_initialized;
    }

    for (std::uint32_t i = 0U; i < m_max_watches; ++i)
    {
        if (!m_slots[i].active)
        {
            const auto src_res = m_exec->register_source(callback, context);
            if (!src_res.ok())
            {
                return src_res.error();
            }

            if (native_handle != nullptr)
            {
                HANDLE res = CreateIoCompletionPort(static_cast<HANDLE>(native_handle),
                                                    static_cast<HANDLE>(m_iocp),
                                                    pack_key(i, m_slots[i].generation), 0U);
                if (res == nullptr)
                {
                    [[maybe_unused]] const status ust = m_exec->unregister_source(src_res.value());
                    return status::platform_error;
                }
            }

            m_slots[i].native_handle = native_handle;
            m_slots[i].source = src_res.value();
            m_slots[i].active = true;
            return completion_watch_id{i, m_slots[i].generation};
        }
    }
    return status::capacity_exhausted;
}

status iocp_reactor::post_completion(completion_watch_id id, event_mask events) noexcept
{
    if (!id.valid() || (events == events::k_none))
    {
        return status::invalid_argument;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_initialized || (id.index >= m_max_watches))
    {
        return status::invalid_argument;
    }
    if (!m_slots[id.index].active || (m_slots[id.index].generation != id.generation))
    {
        return status::stale_handle;
    }
    const BOOL ok = PostQueuedCompletionStatus(static_cast<HANDLE>(m_iocp),
                                               static_cast<DWORD>(events),
                                               pack_key(id.index, id.generation), nullptr);
    return (ok != 0) ? status::ok : status::platform_error;
}

status iocp_reactor::unwatch(completion_watch_id id) noexcept
{
    if (!id.valid())
    {
        return status::invalid_argument;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_initialized || (id.index >= m_max_watches))
    {
        return status::invalid_argument;
    }
    completion_watch_slot& slot = m_slots[id.index];
    if (!slot.active || (slot.generation != id.generation))
    {
        return status::stale_handle;
    }
    [[maybe_unused]] const status ust = m_exec->unregister_source(slot.source);
    slot.active = false;
    slot.native_handle = nullptr;
    slot.source = source_id{};
    slot.generation = next_generation(slot.generation);
    return status::ok;
}

status iocp_reactor::wait_until_bridge(void* ctx,
                                       timestamp_ns deadline_ns,
                                       bool has_deadline) noexcept
{
    auto* self = static_cast<iocp_reactor*>(ctx);
    DWORD timeout_ms = INFINITE;
    if (has_deadline)
    {
        const timestamp_ns now_ns = qpc_now_ns(nullptr);
        if (deadline_reached(now_ns, deadline_ns))
        {
            timeout_ms = 0U;
        }
        else
        {
            const duration_ns rem = deadline_ns - now_ns;
            const duration_ns ms = (rem + 999'999ULL) / 1'000'000ULL;
            constexpr duration_ns k_max_dw =
                static_cast<duration_ns>(std::numeric_limits<DWORD>::max() - 1U);
            timeout_ms = static_cast<DWORD>(ms > k_max_dw ? k_max_dw : ms);
        }
    }

    OVERLAPPED_ENTRY entries[k_max_iocp_batch]{};
    ULONG count = 0U;
    const BOOL ok = GetQueuedCompletionStatusEx(static_cast<HANDLE>(self->m_iocp), entries,
                                                k_max_iocp_batch, &count, timeout_ms, FALSE);
    if (!ok)
    {
        const DWORD err = GetLastError();
        if (err == WAIT_TIMEOUT)
        {
            return status::ok;
        }
        return status::platform_error;
    }

    for (ULONG i = 0U; i < count; ++i)
    {
        if (entries[i].lpCompletionKey == k_wakeup_key)
        {
            continue;
        }

        const auto packed = static_cast<std::uint64_t>(entries[i].lpCompletionKey);
        const auto idx = static_cast<std::uint32_t>(packed & 0xFFFFFFFFULL);
        const auto gen = static_cast<std::uint32_t>(packed >> 32U);
        const event_mask mask =
            (entries[i].dwNumberOfBytesTransferred != 0U)
                ? static_cast<event_mask>(entries[i].dwNumberOfBytesTransferred)
                : events::k_ready;

        source_id target{};
        {
            std::lock_guard<std::mutex> lock(self->m_mutex);
            if ((idx < self->m_max_watches) && self->m_slots[idx].active &&
                (self->m_slots[idx].generation == gen))
            {
                target = self->m_slots[idx].source;
            }
        }
        if (target.valid())
        {
            [[maybe_unused]] const status nst = self->m_exec->notify(target, mask);
        }
    }

    return status::ok;
}

void iocp_reactor::wake_bridge(void* ctx) noexcept
{
    auto* self = static_cast<iocp_reactor*>(ctx);
    if (self->m_iocp != nullptr)
    {
        PostQueuedCompletionStatus(static_cast<HANDLE>(self->m_iocp), 0U, k_wakeup_key, nullptr);
    }
}

} // namespace aeolus::win32_platform
