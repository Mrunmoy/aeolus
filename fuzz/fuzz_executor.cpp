// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/aeolus.hpp"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace
{

void on_source(aeolus::source_id, aeolus::event_mask, void*) noexcept
{
}

void on_work(aeolus::work_id, void*) noexcept
{
}

void on_work_cancel(aeolus::work_id, void*) noexcept
{
}

void on_timer(const aeolus::timer_event&, void*) noexcept
{
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    aeolus::static_storage<8U, 16U, 8U> storage{};
    aeolus::virtual_clock clk(0U);
    aeolus::executor_config cfg{};
    cfg.max_sources = 8U;
    cfg.max_work_items = 16U;
    cfg.max_timers = 8U;
    cfg.sync = aeolus::simulated_isr_sync_ops();
    cfg.clock = clk.ops();

    aeolus::executor exec;
    if (exec.init(cfg, storage) != aeolus::status::ok)
    {
        return 0;
    }

    std::vector<aeolus::source_id> sources;
    std::vector<aeolus::work_id> works;
    std::vector<aeolus::timer_id> timers;

    for (std::size_t i = 0U; i < size; ++i)
    {
        const std::uint8_t b = data[i];
        const std::uint8_t op = b & 0x0FU;
        const std::uint8_t arg = static_cast<std::uint8_t>(b >> 4U);

        switch (op)
        {
        case 0U:
            if (auto r = exec.register_source(&on_source); r.ok())
            {
                sources.push_back(r.value());
            }
            break;
        case 1U:
            if (!sources.empty())
            {
                const std::size_t idx = arg % sources.size();
                [[maybe_unused]] const auto st = exec.unregister_source(sources[idx]);
                sources.erase(sources.begin() + static_cast<std::ptrdiff_t>(idx));
            }
            break;
        case 2U:
            if (!sources.empty())
            {
                [[maybe_unused]] const auto st =
                    exec.dispatch_direct(sources[arg % sources.size()], aeolus::events::k_ready);
            }
            break;
        case 3U:
            if (!sources.empty())
            {
                [[maybe_unused]] const auto st =
                    exec.notify(sources[arg % sources.size()], aeolus::events::k_readable);
            }
            break;
        case 4U:
            if (!sources.empty())
            {
                [[maybe_unused]] const auto st =
                    exec.notify_from_isr(sources[arg % sources.size()], aeolus::events::k_user_0);
            }
            break;
        case 5U:
        case 6U:
            if (auto r = exec.post(aeolus::work_item{&on_work, &on_work_cancel, nullptr}); r.ok())
            {
                works.push_back(r.value());
            }
            break;
        case 7U:
            if (!works.empty())
            {
                const std::size_t idx = arg % works.size();
                [[maybe_unused]] const auto st = exec.cancel_work(works[idx]);
                works.erase(works.begin() + static_cast<std::ptrdiff_t>(idx));
            }
            break;
        case 8U:
            if (auto r =
                    exec.register_relative_timer(static_cast<aeolus::duration_ns>(arg + 1U) * 10U,
                                                 0U, aeolus::timer_policy::one_shot, &on_timer);
                r.ok())
            {
                timers.push_back(r.value());
            }
            break;
        case 9U:
            if (auto r =
                    exec.register_relative_timer(static_cast<aeolus::duration_ns>(arg + 1U) * 10U,
                                                 static_cast<aeolus::duration_ns>(arg + 1U) * 10U,
                                                 aeolus::timer_policy::periodic_skip, &on_timer);
                r.ok())
            {
                timers.push_back(r.value());
            }
            break;
        case 10U:
            if (!timers.empty())
            {
                const std::size_t idx = arg % timers.size();
                [[maybe_unused]] const auto st = exec.cancel_timer(timers[idx]);
                timers.erase(timers.begin() + static_cast<std::ptrdiff_t>(idx));
            }
            break;
        case 11U:
            clk.advance(static_cast<aeolus::duration_ns>(arg + 1U) * 5U);
            break;
        case 12U:
        case 13U:
        {
            [[maybe_unused]] const auto pr =
                exec.poll(aeolus::execution_policy::bounded(static_cast<std::uint32_t>(arg) + 1U));
            break;
        }
        case 14U:
        {
            const auto mode =
                ((arg & 1U) == 0U) ? aeolus::shutdown_mode::drain : aeolus::shutdown_mode::cancel;
            [[maybe_unused]] const auto st = exec.shutdown(mode);
            break;
        }
        case 15U:
        {
            [[maybe_unused]] const auto st = exec.reset_stop();
            break;
        }
        default:
            break;
        }

        const auto st = exec.stats();
        if (st.accepted_work != (st.executed_work + st.cancelled_work + st.current_pending_work))
        {
            __builtin_trap();
        }
    }

    if (exec.deinit() != aeolus::status::ok)
    {
        __builtin_trap();
    }
    return 0;
}
