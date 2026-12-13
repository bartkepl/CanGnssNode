/**
 * @file    node_adc.c
 * @brief   Tory analogowe CanGnssNode — patrz node_adc.h.
 */
#include "node_adc.h"
#include <string.h>

/* Wynik 12-bitowy x 16 probek >> 2 = skala 14-bitowa. */
#define ADC_FS14          16380u        /* 4095 * 4 */
#define ADC_SAT14         16050u        /* ~98 % zakresu: wyjscie INA186 przy szynie */

/* Dzielnik VIN_SENSE: R25 1 MOhm / R26 100 kOhm -> V_zas = V_adc * 11 */
#define VIN_DIV_NUM       11u

/* INA186A4: G = 200 V/V, bocznik R27 = 0,5 Ohm -> 100 mV/mA -> I[uA] = U[mV] * 10 */
#define ISENS_UA_PER_MV   10u

static ADC_HandleTypeDef *s_hadc;
static volatile bool      s_busy;
static volatile bool      s_done;
static uint16_t           s_dma[4];
static node_adc_t         s_out;

void node_adc_init(ADC_HandleTypeDef *hadc)
{
    s_hadc = hadc;
    memset(&s_out, 0, sizeof(s_out));
    s_busy = false;
    s_done = false;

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

    /* VDDA = VREFINT_CAL_VREF * VREFINT_CAL / VREFINT(12 bit); VREFINT w skali 14 bit. */
    const uint32_t cal_vref = (uint32_t)(*VREFINT_CAL_ADDR);
    const uint32_t vdda_mv  = (VREFINT_CAL_VREF * cal_vref * 4u) / r_vref;

    const uint32_t vin_adc_mv = (r_vin * vdda_mv) / ADC_FS14;
    const uint32_t isn_adc_mv = (r_i * vdda_mv) / ADC_FS14;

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
    s_out.vin_mv        = (int32_t)(vin_adc_mv * VIN_DIV_NUM);
    s_out.iin_ua        = (int32_t)(isn_adc_mv * ISENS_UA_PER_MV);
    s_out.iin_saturated = (r_i >= ADC_SAT14);
    s_out.temp_cdeg     = (int32_t)(t_c * 100.0f);
    s_out.valid         = true;
    return true;
}

const node_adc_t *node_adc_get(void)
{
    return &s_out;
}
