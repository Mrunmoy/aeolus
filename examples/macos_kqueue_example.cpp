// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/platforms/hosted.hpp"
#include "aeolus/platforms/macos_kqueue.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>

namespace
{

struct pipe_ctx
{
    aeolus::macos_platform::kqueue_reactor* reactor = nullptr;
    aeolus::executor* exec = nullptr;
    aeolus::macos_platform::fd_watch_id watch{};
    int read_fd = -1;
    std::uint32_t bytes_read = 0U;
    bool saw_hangup = false;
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

void on_pipe_event(aeolus::source_id, aeolus::event_mask events, void* raw_ctx) noexcept
{
    auto* ctx = static_cast<pipe_ctx*>(raw_ctx);
    if ((events & aeolus::events::k_readable) != 0U)
    {
        char buf[64]{};
        while (true)
        {
            const ssize_t n = read(ctx->read_fd, buf, sizeof(buf));
            if (n > 0)
            {
                ctx->bytes_read += static_cast<std::uint32_t>(n);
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
        [[maybe_unused]] const aeolus::status ust = ctx->reactor->unwatch_fd(ctx->watch);
        [[maybe_unused]] const aeolus::status sst = ctx->exec->stop();
    }
}

bool check(bool cond, const char* msg) noexcept
{
    if (!cond)
    {
        std::fprintf(stderr, "macos_kqueue_example FAIL: %s\n", msg);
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
    aeolus::macos_platform::static_kqueue_storage<8U> kq_storage{};
    aeolus::hosted::mutex_sync sync{};
    aeolus::macos_platform::kqueue_reactor reactor{};
    aeolus::executor exec{};

    aeolus::executor_config cfg{};
    cfg.max_sources = 8U;
    cfg.max_work_items = 16U;
    cfg.max_timers = 4U;
    cfg.sync = sync.ops();
    cfg.clock = aeolus::macos_platform::monotonic_clock_ops();
    cfg.wait = reactor.ops();

    if (!check(exec.init(cfg, exec_storage) == aeolus::status::ok, "exec init"))
    {
        close(pipe_fds[0]);
        close(pipe_fds[1]);
        return 1;
    }
    if (!check(reactor.init(exec, kq_storage) == aeolus::status::ok, "reactor init"))
    {
        close(pipe_fds[0]);
        close(pipe_fds[1]);
        return 1;
    }

    pipe_ctx ctx{&reactor, &exec, {}, pipe_fds[0], 0U, false};
    const auto watch =
        reactor.watch_fd(pipe_fds[0], aeolus::events::k_readable, &on_pipe_event, &ctx);
    if (!check(watch.ok(), "watch_fd"))
    {
        close(pipe_fds[0]);
        close(pipe_fds[1]);
        return 1;
    }
    ctx.watch = watch.value();

    bool write_ok = true;
    std::thread writer(
        [&]()
        {
            const char msg[] = "aeolus-kqueue";
            if (write(pipe_fds[1], msg, sizeof(msg) - 1U) != static_cast<ssize_t>(sizeof(msg) - 1U))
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
    if (!check(ctx.bytes_read == 13U && ctx.saw_hangup, "pipe bytes and hangup"))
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

    std::printf("macos_kqueue_example: PASS (bytes=%u)\n", ctx.bytes_read);
    return 0;
}
