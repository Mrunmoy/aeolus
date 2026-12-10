// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/adapters/zephyr.hpp"
#include "aeolus/aeolus.hpp"

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include <atomic>
#include <cstdint>

namespace
{

struct app_state
{
    aeolus::static_storage<8U, 16U, 8U> storage{};
    aeolus::zephyr::thread_adapter adapter{};
    aeolus::executor exec{};
    aeolus::source_id sensor_src{};
    std::atomic<bool> ready{false};
    std::atomic<std::uint32_t> sensor_hits{0U};
    std::atomic<std::uint32_t> work_hits{0U};
    std::atomic<std::uint32_t> timer_hits{0U};
};

app_state g_app{};

K_THREAD_STACK_DEFINE(g_producer_stack, 2048);
struct k_thread g_producer_thread;

void on_sensor(aeolus::source_id, aeolus::event_mask, void* ctx) noexcept
{
    static_cast<app_state*>(ctx)->sensor_hits.fetch_add(1U, std::memory_order_relaxed);
}

void on_work(aeolus::work_id, void* ctx) noexcept
{
    static_cast<app_state*>(ctx)->work_hits.fetch_add(1U, std::memory_order_relaxed);
}

void on_timer(const aeolus::timer_event&, void* ctx) noexcept
{
    auto* st = static_cast<app_state*>(ctx);
    const std::uint32_t hits = st->timer_hits.fetch_add(1U, std::memory_order_relaxed) + 1U;
    if (hits >= 3U)
    {
        [[maybe_unused]] const auto sst = st->exec.stop();
    }
}

void producer_entry(void*, void*, void*)
{
    while (!g_app.ready.load(std::memory_order_acquire))
    {
        k_msleep(1);
    }

    for (int i = 0; i < 30; ++i)
    {
        [[maybe_unused]] const auto nst =
            g_app.exec.notify(g_app.sensor_src, aeolus::events::k_ready);
        [[maybe_unused]] const auto wst =
            g_app.exec.post(aeolus::work_item{&on_work, nullptr, &g_app});
        if ((i % 6) == 0)
        {
            k_msleep(2);
        }
    }
}

} // namespace

int main()
{
    if (g_app.adapter.init() != aeolus::status::ok)
    {
        printk("AEOLUS_ZEPHYR: FAIL adapter init\n");
        return 1;
    }

    aeolus::executor_config cfg{};
    cfg.max_sources = 8U;
    cfg.max_work_items = 16U;
    cfg.max_timers = 8U;
    cfg.sync = g_app.adapter.sync();
    cfg.clock = g_app.adapter.clock();
    cfg.wait = g_app.adapter.wait();

    if (g_app.exec.init(cfg, g_app.storage) != aeolus::status::ok)
    {
        printk("AEOLUS_ZEPHYR: FAIL executor init\n");
        return 2;
    }

    auto src_res = g_app.exec.register_source(&on_sensor, &g_app);
    if (!src_res.ok())
    {
        printk("AEOLUS_ZEPHYR: FAIL register_source\n");
        return 3;
    }
    g_app.sensor_src = src_res.value();

    auto t_res = g_app.exec.register_relative_timer(
        10'000'000ULL, 10'000'000ULL, aeolus::timer_policy::periodic_skip, &on_timer, &g_app);
    if (!t_res.ok())
    {
        printk("AEOLUS_ZEPHYR: FAIL register_timer\n");
        return 4;
    }

    k_thread_create(&g_producer_thread, g_producer_stack, K_THREAD_STACK_SIZEOF(g_producer_stack),
                    &producer_entry, nullptr, nullptr, nullptr, K_PRIO_PREEMPT(7), 0, K_NO_WAIT);

    g_app.ready.store(true, std::memory_order_release);
    const aeolus::status run_st = g_app.exec.run();
    const aeolus::executor_stats st = g_app.exec.stats();
    const aeolus::status deinit_st = g_app.exec.deinit();

    const bool ok = (run_st == aeolus::status::ok) && (deinit_st == aeolus::status::ok) &&
                    (g_app.sensor_hits.load() > 0U) && (g_app.work_hits.load() > 0U) &&
                    (g_app.timer_hits.load() >= 3U) &&
                    (st.accepted_work == st.executed_work + st.cancelled_work);

    printk("AEOLUS_ZEPHYR: sensor=%u work=%u timers=%u wakeups=%llu -> %s\n",
           g_app.sensor_hits.load(), g_app.work_hits.load(), g_app.timer_hits.load(),
           static_cast<unsigned long long>(st.wakeups_issued), ok ? "PASS" : "FAIL");
    return ok ? 0 : 5;
}
