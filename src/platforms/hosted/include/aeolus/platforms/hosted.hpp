// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#pragma once

#include "aeolus/core/clock.hpp"
#include "aeolus/core/critical_section.hpp"
#include "aeolus/core/executor.hpp"

#include <condition_variable>
#include <exception>
#include <mutex>

namespace aeolus::hosted
{

/// Monotonic steady_clock adapter (nanoseconds).
[[nodiscard]] clock_ops steady_clock_ops() noexcept;

/// Thread-safe critical section backed by std::mutex.
/// Explicitly does NOT enable ISR entry (`isr_supported() == false`).
class mutex_sync
{
public:
    mutex_sync() = default;
    mutex_sync(const mutex_sync&) = delete;
    mutex_sync& operator=(const mutex_sync&) = delete;

    [[nodiscard]] sync_ops ops() noexcept;

private:
    static std::uintptr_t enter(void* ctx) noexcept;
    static void exit(void* ctx, std::uintptr_t saved) noexcept;

    std::mutex m_mutex;
};

/// Portable hosted wait/wake mechanism backed by std::mutex + std::condition_variable.
/// Lost-wakeup safe when paired with `aeolus::executor`.
class cv_waiter
{
public:
    cv_waiter() = default;
    cv_waiter(const cv_waiter&) = delete;
    cv_waiter& operator=(const cv_waiter&) = delete;

    [[nodiscard]] wait_ops ops() noexcept;

private:
    static status wait_until(void* ctx, timestamp_ns deadline_ns, bool has_deadline) noexcept;
    static void wake(void* ctx) noexcept;

    std::mutex m_mutex;
    std::condition_variable m_cv;
    bool m_woken = false;
};

/// Hosted exception isolation boundary for user callbacks that may throw C++ exceptions.
/// Prevents exceptions from unwinding across the exception-free `aeolus::executor` core.
using exception_sink = void (*)(std::exception_ptr ex, void* sink_ctx) noexcept;

struct guarded_work_context
{
    void (*fn)(void* user_ctx) = nullptr;
    void* user_ctx = nullptr;
    exception_sink on_exception = nullptr;
    void* sink_ctx = nullptr;
};

void guarded_work_trampoline(work_id id, void* raw_ctx) noexcept;

} // namespace aeolus::hosted
