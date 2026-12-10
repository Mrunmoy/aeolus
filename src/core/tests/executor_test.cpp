// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/aeolus.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <mutex>
#include <new>
#include <random>
#include <thread>
#include <vector>

namespace
{

// Runtime allocation counter to prove zero heap allocations during core operations.
std::atomic<bool> g_track_allocs{false};
std::atomic<std::uint64_t> g_alloc_count{0U};

} // namespace

#if !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
#if defined(__GNUC__) && !defined(__clang__)
#define AEOLUS_TEST_NOINLINE __attribute__((noinline))
#else
#define AEOLUS_TEST_NOINLINE
#endif

AEOLUS_TEST_NOINLINE void* operator new(std::size_t size)
{
    if (g_track_allocs.load(std::memory_order_relaxed))
    {
        g_alloc_count.fetch_add(1U, std::memory_order_relaxed);
    }
    void* ptr = std::malloc(size == 0U ? 1U : size);
    if (ptr == nullptr)
    {
        std::abort();
    }
    return ptr;
}

AEOLUS_TEST_NOINLINE void operator delete(void* ptr) noexcept
{
    std::free(ptr);
}

AEOLUS_TEST_NOINLINE void operator delete(void* ptr, std::size_t /*size*/) noexcept
{
    std::free(ptr);
}
#endif

namespace
{

struct mutex_sync
{
    std::mutex mtx;

    static std::uintptr_t enter(void* ctx) noexcept
    {
        static_cast<mutex_sync*>(ctx)->mtx.lock();
        return 0U;
    }

    static void exit(void* ctx, std::uintptr_t /*saved*/) noexcept
    {
        static_cast<mutex_sync*>(ctx)->mtx.unlock();
    }

    aeolus::sync_ops ops() noexcept
    {
        return aeolus::sync_ops{&enter, &exit, &enter, &exit, this};
    }
};

struct mock_waiter
{
    std::uint32_t wait_calls = 0U;
    std::uint32_t wake_calls = 0U;
    std::uint32_t isr_wake_calls = 0U;
    bool last_has_deadline = false;
    aeolus::timestamp_ns last_deadline_ns = 0U;
    aeolus::virtual_clock* clock = nullptr;
    aeolus::duration_ns advance_on_wait_ns = 0U;

    static aeolus::status wait_fn(void* ctx, aeolus::timestamp_ns deadline_ns,
                                  bool has_deadline) noexcept
    {
        auto* self = static_cast<mock_waiter*>(ctx);
        ++self->wait_calls;
        self->last_has_deadline = has_deadline;
        self->last_deadline_ns = deadline_ns;
        if (self->clock != nullptr)
        {
            if (has_deadline && aeolus::deadline_before(self->clock->now(), deadline_ns))
            {
                self->clock->set(deadline_ns);
            }
            else if (self->advance_on_wait_ns > 0U)
            {
                self->clock->advance(self->advance_on_wait_ns);
            }
        }
        return aeolus::status::ok;
    }

    static void wake_fn(void* ctx) noexcept
    {
        ++static_cast<mock_waiter*>(ctx)->wake_calls;
    }

    static void wake_isr_fn(void* ctx) noexcept
    {
        ++static_cast<mock_waiter*>(ctx)->isr_wake_calls;
    }

    aeolus::wait_ops ops() noexcept
    {
        return aeolus::wait_ops{&wait_fn, &wake_fn, &wake_isr_fn, this};
    }
};

TEST(ExecutorCore, StorageValidationAndAlignment)
{
    aeolus::executor exec;
    aeolus::executor_config cfg{};
    cfg.max_sources = 4U;
    cfg.max_work_items = 4U;
    cfg.max_timers = 4U;

    const aeolus::storage_layout req = aeolus::storage_requirements(cfg);
    ASSERT_GT(req.bytes, 0U);
    ASSERT_GE(req.alignment, alignof(void*));

    // Null and undersized storage rejected.
    EXPECT_EQ(exec.init(cfg, nullptr, req.bytes), aeolus::status::insufficient_storage);

    alignas(64) std::byte buf[4096]{};
    EXPECT_EQ(exec.init(cfg, buf, req.bytes - 1U), aeolus::status::insufficient_storage);

    // Misaligned storage rejected when alignment > 1.
    if (req.alignment > 1U)
    {
        EXPECT_EQ(exec.init(cfg, buf + 1U, req.bytes), aeolus::status::misaligned_storage);
    }

    // Invalid sync_ops rejected.
    aeolus::executor_config bad_sync = cfg;
    bad_sync.sync = aeolus::sync_ops{};
    EXPECT_EQ(exec.init(bad_sync, buf, req.bytes), aeolus::status::invalid_argument);

    // Valid init and double-init rejection.
    ASSERT_EQ(exec.init(cfg, buf, req.bytes), aeolus::status::ok);
    EXPECT_TRUE(exec.initialized());
    EXPECT_EQ(exec.init(cfg, buf, req.bytes), aeolus::status::already_initialized);

    EXPECT_EQ(exec.deinit(), aeolus::status::ok);
    EXPECT_FALSE(exec.initialized());
    EXPECT_EQ(exec.deinit(), aeolus::status::not_initialized);
}

TEST(ExecutorCore, CapacityZeroAndOneBoundaries)
{
    // Capacity zero for all pools is valid and rejects registrations cleanly.
    {
        aeolus::static_storage<0U, 0U, 0U> storage{};
        aeolus::executor_config cfg{};
        cfg.max_sources = 0U;
        cfg.max_work_items = 0U;
        cfg.max_timers = 0U;

        aeolus::executor exec;
        ASSERT_EQ(exec.init(cfg, storage), aeolus::status::ok);

        auto s_cb = [](aeolus::source_id, aeolus::event_mask, void*) noexcept {};
        auto w_cb = [](aeolus::work_id, void*) noexcept {};
        auto t_cb = [](const aeolus::timer_event&, void*) noexcept {};

        EXPECT_EQ(exec.register_source(s_cb).error(), aeolus::status::capacity_exhausted);
        EXPECT_EQ(exec.post(aeolus::work_item{w_cb, nullptr, nullptr}).error(),
                  aeolus::status::capacity_exhausted);
        EXPECT_EQ(exec.register_timer(100U, 0U, aeolus::timer_policy::one_shot, t_cb).error(),
                  aeolus::status::capacity_exhausted);
        EXPECT_EQ(exec.deinit(), aeolus::status::ok);
    }

    // Capacity one: exact fill, overflow, drain, wraparound reuse.
    {
        aeolus::static_storage<1U, 1U, 1U> storage{};
        aeolus::virtual_clock clk(100U);
        aeolus::executor_config cfg{};
        cfg.max_sources = 1U;
        cfg.max_work_items = 1U;
        cfg.max_timers = 1U;
        cfg.clock = clk.ops();

        aeolus::executor exec;
        ASSERT_EQ(exec.init(cfg, storage), aeolus::status::ok);

        std::uint32_t work_runs = 0U;
        auto w_cb = [](aeolus::work_id, void* ctx) noexcept
        { ++(*static_cast<std::uint32_t*>(ctx)); };

        for (int iter = 0; iter < 5; ++iter)
        {
            auto w1 = exec.post(aeolus::work_item{w_cb, nullptr, &work_runs});
            ASSERT_TRUE(w1.ok());
            auto w2 = exec.post(aeolus::work_item{w_cb, nullptr, &work_runs});
            EXPECT_EQ(w2.error(), aeolus::status::capacity_exhausted);

            auto pr = exec.poll_one();
            EXPECT_EQ(pr.code, aeolus::status::ok);
            EXPECT_EQ(pr.operations_executed, 1U);
        }
        EXPECT_EQ(work_runs, 5U);
        EXPECT_EQ(exec.stats().rejected_work, 5U);
        EXPECT_EQ(exec.deinit(), aeolus::status::ok);
    }
}

TEST(ExecutorCore, DirectExecutionAndStaleHandleRejection)
{
    aeolus::static_storage<4U, 4U, 4U> storage{};
    aeolus::executor_config cfg{};
    cfg.max_sources = 4U;
    cfg.max_work_items = 4U;
    cfg.max_timers = 4U;

    aeolus::executor exec;
    ASSERT_EQ(exec.init(cfg, storage), aeolus::status::ok);

    struct state
    {
        aeolus::event_mask last_events = 0U;
        std::uint32_t calls = 0U;
    } st{};

    auto cb = [](aeolus::source_id, aeolus::event_mask ev, void* ctx) noexcept
    {
        auto* s = static_cast<state*>(ctx);
        s->last_events = ev;
        ++s->calls;
    };

    auto reg = exec.register_source(cb, &st);
    ASSERT_TRUE(reg.ok());
    const aeolus::source_id id = reg.value();

    EXPECT_EQ(exec.dispatch_direct(id, aeolus::events::k_readable | aeolus::events::k_user_0),
              aeolus::status::ok);
    EXPECT_EQ(st.calls, 1U);
    EXPECT_EQ(st.last_events, aeolus::events::k_readable | aeolus::events::k_user_0);
    EXPECT_EQ(exec.stats().direct_dispatches, 1U);

    // Unregister and verify stale handle rejection even after slot reuse.
    EXPECT_EQ(exec.unregister_source(id), aeolus::status::ok);
    EXPECT_EQ(exec.dispatch_direct(id, aeolus::events::k_readable), aeolus::status::stale_handle);
    EXPECT_EQ(exec.notify(id, aeolus::events::k_ready), aeolus::status::stale_handle);

    auto reg2 = exec.register_source(cb, &st);
    ASSERT_TRUE(reg2.ok());
    EXPECT_EQ(reg2.value().index, id.index);
    EXPECT_NE(reg2.value().generation, id.generation);
    EXPECT_EQ(exec.dispatch_direct(id, aeolus::events::k_readable), aeolus::status::stale_handle);
    EXPECT_EQ(exec.dispatch_direct(reg2.value(), aeolus::events::k_writable), aeolus::status::ok);
    EXPECT_EQ(st.calls, 2U);
    EXPECT_EQ(exec.deinit(), aeolus::status::ok);
}

TEST(ExecutorCore, CoalescingNotificationsAndSelfUnregistration)
{
    aeolus::static_storage<4U, 4U, 4U> storage{};
    aeolus::executor_config cfg{};
    cfg.max_sources = 4U;
    cfg.max_work_items = 4U;
    cfg.max_timers = 4U;
    cfg.sync = aeolus::simulated_isr_sync_ops();

    aeolus::executor exec;
    ASSERT_EQ(exec.init(cfg, storage), aeolus::status::ok);

    struct ctx_t
    {
        aeolus::executor* exec = nullptr;
        aeolus::event_mask received = 0U;
        std::uint32_t calls = 0U;
        bool unregister_self = false;
        bool renotify_self = false;
    } ctx{&exec, 0U, 0U, false, false};

    auto cb = [](aeolus::source_id id, aeolus::event_mask ev, void* raw) noexcept
    {
        auto* c = static_cast<ctx_t*>(raw);
        c->received = ev;
        ++c->calls;
        if (c->renotify_self)
        {
            c->renotify_self = false;
            EXPECT_EQ(c->exec->notify_from_isr(id, aeolus::events::k_user_1), aeolus::status::ok);
        }
        if (c->unregister_self)
        {
            EXPECT_EQ(c->exec->unregister_source(id), aeolus::status::ok);
        }
    };

    auto reg = exec.register_source(cb, &ctx);
    ASSERT_TRUE(reg.ok());

    // Multiple notifications coalesce into one callback with ORed event bits.
    EXPECT_EQ(exec.notify(reg.value(), aeolus::events::k_readable), aeolus::status::ok);
    EXPECT_EQ(exec.notify(reg.value(), aeolus::events::k_writable), aeolus::status::ok);
    EXPECT_EQ(exec.notify_from_isr(reg.value(), aeolus::events::k_user_0), aeolus::status::ok);

    ctx.renotify_self = true;
    auto pr1 = exec.poll_one();
    EXPECT_EQ(pr1.code, aeolus::status::ok);
    EXPECT_EQ(pr1.operations_executed, 1U);
    EXPECT_TRUE(pr1.more_work_pending);
    EXPECT_EQ(ctx.calls, 1U);
    EXPECT_EQ(ctx.received,
              aeolus::events::k_readable | aeolus::events::k_writable | aeolus::events::k_user_0);

    // Notification posted during handler execution is NOT lost.
    ctx.unregister_self = true;
    auto pr2 = exec.poll_one();
    EXPECT_EQ(pr2.code, aeolus::status::ok);
    EXPECT_EQ(pr2.operations_executed, 1U);
    EXPECT_FALSE(pr2.more_work_pending);
    EXPECT_EQ(ctx.calls, 2U);
    EXPECT_EQ(ctx.received, aeolus::events::k_user_1);

    // Self-unregistered source is now stale.
    EXPECT_EQ(exec.notify(reg.value(), aeolus::events::k_ready), aeolus::status::stale_handle);

    const auto st = exec.stats();
    EXPECT_EQ(st.notifications_posted, 2U);
    EXPECT_EQ(st.notifications_coalesced, 2U);
    EXPECT_EQ(st.notifications_dispatched, 2U);
    EXPECT_EQ(exec.deinit(), aeolus::status::ok);
}

TEST(ExecutorCore, IsrRejectionWhenUnsupported)
{
    aeolus::static_storage<2U, 2U, 0U> storage{};
    aeolus::executor_config cfg{};
    cfg.max_sources = 2U;
    cfg.max_work_items = 2U;
    cfg.max_timers = 0U;
    cfg.sync = aeolus::null_sync_ops(); // ISR not supported

    aeolus::executor exec;
    ASSERT_EQ(exec.init(cfg, storage), aeolus::status::ok);

    auto s_cb = [](aeolus::source_id, aeolus::event_mask, void*) noexcept {};
    auto w_cb = [](aeolus::work_id, void*) noexcept {};
    auto sid = exec.register_source(s_cb);
    ASSERT_TRUE(sid.ok());

    EXPECT_EQ(exec.notify_from_isr(sid.value(), aeolus::events::k_ready),
              aeolus::status::unsupported);
    EXPECT_EQ(exec.post_from_isr(aeolus::work_item{w_cb, nullptr, nullptr}).error(),
              aeolus::status::unsupported);
    EXPECT_EQ(exec.deinit(), aeolus::status::ok);
}

TEST(ExecutorCore, WorkCancellationAndShutdownDrainVsCancel)
{
    aeolus::static_storage<2U, 8U, 2U> storage{};
    aeolus::executor_config cfg{};
    cfg.max_sources = 2U;
    cfg.max_work_items = 8U;
    cfg.max_timers = 2U;

    aeolus::executor exec;
    ASSERT_EQ(exec.init(cfg, storage), aeolus::status::ok);

    struct counters
    {
        std::uint32_t executed = 0U;
        std::uint32_t cancelled = 0U;
    } c{};

    auto exec_cb = [](aeolus::work_id, void* raw) noexcept
    { ++static_cast<counters*>(raw)->executed; };
    auto cancel_cb = [](aeolus::work_id, void* raw) noexcept
    { ++static_cast<counters*>(raw)->cancelled; };

    // Post 4 items, cancel item #2.
    auto w1 = exec.post(aeolus::work_item{exec_cb, cancel_cb, &c});
    auto w2 = exec.post(aeolus::work_item{exec_cb, cancel_cb, &c});
    auto w3 = exec.post(aeolus::work_item{exec_cb, cancel_cb, &c});
    auto w4 = exec.post(aeolus::work_item{exec_cb, cancel_cb, &c});
    ASSERT_TRUE(w1.ok() && w2.ok() && w3.ok() && w4.ok());

    EXPECT_EQ(exec.cancel_work(w2.value()), aeolus::status::ok);
    EXPECT_EQ(exec.cancel_work(w2.value()), aeolus::status::stale_handle);

    // Shutdown with cancel mode cancels remaining queued work deterministically.
    EXPECT_EQ(exec.shutdown(aeolus::shutdown_mode::cancel), aeolus::status::ok);
    auto pr = exec.poll(aeolus::execution_policy::unbounded());
    EXPECT_EQ(pr.code, aeolus::status::ok);
    EXPECT_EQ(c.executed, 0U);
    EXPECT_EQ(c.cancelled, 4U);

    // Reset stop and verify drain mode executes all queued work.
    EXPECT_EQ(exec.reset_stop(), aeolus::status::ok);
    for (int i = 0; i < 3; ++i)
    {
        ASSERT_TRUE(exec.post(aeolus::work_item{exec_cb, cancel_cb, &c}).ok());
    }
    EXPECT_EQ(exec.shutdown(aeolus::shutdown_mode::drain), aeolus::status::ok);
    auto pr2 = exec.poll(aeolus::execution_policy::unbounded());
    EXPECT_EQ(pr2.code, aeolus::status::ok);
    EXPECT_EQ(c.executed, 3U);
    EXPECT_EQ(c.cancelled, 4U);

    const auto st = exec.stats();
    EXPECT_EQ(st.accepted_work, st.executed_work + st.cancelled_work + st.current_pending_work);
    EXPECT_EQ(exec.deinit(), aeolus::status::ok);
}

TEST(ExecutorCore, RecursiveEntryAndBusyDeinitRejected)
{
    aeolus::static_storage<2U, 4U, 2U> storage{};
    aeolus::executor_config cfg{};
    cfg.max_sources = 2U;
    cfg.max_work_items = 4U;
    cfg.max_timers = 2U;

    aeolus::executor exec;
    ASSERT_EQ(exec.init(cfg, storage), aeolus::status::ok);

    struct probe
    {
        aeolus::executor* exec = nullptr;
        aeolus::status poll_err = aeolus::status::ok;
        aeolus::status deinit_err = aeolus::status::ok;
    } p{&exec, aeolus::status::ok, aeolus::status::ok};

    auto cb = [](aeolus::work_id, void* raw) noexcept
    {
        auto* pr = static_cast<probe*>(raw);
        pr->poll_err = pr->exec->poll_one().code;
        pr->deinit_err = pr->exec->deinit();
    };

    ASSERT_TRUE(exec.post(aeolus::work_item{cb, nullptr, &p}).ok());
    auto pr = exec.poll_one();
    EXPECT_EQ(pr.code, aeolus::status::ok);
    EXPECT_EQ(p.poll_err, aeolus::status::recursive_entry);
    EXPECT_EQ(p.deinit_err, aeolus::status::busy);

    EXPECT_EQ(exec.deinit(), aeolus::status::ok);
}

TEST(ExecutorCore, TimersPeriodicSkipCatchUpAndRollover)
{
    aeolus::static_storage<2U, 4U, 8U> storage{};
    // Start near 64-bit wraparound to verify rollover-safe deadline math.
    const aeolus::timestamp_ns start = std::numeric_limits<aeolus::timestamp_ns>::max() - 500U;
    aeolus::virtual_clock clk(start);
    mock_waiter waiter{};
    waiter.clock = &clk;

    aeolus::executor_config cfg{};
    cfg.max_sources = 2U;
    cfg.max_work_items = 4U;
    cfg.max_timers = 8U;
    cfg.clock = clk.ops();
    cfg.wait = waiter.ops();

    aeolus::executor exec;
    ASSERT_EQ(exec.init(cfg, storage), aeolus::status::ok);

    struct timer_log
    {
        std::uint32_t fires = 0U;
        std::uint64_t total_missed = 0U;
        aeolus::timestamp_ns last_scheduled = 0U;
    } skip_log{}, catchup_log{}, oneshot_log{};

    auto cb = [](const aeolus::timer_event& ev, void* raw) noexcept
    {
        auto* log = static_cast<timer_log*>(raw);
        ++log->fires;
        log->total_missed += ev.missed_periods;
        log->last_scheduled = ev.scheduled_ns;
    };

    // One-shot crosses uint64_t wraparound boundary (+1000 ns).
    auto t1 =
        exec.register_relative_timer(1000U, 0U, aeolus::timer_policy::one_shot, cb, &oneshot_log);
    // Periodic skip every 100 ns starting at +100 ns.
    auto t2 = exec.register_relative_timer(100U, 100U, aeolus::timer_policy::periodic_skip, cb,
                                           &skip_log);
    // Periodic catch-up every 100 ns starting at +100 ns.
    auto t3 = exec.register_relative_timer(100U, 100U, aeolus::timer_policy::periodic_catch_up, cb,
                                           &catchup_log);
    ASSERT_TRUE(t1.ok() && t2.ok() && t3.ok());

    // Jump forward by 450 ns (missed 3 periods for both 100ns timers).
    clk.advance(450U);
    auto pr = exec.poll(aeolus::execution_policy::bounded(20U, 0U));
    EXPECT_EQ(pr.code, aeolus::status::ok);
    EXPECT_EQ(oneshot_log.fires, 0U);
    // periodic_skip fires once and skips ahead to start + 500.
    EXPECT_EQ(skip_log.fires, 1U);
    EXPECT_EQ(skip_log.total_missed, 3U);
    // periodic_catch_up catches up all 4 due deadlines (+100, +200, +300, +400).
    EXPECT_EQ(catchup_log.fires, 4U);

    // Jump past wraparound to +1100 ns: one-shot fires!
    clk.advance(650U);
    auto pr2 = exec.poll(aeolus::execution_policy::bounded(32U, 0U));
    EXPECT_EQ(pr2.code, aeolus::status::ok);
    EXPECT_EQ(oneshot_log.fires, 1U);
    EXPECT_EQ(oneshot_log.last_scheduled, start + 1000U);

    // Cancel remaining timers and verify stale rejection.
    EXPECT_EQ(exec.cancel_timer(t2.value()), aeolus::status::ok);
    EXPECT_EQ(exec.cancel_timer(t2.value()), aeolus::status::stale_handle);
    EXPECT_EQ(exec.cancel_timer(t3.value()), aeolus::status::ok);
    EXPECT_EQ(exec.deinit(), aeolus::status::ok);
}

TEST(ExecutorCore, FairnessPreventsStarvationAndRespectsBudgets)
{
    aeolus::static_storage<4U, 8U, 2U> storage{};
    aeolus::virtual_clock clk(0U);
    aeolus::executor_config cfg{};
    cfg.max_sources = 4U;
    cfg.max_work_items = 8U;
    cfg.max_timers = 2U;
    cfg.clock = clk.ops();

    aeolus::executor exec;
    ASSERT_EQ(exec.init(cfg, storage), aeolus::status::ok);

    struct greedy_ctx
    {
        aeolus::executor* exec = nullptr;
        aeolus::virtual_clock* clk = nullptr;
        std::uint32_t count = 0U;
    } greedy{&exec, &clk, 0U}, other{&exec, &clk, 0U};

    // Source 0 re-notifies itself every time it runs (continuously ready).
    auto greedy_cb = [](aeolus::source_id id, aeolus::event_mask, void* raw) noexcept
    {
        auto* c = static_cast<greedy_ctx*>(raw);
        ++c->count;
        c->clk->advance(10U);
        [[maybe_unused]] const auto st = c->exec->notify(id, aeolus::events::k_readable);
    };

    auto other_cb = [](aeolus::source_id id, aeolus::event_mask, void* raw) noexcept
    {
        auto* c = static_cast<greedy_ctx*>(raw);
        ++c->count;
        c->clk->advance(10U);
        [[maybe_unused]] const auto st = c->exec->notify(id, aeolus::events::k_readable);
    };

    std::uint32_t work_done = 0U;
    auto work_cb = [](aeolus::work_id, void* raw) noexcept
    { ++(*static_cast<std::uint32_t*>(raw)); };

    auto s0 = exec.register_source(greedy_cb, &greedy);
    auto s1 = exec.register_source(other_cb, &other);
    ASSERT_TRUE(s0.ok() && s1.ok());

    ASSERT_EQ(exec.notify(s0.value(), aeolus::events::k_readable), aeolus::status::ok);
    ASSERT_EQ(exec.notify(s1.value(), aeolus::events::k_readable), aeolus::status::ok);
    for (int i = 0; i < 4; ++i)
    {
        ASSERT_TRUE(exec.post(aeolus::work_item{work_cb, nullptr, &work_done}).ok());
    }

    // Operation budget = 10: greedy source must NOT starve s1 or queued work.
    auto pr = exec.poll(aeolus::execution_policy::bounded(10U, 0U));
    EXPECT_EQ(pr.code, aeolus::status::ok);
    EXPECT_EQ(pr.operations_executed, 10U);
    EXPECT_TRUE(pr.more_work_pending);
    EXPECT_GT(greedy.count, 0U);
    EXPECT_GT(other.count, 0U);
    EXPECT_EQ(work_done, 4U);

    // Cooperative time budget: each source callback advances virtual clock by 10 ns.
    auto pr_time = exec.poll(aeolus::execution_policy::bounded(100U, 25U));
    EXPECT_EQ(pr_time.code, aeolus::status::budget_exhausted);
    EXPECT_EQ(pr_time.operations_executed, 3U);

    EXPECT_EQ(exec.deinit(), aeolus::status::ok);
}

TEST(ExecutorCore, ZeroRuntimeHeapAllocations)
{
    aeolus::static_storage<8U, 16U, 8U> storage{};
    aeolus::virtual_clock clk(0U);
    aeolus::executor_config cfg{};
    cfg.max_sources = 8U;
    cfg.max_work_items = 16U;
    cfg.max_timers = 8U;
    cfg.clock = clk.ops();

    g_alloc_count.store(0U, std::memory_order_relaxed);
    g_track_allocs.store(true, std::memory_order_relaxed);

    aeolus::executor exec;
    ASSERT_EQ(exec.init(cfg, storage), aeolus::status::ok);

    std::uint32_t hits = 0U;
    auto s_cb = [](aeolus::source_id, aeolus::event_mask, void* ctx) noexcept
    { ++(*static_cast<std::uint32_t*>(ctx)); };
    auto w_cb = [](aeolus::work_id, void* ctx) noexcept { ++(*static_cast<std::uint32_t*>(ctx)); };
    auto t_cb = [](const aeolus::timer_event&, void* ctx) noexcept
    { ++(*static_cast<std::uint32_t*>(ctx)); };

    auto sid = exec.register_source(s_cb, &hits);
    ASSERT_TRUE(sid.ok());
    ASSERT_EQ(exec.dispatch_direct(sid.value(), aeolus::events::k_ready), aeolus::status::ok);
    ASSERT_EQ(exec.notify(sid.value(), aeolus::events::k_ready), aeolus::status::ok);
    ASSERT_TRUE(exec.post(aeolus::work_item{w_cb, nullptr, &hits}).ok());
    ASSERT_TRUE(
        exec.register_relative_timer(10U, 0U, aeolus::timer_policy::one_shot, t_cb, &hits).ok());

    clk.advance(20U);
    auto pr = exec.poll(aeolus::execution_policy::unbounded());
    ASSERT_EQ(pr.code, aeolus::status::ok);
    ASSERT_EQ(exec.deinit(), aeolus::status::ok);

    g_track_allocs.store(false, std::memory_order_relaxed);
    EXPECT_EQ(hits, 4U);
    EXPECT_EQ(g_alloc_count.load(std::memory_order_relaxed), 0U);
}

TEST(ExecutorCore, InlineCallableZeroHeap)
{
    int value = 0;
    aeolus::inline_callable<32U> fn([&value]() noexcept { value += 42; });
    EXPECT_TRUE(fn.valid());
    fn();
    EXPECT_EQ(value, 42);

    aeolus::inline_callable<32U> moved(std::move(fn));
    EXPECT_FALSE(fn.valid());
    EXPECT_TRUE(moved.valid());
    moved();
    EXPECT_EQ(value, 84);
}

TEST(ExecutorCore, ConcurrentProducersAndExactTerminalOutcomes)
{
    aeolus::static_storage<8U, 64U, 4U> storage{};
    mutex_sync sync{};
    aeolus::executor_config cfg{};
    cfg.max_sources = 8U;
    cfg.max_work_items = 64U;
    cfg.max_timers = 4U;
    cfg.sync = sync.ops();

    aeolus::executor exec;
    ASSERT_EQ(exec.init(cfg, storage), aeolus::status::ok);

    std::atomic<std::uint64_t> executed{0U};
    std::atomic<std::uint64_t> source_hits{0U};

    auto s_cb = [](aeolus::source_id, aeolus::event_mask, void* ctx) noexcept
    { static_cast<std::atomic<std::uint64_t>*>(ctx)->fetch_add(1U, std::memory_order_relaxed); };
    auto w_exec = [](aeolus::work_id, void* ctx) noexcept
    { static_cast<std::atomic<std::uint64_t>*>(ctx)->fetch_add(1U, std::memory_order_relaxed); };
    auto w_cancel = [](aeolus::work_id, void* ctx) noexcept
    { static_cast<std::atomic<std::uint64_t>*>(ctx)->fetch_add(1U, std::memory_order_relaxed); };

    auto sid = exec.register_source(s_cb, &source_hits);
    ASSERT_TRUE(sid.ok());

    constexpr int k_threads = 4;
    constexpr int k_per_thread = 1000;
    std::atomic<bool> done{false};
    std::atomic<std::uint64_t> accepted_by_producers{0U};

    std::thread consumer(
        [&]()
        {
            while (!done.load(std::memory_order_acquire) || exec.stats().current_pending_work > 0U)
            {
                [[maybe_unused]] const auto pr =
                    exec.poll(aeolus::execution_policy::bounded(32U, 0U));
                if (pr.operations_executed == 0U)
                {
                    std::this_thread::yield();
                }
            }
        });

    std::vector<std::thread> producers;
    for (int t = 0; t < k_threads; ++t)
    {
        producers.emplace_back(
            [&, t]()
            {
                for (int i = 0; i < k_per_thread; ++i)
                {
                    if ((i % 3) == 0)
                    {
                        [[maybe_unused]] const auto nst =
                            exec.notify(sid.value(), aeolus::events::k_ready);
                    }
                    auto res = exec.post(aeolus::work_item{w_exec, w_cancel, &executed});
                    if (res.ok())
                    {
                        accepted_by_producers.fetch_add(1U, std::memory_order_relaxed);
                        if (((i + t) % 17) == 0)
                        {
                            [[maybe_unused]] const auto cst = exec.cancel_work(res.value());
                        }
                    }
                }
            });
    }

    for (auto& th : producers)
    {
        th.join();
    }
    done.store(true, std::memory_order_release);
    consumer.join();

    // Drain any final work and verify exact accounting.
    [[maybe_unused]] const auto final_pr = exec.poll(aeolus::execution_policy::unbounded());
    const auto st = exec.stats();
    EXPECT_EQ(st.accepted_work, accepted_by_producers.load());
    EXPECT_EQ(st.current_pending_work, 0U);
    EXPECT_EQ(st.accepted_work, st.executed_work + st.cancelled_work);
    EXPECT_GT(source_hits.load(), 0U);
    EXPECT_EQ(exec.deinit(), aeolus::status::ok);
}

TEST(ExecutorCore, StatefulRandomizedModelInvariants)
{
    aeolus::static_storage<8U, 16U, 8U> storage{};
    aeolus::virtual_clock clk(0U);
    aeolus::executor_config cfg{};
    cfg.max_sources = 8U;
    cfg.max_work_items = 16U;
    cfg.max_timers = 8U;
    cfg.clock = clk.ops();

    aeolus::executor exec;
    ASSERT_EQ(exec.init(cfg, storage), aeolus::status::ok);

    std::mt19937 rng(20261210U);
    std::vector<aeolus::source_id> sources;
    std::vector<aeolus::work_id> works;
    std::vector<aeolus::timer_id> timers;

    std::uint64_t exec_count = 0U;

    auto s_cb = [](aeolus::source_id, aeolus::event_mask, void*) noexcept {};
    auto w_exec = [](aeolus::work_id, void* ctx) noexcept
    { ++(*static_cast<std::uint64_t*>(ctx)); };
    auto w_cancel = [](aeolus::work_id, void* ctx) noexcept
    { ++(*static_cast<std::uint64_t*>(ctx)); };
    auto t_cb = [](const aeolus::timer_event&, void*) noexcept {};

    for (int step = 0; step < 5000; ++step)
    {
        const int op = static_cast<int>(rng() % 10U);
        switch (op)
        {
        case 0:
            if (auto r = exec.register_source(s_cb); r.ok())
            {
                sources.push_back(r.value());
            }
            break;
        case 1:
            if (!sources.empty())
            {
                const std::size_t idx = rng() % sources.size();
                [[maybe_unused]] const auto st = exec.unregister_source(sources[idx]);
                sources.erase(sources.begin() + static_cast<std::ptrdiff_t>(idx));
            }
            break;
        case 2:
            if (!sources.empty())
            {
                [[maybe_unused]] const auto st =
                    exec.notify(sources[rng() % sources.size()], aeolus::events::k_ready);
            }
            break;
        case 3:
        case 4:
            if (auto r = exec.post(aeolus::work_item{w_exec, w_cancel, &exec_count}); r.ok())
            {
                works.push_back(r.value());
            }
            break;
        case 5:
            if (!works.empty())
            {
                const std::size_t idx = rng() % works.size();
                [[maybe_unused]] const auto st = exec.cancel_work(works[idx]);
                works.erase(works.begin() + static_cast<std::ptrdiff_t>(idx));
            }
            break;
        case 6:
            if (auto r = exec.register_relative_timer((rng() % 50U) + 1U, 0U,
                                                      aeolus::timer_policy::one_shot, t_cb);
                r.ok())
            {
                timers.push_back(r.value());
            }
            break;
        case 7:
            if (!timers.empty())
            {
                const std::size_t idx = rng() % timers.size();
                [[maybe_unused]] const auto st = exec.cancel_timer(timers[idx]);
                timers.erase(timers.begin() + static_cast<std::ptrdiff_t>(idx));
            }
            break;
        case 8:
            clk.advance((rng() % 20U) + 1U);
            break;
        case 9:
        {
            [[maybe_unused]] const auto pr =
                exec.poll(aeolus::execution_policy::bounded((rng() % 8U) + 1U, 0U));
            break;
        }
        default:
            break;
        }

        const auto st = exec.stats();
        ASSERT_EQ(st.accepted_work, st.executed_work + st.cancelled_work + st.current_pending_work);
    }

    EXPECT_EQ(exec.deinit(), aeolus::status::ok);
    EXPECT_EQ(exec.stats().current_pending_work, 0U);
}

} // namespace
