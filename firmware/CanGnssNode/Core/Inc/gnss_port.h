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

#ifdef __cplusplus
}
#endif

#endif /* GNSS_PORT_H */
