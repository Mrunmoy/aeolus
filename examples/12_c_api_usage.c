/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com> */

#include "aeolus/c_api/aeolus.h"

#include <stdalign.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CHECK_EXPR(expr)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if (!(expr))                                                                               \
        {                                                                                          \
            fprintf(stderr, "12_c_api_usage FAIL at %s:%d: %s\n", __FILE__, __LINE__, #expr);      \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

typedef struct c_demo_state
{
    uint64_t now_ns;
    uint32_t source_hits;
    aeolus_event_mask_t last_mask;
    uint32_t work_executed;
    uint32_t work_cancelled;
    uint32_t timer_fired;
} c_demo_state_t;

static aeolus_timestamp_ns_t demo_now_ns(void* ctx)
{
    return ((const c_demo_state_t*)ctx)->now_ns;
}

static void on_source(aeolus_source_id_t id, aeolus_event_mask_t events, void* ctx)
{
    (void)id;
    c_demo_state_t* st = (c_demo_state_t*)ctx;
    st->source_hits += 1U;
    st->last_mask = events;
}

static void on_work(aeolus_work_id_t id, void* ctx)
{
    (void)id;
    c_demo_state_t* st = (c_demo_state_t*)ctx;
    st->work_executed += 1U;
}

static void on_work_cancel(aeolus_work_id_t id, void* ctx)
{
    (void)id;
    c_demo_state_t* st = (c_demo_state_t*)ctx;
    st->work_cancelled += 1U;
}

static void on_timer(const aeolus_timer_event_t* ev, void* ctx)
{
    (void)ev;
    c_demo_state_t* st = (c_demo_state_t*)ctx;
    st->timer_fired += 1U;
}

int main(void)
{
    c_demo_state_t state;
    memset(&state, 0, sizeof(state));
    state.now_ns = 1000000ULL;

    aeolus_config_t cfg;
    aeolus_config_default(&cfg);
    cfg.max_sources = 4U;
    cfg.max_work_items = 8U;
    cfg.max_timers = 4U;
    cfg.clock.now_ns = demo_now_ns;
    cfg.clock.context = &state;

    const size_t req_bytes = aeolus_storage_size(&cfg);
    const size_t req_align = aeolus_storage_align(&cfg);
    CHECK_EXPR(req_bytes > 0U);
    CHECK_EXPR(req_bytes <= 4096U);
    CHECK_EXPR(req_align <= alignof(max_align_t));

    alignas(max_align_t) unsigned char backing[4096];
    aeolus_executor_t exec;
    CHECK_EXPR(aeolus_executor_init(&exec, &cfg, backing, sizeof(backing)) == AEOLUS_OK);

    aeolus_source_id_t sid = {0U, 0U};
    CHECK_EXPR(aeolus_register_source(&exec, on_source, &state, &sid) == AEOLUS_OK);
    CHECK_EXPR(aeolus_dispatch_direct(&exec, sid, AEOLUS_EVENT_READABLE) == AEOLUS_OK);
    CHECK_EXPR(state.source_hits == 1U);

    CHECK_EXPR(aeolus_notify(&exec, sid, AEOLUS_EVENT_READABLE) == AEOLUS_OK);
    CHECK_EXPR(aeolus_notify(&exec, sid, AEOLUS_EVENT_WRITABLE) == AEOLUS_OK);

    aeolus_work_id_t wid1 = {0U, 0U};
    aeolus_work_id_t wid2 = {0U, 0U};
    CHECK_EXPR(aeolus_post_work(&exec, on_work, on_work_cancel, &state, &wid1) == AEOLUS_OK);
    CHECK_EXPR(aeolus_post_work(&exec, on_work, on_work_cancel, &state, &wid2) == AEOLUS_OK);
    CHECK_EXPR(aeolus_cancel_work(&exec, wid2) == AEOLUS_OK);

    aeolus_timer_id_t tid = {0U, 0U};
    CHECK_EXPR(aeolus_register_timer(&exec, 2000000ULL, 0U, AEOLUS_TIMER_ONE_SHOT, on_timer, &state,
                                     &tid) == AEOLUS_OK);

    state.now_ns = 2500000ULL;
    const aeolus_execution_policy_t pol = {16U, 0U};
    const aeolus_poll_result_t pr = aeolus_poll(&exec, pol);
    CHECK_EXPR(pr.code == AEOLUS_OK);
    CHECK_EXPR(!pr.more_work_pending);
    CHECK_EXPR(state.source_hits == 2U);
    CHECK_EXPR(state.last_mask == (AEOLUS_EVENT_READABLE | AEOLUS_EVENT_WRITABLE));
    CHECK_EXPR(state.work_executed == 1U);
    CHECK_EXPR(state.work_cancelled == 1U);
    CHECK_EXPR(state.timer_fired == 1U);

    aeolus_stats_t stats;
    CHECK_EXPR(aeolus_get_stats(&exec, &stats) == AEOLUS_OK);
    CHECK_EXPR(stats.accepted_work == stats.executed_work + stats.cancelled_work);

    CHECK_EXPR(aeolus_unregister_source(&exec, sid) == AEOLUS_OK);
    CHECK_EXPR(aeolus_executor_deinit(&exec) == AEOLUS_OK);

    printf("12_c_api_usage: PASS (version=%s, status=%s, direct=%llu, executed=%llu)\n",
           aeolus_version_string(), aeolus_status_string(AEOLUS_OK),
           (unsigned long long)stats.direct_dispatches, (unsigned long long)stats.executed_work);
    return 0;
}
