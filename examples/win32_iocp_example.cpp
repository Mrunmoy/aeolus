// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/platforms/hosted.hpp"
#include "aeolus/platforms/win32_iocp.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>

namespace
{

struct iocp_ctx
{
    aeolus::executor* exec = nullptr;
    std::uint32_t completions = 0U;
    aeolus::event_mask accumulated = aeolus::events::k_none;
};

void on_completion(aeolus::source_id, aeolus::event_mask events, void* raw_ctx) noexcept
{
    auto* ctx = static_cast<iocp_ctx*>(raw_ctx);
    ++ctx->completions;
    ctx->accumulated |= events;
    if (ctx->completions >= 2U)
    {
        [[maybe_unused]] const aeolus::status sst = ctx->exec->stop();
    }
}

bool check(bool cond, const char* msg) noexcept
{
    if (!cond)
    {
        std::fprintf(stderr, "win32_iocp_example FAIL: %s\n", msg);
        return false;
    }
    return true;
}

} // namespace

int main()
{
    aeolus::static_storage<8U, 16U, 4U> exec_storage{};
    aeolus::win32_platform::static_iocp_storage<8U> iocp_storage{};
    aeolus::hosted::mutex_sync sync{};
    aeolus::win32_platform::iocp_reactor reactor{};
    aeolus::executor exec{};

    aeolus::executor_config cfg{};
    cfg.max_sources = 8U;
    cfg.max_work_items = 16U;
    cfg.max_timers = 4U;
    cfg.sync = sync.ops();
    cfg.clock = aeolus::win32_platform::qpc_clock_ops();
    cfg.wait = reactor.ops();

    if (!check(exec.init(cfg, exec_storage) == aeolus::status::ok, "exec init"))
    {
        return 1;
    }
    if (!check(reactor.init(exec, iocp_storage) == aeolus::status::ok, "reactor init"))
    {
        return 1;
    }

    iocp_ctx ctx{&exec, 0U, aeolus::events::k_none};
    const auto watch = reactor.associate_handle(nullptr, &on_completion, &ctx);
    if (!check(watch.ok(), "associate_handle"))
    {
        return 1;
    }

    bool post_ok = true;
    std::thread poster(
        [&]()
        {
            if (reactor.post_completion(watch.value(), aeolus::events::k_readable) !=
                aeolus::status::ok)
            {
                post_ok = false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            if (reactor.post_completion(watch.value(), aeolus::events::k_writable) !=
                aeolus::status::ok)
            {
                post_ok = false;
            }
        });

    const aeolus::status run_st = exec.run();
    poster.join();

    if (!check(post_ok && (run_st == aeolus::status::ok), "run and poster"))
    {
        return 1;
    }
    if (!check(ctx.completions >= 1U &&
                   ctx.accumulated == (aeolus::events::k_readable | aeolus::events::k_writable),
               "received completion masks"))
    {
        return 1;
    }
    if (!check(reactor.unwatch(watch.value()) == aeolus::status::ok, "unwatch"))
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

    std::printf("win32_iocp_example: PASS (completions=%u)\n", ctx.completions);
    return 0;
}
