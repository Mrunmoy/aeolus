// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/aeolus.hpp"

#include <cstdint>
#include <cstdio>

namespace
{

void on_work(aeolus::work_id, void* raw_ctx) noexcept
{
    auto* counter = static_cast<std::uint32_t*>(raw_ctx);
    ++(*counter);
}

bool check(bool cond, const char* msg) noexcept
{
    if (!cond)
    {
        std::fprintf(stderr, "06_queue_exhaustion FAIL: %s\n", msg);
        return false;
    }
    return true;
}

} // namespace

int main()
{
    constexpr std::uint32_t k_queue_capacity = 4U;
    aeolus::static_storage<1U, k_queue_capacity, 1U> storage{};

    aeolus::executor_config cfg{};
    cfg.max_sources = 1U;
    cfg.max_work_items = k_queue_capacity;
    cfg.max_timers = 1U;
    cfg.sync = aeolus::null_sync_ops();

    aeolus::executor exec{};
    if (!check(exec.init(cfg, storage) == aeolus::status::ok, "init"))
    {
        return 1;
    }

    std::uint32_t executed = 0U;

    // Fill the bounded queue completely.
    for (std::uint32_t i = 0U; i < k_queue_capacity; ++i)
    {
        const auto res = exec.post(aeolus::work_item{&on_work, nullptr, &executed});
        if (!check(res.ok(), "post within capacity"))
        {
            return 1;
        }
    }

    // Attempt to overflow: Aeolus returns status::capacity_exhausted and never drops accepted work.
    const auto overflow = exec.post(aeolus::work_item{&on_work, nullptr, &executed});
    if (!check(!overflow.ok() && overflow.error() == aeolus::status::capacity_exhausted,
               "overflow returns capacity_exhausted"))
    {
        return 1;
    }

    aeolus::executor_stats stats = exec.stats();
    if (!check(stats.accepted_work == 4U && stats.rejected_work == 1U &&
                   stats.current_pending_work == 4U,
               "exact accounting on exhaustion"))
    {
        return 1;
    }

    // Drain two items to free queue slots and verify clean recovery.
    const aeolus::poll_result partial = exec.poll(aeolus::execution_policy::bounded(2U, 0U));
    if (!check(partial.code == aeolus::status::ok && partial.operations_executed == 2U,
               "drain two items"))
    {
        return 1;
    }

    const auto recovered1 = exec.post(aeolus::work_item{&on_work, nullptr, &executed});
    const auto recovered2 = exec.post(aeolus::work_item{&on_work, nullptr, &executed});
    if (!check(recovered1.ok() && recovered2.ok(), "queue accepts new work after drain"))
    {
        return 1;
    }

    const aeolus::poll_result drain_all = exec.poll();
    if (!check(drain_all.code == aeolus::status::ok && !drain_all.more_work_pending, "drain all"))
    {
        return 1;
    }

    stats = exec.stats();
    if (!check(executed == 6U && stats.accepted_work == 6U && stats.executed_work == 6U &&
                   stats.rejected_work == 1U &&
                   stats.accepted_work == stats.executed_work + stats.cancelled_work,
               "final accounting invariant"))
    {
        return 1;
    }

    if (!check(exec.deinit() == aeolus::status::ok, "deinit"))
    {
        return 1;
    }

    std::printf("06_queue_exhaustion: PASS (accepted=%llu, executed=%llu, rejected=%llu)\n",
                static_cast<unsigned long long>(stats.accepted_work),
                static_cast<unsigned long long>(stats.executed_work),
                static_cast<unsigned long long>(stats.rejected_work));
    return 0;
}
