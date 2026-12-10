// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/adapters/elysium_contract.hpp"

#include <gtest/gtest.h>

namespace
{

TEST(ElysiumBoundary, NativeBypassWithoutExecutor)
{
    std::uint32_t observed_channel = 0U;
    aeolus::event_mask observed_mask = 0U;

    struct capture
    {
        std::uint32_t* ch;
        aeolus::event_mask* ev;
    } cap{&observed_channel, &observed_mask};

    auto native_cb = [](std::uint32_t ch, aeolus::event_mask ev, void* ctx) noexcept
    {
        auto* c = static_cast<capture*>(ctx);
        *c->ch = ch;
        *c->ev = ev;
    };

    EXPECT_EQ(aeolus::elysium::integration_boundary::deliver_native_bypass(
                  native_cb, 7U, aeolus::events::k_ready, &cap),
              aeolus::status::ok);
    EXPECT_EQ(observed_channel, 7U);
    EXPECT_EQ(observed_mask, aeolus::events::k_ready);
}

TEST(ElysiumBoundary, ContextValidationAndIncrementalKernelExecution)
{
    aeolus::virtual_clock clk(0U);

    // ISR context cannot own an executor.
    aeolus::elysium::host_hooks isr_hooks{};
    isr_hooks.context_kind = aeolus::elysium::execution_context::interrupt_handler;
    isr_hooks.sync = aeolus::simulated_isr_sync_ops();
    EXPECT_EQ(
        aeolus::elysium::integration_boundary::make_executor_config(isr_hooks, 4U, 4U, 4U).error(),
        aeolus::status::unsupported);

    // Kernel context requires ISR-safe sync_ops.
    aeolus::elysium::host_hooks bad_kernel_hooks{};
    bad_kernel_hooks.context_kind = aeolus::elysium::execution_context::privileged_kernel;
    bad_kernel_hooks.sync = aeolus::null_sync_ops();
    EXPECT_EQ(aeolus::elysium::integration_boundary::make_executor_config(bad_kernel_hooks, 4U, 4U,
                                                                          4U)
                  .error(),
              aeolus::status::unsupported);

    // Valid kernel context: incremental direct + deferred execution without blocking run().
    aeolus::elysium::host_hooks kernel_hooks{};
    kernel_hooks.context_kind = aeolus::elysium::execution_context::privileged_kernel;
    kernel_hooks.sync = aeolus::simulated_isr_sync_ops();
    kernel_hooks.clock = clk.ops();

    auto cfg_res =
        aeolus::elysium::integration_boundary::make_executor_config(kernel_hooks, 4U, 8U, 4U);
    ASSERT_TRUE(cfg_res.ok());

    aeolus::static_storage<4U, 8U, 4U> storage{};
    aeolus::executor exec;
    ASSERT_EQ(exec.init(cfg_res.value(), storage), aeolus::status::ok);

    int direct_hits = 0;
    auto src_cb = [](aeolus::source_id, aeolus::event_mask, void* ctx) noexcept
    { ++(*static_cast<int*>(ctx)); };
    auto sid = exec.register_source(src_cb, &direct_hits);
    ASSERT_TRUE(sid.ok());

    EXPECT_EQ(aeolus::elysium::integration_boundary::deliver_direct(exec, sid.value(),
                                                                    aeolus::events::k_ready),
              aeolus::status::ok);
    EXPECT_EQ(direct_hits, 1);

    int deferred_hits = 0;
    auto w_cb = [](aeolus::work_id, void* ctx) noexcept { ++(*static_cast<int*>(ctx)); };
    ASSERT_TRUE(exec.post_from_isr(aeolus::work_item{w_cb, nullptr, &deferred_hits}).ok());

    const auto pr = aeolus::elysium::integration_boundary::step_bounded(exec, 4U);
    EXPECT_EQ(pr.code, aeolus::status::ok);
    EXPECT_EQ(deferred_hits, 1);
    EXPECT_EQ(exec.deinit(), aeolus::status::ok);
}

} // namespace
