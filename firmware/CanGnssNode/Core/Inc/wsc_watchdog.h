/**
 * @file    wsc_watchdog.h
 * @brief   Niezalezny watchdog (IWDG) — reset gdy petla glowna utknie.
 *
 * Pochodzenie: MPSWP @ 8a686e9, bez zmian w logice (baza E2, ADR 0005).
 *
 * Konfiguracja bezposrednio na rejestrach (bez zaleznosci od CubeMX). IWDG jest
 * mrozony przy zatrzymaniu rdzenia (debug), wiec nie przeszkadza w debugowaniu.
 */
#ifndef WSC_WATCHDOG_H
#define WSC_WATCHDOG_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Startuje IWDG z zadanym czasem (ms). Po starcie nie da sie wylaczyc. */
void wsc_watchdog_init(uint16_t timeout_ms);

/** Odswiezenie (kopniecie) watchdoga — wolac regularnie w petli glownej. */
void wsc_watchdog_refresh(void);

#ifdef __cplusplus
}
#endif

#endif /* WSC_WATCHDOG_H */
