/**
 * @file    wsc_status.c
 * @brief   Status podsystemow + detekcja alarmu krytycznego — patrz wsc_status.h.
 *
 * Pochodzenie: MPSWP @ 8a686e9 (baza E2, ADR 0005). Zmiany wzgledem MPSWP:
 *   - stan czujnikow z node_sensors (MPSWP: wsc_sensors),
 *   - SENSORS_OK i NO_SENSORS liczone z liczby czujnikow dostarczajacych dane
 *     (NHEALTHY), czyli dokladnie tak, jak sprawdza je CMD-006; MPSWP
 *     pomijal czujnik MCU jako niesrodowiskowy,
 *   - brak VBAT (plytka nie ma baterii na wejsciu ADC; BT1 zasila MCP79410).
 */
#include "wsc_status.h"
#include "main.h"
#include "wsc_clock.h"
#include "wsc_can.h"
#include "wsc_config.h"
#include "node_adc.h"
#include "node_sensors.h"
#include <string.h>

#define WSC_STATUS_GRACE_MS   5000u /* min. okno wyciszenia alarmow po starcie */

static uint8_t  s_snap[MPC_STATUS_LEN];
static bool     s_rtc_ok;
static bool     s_config_ok;
static bool     s_nvm_error;
static bool     s_i2c_recovered;
static bool     s_wdt_reset;
static bool     s_crit_prev;
static bool     s_alarm_pending;
static uint8_t  s_alarm_sys;
static uint8_t  s_alarm_err;
static uint32_t s_boot_tick;

void wsc_status_init(void)
{
    memset(s_snap, 0, sizeof(s_snap));
    s_config_ok = true;
    s_crit_prev = false;
    s_alarm_pending = false;
    s_boot_tick = HAL_GetTick();
}

/* Okno inicjalizacji: czujniki nie zdazyly wykonac pierwszego pomiaru, wiec
 * "brak danych" nie jest jeszcze bledem. Dwa okresy pomiaru, nie mniej niz
 * WSC_STATUS_GRACE_MS. */
static bool in_init_grace(void)
{
    int32_t mp = 1000;
    (void)wsc_config_get(MPC_PARAM_MEASURE_PERIOD, &mp);
    uint32_t grace = (uint32_t)mp * 2u;
    if (grace < WSC_STATUS_GRACE_MS) { grace = WSC_STATUS_GRACE_MS; }
    return (uint32_t)(HAL_GetTick() - s_boot_tick) < grace;
}

void wsc_status_set_reset_cause(uint8_t cause)
{
    s_wdt_reset = (cause & (MPC_EVT_BOOT_RESET_CAUSE_IWDG | MPC_EVT_BOOT_RESET_CAUSE_WWDG)) != 0u;
}

void wsc_status_set_rtc_ok(bool ok)        { s_rtc_ok = ok; }
void wsc_status_set_config_ok(bool ok)     { s_config_ok = ok; }
void wsc_status_note_nvm_error(bool err)   { s_nvm_error = err; }
void wsc_status_note_i2c_recovered(void)   { s_i2c_recovered = true; }

static bool fpu_enabled(void)
{
    return (SCB->CPACR & (0xFu << 20)) == (0xFu << 20);
}

void wsc_status_refresh(void)
{
    uint16_t present = 0u;
    uint16_t fault   = 0u;
    for (uint8_t i = 0; i < MPC_SENSOR_COUNT && i < 16u; ++i) {
        const node_sensor_state_t st = node_sensors_state(i);
        if (st == NS_PRESENT) { present |= (uint16_t)(1u << i); }
        if (st == NS_FAULT)   { fault   |= (uint16_t)(1u << i); }
    }
    const uint8_t nhealthy = node_sensors_delivering();

    uint8_t sys = 0u;
    if (wsc_clock_lse_active()) { sys |= MPC_STATUS_SYS_LSE_ACTIVE; }
    if (s_rtc_ok)               { sys |= MPC_STATUS_SYS_RTC_OK; sys |= MPC_STATUS_SYS_I2C_OK; }
    sys |= MPC_STATUS_SYS_CAN_OK;
    if (node_adc_get()->valid)  { sys |= MPC_STATUS_SYS_ADC_OK; }
    if (fpu_enabled())          { sys |= MPC_STATUS_SYS_FPU_OK; }
    if (s_config_ok)            { sys |= MPC_STATUS_SYS_CONFIG_OK; }
    if (nhealthy > 0u)          { sys |= MPC_STATUS_SYS_SENSORS_OK; }

    const bool no_sensors = (nhealthy == 0u) && !in_init_grace();

    uint8_t err = 0u;
    if (fault != 0u)            { err |= MPC_STATUS_ERR_SENSOR_FAULT; }
    if (no_sensors)             { err |= MPC_STATUS_ERR_NO_SENSORS; }
    if (s_wdt_reset)            { err |= MPC_STATUS_ERR_WDT_RESET; }
    if (s_nvm_error)            { err |= MPC_STATUS_ERR_NVM_ERROR; }
    if (wsc_can_busoff_count()) { err |= MPC_STATUS_ERR_CAN_BUSOFF; }
    if (s_i2c_recovered)        { err |= MPC_STATUS_ERR_I2C_RECOVERED; }

    /* Warunek krytyczny: wezel "slepy" (po oknie inicjalizacji) lub awaria FPU. */
    const bool critical = no_sensors || !fpu_enabled();
    if (critical)               { err |= MPC_STATUS_ERR_CRITICAL; }

    s_snap[MPC_STATUS_OFF_SYS]         = sys;
    s_snap[MPC_STATUS_OFF_ERR]         = err;
    s_snap[MPC_STATUS_OFF_PRESENT]     = (uint8_t)(present & 0xFFu);
    s_snap[MPC_STATUS_OFF_PRESENT + 1] = (uint8_t)(present >> 8);
    s_snap[MPC_STATUS_OFF_FAULT]       = (uint8_t)(fault & 0xFFu);
    s_snap[MPC_STATUS_OFF_FAULT + 1]   = (uint8_t)(fault >> 8);
    s_snap[MPC_STATUS_OFF_NHEALTHY]    = nhealthy;

    if (critical && !s_crit_prev) {
        s_alarm_pending = true;
        s_alarm_sys = sys;
        s_alarm_err = err;
    }
    s_crit_prev = critical;
}

void wsc_status_snapshot(uint8_t out[MPC_STATUS_LEN])
{
    memcpy(out, s_snap, MPC_STATUS_LEN);
}

bool wsc_status_take_alarm(uint8_t out_sys_err[2])
{
    if (!s_alarm_pending) { return false; }
    s_alarm_pending = false;
    out_sys_err[0] = s_alarm_sys;
    out_sys_err[1] = s_alarm_err;
    return true;
}
