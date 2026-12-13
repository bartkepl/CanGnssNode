/**
 * @file    node_timesync.h
 * @brief   Odbiorca wspolnej osi czasu (SET_TIME_SYNC, zdolnosc TIME_SYNC).
 *
 * Realizuje regule odbiorcy z CanBusCommon docs/czas.md (rewizja 2.1):
 *   - ramka przyjmowana od 4 B; bez bajtu QUALITY (ramka 6 B) jakosc = 0,
 *   - czas przyjmowany ze zrodla o jakosci nie gorszej od biezacego albo gdy
 *     biezace zrodlo milczy dluzej niz dwa swoje okresy,
 *   - brak odpowiedzi na magistrale,
 *   - ARG i chwila przyjecia: GET_STATUS_EXT (TIME_SOURCE, TIME_AGE_S)
 *     i bit TIME_SYNCED w HEARTBEAT przez valid_s (3600 s),
 *   - MCP79410 ma rozdzielczosc 1 s: zapis odkladany do najblizszej pelnej
 *     sekundy na podstawie pola MS.
 *
 * Wezel jako wzorzec czasu (TIME_SOURCE) — etap E4; wtedy wlasny wzorzec
 * GNSS ma pierwszenstwo przed zrodlami z magistrali (ADR 0002).
 */
#ifndef NODE_TIMESYNC_H
#define NODE_TIMESYNC_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void node_timesync_init(void);

/** Ramka SET_TIME_SYNC z magistrali (ARG = adres zrodla). */
void node_timesync_rx(uint8_t src, const uint8_t *data, uint8_t len, uint32_t now_ms);

/** Odlozony zapis RTC. Wolac w petli glownej. */
void node_timesync_run(uint32_t now_ms);

/** ARG ostatniej przyjetej synchronizacji; 0xFF = brak od startu. */
uint8_t node_timesync_source(void);

/** Sekundy od przyjecia (nasycane); 0xFFFF = brak synchronizacji. */
uint16_t node_timesync_age_s(uint32_t now_ms);

/** Synchronizacja mlodsza niz valid_s (bit TIME_SYNCED w HEARTBEAT). */
bool node_timesync_synced(uint32_t now_ms);

/** Liczba nieudanych zapisow RTC (bledy I2C). */
uint32_t node_timesync_rtc_errors(void);

#ifdef __cplusplus
}
#endif

#endif /* NODE_TIMESYNC_H */
