/**
 * @file    wsc_sched.c
 * @brief   Kooperacyjny scheduler — patrz wsc_sched.h.
 *
 * Pochodzenie: MPSWP @ 8a686e9, bez zmian w logice (baza E2, ADR 0005).
 */
#include "wsc_sched.h"

typedef struct {
    wsc_task_fn fn;
    void       *ctx;
    uint32_t    period;
    uint32_t    last;
    uint8_t     used;
} wsc_task_t;

static wsc_task_t s_tasks[WSC_SCHED_MAX_TASKS];

void wsc_sched_init(void)
{
    for (int i = 0; i < WSC_SCHED_MAX_TASKS; ++i) {
        s_tasks[i].used = 0u;
    }
}

int wsc_sched_add(wsc_task_fn fn, void *ctx, uint32_t period_ms)
{
    for (int i = 0; i < WSC_SCHED_MAX_TASKS; ++i) {
        if (!s_tasks[i].used) {
            s_tasks[i].fn     = fn;
            s_tasks[i].ctx    = ctx;
            s_tasks[i].period = period_ms;
            s_tasks[i].last   = 0u;
            s_tasks[i].used   = 1u;
            return i;
        }
    }
    return -1;
}

void wsc_sched_set_period(int task, uint32_t period_ms)
{
    if (task >= 0 && task < WSC_SCHED_MAX_TASKS && s_tasks[task].used) {
        s_tasks[task].period = period_ms;
    }
}

void wsc_sched_run(uint32_t now_ms)
{
    for (int i = 0; i < WSC_SCHED_MAX_TASKS; ++i) {
        wsc_task_t *t = &s_tasks[i];
        if (!t->used) {
            continue;
        }
        /* roznica modulo 2^32 — odporna na przepelnienie licznika tikow */
        if ((uint32_t)(now_ms - t->last) >= t->period) {
            t->last = now_ms;
            t->fn(t->ctx);
        }
    }
}
