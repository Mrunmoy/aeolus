// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#pragma once

#include "aeolus/core/clock.hpp"
#include "aeolus/core/critical_section.hpp"
#include "aeolus/core/executor.hpp"
#include "aeolus/core/status.hpp"
#include "aeolus/core/types.hpp"

#include <cstdint>

namespace aeolus::elysium
{

/// Execution context classification for Elysium OS integration.
///
/// API Safety Matrix:
/// - `unprivileged_app`: Full `executor` API (single-owner dispatch, concurrent `notify`/`post`
///   with app-level `sync_ops`). `*_from_isr` rejected (`status::unsupported`).
/// - `privileged_kernel`: Incremental `dispatch_direct()`, `poll_one()`, `poll()`, `notify()`,
///   `post()`, and timers using kernel IRQ-safe `sync_ops`. Blocking `run()` is optional and
///   never mandatory.
/// - `interrupt_handler`: ONLY `notify_from_isr()` and `post_from_isr()` are permitted, and ONLY
///   when `sync_ops.isr_supported()` is true. All other APIs are forbidden in ISR context.
enum class execution_context : std::uint8_t
{
    unprivileged_app = 0,
    privileged_kernel,
    interrupt_handler
};

/// Direct native kernel notification handler signature.
/// Allows the Elysium kernel to deliver native notifications without requiring an Aeolus instance.
using native_notification_handler = void (*)(std::uint32_t channel_id,
                                             event_mask events,
                                             void* context) noexcept;

/// Platform-independent Elysium integration hooks.
/// Elysium supplies these callbacks; Aeolus has zero compile-time or link-time dependency on
/// Elysium, Aether, Chronos, Mnemosyne, Ouroboros, or Hephaestus.
struct host_hooks
{
    execution_context context_kind = execution_context::unprivileged_app;
    sync_ops sync{};
    clock_ops clock{};
    wait_ops wait{};
};

/// Elysium integration boundary adapter.
///
/// Supports both:
/// 1. Direct native notification bypass (no `aeolus::executor` required).
/// 2. Direct-to-executor dispatch (`dispatch_direct`) and bounded incremental execution
///    (`poll_one` / `poll`) inside an existing Elysium kernel or protected-application thread.
class integration_boundary
{
public:
    integration_boundary() noexcept = default;

    /// Validate and bind Elysium host hooks to build an `executor_config`.
    /// Rejects unsupported configurations (e.g., ISR context claiming blocking wait, or
    /// privileged kernel context missing ISR-safe critical sections).
    [[nodiscard]] static result<executor_config> make_executor_config(
        const host_hooks& hooks,
        std::uint32_t max_sources,
        std::uint32_t max_work_items,
        std::uint32_t max_timers,
        execution_policy default_policy = execution_policy::bounded(16U, 0U)) noexcept
    {
        if (!hooks.sync.valid())
        {
            return status::invalid_argument;
        }
        if (hooks.context_kind == execution_context::interrupt_handler)
        {
            // An executor cannot be initialized or run as an owner inside an ISR.
            return status::unsupported;
        }
        if ((hooks.context_kind == execution_context::privileged_kernel) &&
            !hooks.sync.isr_supported())
        {
            // Kernel-context executors must supply ISR-safe critical sections.
            return status::unsupported;
        }

        executor_config cfg{};
        cfg.max_sources = max_sources;
        cfg.max_work_items = max_work_items;
        cfg.max_timers = max_timers;
        cfg.default_policy = default_policy;
        cfg.sync = hooks.sync;
        cfg.clock = hooks.clock;
        cfg.wait = hooks.wait;
        return cfg;
    }

    /// Direct native notification bypass: invokes the native handler immediately without
    /// touching any `aeolus::executor` instance, queue, or lock.
    static status deliver_native_bypass(native_notification_handler handler,
                                        std::uint32_t channel_id,
                                        event_mask events,
                                        void* context) noexcept
    {
        if (handler == nullptr)
        {
            return status::invalid_argument;
        }
        handler(channel_id, events, context);
        return status::ok;
    }

    /// Deliver an already-received Elysium notification directly to a registered Aeolus source
    /// without intermediate queueing.
    static status deliver_direct(executor& exec, source_id id, event_mask events) noexcept
    {
        return exec.dispatch_direct(id, events);
    }

    /// Incremental bounded execution step suitable for kernel deferred-work hooks or
    /// cooperative Elysium service loops.
    static poll_result step_bounded(executor& exec,
                                    std::uint32_t max_ops,
                                    duration_ns max_duration_ns = 0U) noexcept
    {
        return exec.poll(execution_policy::bounded(max_ops, max_duration_ns));
    }
};

} // namespace aeolus::elysium
