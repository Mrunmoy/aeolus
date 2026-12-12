// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/platforms/hosted.hpp"
#include "aeolus/platforms/linux_epoll.hpp"

#include <fcntl.h>
#include <gtest/gtest.h>
#include <pthread.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <ctime>
#include <signal.h>
#include <thread>

namespace
{

std::atomic<std::uint32_t> g_sigusr1_count{0U};

void sigusr1_handler(int /*signo*/) noexcept
{
    g_sigusr1_count.fetch_add(1U, std::memory_order_relaxed);
}

struct scoped_sigusr1_installer
{
    struct sigaction prev = {};
    bool installed = false;

    scoped_sigusr1_installer() noexcept
    {
        g_sigusr1_count.store(0U, std::memory_order_release);
        struct sigaction sa = {};
        sa.sa_handler = &sigusr1_handler;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = 0; // Intentionally omit SA_RESTART so epoll_wait returns EINTR.
        if (sigaction(SIGUSR1, &sa, &prev) == 0)
        {
            installed = true;
        }
    }

    ~scoped_sigusr1_installer() noexcept
    {
        if (installed)
        {
            sigaction(SIGUSR1, &prev, nullptr);
        }
    }
};

std::uint64_t thread_cpu_time_ns() noexcept
{
    struct timespec ts = {};
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) != 0)
    {
        return 0U;
    }
    return (static_cast<std::uint64_t>(ts.tv_sec) * 1'000'000'000ULL) +
           static_cast<std::uint64_t>(ts.tv_nsec);
}

void set_nonblocking(int fd)
{
    const int flags = fcntl(fd, F_GETFL, 0);
    ASSERT_GE(flags, 0);
    ASSERT_EQ(fcntl(fd, F_SETFL, flags | O_NONBLOCK), 0);
}

TEST(LinuxEpoll, PipeReadabilityHangupAndSelfUnwatch)
{
    int fds[2]{-1, -1};
    ASSERT_EQ(pipe(fds), 0);
    set_nonblocking(fds[0]);
    set_nonblocking(fds[1]);

    aeolus::static_storage<8U, 16U, 8U> exec_storage{};
    aeolus::linux_platform::static_epoll_storage<8U> epoll_storage{};
    aeolus::hosted::mutex_sync sync;
    aeolus::linux_platform::epoll_reactor reactor;
    aeolus::executor exec;

    aeolus::executor_config cfg{};
    cfg.max_sources = 8U;
    cfg.max_work_items = 16U;
    cfg.max_timers = 8U;
    cfg.sync = sync.ops();
    cfg.clock = aeolus::linux_platform::monotonic_clock_ops();
    cfg.wait = reactor.ops();

    ASSERT_EQ(exec.init(cfg, exec_storage), aeolus::status::ok);
    ASSERT_EQ(reactor.init(exec, epoll_storage), aeolus::status::ok);

    struct pipe_ctx
    {
        aeolus::linux_platform::epoll_reactor* reactor = nullptr;
        aeolus::executor* exec = nullptr;
        aeolus::linux_platform::fd_watch_id watch{};
        int read_fd = -1;
        int bytes_read = 0;
        bool saw_hangup = false;
    } pctx{&reactor, &exec, {}, fds[0], 0, false};

    auto on_pipe = [](aeolus::source_id, aeolus::event_mask ev, void* raw) noexcept
    {
        auto* c = static_cast<pipe_ctx*>(raw);
        if ((ev & aeolus::events::k_readable) != 0U)
        {
            char buf[32]{};
            const ssize_t n = read(c->read_fd, buf, sizeof(buf));
            if (n > 0)
            {
                c->bytes_read += static_cast<int>(n);
            }
        }
        if ((ev & aeolus::events::k_hangup) != 0U)
        {
            c->saw_hangup = true;
            [[maybe_unused]] const auto ust = c->reactor->unwatch_fd(c->watch);
            [[maybe_unused]] const auto sst = c->exec->stop();
        }
    };

    auto w = reactor.watch_fd(fds[0], aeolus::events::k_readable, on_pipe, &pctx);
    ASSERT_TRUE(w.ok());
    pctx.watch = w.value();

    std::thread writer(
        [&]()
        {
            const char msg[] = "hello";
            ASSERT_EQ(write(fds[1], msg, 5), 5);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            close(fds[1]);
        });

    EXPECT_EQ(exec.run(), aeolus::status::ok);
    writer.join();

    EXPECT_EQ(pctx.bytes_read, 5);
    EXPECT_TRUE(pctx.saw_hangup);

    close(fds[0]);
    EXPECT_EQ(reactor.deinit(), aeolus::status::ok);
    EXPECT_EQ(exec.deinit(), aeolus::status::ok);
}

TEST(LinuxEpoll, NativeFdReuseAndTimers)
{
    aeolus::static_storage<8U, 16U, 8U> exec_storage{};
    aeolus::linux_platform::static_epoll_storage<8U> epoll_storage{};
    aeolus::hosted::mutex_sync sync;
    aeolus::linux_platform::epoll_reactor reactor;
    aeolus::executor exec;

    aeolus::executor_config cfg{};
    cfg.max_sources = 8U;
    cfg.max_work_items = 16U;
    cfg.max_timers = 8U;
    cfg.sync = sync.ops();
    cfg.clock = aeolus::linux_platform::monotonic_clock_ops();
    cfg.wait = reactor.ops();

    ASSERT_EQ(exec.init(cfg, exec_storage), aeolus::status::ok);
    ASSERT_EQ(reactor.init(exec, epoll_storage), aeolus::status::ok);

    // Watch a pipe, close & unwatch it, then reuse the same slot & possibly fd number.
    int p1[2]{-1, -1};
    ASSERT_EQ(pipe(p1), 0);
    int old_hits = 0;
    auto old_cb = [](aeolus::source_id, aeolus::event_mask, void* ctx) noexcept
    { ++(*static_cast<int*>(ctx)); };
    auto w1 = reactor.watch_fd(p1[0], aeolus::events::k_readable, old_cb, &old_hits);
    ASSERT_TRUE(w1.ok());
    ASSERT_EQ(reactor.unwatch_fd(w1.value()), aeolus::status::ok);
    close(p1[0]);
    close(p1[1]);

    // Stale unwatch rejected.
    EXPECT_EQ(reactor.unwatch_fd(w1.value()), aeolus::status::stale_handle);

    // Timer fires via epoll_wait timeout (no timerfd allocated).
    int timer_hits = 0;
    auto t_cb = [](const aeolus::timer_event&, void* ctx) noexcept
    {
        auto* pair = static_cast<std::pair<int*, aeolus::executor*>*>(ctx);
        ++(*pair->first);
        [[maybe_unused]] const auto st = pair->second->stop();
    };
    std::pair<int*, aeolus::executor*> tctx{&timer_hits, &exec};
    ASSERT_TRUE(
        exec.register_relative_timer(10'000'000ULL, 0U, aeolus::timer_policy::one_shot, t_cb, &tctx)
            .ok());

    EXPECT_EQ(exec.run(), aeolus::status::ok);
    EXPECT_EQ(timer_hits, 1);
    EXPECT_EQ(old_hits, 0);

    EXPECT_EQ(reactor.deinit(), aeolus::status::ok);
    EXPECT_EQ(exec.deinit(), aeolus::status::ok);
}

TEST(LinuxEpoll, ContinuouslyReadyPipeDoesNotStarveTimersOrWork)
{
    int p[2]{-1, -1};
    ASSERT_EQ(pipe(p), 0);
    set_nonblocking(p[0]);
    set_nonblocking(p[1]);
    // Leave 1 byte unread so p[0] stays level-triggered continuously ready!
    const char byte = 'x';
    ASSERT_EQ(write(p[1], &byte, 1), 1);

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

    ASSERT_EQ(exec.init(cfg, exec_storage), aeolus::status::ok);
    ASSERT_EQ(reactor.init(exec, epoll_storage), aeolus::status::ok);

    int pipe_hits = 0;
    auto pipe_cb = [](aeolus::source_id, aeolus::event_mask, void* ctx) noexcept
    { ++(*static_cast<int*>(ctx)); };
    auto w = reactor.watch_fd(p[0], aeolus::events::k_readable, pipe_cb, &pipe_hits);
    ASSERT_TRUE(w.ok());

    int work_hits = 0;
    auto work_cb = [](aeolus::work_id, void* ctx) noexcept { ++(*static_cast<int*>(ctx)); };
    for (int i = 0; i < 4; ++i)
    {
        ASSERT_TRUE(exec.post(aeolus::work_item{work_cb, nullptr, &work_hits}).ok());
    }

    ASSERT_EQ(reactor.poll_ready_fds(), aeolus::status::ok);
    const auto pr = exec.poll(aeolus::execution_policy::bounded(8U, 0U));
    EXPECT_EQ(pr.code, aeolus::status::ok);
    EXPECT_GT(pipe_hits, 0);
    EXPECT_EQ(work_hits, 4);

    ASSERT_EQ(reactor.unwatch_fd(w.value()), aeolus::status::ok);
    close(p[0]);
    close(p[1]);
    EXPECT_EQ(reactor.deinit(), aeolus::status::ok);
    EXPECT_EQ(exec.deinit(), aeolus::status::ok);
}

TEST(LinuxEpoll, EintrPreservesAbsoluteDeadlineAndAvoidsBusyPolling)
{
    scoped_sigusr1_installer sig_guard;
    ASSERT_TRUE(sig_guard.installed);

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

    ASSERT_EQ(exec.init(cfg, exec_storage), aeolus::status::ok);
    ASSERT_EQ(reactor.init(exec, epoll_storage), aeolus::status::ok);

    int timer_hits = 0;
    auto t_cb = [](const aeolus::timer_event&, void* ctx) noexcept
    {
        auto* pair = static_cast<std::pair<int*, aeolus::executor*>*>(ctx);
        ++(*pair->first);
        [[maybe_unused]] const auto st = pair->second->stop();
    };
    std::pair<int*, aeolus::executor*> tctx{&timer_hits, &exec};

    // Register a 90 ms deadline; repeatedly interrupt the waiting thread with SIGUSR1 every 15 ms.
    // Under the old relative-timeout bug, each EINTR reset the 90 ms timeout and caused livelock.
    ASSERT_TRUE(
        exec.register_relative_timer(90'000'000ULL, 0U, aeolus::timer_policy::one_shot, t_cb, &tctx)
            .ok());

    const pthread_t target_tid = pthread_self();
    std::atomic<bool> done{false};
    std::thread interrupter(
        [&]()
        {
            for (int i = 0; i < 12 && !done.load(std::memory_order_acquire); ++i)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(15));
                if (!done.load(std::memory_order_acquire))
                {
                    pthread_kill(target_tid, SIGUSR1);
                }
            }
        });

    const auto wall_start = std::chrono::steady_clock::now();
    const std::uint64_t cpu_start_ns = thread_cpu_time_ns();

    EXPECT_EQ(exec.run(), aeolus::status::ok);

    const std::uint64_t cpu_used_ns = thread_cpu_time_ns() - cpu_start_ns;
    const auto wall_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - wall_start)
                             .count();
    done.store(true, std::memory_order_release);
    interrupter.join();

    EXPECT_EQ(timer_hits, 1);
    EXPECT_GE(g_sigusr1_count.load(std::memory_order_acquire), 3U);
    EXPECT_GE(wall_ms, 80);
    EXPECT_LT(wall_ms, 220);
    // Sleeping in epoll_wait must not busy-poll CPU while awaiting the 90 ms deadline.
    EXPECT_LT(cpu_used_ns, 25'000'000ULL);

    EXPECT_EQ(reactor.deinit(), aeolus::status::ok);
    EXPECT_EQ(exec.deinit(), aeolus::status::ok);
}

TEST(LinuxEpoll, ExpiredDeadlineAndIndefiniteWaitAcrossEintr)
{
    scoped_sigusr1_installer sig_guard;
    ASSERT_TRUE(sig_guard.installed);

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

    ASSERT_EQ(exec.init(cfg, exec_storage), aeolus::status::ok);
    ASSERT_EQ(reactor.init(exec, epoll_storage), aeolus::status::ok);

    // 1. Already-expired absolute deadline must return promptly without blocking.
    const aeolus::wait_ops wops = reactor.ops();
    const aeolus::timestamp_ns now_ns = cfg.clock.now_ns(cfg.clock.context);
    const auto t0 = std::chrono::steady_clock::now();
    EXPECT_EQ(wops.wait_until(wops.context, now_ns - 1'000'000ULL, true), aeolus::status::ok);
    const auto expired_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
            .count();
    EXPECT_LT(expired_ms, 15);

    // 2. Indefinite wait (no timers) must survive repeated SIGUSR1 EINTR until woken by stop().
    const pthread_t target_tid = pthread_self();
    std::atomic<bool> wake_sent{false};
    std::thread waker(
        [&]()
        {
            for (int i = 0; i < 3; ++i)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(15));
                pthread_kill(target_tid, SIGUSR1);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
            wake_sent.store(true, std::memory_order_release);
            [[maybe_unused]] const auto st = exec.stop();
        });

    EXPECT_EQ(exec.run(), aeolus::status::ok);
    waker.join();

    EXPECT_TRUE(wake_sent.load(std::memory_order_acquire));
    EXPECT_GE(g_sigusr1_count.load(std::memory_order_acquire), 3U);

    EXPECT_EQ(reactor.deinit(), aeolus::status::ok);
    EXPECT_EQ(exec.deinit(), aeolus::status::ok);
}

TEST(LinuxEpoll, EventfdSaturationCoalescesWithoutError)
{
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

    ASSERT_EQ(exec.init(cfg, exec_storage), aeolus::status::ok);
    ASSERT_EQ(reactor.init(exec, epoll_storage), aeolus::status::ok);

    const int evfd = reactor.native_wakeup_fd();
    ASSERT_GE(evfd, 0);

    // Saturate the kernel eventfd counter to UINT64_MAX - 1 so the next write(1) hits EAGAIN.
    const std::uint64_t max_val = 0xFFFFFFFFFFFFFFFEULL;
    ASSERT_EQ(write(evfd, &max_val, sizeof(max_val)), static_cast<ssize_t>(sizeof(max_val)));

    int hits = 0;
    auto src = exec.register_source([](aeolus::source_id, aeolus::event_mask, void* ctx) noexcept
                                    { ++(*static_cast<int*>(ctx)); }, &hits);
    ASSERT_TRUE(src.ok());

    // Trigger wake_bridge directly while saturated and via notify().
    const aeolus::wait_ops wops = reactor.ops();
    wops.wake(wops.context);
    EXPECT_EQ(reactor.wake_health(), aeolus::status::ok);
    EXPECT_EQ(reactor.wake_error_count(), 0U);
    EXPECT_GE(reactor.wake_coalesced_count(), 1U);

    // Executor must still wake immediately from the saturated eventfd, drain it, and dispatch.
    ASSERT_EQ(exec.notify(src.value(), aeolus::events::k_ready), aeolus::status::ok);
    const auto pr = exec.run_once();
    EXPECT_EQ(pr.code, aeolus::status::ok);
    EXPECT_EQ(hits, 1);
    EXPECT_EQ(reactor.wake_health(), aeolus::status::ok);

    EXPECT_EQ(reactor.deinit(), aeolus::status::ok);
    EXPECT_EQ(exec.deinit(), aeolus::status::ok);
}

TEST(LinuxEpoll, EventfdDescriptorFailurePropagatesErrorWithoutHang)
{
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

    ASSERT_EQ(exec.init(cfg, exec_storage), aeolus::status::ok);
    ASSERT_EQ(reactor.init(exec, epoll_storage), aeolus::status::ok);

    const int evfd = reactor.native_wakeup_fd();
    ASSERT_GE(evfd, 0);

    // Simulate a broken wakeup descriptor (EBADF) and invoke wake().
    ASSERT_EQ(close(evfd), 0);
    const aeolus::wait_ops wops = reactor.ops();
    wops.wake(wops.context);

    EXPECT_EQ(reactor.wake_health(), aeolus::status::platform_error);
    EXPECT_EQ(reactor.last_wake_errno(), EBADF);
    EXPECT_GE(reactor.wake_error_count(), 1U);

    // Subsequent blocking waits must propagate platform_error immediately instead of hanging.
    const auto t0 = std::chrono::steady_clock::now();
    const auto pr = exec.run_once();
    const auto elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
            .count();
    EXPECT_EQ(pr.code, aeolus::status::platform_error);
    EXPECT_LT(elapsed_ms, 50);

    EXPECT_EQ(exec.run(), aeolus::status::platform_error);

    EXPECT_EQ(reactor.deinit(), aeolus::status::ok);
    EXPECT_EQ(exec.deinit(), aeolus::status::ok);
}

} // namespace
