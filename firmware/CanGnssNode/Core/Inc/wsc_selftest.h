/**
 * @file    wsc_selftest.h
 * @brief   Autotesty wewnetrzne (inspirowane IEC 60730 Class B).
 *
 * Pochodzenie: MPSWP @ 8a686e9 (baza E2, ADR 0005); POST w CanGnssNode
 * porownuje dodatkowo CRC obrazu z metadanymi bootloadera.
 *
 * Wykrywanie usterek wewnetrznych dla dlugiej, pewnej pracy:
 *   - FLASH: suma kontrolna CRC32 obszaru programu (sprzetowa jednostka CRC),
 *     liczona przy starcie (wzorzec) i okresowo weryfikowana. Uzupelnia sprzetowy
 *     ECC pamieci Flash (korekcja 1-bit, detekcja 2-bit -> NMI).
 *   - RAM:   test marszowy (March C-) calej, nieuzywanej pamieci SRAM2 (16 kB) przy
 *     starcie + ciagly test bufora w SRAM1 (pamiec programu nie ma ECC w L4).
 *   - CPU:   sprawdzenie sciezki ALU/rejestrow wzorcami.
 *   - ZEGAR: kontrola, czy taktowanie rdzenia jest w oczekiwanym zakresie.
 *
 * Wynik (maska usterek; 0 = wszystko sprawne) jest raportowany w zdarzeniu BOOT
 * oraz jako flaga w HEARTBEAT. Sprzetowy ECC Flash 2-bit zglasza sie przez NMI
 * (obsluga w wsc_safety). Liczba skorygowanych bledow 1-bit ECC jest zliczana.
 *
 * UWAGA (krok produkcyjny): wlacz parzystosc SRAM2 (bajt opcji FLASH_OPTR.SRAM2_PE)
 * oraz BOR (FLASH_OPTR.BOR_LEV) w STM32CubeProgrammer — sprzetowa ochrona pamieci
 * SRAM2 i czysty reset przy spadku napiecia.
 */
#ifndef WSC_SELFTEST_H
#define WSC_SELFTEST_H

#include <stdint.h>
#include <stdbool.h>

#include "protocol_gen.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Maska wynikow (bit ustawiony = USTERKA danego testu).
 *
 * Bity pochodza z generatora: warstwa wspolna oznacza pole BOOT.POST_MASK jako
 * 'bits: device_specific' i odsyla ich znaczenie do protocol/device.yaml tego
 * wezla. Dotad byly zapisane tutaj jako literaly, czyli w miejscu, o ktorym
 * standard nie wiedzial — ta sama klasa powielenia co MPC_CFGSRC_*.
 */
#define WSC_ST_RAM    MPC_EVT_BOOT_POST_MASK_RAM
#define WSC_ST_FLASH  MPC_EVT_BOOT_POST_MASK_FLASH
#define WSC_ST_CPU    MPC_EVT_BOOT_POST_MASK_CPU
#define WSC_ST_CLOCK  MPC_EVT_BOOT_POST_MASK_CLOCK

/** Autotest startowy (POST): RAM (SRAM2 + SRAM1), CRC Flash (wzorzec), CPU, zegar.
 *  Zwraca maske usterek (0 = OK). Wolac raz przy starcie (przed watchdogiem). */
uint8_t wsc_selftest_post(void);

/** Okresowy autotest w tle: przyrostowa weryfikacja CRC Flash + test RAM bufora +
 *  zliczanie skorygowanych bledow ECC Flash. Wolac cyklicznie. */
void wsc_selftest_periodic(void);

/** Lepka maska usterek (0 = wszystko sprawne) z POST + testow okresowych. */
uint8_t wsc_selftest_fail(void);

/** Wzorcowa suma CRC obszaru programu (z POST). */
uint32_t wsc_selftest_flash_crc(void);

/** Liczba skorygowanych (1-bit) bledow ECC Flash od startu (zdrowie pamieci). */
uint32_t wsc_selftest_ecc_corrected(void);

#ifdef __cplusplus
}
#endif

#endif /* WSC_SELFTEST_H */
