// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#pragma once

#include "aeolus/core/clock.hpp"
#include "aeolus/core/critical_section.hpp"
#include "aeolus/core/status.hpp"
#include "aeolus/core/types.hpp"

#include <tx_api.h>

namespace aeolus::threadx
{

/// Eclipse ThreadX adapter for `aeolus::executor`.
///
/// Uses a caller-owned `TX_EVENT_FLAGS_GROUP` for native wakeup/wait and
/// `tx_interrupt_control()` for critical sections. Operates inside an existing ThreadX thread;
/// Aeolus does NOT create or schedule ThreadX threads.
class thread_adapter
{
public:
    thread_adapter() noexcept = default;
    ~thread_adapter() noexcept
    {
        deinit();
    }

    thread_adapter(const thread_adapter&) = delete;
    thread_adapter& operator=(const thread_adapter&) = delete;

    [[nodiscard]] status init(duration_ns ns_per_tick = 10'000'000ULL) noexcept
    {
        if (m_initialized)
        {
            return status::already_initialized;
        }
        if (ns_per_tick == 0U)
        {
            return status::invalid_argument;
        }
        char name[] = "aeolus_wake";
        const UINT rc = tx_event_flags_create(&m_flags, name);
        if (rc != TX_SUCCESS)
        {
            return status::platform_error;
        }
        m_ns_per_tick = ns_per_tick;
        m_initialized = true;
        return status::ok;
    }

    void deinit() noexcept
    {
        if (m_initialized)
        {
            tx_event_flags_delete(&m_flags);
            m_initialized = false;
        }
    }

    [[nodiscard]] sync_ops sync() noexcept
    {
        return sync_ops{
            &enter_critical,
            &exit_critical,
            &enter_critical,
            &exit_critical,
            this
        };
    }

    [[nodiscard]] clock_ops clock() noexcept
    {
        return clock_ops{&now_ns, this};
    }

    [[nodiscard]] wait_ops wait() noexcept
    {
        return wait_ops{&wait_until, &wake, &wake, this};
    }

private:
    static constexpr ULONG k_wake_flag = 0x1UL;

    static std::uintptr_t enter_critical(void* /*ctx*/) noexcept
    {
        return static_cast<std::uintptr_t>(tx_interrupt_control(TX_INT_DISABLE));
    }

    static void exit_critical(void* /*ctx*/, std::uintptr_t saved) noexcept
    {
        [[maybe_unused]] const UINT prev = tx_interrupt_control(static_cast<UINT>(saved));
    }

    static timestamp_ns now_ns(void* ctx) noexcept
    {
        const auto* self = static_cast<const thread_adapter*>(ctx);
        return static_cast<timestamp_ns>(tx_time_get()) * self->m_ns_per_tick;
    }

    static status wait_until(void* ctx, timestamp_ns deadline_ns, bool has_deadline) noexcept
    {
        auto* self = static_cast<thread_adapter*>(ctx);
        if (!self->m_initialized)
        {
            return status::not_initialized;
        }

        ULONG wait_option = TX_WAIT_FOREVER;
        if (has_deadline)
        {
            const timestamp_ns cur = now_ns(ctx);
            if (deadline_reached(cur, deadline_ns))
            {
                wait_option = TX_NO_WAIT;
            }
            else
            {
                const duration_ns rem = deadline_ns - cur;
                const duration_ns ticks = (rem + self->m_ns_per_tick - 1U) / self->m_ns_per_tick;
                wait_option = (ticks > static_cast<duration_ns>(TX_WAIT_FOREVER - 1UL))
                                  ? (TX_WAIT_FOREVER - 1UL)
                                  : static_cast<ULONG>(ticks);
            }
        }

        ULONG actual = 0UL;
        const UINT rc =
            tx_event_flags_get(&self->m_flags, k_wake_flag, TX_OR_CLEAR, &actual, wait_option);
        if ((rc == TX_SUCCESS) || (rc == TX_NO_EVENTS))
        {
            return status::ok;
        }
        return status::platform_error;
    }

    static void wake(void* ctx) noexcept
    {
        auto* self = static_cast<thread_adapter*>(ctx);
        if (self->m_initialized)
        {
            tx_event_flags_set(&self->m_flags, k_wake_flag, TX_OR);
        }
    }

    TX_EVENT_FLAGS_GROUP m_flags{};
    duration_ns m_ns_per_tick = 10'000'000ULL;
    bool m_initialized = false;
};

} // namespace aeolus::threadx
