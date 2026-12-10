// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/aeolus.hpp"

#include <cstdint>
#include <cstdio>

namespace
{

constexpr aeolus::duration_ns k_period_ns = 10'000'000ULL; // 10 ms

struct timer_trace
{
    std::uint32_t count = 0U;
    aeolus::timestamp_ns scheduled[8]{};
    std::uint64_t missed[8]{};
};

void on_periodic(const aeolus::timer_event& ev, void* raw_ctx) noexcept
{
    auto* trace = static_cast<timer_trace*>(raw_ctx);
    if (trace->count < 8U)
    {
        trace->scheduled[trace->count] = ev.scheduled_ns;
        trace->missed[trace->count] = ev.missed_periods;
    }
    ++trace->count;
}

bool check(bool cond, const char* msg) noexcept
{
    if (!cond)
    {
        std::fprintf(stderr, "08_periodic_deadlines FAIL: %s\n", msg);
        return false;
    }
    return true;
}

} // namespace

int main()
{
    aeolus::virtual_clock clk(0U);
    aeolus::static_storage<1U, 1U, 4U> storage{};

    aeolus::executor_config cfg{};
    cfg.max_sources = 1U;
    cfg.max_work_items = 1U;
    cfg.max_timers = 4U;
    cfg.sync = aeolus::null_sync_ops();
    cfg.clock = clk.ops();

    aeolus::executor exec{};
    if (!check(exec.init(cfg, storage) == aeolus::status::ok, "init"))
    {
        return 1;
    }

    timer_trace skip_trace{};
    timer_trace catchup_trace{};

    // Register both policies starting at t = 10 ms with 10 ms period.
    const auto skip_id = exec.register_timer(
        k_period_ns, k_period_ns, aeolus::timer_policy::periodic_skip, &on_periodic, &skip_trace);
    const auto catchup_id =
        exec.register_timer(k_period_ns, k_period_ns, aeolus::timer_policy::periodic_catch_up,
                            &on_periodic, &catchup_trace);
    if (!check(skip_id.ok() && catchup_id.ok(), "register periodic timers"))
    {
        return 1;
    }

    // Simulate a 45 ms stall jump (deadlines at 10, 20, 30, 40 ms have all passed).
    clk.set(45'000'000ULL);
    const aeolus::poll_result pr1 = exec.poll();
    if (!check(pr1.code == aeolus::status::ok, "poll at 45ms"))
    {
        return 1;
    }

    // periodic_skip fires once (scheduled=10ms, missed=3) and jumps next deadline to 50ms.
    if (!check(skip_trace.count == 1U && skip_trace.scheduled[0] == 10'000'000ULL &&
                   skip_trace.missed[0] == 3U,
               "periodic_skip jumped past missed periods"))
    {
        return 1;
    }

    // periodic_catch_up fires for every missed slot (10ms, 20ms, 30ms, 40ms) with exact
    // drift-free scheduled timestamps.
    if (!check(catchup_trace.count == 4U, "periodic_catch_up caught up all 4 slots"))
    {
        return 1;
    }
    for (std::uint32_t i = 0U; i < 4U; ++i)
    {
        const aeolus::timestamp_ns expected_sched =
            static_cast<aeolus::timestamp_ns>(i + 1U) * k_period_ns;
        const std::uint64_t expected_missed = 3U - i;
        if (!check(catchup_trace.scheduled[i] == expected_sched &&
                       catchup_trace.missed[i] == expected_missed,
                   "catch_up drift-free schedule"))
        {
            return 1;
        }
    }

    // Advance to 50 ms: both timers are aligned on the exact 50 ms grid (zero phase drift).
    clk.set(50'000'000ULL);
    const aeolus::poll_result pr2 = exec.poll();
    if (!check(pr2.code == aeolus::status::ok, "poll at 50ms"))
    {
        return 1;
    }
    if (!check(skip_trace.count == 2U && skip_trace.scheduled[1] == 50'000'000ULL &&
                   skip_trace.missed[1] == 0U,
               "periodic_skip aligned at 50ms"))
    {
        return 1;
    }
    if (!check(catchup_trace.count == 5U && catchup_trace.scheduled[4] == 50'000'000ULL &&
                   catchup_trace.missed[4] == 0U,
               "periodic_catch_up aligned at 50ms"))
    {
        return 1;
    }

    const aeolus::executor_stats stats = exec.stats();
    if (!check(stats.timers_fired == 7U && stats.timers_missed_periods == 9U,
               "missed period accounting"))
    {
        return 1;
    }

    if (!check(exec.deinit() == aeolus::status::ok, "deinit"))
    {
        return 1;
    }

    std::printf("08_periodic_deadlines: PASS (fired=%llu, missed_periods=%llu)\n",
                static_cast<unsigned long long>(stats.timers_fired),
                static_cast<unsigned long long>(stats.timers_missed_periods));
    return 0;
}
