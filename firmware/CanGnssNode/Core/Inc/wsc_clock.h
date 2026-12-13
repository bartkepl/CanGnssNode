/**
 * @file    wsc_clock.h
 * @brief   Opcjonalny LSE + autotrim MSI (MSIPLL). Brak LSE NIE jest bledem.
 *
 * LSE jest taktowany z MCP79410 (MFP 32,768 kHz), ktory konfigurujemy przez I2C
 * juz po SystemClock_Config. Dlatego LSE wlaczamy tu, PO konfiguracji MCP. Gdy
 * sygnalu brak — zostajemy na golym MSI (bez bledu/blokady). Gdy jest — wlaczamy
 * sprzetowy autotrim MSI do LSE (MSIPLL), co stabilizuje zegar dla CAN.
 */
#ifndef WSC_CLOCK_H
#define WSC_CLOCK_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Probuje wlaczyc LSE (bypass) i autotrim MSI. Blokuje maks. timeout_ms na
 * gotowosc LSE; przy braku — wylacza LSE i zwraca false (zostaje MSI).
 */
bool wsc_clock_lse_trim(uint32_t timeout_ms);

/** Czy LSE + autotrim MSI sa aktywne. */
bool wsc_clock_lse_active(void);

#ifdef __cplusplus
}
#endif

#endif /* WSC_CLOCK_H */
