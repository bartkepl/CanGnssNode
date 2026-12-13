/**
 * @file    node_sensors.h
 * @brief   Czujniki CanGnssNode: stan, kanaly telemetrii, odczyty READ_SENSOR.
 *
 * Odpowiednik wsc_sensors z MPSWP dla zrodel tego wezla. Czujniki sa
 * indeksowane tak jak mpc_sensor_ids[] (device.yaml), wiec indeks jest
 * zarazem pozycja bitu w bitmapach PRESENT/FAULT statusu.
 *
 * Stan czujnika:
 *   - NS_UNKNOWN  — stan jeszcze nieustalony (okres startowy GNSS),
 *   - NS_PRESENT  — dostarcza dane,
 *   - NS_FAULT    — zadeklarowany w device.yaml, a nie odpowiada,
 *   - NS_ABSENT   — funkcja nie jest czescia tego obrazu (ORIENTATION do E5).
 *
 * Kanaly: obraz E2 nadaje kanaly GNSS (0x50–0x57), zasilania i MCU. Kanaly
 * IMU (0x66–0x69) nie maja zrodla do etapu E5 i nie sa nadawane; LIST_CHANNELS
 * zglasza je jako nieaktywne.
 */
#ifndef NODE_SENSORS_H
#define NODE_SENSORS_H

#include "main.h"
#include "protocol_gen.h"
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { NS_IDX_GNSS = 0, NS_IDX_FXOS, NS_IDX_ORIENT, NS_IDX_SUPPLY, NS_IDX_MCU };

typedef enum { NS_UNKNOWN = 0, NS_PRESENT, NS_FAULT, NS_ABSENT } node_sensor_state_t;

/** Zmiana stanu czujnika (do zdarzen SENSOR_FAULT / SENSOR_BACK). */
typedef void (*node_sensor_event_cb)(uint8_t sensor_id, bool fault);

/** Rekord odczytu dla READ_SENSOR (uklad sensor_reading). */
typedef struct {
    uint8_t qty;
    int32_t value;
    uint8_t status;     /* MPC_RSTAT_*; bez RANGE_LIMITS zawsze OK */
} node_reading_t;

/** fxos_found: wynik sondy WHO_AM_I przy starcie. */
void node_sensors_init(bool fxos_found, node_sensor_event_cb cb);

/** Okresowa obsluga: stan GNSS, nowe pomiary ADC. Wolac w petli glownej. */
void node_sensors_run(uint32_t now_ms);

node_sensor_state_t node_sensors_state(uint8_t idx);

/** Status dla LIST_SENSORS (MPC_SSTAT_*). */
uint8_t node_sensors_list_status(uint8_t idx);

/** Liczba czujnikow dostarczajacych dane (HEARTBEAT.SENSORS, NHEALTHY). */
uint8_t node_sensors_delivering(void);

/** Czy kanal ma zrodlo danych w tym obrazie (LIST_CHANNELS bit 0). */
bool node_sensors_channel_active(uint8_t qty);

/**
 * Wartosc kanalu w jednostkach rejestru wielkosci.
 * Zwraca false dla kanalu bez zrodla. Przy braku danych value = 0 i flags
 * bez VALID. Wartosci zasilania z kalibracja CAL_VIN_* / CAL_ISENS_*.
 */
bool node_sensors_channel(uint8_t qty, int32_t *value, uint8_t *flags);

/**
 * Odczyty czujnika dla READ_SENSOR.
 * @return liczba rekordow (>0), 0 = brak danych (ERR_NOT_READY),
 *         -1 = czujnik spoza listy (ERR_BAD_PARAM),
 *         -2 = czujnik nieobecny lub w awarii (ERR_SENSOR_ABSENT).
 */
int node_sensors_readings(uint8_t sensor_id, node_reading_t *out, int max);

#ifdef __cplusplus
}
#endif

#endif /* NODE_SENSORS_H */
