// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/platforms/hosted.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <stdexcept>
#include <thread>

namespace
{

TEST(HostedPlatform, BlockingRunWakeupAndRestart)
{
    aeolus::static_storage<4U, 16U, 4U> storage{};
    aeolus::hosted::mutex_sync sync;
    aeolus::hosted::cv_waiter waiter;

    aeolus::executor_config cfg{};
    cfg.max_sources = 4U;
    cfg.max_work_items = 16U;
    cfg.max_timers = 4U;
    cfg.sync = sync.ops();
    cfg.clock = aeolus::hosted::steady_clock_ops();
    cfg.wait = waiter.ops();

    aeolus::executor exec;
    ASSERT_EQ(exec.init(cfg, storage), aeolus::status::ok);

    std::atomic<int> runs{0};
    auto w_cb = [](aeolus::work_id, void* ctx) noexcept
    { static_cast<std::atomic<int>*>(ctx)->fetch_add(1, std::memory_order_relaxed); };

    std::thread loop_thread(
        [&]()
        {
            const aeolus::status st = exec.run();
            EXPECT_EQ(st, aeolus::status::ok);
        });

    for (int i = 0; i < 10; ++i)
    {
        ASSERT_TRUE(exec.post(aeolus::work_item{w_cb, nullptr, &runs}).ok());
    }
    ASSERT_EQ(exec.stop(), aeolus::status::ok);
    loop_thread.join();
    EXPECT_EQ(runs.load(), 10);

    // Restartable after quiescence.
    ASSERT_EQ(exec.reset_stop(), aeolus::status::ok);
    std::thread loop_thread2(
        [&]()
        {
            const aeolus::status st = exec.run();
            EXPECT_EQ(st, aeolus::status::ok);
        });
    ASSERT_TRUE(exec.post(aeolus::work_item{w_cb, nullptr, &runs}).ok());
    ASSERT_EQ(exec.stop(), aeolus::status::ok);
    loop_thread2.join();
    EXPECT_EQ(runs.load(), 11);

    EXPECT_EQ(exec.deinit(), aeolus::status::ok);
}

TEST(HostedPlatform, ExceptionIsolationBoundary)
{
    aeolus::static_storage<2U, 4U, 2U> storage{};
    aeolus::hosted::mutex_sync sync;
    aeolus::executor_config cfg{};
    cfg.max_sources = 2U;
    cfg.max_work_items = 4U;
    cfg.max_timers = 2U;
    cfg.sync = sync.ops();

    aeolus::executor exec;
    ASSERT_EQ(exec.init(cfg, storage), aeolus::status::ok);

    bool caught = false;
    std::string caught_msg;
    bool second_ran = false;

    aeolus::hosted::guarded_work_context gctx{};
    gctx.fn = [](void*) { throw std::runtime_error("boom"); };
    gctx.on_exception = [](std::exception_ptr ex, void* ctx) noexcept
    {
        auto* msg = static_cast<std::string*>(ctx);
        try
        {
            if (ex)
            {
                std::rethrow_exception(ex);
            }
        }
        catch (const std::exception& e)
        {
            *msg = e.what();
        }
    };
    gctx.sink_ctx = &caught_msg;

    auto second_cb = [](aeolus::work_id, void* ctx) noexcept { *static_cast<bool*>(ctx) = true; };

    ASSERT_TRUE(
        exec.post(aeolus::work_item{&aeolus::hosted::guarded_work_trampoline, nullptr, &gctx})
            .ok());
    ASSERT_TRUE(exec.post(aeolus::work_item{second_cb, nullptr, &second_ran}).ok());

    auto pr = exec.poll(aeolus::execution_policy::unbounded());
    EXPECT_EQ(pr.code, aeolus::status::ok);
    EXPECT_EQ(pr.operations_executed, 2U);
    caught = (caught_msg == "boom");
    EXPECT_TRUE(caught);
    EXPECT_TRUE(second_ran);
    EXPECT_EQ(exec.deinit(), aeolus::status::ok);
}

} // namespace
