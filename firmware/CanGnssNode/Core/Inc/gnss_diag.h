/**
 * @file    gnss_diag.h
 * @brief   Ladunki komend diagnostyki GNSS (ADR 0008, uklady w device.yaml):
 *          GET_GNSS_DIAG 0x86, GET_SATS 0x87, GET_GNSS_INFO 0x88.
 */
#ifndef GNSS_DIAG_H
#define GNSS_DIAG_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GNSS_DIAG_LEN      48u
#define GNSS_INFO_LEN      40u
#define GNSS_SAT_REC_LEN   6u
#define GNSS_SATS_MAX      48u

/** GET_GNSS_DIAG — 48 B. */
void   gnss_diag_build(uint8_t b[GNSS_DIAG_LEN]);

/** GET_GNSS_INFO — 40 B. */
void   gnss_diag_info(uint8_t b[GNSS_INFO_LEN]);

/** GET_SATS — rekordy po 6 B; zwraca ich liczbe (0 = brak stanu nieba). */
size_t gnss_diag_sats(uint8_t rec[][GNSS_SAT_REC_LEN], size_t max);

#ifdef __cplusplus
}
#endif

#endif /* GNSS_DIAG_H */
