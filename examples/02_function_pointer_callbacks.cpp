// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/aeolus.hpp"

#include <cstdint>
#include <cstdio>

namespace
{

struct uart_channel
{
    std::uint32_t port_id = 0U;
    std::uint32_t rx_events = 0U;
    aeolus::event_mask last_mask = aeolus::events::k_none;
};

struct job_payload
{
    std::uint32_t job_code = 0U;
    bool completed = false;
};

void on_uart_event(aeolus::source_id, aeolus::event_mask events, void* raw_ctx) noexcept
{
    auto* ch = static_cast<uart_channel*>(raw_ctx);
    ++ch->rx_events;
    ch->last_mask = events;
}

void on_job_execute(aeolus::work_id, void* raw_ctx) noexcept
{
    auto* payload = static_cast<job_payload*>(raw_ctx);
    payload->completed = true;
}

bool check(bool cond, const char* msg) noexcept
{
    if (!cond)
    {
        std::fprintf(stderr, "02_function_pointer_callbacks FAIL: %s\n", msg);
        return false;
    }
    return true;
}

} // namespace

int main()
{
    aeolus::static_storage<4U, 4U, 1U> storage{};
    aeolus::executor_config cfg{};
    cfg.max_sources = 4U;
    cfg.max_work_items = 4U;
    cfg.max_timers = 1U;
    cfg.sync = aeolus::null_sync_ops();

    aeolus::executor exec{};
    if (!check(exec.init(cfg, storage) == aeolus::status::ok, "init"))
    {
        return 1;
    }

    uart_channel uart0{0U, 0U, aeolus::events::k_none};
    uart_channel uart1{1U, 0U, aeolus::events::k_none};

    const auto src0 = exec.register_source(&on_uart_event, &uart0);
    const auto src1 = exec.register_source(&on_uart_event, &uart1);
    if (!check(src0.ok() && src1.ok(), "register sources"))
    {
        return 1;
    }

    // Direct execution path: invokes the registered callback immediately with zero queuing.
    if (!check(exec.dispatch_direct(src0.value(), aeolus::events::k_readable) == aeolus::status::ok,
               "dispatch_direct uart0"))
    {
        return 1;
    }
    if (!check(exec.dispatch_direct(src1.value(),
                                    aeolus::events::k_readable | aeolus::events::k_writable) ==
                   aeolus::status::ok,
               "dispatch_direct uart1"))
    {
        return 1;
    }

    if (!check(uart0.rx_events == 1U && uart0.last_mask == aeolus::events::k_readable,
               "uart0 direct state"))
    {
        return 1;
    }
    if (!check(uart1.rx_events == 1U &&
                   uart1.last_mask == (aeolus::events::k_readable | aeolus::events::k_writable),
               "uart1 direct state"))
    {
        return 1;
    }

    // Work item using a plain function pointer and typed context pointer.
    job_payload payload{42U, false};
    const auto wid = exec.post(aeolus::work_item{&on_job_execute, nullptr, &payload});
    if (!check(wid.ok(), "post work"))
    {
        return 1;
    }

    const aeolus::poll_result pr = exec.poll();
    if (!check(pr.code == aeolus::status::ok && pr.operations_executed == 1U, "poll"))
    {
        return 1;
    }
    if (!check(payload.completed && payload.job_code == 42U, "job completed"))
    {
        return 1;
    }

    const aeolus::executor_stats stats = exec.stats();
    if (!check(stats.direct_dispatches == 2U, "direct_dispatches == 2"))
    {
        return 1;
    }
    if (!check(stats.notifications_posted == 0U, "notifications_posted == 0"))
    {
        return 1;
    }

    if (!check(exec.deinit() == aeolus::status::ok, "deinit"))
    {
        return 1;
    }

    std::printf("02_function_pointer_callbacks: PASS (direct=%llu, uart0=%u, uart1=%u)\n",
                static_cast<unsigned long long>(stats.direct_dispatches), uart0.port_id,
                uart1.port_id);
    return 0;
}
