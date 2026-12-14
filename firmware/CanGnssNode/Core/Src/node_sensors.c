/**
 * @file    node_sensors.c
 * @brief   Czujniki CanGnssNode — patrz node_sensors.h.
 */
#include "node_sensors.h"
#include "node_adc.h"
#include "gnss_port.h"
#include "wsc_config.h"
#include <string.h>

#define GNSS_GRACE_MS   5000u     /* brak NMEA dluzej -> SENSOR_FAULT; obejmuje
                                     szukanie predkosci lacza (gnss_cfg, ADR 0008) */
#define FIX_STALE_MS    3000u     /* migawka starsza = brak danych nawigacyjnych */

static node_sensor_state_t s_state[MPC_SENSOR_COUNT];
static node_sensor_event_cb s_cb;
static uint32_t s_t_adc;

/* --------------------------------------------------------------------------- */
static void set_state(uint8_t idx, node_sensor_state_t st)
{
    const node_sensor_state_t old = s_state[idx];
    if (old == st) { return; }
    s_state[idx] = st;
    if (s_cb == NULL) { return; }
    if (st == NS_FAULT) {
        s_cb(mpc_sensor_ids[idx], true);
    } else if (st == NS_PRESENT && old == NS_FAULT) {
        s_cb(mpc_sensor_ids[idx], false);
    }
}

void node_sensors_init(bool fxos_found, node_sensor_event_cb cb)
{
    s_cb = cb;
    memset(s_state, 0, sizeof(s_state));
    s_state[NS_IDX_ORIENT] = NS_ABSENT;          /* orientacja: etap E5 */
    s_t_adc = HAL_GetTick();
    node_adc_start();
    /* FXOS zadeklarowany w device.yaml: brak odpowiedzi = awaria (zdarzenie). */
    set_state(NS_IDX_FXOS, fxos_found ? NS_PRESENT : NS_FAULT);
}

void node_sensors_run(uint32_t now_ms)
{
    if (node_adc_poll()) {
        set_state(NS_IDX_SUPPLY, NS_PRESENT);
        set_state(NS_IDX_MCU, NS_PRESENT);
    }
    int32_t mp = 1000;
    (void)wsc_config_get(MPC_PARAM_MEASURE_PERIOD, &mp);
    if ((uint32_t)(now_ms - s_t_adc) >= (uint32_t)mp) {
        s_t_adc = now_ms;
        node_adc_start();
    }

    /* GNSS obecny, gdy plyna poprawne linie NMEA; po okresie startowym brak = awaria. */
    const uint32_t since = gnss_port_ms_since_line();
    if (since < GNSS_GRACE_MS) {
        set_state(NS_IDX_GNSS, NS_PRESENT);
    } else if (now_ms >= GNSS_GRACE_MS) {
        set_state(NS_IDX_GNSS, NS_FAULT);
    }
}

node_sensor_state_t node_sensors_state(uint8_t idx)
{
    return (idx < MPC_SENSOR_COUNT) ? s_state[idx] : NS_ABSENT;
}

uint8_t node_sensors_list_status(uint8_t idx)
{
    switch (node_sensors_state(idx)) {
        case NS_PRESENT: return MPC_SSTAT_PRESENT;
        case NS_FAULT:   return MPC_SSTAT_FAULT;
        default:         return MPC_SSTAT_ABSENT;   /* nieustalony albo poza obrazem */
    }
}

uint8_t node_sensors_delivering(void)
{
    uint8_t n = 0u;
    for (uint8_t i = 0; i < MPC_SENSOR_COUNT; ++i) {
        if (s_state[i] == NS_PRESENT) { n++; }
    }
    return n;
}

/* --------------------------------------------------------------------------- */
bool node_sensors_channel_active(uint8_t qty)
{
    switch (qty) {
        case MPC_QTY_LATITUDE: case MPC_QTY_LONGITUDE: case MPC_QTY_ALTITUDE:
        case MPC_QTY_SPEED: case MPC_QTY_COURSE: case MPC_QTY_SATELLITES:
        case MPC_QTY_HDOP: case MPC_QTY_FIX_TYPE:
        case MPC_QTY_SUPPLY_VOLTAGE: case MPC_QTY_SUPPLY_CURRENT:
        case MPC_QTY_MCU_TEMP: case MPC_QTY_VDDA:
            return true;
        default:
            return false;                        /* kanaly IMU: etap E5 */
    }
}

bool node_sensors_channel(uint8_t qty, int32_t *value, uint8_t *flags)
{
    if (!node_sensors_channel_active(qty)) { return false; }

    const node_adc_t *a = node_adc_get();
    bool seen;
    uint32_t age;
    const gnss_fix_t *f = gnss_port_last_fix(&seen, &age);
    const bool fresh = seen && (age < FIX_STALE_MS) && (s_state[NS_IDX_GNSS] == NS_PRESENT);
    bool valid = false;
    /* Pozycja i ruch: progi GNSS_MIN_SATS / GNSS_MAX_HDOP (ADR 0008). */
    const bool posok = fresh && gnss_port_fix_valid();

    *flags = 0u;
    *value = 0;
    switch (qty) {
        case MPC_QTY_SUPPLY_VOLTAGE: *value = a->vin_mv; valid = a->valid; break;
        case MPC_QTY_SUPPLY_CURRENT:
            *value = a->iin_ua;   /* po kalibracji (node_adc, ADR 0006) */
            valid = a->valid;
            /* Nasycenie INA186: wartosc ograniczona przez tor pomiarowy. RANGE_WARN
             * wymaga zdolnosci RANGE_LIMITS (TLM-006), stad CLAMPED (ADR 0005). */
            if (a->iin_saturated) { *flags |= MPC_TLM_FLAG_CLAMPED; }
            break;
        case MPC_QTY_MCU_TEMP:       *value = a->temp_cdeg;           valid = a->valid; break;
        case MPC_QTY_VDDA:           *value = (int32_t)a->vdda_mv;    valid = a->valid; break;

        case MPC_QTY_LATITUDE:   *value = f->lat_e7;     valid = posok; break;
        case MPC_QTY_LONGITUDE:  *value = f->lon_e7;     valid = posok; break;
        /* ALTITUDE = wysokosc nad elipsoida WGS84 (rejestr wielkosci, ADR 0001). */
        case MPC_QTY_ALTITUDE:   *value = f->alt_ell_cm; valid = posok && f->alt_valid; break;
        case MPC_QTY_SPEED:      *value = (int32_t)f->speed_cms;   valid = posok; break;
        case MPC_QTY_COURSE:     *value = (int32_t)f->course_cdeg; valid = posok && f->course_valid; break;
        case MPC_QTY_SATELLITES: *value = (int32_t)f->sats_used;   valid = fresh; break;
        case MPC_QTY_HDOP:       *value = (int32_t)f->hdop_c;      valid = fresh && f->hdop_c > 0u; break;
        case MPC_QTY_FIX_TYPE:   *value = (int32_t)f->fix_type;    valid = fresh; break;
        default: break;
    }
    if (valid) {
        *flags |= (uint8_t)(MPC_TLM_FLAG_VALID | (1u << MPC_TLM_SRC_SHIFT));
    } else {
        *value = 0;
        *flags = 0u;
    }
    return true;
}

/* --------------------------------------------------------------------------- */
static int sensor_index(uint8_t sensor_id)
{
    for (uint8_t i = 0; i < MPC_SENSOR_COUNT; ++i) {
        if (mpc_sensor_ids[i] == sensor_id) { return (int)i; }
    }
    return -1;
}

static int add_reading(node_reading_t *out, int n, int max, uint8_t qty)
{
    int32_t v;
    uint8_t fl;
    if (n >= max || !node_sensors_channel(qty, &v, &fl) || (fl & MPC_TLM_FLAG_VALID) == 0u) {
        return n;
    }
    out[n].qty = qty;
    out[n].value = v;
    out[n].status = MPC_RSTAT_OK;
    return n + 1;
}

int node_sensors_readings(uint8_t sensor_id, node_reading_t *out, int max)
{
    const int idx = sensor_index(sensor_id);
    if (idx < 0) { return -1; }
    if (s_state[idx] != NS_PRESENT) { return -2; }

    int n = 0;
    switch (idx) {
        case NS_IDX_GNSS:
            n = add_reading(out, n, max, MPC_QTY_LATITUDE);
            n = add_reading(out, n, max, MPC_QTY_LONGITUDE);
            n = add_reading(out, n, max, MPC_QTY_ALTITUDE);
            n = add_reading(out, n, max, MPC_QTY_SPEED);
            n = add_reading(out, n, max, MPC_QTY_COURSE);
            n = add_reading(out, n, max, MPC_QTY_SATELLITES);
            n = add_reading(out, n, max, MPC_QTY_HDOP);
            n = add_reading(out, n, max, MPC_QTY_FIX_TYPE);
            break;
        case NS_IDX_SUPPLY:
            n = add_reading(out, n, max, MPC_QTY_SUPPLY_VOLTAGE);
            n = add_reading(out, n, max, MPC_QTY_SUPPLY_CURRENT);
            break;
        case NS_IDX_MCU:
            n = add_reading(out, n, max, MPC_QTY_MCU_TEMP);
            n = add_reading(out, n, max, MPC_QTY_VDDA);
            break;
        default:
            break;                               /* FXOS: odczyty od etapu E5 */
    }
    return n;
}
