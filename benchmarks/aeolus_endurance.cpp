// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Continuous endurance qualification harness for Aeolus v0.1.0.
// Supports four independent persistent-executor campaigns:
//   1. daq         — Multi-source DAQ execution with 1 kHz DMA + async 2.5s storage stalls
//   2. concurrent  — Concurrent notification, deferred posting, and cancellation
//   3. timers      — Timers, missed deadlines, and wakeup races
//   4. desktop-io  — Linux epoll pipe I/O, fd churn/reuse, lifecycle, and resource recovery

#include "aeolus/aeolus.hpp"
#include "aeolus/platforms/hosted.hpp"

#if defined(__linux__)
#include "aeolus/platforms/linux_epoll.hpp"

#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>

#include <signal.h>
#endif

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace
{

using steady_clock = std::chrono::steady_clock;

std::uint64_t read_rss_kb() noexcept
{
#if defined(__linux__)
    std::ifstream ifs("/proc/self/statm");
    std::uint64_t size_pages = 0U;
    std::uint64_t rss_pages = 0U;
    if (ifs >> size_pages >> rss_pages)
    {
        const long page_size = sysconf(_SC_PAGESIZE);
        if (page_size > 0)
        {
            return (rss_pages * static_cast<std::uint64_t>(page_size)) / 1024ULL;
        }
    }
#endif
    return 0U;
}

std::string utc_now_iso()
{
    const std::time_t now = std::time(nullptr);
    std::tm utc{};
#if defined(_WIN32)
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    char buf[32]{};
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &utc);
    return std::string(buf);
}

struct campaign_config
{
    std::string campaign = "daq";
    std::uint64_t seconds = 10U;
    std::uint64_t seed = 20261210U;
    std::uint64_t checkpoint_interval = 300U;
    std::string manifest_path;
    std::string report_path;
    std::string commit_sha = "unknown";
};

struct campaign_outcome
{
    aeolus::executor_stats stats{};
    std::uint64_t elapsed_seconds = 0U;
    std::uint64_t start_rss_kb = 0U;
    std::uint64_t peak_rss_kb = 0U;
    std::uint64_t end_rss_kb = 0U;
    std::uint64_t integrity_errors = 0U;
    std::uint64_t custom_metric_a = 0U;
    std::uint64_t custom_metric_b = 0U;
    std::string custom_label_a = "metric_a";
    std::string custom_label_b = "metric_b";
};

void write_checkpoint(const std::string& campaign, std::uint64_t elapsed_s,
                      const aeolus::executor_stats& st, std::uint64_t rss_kb,
                      std::uint64_t integrity_errors)
{
    std::printf(
        "[%s] checkpoint campaign=%s elapsed_s=%llu accepted=%llu executed=%llu cancelled=%llu "
        "rejected=%llu pending=%u notif_disp=%llu timers=%llu rss_kb=%llu errors=%llu\n",
        utc_now_iso().c_str(), campaign.c_str(), static_cast<unsigned long long>(elapsed_s),
        static_cast<unsigned long long>(st.accepted_work),
        static_cast<unsigned long long>(st.executed_work),
        static_cast<unsigned long long>(st.cancelled_work),
        static_cast<unsigned long long>(st.rejected_work), st.current_pending_work,
        static_cast<unsigned long long>(st.notifications_dispatched),
        static_cast<unsigned long long>(st.timers_fired), static_cast<unsigned long long>(rss_kb),
        static_cast<unsigned long long>(integrity_errors));
    std::fflush(stdout);
}

bool check_invariants(const aeolus::executor_stats& st) noexcept
{
    return st.accepted_work == (st.executed_work + st.cancelled_work + st.current_pending_work);
}

// -----------------------------------------------------------------------------
// Campaign 1: Multi-source DAQ execution (1 kHz DMA + sensors + 2.5s async storage stalls)
// -----------------------------------------------------------------------------
campaign_outcome run_campaign_daq(const campaign_config& cfg)
{
    campaign_outcome out{};
    out.start_rss_kb = read_rss_kb();
    out.peak_rss_kb = out.start_rss_kb;
    out.custom_label_a = "dma_frames_acquired";
    out.custom_label_b = "storage_stalls_survived";

    aeolus::static_storage<8U, 64U, 8U> storage{};
    aeolus::hosted::mutex_sync sync;
    aeolus::hosted::cv_waiter waiter;
    aeolus::executor exec;

    aeolus::executor_config ecfg{};
    ecfg.max_sources = 8U;
    ecfg.max_work_items = 64U;
    ecfg.max_timers = 8U;
    ecfg.default_policy = aeolus::execution_policy::bounded(32U, 0U);
    ecfg.sync = sync.ops();
    ecfg.clock = aeolus::hosted::steady_clock_ops();
    ecfg.wait = waiter.ops();

    if (exec.init(ecfg, storage) != aeolus::status::ok)
    {
        ++out.integrity_errors;
        return out;
    }

    struct daq_state
    {
        std::atomic<std::uint64_t> dma_produced{0U};
        std::atomic<std::uint64_t> dma_consumed{0U};
        std::atomic<std::uint64_t> aux_consumed{0U};
        std::atomic<std::uint64_t> storage_stalls{0U};
        std::atomic<bool> storage_stalled{false};
        std::atomic<std::uint64_t> backlog_frames{0U};
        aeolus::executor* exec = nullptr;
    } state{};
    state.exec = &exec;

    auto on_dma = [](aeolus::source_id, aeolus::event_mask, void* raw) noexcept
    {
        auto* s = static_cast<daq_state*>(raw);
        const std::uint64_t prod = s->dma_produced.load(std::memory_order_acquire);
        const std::uint64_t cons = s->dma_consumed.load(std::memory_order_relaxed);
        if (prod > cons)
        {
            const std::uint64_t delta = prod - cons;
            s->dma_consumed.store(prod, std::memory_order_release);
            s->backlog_frames.fetch_add(delta, std::memory_order_relaxed);
        }
    };

    auto on_aux = [](aeolus::source_id, aeolus::event_mask, void* raw) noexcept
    {
        auto* s = static_cast<daq_state*>(raw);
        s->aux_consumed.fetch_add(1U, std::memory_order_relaxed);
    };

    auto on_flush = [](const aeolus::timer_event&, void* raw) noexcept
    {
        auto* s = static_cast<daq_state*>(raw);
        if (!s->storage_stalled.load(std::memory_order_acquire))
        {
            // Non-blocking async flush drains accumulated backlog.
            s->backlog_frames.store(0U, std::memory_order_relaxed);
        }
    };

    auto on_work = [](aeolus::work_id, void*) noexcept {};

    auto dma_src = exec.register_source(on_dma, &state);
    auto aux_src = exec.register_source(on_aux, &state);
    auto flush_tmr = exec.register_relative_timer(
        20'000'000ULL, 20'000'000ULL, aeolus::timer_policy::periodic_skip, on_flush, &state);
    if (!dma_src.ok() || !aux_src.ok() || !flush_tmr.ok())
    {
        ++out.integrity_errors;
        return out;
    }

    std::atomic<bool> stop_flag{false};
    const auto start_tp = steady_clock::now();

    // 1 kHz DMA + multi-sensor producer thread with periodic 2.5s async storage stalls.
    std::thread producer(
        [&]()
        {
            std::uint64_t tick = 0U;
            auto next_tick = steady_clock::now();
            while (!stop_flag.load(std::memory_order_acquire))
            {
                next_tick += std::chrono::milliseconds(1);
                std::this_thread::sleep_until(next_tick);
                ++tick;

                state.dma_produced.fetch_add(1U, std::memory_order_release);
                [[maybe_unused]] const auto n1 =
                    exec.notify(dma_src.value(), aeolus::events::k_ready);

                if ((tick % 5U) == 0U)
                {
                    [[maybe_unused]] const auto n2 =
                        exec.notify(aux_src.value(), aeolus::events::k_user_0);
                }
                if ((tick % 10U) == 0U)
                {
                    [[maybe_unused]] const auto w =
                        exec.post(aeolus::work_item{on_work, nullptr, nullptr});
                }

                // Inject a 2.5s non-blocking storage stall every 10 seconds of wall time.
                const std::uint64_t phase = tick % 10'000U;
                if (phase == 1000U)
                {
                    state.storage_stalled.store(true, std::memory_order_release);
                }
                else if (phase == 3500U)
                {
                    state.storage_stalled.store(false, std::memory_order_release);
                    state.storage_stalls.fetch_add(1U, std::memory_order_relaxed);
                }
            }
        });

    std::thread runner([&]() { [[maybe_unused]] const auto st = exec.run(); });

    std::uint64_t next_cp = cfg.checkpoint_interval;
    while (true)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        const auto elapsed = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::seconds>(steady_clock::now() - start_tp)
                .count());
        const auto st = exec.stats();
        if (!check_invariants(st))
        {
            ++out.integrity_errors;
        }
        const std::uint64_t rss = read_rss_kb();
        if (rss > out.peak_rss_kb)
        {
            out.peak_rss_kb = rss;
        }
        if ((cfg.checkpoint_interval > 0U) && (elapsed >= next_cp))
        {
            write_checkpoint(cfg.campaign, elapsed, st, rss, out.integrity_errors);
            next_cp += cfg.checkpoint_interval;
        }
        if (elapsed >= cfg.seconds)
        {
            break;
        }
    }

    stop_flag.store(true, std::memory_order_release);
    producer.join();
    [[maybe_unused]] const auto sst = exec.stop();
    runner.join();

    out.stats = exec.stats();
    if (!check_invariants(out.stats) || (out.stats.current_pending_work != 0U))
    {
        ++out.integrity_errors;
    }
    out.custom_metric_a = state.dma_consumed.load();
    out.custom_metric_b = state.storage_stalls.load();
    out.elapsed_seconds = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(steady_clock::now() - start_tp).count());
    out.end_rss_kb = read_rss_kb();
    if (exec.deinit() != aeolus::status::ok)
    {
        ++out.integrity_errors;
    }
    return out;
}

// -----------------------------------------------------------------------------
// Campaign 2: Concurrent notification, deferred posting, and cancellation
// -----------------------------------------------------------------------------
campaign_outcome run_campaign_concurrent(const campaign_config& cfg)
{
    campaign_outcome out{};
    out.start_rss_kb = read_rss_kb();
    out.peak_rss_kb = out.start_rss_kb;
    out.custom_label_a = "cancel_requests_issued";
    out.custom_label_b = "callback_terminal_matches";

    aeolus::static_storage<8U, 128U, 4U> storage{};
    aeolus::hosted::mutex_sync sync;
    aeolus::hosted::cv_waiter waiter;
    aeolus::executor exec;

    aeolus::executor_config ecfg{};
    ecfg.max_sources = 8U;
    ecfg.max_work_items = 128U;
    ecfg.max_timers = 4U;
    ecfg.default_policy = aeolus::execution_policy::bounded(32U, 0U);
    ecfg.sync = sync.ops();
    ecfg.clock = aeolus::hosted::steady_clock_ops();
    ecfg.wait = waiter.ops();

    if (exec.init(ecfg, storage) != aeolus::status::ok)
    {
        ++out.integrity_errors;
        return out;
    }

    std::atomic<std::uint64_t> cb_exec{0U};
    std::atomic<std::uint64_t> cb_cancel{0U};
    std::atomic<std::uint64_t> cancel_req{0U};

    auto s_cb = [](aeolus::source_id, aeolus::event_mask, void*) noexcept {};
    auto w_exec = [](aeolus::work_id, void* ctx) noexcept
    { static_cast<std::atomic<std::uint64_t>*>(ctx)->fetch_add(1U, std::memory_order_relaxed); };
    auto w_cancel = [](aeolus::work_id, void* ctx) noexcept
    { static_cast<std::atomic<std::uint64_t>*>(ctx)->fetch_add(1U, std::memory_order_relaxed); };

    struct cb_pair
    {
        std::atomic<std::uint64_t>* exec_cnt;
        std::atomic<std::uint64_t>* cancel_cnt;
    } pair{&cb_exec, &cb_cancel};

    auto w_exec_p = [](aeolus::work_id, void* raw) noexcept
    { static_cast<cb_pair*>(raw)->exec_cnt->fetch_add(1U, std::memory_order_relaxed); };
    auto w_cancel_p = [](aeolus::work_id, void* raw) noexcept
    { static_cast<cb_pair*>(raw)->cancel_cnt->fetch_add(1U, std::memory_order_relaxed); };
    [[maybe_unused]] const auto unused_exec = w_exec;
    [[maybe_unused]] const auto unused_cancel = w_cancel;

    aeolus::source_id sources[4]{};
    for (int i = 0; i < 4; ++i)
    {
        auto r = exec.register_source(s_cb);
        if (!r.ok())
        {
            ++out.integrity_errors;
            return out;
        }
        sources[i] = r.value();
    }

    std::atomic<bool> stop_flag{false};
    const auto start_tp = steady_clock::now();

    std::thread runner([&]() { [[maybe_unused]] const auto st = exec.run(); });

    std::vector<std::thread> producers;
    for (int t = 0; t < 3; ++t)
    {
        producers.emplace_back(
            [&, t]()
            {
                std::mt19937_64 rng(cfg.seed +
                                    (static_cast<std::uint64_t>(t) * std::uint64_t{1009U}));
                while (!stop_flag.load(std::memory_order_acquire))
                {
                    const std::uint64_t rval = rng();
                    [[maybe_unused]] const auto nst =
                        exec.notify(sources[rval & 3U], aeolus::events::k_ready);
                    auto wr = exec.post(aeolus::work_item{w_exec_p, w_cancel_p, &pair});
                    if (wr.ok() && ((rval % 7U) == 0U))
                    {
                        if (exec.cancel_work(wr.value()) == aeolus::status::ok)
                        {
                            cancel_req.fetch_add(1U, std::memory_order_relaxed);
                        }
                    }
                    std::this_thread::sleep_for(std::chrono::microseconds(200));
                }
            });
    }

    std::uint64_t next_cp = cfg.checkpoint_interval;
    while (true)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        const auto elapsed = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::seconds>(steady_clock::now() - start_tp)
                .count());
        const auto st = exec.stats();
        if (!check_invariants(st))
        {
            ++out.integrity_errors;
        }
        const std::uint64_t rss = read_rss_kb();
        if (rss > out.peak_rss_kb)
        {
            out.peak_rss_kb = rss;
        }
        if ((cfg.checkpoint_interval > 0U) && (elapsed >= next_cp))
        {
            write_checkpoint(cfg.campaign, elapsed, st, rss, out.integrity_errors);
            next_cp += cfg.checkpoint_interval;
        }
        if (elapsed >= cfg.seconds)
        {
            break;
        }
    }

    stop_flag.store(true, std::memory_order_release);
    for (auto& th : producers)
    {
        th.join();
    }
    [[maybe_unused]] const auto sst = exec.stop();
    runner.join();

    out.stats = exec.stats();
    if (!check_invariants(out.stats) || (out.stats.current_pending_work != 0U) ||
        (cb_exec.load() != out.stats.executed_work) ||
        (cb_cancel.load() != out.stats.cancelled_work))
    {
        ++out.integrity_errors;
    }
    out.custom_metric_a = cancel_req.load();
    out.custom_metric_b = cb_exec.load() + cb_cancel.load();
    out.elapsed_seconds = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(steady_clock::now() - start_tp).count());
    out.end_rss_kb = read_rss_kb();
    if (exec.deinit() != aeolus::status::ok)
    {
        ++out.integrity_errors;
    }
    return out;
}

// -----------------------------------------------------------------------------
// Campaign 3: Timers, missed deadlines, and wakeup races
// -----------------------------------------------------------------------------
campaign_outcome run_campaign_timers(const campaign_config& cfg)
{
    campaign_outcome out{};
    out.start_rss_kb = read_rss_kb();
    out.peak_rss_kb = out.start_rss_kb;
    out.custom_label_a = "oneshot_timers_registered";
    out.custom_label_b = "oneshot_timers_cancelled";

    aeolus::static_storage<4U, 32U, 64U> storage{};
    aeolus::hosted::mutex_sync sync;
    aeolus::hosted::cv_waiter waiter;
    aeolus::executor exec;

    aeolus::executor_config ecfg{};
    ecfg.max_sources = 4U;
    ecfg.max_work_items = 32U;
    ecfg.max_timers = 64U;
    ecfg.default_policy = aeolus::execution_policy::bounded(32U, 0U);
    ecfg.sync = sync.ops();
    ecfg.clock = aeolus::hosted::steady_clock_ops();
    ecfg.wait = waiter.ops();

    if (exec.init(ecfg, storage) != aeolus::status::ok)
    {
        ++out.integrity_errors;
        return out;
    }

    std::atomic<std::uint64_t> timer_cb_hits{0U};
    auto t_cb = [](const aeolus::timer_event&, void* ctx) noexcept
    { static_cast<std::atomic<std::uint64_t>*>(ctx)->fetch_add(1U, std::memory_order_relaxed); };

    // Persistent periodic timers (skip and catch-up).
    [[maybe_unused]] const auto pt1 = exec.register_relative_timer(
        5'000'000ULL, 5'000'000ULL, aeolus::timer_policy::periodic_skip, t_cb, &timer_cb_hits);
    [[maybe_unused]] const auto pt2 =
        exec.register_relative_timer(13'000'000ULL, 13'000'000ULL,
                                     aeolus::timer_policy::periodic_catch_up, t_cb, &timer_cb_hits);

    std::atomic<bool> stop_flag{false};
    std::atomic<std::uint64_t> reg_count{0U};
    std::atomic<std::uint64_t> cancel_count{0U};
    const auto start_tp = steady_clock::now();

    std::thread runner([&]() { [[maybe_unused]] const auto st = exec.run(); });

    // Churn thread rapidly registers and cancels short one-shot timers to stress wakeup races.
    std::thread churn(
        [&]()
        {
            std::mt19937_64 rng(cfg.seed ^ 0x55AA55AAULL);
            while (!stop_flag.load(std::memory_order_acquire))
            {
                const aeolus::duration_ns delay_ns = ((rng() % 20U) + 1U) * 1'000'000ULL;
                auto tr = exec.register_relative_timer(delay_ns, 0U, aeolus::timer_policy::one_shot,
                                                       t_cb, &timer_cb_hits);
                if (tr.ok())
                {
                    reg_count.fetch_add(1U, std::memory_order_relaxed);
                    if ((rng() % 3U) == 0U)
                    {
                        if (exec.cancel_timer(tr.value()) == aeolus::status::ok)
                        {
                            cancel_count.fetch_add(1U, std::memory_order_relaxed);
                        }
                    }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        });

    std::uint64_t next_cp = cfg.checkpoint_interval;
    while (true)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        const auto elapsed = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::seconds>(steady_clock::now() - start_tp)
                .count());
        const auto st = exec.stats();
        if (!check_invariants(st))
        {
            ++out.integrity_errors;
        }
        const std::uint64_t rss = read_rss_kb();
        if (rss > out.peak_rss_kb)
        {
            out.peak_rss_kb = rss;
        }
        if ((cfg.checkpoint_interval > 0U) && (elapsed >= next_cp))
        {
            write_checkpoint(cfg.campaign, elapsed, st, rss, out.integrity_errors);
            next_cp += cfg.checkpoint_interval;
        }
        if (elapsed >= cfg.seconds)
        {
            break;
        }
    }

    stop_flag.store(true, std::memory_order_release);
    churn.join();
    [[maybe_unused]] const auto sst = exec.stop();
    runner.join();

    out.stats = exec.stats();
    if (!check_invariants(out.stats) || (timer_cb_hits.load() != out.stats.timers_fired))
    {
        ++out.integrity_errors;
    }
    out.custom_metric_a = reg_count.load();
    out.custom_metric_b = cancel_count.load();
    out.elapsed_seconds = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(steady_clock::now() - start_tp).count());
    out.end_rss_kb = read_rss_kb();
    if (exec.deinit() != aeolus::status::ok)
    {
        ++out.integrity_errors;
    }
    return out;
}

// -----------------------------------------------------------------------------
// Campaign 4: Desktop I/O (Linux epoll), lifecycle, and resource recovery
// -----------------------------------------------------------------------------
campaign_outcome run_campaign_desktop_io([[maybe_unused]] const campaign_config& cfg)
{
    campaign_outcome out{};
    out.start_rss_kb = read_rss_kb();
    out.peak_rss_kb = out.start_rss_kb;
    out.custom_label_a = "pipe_bytes_transferred";
    out.custom_label_b = "fd_churn_cycles";

#if !defined(__linux__)
    ++out.integrity_errors;
    return out;
#else
    aeolus::static_storage<16U, 64U, 8U> exec_storage{};
    aeolus::linux_platform::static_epoll_storage<16U> epoll_storage{};
    aeolus::hosted::mutex_sync sync;
    aeolus::linux_platform::epoll_reactor reactor;
    aeolus::executor exec;

    aeolus::executor_config ecfg{};
    ecfg.max_sources = 16U;
    ecfg.max_work_items = 64U;
    ecfg.max_timers = 8U;
    ecfg.default_policy = aeolus::execution_policy::bounded(32U, 0U);
    ecfg.sync = sync.ops();
    ecfg.clock = aeolus::linux_platform::monotonic_clock_ops();
    ecfg.wait = reactor.ops();

    if ((exec.init(ecfg, exec_storage) != aeolus::status::ok) ||
        (reactor.init(exec, epoll_storage) != aeolus::status::ok))
    {
        ++out.integrity_errors;
        return out;
    }

    int persistent_pipe[2]{-1, -1};
    if (pipe(persistent_pipe) != 0)
    {
        ++out.integrity_errors;
        return out;
    }
    fcntl(persistent_pipe[0], F_SETFL, fcntl(persistent_pipe[0], F_GETFL, 0) | O_NONBLOCK);
    fcntl(persistent_pipe[1], F_SETFL, fcntl(persistent_pipe[1], F_GETFL, 0) | O_NONBLOCK);

    struct io_state
    {
        int read_fd = -1;
        std::atomic<std::uint64_t> bytes_read{0U};
    } io{persistent_pipe[0], {0U}};

    auto on_pipe = [](aeolus::source_id, aeolus::event_mask ev, void* raw) noexcept
    {
        auto* s = static_cast<io_state*>(raw);
        if ((ev & aeolus::events::k_readable) != 0U)
        {
            char buf[64]{};
            while (true)
            {
                const ssize_t n = read(s->read_fd, buf, sizeof(buf));
                if (n <= 0)
                {
                    break;
                }
                s->bytes_read.fetch_add(static_cast<std::uint64_t>(n), std::memory_order_relaxed);
            }
        }
    };

    auto watch_res = reactor.watch_fd(persistent_pipe[0], aeolus::events::k_readable, on_pipe, &io);
    if (!watch_res.ok())
    {
        ++out.integrity_errors;
        close(persistent_pipe[0]);
        close(persistent_pipe[1]);
        return out;
    }

    std::atomic<bool> stop_flag{false};
    std::atomic<std::uint64_t> churn_cycles{0U};
    const auto start_tp = steady_clock::now();

    std::thread runner([&]() { [[maybe_unused]] const auto st = exec.run(); });

    std::thread io_driver(
        [&]()
        {
            const char payload[16] = "aeolus-io-frame";
            auto noop_cb = [](aeolus::source_id, aeolus::event_mask, void*) noexcept {};
            std::uint64_t iter = 0U;
            while (!stop_flag.load(std::memory_order_acquire))
            {
                ++iter;
                [[maybe_unused]] const ssize_t wn =
                    write(persistent_pipe[1], payload, sizeof(payload));

                // Periodically create, watch, unwatch, and close ephemeral pipes to exercise fd
                // reuse.
                if ((iter % 25U) == 0U)
                {
                    int ep[2]{-1, -1};
                    if (pipe(ep) == 0)
                    {
                        fcntl(ep[0], F_SETFL, fcntl(ep[0], F_GETFL, 0) | O_NONBLOCK);
                        auto w = reactor.watch_fd(ep[0], aeolus::events::k_readable, noop_cb);
                        if (w.ok())
                        {
                            [[maybe_unused]] const auto ust = reactor.unwatch_fd(w.value());
                            churn_cycles.fetch_add(1U, std::memory_order_relaxed);
                        }
                        close(ep[0]);
                        close(ep[1]);
                    }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        });

    std::uint64_t next_cp = cfg.checkpoint_interval;
    while (true)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        const auto elapsed = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::seconds>(steady_clock::now() - start_tp)
                .count());
        const auto st = exec.stats();
        if (!check_invariants(st))
        {
            ++out.integrity_errors;
        }
        const std::uint64_t rss = read_rss_kb();
        if (rss > out.peak_rss_kb)
        {
            out.peak_rss_kb = rss;
        }
        if ((cfg.checkpoint_interval > 0U) && (elapsed >= next_cp))
        {
            write_checkpoint(cfg.campaign, elapsed, st, rss, out.integrity_errors);
            next_cp += cfg.checkpoint_interval;
        }
        if (elapsed >= cfg.seconds)
        {
            break;
        }
    }

    stop_flag.store(true, std::memory_order_release);
    io_driver.join();
    [[maybe_unused]] const auto ust = reactor.unwatch_fd(watch_res.value());
    [[maybe_unused]] const auto sst = exec.stop();
    runner.join();

    close(persistent_pipe[0]);
    close(persistent_pipe[1]);

    out.stats = exec.stats();
    if (!check_invariants(out.stats) || (out.stats.current_pending_work != 0U) ||
        (io.bytes_read.load() == 0U))
    {
        ++out.integrity_errors;
    }
    out.custom_metric_a = io.bytes_read.load();
    out.custom_metric_b = churn_cycles.load();
    out.elapsed_seconds = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(steady_clock::now() - start_tp).count());
    out.end_rss_kb = read_rss_kb();
    if ((reactor.deinit() != aeolus::status::ok) || (exec.deinit() != aeolus::status::ok))
    {
        ++out.integrity_errors;
    }
    return out;
#endif
}

// -----------------------------------------------------------------------------
// Campaign 5: Targeted Linux epoll signal interruption, deadlines, bursts & wakeup accounting
// -----------------------------------------------------------------------------
#if defined(__linux__)
std::atomic<std::uint64_t> g_endurance_sigusr1_count{0U};

void endurance_sigusr1_handler(int /*signo*/) noexcept
{
    g_endurance_sigusr1_count.fetch_add(1U, std::memory_order_relaxed);
}
#endif

campaign_outcome run_campaign_linux_epoll_signal(const campaign_config& cfg)
{
    campaign_outcome out{};
    out.start_rss_kb = read_rss_kb();
    out.peak_rss_kb = out.start_rss_kb;
    out.custom_label_a = "sigusr1_interrupts";
    out.custom_label_b = "deadline_checks";

#if !defined(__linux__)
    (void)cfg;
    out.integrity_errors = 1U;
    return out;
#else
    g_endurance_sigusr1_count.store(0U, std::memory_order_release);
    struct sigaction sa{};
    struct sigaction prev_sa{};
    sa.sa_handler = &endurance_sigusr1_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0; // Omit SA_RESTART so epoll_wait genuinely observes EINTR.
    if (sigaction(SIGUSR1, &sa, &prev_sa) != 0)
    {
        ++out.integrity_errors;
        return out;
    }

    aeolus::static_storage<16U, 256U, 16U> exec_storage{};
    aeolus::linux_platform::static_epoll_storage<8U> epoll_storage{};
    aeolus::hosted::mutex_sync sync;
    aeolus::linux_platform::epoll_reactor reactor;
    aeolus::executor exec;

    aeolus::executor_config ecfg{};
    ecfg.max_sources = 16U;
    ecfg.max_work_items = 256U;
    ecfg.max_timers = 16U;
    ecfg.sync = sync.ops();
    ecfg.clock = aeolus::linux_platform::monotonic_clock_ops();
    ecfg.wait = reactor.ops();

    if ((exec.init(ecfg, exec_storage) != aeolus::status::ok) ||
        (reactor.init(exec, epoll_storage) != aeolus::status::ok))
    {
        sigaction(SIGUSR1, &prev_sa, nullptr);
        ++out.integrity_errors;
        return out;
    }

    struct signal_ctx
    {
        aeolus::executor* exec = nullptr;
        std::atomic<std::uint64_t> burst_callbacks{0U};
        std::atomic<std::uint64_t> work_executed{0U};
        std::atomic<std::uint64_t> work_cancelled{0U};
        std::atomic<std::uint64_t> deadline_checks{0U};
        std::atomic<std::uint64_t> deadline_overruns{0U};
        aeolus::timestamp_ns last_tick_ns = 0U;
    } sctx{};
    sctx.exec = &exec;
    sctx.last_tick_ns = ecfg.clock.now_ns(ecfg.clock.context);

    auto burst_src_res = exec.register_source(
        [](aeolus::source_id, aeolus::event_mask, void* raw) noexcept
        {
            static_cast<signal_ctx*>(raw)->burst_callbacks.fetch_add(1U, std::memory_order_relaxed);
        },
        &sctx);
    if (!burst_src_res.ok())
    {
        sigaction(SIGUSR1, &prev_sa, nullptr);
        ++out.integrity_errors;
        return out;
    }
    const aeolus::source_id burst_src = burst_src_res.value();

    // Periodic 50 ms deadline timer — verifies EINTR never livelocks or stalls absolute deadlines.
    auto tick_timer = exec.register_relative_timer(
        50'000'000ULL, 50'000'000ULL, aeolus::timer_policy::periodic_skip,
        [](const aeolus::timer_event& /*ev*/, void* raw) noexcept
        {
            auto* c = static_cast<signal_ctx*>(raw);
            const aeolus::timestamp_ns now_ns =
                aeolus::linux_platform::monotonic_clock_ops().now_ns(nullptr);
            if ((c->last_tick_ns != 0U) && (now_ns > c->last_tick_ns))
            {
                const std::uint64_t delta_ns = now_ns - c->last_tick_ns;
                if (delta_ns > 500'000'000ULL)
                {
                    c->deadline_overruns.fetch_add(1U, std::memory_order_relaxed);
                }
            }
            c->last_tick_ns = now_ns;
            c->deadline_checks.fetch_add(1U, std::memory_order_relaxed);
        },
        &sctx);
    if (!tick_timer.ok())
    {
        sigaction(SIGUSR1, &prev_sa, nullptr);
        ++out.integrity_errors;
        return out;
    }

    const pthread_t exec_tid = pthread_self();
    const auto start_tp = steady_clock::now();
    const auto end_tp = start_tp + std::chrono::seconds(cfg.seconds);
    std::atomic<bool> stop_threads{false};
    std::atomic<std::uint64_t> producer_accepted{0U};

    // Signal interrupter thread: fires SIGUSR1 every 12 ms while executor sleeps in epoll_wait.
    std::thread sig_thread(
        [&]()
        {
            while (!stop_threads.load(std::memory_order_acquire))
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(12));
                if (!stop_threads.load(std::memory_order_acquire))
                {
                    pthread_kill(exec_tid, SIGUSR1);
                }
            }
        });

    // Producer thread: alternates between idle gaps (forcing real epoll_wait sleeps & eventfd
    // wakeups) and notification + deferred-work + cancellation bursts.
    std::thread prod_thread(
        [&]()
        {
            std::mt19937_64 rng(cfg.seed ^ 0x516E4A11ULL);
            auto work_exec = [](aeolus::work_id, void* raw) noexcept
            {
                static_cast<signal_ctx*>(raw)->work_executed.fetch_add(1U,
                                                                       std::memory_order_relaxed);
            };
            auto work_cancel = [](aeolus::work_id, void* raw) noexcept
            {
                static_cast<signal_ctx*>(raw)->work_cancelled.fetch_add(1U,
                                                                        std::memory_order_relaxed);
            };

            while (!stop_threads.load(std::memory_order_acquire))
            {
                // Idle gap so executor transitions into epoll_wait sleep.
                std::this_thread::sleep_for(std::chrono::milliseconds(8 + (rng() % 20U)));
                if (stop_threads.load(std::memory_order_acquire))
                {
                    break;
                }

                // Coalescing notification burst (exercises eventfd wakeup coalescing).
                const std::uint32_t notif_burst = 1U + static_cast<std::uint32_t>(rng() % 16U);
                for (std::uint32_t i = 0U; i < notif_burst; ++i)
                {
                    [[maybe_unused]] const auto nst =
                        exec.notify(burst_src, aeolus::events::k_ready);
                }

                // Deferred work burst with occasional cancellations.
                const std::uint32_t work_burst = 1U + static_cast<std::uint32_t>(rng() % 12U);
                for (std::uint32_t i = 0U; i < work_burst; ++i)
                {
                    const auto wres = exec.post(aeolus::work_item{work_exec, work_cancel, &sctx});
                    if (wres.ok())
                    {
                        producer_accepted.fetch_add(1U, std::memory_order_relaxed);
                        if ((rng() % 9U) == 0U)
                        {
                            [[maybe_unused]] const auto cst = exec.cancel_work(wres.value());
                        }
                    }
                }
            }
        });

    auto next_ckpt = start_tp + std::chrono::seconds(cfg.checkpoint_interval);
    const aeolus::execution_policy pol = aeolus::execution_policy::bounded(32U, 0U);

    while (steady_clock::now() < end_tp)
    {
        const auto pr = exec.run_once(pol);
        if (pr.code != aeolus::status::ok)
        {
            ++out.integrity_errors;
            break;
        }
        if ((reactor.wake_health() != aeolus::status::ok) || (reactor.wake_error_count() != 0U))
        {
            ++out.integrity_errors;
            break;
        }

        const auto now = steady_clock::now();
        if (now >= next_ckpt)
        {
            const auto elapsed_s = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::seconds>(now - start_tp).count());
            const std::uint64_t rss = read_rss_kb();
            if (rss > out.peak_rss_kb)
            {
                out.peak_rss_kb = rss;
            }
            const auto st = exec.stats();
            if (!check_invariants(st))
            {
                ++out.integrity_errors;
            }
            write_checkpoint(cfg.campaign, elapsed_s, st, rss, out.integrity_errors);
            next_ckpt += std::chrono::seconds(cfg.checkpoint_interval);
        }
    }

    stop_threads.store(true, std::memory_order_release);
    prod_thread.join();
    sig_thread.join();

    // Drain remaining accepted work cleanly.
    while (exec.poll(pol).operations_executed > 0U)
    {
    }
    [[maybe_unused]] const auto cst = exec.cancel_timer(tick_timer.value());
    [[maybe_unused]] const auto ust = exec.unregister_source(burst_src);

    out.stats = exec.stats();
    const std::uint64_t total_terminal = sctx.work_executed.load(std::memory_order_acquire) +
                                         sctx.work_cancelled.load(std::memory_order_acquire);
    if (!check_invariants(out.stats) || (out.stats.current_pending_work != 0U) ||
        (total_terminal != producer_accepted.load(std::memory_order_acquire)) ||
        (sctx.deadline_overruns.load(std::memory_order_acquire) != 0U) ||
        (reactor.wake_health() != aeolus::status::ok) || (reactor.wake_error_count() != 0U) ||
        (g_endurance_sigusr1_count.load(std::memory_order_acquire) == 0U))
    {
        ++out.integrity_errors;
    }

    out.custom_metric_a = g_endurance_sigusr1_count.load(std::memory_order_acquire);
    out.custom_metric_b = sctx.deadline_checks.load(std::memory_order_acquire);
    out.elapsed_seconds = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(steady_clock::now() - start_tp).count());
    out.end_rss_kb = read_rss_kb();
    if (out.end_rss_kb > out.peak_rss_kb)
    {
        out.peak_rss_kb = out.end_rss_kb;
    }

    if ((reactor.deinit() != aeolus::status::ok) || (exec.deinit() != aeolus::status::ok))
    {
        ++out.integrity_errors;
    }
    sigaction(SIGUSR1, &prev_sa, nullptr);
    return out;
#endif
}

} // namespace

int main(int argc, char** argv)
{
    campaign_config cfg{};
    for (int i = 1; i < argc; ++i)
    {
        const std::string arg = argv[i];
        auto next_val = [&](std::string& dst) -> bool
        {
            if ((i + 1) >= argc)
            {
                return false;
            }
            dst = argv[++i];
            return true;
        };

        std::string val;
        if ((arg == "--campaign") && next_val(val))
        {
            cfg.campaign = val;
        }
        else if ((arg == "--seconds") && next_val(val))
        {
            cfg.seconds = std::strtoull(val.c_str(), nullptr, 10);
        }
        else if ((arg == "--seed") && next_val(val))
        {
            cfg.seed = std::strtoull(val.c_str(), nullptr, 10);
        }
        else if ((arg == "--checkpoint-interval") && next_val(val))
        {
            cfg.checkpoint_interval = std::strtoull(val.c_str(), nullptr, 10);
        }
        else if ((arg == "--manifest") && next_val(val))
        {
            cfg.manifest_path = val;
        }
        else if ((arg == "--report") && next_val(val))
        {
            cfg.report_path = val;
        }
        else if ((arg == "--commit") && next_val(val))
        {
            cfg.commit_sha = val;
        }
    }

    const std::string started_utc = utc_now_iso();
    if (!cfg.manifest_path.empty())
    {
        std::ofstream mf(cfg.manifest_path);
        mf << "campaign=" << cfg.campaign << "\n";
        mf << "commit=" << cfg.commit_sha << "\n";
        mf << "version=" << aeolus::k_version_string << "\n";
        mf << "target_seconds=" << cfg.seconds << "\n";
        mf << "seed=" << cfg.seed << "\n";
        mf << "checkpoint_interval=" << cfg.checkpoint_interval << "\n";
        mf << "started_utc=" << started_utc << "\n";
    }

    std::printf("[%s] starting endurance campaign=%s seconds=%llu seed=%llu commit=%s\n",
                started_utc.c_str(), cfg.campaign.c_str(),
                static_cast<unsigned long long>(cfg.seconds),
                static_cast<unsigned long long>(cfg.seed), cfg.commit_sha.c_str());
    std::fflush(stdout);

    campaign_outcome out{};
    if (cfg.campaign == "daq")
    {
        out = run_campaign_daq(cfg);
    }
    else if (cfg.campaign == "concurrent")
    {
        out = run_campaign_concurrent(cfg);
    }
    else if (cfg.campaign == "timers")
    {
        out = run_campaign_timers(cfg);
    }
    else if (cfg.campaign == "desktop-io")
    {
        out = run_campaign_desktop_io(cfg);
    }
    else if (cfg.campaign == "linux-epoll-signal")
    {
        out = run_campaign_linux_epoll_signal(cfg);
    }
    else
    {
        std::fprintf(stderr, "Unknown campaign: %s\n", cfg.campaign.c_str());
        return 2;
    }

    const std::string completed_utc = utc_now_iso();
    const bool passed = (out.integrity_errors == 0U);

    if (!cfg.report_path.empty())
    {
        std::ofstream rf(cfg.report_path);
        rf << "campaign=" << cfg.campaign << "\n";
        rf << "commit=" << cfg.commit_sha << "\n";
        rf << "started_utc=" << started_utc << "\n";
        rf << "completed_utc=" << completed_utc << "\n";
        rf << "elapsed_seconds=" << out.elapsed_seconds << "\n";
        rf << "accepted_work=" << out.stats.accepted_work << "\n";
        rf << "executed_work=" << out.stats.executed_work << "\n";
        rf << "cancelled_work=" << out.stats.cancelled_work << "\n";
        rf << "rejected_work=" << out.stats.rejected_work << "\n";
        rf << "pending_work=" << out.stats.current_pending_work << "\n";
        rf << "notifications_posted=" << out.stats.notifications_posted << "\n";
        rf << "notifications_coalesced=" << out.stats.notifications_coalesced << "\n";
        rf << "notifications_dispatched=" << out.stats.notifications_dispatched << "\n";
        rf << "timers_fired=" << out.stats.timers_fired << "\n";
        rf << "timers_missed_periods=" << out.stats.timers_missed_periods << "\n";
        rf << "wakeups_issued=" << out.stats.wakeups_issued << "\n";
        rf << "wakeups_elided=" << out.stats.wakeups_elided << "\n";
        rf << "start_rss_kb=" << out.start_rss_kb << "\n";
        rf << "peak_rss_kb=" << out.peak_rss_kb << "\n";
        rf << "end_rss_kb=" << out.end_rss_kb << "\n";
        rf << out.custom_label_a << "=" << out.custom_metric_a << "\n";
        rf << out.custom_label_b << "=" << out.custom_metric_b << "\n";
        rf << "integrity_errors=" << out.integrity_errors << "\n";
        rf << "verdict=" << (passed ? "PASS" : "FAIL") << "\n";
    }

    std::printf(
        "[%s] completed campaign=%s elapsed_s=%llu accepted=%llu executed=%llu cancelled=%llu "
        "rejected=%llu notif_disp=%llu timers=%llu rss_kb=%llu->%llu (peak %llu) %s=%llu %s=%llu "
        "errors=%llu -> %s\n",
        completed_utc.c_str(), cfg.campaign.c_str(),
        static_cast<unsigned long long>(out.elapsed_seconds),
        static_cast<unsigned long long>(out.stats.accepted_work),
        static_cast<unsigned long long>(out.stats.executed_work),
        static_cast<unsigned long long>(out.stats.cancelled_work),
        static_cast<unsigned long long>(out.stats.rejected_work),
        static_cast<unsigned long long>(out.stats.notifications_dispatched),
        static_cast<unsigned long long>(out.stats.timers_fired),
        static_cast<unsigned long long>(out.start_rss_kb),
        static_cast<unsigned long long>(out.end_rss_kb),
        static_cast<unsigned long long>(out.peak_rss_kb), out.custom_label_a.c_str(),
        static_cast<unsigned long long>(out.custom_metric_a), out.custom_label_b.c_str(),
        static_cast<unsigned long long>(out.custom_metric_b),
        static_cast<unsigned long long>(out.integrity_errors), passed ? "PASS" : "FAIL");
    std::fflush(stdout);

    return passed ? 0 : 1;
}
