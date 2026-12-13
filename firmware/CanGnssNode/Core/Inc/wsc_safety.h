/**
 * @file    wsc_safety.h
 * @brief   Warstwa niezawodnosci MPCC dla dlugiej, bezobslugowej pracy.
 *
 * Pochodzenie: MPSWP @ 8a686e9, bez zmian w logice (baza E2, ADR 0005).
 *
 * Uzupelnia istniejace zabezpieczenia (IWDG, odzysk CAN bus-off, odzysk I2C,
 * NVM z CRC, status/alarm krytyczny) o:
 *   - obsluge wyjatkow CPU (HardFault/MemManage/BusFault/UsageFault) z zapisem
 *     przyczyny i natychmiastowym, czystym resetem (zamiast zawieszenia),
 *   - przezywajacy reset rekord diagnostyczny (.noinit): rodzaj usterki, zrzut
 *     CFSR/HFSR, licznik kolejnych resetow od usterek (detekcja petli resetow),
 *     licznik startow,
 *   - pulapki bledow (dzielenie przez zero -> UsageFault),
 *   - PVD: wykrywanie zbyt niskiego napiecia zasilania VDD (wczesne ostrzezenie),
 *   - monitor zajetosci stosu (malowanie + watermark) — ostrzeganie przed
 *     przepelnieniem stosu.
 *
 * Wartosci diagnostyczne sa raportowane w zdarzeniu BOOT i w HEARTBEAT.
 */
#ifndef WSC_SAFETY_H
#define WSC_SAFETY_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Rodzaj wykrytej usterki CPU (zapisywany przed resetem). */
enum {
    WSC_FAULT_NONE  = 0,
    WSC_FAULT_NMI   = 1,
    WSC_FAULT_HARD  = 2,
    WSC_FAULT_MEM   = 3,
    WSC_FAULT_BUS   = 4,
    WSC_FAULT_USAGE = 5,
    WSC_FAULT_FLASH_ECC = 6,   /* NMI od 2-bit bledu ECC Flash (nieskorygowany) */
};

/** Wczesna inicjalizacja: pulapki bledow, PVD, malowanie stosu, odczyt rekordu.
 *  Wolac na samym poczatku aplikacji (przed dluga inicjalizacja). */
void wsc_safety_early_init(void);

/** Wywolywane z handlerow wyjatkow (stm32l4xx_it.c): zapis przyczyny + reset. */
void wsc_safety_fault(uint8_t kind);

/** Po stabilnym czasie pracy uznaje start za udany (kasuje licznik petli resetow). */
void wsc_safety_boot_ok(uint32_t uptime_s);

uint8_t  wsc_safety_last_fault(void);   /* rodzaj ostatniej usterki przed resetem */
uint8_t  wsc_safety_fault_count(void);  /* liczba kolejnych resetow od usterek    */
uint16_t wsc_safety_boot_count(void);   /* licznik startow (od zaniku zasilania)  */
uint32_t wsc_safety_cfsr(void);         /* zrzut SCB->CFSR z ostatniej usterki    */
uint32_t wsc_safety_stack_free(void);   /* wolny zapas stosu [B] (watermark)      */
bool     wsc_safety_vdd_low(void);      /* PVD: VDD ponizej progu                 */

#ifdef __cplusplus
}
#endif

#endif /* WSC_SAFETY_H */
