/**
 * @file    gnss_port.c
 * @brief   Port odbiornika L76-L — patrz gnss_port.h.
 */
#include "gnss_port.h"
#include <string.h>

#define RX_BUF_LEN        512u          /* > 1 s strumienia przy 9600 bit/s */
#define PPS_NOMINAL       4000000u      /* takty TIM2 na sekunde (PCLK1 4 MHz) */
#define PPS_TOL           120000u       /* +-3 %: MSI bez LSE ma do +-1 % */
#define PPS_TIMEOUT_MS    1500u

static UART_HandleTypeDef *s_huart;
static TIM_HandleTypeDef  *s_htim;

static uint8_t  s_rx[RX_BUF_LEN];
static uint16_t s_rx_pos;

static gnss_nmea_t s_nmea;
static uint32_t    s_lines_seen;
static uint32_t    s_line_tick;
static bool        s_line_ever;

static gnss_fix_t s_fix;
static bool       s_fix_seen;
static uint32_t   s_fix_tick;          /* HAL_GetTick przy publikacji     */
static uint32_t   s_fix_pps_index;     /* licznik PPS przy publikacji     */

/* PPS — zapis w przerwaniu TIM2 */
static volatile uint32_t s_pps_count;
static volatile uint32_t s_pps_cap;    /* TIM2 przy ostatnim zboczu       */
static volatile uint32_t s_pps_period; /* odstep dwoch ostatnich zboczy   */
static volatile uint32_t s_pps_tick;   /* HAL_GetTick przy ostatnim zboczu */

static char s_tx[96];

/* --------------------------------------------------------------------------- */
void gnss_port_init(UART_HandleTypeDef *huart, TIM_HandleTypeDef *htim)
{
    s_huart = huart;
    s_htim  = htim;
    gnss_nmea_init(&s_nmea);
    s_rx_pos = 0u;

    /* GPS_RESET aktywny stanem wysokim (Q4); stan niski = praca. Odbiornik
     * nie jest resetowany przy starcie MCU — fix przezywa reset (README). */
    HAL_GPIO_WritePin(GPS_RESET_GPIO_Port, GPS_RESET_Pin, GPIO_PIN_RESET);

    (void)HAL_UART_Receive_DMA(huart, s_rx, RX_BUF_LEN);
    (void)HAL_TIM_IC_Start_IT(htim, TIM_CHANNEL_2);
}

void HAL_TIM_IC_CaptureCallback(TIM_HandleTypeDef *htim)
{
    if (htim != s_htim || htim->Channel != HAL_TIM_ACTIVE_CHANNEL_2) {
        return;
    }
    const uint32_t cap = HAL_TIM_ReadCapturedValue(htim, TIM_CHANNEL_2);
    if (s_pps_count > 0u) {
        s_pps_period = cap - s_pps_cap;
    }
    s_pps_cap  = cap;
    s_pps_tick = HAL_GetTick();
    s_pps_count++;
}

/* Odbiornik moze zatrzymac DMA przy bledzie ramki/szumu — wznowienie. */
void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
    if (huart == s_huart) {
        (void)HAL_UART_Receive_DMA(huart, s_rx, RX_BUF_LEN);
        s_rx_pos = 0u;
    }
}

void gnss_port_poll(void)
{
    if (s_huart == NULL || s_huart->hdmarx == NULL) {
        return;
    }
    const uint16_t wr = (uint16_t)(RX_BUF_LEN - __HAL_DMA_GET_COUNTER(s_huart->hdmarx));
    if (wr != s_rx_pos) {
        if (wr > s_rx_pos) {
            gnss_nmea_feed(&s_nmea, &s_rx[s_rx_pos], (size_t)(wr - s_rx_pos));
        } else {
            gnss_nmea_feed(&s_nmea, &s_rx[s_rx_pos], (size_t)(RX_BUF_LEN - s_rx_pos));
            gnss_nmea_feed(&s_nmea, &s_rx[0], (size_t)wr);
        }
        s_rx_pos = (uint16_t)(wr % RX_BUF_LEN);
    }

    if (s_nmea.cnt.lines_ok != s_lines_seen) {
        s_lines_seen = s_nmea.cnt.lines_ok;
        s_line_tick  = HAL_GetTick();
        s_line_ever  = true;
    }

    gnss_fix_t f;
    if (gnss_nmea_take_fix(&s_nmea, &f)) {
        s_fix = f;
        s_fix_seen = true;
        s_fix_tick = HAL_GetTick();
        s_fix_pps_index = s_pps_count;
    }
}

bool gnss_port_take_fix(gnss_fix_t *out)
{
    static uint32_t s_given;
    if (!s_fix_seen || s_given == s_fix_tick) {
        return false;
    }
    s_given = s_fix_tick;
    *out = s_fix;
    return true;
}

const gnss_fix_t *gnss_port_last_fix(bool *fix_seen, uint32_t *age_ms)
{
    *fix_seen = s_fix_seen;
    *age_ms   = s_fix_seen ? (HAL_GetTick() - s_fix_tick) : UINT32_MAX;
    return &s_fix;
}

const gnss_sky_t *gnss_port_sky(void)
{
    return &s_nmea.sky;
}

uint32_t gnss_port_ms_since_line(void)
{
    return s_line_ever ? (HAL_GetTick() - s_line_tick) : UINT32_MAX;
}

/* --------------------------------------------------------------------------- */
uint8_t gnss_port_time_now(uint32_t *unix_s, uint16_t *ms)
{
    *unix_s = 0u;
    *ms = 0u;
    /* Wzorzec tylko przy biezacej epoce; podtrzymanie (HOLDOVER) to etap E4. */
    if (!s_fix_seen || !s_fix.time_valid || (HAL_GetTick() - s_fix_tick) > 3000u) {
        return 0u;
    }

    __disable_irq();
    const uint32_t cnt    = s_pps_count;
    const uint32_t cap    = s_pps_cap;
    const uint32_t period = s_pps_period;
    const uint32_t ptick  = s_pps_tick;
    const uint32_t now    = s_htim->Instance->CNT;
    __enable_irq();

    const bool pps_ok = (cnt >= 2u) && (s_fix_pps_index > 0u) &&
                        ((HAL_GetTick() - ptick) < PPS_TIMEOUT_MS) &&
                        (period > PPS_NOMINAL - PPS_TOL) && (period < PPS_NOMINAL + PPS_TOL);

    if (pps_ok) {
        /* Hipoteza ADR 0002: epoka RMC opisuje zbocze poprzedzajace zdanie,
         * czyli zbocze nr s_fix_pps_index. Kolejne zbocza dodaja sekundy. */
        const uint32_t elapsed = now - cap;
        uint32_t frac_ms = (uint32_t)(((uint64_t)elapsed * 1000u) / period);
        if (frac_ms > 999u) { frac_ms = 999u; }
        *unix_s = s_fix.unix_s + (cnt - s_fix_pps_index);
        *ms = (uint16_t)frac_ms;
        return (uint8_t)(GNSS_Q_FIX | GNSS_Q_PPS);
    }

    /* Bez PPS: czas epoki plus czas od publikacji (dokladnosc setek ms). */
    const uint32_t t_ms = (uint32_t)s_fix.ms + (HAL_GetTick() - s_fix_tick);
    *unix_s = s_fix.unix_s + t_ms / 1000u;
    *ms = (uint16_t)(t_ms % 1000u);
    return GNSS_Q_FIX;
}

bool gnss_port_send_pmtk(const char *body)
{
    if (s_huart == NULL || s_huart->gState != HAL_UART_STATE_READY) {
        return false;
    }
    const size_t n = gnss_nmea_build(s_tx, sizeof(s_tx), body);
    if (n == 0u) {
        return false;
    }
    return HAL_UART_Transmit_DMA(s_huart, (uint8_t *)s_tx, (uint16_t)n) == HAL_OK;
}
