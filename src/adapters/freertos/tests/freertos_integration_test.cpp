// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/adapters/freertos.hpp"
#include "aeolus/aeolus.hpp"

#include <FreeRTOS.h>
#include <task.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>

namespace
{

struct shared_state
{
    aeolus::static_storage<8U, 16U, 8U> storage{};
    aeolus::freertos::task_adapter adapter{};
    aeolus::executor exec{};
    aeolus::source_id sensor_src{};
    std::atomic<bool> ready{false};
    std::atomic<std::uint32_t> sensor_hits{0U};
    std::atomic<std::uint32_t> work_hits{0U};
    std::atomic<std::uint32_t> timer_hits{0U};
    std::atomic<std::uint32_t> rejected_posts{0U};
    std::atomic<bool> passed{false};
};

shared_state g_state{};

void on_sensor(aeolus::source_id, aeolus::event_mask, void* ctx) noexcept
{
    auto* st = static_cast<shared_state*>(ctx);
    st->sensor_hits.fetch_add(1U, std::memory_order_relaxed);
}

void on_work(aeolus::work_id, void* ctx) noexcept
{
    auto* st = static_cast<shared_state*>(ctx);
    st->work_hits.fetch_add(1U, std::memory_order_relaxed);
}

void on_timer(const aeolus::timer_event&, void* ctx) noexcept
{
    auto* st = static_cast<shared_state*>(ctx);
    const std::uint32_t hits = st->timer_hits.fetch_add(1U, std::memory_order_relaxed) + 1U;
    if (hits >= 3U)
    {
        [[maybe_unused]] const auto sst = st->exec.stop();
    }
}

void producer_task(void* /*arg*/)
{
    while (!g_state.ready.load(std::memory_order_acquire))
    {
        vTaskDelay(pdMS_TO_TICKS(1));
    }

    // Burst notifications (coalescing) and deferred work (exercising backpressure).
    for (int i = 0; i < 40; ++i)
    {
        [[maybe_unused]] const auto nst =
            g_state.exec.notify(g_state.sensor_src, aeolus::events::k_ready);
        auto res = g_state.exec.post(aeolus::work_item{&on_work, nullptr, &g_state});
        if (!res.ok() && (res.error() == aeolus::status::capacity_exhausted))
        {
            g_state.rejected_posts.fetch_add(1U, std::memory_order_relaxed);
        }
        if ((i % 8) == 0)
        {
            vTaskDelay(pdMS_TO_TICKS(2));
        }
    }

    vTaskDelete(nullptr);
}

void executor_task(void* /*arg*/)
{
    if (g_state.adapter.bind_current_task() != aeolus::status::ok)
    {
        std::_Exit(1);
    }

    aeolus::executor_config cfg{};
    cfg.max_sources = 8U;
    cfg.max_work_items = 16U;
    cfg.max_timers = 8U;
    cfg.sync = g_state.adapter.sync();
    cfg.clock = g_state.adapter.clock();
    cfg.wait = g_state.adapter.wait();

    if (g_state.exec.init(cfg, g_state.storage) != aeolus::status::ok)
    {
        std::_Exit(2);
    }

    auto src_res = g_state.exec.register_source(&on_sensor, &g_state);
    if (!src_res.ok())
    {
        std::_Exit(3);
    }
    g_state.sensor_src = src_res.value();

    // Register 10 ms periodic timer; stops after 3 fires.
    auto t_res = g_state.exec.register_relative_timer(
        10'000'000ULL, 10'000'000ULL, aeolus::timer_policy::periodic_skip, &on_timer, &g_state);
    if (!t_res.ok())
    {
        std::_Exit(4);
    }

    g_state.ready.store(true, std::memory_order_release);

    const aeolus::status run_st = g_state.exec.run();
    const aeolus::executor_stats st = g_state.exec.stats();
    const aeolus::status deinit_st = g_state.exec.deinit();

    const bool ok = (run_st == aeolus::status::ok) && (deinit_st == aeolus::status::ok) &&
                    (g_state.sensor_hits.load() > 0U) && (g_state.work_hits.load() > 0U) &&
                    (g_state.timer_hits.load() >= 3U) &&
                    (st.accepted_work == st.executed_work + st.cancelled_work);

    std::printf(
        "FreeRTOS integration test: sensor=%u work=%u rejected=%u timers=%u wakeups=%llu -> %s\n",
        g_state.sensor_hits.load(), g_state.work_hits.load(), g_state.rejected_posts.load(),
        g_state.timer_hits.load(), static_cast<unsigned long long>(st.wakeups_issued),
        ok ? "PASS" : "FAIL");
    std::fflush(stdout);
    std::_Exit(ok ? 0 : 5);
}

} // namespace

int main()
{
    xTaskCreate(&executor_task, "aeolus_exec", 2048U, nullptr, tskIDLE_PRIORITY + 2U, nullptr);
    xTaskCreate(&producer_task, "aeolus_prod", 2048U, nullptr, tskIDLE_PRIORITY + 1U, nullptr);
    vTaskStartScheduler();
    return 1;
}
