/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com> */

#ifndef AEOLUS_C_API_AEOLUS_H
#define AEOLUS_C_API_AEOLUS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    typedef enum aeolus_status
    {
        AEOLUS_OK = 0,
        AEOLUS_ERR_INVALID_ARGUMENT = 1,
        AEOLUS_ERR_NOT_INITIALIZED = 2,
        AEOLUS_ERR_ALREADY_INITIALIZED = 3,
        AEOLUS_ERR_INSUFFICIENT_STORAGE = 4,
        AEOLUS_ERR_MISALIGNED_STORAGE = 5,
        AEOLUS_ERR_CAPACITY_EXHAUSTED = 6,
        AEOLUS_ERR_NOT_FOUND = 7,
        AEOLUS_ERR_STALE_HANDLE = 8,
        AEOLUS_ERR_ALREADY_RUNNING = 9,
        AEOLUS_ERR_RECURSIVE_ENTRY = 10,
        AEOLUS_ERR_STOPPED = 11,
        AEOLUS_ERR_BUSY = 12,
        AEOLUS_ERR_UNSUPPORTED = 13,
        AEOLUS_ERR_BUDGET_EXHAUSTED = 14,
        AEOLUS_ERR_PLATFORM_ERROR = 15
    } aeolus_status_t;

    typedef uint32_t aeolus_event_mask_t;
    typedef uint64_t aeolus_timestamp_ns_t;
    typedef uint64_t aeolus_duration_ns_t;

#define AEOLUS_EVENT_NONE (0U)
#define AEOLUS_EVENT_READABLE (1U << 0U)
#define AEOLUS_EVENT_WRITABLE (1U << 1U)
#define AEOLUS_EVENT_ERROR (1U << 2U)
#define AEOLUS_EVENT_HANGUP (1U << 3U)
#define AEOLUS_EVENT_READY (1U << 4U)

    typedef struct aeolus_source_id
    {
        uint32_t index;
        uint32_t generation;
    } aeolus_source_id_t;

    typedef struct aeolus_timer_id
    {
        uint32_t index;
        uint32_t generation;
    } aeolus_timer_id_t;

    typedef struct aeolus_work_id
    {
        uint32_t index;
        uint32_t generation;
    } aeolus_work_id_t;

    typedef struct aeolus_timer_event
    {
        aeolus_timer_id_t id;
        aeolus_timestamp_ns_t scheduled_ns;
        aeolus_timestamp_ns_t actual_ns;
        uint64_t missed_periods;
    } aeolus_timer_event_t;

    typedef enum aeolus_timer_policy
    {
        AEOLUS_TIMER_ONE_SHOT = 0,
        AEOLUS_TIMER_PERIODIC_SKIP = 1,
        AEOLUS_TIMER_PERIODIC_CATCH_UP = 2
    } aeolus_timer_policy_t;

    typedef enum aeolus_shutdown_mode
    {
        AEOLUS_SHUTDOWN_DRAIN = 0,
        AEOLUS_SHUTDOWN_CANCEL = 1
    } aeolus_shutdown_mode_t;

    typedef void (*aeolus_source_cb_t)(aeolus_source_id_t id, aeolus_event_mask_t events,
                                       void* context);
    typedef void (*aeolus_work_cb_t)(aeolus_work_id_t id, void* context);
    typedef void (*aeolus_work_cancel_cb_t)(aeolus_work_id_t id, void* context);
    typedef void (*aeolus_timer_cb_t)(const aeolus_timer_event_t* event, void* context);

    typedef struct aeolus_sync_ops
    {
        uintptr_t (*enter_critical)(void* context);
        void (*exit_critical)(void* context, uintptr_t saved_state);
        uintptr_t (*enter_critical_from_isr)(void* context);
        void (*exit_critical_from_isr)(void* context, uintptr_t saved_state);
        void* context;
    } aeolus_sync_ops_t;

    typedef struct aeolus_clock_ops
    {
        aeolus_timestamp_ns_t (*now_ns)(void* context);
        void* context;
    } aeolus_clock_ops_t;

    typedef struct aeolus_wait_ops
    {
        aeolus_status_t (*wait_until)(void* context, aeolus_timestamp_ns_t deadline_ns,
                                      bool has_deadline);
        void (*wake)(void* context);
        void (*wake_from_isr)(void* context);
        void* context;
    } aeolus_wait_ops_t;

    typedef struct aeolus_execution_policy
    {
        uint32_t max_operations;
        aeolus_duration_ns_t max_duration_ns;
    } aeolus_execution_policy_t;

    typedef struct aeolus_config
    {
        uint32_t max_sources;
        uint32_t max_work_items;
        uint32_t max_timers;
        aeolus_execution_policy_t default_policy;
        aeolus_sync_ops_t sync;
        aeolus_clock_ops_t clock;
        aeolus_wait_ops_t wait;
    } aeolus_config_t;

    typedef struct aeolus_poll_result
    {
        aeolus_status_t code;
        uint32_t operations_executed;
        bool more_work_pending;
    } aeolus_poll_result_t;

    typedef struct aeolus_stats
    {
        uint64_t direct_dispatches;
        uint64_t notifications_posted;
        uint64_t notifications_coalesced;
        uint64_t notifications_dispatched;
        uint64_t accepted_work;
        uint64_t executed_work;
        uint64_t cancelled_work;
        uint64_t rejected_work;
        uint64_t timers_fired;
        uint64_t timers_missed_periods;
        uint64_t wakeups_issued;
        uint64_t wakeups_elided;
        uint64_t poll_cycles;
        uint32_t current_sources;
        uint32_t current_pending_work;
        uint32_t current_timers;
    } aeolus_stats_t;

    /* Opaque caller-owned executor instance (zero heap allocation). */
    typedef struct aeolus_executor
    {
        max_align_t opaque_storage[48];
    } aeolus_executor_t;

    const char* aeolus_version_string(void);
    const char* aeolus_status_string(aeolus_status_t code);

    void aeolus_config_default(aeolus_config_t* out_cfg);
    size_t aeolus_storage_size(const aeolus_config_t* cfg);
    size_t aeolus_storage_align(const aeolus_config_t* cfg);

    aeolus_status_t aeolus_executor_init(aeolus_executor_t* exec, const aeolus_config_t* cfg,
                                         void* storage, size_t storage_bytes);
    aeolus_status_t aeolus_executor_deinit(aeolus_executor_t* exec);

    aeolus_status_t aeolus_register_source(aeolus_executor_t* exec, aeolus_source_cb_t callback,
                                           void* context, aeolus_source_id_t* out_id);
    aeolus_status_t aeolus_unregister_source(aeolus_executor_t* exec, aeolus_source_id_t id);

    aeolus_status_t aeolus_dispatch_direct(aeolus_executor_t* exec, aeolus_source_id_t id,
                                           aeolus_event_mask_t events);
    aeolus_status_t aeolus_notify(aeolus_executor_t* exec, aeolus_source_id_t id,
                                  aeolus_event_mask_t events);
    aeolus_status_t aeolus_notify_from_isr(aeolus_executor_t* exec, aeolus_source_id_t id,
                                           aeolus_event_mask_t events);

    aeolus_status_t aeolus_post_work(aeolus_executor_t* exec, aeolus_work_cb_t execute,
                                     aeolus_work_cancel_cb_t on_cancel, void* context,
                                     aeolus_work_id_t* out_id);
    aeolus_status_t aeolus_post_work_from_isr(aeolus_executor_t* exec, aeolus_work_cb_t execute,
                                              aeolus_work_cancel_cb_t on_cancel, void* context,
                                              aeolus_work_id_t* out_id);
    aeolus_status_t aeolus_cancel_work(aeolus_executor_t* exec, aeolus_work_id_t id);

    aeolus_status_t aeolus_register_timer(aeolus_executor_t* exec,
                                          aeolus_timestamp_ns_t deadline_ns,
                                          aeolus_duration_ns_t period_ns,
                                          aeolus_timer_policy_t policy, aeolus_timer_cb_t callback,
                                          void* context, aeolus_timer_id_t* out_id);
    aeolus_status_t aeolus_cancel_timer(aeolus_executor_t* exec, aeolus_timer_id_t id);

    aeolus_poll_result_t aeolus_poll_one(aeolus_executor_t* exec);
    aeolus_poll_result_t aeolus_poll(aeolus_executor_t* exec, aeolus_execution_policy_t policy);
    aeolus_poll_result_t aeolus_run_once(aeolus_executor_t* exec, aeolus_execution_policy_t policy);
    aeolus_status_t aeolus_run(aeolus_executor_t* exec, aeolus_execution_policy_t policy);

    aeolus_status_t aeolus_stop(aeolus_executor_t* exec);
    aeolus_status_t aeolus_shutdown(aeolus_executor_t* exec, aeolus_shutdown_mode_t mode);
    aeolus_status_t aeolus_reset_stop(aeolus_executor_t* exec);
    aeolus_status_t aeolus_get_stats(const aeolus_executor_t* exec, aeolus_stats_t* out_stats);

#ifdef __cplusplus
}
#endif

#endif /* AEOLUS_C_API_AEOLUS_H */
