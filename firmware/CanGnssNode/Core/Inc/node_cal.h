/**
 * @file    node_cal.h
 * @brief   Kalibracja torow MCU — porty wspolnego silnika wsc_cal
 *          (CAL_POINT 0x23, rewizja 2.2, ADR 0010 CanBusCommon).
 *
 * Metrologia: ADR 0006 wezla; migracja na silnik wspolny: ADR 0007.
 */
#ifndef NODE_CAL_H
#define NODE_CAL_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Rejestracja portow w wsc_cal. Po wsc_config_init i node_adc_init. */
void node_cal_init(void);

/** Zegar MCP79410 ustawiony od startu (SET_TIME) — warunek CAL_DATE != 0. */
void node_cal_rtc_set(void);

#ifdef __cplusplus
}
#endif

#endif /* NODE_CAL_H */
