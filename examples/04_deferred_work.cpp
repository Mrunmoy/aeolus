// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/aeolus.hpp"

#include <cstdint>
#include <cstdio>

namespace
{

enum class item_outcome : std::uint8_t
{
    pending = 0,
    executed,
    cancelled
};

struct deferred_task
{
    std::uint32_t id = 0U;
    item_outcome outcome = item_outcome::pending;
};

void execute_task(aeolus::work_id, void* raw_ctx) noexcept
{
    auto* task = static_cast<deferred_task*>(raw_ctx);
    task->outcome = item_outcome::executed;
}

void cancel_task(aeolus::work_id, void* raw_ctx) noexcept
{
    auto* task = static_cast<deferred_task*>(raw_ctx);
    task->outcome = item_outcome::cancelled;
}

bool check(bool cond, const char* msg) noexcept
{
    if (!cond)
    {
        std::fprintf(stderr, "04_deferred_work FAIL: %s\n", msg);
        return false;
    }
    return true;
}

} // namespace

int main()
{
    aeolus::static_storage<1U, 4U, 1U> storage{};
    aeolus::executor_config cfg{};
    cfg.max_sources = 1U;
    cfg.max_work_items = 4U;
    cfg.max_timers = 1U;
    cfg.sync = aeolus::null_sync_ops();

    aeolus::executor exec{};
    if (!check(exec.init(cfg, storage) == aeolus::status::ok, "init"))
    {
        return 1;
    }

    deferred_task tasks[4]{{1U, item_outcome::pending},
                           {2U, item_outcome::pending},
                           {3U, item_outcome::pending},
                           {4U, item_outcome::pending}};

    aeolus::work_id ids[4]{};
    for (std::uint32_t i = 0U; i < 4U; ++i)
    {
        const auto res = exec.post(aeolus::work_item{&execute_task, &cancel_task, &tasks[i]});
        if (!check(res.ok(), "post work"))
        {
            return 1;
        }
        ids[i] = res.value();
    }

    // Cancel task #2 explicitly; task #1 and #3 will execute; task #4 remains queued until
    // deinit(), which reconciles all remaining queued work via on_cancel.
    if (!check(exec.cancel_work(ids[1]) == aeolus::status::ok, "cancel task 2"))
    {
        return 1;
    }

    const aeolus::poll_result pr = exec.poll(aeolus::execution_policy::bounded(3U, 0U));
    if (!check(pr.code == aeolus::status::ok && pr.operations_executed == 3U &&
                   pr.more_work_pending,
               "bounded poll of first 3 slots"))
    {
        return 1;
    }

    if (!check(tasks[0].outcome == item_outcome::executed, "task 1 executed"))
    {
        return 1;
    }
    if (!check(tasks[1].outcome == item_outcome::cancelled, "task 2 cancelled"))
    {
        return 1;
    }
    if (!check(tasks[2].outcome == item_outcome::executed, "task 3 executed"))
    {
        return 1;
    }
    if (!check(tasks[3].outcome == item_outcome::pending, "task 4 still pending before deinit"))
    {
        return 1;
    }

    // deinit() cancels any remaining queued items so every accepted item reaches a terminal state.
    if (!check(exec.deinit() == aeolus::status::ok, "deinit"))
    {
        return 1;
    }
    if (!check(tasks[3].outcome == item_outcome::cancelled, "task 4 cancelled on deinit"))
    {
        return 1;
    }

    std::uint32_t executed_count = 0U;
    std::uint32_t cancelled_count = 0U;
    for (const auto& t : tasks)
    {
        if (!check(t.outcome != item_outcome::pending, "every task reached terminal outcome"))
        {
            return 1;
        }
        if (t.outcome == item_outcome::executed)
        {
            ++executed_count;
        }
        else
        {
            ++cancelled_count;
        }
    }

    if (!check(executed_count == 2U && cancelled_count == 2U, "terminal outcome accounting"))
    {
        return 1;
    }

    std::printf("04_deferred_work: PASS (executed=%u, cancelled=%u)\n", executed_count,
                cancelled_count);
    return 0;
}
