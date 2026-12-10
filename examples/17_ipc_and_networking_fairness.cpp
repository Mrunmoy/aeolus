// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Representative Workload: IPC and Networking Fairness
// - Inbound typed-request readiness notifications
// - Outbound completion notifications via bounded deferred work
// - Periodic maintenance timer
// - Continuously-ready level-triggered I/O source without starving any other category/source

#include "aeolus/aeolus.hpp"

#include <array>
#include <cstdint>
#include <cstdio>

namespace
{

enum class ipc_msg_type : std::uint8_t
{
    ping = 1,
    compute = 2,
    telemetry = 3
};

struct ipc_request
{
    ipc_msg_type type = ipc_msg_type::ping;
    std::uint32_t seq = 0U;
};

struct net_ipc_system
{
    aeolus::virtual_clock clock{0U};
    aeolus::executor* exec = nullptr;

    aeolus::source_id continuous_io_src{};
    aeolus::source_id inbound_req_src{};
    aeolus::source_id outbound_done_src{};

    std::array<ipc_request, 64> inbound_ring{};
    std::uint32_t in_head = 0U;
    std::uint32_t in_tail = 0U;
    std::uint32_t in_count = 0U;

    std::uint32_t continuous_io_hits = 0U;
    std::uint32_t requests_sent = 0U;
    std::uint32_t requests_processed = 0U;
    std::uint32_t outbound_completions = 0U;
    std::uint32_t maintenance_ticks = 0U;
    bool keep_continuous_armed = true;
    bool error = false;
};

void on_outbound_send_work(aeolus::work_id, void* raw_ctx) noexcept
{
    auto* sys = static_cast<net_ipc_system*>(raw_ctx);
    if (sys->exec->notify(sys->outbound_done_src, aeolus::events::k_writable) != aeolus::status::ok)
    {
        sys->error = true;
    }
}

void on_continuous_io(aeolus::source_id, aeolus::event_mask, void* raw_ctx) noexcept
{
    auto* sys = static_cast<net_ipc_system*>(raw_ctx);
    ++sys->continuous_io_hits;
    if (sys->keep_continuous_armed)
    {
        // Re-arm immediately to model a continuously-ready level-triggered socket/pipe.
        if (sys->exec->notify(sys->continuous_io_src, aeolus::events::k_readable) !=
            aeolus::status::ok)
        {
            sys->error = true;
        }
    }
}

void on_inbound_request(aeolus::source_id, aeolus::event_mask, void* raw_ctx) noexcept
{
    auto* sys = static_cast<net_ipc_system*>(raw_ctx);
    while (sys->in_count > 0U)
    {
        const ipc_request req = sys->inbound_ring[sys->in_tail];
        sys->in_tail = (sys->in_tail + 1U) % static_cast<std::uint32_t>(sys->inbound_ring.size());
        --sys->in_count;
        if (req.seq > 0U)
        {
            ++sys->requests_processed;
        }
        if (!sys->exec->post(aeolus::work_item{&on_outbound_send_work, nullptr, sys}).ok())
        {
            sys->error = true;
        }
    }
}

void on_outbound_done(aeolus::source_id, aeolus::event_mask, void* raw_ctx) noexcept
{
    auto* sys = static_cast<net_ipc_system*>(raw_ctx);
    ++sys->outbound_completions;
}

void on_maintenance_timer(const aeolus::timer_event&, void* raw_ctx) noexcept
{
    auto* sys = static_cast<net_ipc_system*>(raw_ctx);
    ++sys->maintenance_ticks;
}

bool enqueue_ipc_request(net_ipc_system& sys, ipc_msg_type type, std::uint32_t seq) noexcept
{
    if (sys.in_count >= static_cast<std::uint32_t>(sys.inbound_ring.size()))
    {
        return false;
    }
    sys.inbound_ring[sys.in_head] = ipc_request{type, seq};
    sys.in_head = (sys.in_head + 1U) % static_cast<std::uint32_t>(sys.inbound_ring.size());
    ++sys.in_count;
    ++sys.requests_sent;
    return sys.exec->notify(sys.inbound_req_src, aeolus::events::k_readable) == aeolus::status::ok;
}

bool check(bool cond, const char* msg) noexcept
{
    if (!cond)
    {
        std::fprintf(stderr, "17_ipc_and_networking_fairness FAIL: %s\n", msg);
        return false;
    }
    return true;
}

} // namespace

int main()
{
    net_ipc_system sys{};
    aeolus::static_storage<8U, 32U, 4U> storage{};
    aeolus::executor exec{};
    sys.exec = &exec;

    aeolus::executor_config cfg{};
    cfg.max_sources = 8U;
    cfg.max_work_items = 32U;
    cfg.max_timers = 4U;
    cfg.sync = aeolus::null_sync_ops();
    cfg.clock = sys.clock.ops();

    if (!check(exec.init(cfg, storage) == aeolus::status::ok, "init"))
    {
        return 1;
    }

    const auto cio_res = exec.register_source(&on_continuous_io, &sys);
    const auto in_res = exec.register_source(&on_inbound_request, &sys);
    const auto out_res = exec.register_source(&on_outbound_done, &sys);
    if (!check(cio_res.ok() && in_res.ok() && out_res.ok(), "register sources"))
    {
        return 1;
    }

    sys.continuous_io_src = cio_res.value();
    sys.inbound_req_src = in_res.value();
    sys.outbound_done_src = out_res.value();

    // Periodic maintenance timer every 10 ms.
    if (!check(exec.register_relative_timer(10'000'000ULL, 10'000'000ULL,
                                            aeolus::timer_policy::periodic_skip,
                                            &on_maintenance_timer, &sys)
                   .ok(),
               "register maintenance timer"))
    {
        return 1;
    }

    // Arm continuously-ready I/O source first!
    if (!check(exec.notify(sys.continuous_io_src, aeolus::events::k_readable) == aeolus::status::ok,
               "arm continuous io"))
    {
        return 1;
    }

    const aeolus::execution_policy bounded_fair = aeolus::execution_policy::bounded(6U, 0U);

    // Simulate 100 ms in 1 ms steps while continuous_io stays permanently ready.
    for (std::uint32_t ms = 1U; ms <= 100U; ++ms)
    {
        sys.clock.advance(1'000'000ULL);
        if ((ms % 5U) == 0U)
        {
            const ipc_msg_type kind = static_cast<ipc_msg_type>((ms % 3U) + 1U);
            if (!check(enqueue_ipc_request(sys, kind, ms), "enqueue ipc request"))
            {
                return 1;
            }
        }

        const aeolus::poll_result pr = exec.poll(bounded_fair);
        if (!check(pr.code == aeolus::status::ok, "bounded fair poll"))
        {
            return 1;
        }
    }

    // Disarm continuous I/O and drain final pending outbound notifications.
    sys.keep_continuous_armed = false;
    const aeolus::poll_result drain = exec.poll();
    if (!check(drain.code == aeolus::status::ok && !drain.more_work_pending, "final drain"))
    {
        return 1;
    }

    if (!check(!sys.error, "no runtime errors"))
    {
        return 1;
    }
    if (!check(sys.continuous_io_hits > 100U, "continuous I/O made continuous progress"))
    {
        return 1;
    }
    if (!check(sys.requests_sent == 20U && sys.requests_processed == 20U,
               "all 20 inbound typed requests served without starvation"))
    {
        return 1;
    }
    if (!check(sys.outbound_completions == 20U,
               "all 20 outbound completions delivered without starvation"))
    {
        return 1;
    }
    if (!check(sys.maintenance_ticks == 10U,
               "all 10 periodic maintenance ticks fired without starvation"))
    {
        return 1;
    }

    if (!check(exec.deinit() == aeolus::status::ok, "deinit"))
    {
        return 1;
    }

    std::printf("17_ipc_and_networking_fairness: PASS (continuous_io=%u, ipc_reqs=%u, out_done=%u, "
                "maint_ticks=%u)\n",
                sys.continuous_io_hits, sys.requests_processed, sys.outbound_completions,
                sys.maintenance_ticks);
    return 0;
}
