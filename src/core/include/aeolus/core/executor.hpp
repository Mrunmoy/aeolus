// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#pragma once

#include "aeolus/core/clock.hpp"
#include "aeolus/core/critical_section.hpp"
#include "aeolus/core/status.hpp"
#include "aeolus/core/storage.hpp"
#include "aeolus/core/types.hpp"

#include <cstddef>
#include <cstdint>

namespace aeolus
{

/// Platform-independent, deterministic, zero-allocation event execution engine.
///
/// Ownership and lifetime contract:
/// - The caller owns the backing storage passed to `init()` and MUST keep it alive until
///   `deinit()` completes (or the executor is destroyed after quiescence).
/// - Single-owner execution: `poll_one()`, `poll()`, `run_once()`, `run()`, and `dispatch_direct()`
///   must be invoked by a single owner context. Concurrent or recursive dispatch entry is rejected
///   with `status::already_running` / `status::recursive_entry`.
/// - Thread/ISR safety: `notify()`, `post()`, `cancel_work()`, and `stop()` are safe from
///   concurrent producers when a thread-safe `sync_ops` is configured. `notify_from_isr()` and
///   `post_from_isr()` are safe from interrupt context when `sync_ops.isr_supported()` is true.
class executor
{
public:
    executor() noexcept = default;
    ~executor() noexcept;

    executor(const executor&) = delete;
    executor& operator=(const executor&) = delete;
    executor(executor&&) = delete;
    executor& operator=(executor&&) = delete;

    /// Initialize executor with caller-provided raw buffer meeting `storage_requirements(cfg)`.
    [[nodiscard]] status init(const executor_config& cfg,
                              std::byte* storage,
                              std::size_t storage_bytes) noexcept;

    /// Initialize executor with compile-time sized `static_storage`.
    template <std::uint32_t MaxSources, std::uint32_t MaxWorkItems, std::uint32_t MaxTimers>
    [[nodiscard]] status init(const executor_config& cfg,
                              static_storage<MaxSources, MaxWorkItems, MaxTimers>& storage) noexcept
    {
        return init(cfg, storage.data(), storage.size());
    }

    /// Deinitialize executor. Fails with `status::busy` if currently executing.
    /// Any remaining queued work items receive their `on_cancel` callback so terminal outcomes
    /// are reconciled before releasing caller storage.
    [[nodiscard]] status deinit() noexcept;

    [[nodiscard]] bool initialized() const noexcept;
    [[nodiscard]] bool running() const noexcept;
    [[nodiscard]] bool stop_requested() const noexcept;

    // -------------------------------------------------------------------------
    // Source registration & Direct / Coalescing execution
    // -------------------------------------------------------------------------

    [[nodiscard]] result<source_id> register_source(source_callback callback,
                                                    void* context = nullptr) noexcept;

    [[nodiscard]] status unregister_source(source_id id) noexcept;

    /// Direct execution path: dispatches an already-delivered native event directly to the
    /// registered handler with zero intermediate queue, allocation, copy, or syscall.
    [[nodiscard]] status dispatch_direct(source_id id, event_mask events) noexcept;

    /// Coalescing readiness notification (task/thread context).
    /// Repeated notifications for the same source OR their event masks without allocating.
    [[nodiscard]] status notify(source_id id, event_mask events = events::k_ready) noexcept;

    /// Coalescing readiness notification from ISR context.
    /// Requires `sync_ops.isr_supported()`.
    [[nodiscard]] status notify_from_isr(source_id id,
                                         event_mask events = events::k_ready) noexcept;

    // -------------------------------------------------------------------------
    // Individually queued deferred work
    // -------------------------------------------------------------------------

    /// Enqueue an individual deferred work item (task/thread context).
    /// Returns `status::capacity_exhausted` when full; never drops or overwrites accepted items.
    [[nodiscard]] result<work_id> post(const work_item& item) noexcept;

    /// Enqueue an individual deferred work item from ISR context.
    /// Requires `sync_ops.isr_supported()`.
    [[nodiscard]] result<work_id> post_from_isr(const work_item& item) noexcept;

    /// Request cancellation of a queued work item.
    /// The item's `on_cancel` callback executes on the owner context during dispatch or shutdown.
    [[nodiscard]] status cancel_work(work_id id) noexcept;

    // -------------------------------------------------------------------------
    // Logical timers & monotonic deadlines
    // -------------------------------------------------------------------------

    [[nodiscard]] result<timer_id> register_timer(timestamp_ns deadline_ns,
                                                  duration_ns period_ns,
                                                  timer_policy policy,
                                                  timer_callback callback,
                                                  void* context = nullptr) noexcept;

    [[nodiscard]] result<timer_id> register_relative_timer(duration_ns delay_ns,
                                                           duration_ns period_ns,
                                                           timer_policy policy,
                                                           timer_callback callback,
                                                           void* context = nullptr) noexcept;

    [[nodiscard]] status cancel_timer(timer_id id) noexcept;

    /// Query the earliest active timer deadline, if any.
    [[nodiscard]] bool next_deadline(timestamp_ns& out_deadline_ns) const noexcept;

    // -------------------------------------------------------------------------
    // Execution modes
    // -------------------------------------------------------------------------

    /// Execute at most one ready operation (non-blocking).
    [[nodiscard]] poll_result poll_one() noexcept;

    /// Execute ready operations up to `policy` limits (non-blocking).
    [[nodiscard]] poll_result poll(execution_policy policy) noexcept;
    [[nodiscard]] poll_result poll() noexcept;

    /// Wait via `wait_ops` if no work is ready (up to earliest timer deadline), then execute
    /// bounded ready operations.
    [[nodiscard]] poll_result run_once(execution_policy policy) noexcept;
    [[nodiscard]] poll_result run_once() noexcept;

    /// Run continuously until `stop()` or `shutdown()` is requested and satisfied.
    [[nodiscard]] status run(execution_policy policy) noexcept;
    [[nodiscard]] status run() noexcept;

    // -------------------------------------------------------------------------
    // Lifecycle & Observability
    // -------------------------------------------------------------------------

    /// Request stop with default `shutdown_mode::drain`.
    status stop() noexcept;

    /// Request stop with explicit drain or cancel semantics.
    status shutdown(shutdown_mode mode) noexcept;

    /// Clear stop flag so a quiescent executor can be run again.
    [[nodiscard]] status reset_stop() noexcept;

    [[nodiscard]] executor_stats stats() const noexcept;

private:
    enum class wait_state : std::uint8_t
    {
        active = 0,
        sleeping,
        woken
    };

    enum class dispatch_category : std::uint8_t
    {
        timers = 0,
        sources = 1,
        work = 2
    };

    struct scoped_critical;

    status notify_internal(source_id id, event_mask events, bool from_isr) noexcept;
    result<work_id> post_internal(const work_item& item, bool from_isr) noexcept;

    bool has_ready_work_locked(timestamp_ns now_ns, bool has_clock) const noexcept;
    bool execute_one_timer(timestamp_ns now_ns) noexcept;
    bool execute_one_source() noexcept;
    bool execute_one_work() noexcept;
    void cancel_all_pending_work() noexcept;

    void heap_push(std::uint32_t timer_index) noexcept;
    void heap_remove(std::uint32_t heap_pos) noexcept;
    void heap_sift_up(std::uint32_t pos) noexcept;
    void heap_sift_down(std::uint32_t pos) noexcept;

    executor_config m_config{};
    detail::source_slot* m_sources = nullptr;
    detail::work_slot* m_work = nullptr;
    detail::timer_slot* m_timers = nullptr;
    std::uint32_t* m_timer_heap = nullptr;

    std::uint32_t m_source_count = 0U;
    std::uint32_t m_pending_source_count = 0U;
    std::uint32_t m_source_cursor = 0U;

    std::uint32_t m_work_head = 0U;
    std::uint32_t m_work_tail = 0U;
    std::uint32_t m_work_count = 0U;

    std::uint32_t m_timer_count = 0U;
    std::uint32_t m_timer_heap_size = 0U;

    dispatch_category m_next_category = dispatch_category::timers;
    wait_state m_wait_state = wait_state::active;
    shutdown_mode m_shutdown_mode = shutdown_mode::drain;

    bool m_initialized = false;
    bool m_in_dispatch = false;
    bool m_running = false;
    bool m_stop_requested = false;

    executor_stats m_stats{};
};

} // namespace aeolus
