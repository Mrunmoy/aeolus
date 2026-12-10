// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/platforms/hosted.hpp"

#include <chrono>

namespace aeolus::hosted
{

namespace
{

timestamp_ns steady_now_ns(void* /*ctx*/) noexcept
{
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<timestamp_ns>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}

} // namespace

clock_ops steady_clock_ops() noexcept
{
    return clock_ops{&steady_now_ns, nullptr};
}

std::uintptr_t mutex_sync::enter(void* ctx) noexcept
{
    static_cast<mutex_sync*>(ctx)->m_mutex.lock();
    return 0U;
}

void mutex_sync::exit(void* ctx, std::uintptr_t /*saved*/) noexcept
{
    static_cast<mutex_sync*>(ctx)->m_mutex.unlock();
}

sync_ops mutex_sync::ops() noexcept
{
    return sync_ops{&enter, &exit, nullptr, nullptr, this};
}

status cv_waiter::wait_until(void* ctx, timestamp_ns deadline_ns, bool has_deadline) noexcept
{
    auto* self = static_cast<cv_waiter*>(ctx);
    std::unique_lock<std::mutex> lock(self->m_mutex);
    if (self->m_woken)
    {
        self->m_woken = false;
        return status::ok;
    }

    if (!has_deadline)
    {
        self->m_cv.wait(lock, [self]() { return self->m_woken; });
    }
    else
    {
        const timestamp_ns now = steady_now_ns(nullptr);
        if (!deadline_reached(now, deadline_ns))
        {
            const duration_ns delta = deadline_ns - now;
            self->m_cv.wait_for(lock, std::chrono::nanoseconds(delta),
                                [self]() { return self->m_woken; });
        }
    }

    self->m_woken = false;
    return status::ok;
}

void cv_waiter::wake(void* ctx) noexcept
{
    auto* self = static_cast<cv_waiter*>(ctx);
    {
        std::lock_guard<std::mutex> lock(self->m_mutex);
        self->m_woken = true;
    }
    self->m_cv.notify_one();
}

wait_ops cv_waiter::ops() noexcept
{
    return wait_ops{&wait_until, &wake, nullptr, this};
}

void guarded_work_trampoline(work_id /*id*/, void* raw_ctx) noexcept
{
    auto* g = static_cast<guarded_work_context*>(raw_ctx);
    if ((g == nullptr) || (g->fn == nullptr))
    {
        return;
    }
    try
    {
        g->fn(g->user_ctx);
    }
    catch (...)
    {
        if (g->on_exception != nullptr)
        {
            g->on_exception(std::current_exception(), g->sink_ctx);
        }
    }
}

} // namespace aeolus::hosted
