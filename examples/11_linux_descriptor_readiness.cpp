// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/platforms/hosted.hpp"
#include "aeolus/platforms/linux_epoll.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>

namespace
{

struct pipe_reader_ctx
{
    aeolus::linux_platform::epoll_reactor* reactor = nullptr;
    aeolus::executor* exec = nullptr;
    aeolus::linux_platform::fd_watch_id watch{};
    int read_fd = -1;
    std::uint32_t total_bytes = 0U;
    std::uint32_t callbacks = 0U;
    bool saw_hangup = false;
    bool unwatch_ok = false;
};

bool set_nonblocking(int fd) noexcept
{
    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0)
    {
        return false;
    }
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

void on_pipe_ready(aeolus::source_id, aeolus::event_mask events, void* raw_ctx) noexcept
{
    auto* ctx = static_cast<pipe_reader_ctx*>(raw_ctx);
    ++ctx->callbacks;

    if ((events & aeolus::events::k_readable) != 0U)
    {
        char buf[64]{};
        while (true)
        {
            const ssize_t n = read(ctx->read_fd, buf, sizeof(buf));
            if (n > 0)
            {
                ctx->total_bytes += static_cast<std::uint32_t>(n);
            }
            else
            {
                break;
            }
        }
    }

    if ((events & aeolus::events::k_hangup) != 0U)
    {
        ctx->saw_hangup = true;
        // Self-unwatch inside callback is explicitly supported and safe.
        ctx->unwatch_ok = (ctx->reactor->unwatch_fd(ctx->watch) == aeolus::status::ok);
        [[maybe_unused]] const aeolus::status sst = ctx->exec->stop();
    }
}

bool check(bool cond, const char* msg) noexcept
{
    if (!cond)
    {
        std::fprintf(stderr, "11_linux_descriptor_readiness FAIL: %s\n", msg);
        return false;
    }
    return true;
}

} // namespace

int main()
{
    int pipe_fds[2]{-1, -1};
    if (!check(pipe(pipe_fds) == 0, "pipe"))
    {
        return 1;
    }
    if (!check(set_nonblocking(pipe_fds[0]) && set_nonblocking(pipe_fds[1]), "set_nonblocking"))
    {
        close(pipe_fds[0]);
        close(pipe_fds[1]);
        return 1;
    }

    aeolus::static_storage<8U, 16U, 4U> exec_storage{};
    aeolus::linux_platform::static_epoll_storage<8U> epoll_storage{};
    aeolus::hosted::mutex_sync sync{};
    aeolus::linux_platform::epoll_reactor reactor{};
    aeolus::executor exec{};

    aeolus::executor_config cfg{};
    cfg.max_sources = 8U;
    cfg.max_work_items = 16U;
    cfg.max_timers = 4U;
    cfg.sync = sync.ops();
    cfg.clock = aeolus::linux_platform::monotonic_clock_ops();
    cfg.wait = reactor.ops();

    if (!check(exec.init(cfg, exec_storage) == aeolus::status::ok, "exec init"))
    {
        close(pipe_fds[0]);
        close(pipe_fds[1]);
        return 1;
    }
    if (!check(reactor.init(exec, epoll_storage) == aeolus::status::ok, "reactor init"))
    {
        close(pipe_fds[0]);
        close(pipe_fds[1]);
        return 1;
    }

    pipe_reader_ctx ctx{&reactor, &exec, {}, pipe_fds[0], 0U, 0U, false, false};
    const auto watch_res =
        reactor.watch_fd(pipe_fds[0], aeolus::events::k_readable, &on_pipe_ready, &ctx);
    if (!check(watch_res.ok(), "watch_fd"))
    {
        close(pipe_fds[0]);
        close(pipe_fds[1]);
        return 1;
    }
    ctx.watch = watch_res.value();

    bool write_ok = true;
    std::thread writer(
        [&]()
        {
            const char msg1[] = "aeolus-";
            const char msg2[] = "epoll-ready";
            if (write(pipe_fds[1], msg1, sizeof(msg1) - 1U) !=
                static_cast<ssize_t>(sizeof(msg1) - 1U))
            {
                write_ok = false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            if (write(pipe_fds[1], msg2, sizeof(msg2) - 1U) !=
                static_cast<ssize_t>(sizeof(msg2) - 1U))
            {
                write_ok = false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            close(pipe_fds[1]);
        });

    const aeolus::status run_st = exec.run();
    writer.join();
    close(pipe_fds[0]);

    if (!check(write_ok && (run_st == aeolus::status::ok), "run and writer"))
    {
        return 1;
    }
    if (!check(ctx.total_bytes == 18U, "total bytes == 18"))
    {
        return 1;
    }
    if (!check(ctx.saw_hangup && ctx.unwatch_ok, "hangup and self-unwatch"))
    {
        return 1;
    }
    if (!check(reactor.unwatch_fd(ctx.watch) == aeolus::status::stale_handle,
               "unwatched handle is stale"))
    {
        return 1;
    }
    if (!check(reactor.deinit() == aeolus::status::ok, "reactor deinit"))
    {
        return 1;
    }
    if (!check(exec.deinit() == aeolus::status::ok, "exec deinit"))
    {
        return 1;
    }

    std::printf("11_linux_descriptor_readiness: PASS (bytes=%u, callbacks=%u)\n", ctx.total_bytes,
                ctx.callbacks);
    return 0;
}
