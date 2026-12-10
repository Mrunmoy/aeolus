// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/aeolus.hpp"

#include <cstdint>
#include <cstdio>

namespace
{

struct isr_demo_state
{
    std::uint32_t adc_notifications = 0U;
    aeolus::event_mask adc_last_events = aeolus::events::k_none;
    std::uint32_t deferred_packets = 0U;
};

void on_adc_source(aeolus::source_id, aeolus::event_mask events, void* raw_ctx) noexcept
{
    auto* state = static_cast<isr_demo_state*>(raw_ctx);
    ++state->adc_notifications;
    state->adc_last_events = events;
}

void on_deferred_packet(aeolus::work_id, void* raw_ctx) noexcept
{
    auto* state = static_cast<isr_demo_state*>(raw_ctx);
    ++state->deferred_packets;
}

bool check(bool cond, const char* msg) noexcept
{
    if (!cond)
    {
        std::fprintf(stderr, "10_isr_notification FAIL: %s\n", msg);
        return false;
    }
    return true;
}

} // namespace

int main()
{
    aeolus::static_storage<2U, 8U, 1U> storage{};

    // 1. Verify that *_from_isr is rejected when sync_ops lacks ISR support.
    {
        aeolus::executor_config no_isr_cfg{};
        no_isr_cfg.max_sources = 2U;
        no_isr_cfg.max_work_items = 8U;
        no_isr_cfg.max_timers = 1U;
        no_isr_cfg.sync = aeolus::null_sync_ops();

        aeolus::executor no_isr_exec{};
        if (!check(no_isr_exec.init(no_isr_cfg, storage) == aeolus::status::ok, "no_isr init"))
        {
            return 1;
        }
        isr_demo_state dummy{};
        const auto s = no_isr_exec.register_source(&on_adc_source, &dummy);
        if (!check(s.ok(), "no_isr register_source"))
        {
            return 1;
        }
        if (!check(no_isr_exec.notify_from_isr(s.value(), aeolus::events::k_ready) ==
                       aeolus::status::unsupported,
                   "notify_from_isr rejected without ISR sync_ops"))
        {
            return 1;
        }
        if (!check(
                no_isr_exec.post_from_isr(aeolus::work_item{&on_deferred_packet, nullptr, &dummy})
                        .error() == aeolus::status::unsupported,
                "post_from_isr rejected without ISR sync_ops"))
        {
            return 1;
        }
        if (!check(no_isr_exec.deinit() == aeolus::status::ok, "no_isr deinit"))
        {
            return 1;
        }
    }

    // 2. Configure with simulated_isr_sync_ops() and exercise notify_from_isr + post_from_isr.
    aeolus::executor_config cfg{};
    cfg.max_sources = 2U;
    cfg.max_work_items = 8U;
    cfg.max_timers = 1U;
    cfg.sync = aeolus::simulated_isr_sync_ops();

    aeolus::executor exec{};
    if (!check(exec.init(cfg, storage) == aeolus::status::ok, "isr init"))
    {
        return 1;
    }

    isr_demo_state state{};
    const auto adc_src = exec.register_source(&on_adc_source, &state);
    if (!check(adc_src.ok(), "register adc source"))
    {
        return 1;
    }

    // Simulate three hardware interrupts firing before the main loop polls.
    auto simulated_dma_isr = [&](aeolus::event_mask flags) noexcept -> bool
    {
        if (exec.notify_from_isr(adc_src.value(), flags) != aeolus::status::ok)
        {
            return false;
        }
        return exec.post_from_isr(aeolus::work_item{&on_deferred_packet, nullptr, &state}).ok();
    };

    if (!check(simulated_dma_isr(aeolus::events::k_readable), "isr 1"))
    {
        return 1;
    }
    if (!check(simulated_dma_isr(aeolus::events::k_user_0), "isr 2"))
    {
        return 1;
    }
    if (!check(simulated_dma_isr(aeolus::events::k_ready), "isr 3"))
    {
        return 1;
    }

    const aeolus::poll_result pr = exec.poll();
    if (!check(pr.code == aeolus::status::ok && !pr.more_work_pending, "poll isr events"))
    {
        return 1;
    }

    const aeolus::event_mask expected_mask =
        aeolus::events::k_readable | aeolus::events::k_user_0 | aeolus::events::k_ready;
    if (!check(state.adc_notifications == 1U && state.adc_last_events == expected_mask,
               "coalesced ISR readiness"))
    {
        return 1;
    }
    if (!check(state.deferred_packets == 3U, "all 3 ISR work items executed"))
    {
        return 1;
    }

    const aeolus::executor_stats stats = exec.stats();
    if (!check(exec.deinit() == aeolus::status::ok, "deinit"))
    {
        return 1;
    }

    std::printf("10_isr_notification: PASS (coalesced=%llu, isr_work=%u)\n",
                static_cast<unsigned long long>(stats.notifications_coalesced),
                state.deferred_packets);
    return 0;
}
