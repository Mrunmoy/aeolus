// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/aeolus.hpp"

#include <cstdint>
#include <cstdio>

namespace
{

struct cancel_tracker
{
    std::uint32_t executed = 0U;
    std::uint32_t cancelled = 0U;
    std::uint32_t timer_fires = 0U;
};

struct shutdown_trigger
{
    aeolus::executor* exec = nullptr;
    aeolus::shutdown_mode mode = aeolus::shutdown_mode::drain;
    cancel_tracker* tracker = nullptr;
};

void on_work_exec(aeolus::work_id, void* raw_ctx) noexcept
{
    auto* tracker = static_cast<cancel_tracker*>(raw_ctx);
    ++tracker->executed;
}

void on_work_cancel(aeolus::work_id, void* raw_ctx) noexcept
{
    auto* tracker = static_cast<cancel_tracker*>(raw_ctx);
    ++tracker->cancelled;
}

void on_trigger_shutdown(aeolus::work_id, void* raw_ctx) noexcept
{
    auto* trig = static_cast<shutdown_trigger*>(raw_ctx);
    ++trig->tracker->executed;
    [[maybe_unused]] const aeolus::status st = trig->exec->shutdown(trig->mode);
}

void on_timer(const aeolus::timer_event&, void* raw_ctx) noexcept
{
    auto* tracker = static_cast<cancel_tracker*>(raw_ctx);
    ++tracker->timer_fires;
}

aeolus::status dummy_wait_until(void*, aeolus::timestamp_ns, bool) noexcept
{
    return aeolus::status::ok;
}

void dummy_wake(void*) noexcept
{
}

bool check(bool cond, const char* msg) noexcept
{
    if (!cond)
    {
        std::fprintf(stderr, "07_cancellation FAIL: %s\n", msg);
        return false;
    }
    return true;
}

} // namespace

int main()
{
    aeolus::virtual_clock clk(0U);
    aeolus::static_storage<2U, 8U, 4U> storage{};

    aeolus::executor_config cfg{};
    cfg.max_sources = 2U;
    cfg.max_work_items = 8U;
    cfg.max_timers = 4U;
    cfg.sync = aeolus::null_sync_ops();
    cfg.clock = clk.ops();
    cfg.wait = aeolus::wait_ops{&dummy_wait_until, &dummy_wake, nullptr, nullptr};

    aeolus::executor exec{};
    if (!check(exec.init(cfg, storage) == aeolus::status::ok, "init"))
    {
        return 1;
    }

    cancel_tracker tracker{};

    // 1. Individual work cancellation + stale handle detection.
    const auto w1 = exec.post(aeolus::work_item{&on_work_exec, &on_work_cancel, &tracker});
    const auto w2 = exec.post(aeolus::work_item{&on_work_exec, &on_work_cancel, &tracker});
    if (!check(w1.ok() && w2.ok(), "post w1/w2"))
    {
        return 1;
    }
    if (!check(exec.cancel_work(w2.value()) == aeolus::status::ok, "cancel w2"))
    {
        return 1;
    }
    if (!check(exec.cancel_work(w2.value()) == aeolus::status::stale_handle,
               "double cancel rejected"))
    {
        return 1;
    }

    // 2. Timer cancellation before its deadline arrives.
    const auto t1 = exec.register_relative_timer(10'000'000ULL, 0U, aeolus::timer_policy::one_shot,
                                                 &on_timer, &tracker);
    if (!check(t1.ok(), "register timer"))
    {
        return 1;
    }
    if (!check(exec.cancel_timer(t1.value()) == aeolus::status::ok, "cancel timer"))
    {
        return 1;
    }
    if (!check(exec.cancel_timer(t1.value()) == aeolus::status::stale_handle,
               "stale timer cancel rejected"))
    {
        return 1;
    }

    clk.advance(20'000'000ULL);
    const aeolus::poll_result pr1 = exec.poll();
    if (!check(pr1.code == aeolus::status::ok, "poll after individual cancel"))
    {
        return 1;
    }
    if (!check(tracker.executed == 1U && tracker.cancelled == 1U && tracker.timer_fires == 0U,
               "individual cancel outcomes"))
    {
        return 1;
    }

    // 3. shutdown_mode::drain: remaining queued items execute before run() exits.
    cancel_tracker drain_tracker{};
    shutdown_trigger drain_trig{&exec, aeolus::shutdown_mode::drain, &drain_tracker};
    if (!check(
            exec.post(aeolus::work_item{&on_trigger_shutdown, &on_work_cancel, &drain_trig}).ok(),
            "post drain trigger"))
    {
        return 1;
    }
    for (std::uint32_t i = 0U; i < 3U; ++i)
    {
        if (!check(
                exec.post(aeolus::work_item{&on_work_exec, &on_work_cancel, &drain_tracker}).ok(),
                "post drain item"))
        {
            return 1;
        }
    }
    if (!check(exec.run() == aeolus::status::ok, "run drain"))
    {
        return 1;
    }
    if (!check(drain_tracker.executed == 4U && drain_tracker.cancelled == 0U,
               "drain executed all 4 items"))
    {
        return 1;
    }

    // 4. shutdown_mode::cancel: remaining queued items receive on_cancel instead of execute.
    if (!check(exec.reset_stop() == aeolus::status::ok, "reset_stop"))
    {
        return 1;
    }

    cancel_tracker cancel_mode_tracker{};
    shutdown_trigger cancel_trig{&exec, aeolus::shutdown_mode::cancel, &cancel_mode_tracker};
    if (!check(
            exec.post(aeolus::work_item{&on_trigger_shutdown, &on_work_cancel, &cancel_trig}).ok(),
            "post cancel trigger"))
    {
        return 1;
    }
    for (std::uint32_t i = 0U; i < 3U; ++i)
    {
        if (!check(
                exec.post(aeolus::work_item{&on_work_exec, &on_work_cancel, &cancel_mode_tracker})
                    .ok(),
                "post cancel-mode item"))
        {
            return 1;
        }
    }
    if (!check(exec.run() == aeolus::status::ok, "run cancel"))
    {
        return 1;
    }
    if (!check(cancel_mode_tracker.executed == 1U && cancel_mode_tracker.cancelled == 3U,
               "cancel mode cancelled remaining 3 items"))
    {
        return 1;
    }

    if (!check(exec.deinit() == aeolus::status::ok, "deinit"))
    {
        return 1;
    }

    std::printf("07_cancellation: PASS (drain_exec=%u, cancel_mode_cancelled=%u)\n",
                drain_tracker.executed, cancel_mode_tracker.cancelled);
    return 0;
}
