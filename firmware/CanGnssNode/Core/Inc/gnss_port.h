/**
 * @file    gnss_port.h
 * @brief   Port odbiornika L76-L: NMEA po USART2 (DMA kolowe) i PPS na TIM2_CH2.
 *
 * Odbior: DMA1 Ch6 w trybie kolowym do bufora; petla glowna odczytuje pozycje
 * zapisu z licznika DMA i podaje nowe bajty do parsera gnss_nmea.
 *
 * PPS: TIM2 liczy swobodnie z PCLK1 (4 MHz, 250 ns), CH2 przechwytuje zbocze
 * narastajace (ADR 0002). Przerwanie zapisuje znacznik i odstep od
 * poprzedniego zbocza.
 *
 * Przyporzadkowanie epoki NMEA do zbocza PPS (zagadnienie otwarte ADR 0002):
 * przyjeta hipoteza — czas w RMC opisuje zbocze PPS poprzedzajace zdanie.
 * Weryfikacja z magistrali: GET_GNSS_TIME porownany z zegarem hosta
 * (roznica ~0 s potwierdza, ~1 s obala hipoteze).
 */
#ifndef GNSS_PORT_H
#define GNSS_PORT_H

#include "main.h"
#include "gnss_nmea.h"
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Jakosc wzorca (bity jak QUALITY w SET_TIME_SYNC / GET_GNSS_TIME). */
#define GNSS_Q_FIX   0x01u
#define GNSS_Q_PPS   0x02u

/** GPS_RESET nieaktywny, start odbioru DMA i przechwytywania PPS. */
void gnss_port_init(UART_HandleTypeDef *huart, TIM_HandleTypeDef *htim);

/** Przekazuje nowe bajty do parsera. Wolac w petli glownej. */
void gnss_port_poll(void);

/** Nowa migawka epoki (true) — kopiowana do *out. */
bool gnss_port_take_fix(gnss_fix_t *out);

/** Ostatnia migawka epoki (moze byc pusta, gdy fix_seen == false). */
const gnss_fix_t *gnss_port_last_fix(bool *fix_seen, uint32_t *age_ms);

/** Stan nieba z GSV. */
const gnss_sky_t *gnss_port_sky(void);

/** Czas [ms] od ostatniej poprawnej linii NMEA; UINT32_MAX = nigdy. */
uint32_t gnss_port_ms_since_line(void);

/** Czas wzorcowy w chwili wywolania: UNIX, ms, jakosc (0 = brak wzorca). */
uint8_t gnss_port_time_now(uint32_t *unix_s, uint16_t *ms);

/** Zdanie PMTK (cialo bez '$' i sumy), nadawane przez DMA. true = przyjete. */
bool gnss_port_send_pmtk(const char *body);

/* ---- Diagnostyka i lacze (ADR 0008) ------------------------------------- */

/** Parser (stan nieba, liczniki, odpowiedzi modulu) — tylko z petli glownej. */
gnss_nmea_t *gnss_port_nmea(void);

/** Nadawanie wolne (mozna wyslac komende albo zmienic predkosc). */
bool gnss_port_tx_idle(void);

/** Zmiana predkosci USART2; odbior DMA uruchamiany od nowa. */
void gnss_port_set_baud(uint32_t baud);
uint32_t gnss_port_baud(void);

/** Progi waznosci rozwiazania (GNSS_MIN_SATS, GNSS_MAX_HDOP x100). */
void gnss_port_set_validity(uint8_t min_sats, uint16_t max_hdop_c);

/** Ostatnia migawka swieza (< 3 s) i spelnia progi waznosci. */
bool gnss_port_fix_valid(void);

/** Nowy rozruch odbiornika (GNSS_RESTART): TTFF liczony od teraz. */
void gnss_port_restart_acq(void);

/** Odchylka zegara MCU wzgledem PPS [0.1 ppm] i rozrzut okresu [takty];
 *  false, gdy okno PPS za krotkie albo impulsy ustaly. */
bool gnss_port_pps_stats(int16_t *ppm_x10, uint16_t *jitter);

typedef struct {
    uint16_t ttff_s;          /**< 0xFFFF = jeszcze brak                     */
    uint32_t fix_losses;
    uint32_t epochs, epochs_valid;
    uint32_t pps_missed;
    uint16_t rmc_delay_ms;    /**< 0xFFFF = brak                             */
    uint8_t  link_load_pct;
    uint32_t uart_err;
    bool     pps_ok;
} gnss_port_diag_t;

void gnss_port_diag(gnss_port_diag_t *d);

/** Zeruje liczniki diagnostyczne (CLEAR_COUNTERS); TTFF bez zmian. */
void gnss_port_clear_counters(void);

#ifdef __cplusplus
}
#endif

#endif /* GNSS_PORT_H */
