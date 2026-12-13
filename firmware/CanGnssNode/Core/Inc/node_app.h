/**
 * @file    node_app.h
 * @brief   Aplikacja CanGnssNode — obraz etapu E1 (uruchomienie sprzetu).
 *
 * Wszystkie ramki na magistrali sa ramkami CanBusCommon (profil 2, rewizja
 * 2.1): identyfikatory, kody i uklady ladunkow pochodza z protocol_gen.h,
 * generowanego z common.yaml i protocol/device.yaml.
 *
 * Zakres obrazu E1 (podzbior warstwy uniwersalnej; pelna zgodnosc z testerem
 * canconf jest kryterium wyjscia z E2 — docs/PLAN.md):
 *   - zdarzenia BOOT, HEARTBEAT, SENSOR_FAULT / SENSOR_BACK, BUS_RECOVERED;
 *   - telemetria kanalow zasilania, MCU i GNSS (kanaly IMU od E5);
 *   - komendy: PING, GET_INFO, GET_STATUS, GET_CAPABILITIES, READ_AVG,
 *     GET_TIME, SET_TIME, RESET, ENTER_BOOTLOADER, GET_COUNTERS,
 *     CLEAR_COUNTERS oraz wlasne READ_FIX, GET_GNSS_TIME, GET_SKY,
 *     GNSS_RESTART; pozostale -> ERR_UNKNOWN_CMD;
 *   - CAPABILITIES zglasza wylacznie zaimplementowane zdolnosci
 *     (E1_CAPABILITIES), nie docelowa maske MPC_CAPABILITIES.
 *
 * Parametry pracuja na wartosciach domyslnych z mpc_param_table (bez NVM).
 */
#ifndef NODE_APP_H
#define NODE_APP_H

#include "main.h"

#ifdef __cplusplus
extern "C" {
#endif

void node_app_init(void);
void node_app_poll(void);

#ifdef __cplusplus
}
#endif

#endif /* NODE_APP_H */
