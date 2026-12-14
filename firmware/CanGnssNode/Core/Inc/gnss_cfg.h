/**
 * @file    gnss_cfg.h
 * @brief   Lacze i konfiguracja odbiornika L76-L (ADR 0008).
 *
 * Automat w petli glownej:
 *   HUNT   — szukanie predkosci, z jaka nadaje modul (najpierw zadana
 *            GNSS_BAUD, potem 9600, potem pozostale), po 1,2 s na predkosc;
 *   SWITCH — PMTK251 i przejscie USART na predkosc zadana;
 *   CONFIG — kolejne komendy z parametrow wezla, kazda z oczekiwaniem na
 *            PMTK001 (albo odpowiedz zapytania), do trzech prob po 1 s;
 *   DONE   — praca; utrata linii na 3 s wraca do HUNT, komunikat startu
 *            modulu (PMTK010,001) albo zmiana parametru — do CONFIG.
 *
 * Zrodlem prawdy jest NVM wezla: modul bez zasilania podtrzymania traci
 * ustawienia PMTK, wiec konfiguracja jest wysylana przy kazdym starcie.
 */
#ifndef GNSS_CFG_H
#define GNSS_CFG_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Stan automatu — wartosci pola CFG_STATE w GET_GNSS_INFO. */
enum {
    GNSS_CFG_HUNT   = 0,
    GNSS_CFG_SWITCH = 1,
    GNSS_CFG_CONFIG = 2,
    GNSS_CFG_DONE   = 3,
};

/** Kod predkosci nieustalonej (pole BAUD). */
#define GNSS_CFG_BAUD_NONE  0xFFu

void gnss_cfg_init(void);
void gnss_cfg_run(uint32_t now_ms);

/** Zmiana parametru GNSS: konfiguracja zostanie wyslana ponownie. */
void gnss_cfg_request(void);

/** Po GNSS_RESTART: konfiguracja od nowa (pelny zimny start ja kasuje). */
void gnss_cfg_on_restart(void);

/** Dopuszczalna maska GNSS_CONSTELLATIONS (wykluczenia PMTK353). */
bool gnss_cfg_constellations_ok(int32_t mask);

uint8_t  gnss_cfg_state(void);
uint8_t  gnss_cfg_baud_code(void);       /**< GNSS_CFG_BAUD_NONE, gdy brak lacza */
uint16_t gnss_cfg_ok_mask(void);
uint16_t gnss_cfg_unsupported_mask(void);
uint16_t gnss_cfg_failed_mask(void);
uint32_t gnss_cfg_cmd_fail(void);        /**< komendy odrzucone lub bez odpowiedzi */
uint32_t gnss_cfg_module_restarts(void);

/** Zeruje liczniki (CLEAR_COUNTERS). */
void gnss_cfg_clear_counters(void);

#ifdef __cplusplus
}
#endif

#endif /* GNSS_CFG_H */
