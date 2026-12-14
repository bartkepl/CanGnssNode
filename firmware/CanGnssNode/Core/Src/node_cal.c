/**
 * @file    node_cal.c
 * @brief   Kalibracja torow MCU — porty wspolnego silnika wsc_cal (ADR 0010
 *          CanBusCommon). Metrologia: ADR 0006 wezla; migracja: ADR 0007.
 *
 * Silnik pracuje w jednostkach wielkosci z rejestru (SUPPLY_VOLTAGE mV,
 * SUPPLY_CURRENT uA); C0 przechowywane w SI (V, A) przelicza wsc_cal_coeffs
 * wg skali mpc_cal_channels[]. Okno sredniej (16 pomiarow, nasycenie INA186)
 * i rozrzut daje node_adc_window.
 */
#include "node_cal.h"
#include "node_adc.h"
#include "protocol_gen.h"
#include "wsc_cal.h"
#include "wsc_mcp79410.h"
#include "wsc_timesync.h"

static bool s_rtc_set;     /* SET_TIME od startu */

static bool port_nominal(uint8_t qty, float *avg, uint16_t *spread)
{
    node_adc_ch_t ch;
    if (qty == MPC_QTY_SUPPLY_VOLTAGE)      { ch = NODE_ADC_CH_VIN; }
    else if (qty == MPC_QTY_SUPPLY_CURRENT) { ch = NODE_ADC_CH_IIN; }
    else                                    { return false; }

    int32_t  x;
    uint32_t sp;
    if (node_adc_window(ch, &x, &sp) != NODE_ADC_WIN_OK) { return false; }
    *avg = (float)x;
    if (spread != NULL) { *spread = (sp > 65535u) ? 65535u : (uint16_t)sp; }
    return true;
}

static bool time_fields_ok(const uint8_t *t)
{
    return t[MPC_TIME_OFF_SEC] < 60u && t[MPC_TIME_OFF_MIN] < 60u && t[MPC_TIME_OFF_HOUR] < 24u &&
           t[MPC_TIME_OFF_DAY] >= 1u && t[MPC_TIME_OFF_DAY] <= 31u &&
           t[MPC_TIME_OFF_MONTH] >= 1u && t[MPC_TIME_OFF_MONTH] <= 12u &&
           t[MPC_TIME_OFF_YEAR] < 100u;
}

/* Dni od 1970-01-01 dla daty gregorianskiej (H. Hinnant, days_from_civil). */
static int32_t days_from_civil(int32_t y, uint32_t m, uint32_t d)
{
    y -= (m <= 2u) ? 1 : 0;
    const int32_t  era = (y >= 0 ? y : y - 399) / 400;
    const uint32_t yoe = (uint32_t)(y - era * 400);
    const uint32_t mp  = (m > 2u) ? (m - 3u) : (m + 9u);
    const uint32_t doy = (153u * mp + 2u) / 5u + d - 1u;
    const uint32_t doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return era * 146097 + (int32_t)doe - 719468;
}

/* Czas UNIX z MCP79410 dla CAL_DATE; 0, gdy zegar nie byl ustawiany od
 * startu (ani SET_TIME, ani przyjeta synchronizacja) albo nie odpowiada. */
static uint32_t port_rtc_unix(void)
{
    if (!s_rtc_set && !wsc_timesync_ever()) { return 0u; }
    uint8_t t[MPC_TIME_LEN];
    if (!wsc_mcp79410_read_time(t) || !time_fields_ok(t)) { return 0u; }
    const int32_t days = days_from_civil(2000 + (int32_t)t[MPC_TIME_OFF_YEAR],
                                         t[MPC_TIME_OFF_MONTH], t[MPC_TIME_OFF_DAY]);
    return (uint32_t)days * 86400u + (uint32_t)t[MPC_TIME_OFF_HOUR] * 3600u +
           (uint32_t)t[MPC_TIME_OFF_MIN] * 60u + (uint32_t)t[MPC_TIME_OFF_SEC];
}

static void port_changed(uint8_t qty)
{
    (void)qty;
    node_adc_reload_cal();
}

static const wsc_cal_port_t s_port = {
    .nominal     = port_nominal,
    .rtc_unix    = port_rtc_unix,
    .changed     = port_changed,
    .with_spread = true,          /* odpowiedz 6 B: X + SPREAD */
};

void node_cal_init(void)
{
    s_rtc_set = false;
    wsc_cal_init(&s_port);
}

void node_cal_rtc_set(void)
{
    s_rtc_set = true;
}
