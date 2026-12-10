// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/aeolus.hpp"

#include <cstdint>
#include <cstdio>

namespace
{

struct superloop_state
{
    std::uint32_t heartbeat_count = 0U;
    aeolus::event_mask last_events = aeolus::events::k_none;
};

void on_heartbeat(aeolus::source_id, aeolus::event_mask events, void* raw_ctx) noexcept
{
    auto* state = static_cast<superloop_state*>(raw_ctx);
    ++state->heartbeat_count;
    state->last_events = events;
}

bool check(bool cond, const char* msg) noexcept
{
    if (!cond)
    {
        std::fprintf(stderr, "01_minimal_baremetal FAIL: %s\n", msg);
        return false;
    }
    return true;
}

} // namespace

int main()
{
    // Caller-owned static storage sized at compile time (zero heap allocation).
    aeolus::static_storage<2U, 4U, 1U> storage{};

    aeolus::executor_config cfg{};
    cfg.max_sources = 2U;
    cfg.max_work_items = 4U;
    cfg.max_timers = 1U;
    cfg.sync = aeolus::null_sync_ops();

    aeolus::executor exec{};
    if (!check(exec.init(cfg, storage) == aeolus::status::ok, "executor init"))
    {
        return 1;
    }

    superloop_state state{};
    const auto src_res = exec.register_source(&on_heartbeat, &state);
    if (!check(src_res.ok(), "register_source"))
    {
        return 1;
    }

    // Minimal bare-metal superloop: poll non-blockingly each iteration.
    for (std::uint32_t iter = 0U; iter < 5U; ++iter)
    {
        const aeolus::status nst = exec.notify(src_res.value(), aeolus::events::k_ready);
        if (!check(nst == aeolus::status::ok, "notify"))
        {
            return 1;
        }

        const aeolus::poll_result pr = exec.poll();
        if (!check(pr.code == aeolus::status::ok, "poll"))
        {
            return 1;
        }
        if (!check(pr.operations_executed == 1U, "operations_executed == 1"))
        {
            return 1;
        }
    }

    const aeolus::executor_stats stats = exec.stats();
    if (!check(state.heartbeat_count == 5U, "heartbeat_count == 5"))
    {
        return 1;
    }
    if (!check(state.last_events == aeolus::events::k_ready, "last_events == k_ready"))
    {
        return 1;
    }
    if (!check(stats.notifications_dispatched == 5U, "notifications_dispatched == 5"))
    {
        return 1;
    }

    if (!check(exec.unregister_source(src_res.value()) == aeolus::status::ok, "unregister_source"))
    {
        return 1;
    }
    if (!check(exec.deinit() == aeolus::status::ok, "deinit"))
    {
        return 1;
    }

    std::printf("01_minimal_baremetal: PASS (dispatched=%llu)\n",
                static_cast<unsigned long long>(stats.notifications_dispatched));
    return 0;
}
