// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/c_api/aeolus.h"
#include "aeolus/core/executor.hpp"

#include <cstring>
#include <new>

namespace
{

struct c_source_trampoline
{
    aeolus_source_cb_t cb = nullptr;
    void* ctx = nullptr;
};

struct c_work_trampoline
{
    aeolus_work_cb_t exec_cb = nullptr;
    aeolus_work_cancel_cb_t cancel_cb = nullptr;
    void* ctx = nullptr;
    bool in_use = false;
};

struct c_timer_trampoline
{
    aeolus_timer_cb_t cb = nullptr;
    void* ctx = nullptr;
};

struct c_executor_wrapper
{
    aeolus::executor exec{};
    aeolus_sync_ops_t c_sync{};
    aeolus_clock_ops_t c_clock{};
    aeolus_wait_ops_t c_wait{};
    c_source_trampoline* source_trampolines = nullptr;
    c_work_trampoline* work_trampolines = nullptr;
    c_timer_trampoline* timer_trampolines = nullptr;
    uint32_t max_sources = 0U;
    uint32_t max_work_items = 0U;
    uint32_t max_timers = 0U;
    bool constructed = false;
};

static_assert(sizeof(c_executor_wrapper) <= sizeof(aeolus_executor_t),
              "aeolus_executor_t opaque storage is too small for c_executor_wrapper");
static_assert(alignof(c_executor_wrapper) <= alignof(aeolus_executor_t),
              "aeolus_executor_t alignment is insufficient for c_executor_wrapper");

c_executor_wrapper* to_wrapper(aeolus_executor_t* exec) noexcept
{
    return std::launder(reinterpret_cast<c_executor_wrapper*>(exec));
}

const c_executor_wrapper* to_wrapper(const aeolus_executor_t* exec) noexcept
{
    return std::launder(reinterpret_cast<const c_executor_wrapper*>(exec));
}

aeolus_status_t to_c_status(aeolus::status st) noexcept
{
    return static_cast<aeolus_status_t>(st);
}

aeolus::status to_cpp_status(aeolus_status_t st) noexcept
{
    return static_cast<aeolus::status>(st);
}

std::uintptr_t c_sync_enter_bridge(void* ctx) noexcept
{
    const auto* s = static_cast<const aeolus_sync_ops_t*>(ctx);
    return s->enter_critical(s->context);
}

void c_sync_exit_bridge(void* ctx, std::uintptr_t saved) noexcept
{
    const auto* s = static_cast<const aeolus_sync_ops_t*>(ctx);
    s->exit_critical(s->context, saved);
}

std::uintptr_t c_sync_enter_isr_bridge(void* ctx) noexcept
{
    const auto* s = static_cast<const aeolus_sync_ops_t*>(ctx);
    return s->enter_critical_from_isr(s->context);
}

void c_sync_exit_isr_bridge(void* ctx, std::uintptr_t saved) noexcept
{
    const auto* s = static_cast<const aeolus_sync_ops_t*>(ctx);
    s->exit_critical_from_isr(s->context, saved);
}

aeolus::timestamp_ns c_clock_now_bridge(void* ctx) noexcept
{
    const auto* c = static_cast<const aeolus_clock_ops_t*>(ctx);
    return c->now_ns(c->context);
}

aeolus::status c_wait_until_bridge(void* ctx, aeolus::timestamp_ns deadline_ns,
                                   bool has_deadline) noexcept
{
    const auto* w = static_cast<const aeolus_wait_ops_t*>(ctx);
    return to_cpp_status(w->wait_until(w->context, deadline_ns, has_deadline));
}

void c_wake_bridge(void* ctx) noexcept
{
    const auto* w = static_cast<const aeolus_wait_ops_t*>(ctx);
    w->wake(w->context);
}

void c_wake_isr_bridge(void* ctx) noexcept
{
    const auto* w = static_cast<const aeolus_wait_ops_t*>(ctx);
    w->wake_from_isr(w->context);
}

void source_callback_bridge(aeolus::source_id id, aeolus::event_mask events, void* ctx) noexcept
{
    const auto* wrapper = static_cast<const c_executor_wrapper*>(ctx);
    if ((wrapper == nullptr) || (id.index >= wrapper->max_sources))
    {
        return;
    }
    const c_source_trampoline& tr = wrapper->source_trampolines[id.index];
    if (tr.cb != nullptr)
    {
        const aeolus_source_id_t cid{id.index, id.generation};
        tr.cb(cid, events, tr.ctx);
    }
}

void work_exec_bridge(aeolus::work_id id, void* ctx) noexcept
{
    auto* tr = static_cast<c_work_trampoline*>(ctx);
    if (tr == nullptr)
    {
        return;
    }
    const aeolus_work_cb_t cb = tr->exec_cb;
    void* user_ctx = tr->ctx;
    tr->exec_cb = nullptr;
    tr->cancel_cb = nullptr;
    tr->ctx = nullptr;
    tr->in_use = false;
    if (cb != nullptr)
    {
        const aeolus_work_id_t cid{id.index, id.generation};
        cb(cid, user_ctx);
    }
}

void work_cancel_bridge(aeolus::work_id id, void* ctx) noexcept
{
    auto* tr = static_cast<c_work_trampoline*>(ctx);
    if (tr == nullptr)
    {
        return;
    }
    const aeolus_work_cancel_cb_t cb = tr->cancel_cb;
    void* user_ctx = tr->ctx;
    tr->exec_cb = nullptr;
    tr->cancel_cb = nullptr;
    tr->ctx = nullptr;
    tr->in_use = false;
    if (cb != nullptr)
    {
        const aeolus_work_id_t cid{id.index, id.generation};
        cb(cid, user_ctx);
    }
}

void timer_callback_bridge(const aeolus::timer_event& ev, void* ctx) noexcept
{
    const auto* wrapper = static_cast<const c_executor_wrapper*>(ctx);
    if ((wrapper == nullptr) || (ev.id.index >= wrapper->max_timers))
    {
        return;
    }
    const c_timer_trampoline& tr = wrapper->timer_trampolines[ev.id.index];
    if (tr.cb != nullptr)
    {
        aeolus_timer_event_t cev{};
        cev.id.index = ev.id.index;
        cev.id.generation = ev.id.generation;
        cev.scheduled_ns = ev.scheduled_ns;
        cev.actual_ns = ev.actual_ns;
        cev.missed_periods = ev.missed_periods;
        tr.cb(&cev, tr.ctx);
    }
}

aeolus::executor_config to_cpp_config(const aeolus_config_t& cfg,
                                      c_executor_wrapper* wrapper) noexcept
{
    aeolus::executor_config out{};
    out.max_sources = cfg.max_sources;
    out.max_work_items = cfg.max_work_items;
    out.max_timers = cfg.max_timers;
    out.default_policy.max_operations = cfg.default_policy.max_operations;
    out.default_policy.max_duration_ns = cfg.default_policy.max_duration_ns;

    if ((wrapper != nullptr) && (cfg.sync.enter_critical != nullptr) &&
        (cfg.sync.exit_critical != nullptr))
    {
        wrapper->c_sync = cfg.sync;
        out.sync.enter_critical = &c_sync_enter_bridge;
        out.sync.exit_critical = &c_sync_exit_bridge;
        out.sync.enter_critical_from_isr =
            (cfg.sync.enter_critical_from_isr != nullptr) ? &c_sync_enter_isr_bridge : nullptr;
        out.sync.exit_critical_from_isr =
            (cfg.sync.exit_critical_from_isr != nullptr) ? &c_sync_exit_isr_bridge : nullptr;
        out.sync.context = &wrapper->c_sync;
    }
    else
    {
        out.sync = aeolus::null_sync_ops();
    }

    if ((wrapper != nullptr) && (cfg.clock.now_ns != nullptr))
    {
        wrapper->c_clock = cfg.clock;
        out.clock.now_ns = &c_clock_now_bridge;
        out.clock.context = &wrapper->c_clock;
    }

    if ((wrapper != nullptr) && (cfg.wait.wait_until != nullptr) && (cfg.wait.wake != nullptr))
    {
        wrapper->c_wait = cfg.wait;
        out.wait.wait_until = &c_wait_until_bridge;
        out.wait.wake = &c_wake_bridge;
        out.wait.wake_from_isr = (cfg.wait.wake_from_isr != nullptr) ? &c_wake_isr_bridge : nullptr;
        out.wait.context = &wrapper->c_wait;
    }

    return out;
}

std::size_t c_trampoline_alignment() noexcept
{
    std::size_t a = aeolus::detail::max_alignment();
    if (alignof(c_source_trampoline) > a)
    {
        a = alignof(c_source_trampoline);
    }
    if (alignof(c_work_trampoline) > a)
    {
        a = alignof(c_work_trampoline);
    }
    if (alignof(c_timer_trampoline) > a)
    {
        a = alignof(c_timer_trampoline);
    }
    return a;
}

std::size_t compute_total_c_storage(const aeolus_config_t& cfg) noexcept
{
    const aeolus::executor_config cpp_cfg = to_cpp_config(cfg, nullptr);
    const aeolus::storage_layout core_req = aeolus::storage_requirements(cpp_cfg);
    std::size_t offset = core_req.bytes;
    if (cfg.max_sources > 0U)
    {
        offset = aeolus::detail::align_up(offset, alignof(c_source_trampoline));
        offset += static_cast<std::size_t>(cfg.max_sources) * sizeof(c_source_trampoline);
    }
    if (cfg.max_work_items > 0U)
    {
        offset = aeolus::detail::align_up(offset, alignof(c_work_trampoline));
        offset += static_cast<std::size_t>(cfg.max_work_items) * sizeof(c_work_trampoline);
    }
    if (cfg.max_timers > 0U)
    {
        offset = aeolus::detail::align_up(offset, alignof(c_timer_trampoline));
        offset += static_cast<std::size_t>(cfg.max_timers) * sizeof(c_timer_trampoline);
    }
    return offset;
}

aeolus_poll_result_t to_c_poll_result(const aeolus::poll_result& pr) noexcept
{
    aeolus_poll_result_t out{};
    out.code = to_c_status(pr.code);
    out.operations_executed = pr.operations_executed;
    out.more_work_pending = pr.more_work_pending;
    return out;
}

c_work_trampoline* acquire_work_trampoline(c_executor_wrapper* wrapper) noexcept
{
    for (uint32_t i = 0U; i < wrapper->max_work_items; ++i)
    {
        if (!wrapper->work_trampolines[i].in_use)
        {
            wrapper->work_trampolines[i].in_use = true;
            return &wrapper->work_trampolines[i];
        }
    }
    return nullptr;
}

} // namespace

extern "C"
{

    const char* aeolus_version_string(void)
    {
        return aeolus::k_version_string;
    }

    const char* aeolus_status_string(aeolus_status_t code)
    {
        return aeolus::to_string(to_cpp_status(code));
    }

    void aeolus_config_default(aeolus_config_t* out_cfg)
    {
        if (out_cfg == nullptr)
        {
            return;
        }
        std::memset(out_cfg, 0, sizeof(*out_cfg));
        out_cfg->max_sources = 16U;
        out_cfg->max_work_items = 32U;
        out_cfg->max_timers = 16U;
        out_cfg->default_policy.max_operations = 64U;
        out_cfg->default_policy.max_duration_ns = 0U;
    }

    size_t aeolus_storage_size(const aeolus_config_t* cfg)
    {
        if (cfg == nullptr)
        {
            return 0U;
        }
        return compute_total_c_storage(*cfg);
    }

    size_t aeolus_storage_align(const aeolus_config_t* cfg)
    {
        if (cfg == nullptr)
        {
            return 1U;
        }
        return c_trampoline_alignment();
    }

    aeolus_status_t aeolus_executor_init(aeolus_executor_t* exec, const aeolus_config_t* cfg,
                                         void* storage, size_t storage_bytes)
    {
        if ((exec == nullptr) || (cfg == nullptr))
        {
            return AEOLUS_ERR_INVALID_ARGUMENT;
        }

        const std::size_t req_bytes = compute_total_c_storage(*cfg);
        const std::size_t req_align = c_trampoline_alignment();
        if ((storage == nullptr) || (storage_bytes < req_bytes))
        {
            return AEOLUS_ERR_INSUFFICIENT_STORAGE;
        }
        if ((reinterpret_cast<std::uintptr_t>(storage) % req_align) != 0U)
        {
            return AEOLUS_ERR_MISALIGNED_STORAGE;
        }

        auto* wrapper = ::new (static_cast<void*>(exec)) c_executor_wrapper{};
        const aeolus::executor_config cpp_cfg = to_cpp_config(*cfg, wrapper);
        const aeolus::storage_layout core_req = aeolus::storage_requirements(cpp_cfg);

        auto* base = static_cast<std::byte*>(storage);
        const aeolus::status st = wrapper->exec.init(cpp_cfg, base, core_req.bytes);
        if (st != aeolus::status::ok)
        {
            wrapper->~c_executor_wrapper();
            return to_c_status(st);
        }

        std::size_t offset = core_req.bytes;
        wrapper->max_sources = cfg->max_sources;
        wrapper->max_work_items = cfg->max_work_items;
        wrapper->max_timers = cfg->max_timers;

        if (cfg->max_sources > 0U)
        {
            offset = aeolus::detail::align_up(offset, alignof(c_source_trampoline));
            wrapper->source_trampolines = reinterpret_cast<c_source_trampoline*>(base + offset);
            for (uint32_t i = 0U; i < cfg->max_sources; ++i)
            {
                ::new (static_cast<void*>(&wrapper->source_trampolines[i])) c_source_trampoline{};
            }
            offset += static_cast<std::size_t>(cfg->max_sources) * sizeof(c_source_trampoline);
        }

        if (cfg->max_work_items > 0U)
        {
            offset = aeolus::detail::align_up(offset, alignof(c_work_trampoline));
            wrapper->work_trampolines = reinterpret_cast<c_work_trampoline*>(base + offset);
            for (uint32_t i = 0U; i < cfg->max_work_items; ++i)
            {
                ::new (static_cast<void*>(&wrapper->work_trampolines[i])) c_work_trampoline{};
            }
            offset += static_cast<std::size_t>(cfg->max_work_items) * sizeof(c_work_trampoline);
        }

        if (cfg->max_timers > 0U)
        {
            offset = aeolus::detail::align_up(offset, alignof(c_timer_trampoline));
            wrapper->timer_trampolines = reinterpret_cast<c_timer_trampoline*>(base + offset);
            for (uint32_t i = 0U; i < cfg->max_timers; ++i)
            {
                ::new (static_cast<void*>(&wrapper->timer_trampolines[i])) c_timer_trampoline{};
            }
        }

        wrapper->constructed = true;
        return AEOLUS_OK;
    }

    aeolus_status_t aeolus_executor_deinit(aeolus_executor_t* exec)
    {
        if (exec == nullptr)
        {
            return AEOLUS_ERR_INVALID_ARGUMENT;
        }
        c_executor_wrapper* wrapper = to_wrapper(exec);
        if (!wrapper->constructed)
        {
            return AEOLUS_ERR_NOT_INITIALIZED;
        }
        const aeolus::status st = wrapper->exec.deinit();
        if (st == aeolus::status::ok)
        {
            wrapper->constructed = false;
            wrapper->~c_executor_wrapper();
        }
        return to_c_status(st);
    }

    aeolus_status_t aeolus_register_source(aeolus_executor_t* exec, aeolus_source_cb_t callback,
                                           void* context, aeolus_source_id_t* out_id)
    {
        if ((exec == nullptr) || (callback == nullptr) || (out_id == nullptr))
        {
            return AEOLUS_ERR_INVALID_ARGUMENT;
        }
        c_executor_wrapper* wrapper = to_wrapper(exec);
        if (!wrapper->constructed)
        {
            return AEOLUS_ERR_NOT_INITIALIZED;
        }
        const auto res = wrapper->exec.register_source(&source_callback_bridge, wrapper);
        if (!res.ok())
        {
            return to_c_status(res.error());
        }
        wrapper->source_trampolines[res.value().index].cb = callback;
        wrapper->source_trampolines[res.value().index].ctx = context;
        out_id->index = res.value().index;
        out_id->generation = res.value().generation;
        return AEOLUS_OK;
    }

    aeolus_status_t aeolus_unregister_source(aeolus_executor_t* exec, aeolus_source_id_t id)
    {
        if (exec == nullptr)
        {
            return AEOLUS_ERR_INVALID_ARGUMENT;
        }
        c_executor_wrapper* wrapper = to_wrapper(exec);
        if (!wrapper->constructed)
        {
            return AEOLUS_ERR_NOT_INITIALIZED;
        }
        const aeolus::status st =
            wrapper->exec.unregister_source(aeolus::source_id{id.index, id.generation});
        if ((st == aeolus::status::ok) && (id.index < wrapper->max_sources))
        {
            wrapper->source_trampolines[id.index].cb = nullptr;
            wrapper->source_trampolines[id.index].ctx = nullptr;
        }
        return to_c_status(st);
    }

    aeolus_status_t aeolus_dispatch_direct(aeolus_executor_t* exec, aeolus_source_id_t id,
                                           aeolus_event_mask_t events)
    {
        if (exec == nullptr)
        {
            return AEOLUS_ERR_INVALID_ARGUMENT;
        }
        c_executor_wrapper* wrapper = to_wrapper(exec);
        if (!wrapper->constructed)
        {
            return AEOLUS_ERR_NOT_INITIALIZED;
        }
        return to_c_status(
            wrapper->exec.dispatch_direct(aeolus::source_id{id.index, id.generation}, events));
    }

    aeolus_status_t aeolus_notify(aeolus_executor_t* exec, aeolus_source_id_t id,
                                  aeolus_event_mask_t events)
    {
        if (exec == nullptr)
        {
            return AEOLUS_ERR_INVALID_ARGUMENT;
        }
        c_executor_wrapper* wrapper = to_wrapper(exec);
        if (!wrapper->constructed)
        {
            return AEOLUS_ERR_NOT_INITIALIZED;
        }
        return to_c_status(
            wrapper->exec.notify(aeolus::source_id{id.index, id.generation}, events));
    }

    aeolus_status_t aeolus_notify_from_isr(aeolus_executor_t* exec, aeolus_source_id_t id,
                                           aeolus_event_mask_t events)
    {
        if (exec == nullptr)
        {
            return AEOLUS_ERR_INVALID_ARGUMENT;
        }
        c_executor_wrapper* wrapper = to_wrapper(exec);
        if (!wrapper->constructed)
        {
            return AEOLUS_ERR_NOT_INITIALIZED;
        }
        return to_c_status(
            wrapper->exec.notify_from_isr(aeolus::source_id{id.index, id.generation}, events));
    }

    aeolus_status_t aeolus_post_work(aeolus_executor_t* exec, aeolus_work_cb_t execute,
                                     aeolus_work_cancel_cb_t on_cancel, void* context,
                                     aeolus_work_id_t* out_id)
    {
        if ((exec == nullptr) || (execute == nullptr))
        {
            return AEOLUS_ERR_INVALID_ARGUMENT;
        }
        c_executor_wrapper* wrapper = to_wrapper(exec);
        if (!wrapper->constructed)
        {
            return AEOLUS_ERR_NOT_INITIALIZED;
        }
        c_work_trampoline* tr = acquire_work_trampoline(wrapper);
        if (tr == nullptr)
        {
            return AEOLUS_ERR_CAPACITY_EXHAUSTED;
        }
        tr->exec_cb = execute;
        tr->cancel_cb = on_cancel;
        tr->ctx = context;

        aeolus::work_item item{};
        item.execute = &work_exec_bridge;
        item.on_cancel = &work_cancel_bridge;
        item.context = tr;

        const auto res = wrapper->exec.post(item);
        if (!res.ok())
        {
            tr->exec_cb = nullptr;
            tr->cancel_cb = nullptr;
            tr->ctx = nullptr;
            tr->in_use = false;
            return to_c_status(res.error());
        }
        if (out_id != nullptr)
        {
            out_id->index = res.value().index;
            out_id->generation = res.value().generation;
        }
        return AEOLUS_OK;
    }

    aeolus_status_t aeolus_post_work_from_isr(aeolus_executor_t* exec, aeolus_work_cb_t execute,
                                              aeolus_work_cancel_cb_t on_cancel, void* context,
                                              aeolus_work_id_t* out_id)
    {
        if ((exec == nullptr) || (execute == nullptr))
        {
            return AEOLUS_ERR_INVALID_ARGUMENT;
        }
        c_executor_wrapper* wrapper = to_wrapper(exec);
        if (!wrapper->constructed)
        {
            return AEOLUS_ERR_NOT_INITIALIZED;
        }
        c_work_trampoline* tr = acquire_work_trampoline(wrapper);
        if (tr == nullptr)
        {
            return AEOLUS_ERR_CAPACITY_EXHAUSTED;
        }
        tr->exec_cb = execute;
        tr->cancel_cb = on_cancel;
        tr->ctx = context;

        aeolus::work_item item{};
        item.execute = &work_exec_bridge;
        item.on_cancel = &work_cancel_bridge;
        item.context = tr;

        const auto res = wrapper->exec.post_from_isr(item);
        if (!res.ok())
        {
            tr->exec_cb = nullptr;
            tr->cancel_cb = nullptr;
            tr->ctx = nullptr;
            tr->in_use = false;
            return to_c_status(res.error());
        }
        if (out_id != nullptr)
        {
            out_id->index = res.value().index;
            out_id->generation = res.value().generation;
        }
        return AEOLUS_OK;
    }

    aeolus_status_t aeolus_cancel_work(aeolus_executor_t* exec, aeolus_work_id_t id)
    {
        if (exec == nullptr)
        {
            return AEOLUS_ERR_INVALID_ARGUMENT;
        }
        c_executor_wrapper* wrapper = to_wrapper(exec);
        if (!wrapper->constructed)
        {
            return AEOLUS_ERR_NOT_INITIALIZED;
        }
        return to_c_status(wrapper->exec.cancel_work(aeolus::work_id{id.index, id.generation}));
    }

    aeolus_status_t aeolus_register_timer(aeolus_executor_t* exec,
                                          aeolus_timestamp_ns_t deadline_ns,
                                          aeolus_duration_ns_t period_ns,
                                          aeolus_timer_policy_t policy, aeolus_timer_cb_t callback,
                                          void* context, aeolus_timer_id_t* out_id)
    {
        if ((exec == nullptr) || (callback == nullptr) || (out_id == nullptr))
        {
            return AEOLUS_ERR_INVALID_ARGUMENT;
        }
        c_executor_wrapper* wrapper = to_wrapper(exec);
        if (!wrapper->constructed)
        {
            return AEOLUS_ERR_NOT_INITIALIZED;
        }
        const auto res = wrapper->exec.register_timer(deadline_ns, period_ns,
                                                      static_cast<aeolus::timer_policy>(policy),
                                                      &timer_callback_bridge, wrapper);
        if (!res.ok())
        {
            return to_c_status(res.error());
        }
        wrapper->timer_trampolines[res.value().index].cb = callback;
        wrapper->timer_trampolines[res.value().index].ctx = context;
        out_id->index = res.value().index;
        out_id->generation = res.value().generation;
        return AEOLUS_OK;
    }

    aeolus_status_t aeolus_cancel_timer(aeolus_executor_t* exec, aeolus_timer_id_t id)
    {
        if (exec == nullptr)
        {
            return AEOLUS_ERR_INVALID_ARGUMENT;
        }
        c_executor_wrapper* wrapper = to_wrapper(exec);
        if (!wrapper->constructed)
        {
            return AEOLUS_ERR_NOT_INITIALIZED;
        }
        const aeolus::status st =
            wrapper->exec.cancel_timer(aeolus::timer_id{id.index, id.generation});
        if ((st == aeolus::status::ok) && (id.index < wrapper->max_timers))
        {
            wrapper->timer_trampolines[id.index].cb = nullptr;
            wrapper->timer_trampolines[id.index].ctx = nullptr;
        }
        return to_c_status(st);
    }

    aeolus_poll_result_t aeolus_poll_one(aeolus_executor_t* exec)
    {
        if (exec == nullptr)
        {
            return aeolus_poll_result_t{AEOLUS_ERR_INVALID_ARGUMENT, 0U, false};
        }
        c_executor_wrapper* wrapper = to_wrapper(exec);
        if (!wrapper->constructed)
        {
            return aeolus_poll_result_t{AEOLUS_ERR_NOT_INITIALIZED, 0U, false};
        }
        return to_c_poll_result(wrapper->exec.poll_one());
    }

    aeolus_poll_result_t aeolus_poll(aeolus_executor_t* exec, aeolus_execution_policy_t policy)
    {
        if (exec == nullptr)
        {
            return aeolus_poll_result_t{AEOLUS_ERR_INVALID_ARGUMENT, 0U, false};
        }
        c_executor_wrapper* wrapper = to_wrapper(exec);
        if (!wrapper->constructed)
        {
            return aeolus_poll_result_t{AEOLUS_ERR_NOT_INITIALIZED, 0U, false};
        }
        return to_c_poll_result(wrapper->exec.poll(
            aeolus::execution_policy{policy.max_operations, policy.max_duration_ns}));
    }

    aeolus_poll_result_t aeolus_run_once(aeolus_executor_t* exec, aeolus_execution_policy_t policy)
    {
        if (exec == nullptr)
        {
            return aeolus_poll_result_t{AEOLUS_ERR_INVALID_ARGUMENT, 0U, false};
        }
        c_executor_wrapper* wrapper = to_wrapper(exec);
        if (!wrapper->constructed)
        {
            return aeolus_poll_result_t{AEOLUS_ERR_NOT_INITIALIZED, 0U, false};
        }
        return to_c_poll_result(wrapper->exec.run_once(
            aeolus::execution_policy{policy.max_operations, policy.max_duration_ns}));
    }

    aeolus_status_t aeolus_run(aeolus_executor_t* exec, aeolus_execution_policy_t policy)
    {
        if (exec == nullptr)
        {
            return AEOLUS_ERR_INVALID_ARGUMENT;
        }
        c_executor_wrapper* wrapper = to_wrapper(exec);
        if (!wrapper->constructed)
        {
            return AEOLUS_ERR_NOT_INITIALIZED;
        }
        return to_c_status(wrapper->exec.run(
            aeolus::execution_policy{policy.max_operations, policy.max_duration_ns}));
    }

    aeolus_status_t aeolus_stop(aeolus_executor_t* exec)
    {
        if (exec == nullptr)
        {
            return AEOLUS_ERR_INVALID_ARGUMENT;
        }
        c_executor_wrapper* wrapper = to_wrapper(exec);
        if (!wrapper->constructed)
        {
            return AEOLUS_ERR_NOT_INITIALIZED;
        }
        return to_c_status(wrapper->exec.stop());
    }

    aeolus_status_t aeolus_shutdown(aeolus_executor_t* exec, aeolus_shutdown_mode_t mode)
    {
        if (exec == nullptr)
        {
            return AEOLUS_ERR_INVALID_ARGUMENT;
        }
        c_executor_wrapper* wrapper = to_wrapper(exec);
        if (!wrapper->constructed)
        {
            return AEOLUS_ERR_NOT_INITIALIZED;
        }
        return to_c_status(wrapper->exec.shutdown(static_cast<aeolus::shutdown_mode>(mode)));
    }

    aeolus_status_t aeolus_reset_stop(aeolus_executor_t* exec)
    {
        if (exec == nullptr)
        {
            return AEOLUS_ERR_INVALID_ARGUMENT;
        }
        c_executor_wrapper* wrapper = to_wrapper(exec);
        if (!wrapper->constructed)
        {
            return AEOLUS_ERR_NOT_INITIALIZED;
        }
        return to_c_status(wrapper->exec.reset_stop());
    }

    aeolus_status_t aeolus_get_stats(const aeolus_executor_t* exec, aeolus_stats_t* out_stats)
    {
        if ((exec == nullptr) || (out_stats == nullptr))
        {
            return AEOLUS_ERR_INVALID_ARGUMENT;
        }
        const c_executor_wrapper* wrapper = to_wrapper(exec);
        if (!wrapper->constructed)
        {
            return AEOLUS_ERR_NOT_INITIALIZED;
        }
        const aeolus::executor_stats st = wrapper->exec.stats();
        out_stats->direct_dispatches = st.direct_dispatches;
        out_stats->notifications_posted = st.notifications_posted;
        out_stats->notifications_coalesced = st.notifications_coalesced;
        out_stats->notifications_dispatched = st.notifications_dispatched;
        out_stats->accepted_work = st.accepted_work;
        out_stats->executed_work = st.executed_work;
        out_stats->cancelled_work = st.cancelled_work;
        out_stats->rejected_work = st.rejected_work;
        out_stats->timers_fired = st.timers_fired;
        out_stats->timers_missed_periods = st.timers_missed_periods;
        out_stats->wakeups_issued = st.wakeups_issued;
        out_stats->wakeups_elided = st.wakeups_elided;
        out_stats->poll_cycles = st.poll_cycles;
        out_stats->current_sources = st.current_sources;
        out_stats->current_pending_work = st.current_pending_work;
        out_stats->current_timers = st.current_timers;
        return AEOLUS_OK;
    }

} // extern "C"
