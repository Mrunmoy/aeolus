// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "aeolus/core/executor.hpp"

#include <cstring>
#include <new>

namespace aeolus
{

struct executor::scoped_critical
{
    const sync_ops& ops;
    bool from_isr;
    std::uintptr_t saved_state;

    scoped_critical(const sync_ops& sync, bool isr = false) noexcept
        : ops(sync)
        , from_isr(isr)
        , saved_state(isr ? sync.enter_critical_from_isr(sync.context)
                          : sync.enter_critical(sync.context))
    {
    }

    ~scoped_critical() noexcept
    {
        if (from_isr)
        {
            ops.exit_critical_from_isr(ops.context, saved_state);
        }
        else
        {
            ops.exit_critical(ops.context, saved_state);
        }
    }

    scoped_critical(const scoped_critical&) = delete;
    scoped_critical& operator=(const scoped_critical&) = delete;
};

executor::~executor() noexcept
{
    if (m_initialized && !m_in_dispatch && !m_running)
    {
        [[maybe_unused]] const status st = deinit();
    }
}

status executor::init(const executor_config& cfg,
                      std::byte* storage,
                      std::size_t storage_bytes) noexcept
{
    if (m_initialized)
    {
        return status::already_initialized;
    }
    if (!cfg.sync.valid())
    {
        return status::invalid_argument;
    }

    const storage_layout req = storage_requirements(cfg);
    if ((storage == nullptr) || (storage_bytes < req.bytes))
    {
        return status::insufficient_storage;
    }
    if ((reinterpret_cast<std::uintptr_t>(storage) % req.alignment) != 0U)
    {
        return status::misaligned_storage;
    }

    std::memset(storage, 0, req.bytes);

    std::size_t offset = 0U;
    m_sources = nullptr;
    m_work = nullptr;
    m_timers = nullptr;
    m_timer_heap = nullptr;

    if (cfg.max_sources > 0U)
    {
        offset = detail::align_up(offset, alignof(detail::source_slot));
        m_sources = reinterpret_cast<detail::source_slot*>(storage + offset);
        for (std::uint32_t i = 0U; i < cfg.max_sources; ++i)
        {
            ::new (static_cast<void*>(&m_sources[i])) detail::source_slot{};
        }
        offset += static_cast<std::size_t>(cfg.max_sources) * sizeof(detail::source_slot);
    }

    if (cfg.max_work_items > 0U)
    {
        offset = detail::align_up(offset, alignof(detail::work_slot));
        m_work = reinterpret_cast<detail::work_slot*>(storage + offset);
        for (std::uint32_t i = 0U; i < cfg.max_work_items; ++i)
        {
            ::new (static_cast<void*>(&m_work[i])) detail::work_slot{};
        }
        offset += static_cast<std::size_t>(cfg.max_work_items) * sizeof(detail::work_slot);
    }

    if (cfg.max_timers > 0U)
    {
        offset = detail::align_up(offset, alignof(detail::timer_slot));
        m_timers = reinterpret_cast<detail::timer_slot*>(storage + offset);
        for (std::uint32_t i = 0U; i < cfg.max_timers; ++i)
        {
            ::new (static_cast<void*>(&m_timers[i])) detail::timer_slot{};
        }
        offset += static_cast<std::size_t>(cfg.max_timers) * sizeof(detail::timer_slot);

        offset = detail::align_up(offset, alignof(std::uint32_t));
        m_timer_heap = reinterpret_cast<std::uint32_t*>(storage + offset);
        for (std::uint32_t i = 0U; i < cfg.max_timers; ++i)
        {
            m_timer_heap[i] = 0U;
        }
    }

    m_config = cfg;
    m_source_count = 0U;
    m_pending_source_count = 0U;
    m_source_cursor = 0U;
    m_work_head = 0U;
    m_work_tail = 0U;
    m_work_count = 0U;
    m_timer_count = 0U;
    m_timer_heap_size = 0U;
    m_next_category = dispatch_category::timers;
    m_wait_state = wait_state::active;
    m_shutdown_mode = shutdown_mode::drain;
    m_in_dispatch = false;
    m_running = false;
    m_stop_requested = false;
    m_stats = executor_stats{};
    m_initialized = true;

    return status::ok;
}

status executor::deinit() noexcept
{
    if (!m_initialized)
    {
        return status::not_initialized;
    }
    if (m_in_dispatch || m_running)
    {
        return status::busy;
    }

    cancel_all_pending_work();

    {
        scoped_critical lock(m_config.sync);
        m_sources = nullptr;
        m_work = nullptr;
        m_timers = nullptr;
        m_timer_heap = nullptr;
        m_source_count = 0U;
        m_pending_source_count = 0U;
        m_source_cursor = 0U;
        m_work_head = 0U;
        m_work_tail = 0U;
        m_work_count = 0U;
        m_timer_count = 0U;
        m_timer_heap_size = 0U;
        m_stop_requested = false;
        m_initialized = false;
    }

    return status::ok;
}

bool executor::initialized() const noexcept
{
    return m_initialized;
}

bool executor::running() const noexcept
{
    if (!m_initialized)
    {
        return false;
    }
    scoped_critical lock(m_config.sync);
    return m_running;
}

bool executor::stop_requested() const noexcept
{
    if (!m_initialized)
    {
        return false;
    }
    scoped_critical lock(m_config.sync);
    return m_stop_requested;
}

result<source_id> executor::register_source(source_callback callback, void* context) noexcept
{
    if (!m_initialized)
    {
        return status::not_initialized;
    }
    if (callback == nullptr)
    {
        return status::invalid_argument;
    }
    if (m_config.max_sources == 0U)
    {
        return status::capacity_exhausted;
    }

    scoped_critical lock(m_config.sync);
    for (std::uint32_t i = 0U; i < m_config.max_sources; ++i)
    {
        detail::source_slot& slot = m_sources[i];
        if (!slot.active)
        {
            slot.callback = callback;
            slot.context = context;
            slot.pending_events = events::k_none;
            slot.active = true;
            ++m_source_count;
            return source_id{i, slot.generation};
        }
    }

    return status::capacity_exhausted;
}

status executor::unregister_source(source_id id) noexcept
{
    if (!m_initialized)
    {
        return status::not_initialized;
    }
    if (!id.valid() || (id.index >= m_config.max_sources))
    {
        return status::invalid_argument;
    }

    scoped_critical lock(m_config.sync);
    detail::source_slot& slot = m_sources[id.index];
    if (!slot.active || (slot.generation != id.generation))
    {
        return status::stale_handle;
    }

    if (slot.pending_events != events::k_none)
    {
        slot.pending_events = events::k_none;
        if (m_pending_source_count > 0U)
        {
            --m_pending_source_count;
        }
    }

    slot.active = false;
    slot.callback = nullptr;
    slot.context = nullptr;
    slot.generation = next_generation(slot.generation);
    if (m_source_count > 0U)
    {
        --m_source_count;
    }
    return status::ok;
}

status executor::dispatch_direct(source_id id, event_mask events) noexcept
{
    if (!m_initialized)
    {
        return status::not_initialized;
    }
    if (!id.valid() || (id.index >= m_config.max_sources))
    {
        return status::invalid_argument;
    }
    if (m_in_dispatch)
    {
        return status::recursive_entry;
    }

    source_callback cb = nullptr;
    void* ctx = nullptr;
    {
        scoped_critical lock(m_config.sync);
        const detail::source_slot& slot = m_sources[id.index];
        if (!slot.active || (slot.generation != id.generation))
        {
            return status::stale_handle;
        }
        cb = slot.callback;
        ctx = slot.context;
        ++m_stats.direct_dispatches;
    }

    m_in_dispatch = true;
    cb(id, events, ctx);
    m_in_dispatch = false;
    return status::ok;
}

status executor::notify(source_id id, event_mask events) noexcept
{
    return notify_internal(id, events, false);
}

status executor::notify_from_isr(source_id id, event_mask events) noexcept
{
    if (!m_initialized)
    {
        return status::not_initialized;
    }
    if (!m_config.sync.isr_supported())
    {
        return status::unsupported;
    }
    return notify_internal(id, events, true);
}

status executor::notify_internal(source_id id, event_mask events, bool from_isr) noexcept
{
    if (!m_initialized)
    {
        return status::not_initialized;
    }
    if (!id.valid() || (id.index >= m_config.max_sources) || (events == events::k_none))
    {
        return status::invalid_argument;
    }

    bool should_wake = false;
    {
        scoped_critical lock(m_config.sync, from_isr);
        detail::source_slot& slot = m_sources[id.index];
        if (!slot.active || (slot.generation != id.generation))
        {
            return status::stale_handle;
        }

        if (slot.pending_events == events::k_none)
        {
            slot.pending_events = events;
            ++m_pending_source_count;
            ++m_stats.notifications_posted;
        }
        else
        {
            slot.pending_events |= events;
            ++m_stats.notifications_coalesced;
        }

        if (m_wait_state == wait_state::sleeping)
        {
            m_wait_state = wait_state::woken;
            should_wake = true;
            ++m_stats.wakeups_issued;
        }
        else
        {
            ++m_stats.wakeups_elided;
        }
    }

    if (should_wake)
    {
        if (from_isr)
        {
            if (m_config.wait.isr_wake_supported())
            {
                m_config.wait.wake_from_isr(m_config.wait.context);
            }
        }
        else if (m_config.wait.valid())
        {
            m_config.wait.wake(m_config.wait.context);
        }
    }

    return status::ok;
}

result<work_id> executor::post(const work_item& item) noexcept
{
    return post_internal(item, false);
}

result<work_id> executor::post_from_isr(const work_item& item) noexcept
{
    if (!m_initialized)
    {
        return status::not_initialized;
    }
    if (!m_config.sync.isr_supported())
    {
        return status::unsupported;
    }
    return post_internal(item, true);
}

result<work_id> executor::post_internal(const work_item& item, bool from_isr) noexcept
{
    if (!m_initialized)
    {
        return status::not_initialized;
    }
    if (item.execute == nullptr)
    {
        return status::invalid_argument;
    }

    work_id accepted_id{};
    bool should_wake = false;
    {
        scoped_critical lock(m_config.sync, from_isr);
        if ((m_config.max_work_items == 0U) || (m_work_count >= m_config.max_work_items))
        {
            ++m_stats.rejected_work;
            return status::capacity_exhausted;
        }

        const std::uint32_t idx = m_work_tail;
        detail::work_slot& slot = m_work[idx];
        slot.generation = next_generation(slot.generation);
        slot.execute = item.execute;
        slot.on_cancel = item.on_cancel;
        slot.context = item.context;
        slot.state = detail::work_slot_state::queued;

        m_work_tail = (m_work_tail + 1U) % m_config.max_work_items;
        ++m_work_count;
        ++m_stats.accepted_work;
        accepted_id = work_id{idx, slot.generation};

        if (m_wait_state == wait_state::sleeping)
        {
            m_wait_state = wait_state::woken;
            should_wake = true;
            ++m_stats.wakeups_issued;
        }
        else
        {
            ++m_stats.wakeups_elided;
        }
    }

    if (should_wake)
    {
        if (from_isr)
        {
            if (m_config.wait.isr_wake_supported())
            {
                m_config.wait.wake_from_isr(m_config.wait.context);
            }
        }
        else if (m_config.wait.valid())
        {
            m_config.wait.wake(m_config.wait.context);
        }
    }

    return accepted_id;
}

status executor::cancel_work(work_id id) noexcept
{
    if (!m_initialized)
    {
        return status::not_initialized;
    }
    if (!id.valid() || (id.index >= m_config.max_work_items))
    {
        return status::invalid_argument;
    }

    bool should_wake = false;
    {
        scoped_critical lock(m_config.sync);
        detail::work_slot& slot = m_work[id.index];
        if ((slot.state != detail::work_slot_state::queued) || (slot.generation != id.generation))
        {
            return status::stale_handle;
        }
        slot.state = detail::work_slot_state::cancel_requested;

        if (m_wait_state == wait_state::sleeping)
        {
            m_wait_state = wait_state::woken;
            should_wake = true;
            ++m_stats.wakeups_issued;
        }
    }

    if (should_wake && m_config.wait.valid())
    {
        m_config.wait.wake(m_config.wait.context);
    }

    return status::ok;
}

result<timer_id> executor::register_timer(timestamp_ns deadline_ns,
                                          duration_ns period_ns,
                                          timer_policy policy,
                                          timer_callback callback,
                                          void* context) noexcept
{
    if (!m_initialized)
    {
        return status::not_initialized;
    }
    if (callback == nullptr)
    {
        return status::invalid_argument;
    }
    if ((policy != timer_policy::one_shot) && (period_ns == 0U))
    {
        return status::invalid_argument;
    }
    if (m_config.max_timers == 0U)
    {
        return status::capacity_exhausted;
    }

    timer_id out_id{};
    bool should_wake = false;
    {
        scoped_critical lock(m_config.sync);
        bool found = false;
        for (std::uint32_t i = 0U; i < m_config.max_timers; ++i)
        {
            detail::timer_slot& slot = m_timers[i];
            if (!slot.active)
            {
                slot.callback = callback;
                slot.context = context;
                slot.deadline_ns = deadline_ns;
                slot.period_ns = period_ns;
                slot.policy = policy;
                slot.active = true;
                slot.in_heap = false;
                heap_push(i);
                ++m_timer_count;
                out_id = timer_id{i, slot.generation};
                found = true;
                break;
            }
        }
        if (!found)
        {
            return status::capacity_exhausted;
        }

        if (m_wait_state == wait_state::sleeping)
        {
            m_wait_state = wait_state::woken;
            should_wake = true;
            ++m_stats.wakeups_issued;
        }
    }

    if (should_wake && m_config.wait.valid())
    {
        m_config.wait.wake(m_config.wait.context);
    }

    return out_id;
}

result<timer_id> executor::register_relative_timer(duration_ns delay_ns,
                                                   duration_ns period_ns,
                                                   timer_policy policy,
                                                   timer_callback callback,
                                                   void* context) noexcept
{
    if (!m_initialized)
    {
        return status::not_initialized;
    }
    if (!m_config.clock.valid())
    {
        return status::unsupported;
    }
    const timestamp_ns now_ns = m_config.clock.now_ns(m_config.clock.context);
    return register_timer(now_ns + delay_ns, period_ns, policy, callback, context);
}

status executor::cancel_timer(timer_id id) noexcept
{
    if (!m_initialized)
    {
        return status::not_initialized;
    }
    if (!id.valid() || (id.index >= m_config.max_timers))
    {
        return status::invalid_argument;
    }

    scoped_critical lock(m_config.sync);
    detail::timer_slot& slot = m_timers[id.index];
    if (!slot.active || (slot.generation != id.generation))
    {
        return status::stale_handle;
    }

    if (slot.in_heap)
    {
        heap_remove(slot.heap_pos);
    }

    slot.active = false;
    slot.callback = nullptr;
    slot.context = nullptr;
    slot.generation = next_generation(slot.generation);
    if (m_timer_count > 0U)
    {
        --m_timer_count;
    }
    return status::ok;
}

bool executor::next_deadline(timestamp_ns& out_deadline_ns) const noexcept
{
    if (!m_initialized)
    {
        return false;
    }
    scoped_critical lock(m_config.sync);
    if (m_timer_heap_size == 0U)
    {
        return false;
    }
    out_deadline_ns = m_timers[m_timer_heap[0U]].deadline_ns;
    return true;
}

bool executor::has_ready_work_locked(timestamp_ns now_ns, bool has_clock) const noexcept
{
    if ((m_work_count > 0U) || (m_pending_source_count > 0U))
    {
        return true;
    }
    if (has_clock && (m_timer_heap_size > 0U))
    {
        const detail::timer_slot& earliest = m_timers[m_timer_heap[0U]];
        if (deadline_reached(now_ns, earliest.deadline_ns))
        {
            return true;
        }
    }
    return false;
}

bool executor::execute_one_timer(timestamp_ns now_ns) noexcept
{
    if (!m_config.clock.valid())
    {
        return false;
    }

    timer_callback cb = nullptr;
    void* ctx = nullptr;
    timer_event ev{};

    {
        scoped_critical lock(m_config.sync);
        if (m_timer_heap_size == 0U)
        {
            return false;
        }

        const std::uint32_t idx = m_timer_heap[0U];
        detail::timer_slot& slot = m_timers[idx];
        if (!deadline_reached(now_ns, slot.deadline_ns))
        {
            return false;
        }

        heap_remove(0U);

        cb = slot.callback;
        ctx = slot.context;
        ev.id = timer_id{idx, slot.generation};
        ev.scheduled_ns = slot.deadline_ns;
        ev.actual_ns = now_ns;
        ev.missed_periods = 0U;

        if (slot.policy == timer_policy::one_shot)
        {
            slot.active = false;
            slot.callback = nullptr;
            slot.context = nullptr;
            slot.generation = next_generation(slot.generation);
            if (m_timer_count > 0U)
            {
                --m_timer_count;
            }
        }
        else
        {
            const duration_ns elapsed = now_ns - slot.deadline_ns;
            const std::uint64_t missed = elapsed / slot.period_ns;
            ev.missed_periods = missed;
            m_stats.timers_missed_periods += missed;

            if (slot.policy == timer_policy::periodic_skip)
            {
                slot.deadline_ns += (missed + 1U) * slot.period_ns;
            }
            else
            {
                slot.deadline_ns += slot.period_ns;
            }
            heap_push(idx);
        }

        ++m_stats.timers_fired;
    }

    cb(ev, ctx);
    return true;
}

bool executor::execute_one_source() noexcept
{
    source_callback cb = nullptr;
    void* ctx = nullptr;
    source_id id{};
    event_mask events_to_deliver = events::k_none;

    {
        scoped_critical lock(m_config.sync);
        if ((m_pending_source_count == 0U) || (m_config.max_sources == 0U))
        {
            return false;
        }

        for (std::uint32_t offset = 0U; offset < m_config.max_sources; ++offset)
        {
            const std::uint32_t idx = (m_source_cursor + offset) % m_config.max_sources;
            detail::source_slot& slot = m_sources[idx];
            if (slot.active && (slot.pending_events != events::k_none))
            {
                cb = slot.callback;
                ctx = slot.context;
                id = source_id{idx, slot.generation};
                events_to_deliver = slot.pending_events;
                slot.pending_events = events::k_none;
                if (m_pending_source_count > 0U)
                {
                    --m_pending_source_count;
                }
                m_source_cursor = (idx + 1U) % m_config.max_sources;
                ++m_stats.notifications_dispatched;
                break;
            }
        }
    }

    if (cb == nullptr)
    {
        return false;
    }

    cb(id, events_to_deliver, ctx);
    return true;
}

bool executor::execute_one_work() noexcept
{
    work_callback exec_cb = nullptr;
    work_cancel_callback cancel_cb = nullptr;
    void* ctx = nullptr;
    work_id id{};
    bool is_cancelled = false;

    {
        scoped_critical lock(m_config.sync);
        if (m_work_count == 0U)
        {
            return false;
        }

        const std::uint32_t idx = m_work_head;
        detail::work_slot& slot = m_work[idx];
        id = work_id{idx, slot.generation};
        exec_cb = slot.execute;
        cancel_cb = slot.on_cancel;
        ctx = slot.context;
        is_cancelled = (slot.state == detail::work_slot_state::cancel_requested) ||
                       (m_stop_requested && (m_shutdown_mode == shutdown_mode::cancel));

        slot.execute = nullptr;
        slot.on_cancel = nullptr;
        slot.context = nullptr;
        slot.state = detail::work_slot_state::empty;
        m_work_head = (m_work_head + 1U) % m_config.max_work_items;
        --m_work_count;

        if (is_cancelled)
        {
            ++m_stats.cancelled_work;
        }
        else
        {
            ++m_stats.executed_work;
        }
    }

    if (is_cancelled)
    {
        if (cancel_cb != nullptr)
        {
            cancel_cb(id, ctx);
        }
    }
    else if (exec_cb != nullptr)
    {
        exec_cb(id, ctx);
    }

    return true;
}

void executor::cancel_all_pending_work() noexcept
{
    while (true)
    {
        work_cancel_callback cancel_cb = nullptr;
        void* ctx = nullptr;
        work_id id{};

        {
            scoped_critical lock(m_config.sync);
            if (m_work_count == 0U)
            {
                return;
            }

            const std::uint32_t idx = m_work_head;
            detail::work_slot& slot = m_work[idx];
            id = work_id{idx, slot.generation};
            cancel_cb = slot.on_cancel;
            ctx = slot.context;

            slot.execute = nullptr;
            slot.on_cancel = nullptr;
            slot.context = nullptr;
            slot.state = detail::work_slot_state::empty;
            m_work_head = (m_work_head + 1U) % m_config.max_work_items;
            --m_work_count;
            ++m_stats.cancelled_work;
        }

        if (cancel_cb != nullptr)
        {
            cancel_cb(id, ctx);
        }
    }
}

poll_result executor::poll_one() noexcept
{
    return poll(execution_policy::bounded(1U, 0U));
}

poll_result executor::poll() noexcept
{
    return poll(m_config.default_policy);
}

poll_result executor::poll(execution_policy policy) noexcept
{
    poll_result res{};
    if (!m_initialized)
    {
        res.code = status::not_initialized;
        return res;
    }
    if (m_in_dispatch)
    {
        res.code = status::recursive_entry;
        return res;
    }

    m_in_dispatch = true;
    const bool has_clock = m_config.clock.valid();
    const timestamp_ns start_ns = has_clock ? m_config.clock.now_ns(m_config.clock.context) : 0U;

    {
        scoped_critical lock(m_config.sync);
        ++m_stats.poll_cycles;
    }

    while (true)
    {
        if ((policy.max_operations > 0U) && (res.operations_executed >= policy.max_operations))
        {
            break;
        }
        if ((policy.max_duration_ns > 0U) && has_clock && (res.operations_executed > 0U))
        {
            const timestamp_ns now_ns = m_config.clock.now_ns(m_config.clock.context);
            if ((now_ns - start_ns) >= policy.max_duration_ns)
            {
                res.code = status::budget_exhausted;
                break;
            }
        }

        bool cancel_mode = false;
        {
            scoped_critical lock(m_config.sync);
            cancel_mode = m_stop_requested && (m_shutdown_mode == shutdown_mode::cancel);
        }
        if (cancel_mode)
        {
            if (execute_one_work())
            {
                ++res.operations_executed;
                continue;
            }
            break;
        }

        const timestamp_ns now_ns =
            has_clock ? m_config.clock.now_ns(m_config.clock.context) : 0U;

        bool executed = false;
        for (std::uint32_t attempt = 0U; attempt < 3U; ++attempt)
        {
            const std::uint32_t cat_idx =
                (static_cast<std::uint32_t>(m_next_category) + attempt) % 3U;
            const auto cat = static_cast<dispatch_category>(cat_idx);
            if (cat == dispatch_category::timers)
            {
                executed = execute_one_timer(now_ns);
            }
            else if (cat == dispatch_category::sources)
            {
                executed = execute_one_source();
            }
            else
            {
                executed = execute_one_work();
            }

            if (executed)
            {
                m_next_category = static_cast<dispatch_category>((cat_idx + 1U) % 3U);
                ++res.operations_executed;
                break;
            }
        }

        if (!executed)
        {
            break;
        }
    }

    {
        const timestamp_ns end_ns =
            has_clock ? m_config.clock.now_ns(m_config.clock.context) : 0U;
        scoped_critical lock(m_config.sync);
        res.more_work_pending = has_ready_work_locked(end_ns, has_clock);
    }

    m_in_dispatch = false;
    return res;
}

poll_result executor::run_once() noexcept
{
    return run_once(m_config.default_policy);
}

poll_result executor::run_once(execution_policy policy) noexcept
{
    poll_result res{};
    if (!m_initialized)
    {
        res.code = status::not_initialized;
        return res;
    }
    if (m_in_dispatch)
    {
        res.code = status::recursive_entry;
        return res;
    }

    const bool has_clock = m_config.clock.valid();
    bool need_wait = false;
    bool has_deadline = false;
    timestamp_ns deadline_ns = 0U;

    {
        const timestamp_ns now_ns =
            has_clock ? m_config.clock.now_ns(m_config.clock.context) : 0U;
        scoped_critical lock(m_config.sync);
        if (!m_stop_requested && !has_ready_work_locked(now_ns, has_clock) &&
            m_config.wait.valid())
        {
            m_wait_state = wait_state::sleeping;
            need_wait = true;
            if (m_timer_heap_size > 0U)
            {
                has_deadline = true;
                deadline_ns = m_timers[m_timer_heap[0U]].deadline_ns;
            }
        }
    }

    if (need_wait)
    {
        const status wait_st =
            m_config.wait.wait_until(m_config.wait.context, deadline_ns, has_deadline);
        {
            scoped_critical lock(m_config.sync);
            m_wait_state = wait_state::active;
        }
        if (wait_st != status::ok)
        {
            res.code = wait_st;
            return res;
        }
    }

    return poll(policy);
}

status executor::run() noexcept
{
    return run(m_config.default_policy);
}

status executor::run(execution_policy policy) noexcept
{
    if (!m_initialized)
    {
        return status::not_initialized;
    }

    {
        scoped_critical lock(m_config.sync);
        if (m_running)
        {
            return status::already_running;
        }
        if (m_in_dispatch)
        {
            return status::recursive_entry;
        }
        m_running = true;
    }

    status exit_status = status::ok;
    const bool has_clock = m_config.clock.valid();

    while (true)
    {
        const poll_result pr = poll(policy);
        if ((pr.code != status::ok) && (pr.code != status::budget_exhausted))
        {
            exit_status = pr.code;
            break;
        }

        bool should_exit = false;
        bool need_wait = false;
        bool has_deadline = false;
        timestamp_ns deadline_ns = 0U;

        {
            const timestamp_ns now_ns =
                has_clock ? m_config.clock.now_ns(m_config.clock.context) : 0U;
            scoped_critical lock(m_config.sync);
            const bool ready = has_ready_work_locked(now_ns, has_clock);
            if (m_stop_requested)
            {
                if ((m_shutdown_mode == shutdown_mode::cancel) || !ready)
                {
                    should_exit = true;
                }
            }
            else if (!ready)
            {
                if (m_config.wait.valid())
                {
                    m_wait_state = wait_state::sleeping;
                    need_wait = true;
                    if (m_timer_heap_size > 0U)
                    {
                        has_deadline = true;
                        deadline_ns = m_timers[m_timer_heap[0U]].deadline_ns;
                    }
                }
                else
                {
                    // Without a wait_ops mechanism, continuous run() would spin indefinitely.
                    exit_status = status::unsupported;
                    should_exit = true;
                }
            }
        }

        if (should_exit)
        {
            bool do_cancel_cleanup = false;
            {
                scoped_critical lock(m_config.sync);
                do_cancel_cleanup =
                    m_stop_requested && (m_shutdown_mode == shutdown_mode::cancel);
            }
            if (do_cancel_cleanup)
            {
                cancel_all_pending_work();
            }
            break;
        }

        if (need_wait)
        {
            const status wait_st =
                m_config.wait.wait_until(m_config.wait.context, deadline_ns, has_deadline);
            {
                scoped_critical lock(m_config.sync);
                m_wait_state = wait_state::active;
            }
            if (wait_st != status::ok)
            {
                exit_status = wait_st;
                break;
            }
        }
    }

    {
        scoped_critical lock(m_config.sync);
        m_running = false;
    }

    return exit_status;
}

status executor::stop() noexcept
{
    return shutdown(shutdown_mode::drain);
}

status executor::shutdown(shutdown_mode mode) noexcept
{
    if (!m_initialized)
    {
        return status::not_initialized;
    }

    bool should_wake = false;
    {
        scoped_critical lock(m_config.sync);
        m_stop_requested = true;
        m_shutdown_mode = mode;
        if (m_wait_state == wait_state::sleeping)
        {
            m_wait_state = wait_state::woken;
            should_wake = true;
            ++m_stats.wakeups_issued;
        }
    }

    if (should_wake && m_config.wait.valid())
    {
        m_config.wait.wake(m_config.wait.context);
    }

    return status::ok;
}

status executor::reset_stop() noexcept
{
    if (!m_initialized)
    {
        return status::not_initialized;
    }

    scoped_critical lock(m_config.sync);
    if (m_running)
    {
        return status::busy;
    }
    m_stop_requested = false;
    m_shutdown_mode = shutdown_mode::drain;
    return status::ok;
}

executor_stats executor::stats() const noexcept
{
    if (!m_initialized)
    {
        return executor_stats{};
    }

    scoped_critical lock(m_config.sync);
    executor_stats snap = m_stats;
    snap.current_sources = m_source_count;
    snap.current_pending_work = m_work_count;
    snap.current_timers = m_timer_count;
    return snap;
}

void executor::heap_push(std::uint32_t timer_index) noexcept
{
    const std::uint32_t pos = m_timer_heap_size;
    m_timer_heap[pos] = timer_index;
    m_timers[timer_index].heap_pos = pos;
    m_timers[timer_index].in_heap = true;
    ++m_timer_heap_size;
    heap_sift_up(pos);
}

void executor::heap_remove(std::uint32_t heap_pos) noexcept
{
    if (heap_pos >= m_timer_heap_size)
    {
        return;
    }

    const std::uint32_t removed_idx = m_timer_heap[heap_pos];
    m_timers[removed_idx].in_heap = false;
    --m_timer_heap_size;

    if (heap_pos == m_timer_heap_size)
    {
        return;
    }

    const std::uint32_t moved_idx = m_timer_heap[m_timer_heap_size];
    m_timer_heap[heap_pos] = moved_idx;
    m_timers[moved_idx].heap_pos = heap_pos;

    heap_sift_up(heap_pos);
    heap_sift_down(m_timers[moved_idx].heap_pos);
}

void executor::heap_sift_up(std::uint32_t pos) noexcept
{
    while (pos > 0U)
    {
        const std::uint32_t parent = (pos - 1U) / 2U;
        const std::uint32_t cur_idx = m_timer_heap[pos];
        const std::uint32_t par_idx = m_timer_heap[parent];
        if (!deadline_before(m_timers[cur_idx].deadline_ns, m_timers[par_idx].deadline_ns))
        {
            break;
        }
        m_timer_heap[pos] = par_idx;
        m_timers[par_idx].heap_pos = pos;
        m_timer_heap[parent] = cur_idx;
        m_timers[cur_idx].heap_pos = parent;
        pos = parent;
    }
}

void executor::heap_sift_down(std::uint32_t pos) noexcept
{
    while (true)
    {
        const std::uint32_t left = (2U * pos) + 1U;
        const std::uint32_t right = left + 1U;
        std::uint32_t smallest = pos;

        if ((left < m_timer_heap_size) &&
            deadline_before(m_timers[m_timer_heap[left]].deadline_ns,
                            m_timers[m_timer_heap[smallest]].deadline_ns))
        {
            smallest = left;
        }
        if ((right < m_timer_heap_size) &&
            deadline_before(m_timers[m_timer_heap[right]].deadline_ns,
                            m_timers[m_timer_heap[smallest]].deadline_ns))
        {
            smallest = right;
        }

        if (smallest == pos)
        {
            break;
        }

        const std::uint32_t pos_idx = m_timer_heap[pos];
        const std::uint32_t sm_idx = m_timer_heap[smallest];
        m_timer_heap[pos] = sm_idx;
        m_timers[sm_idx].heap_pos = pos;
        m_timer_heap[smallest] = pos_idx;
        m_timers[pos_idx].heap_pos = smallest;
        pos = smallest;
    }
}

} // namespace aeolus
