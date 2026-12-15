/**
 * @file    wsc_app.h
 * @brief   Warstwa aplikacji CanGnssNode (etap E2): protokol CanBusCommon
 *          profil 2, telemetria, zdarzenia, komendy uniwersalne, powszechnej
 *          praktyki i wlasne wezla.
 *
 * Struktura wzorowana na MPSWP (wsc_app.c @ 8a686e9, ADR 0005): planista
 * zadan, magazyn parametrow z NVM, warstwa niezawodnosci, autotesty, status
 * podsystemow. Zrodla danych wezla: node_sensors (GNSS, zasilanie, MCU),
 * gnss_port (NMEA, PPS), wsc_timesync (odbior osi czasu, common/platforms/st/stm32l4/firmware).
 */
#ifndef WSC_APP_H
#define WSC_APP_H

#include "main.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Inicjalizacja po MX_*_Init (USER CODE 2). */
void wsc_app_init(void);

/** Jedna iteracja petli glownej (USER CODE 3). */
void wsc_app_run(void);

#ifdef __cplusplus
}
#endif

#endif /* WSC_APP_H */
