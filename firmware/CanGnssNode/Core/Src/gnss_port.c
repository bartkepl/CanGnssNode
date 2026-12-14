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
#define PPS_WIN           16u           /* okno odchylki zegara: 16 okresow    */
#define FIX_FRESH_MS      3000u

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
/* Kolejne zbocza o okresie w tolerancji (do odchylki zegara i rozrzutu). */
static volatile uint32_t s_pps_ring[PPS_WIN + 1u];
static volatile uint8_t  s_pps_head;    /* indeks ostatniego zapisu           */
static volatile uint8_t  s_pps_n;       /* liczba zapisanych zboczy           */
static volatile uint32_t s_pps_missed;

/* Diagnostyka (ADR 0008) */
static uint32_t s_uart_err;
static uint32_t s_baud = 9600u;
static uint8_t  s_min_sats = 4u;
static uint16_t s_max_hdop = 500u;
static bool     s_fix_ok;              /* ostatnia migawka spelnia progi  */
static bool     s_prev_ok;
static uint32_t s_acq_start;
static uint16_t s_ttff_s = 0xFFFFu;
static uint32_t s_losses, s_epochs, s_epochs_ok;
static uint32_t s_rmc_seen;
static uint16_t s_rmc_delay_ms = 0xFFFFu;
static uint32_t s_load_tick, s_load_bytes;
static uint8_t  s_load_pct;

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
    bool chain = false;
    if (s_pps_count > 0u) {
        const uint32_t period = cap - s_pps_cap;
        s_pps_period = period;
        if (period > PPS_NOMINAL - PPS_TOL && period < PPS_NOMINAL + PPS_TOL) {
            chain = true;
        } else if (period > PPS_NOMINAL + PPS_NOMINAL / 2u && period < 10u * PPS_NOMINAL) {
            /* Krotka luka = zgubione impulsy. Dluzsza przerwa to brak PPS
             * z wyboru modulu (GNSS_PPS_MODE bez rozwiazania), nie strata. */
            s_pps_missed += (period + PPS_NOMINAL / 2u) / PPS_NOMINAL - 1u;
        }
    }
    /* Okno odchylki: tylko ciag zboczy o okresach w tolerancji. */
    s_pps_head = (uint8_t)((s_pps_head + 1u) % (PPS_WIN + 1u));
    s_pps_ring[s_pps_head] = cap;
    if (!chain) {
        s_pps_n = 1u;
    } else if (s_pps_n < PPS_WIN + 1u) {
        s_pps_n++;
    }
    s_pps_cap  = cap;
    s_pps_tick = HAL_GetTick();
    s_pps_count++;
}

/* Odbiornik moze zatrzymac DMA przy bledzie ramki/szumu — wznowienie. */
void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
    if (huart == s_huart) {
        s_uart_err++;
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

    /* Opoznienie konca RMC wzgledem zbocza PPS (dokladnosc ~1 ms petli). */
    if (s_nmea.rmc_count != s_rmc_seen) {
        s_rmc_seen = s_nmea.rmc_count;
        __disable_irq();
        const uint32_t cap = s_pps_cap, ptick = s_pps_tick, cnt = s_pps_count;
        const uint32_t now_cnt = s_htim->Instance->CNT;
        __enable_irq();
        if (cnt > 0u && (HAL_GetTick() - ptick) < 1100u) {
            const uint32_t ms = (now_cnt - cap) / (PPS_NOMINAL / 1000u);
            s_rmc_delay_ms = (ms > 65534u) ? 65534u : (uint16_t)ms;
        } else {
            s_rmc_delay_ms = 0xFFFFu;
        }
    }

    /* Zajetosc lacza: bajty z ostatniej sekundy wobec przepustowosci (10 bitow/bajt). */
    const uint32_t tnow = HAL_GetTick();
    if ((uint32_t)(tnow - s_load_tick) >= 1000u) {
        const uint32_t bytes = s_nmea.cnt.bytes - s_load_bytes;
        s_load_bytes = s_nmea.cnt.bytes;
        s_load_tick = tnow;
        const uint32_t pct = (s_baud > 0u) ? (bytes * 1000u) / s_baud : 0u;
        s_load_pct = (uint8_t)((pct > 255u) ? 255u : pct);
    }

    gnss_fix_t f;
    if (gnss_nmea_take_fix(&s_nmea, &f)) {
        s_fix = f;
        s_fix_seen = true;
        s_fix_tick = HAL_GetTick();
        s_fix_pps_index = s_pps_count;

        const bool ok = f.pos_valid && f.fix_type != GNSS_FIX_NONE &&
                        f.sats_used >= s_min_sats && f.hdop_c > 0u && f.hdop_c <= s_max_hdop;
        s_epochs++;
        if (ok) { s_epochs_ok++; }
        if (s_prev_ok && !ok) { s_losses++; }
        if (ok && s_ttff_s == 0xFFFFu) {
            const uint32_t t = (s_fix_tick - s_acq_start) / 1000u;
            s_ttff_s = (t > 65534u) ? 65534u : (uint16_t)t;
        }
        s_prev_ok = ok;
        s_fix_ok = ok;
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

/* ============================================================================
 *  Diagnostyka i lacze (ADR 0008)
 * ========================================================================== */
gnss_nmea_t *gnss_port_nmea(void)
{
    return &s_nmea;
}

bool gnss_port_tx_idle(void)
{
    return s_huart != NULL && s_huart->gState == HAL_UART_STATE_READY;
}

void gnss_port_set_baud(uint32_t baud)
{
    if (s_huart == NULL) { return; }
    (void)HAL_UART_Abort(s_huart);
    s_huart->Init.BaudRate = baud;
    (void)HAL_UART_Init(s_huart);
    s_baud = baud;
    s_rx_pos = 0u;
    (void)HAL_UART_Receive_DMA(s_huart, s_rx, RX_BUF_LEN);
}

uint32_t gnss_port_baud(void)
{
    return s_baud;
}

void gnss_port_set_validity(uint8_t min_sats, uint16_t max_hdop_c)
{
    s_min_sats = min_sats;
    s_max_hdop = max_hdop_c;
}

bool gnss_port_fix_valid(void)
{
    return s_fix_seen && s_fix_ok && (HAL_GetTick() - s_fix_tick) < FIX_FRESH_MS;
}

void gnss_port_restart_acq(void)
{
    s_acq_start = HAL_GetTick();
    s_ttff_s = 0xFFFFu;
    s_prev_ok = false;
    s_fix_ok = false;
}

bool gnss_port_pps_stats(int16_t *ppm_x10, uint16_t *jitter)
{
    uint32_t ring[PPS_WIN + 1u];
    __disable_irq();
    const uint8_t n = s_pps_n, head = s_pps_head;
    const uint32_t ptick = s_pps_tick;
    for (uint8_t i = 0; i < n; ++i) {
        ring[i] = s_pps_ring[(head + (PPS_WIN + 1u) - (n - 1u) + i) % (PPS_WIN + 1u)];
    }
    __enable_irq();
    if (n < 3u || (HAL_GetTick() - ptick) >= PPS_TIMEOUT_MS) { return false; }

    const uint32_t k = (uint32_t)n - 1u;              /* liczba okresow */
    const int64_t dev = (int64_t)(uint32_t)(ring[n - 1u] - ring[0]) - (int64_t)k * PPS_NOMINAL;
    /* ppm*10 = dev / (k*NOM) * 1e7 = dev * 5 / (2k) dla NOM = 4e6 */
    int64_t v = dev * 5;
    const int64_t d = 2 * (int64_t)k;
    v = (v >= 0) ? (v + d / 2) / d : (v - d / 2) / d;
    if (v > 32767) { v = 32767; }
    if (v < -32767) { v = -32767; }
    *ppm_x10 = (int16_t)v;

    uint32_t pmin = UINT32_MAX, pmax = 0u;
    for (uint8_t i = 1; i < n; ++i) {
        const uint32_t per = ring[i] - ring[i - 1u];
        if (per < pmin) { pmin = per; }
        if (per > pmax) { pmax = per; }
    }
    const uint32_t j = pmax - pmin;
    *jitter = (j > 65535u) ? 65535u : (uint16_t)j;
    return true;
}

void gnss_port_diag(gnss_port_diag_t *d)
{
    d->ttff_s = s_ttff_s;
    d->fix_losses = s_losses;
    d->epochs = s_epochs;
    d->epochs_valid = s_epochs_ok;
    d->pps_missed = s_pps_missed;
    d->rmc_delay_ms = s_rmc_delay_ms;
    d->link_load_pct = s_load_pct;
    d->uart_err = s_uart_err;
    const uint32_t period = s_pps_period;
    d->pps_ok = s_pps_count >= 2u && (HAL_GetTick() - s_pps_tick) < PPS_TIMEOUT_MS &&
                period > PPS_NOMINAL - PPS_TOL && period < PPS_NOMINAL + PPS_TOL;
}

void gnss_port_clear_counters(void)
{
    s_nmea.cnt.err_checksum = 0u;
    s_nmea.cnt.err_format = 0u;
    s_nmea.cnt.err_overflow = 0u;
    s_uart_err = 0u;
    s_pps_missed = 0u;
    s_losses = 0u;
    s_epochs = 0u;
    s_epochs_ok = 0u;
}
