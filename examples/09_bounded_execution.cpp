// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/aeolus.hpp"

#include <cstdint>
#include <cstdio>

namespace
{

struct timed_work_ctx
{
    aeolus::virtual_clock* clock = nullptr;
    aeolus::duration_ns cost_ns = 0U;
    std::uint32_t* completed = nullptr;
};

void on_count_work(aeolus::work_id, void* raw_ctx) noexcept
{
    auto* count = static_cast<std::uint32_t*>(raw_ctx);
    ++(*count);
}

void on_timed_work(aeolus::work_id, void* raw_ctx) noexcept
{
    auto* ctx = static_cast<timed_work_ctx*>(raw_ctx);
    ctx->clock->advance(ctx->cost_ns);
    ++(*ctx->completed);
}

bool check(bool cond, const char* msg) noexcept
{
    if (!cond)
    {
        std::fprintf(stderr, "09_bounded_execution FAIL: %s\n", msg);
        return false;
    }
    return true;
}

} // namespace

int main()
{
    aeolus::virtual_clock clk(0U);
    aeolus::static_storage<1U, 16U, 1U> storage{};

    aeolus::executor_config cfg{};
    cfg.max_sources = 1U;
    cfg.max_work_items = 16U;
    cfg.max_timers = 1U;
    cfg.sync = aeolus::null_sync_ops();
    cfg.clock = clk.ops();

    aeolus::executor exec{};
    if (!check(exec.init(cfg, storage) == aeolus::status::ok, "init"))
    {
        return 1;
    }

    // Part A: Operation count budget (max 3 operations per poll).
    std::uint32_t op_completed = 0U;
    for (std::uint32_t i = 0U; i < 7U; ++i)
    {
        if (!check(exec.post(aeolus::work_item{&on_count_work, nullptr, &op_completed}).ok(),
                   "post op work"))
        {
            return 1;
        }
    }

    const aeolus::execution_policy op_policy = aeolus::execution_policy::bounded(3U, 0U);
    const aeolus::poll_result p1 = exec.poll(op_policy);
    if (!check(p1.code == aeolus::status::ok && p1.operations_executed == 3U &&
                   p1.more_work_pending,
               "op budget pass 1"))
    {
        return 1;
    }

    const aeolus::poll_result p2 = exec.poll(op_policy);
    if (!check(p2.code == aeolus::status::ok && p2.operations_executed == 3U &&
                   p2.more_work_pending,
               "op budget pass 2"))
    {
        return 1;
    }

    const aeolus::poll_result p3 = exec.poll(op_policy);
    if (!check(p3.code == aeolus::status::ok && p3.operations_executed == 1U &&
                   !p3.more_work_pending,
               "op budget pass 3"))
    {
        return 1;
    }
    if (!check(op_completed == 7U, "all 7 op-budget items executed"))
    {
        return 1;
    }

    // Part B: Cooperative time budget (5 ms budget, 2 ms per work callback).
    std::uint32_t timed_completed = 0U;
    timed_work_ctx tctx{&clk, 2'000'000ULL, &timed_completed};
    for (std::uint32_t i = 0U; i < 5U; ++i)
    {
        if (!check(exec.post(aeolus::work_item{&on_timed_work, nullptr, &tctx}).ok(),
                   "post timed work"))
        {
            return 1;
        }
    }

    // After 3 items (6 ms >= 5 ms), poll() stops cooperatively between callbacks and reports
    // status::budget_exhausted with more_work_pending == true.
    const aeolus::execution_policy time_policy =
        aeolus::execution_policy::bounded(0U, 5'000'000ULL);
    const aeolus::poll_result tp1 = exec.poll(time_policy);
    if (!check(tp1.code == aeolus::status::budget_exhausted && tp1.operations_executed == 3U &&
                   tp1.more_work_pending,
               "time budget exhausted after 3 ops"))
    {
        return 1;
    }

    // Drain remaining 2 items (4 ms < 5 ms).
    const aeolus::poll_result tp2 = exec.poll(time_policy);
    if (!check(tp2.code == aeolus::status::ok && tp2.operations_executed == 2U &&
                   !tp2.more_work_pending,
               "remaining timed items drained"))
    {
        return 1;
    }
    if (!check(timed_completed == 5U, "all 5 timed items executed"))
    {
        return 1;
    }

    if (!check(exec.deinit() == aeolus::status::ok, "deinit"))
    {
        return 1;
    }

    std::printf("09_bounded_execution: PASS (op_items=%u, timed_items=%u)\n", op_completed,
                timed_completed);
    return 0;
}
