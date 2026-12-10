// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/aeolus.hpp"

#include <cstdint>
#include <cstdio>

namespace
{

struct sim_state
{
    aeolus::virtual_clock clock{0U};
    aeolus::executor* exec = nullptr;
    aeolus::source_id sensor_src{};
    std::uint32_t timer_ticks = 0U;
    std::uint32_t sensor_events = 0U;
    std::uint32_t work_completed = 0U;
    std::uint64_t trace_checksum = 0U;
};

aeolus::status sim_wait_until(void* raw_ctx, aeolus::timestamp_ns deadline_ns,
                              bool has_deadline) noexcept
{
    auto* sim = static_cast<sim_state*>(raw_ctx);
    if (!has_deadline)
    {
        return aeolus::status::unsupported;
    }
    if (aeolus::deadline_before(sim->clock.now(), deadline_ns))
    {
        sim->clock.set(deadline_ns);
    }
    return aeolus::status::ok;
}

void sim_wake(void*) noexcept
{
}

void on_sensor(aeolus::source_id, aeolus::event_mask events, void* raw_ctx) noexcept
{
    auto* sim = static_cast<sim_state*>(raw_ctx);
    ++sim->sensor_events;
    sim->trace_checksum = (sim->trace_checksum * 131U) + sim->clock.now() + events;
}

void on_deferred_process(aeolus::work_id, void* raw_ctx) noexcept
{
    auto* sim = static_cast<sim_state*>(raw_ctx);
    ++sim->work_completed;
    sim->trace_checksum = (sim->trace_checksum * 131U) + sim->work_completed;
}

void on_sample_timer(const aeolus::timer_event& ev, void* raw_ctx) noexcept
{
    auto* sim = static_cast<sim_state*>(raw_ctx);
    ++sim->timer_ticks;
    sim->trace_checksum = (sim->trace_checksum * 131U) + ev.scheduled_ns;

    [[maybe_unused]] const aeolus::status nst =
        sim->exec->notify(sim->sensor_src, aeolus::events::k_readable);
    if ((sim->timer_ticks % 2U) == 0U)
    {
        [[maybe_unused]] const auto pst =
            sim->exec->post(aeolus::work_item{&on_deferred_process, nullptr, sim});
    }
    if (sim->timer_ticks >= 10U)
    {
        [[maybe_unused]] const aeolus::status sst = sim->exec->stop();
    }
}

bool run_simulation(sim_state& sim) noexcept
{
    aeolus::static_storage<4U, 8U, 4U> storage{};
    aeolus::executor exec{};
    sim.exec = &exec;

    aeolus::executor_config cfg{};
    cfg.max_sources = 4U;
    cfg.max_work_items = 8U;
    cfg.max_timers = 4U;
    cfg.sync = aeolus::null_sync_ops();
    cfg.clock = sim.clock.ops();
    cfg.wait = aeolus::wait_ops{&sim_wait_until, &sim_wake, nullptr, &sim};

    if (exec.init(cfg, storage) != aeolus::status::ok)
    {
        return false;
    }

    const auto src_res = exec.register_source(&on_sensor, &sim);
    if (!src_res.ok())
    {
        return false;
    }
    sim.sensor_src = src_res.value();

    // 10 ms periodic sampler simulated for 10 ticks (100 ms virtual time).
    if (!exec.register_relative_timer(10'000'000ULL, 10'000'000ULL,
                                      aeolus::timer_policy::periodic_skip, &on_sample_timer, &sim)
             .ok())
    {
        return false;
    }

    if (exec.run() != aeolus::status::ok)
    {
        return false;
    }
    if (exec.deinit() != aeolus::status::ok)
    {
        return false;
    }
    return true;
}

bool check(bool cond, const char* msg) noexcept
{
    if (!cond)
    {
        std::fprintf(stderr, "14_deterministic_host_simulation FAIL: %s\n", msg);
        return false;
    }
    return true;
}

} // namespace

int main()
{
    sim_state run1{};
    sim_state run2{};

    if (!check(run_simulation(run1) && run_simulation(run2), "simulations succeeded"))
    {
        return 1;
    }

    if (!check(run1.timer_ticks == 10U && run1.sensor_events == 10U && run1.work_completed == 5U,
               "expected simulated event counts"))
    {
        return 1;
    }
    if (!check(run1.clock.now() == 100'000'000ULL, "simulated 100 ms elapsed"))
    {
        return 1;
    }
    if (!check(run1.trace_checksum == run2.trace_checksum && run1.clock.now() == run2.clock.now(),
               "bit-exact deterministic reproducibility across runs"))
    {
        return 1;
    }

    std::printf("14_deterministic_host_simulation: PASS (sim_ms=%llu, checksum=0x%llx)\n",
                static_cast<unsigned long long>(run1.clock.now() / 1'000'000ULL),
                static_cast<unsigned long long>(run1.trace_checksum));
    return 0;
}
