/**
 * @file    wsc_status.h
 * @brief   Status podsystemow (jak HART cmd 48) + alarm krytyczny.
 *
 * Pochodzenie: MPSWP @ 8a686e9 (baza E2, ADR 0005); interfejs bez zmian,
 * zrodla stanu czujnikow z node_sensors zamiast wsc_sensors.
 *
 * Buduje 7-bajtowy obraz statusu (flagi SYS/ERR + bitmapy czujnikow), trzymany
 * w RAM i aktualizowany na biezaco (wsc_status_refresh). Odpytywany komenda
 * GET_STATUS — nie nadawany cyklicznie. Gdy pojawi sie blad krytyczny (narastajace
 * zbocze flagi ERR.CRITICAL), warstwa aplikacji wysyla osobny EVENT CRITICAL_ALARM.
 *
 * Uklad pola danych (MPC_STATUS_LEN bajtow) i znaczenie flag — patrz protocol_gen.h
 * (sekcje MPC_STATUS_*).
 */
#ifndef WSC_STATUS_H
#define WSC_STATUS_H

#include <stdint.h>
#include <stdbool.h>
#include "protocol_gen.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Zerowanie stanu modulu. */
void wsc_status_init(void);

/* --- Fakty "lepkie" ustawiane przez warstwe aplikacji --- */
/** Przyczyna ostatniego resetu (bitmapa, patrz wsc_app). Ustawia/kasuje WDT_RESET. */
void wsc_status_set_reset_cause(uint8_t cause);
/** RTC MCP79410 obecny (wynik inicjalizacji). */
void wsc_status_set_rtc_ok(bool ok);
/** Konfiguracja zaladowana i wazna. */
void wsc_status_set_config_ok(bool ok);
/** Odnotuj blad NVM (lepki do nastepnego udanego zapisu). */
void wsc_status_note_nvm_error(bool err);
/** Odnotuj odzysk magistrali I2C (lepki). */
void wsc_status_note_i2c_recovered(void);

/** Przeliczenie obrazu statusu z biezacego stanu podsystemow (tanie). */
void wsc_status_refresh(void);

/** Kopiuje biezacy 7-bajtowy obraz statusu do out. */
void wsc_status_snapshot(uint8_t out[MPC_STATUS_LEN]);

/** true jednorazowo na narastajacym zboczu warunku krytycznego; wypelnia
 *  out_sys_err = {bajt SYS, bajt ERR} do wyslania alarmu. */
bool wsc_status_take_alarm(uint8_t out_sys_err[2]);

#ifdef __cplusplus
}
#endif

#endif /* WSC_STATUS_H */
