// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#pragma once

#include "aeolus/core/clock.hpp"
#include "aeolus/core/critical_section.hpp"
#include "aeolus/core/status.hpp"
#include "aeolus/core/types.hpp"

#include <FreeRTOS.h>
#include <task.h>

namespace aeolus::freertos
{

/// FreeRTOS task-context adapter for `aeolus::executor`.
///
/// Binds to an existing FreeRTOS task (caller calls `bind_current_task()` from the task that
/// owns the executor). Aeolus does NOT create, destroy, or schedule FreeRTOS tasks.
class task_adapter
{
public:
    task_adapter() noexcept = default;

    /// Bind this adapter to the calling FreeRTOS task handle.
    [[nodiscard]] status bind_current_task() noexcept
    {
        m_owner_task = xTaskGetCurrentTaskHandle();
        return (m_owner_task != nullptr) ? status::ok : status::platform_error;
    }

    /// Bind to an explicit FreeRTOS task handle.
    [[nodiscard]] status bind_task(TaskHandle_t task) noexcept
    {
        if (task == nullptr)
        {
            return status::invalid_argument;
        }
        m_owner_task = task;
        return status::ok;
    }

    [[nodiscard]] sync_ops sync() noexcept
    {
        return sync_ops{
            &enter_critical,
            &exit_critical,
            &enter_critical_from_isr,
            &exit_critical_from_isr,
            this
        };
    }

    [[nodiscard]] clock_ops clock() noexcept
    {
        return clock_ops{&now_ns, this};
    }

    [[nodiscard]] wait_ops wait() noexcept
    {
        return wait_ops{&wait_until, &wake, &wake_from_isr, this};
    }

private:
    static std::uintptr_t enter_critical(void* /*ctx*/) noexcept
    {
        taskENTER_CRITICAL();
        return 0U;
    }

    static void exit_critical(void* /*ctx*/, std::uintptr_t /*saved*/) noexcept
    {
        taskEXIT_CRITICAL();
    }

    static std::uintptr_t enter_critical_from_isr(void* /*ctx*/) noexcept
    {
        return static_cast<std::uintptr_t>(taskENTER_CRITICAL_FROM_ISR());
    }

    static void exit_critical_from_isr(void* /*ctx*/, std::uintptr_t saved) noexcept
    {
        taskEXIT_CRITICAL_FROM_ISR(static_cast<UBaseType_t>(saved));
    }

    static timestamp_ns now_ns(void* /*ctx*/) noexcept
    {
        const TickType_t ticks = xTaskGetTickCount();
        return static_cast<timestamp_ns>(ticks) * static_cast<timestamp_ns>(portTICK_PERIOD_MS) *
               1'000'000ULL;
    }

    static status wait_until(void* ctx, timestamp_ns deadline_ns, bool has_deadline) noexcept
    {
        const auto* self = static_cast<const task_adapter*>(ctx);
        if (self->m_owner_task == nullptr)
        {
            return status::not_initialized;
        }

        TickType_t ticks_to_wait = portMAX_DELAY;
        if (has_deadline)
        {
            const timestamp_ns cur = now_ns(nullptr);
            if (deadline_reached(cur, deadline_ns))
            {
                ticks_to_wait = 0U;
            }
            else
            {
                const duration_ns rem_ns = deadline_ns - cur;
                const duration_ns tick_ns =
                    static_cast<duration_ns>(portTICK_PERIOD_MS) * 1'000'000ULL;
                const duration_ns ticks = (rem_ns + tick_ns - 1U) / tick_ns;
                ticks_to_wait = (ticks > static_cast<duration_ns>(portMAX_DELAY - 1U))
                                    ? static_cast<TickType_t>(portMAX_DELAY - 1U)
                                    : static_cast<TickType_t>(ticks);
            }
        }

        [[maybe_unused]] const std::uint32_t notified = ulTaskNotifyTake(pdTRUE, ticks_to_wait);
        return status::ok;
    }

    static void wake(void* ctx) noexcept
    {
        const auto* self = static_cast<const task_adapter*>(ctx);
        if (self->m_owner_task != nullptr)
        {
            xTaskNotifyGive(self->m_owner_task);
        }
    }

    static void wake_from_isr(void* ctx) noexcept
    {
        const auto* self = static_cast<const task_adapter*>(ctx);
        if (self->m_owner_task != nullptr)
        {
            BaseType_t woken = pdFALSE;
            vTaskNotifyGiveFromISR(self->m_owner_task, &woken);
            portYIELD_FROM_ISR(woken);
        }
    }

    TaskHandle_t m_owner_task = nullptr;
};

} // namespace aeolus::freertos
