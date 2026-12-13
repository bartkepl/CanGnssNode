/**
 * @file    wsc_config.h
 * @brief   Magazyn parametrow konfiguracyjnych z abstrakcja pamieci nieulotnej.
 *
 * Pochodzenie: MPSWP @ 8a686e9, bez zmian w logice (baza E2, ADR 0005).
 *
 * Wartosci trzymane w RAM (kopia robocza). Trwalosc realizuje backend NVM
 * (slabe symbole wsc_nvm_load/store) — domyslnie no-op (RAM). Latwa podmiana
 * na Flash lub FRAM bez zmian w warstwie aplikacji.
 */
#ifndef WSC_CONFIG_H
#define WSC_CONFIG_H

#include <stdint.h>
#include "protocol_gen.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Inicjalizacja: proba odczytu z NVM, w razie braku — wartosci domyslne. */
void wsc_config_init(void);

/** Ustawia wszystkie parametry na wartosci domyslne (z tablicy protokolu). */
void wsc_config_load_defaults(void);

/** Odczyt parametru. Zwraca MPC_OK lub MPC_ERR_BAD_PARAM. */
int wsc_config_get(uint8_t id, int32_t *out);

/** Odczyt parametru typu f32 (reinterpretacja wzorca bitowego). */
int wsc_config_get_f32(uint8_t id, float *out);

/** Zapis parametru z walidacja dostepu i zakresu. Zwraca kod statusu protokolu. */
int wsc_config_set(uint8_t id, int32_t val);

/** Utrwala biezaca konfiguracje w NVM. Zwraca 0 = OK. */
int wsc_config_save(void);

/** Deskryptor parametru lub NULL. */
const mpc_param_desc_t *wsc_config_desc(uint8_t id);

/** Rozmiar w bajtach typu parametru (mpc_ptype_t). */
uint8_t wsc_param_type_size(uint8_t type);

/* --- Backend NVM (slabe symbole; nadpisz aby uzyc Flash/FRAM) --- */
/** Wczytuje n wartosci int32. Zwraca 0 = OK (dane wazne), !=0 = brak/blad. */
int wsc_nvm_load(int32_t *vals, uint32_t n);
/** Zapisuje n wartosci int32. Zwraca 0 = OK. */
int wsc_nvm_store(const int32_t *vals, uint32_t n);

#ifdef __cplusplus
}
#endif

#endif /* WSC_CONFIG_H */
