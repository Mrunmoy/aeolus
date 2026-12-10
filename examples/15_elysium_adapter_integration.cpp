// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/adapters/elysium_contract.hpp"

#include <cstdint>
#include <cstdio>

namespace
{

struct kernel_metrics
{
    std::uint32_t native_bypass_hits = 0U;
    std::uint32_t last_channel = 0U;
    std::uint32_t direct_hits = 0U;
    std::uint32_t deferred_hits = 0U;
};

void on_native_kernel_event(std::uint32_t channel_id, aeolus::event_mask, void* raw_ctx) noexcept
{
    auto* metrics = static_cast<kernel_metrics*>(raw_ctx);
    ++metrics->native_bypass_hits;
    metrics->last_channel = channel_id;
}

void on_kernel_source(aeolus::source_id, aeolus::event_mask, void* raw_ctx) noexcept
{
    auto* metrics = static_cast<kernel_metrics*>(raw_ctx);
    ++metrics->direct_hits;
}

void on_kernel_deferred(aeolus::work_id, void* raw_ctx) noexcept
{
    auto* metrics = static_cast<kernel_metrics*>(raw_ctx);
    ++metrics->deferred_hits;
}

bool check(bool cond, const char* msg) noexcept
{
    if (!cond)
    {
        std::fprintf(stderr, "15_elysium_adapter_integration FAIL: %s\n", msg);
        return false;
    }
    return true;
}

} // namespace

int main()
{
    kernel_metrics metrics{};

    // 1. Native bypass path: delivers notifications directly without creating an executor.
    if (!check(aeolus::elysium::integration_boundary::deliver_native_bypass(
                   &on_native_kernel_event, 9U, aeolus::events::k_ready, &metrics) ==
                   aeolus::status::ok,
               "native bypass"))
    {
        return 1;
    }
    if (!check(metrics.native_bypass_hits == 1U && metrics.last_channel == 9U,
               "native bypass metrics"))
    {
        return 1;
    }

    // 2. Contract safety validation: ISR context cannot own an executor, and privileged_kernel
    //    requires ISR-safe critical sections.
    aeolus::elysium::host_hooks isr_hooks{};
    isr_hooks.context_kind = aeolus::elysium::execution_context::interrupt_handler;
    isr_hooks.sync = aeolus::simulated_isr_sync_ops();
    if (!check(aeolus::elysium::integration_boundary::make_executor_config(isr_hooks, 4U, 8U, 4U)
                       .error() == aeolus::status::unsupported,
               "ISR ownership rejected"))
    {
        return 1;
    }

    aeolus::elysium::host_hooks unsafe_kernel_hooks{};
    unsafe_kernel_hooks.context_kind = aeolus::elysium::execution_context::privileged_kernel;
    unsafe_kernel_hooks.sync = aeolus::null_sync_ops();
    if (!check(aeolus::elysium::integration_boundary::make_executor_config(unsafe_kernel_hooks, 4U,
                                                                           8U, 4U)
                       .error() == aeolus::status::unsupported,
               "kernel without ISR sync rejected"))
    {
        return 1;
    }

    // 3. Valid privileged kernel integration with incremental bounded stepping (no blocking run()).
    aeolus::virtual_clock clk(0U);
    aeolus::elysium::host_hooks kernel_hooks{};
    kernel_hooks.context_kind = aeolus::elysium::execution_context::privileged_kernel;
    kernel_hooks.sync = aeolus::simulated_isr_sync_ops();
    kernel_hooks.clock = clk.ops();

    const auto cfg_res =
        aeolus::elysium::integration_boundary::make_executor_config(kernel_hooks, 4U, 8U, 4U);
    if (!check(cfg_res.ok(), "valid kernel config"))
    {
        return 1;
    }

    aeolus::static_storage<4U, 8U, 4U> storage{};
    aeolus::executor exec{};
    if (!check(exec.init(cfg_res.value(), storage) == aeolus::status::ok, "executor init"))
    {
        return 1;
    }

    const auto src_res = exec.register_source(&on_kernel_source, &metrics);
    if (!check(src_res.ok(), "register kernel source"))
    {
        return 1;
    }

    // Direct bypass into registered source.
    if (!check(aeolus::elysium::integration_boundary::deliver_direct(
                   exec, src_res.value(), aeolus::events::k_ready) == aeolus::status::ok,
               "deliver_direct"))
    {
        return 1;
    }

    // ISR posts deferred work items; kernel steps incrementally with bounded budget.
    for (std::uint32_t i = 0U; i < 5U; ++i)
    {
        if (!check(
                exec.post_from_isr(aeolus::work_item{&on_kernel_deferred, nullptr, &metrics}).ok(),
                "post_from_isr"))
        {
            return 1;
        }
    }

    const aeolus::poll_result step1 = aeolus::elysium::integration_boundary::step_bounded(exec, 2U);
    if (!check(step1.code == aeolus::status::ok && step1.operations_executed == 2U &&
                   step1.more_work_pending,
               "kernel step 1"))
    {
        return 1;
    }

    const aeolus::poll_result step2 = aeolus::elysium::integration_boundary::step_bounded(exec, 8U);
    if (!check(step2.code == aeolus::status::ok && step2.operations_executed == 3U &&
                   !step2.more_work_pending,
               "kernel step 2"))
    {
        return 1;
    }

    if (!check(metrics.direct_hits == 1U && metrics.deferred_hits == 5U, "kernel metrics"))
    {
        return 1;
    }
    if (!check(exec.deinit() == aeolus::status::ok, "deinit"))
    {
        return 1;
    }

    std::printf("15_elysium_adapter_integration: PASS (native=%u, direct=%u, deferred=%u)\n",
                metrics.native_bypass_hits, metrics.direct_hits, metrics.deferred_hits);
    return 0;
}
