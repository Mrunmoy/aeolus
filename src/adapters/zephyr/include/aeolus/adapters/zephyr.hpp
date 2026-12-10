// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#pragma once

#include "aeolus/core/clock.hpp"
#include "aeolus/core/critical_section.hpp"
#include "aeolus/core/status.hpp"
#include "aeolus/core/types.hpp"

#include <zephyr/irq.h>
#include <zephyr/kernel.h>

namespace aeolus::zephyr
{

/// Zephyr RTOS adapter for `aeolus::executor`.
///
/// Uses a binary `k_sem` (`k_sem_give` is ISR-safe in Zephyr) and `irq_lock()`/`irq_unlock()`.
/// Operates inside an existing Zephyr thread; Aeolus does NOT create or schedule threads.
class thread_adapter
{
public:
    thread_adapter() noexcept = default;

    [[nodiscard]] status init() noexcept
    {
        if (m_initialized)
        {
            return status::already_initialized;
        }
        if (k_sem_init(&m_sem, 0U, 1U) != 0)
        {
            return status::platform_error;
        }
        m_initialized = true;
        return status::ok;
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
    static std::uintptr_t enter_critical(void* /*ctx*/) noexcept
    {
        return static_cast<std::uintptr_t>(irq_lock());
    }

    static void exit_critical(void* /*ctx*/, std::uintptr_t saved) noexcept
    {
        irq_unlock(static_cast<unsigned int>(saved));
    }

    static timestamp_ns now_ns(void* /*ctx*/) noexcept
    {
        return static_cast<timestamp_ns>(k_ticks_to_ns_floor64(k_uptime_ticks()));
    }

    static status wait_until(void* ctx, timestamp_ns deadline_ns, bool has_deadline) noexcept
    {
        auto* self = static_cast<thread_adapter*>(ctx);
        if (!self->m_initialized)
        {
            return status::not_initialized;
        }

        k_timeout_t timeout = K_FOREVER;
        if (has_deadline)
        {
            const timestamp_ns cur = now_ns(nullptr);
            if (deadline_reached(cur, deadline_ns))
            {
                timeout = K_NO_WAIT;
            }
            else
            {
                const duration_ns rem = deadline_ns - cur;
                timeout = K_NSEC(rem);
            }
        }

        const int rc = k_sem_take(&self->m_sem, timeout);
        if ((rc == 0) || (rc == -EAGAIN) || (rc == -EBUSY))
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
            k_sem_give(&self->m_sem);
        }
    }

    struct k_sem m_sem{};
    bool m_initialized = false;
};

} // namespace aeolus::zephyr
