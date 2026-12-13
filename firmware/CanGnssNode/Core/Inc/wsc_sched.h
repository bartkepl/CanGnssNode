/**
 * @file    wsc_sched.h
 * @brief   Prosty kooperacyjny scheduler oparty o tick (ms).
 *
 * Pochodzenie: MPSWP @ 8a686e9, bez zmian w logice (baza E2, ADR 0005).
 *
 * Niezalezny od HAL: zrodlo czasu podaje wywolujacy (np. HAL_GetTick()).
 */
#ifndef WSC_SCHED_H
#define WSC_SCHED_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WSC_SCHED_MAX_TASKS 8

typedef void (*wsc_task_fn)(void *ctx);

void wsc_sched_init(void);

/** Rejestruje zadanie cykliczne; zwraca uchwyt (>=0) lub -1 przy braku miejsca. */
int  wsc_sched_add(wsc_task_fn fn, void *ctx, uint32_t period_ms);

/** Zmienia okres zadania (np. po zapisie parametru TELEMETRY_PERIOD). */
void wsc_sched_set_period(int task, uint32_t period_ms);

/** Uruchamia gotowe zadania; wywolywac czesto z petli glownej. now_ms = HAL_GetTick(). */
void wsc_sched_run(uint32_t now_ms);

#ifdef __cplusplus
}
#endif

#endif /* WSC_SCHED_H */
