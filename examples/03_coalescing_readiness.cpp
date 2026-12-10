// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/aeolus.hpp"

#include <cstdint>
#include <cstdio>

namespace
{

struct readiness_log
{
    std::uint32_t callback_invocations = 0U;
    aeolus::event_mask accumulated_masks[4]{};
};

void on_source_ready(aeolus::source_id, aeolus::event_mask events, void* raw_ctx) noexcept
{
    auto* log = static_cast<readiness_log*>(raw_ctx);
    if (log->callback_invocations < 4U)
    {
        log->accumulated_masks[log->callback_invocations] = events;
    }
    ++log->callback_invocations;
}

bool check(bool cond, const char* msg) noexcept
{
    if (!cond)
    {
        std::fprintf(stderr, "03_coalescing_readiness FAIL: %s\n", msg);
        return false;
    }
    return true;
}

} // namespace

int main()
{
    aeolus::static_storage<2U, 2U, 1U> storage{};
    aeolus::executor_config cfg{};
    cfg.max_sources = 2U;
    cfg.max_work_items = 2U;
    cfg.max_timers = 1U;
    cfg.sync = aeolus::null_sync_ops();

    aeolus::executor exec{};
    if (!check(exec.init(cfg, storage) == aeolus::status::ok, "init"))
    {
        return 1;
    }

    readiness_log log{};
    const auto src_res = exec.register_source(&on_source_ready, &log);
    if (!check(src_res.ok(), "register_source"))
    {
        return 1;
    }
    const aeolus::source_id sid = src_res.value();

    // Post four readiness notifications before polling; they collapse into a single pending
    // notification with bitwise-ORed event flags.
    if (!check(exec.notify(sid, aeolus::events::k_readable) == aeolus::status::ok, "notify 1"))
    {
        return 1;
    }
    if (!check(exec.notify(sid, aeolus::events::k_writable) == aeolus::status::ok, "notify 2"))
    {
        return 1;
    }
    if (!check(exec.notify(sid, aeolus::events::k_user_0) == aeolus::status::ok, "notify 3"))
    {
        return 1;
    }
    if (!check(exec.notify(sid, aeolus::events::k_readable) == aeolus::status::ok, "notify 4"))
    {
        return 1;
    }

    const aeolus::poll_result pr1 = exec.poll();
    if (!check(pr1.code == aeolus::status::ok && pr1.operations_executed == 1U, "poll 1"))
    {
        return 1;
    }
    if (!check(log.callback_invocations == 1U, "single coalesced invocation"))
    {
        return 1;
    }
    const aeolus::event_mask expected_mask =
        aeolus::events::k_readable | aeolus::events::k_writable | aeolus::events::k_user_0;
    if (!check(log.accumulated_masks[0] == expected_mask, "ORed event mask"))
    {
        return 1;
    }

    // Subsequent notifications after dispatch start a fresh coalescing epoch.
    if (!check(exec.notify(sid, aeolus::events::k_hangup) == aeolus::status::ok, "notify 5"))
    {
        return 1;
    }
    const aeolus::poll_result pr2 = exec.poll();
    if (!check(pr2.code == aeolus::status::ok && pr2.operations_executed == 1U, "poll 2"))
    {
        return 1;
    }
    if (!check(log.callback_invocations == 2U &&
                   log.accumulated_masks[1] == aeolus::events::k_hangup,
               "second epoch mask"))
    {
        return 1;
    }

    const aeolus::executor_stats stats = exec.stats();
    if (!check(stats.notifications_posted == 2U, "notifications_posted == 2"))
    {
        return 1;
    }
    if (!check(stats.notifications_coalesced == 3U, "notifications_coalesced == 3"))
    {
        return 1;
    }
    if (!check(stats.notifications_dispatched == 2U, "notifications_dispatched == 2"))
    {
        return 1;
    }

    if (!check(exec.deinit() == aeolus::status::ok, "deinit"))
    {
        return 1;
    }

    std::printf("03_coalescing_readiness: PASS (posted=%llu, coalesced=%llu, dispatched=%llu)\n",
                static_cast<unsigned long long>(stats.notifications_posted),
                static_cast<unsigned long long>(stats.notifications_coalesced),
                static_cast<unsigned long long>(stats.notifications_dispatched));
    return 0;
}
