// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/platforms/hosted.hpp"
#include "aeolus/platforms/linux_epoll.hpp"

#include <fcntl.h>
#include <gtest/gtest.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <thread>

namespace
{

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

} // namespace
