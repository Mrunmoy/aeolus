// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/aeolus.hpp"
#include "aeolus/platforms/hosted.hpp"

#if defined(__linux__)
#include "aeolus/platforms/linux_epoll.hpp"

#include <fcntl.h>
#include <sys/epoll.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>
#include <vector>

namespace
{

using steady_clock = std::chrono::steady_clock;

std::uint64_t now_ns() noexcept
{
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(steady_clock::now().time_since_epoch())
            .count());
}

struct latency_summary
{
    std::uint64_t p50 = 0U;
    std::uint64_t p95 = 0U;
    std::uint64_t p99 = 0U;
    std::uint64_t max = 0U;
};

latency_summary summarize(std::vector<std::uint64_t>& samples)
{
    if (samples.empty())
    {
        return latency_summary{};
    }
    std::sort(samples.begin(), samples.end());
    const std::size_t n = samples.size();
    return latency_summary{samples[n / 2U], samples[(n * 95U) / 100U], samples[(n * 99U) / 100U],
                           samples[n - 1U]};
}

void bench_direct_vs_switch()
{
    constexpr std::size_t k_iters = 100'000U;
    constexpr std::size_t k_batch = 64U;

    volatile std::uint64_t sink = 0U;
    auto direct_fn = [](aeolus::source_id, aeolus::event_mask ev, void* ctx) noexcept
    {
        auto* s = static_cast<volatile std::uint64_t*>(ctx);
        *s = *s + ev;
    };

    aeolus::static_storage<8U, 8U, 4U> storage{};
    aeolus::executor_config cfg{};
    cfg.max_sources = 8U;
    cfg.max_work_items = 8U;
    cfg.max_timers = 4U;

    aeolus::executor exec;
    if (exec.init(cfg, storage) != aeolus::status::ok)
    {
        return;
    }
    auto sid = exec.register_source(direct_fn, const_cast<std::uint64_t*>(&sink));
    if (!sid.ok())
    {
        return;
    }

    std::vector<std::uint64_t> aeolus_samples;
    aeolus_samples.reserve(k_iters / k_batch);
    for (std::size_t i = 0U; i < k_iters; i += k_batch)
    {
        const std::uint64_t t0 = now_ns();
        for (std::size_t j = 0U; j < k_batch; ++j)
        {
            [[maybe_unused]] const auto st =
                exec.dispatch_direct(sid.value(), aeolus::events::k_ready);
        }
        const std::uint64_t dt = now_ns() - t0;
        aeolus_samples.push_back(dt / k_batch);
    }

    std::vector<std::uint64_t> switch_samples;
    switch_samples.reserve(k_iters / k_batch);
    for (std::size_t i = 0U; i < k_iters; i += k_batch)
    {
        const std::uint64_t t0 = now_ns();
        for (std::size_t j = 0U; j < k_batch; ++j)
        {
            switch (j & 3U)
            {
            case 0U:
            case 1U:
            case 2U:
            case 3U:
                direct_fn(sid.value(), aeolus::events::k_ready, const_cast<std::uint64_t*>(&sink));
                break;
            default:
                break;
            }
        }
        const std::uint64_t dt = now_ns() - t0;
        switch_samples.push_back(dt / k_batch);
    }

    const auto s_aeolus = summarize(aeolus_samples);
    const auto s_switch = summarize(switch_samples);
    std::printf("| Direct dispatch (`dispatch_direct`) | P50=%llu ns, P95=%llu ns, P99=%llu ns, "
                "Max=%llu ns |\n",
                static_cast<unsigned long long>(s_aeolus.p50),
                static_cast<unsigned long long>(s_aeolus.p95),
                static_cast<unsigned long long>(s_aeolus.p99),
                static_cast<unsigned long long>(s_aeolus.max));
    std::printf("| Baseline direct `switch` + fn ptr | P50=%llu ns, P95=%llu ns, P99=%llu ns, "
                "Max=%llu ns |\n",
                static_cast<unsigned long long>(s_switch.p50),
                static_cast<unsigned long long>(s_switch.p95),
                static_cast<unsigned long long>(s_switch.p99),
                static_cast<unsigned long long>(s_switch.max));

    [[maybe_unused]] const auto dst = exec.deinit();
}

void bench_coalescing_and_work()
{
    constexpr std::uint64_t k_ops = 200'000U;
    aeolus::static_storage<8U, 64U, 8U> storage{};
    aeolus::executor_config cfg{};
    cfg.max_sources = 8U;
    cfg.max_work_items = 64U;
    cfg.max_timers = 8U;

    aeolus::executor exec;
    if (exec.init(cfg, storage) != aeolus::status::ok)
    {
        return;
    }

    std::uint64_t notif_hits = 0U;
    auto s_cb = [](aeolus::source_id, aeolus::event_mask, void* ctx) noexcept
    { ++(*static_cast<std::uint64_t*>(ctx)); };
    auto sid = exec.register_source(s_cb, &notif_hits);

    const std::uint64_t n0 = now_ns();
    for (std::uint64_t i = 0U; i < k_ops; ++i)
    {
        [[maybe_unused]] const auto st = exec.notify(sid.value(), aeolus::events::k_ready);
        if ((i & 7U) == 7U)
        {
            [[maybe_unused]] const auto pr = exec.poll_one();
        }
    }
    const std::uint64_t n_dt = now_ns() - n0;
    const double n_mops = (static_cast<double>(k_ops) * 1000.0) / static_cast<double>(n_dt);
    std::printf("| Coalescing `notify` (8:1 coalesce) | %.2f M notifies/s (%.1f ns/op) |\n", n_mops,
                static_cast<double>(n_dt) / static_cast<double>(k_ops));

    std::uint64_t work_hits = 0U;
    auto w_cb = [](aeolus::work_id, void* ctx) noexcept { ++(*static_cast<std::uint64_t*>(ctx)); };
    const std::uint64_t w0 = now_ns();
    for (std::uint64_t i = 0U; i < k_ops; i += 32U)
    {
        for (int j = 0; j < 32; ++j)
        {
            [[maybe_unused]] const auto r = exec.post(aeolus::work_item{w_cb, nullptr, &work_hits});
        }
        [[maybe_unused]] const auto pr = exec.poll(aeolus::execution_policy::unbounded());
    }
    const std::uint64_t w_dt = now_ns() - w0;
    const double w_mops = (static_cast<double>(work_hits) * 1000.0) / static_cast<double>(w_dt);
    std::printf("| Deferred work single-thread throughput | %.2f M items/s (%.1f ns/item) |\n",
                w_mops, static_cast<double>(w_dt) / static_cast<double>(work_hits));

    [[maybe_unused]] const auto dst = exec.deinit();
}

void bench_concurrent_posting()
{
    aeolus::static_storage<4U, 256U, 4U> storage{};
    aeolus::hosted::mutex_sync sync;
    aeolus::hosted::cv_waiter waiter;
    aeolus::executor_config cfg{};
    cfg.max_sources = 4U;
    cfg.max_work_items = 256U;
    cfg.max_timers = 4U;
    cfg.sync = sync.ops();
    cfg.clock = aeolus::hosted::steady_clock_ops();
    cfg.wait = waiter.ops();

    aeolus::executor exec;
    if (exec.init(cfg, storage) != aeolus::status::ok)
    {
        return;
    }

    std::atomic<std::uint64_t> done_work{0U};
    auto w_cb = [](aeolus::work_id, void* ctx) noexcept
    { static_cast<std::atomic<std::uint64_t>*>(ctx)->fetch_add(1U, std::memory_order_relaxed); };

    std::thread consumer([&]() { [[maybe_unused]] const auto st = exec.run(); });

    constexpr int k_threads = 4;
    constexpr int k_per_thread = 25'000;
    const std::uint64_t t0 = now_ns();
    std::vector<std::thread> producers;
    for (int t = 0; t < k_threads; ++t)
    {
        producers.emplace_back(
            [&]()
            {
                int posted = 0;
                while (posted < k_per_thread)
                {
                    auto r = exec.post(aeolus::work_item{w_cb, nullptr, &done_work});
                    if (r.ok())
                    {
                        ++posted;
                    }
                    else
                    {
                        std::this_thread::yield();
                    }
                }
            });
    }
    for (auto& th : producers)
    {
        th.join();
    }
    [[maybe_unused]] const auto sst = exec.stop();
    consumer.join();
    const std::uint64_t dt = now_ns() - t0;
    const double mops = (static_cast<double>(done_work.load()) * 1000.0) / static_cast<double>(dt);
    std::printf(
        "| Concurrent 4-producer deferred work | %.2f M items/s (100k items in %.2f ms) |\n", mops,
        static_cast<double>(dt) / 1e6);

    [[maybe_unused]] const auto dst = exec.deinit();
}

void bench_timers()
{
    constexpr std::uint32_t k_timers = 64U;
    constexpr std::uint32_t k_cycles = 500U;
    aeolus::static_storage<2U, 2U, k_timers> storage{};
    aeolus::virtual_clock clk(0U);
    aeolus::executor_config cfg{};
    cfg.max_sources = 2U;
    cfg.max_work_items = 2U;
    cfg.max_timers = k_timers;
    cfg.clock = clk.ops();

    aeolus::executor exec;
    if (exec.init(cfg, storage) != aeolus::status::ok)
    {
        return;
    }

    std::uint64_t fires = 0U;
    auto t_cb = [](const aeolus::timer_event&, void* ctx) noexcept
    { ++(*static_cast<std::uint64_t*>(ctx)); };

    const std::uint64_t t0 = now_ns();
    for (std::uint32_t c = 0U; c < k_cycles; ++c)
    {
        for (std::uint32_t i = 0U; i < k_timers; ++i)
        {
            [[maybe_unused]] const auto r = exec.register_relative_timer(
                (i + 1U) * 100U, 0U, aeolus::timer_policy::one_shot, t_cb, &fires);
        }
        clk.advance((k_timers + 1U) * 100U);
        [[maybe_unused]] const auto pr = exec.poll(aeolus::execution_policy::unbounded());
    }
    const std::uint64_t dt = now_ns() - t0;
    std::printf("| Timer schedule + expire (64-heap) | %.1f ns/timer (%llu timers fired) |\n",
                static_cast<double>(dt) / static_cast<double>(fires),
                static_cast<unsigned long long>(fires));

    [[maybe_unused]] const auto dst = exec.deinit();
}

#if defined(__linux__)
void bench_linux_epoll_vs_raw()
{
    constexpr int k_rounds = 2000;

    // 1. Aeolus epoll_reactor pipe ping-pong wakeup latency.
    int p[2]{-1, -1};
    if (pipe(p) != 0)
    {
        return;
    }
    fcntl(p[0], F_SETFL, fcntl(p[0], F_GETFL, 0) | O_NONBLOCK);
    fcntl(p[1], F_SETFL, fcntl(p[1], F_GETFL, 0) | O_NONBLOCK);

    aeolus::static_storage<4U, 8U, 4U> exec_storage{};
    aeolus::linux_platform::static_epoll_storage<4U> epoll_storage{};
    aeolus::hosted::mutex_sync sync;
    aeolus::linux_platform::epoll_reactor reactor;
    aeolus::executor exec;

    aeolus::executor_config cfg{};
    cfg.max_sources = 4U;
    cfg.max_work_items = 8U;
    cfg.max_timers = 4U;
    cfg.sync = sync.ops();
    cfg.clock = aeolus::linux_platform::monotonic_clock_ops();
    cfg.wait = reactor.ops();

    if ((exec.init(cfg, exec_storage) != aeolus::status::ok) ||
        (reactor.init(exec, epoll_storage) != aeolus::status::ok))
    {
        close(p[0]);
        close(p[1]);
        return;
    }

    int read_fd = p[0];
    auto on_read = [](aeolus::source_id, aeolus::event_mask, void* ctx) noexcept
    {
        char b = 0;
        [[maybe_unused]] const ssize_t n = read(*static_cast<int*>(ctx), &b, 1);
    };
    auto w = reactor.watch_fd(p[0], aeolus::events::k_readable, on_read, &read_fd);

    std::vector<std::uint64_t> aeolus_lat;
    aeolus_lat.reserve(k_rounds);
    const char byte = 'a';
    for (int i = 0; i < k_rounds; ++i)
    {
        const std::uint64_t t0 = now_ns();
        [[maybe_unused]] const ssize_t wn = write(p[1], &byte, 1);
        [[maybe_unused]] const auto pr = exec.run_once(aeolus::execution_policy::bounded(4U, 0U));
        aeolus_lat.push_back(now_ns() - t0);
    }

    [[maybe_unused]] const auto ust = reactor.unwatch_fd(w.value());
    [[maybe_unused]] const auto rdst = reactor.deinit();
    [[maybe_unused]] const auto edst = exec.deinit();

    // 2. Raw epoll_wait baseline on the same pipe.
    const int ep = epoll_create1(EPOLL_CLOEXEC);
    struct epoll_event ev = {};
    ev.events = EPOLLIN;
    ev.data.fd = p[0];
    epoll_ctl(ep, EPOLL_CTL_ADD, p[0], &ev);

    std::vector<std::uint64_t> raw_lat;
    raw_lat.reserve(k_rounds);
    for (int i = 0; i < k_rounds; ++i)
    {
        const std::uint64_t t0 = now_ns();
        [[maybe_unused]] const ssize_t wn = write(p[1], &byte, 1);
        struct epoll_event out = {};
        const int n = epoll_wait(ep, &out, 1, 100);
        if (n > 0)
        {
            char b = 0;
            [[maybe_unused]] const ssize_t rn = read(p[0], &b, 1);
        }
        raw_lat.push_back(now_ns() - t0);
    }
    close(ep);
    close(p[0]);
    close(p[1]);

    const auto sa = summarize(aeolus_lat);
    const auto sr = summarize(raw_lat);
    std::printf("| Linux `epoll_reactor` pipe round-trip | P50=%llu ns, P95=%llu ns, P99=%llu ns, "
                "Max=%llu ns |\n",
                static_cast<unsigned long long>(sa.p50), static_cast<unsigned long long>(sa.p95),
                static_cast<unsigned long long>(sa.p99), static_cast<unsigned long long>(sa.max));
    std::printf("| Baseline raw `epoll_wait` pipe round-trip | P50=%llu ns, P95=%llu ns, P99=%llu "
                "ns, Max=%llu ns |\n",
                static_cast<unsigned long long>(sr.p50), static_cast<unsigned long long>(sr.p95),
                static_cast<unsigned long long>(sr.p99), static_cast<unsigned long long>(sr.max));
}
#endif

} // namespace

int main()
{
    aeolus::executor_config default_cfg{};
    const auto req = aeolus::storage_requirements(default_cfg);

    std::printf("## Aeolus Benchmark Results (v%s)\n\n", aeolus::k_version_string);
    std::printf("| Metric | Result |\n");
    std::printf("| --- | --- |\n");
    std::printf("| `sizeof(aeolus::executor)` | %zu bytes |\n", sizeof(aeolus::executor));
    std::printf("| Static storage (16 src / 32 work / 16 timers) | %zu bytes (align %zu) |\n",
                req.bytes, req.alignment);

    bench_direct_vs_switch();
    bench_coalescing_and_work();
    bench_concurrent_posting();
    bench_timers();
#if defined(__linux__)
    bench_linux_epoll_vs_raw();
#endif

    return 0;
}
