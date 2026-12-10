// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/aeolus.hpp"

#include <cstdint>
#include <cstdio>

namespace
{

struct sensor_channel
{
    const char* name = nullptr;
    std::uint32_t hits = 0U;
};

void on_channel_event(aeolus::source_id, aeolus::event_mask, void* raw_ctx) noexcept
{
    auto* ch = static_cast<sensor_channel*>(raw_ctx);
    ++ch->hits;
}

bool check(bool cond, const char* msg) noexcept
{
    if (!cond)
    {
        std::fprintf(stderr, "05_multiple_sources FAIL: %s\n", msg);
        return false;
    }
    return true;
}

} // namespace

int main()
{
    aeolus::static_storage<4U, 4U, 1U> storage{};
    aeolus::executor_config cfg{};
    cfg.max_sources = 4U;
    cfg.max_work_items = 4U;
    cfg.max_timers = 1U;
    cfg.sync = aeolus::null_sync_ops();

    aeolus::executor exec{};
    if (!check(exec.init(cfg, storage) == aeolus::status::ok, "init"))
    {
        return 1;
    }

    sensor_channel imu{"imu_100hz", 0U};
    sensor_channel comms{"comms_20hz", 0U};
    sensor_channel housekeeping{"housekeeping_5hz", 0U};

    const auto imu_src = exec.register_source(&on_channel_event, &imu);
    const auto comms_src = exec.register_source(&on_channel_event, &comms);
    const auto hk_src = exec.register_source(&on_channel_event, &housekeeping);
    if (!check(imu_src.ok() && comms_src.ok() && hk_src.ok(), "register sources"))
    {
        return 1;
    }

    // Simulate 1000 ms at 10 ms ticks (100 ticks):
    // - IMU ready every 10 ms (every tick -> 100 hits)
    // - Comms ready every 50 ms (every 5 ticks -> 20 hits)
    // - Housekeeping ready every 200 ms (every 20 ticks -> 5 hits)
    for (std::uint32_t tick = 0U; tick < 100U; ++tick)
    {
        if (!check(exec.notify(imu_src.value(), aeolus::events::k_ready) == aeolus::status::ok,
                   "notify imu"))
        {
            return 1;
        }
        if ((tick % 5U) == 0U)
        {
            if (!check(exec.notify(comms_src.value(), aeolus::events::k_readable) ==
                           aeolus::status::ok,
                       "notify comms"))
            {
                return 1;
            }
        }
        if ((tick % 20U) == 0U)
        {
            if (!check(exec.notify(hk_src.value(), aeolus::events::k_user_0) == aeolus::status::ok,
                       "notify hk"))
            {
                return 1;
            }
        }

        const aeolus::poll_result pr = exec.poll();
        if (!check(pr.code == aeolus::status::ok && !pr.more_work_pending, "poll tick"))
        {
            return 1;
        }
    }

    if (!check(imu.hits == 100U, "imu hits == 100"))
    {
        return 1;
    }
    if (!check(comms.hits == 20U, "comms hits == 20"))
    {
        return 1;
    }
    if (!check(housekeeping.hits == 5U, "housekeeping hits == 5"))
    {
        return 1;
    }

    const aeolus::executor_stats stats = exec.stats();
    if (!check(stats.notifications_dispatched == 125U, "total dispatched == 125"))
    {
        return 1;
    }
    if (!check(exec.deinit() == aeolus::status::ok, "deinit"))
    {
        return 1;
    }

    std::printf("05_multiple_sources: PASS (%s=%u, %s=%u, %s=%u)\n", imu.name, imu.hits, comms.name,
                comms.hits, housekeeping.name, housekeeping.hits);
    return 0;
}
