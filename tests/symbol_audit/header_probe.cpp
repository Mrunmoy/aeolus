// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/aeolus.hpp"
#include "aeolus/c_api/aeolus.h"

namespace aeolus_audit
{

aeolus::status probe_templates() noexcept
{
    aeolus::static_storage<4U, 8U, 4U> storage{};
    aeolus::virtual_clock clk(0U);
    aeolus::executor_config cfg{};
    cfg.max_sources = 4U;
    cfg.max_work_items = 8U;
    cfg.max_timers = 4U;
    cfg.clock = clk.ops();

    aeolus::executor exec;
    const aeolus::status st = exec.init(cfg, storage);
    if (st != aeolus::status::ok)
    {
        return st;
    }

    int count = 0;
    aeolus::inline_callable<32U> fn([&count]() noexcept { ++count; });
    fn();

    return exec.deinit();
}

} // namespace aeolus_audit
