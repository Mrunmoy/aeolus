// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Installed-package regression test verifying aeolus::linux consumes 64-bit atomic wakeup
// counters and epoll_reactor APIs without the consumer manually linking libatomic.

#include "aeolus/aeolus.hpp"
#include "aeolus/platforms/hosted.hpp"
#include "aeolus/platforms/linux_epoll.hpp"

#include <cstdio>

int main()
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

    if (exec.init(cfg, exec_storage) != aeolus::status::ok)
    {
        std::fprintf(stderr, "consume_linux_epoll FAIL: exec init\n");
        return 1;
    }
    if (reactor.init(exec, epoll_storage) != aeolus::status::ok)
    {
        std::fprintf(stderr, "consume_linux_epoll FAIL: reactor init\n");
        return 2;
    }
    if ((reactor.wake_health() != aeolus::status::ok) || (reactor.wake_error_count() != 0U) ||
        (reactor.wake_coalesced_count() != 0U) || (reactor.native_wakeup_fd() < 0))
    {
        std::fprintf(stderr, "consume_linux_epoll FAIL: unexpected wake health\n");
        return 3;
    }

    int fired = 0;
    auto on_timer = [](const aeolus::timer_event&, void* raw) noexcept
    {
        auto* count = static_cast<int*>(raw);
        ++(*count);
    };
    if (!exec.register_relative_timer(5'000'000ULL, 0U, aeolus::timer_policy::one_shot, on_timer,
                                      &fired)
             .ok())
    {
        std::fprintf(stderr, "consume_linux_epoll FAIL: register timer\n");
        return 4;
    }

    while (fired == 0)
    {
        if (exec.run_once().code != aeolus::status::ok)
        {
            std::fprintf(stderr, "consume_linux_epoll FAIL: run_once\n");
            return 5;
        }
    }

    if ((reactor.deinit() != aeolus::status::ok) || (exec.deinit() != aeolus::status::ok))
    {
        std::fprintf(stderr, "consume_linux_epoll FAIL: deinit\n");
        return 6;
    }

    std::printf("consume_linux_epoll: PASS (wake_errors=%llu, wake_coalesced=%llu)\n",
                static_cast<unsigned long long>(reactor.wake_error_count()),
                static_cast<unsigned long long>(reactor.wake_coalesced_count()));
    return 0;
}
