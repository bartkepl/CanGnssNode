/**
 * @file    wsc_watchdog.c
 * @brief   Watchdog IWDG — patrz wsc_watchdog.h.
 *
 * Pochodzenie: MPSWP @ 8a686e9, bez zmian w logice (baza E2, ADR 0005).
 *
 * Zegar LSI ~32 kHz. Prescaler /64 => ~500 tikow/s (2 ms/tik). Reload = ms/2.
 */
#include "wsc_watchdog.h"
#include "main.h"

void wsc_watchdog_init(uint16_t timeout_ms)
{
    /* Zamroz IWDG gdy rdzen zatrzymany w debuggerze (nie resetuj przy breakpoincie) */
    DBGMCU->APB1FZR1 |= DBGMCU_APB1FZR1_DBG_IWDG_STOP;

    uint32_t reload = ((uint32_t)timeout_ms * 500u) / 1000u;   /* 2 ms/tik */
    if (reload > 0x0FFFu) { reload = 0x0FFFu; }                /* maks ~8.19 s */
    if (reload < 1u)      { reload = 1u; }

    /* Kolejnosc wg HAL: START najpierw (uruchamia LSI), inaczej SR nigdy sie
     * nie zeruje (brak zegara) i ponizsza petla by zawisla. */
    IWDG->KR  = 0xCCCCu;     /* start IWDG (wlacza LSI) */
    IWDG->KR  = 0x5555u;     /* odblokuj dostep do PR/RLR */
    IWDG->PR  = 0x04u;       /* prescaler /64 */
    IWDG->RLR = reload;
    /* czekaj na aktualizacje PVU/RVU, z twardym limitem na wszelki wypadek */
    uint32_t guard = 100000u;
    while ((IWDG->SR != 0u) && (guard-- != 0u)) { /* spin */ }
    IWDG->KR  = 0xAAAAu;     /* przeladuj licznik */
}

void wsc_watchdog_refresh(void)
{
    IWDG->KR = 0xAAAAu;
}
