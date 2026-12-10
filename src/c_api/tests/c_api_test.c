/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com> */

#include "aeolus/c_api/aeolus.h"

#include <assert.h>
#include <stdalign.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct test_state
{
    uint32_t source_calls;
    aeolus_event_mask_t last_events;
    uint32_t work_exec;
    uint32_t work_cancel;
    uint32_t timer_fires;
    uint64_t now_ns;
} test_state_t;

static aeolus_timestamp_ns_t test_now_ns(void* ctx)
{
    return ((const test_state_t*)ctx)->now_ns;
}

static void on_source(aeolus_source_id_t id, aeolus_event_mask_t events, void* ctx)
{
    (void)id;
    test_state_t* st = (test_state_t*)ctx;
    st->source_calls += 1U;
    st->last_events = events;
}

static void on_work(aeolus_work_id_t id, void* ctx)
{
    (void)id;
    test_state_t* st = (test_state_t*)ctx;
    st->work_exec += 1U;
}

static void on_work_cancel(aeolus_work_id_t id, void* ctx)
{
    (void)id;
    test_state_t* st = (test_state_t*)ctx;
    st->work_cancel += 1U;
}

static void on_timer(const aeolus_timer_event_t* ev, void* ctx)
{
    (void)ev;
    test_state_t* st = (test_state_t*)ctx;
    st->timer_fires += 1U;
}

int main(void)
{
    assert(strcmp(aeolus_version_string(), "0.1.0") == 0);
    assert(strcmp(aeolus_status_string(AEOLUS_OK), "ok") == 0);

    test_state_t state;
    memset(&state, 0, sizeof(state));
    state.now_ns = 1000U;

    aeolus_config_t cfg;
    aeolus_config_default(&cfg);
    cfg.max_sources = 4U;
    cfg.max_work_items = 4U;
    cfg.max_timers = 4U;
    cfg.clock.now_ns = test_now_ns;
    cfg.clock.context = &state;

    const size_t req_bytes = aeolus_storage_size(&cfg);
    assert(req_bytes > 0U);
    assert(req_bytes <= 4096U);

    alignas(max_align_t) unsigned char backing[4096];
    aeolus_executor_t exec;

    assert(aeolus_executor_init(&exec, &cfg, backing, sizeof(backing)) == AEOLUS_OK);

    aeolus_source_id_t sid = {0U, 0U};
    assert(aeolus_register_source(&exec, on_source, &state, &sid) == AEOLUS_OK);

    assert(aeolus_dispatch_direct(&exec, sid, AEOLUS_EVENT_READABLE) == AEOLUS_OK);
    assert(state.source_calls == 1U);
    assert(state.last_events == AEOLUS_EVENT_READABLE);

    assert(aeolus_notify(&exec, sid, AEOLUS_EVENT_READABLE) == AEOLUS_OK);
    assert(aeolus_notify(&exec, sid, AEOLUS_EVENT_WRITABLE) == AEOLUS_OK);

    aeolus_work_id_t wid1 = {0U, 0U};
    aeolus_work_id_t wid2 = {0U, 0U};
    assert(aeolus_post_work(&exec, on_work, on_work_cancel, &state, &wid1) == AEOLUS_OK);
    assert(aeolus_post_work(&exec, on_work, on_work_cancel, &state, &wid2) == AEOLUS_OK);
    assert(aeolus_cancel_work(&exec, wid2) == AEOLUS_OK);

    aeolus_timer_id_t tid = {0U, 0U};
    assert(aeolus_register_timer(&exec, 1500U, 0U, AEOLUS_TIMER_ONE_SHOT, on_timer, &state, &tid) ==
           AEOLUS_OK);

    state.now_ns = 1600U;
    const aeolus_execution_policy_t pol = {16U, 0U};
    const aeolus_poll_result_t pr = aeolus_poll(&exec, pol);
    assert(pr.code == AEOLUS_OK);
    assert(state.source_calls == 2U);
    assert(state.last_events == (AEOLUS_EVENT_READABLE | AEOLUS_EVENT_WRITABLE));
    assert(state.work_exec == 1U);
    assert(state.work_cancel == 1U);
    assert(state.timer_fires == 1U);

    aeolus_stats_t stats;
    assert(aeolus_get_stats(&exec, &stats) == AEOLUS_OK);
    assert(stats.direct_dispatches == 1U);
    assert(stats.accepted_work == 2U);
    assert(stats.executed_work == 1U);
    assert(stats.cancelled_work == 1U);
    assert(stats.timers_fired == 1U);

    assert(aeolus_unregister_source(&exec, sid) == AEOLUS_OK);
    assert(aeolus_executor_deinit(&exec) == AEOLUS_OK);
    printf("aeolus_c_api_tests: PASS\n");
    return 0;
}
