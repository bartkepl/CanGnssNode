/**
 * @file    node_adc.c
 * @brief   Tory analogowe CanGnssNode — patrz node_adc.h.
 */
#include "node_adc.h"
#include "wsc_config.h"
#include "protocol_gen.h"
#include <string.h>

/* Wynik 12-bitowy x 16 probek >> 2 = skala 14-bitowa. */
#define ADC_FS14          16380u        /* 4095 * 4 */
#define ADC_SAT14         16050u        /* ~98 % zakresu: wyjscie INA186 przy szynie */

/* Dzielnik VIN_SENSE: R25 1 MOhm / R26 100 kOhm -> V_zas = V_adc * 11 */
#define VIN_DIV_NUM       11u

/* INA186A4: G = 200 V/V, bocznik R27 = 0,5 Ohm -> 100 mV/mA -> I[uA] = U[uV] / 100 */
#define ISENS_UV_PER_UA   100u

typedef struct {
    int32_t  v[NODE_ADC_WIN_LEN];
    bool     clamped[NODE_ADC_WIN_LEN];
    uint8_t  head;
    uint8_t  count;
} win_t;

static win_t s_win[2];
static float s_vin_c0, s_vin_c1 = 1.0f;   /* V,  -  */
static float s_iin_c0, s_iin_c1 = 1.0f;   /* A,  -  */

static ADC_HandleTypeDef *s_hadc;
static volatile bool      s_busy;
static volatile bool      s_done;
static uint16_t           s_dma[4];
static node_adc_t         s_out;

void node_adc_init(ADC_HandleTypeDef *hadc)
{
    s_hadc = hadc;
    memset(&s_out, 0, sizeof(s_out));
    memset(s_win, 0, sizeof(s_win));
    s_busy = false;
    s_done = false;
    node_adc_reload_cal();

    /* INA186 zasilany z wyjscia PB0; w E1 pozostaje zalaczony na stale. */
    HAL_GPIO_WritePin(EN_I_SENS_GPIO_Port, EN_I_SENS_Pin, GPIO_PIN_SET);

    (void)HAL_ADCEx_Calibration_Start(hadc, ADC_SINGLE_ENDED);
}

void node_adc_start(void)
{
    if (s_hadc == NULL || s_busy) {
        return;
    }
    s_done = false;
    s_busy = true;
    if (HAL_ADC_Start_DMA(s_hadc, (uint32_t *)s_dma, 4u) != HAL_OK) {
        s_busy = false;
    }
}

void HAL_ADC_ConvCpltCallback(ADC_HandleTypeDef *hadc)
{
    if (hadc == s_hadc) {
        s_done = true;
    }
}

static int32_t round_i32(float x)
{
    return (int32_t)(x + ((x >= 0.0f) ? 0.5f : -0.5f));
}

static void win_push(win_t *w, int32_t v, bool clamped)
{
    w->v[w->head]       = v;
    w->clamped[w->head] = clamped;
    w->head = (uint8_t)((w->head + 1u) % NODE_ADC_WIN_LEN);
    if (w->count < NODE_ADC_WIN_LEN) { w->count++; }
}

static float cal_coef(uint8_t id, float fallback)
{
    float v = fallback;
    (void)wsc_config_get_f32(id, &v);
    return v;
}

void node_adc_reload_cal(void)
{
    s_vin_c0 = cal_coef(MPC_PARAM_CAL_VIN_C0, 0.0f);
    s_vin_c1 = cal_coef(MPC_PARAM_CAL_VIN_C1, 1.0f);
    s_iin_c0 = cal_coef(MPC_PARAM_CAL_ISENS_C0, 0.0f);
    s_iin_c1 = cal_coef(MPC_PARAM_CAL_ISENS_C1, 1.0f);
}

node_adc_win_t node_adc_window(node_adc_ch_t ch, int32_t *avg, uint32_t *spread)
{
    const win_t *w = &s_win[(ch == NODE_ADC_CH_IIN) ? 1 : 0];
    if (w->count < NODE_ADC_WIN_LEN) {
        return NODE_ADC_WIN_NOT_FULL;
    }
    int64_t sum = 0;
    int32_t lo = w->v[0], hi = w->v[0];
    for (uint32_t i = 0; i < NODE_ADC_WIN_LEN; ++i) {
        if (w->clamped[i]) {
            return NODE_ADC_WIN_CLAMPED;
        }
        sum += w->v[i];
        if (w->v[i] < lo) { lo = w->v[i]; }
        if (w->v[i] > hi) { hi = w->v[i]; }
    }
    const int64_t half = (sum >= 0) ? (int64_t)(NODE_ADC_WIN_LEN / 2u) : -(int64_t)(NODE_ADC_WIN_LEN / 2u);
    *avg    = (int32_t)((sum + half) / (int64_t)NODE_ADC_WIN_LEN);
    *spread = (uint32_t)(hi - lo);
    return NODE_ADC_WIN_OK;
}

bool node_adc_poll(void)
{
    if (!s_done) {
        return false;
    }
    s_done = false;
    (void)HAL_ADC_Stop_DMA(s_hadc);
    s_busy = false;

    const uint32_t r_vin  = s_dma[0];
    const uint32_t r_i    = s_dma[1];
    const uint32_t r_vref = s_dma[2];
    const uint32_t r_temp = s_dma[3];
    if (r_vref == 0u) {
        return false;
    }

    /* VDDA = VREFINT_CAL_VREF * VREFINT_CAL / VREFINT(12 bit); VREFINT w skali
     * 14 bit. Posrednio w uV i bez obcinania przed mnozeniem przez dzielnik
     * (obraz E2 build 2 obcinal do pelnych mV na pinie: krok 11 mV / 10 uA). */
    const uint32_t cal_vref = (uint32_t)(*VREFINT_CAL_ADDR);
    const uint64_t vdda_uv  = ((uint64_t)VREFINT_CAL_VREF * 1000u * cal_vref * 4u + (r_vref / 2u)) / r_vref;
    const uint32_t vdda_mv  = (uint32_t)((vdda_uv + 500u) / 1000u);

    const uint64_t vin_adc_uv = ((uint64_t)r_vin * vdda_uv + (ADC_FS14 / 2u)) / ADC_FS14;
    const uint64_t isn_adc_uv = ((uint64_t)r_i   * vdda_uv + (ADC_FS14 / 2u)) / ADC_FS14;
    const int32_t  vin_nom_mv = (int32_t)((vin_adc_uv * VIN_DIV_NUM + 500u) / 1000u);
    const int32_t  iin_nom_ua = (int32_t)((isn_adc_uv + (ISENS_UV_PER_UA / 2u)) / ISENS_UV_PER_UA);

    /* Temperatura: TS_CAL1/TS_CAL2 mierzone przy VDDA = TEMPSENSOR_CAL_VREFANALOG.
     * Odczyt sprowadzony do 12 bit i do napiecia odniesienia kalibracji. */
    const float ts_cal1 = (float)(*TEMPSENSOR_CAL1_ADDR);
    const float ts_cal2 = (float)(*TEMPSENSOR_CAL2_ADDR);
    const float raw12   = ((float)r_temp / 4.0f) * ((float)vdda_mv / (float)TEMPSENSOR_CAL_VREFANALOG);
    const float t_c     = ((float)(TEMPSENSOR_CAL2_TEMP - TEMPSENSOR_CAL1_TEMP) * (raw12 - ts_cal1)
                           / (ts_cal2 - ts_cal1)) + (float)TEMPSENSOR_CAL1_TEMP;

    s_out.raw[0] = (uint16_t)r_vin;
    s_out.raw[1] = (uint16_t)r_i;
    s_out.raw[2] = (uint16_t)r_vref;
    s_out.raw[3] = (uint16_t)r_temp;
    s_out.vdda_mv       = vdda_mv;
    s_out.vin_nom_mv    = vin_nom_mv;
    s_out.iin_nom_ua    = iin_nom_ua;
    s_out.vin_mv        = round_i32(s_vin_c1 * (float)vin_nom_mv + s_vin_c0 * 1000.0f);
    s_out.iin_ua        = round_i32(s_iin_c1 * (float)iin_nom_ua + s_iin_c0 * 1.0e6f);
    s_out.iin_saturated = (r_i >= ADC_SAT14);
    win_push(&s_win[NODE_ADC_CH_VIN], vin_nom_mv, false);
    win_push(&s_win[NODE_ADC_CH_IIN], iin_nom_ua, s_out.iin_saturated);
    s_out.temp_cdeg     = (int32_t)(t_c * 100.0f);
    s_out.valid         = true;
    return true;
}

const node_adc_t *node_adc_get(void)
{
    return &s_out;
}
