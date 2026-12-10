// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/aeolus.hpp"
#include "aeolus/platforms/hosted.hpp"

#include <cstdint>
#include <cstdio>
#include <exception>
#include <stdexcept>

namespace
{

using callable_t = aeolus::inline_callable<64U>;

void invoke_inline_callable(aeolus::work_id, void* raw_ctx) noexcept
{
    auto* fn = static_cast<callable_t*>(raw_ctx);
    (*fn)();
}

struct exception_report
{
    bool caught = false;
    char message[64]{};
};

void record_exception(std::exception_ptr ex, void* raw_ctx) noexcept
{
    auto* report = static_cast<exception_report*>(raw_ctx);
    try
    {
        if (ex)
        {
            std::rethrow_exception(ex);
        }
    }
    catch (const std::exception& err)
    {
        report->caught = true;
        std::snprintf(report->message, sizeof(report->message), "%s", err.what());
    }
    catch (...)
    {
        report->caught = true;
        std::snprintf(report->message, sizeof(report->message), "unknown");
    }
}

void throwing_user_task(void*)
{
    throw std::runtime_error("hosted callback failed");
}

void healthy_follow_up(aeolus::work_id, void* raw_ctx) noexcept
{
    auto* flag = static_cast<bool*>(raw_ctx);
    *flag = true;
}

bool check(bool cond, const char* msg) noexcept
{
    if (!cond)
    {
        std::fprintf(stderr, "13_hosted_callable_convenience FAIL: %s\n", msg);
        return false;
    }
    return true;
}

} // namespace

int main()
{
    aeolus::static_storage<2U, 8U, 2U> storage{};
    aeolus::hosted::mutex_sync sync{};

    aeolus::executor_config cfg{};
    cfg.max_sources = 2U;
    cfg.max_work_items = 8U;
    cfg.max_timers = 2U;
    cfg.sync = sync.ops();
    cfg.clock = aeolus::hosted::steady_clock_ops();

    aeolus::executor exec{};
    if (!check(exec.init(cfg, storage) == aeolus::status::ok, "init"))
    {
        return 1;
    }

    // 1. Bounded zero-allocation inline_callable for non-throwing stateful lambdas.
    std::uint32_t accumulator = 10U;
    callable_t bound_lambda([&accumulator]() noexcept { accumulator += 32U; });
    if (!check(exec.post(aeolus::work_item{&invoke_inline_callable, nullptr, &bound_lambda}).ok(),
               "post inline_callable"))
    {
        return 1;
    }

    // 2. Hosted exception isolation boundary: prevents C++ exceptions from unwinding across
    //    the noexcept executor core, while routing diagnostics to an exception_sink.
    exception_report report{};
    aeolus::hosted::guarded_work_context guarded{};
    guarded.fn = &throwing_user_task;
    guarded.user_ctx = nullptr;
    guarded.on_exception = &record_exception;
    guarded.sink_ctx = &report;

    if (!check(exec.post(aeolus::work_item{&aeolus::hosted::guarded_work_trampoline, nullptr,
                                           &guarded})
                   .ok(),
               "post guarded throwing work"))
    {
        return 1;
    }

    // 3. Subsequent work item must still execute cleanly after the isolated exception.
    bool follow_up_ran = false;
    if (!check(exec.post(aeolus::work_item{&healthy_follow_up, nullptr, &follow_up_ran}).ok(),
               "post follow-up work"))
    {
        return 1;
    }

    const aeolus::poll_result pr = exec.poll();
    if (!check(pr.code == aeolus::status::ok && pr.operations_executed == 3U, "poll all 3"))
    {
        return 1;
    }
    if (!check(accumulator == 42U, "inline_callable updated accumulator"))
    {
        return 1;
    }
    if (!check(report.caught, "exception caught at boundary"))
    {
        return 1;
    }
    if (!check(follow_up_ran, "subsequent work unaffected"))
    {
        return 1;
    }

    if (!check(exec.deinit() == aeolus::status::ok, "deinit"))
    {
        return 1;
    }

    std::printf("13_hosted_callable_convenience: PASS (acc=%u, caught=\"%s\")\n", accumulator,
                report.message);
    return 0;
}
