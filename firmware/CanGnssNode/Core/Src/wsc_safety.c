/**
 * @file    wsc_safety.c
 * @brief   Warstwa niezawodnosci — patrz wsc_safety.h.
 *
 * Pochodzenie: MPSWP @ 8a686e9, bez zmian w logice (baza E2, ADR 0005).
 */
#include "wsc_safety.h"
#include "main.h"

#define WSC_SAFETY_MAGIC 0x5AFE7E57u
#define WSC_STACK_FILL   0xC5C5C5C5u
#define WSC_STACK_MARGIN 64u          /* nie maluj biezacej ramki stosu */

/* Rekord w sekcji .noinit — przezywa miekki reset (nie jest zerowany przez
 * startup). Tracony przy zaniku zasilania (wtedy magic != WSC_SAFETY_MAGIC). */
typedef struct {
    uint32_t magic;
    uint8_t  last_fault;
    uint8_t  fault_count;   /* kolejne resety od usterek (detekcja petli) */
    uint16_t boot_count;    /* liczba startow od cold boot               */
    uint32_t cfsr;
    uint32_t hfsr;
    uint32_t mmfar;
    uint32_t bfar;
} wsc_safety_rec_t;

__attribute__((section(".noinit"))) static volatile wsc_safety_rec_t s_rec;

/* Symbole z linkera (STM32L432KCUX_FLASH.ld). */
extern uint32_t _estack;
extern uint32_t _Min_Stack_Size;

static uint32_t stack_top(void)   { return (uint32_t)&_estack; }
static uint32_t stack_limit(void) { return (uint32_t)&_estack - (uint32_t)&_Min_Stack_Size; }

void wsc_safety_early_init(void)
{
    /* Cold boot: rekord ma losowa zawartosc -> zainicjuj. Warm reset: zachowaj. */
    if (s_rec.magic != WSC_SAFETY_MAGIC) {
        s_rec.magic       = WSC_SAFETY_MAGIC;
        s_rec.last_fault  = WSC_FAULT_NONE;
        s_rec.fault_count = 0u;
        s_rec.boot_count  = 0u;
        s_rec.cfsr = s_rec.hfsr = s_rec.mmfar = s_rec.bfar = 0u;
    }
    if (s_rec.boot_count < 0xFFFFu) { s_rec.boot_count++; }

    /* Pulapki bledow: dzielenie przez zero -> UsageFault (zamiast cichego wyniku).
     * Wlacz osobne handlery wyjatkow (precyzyjna diagnostyka zamiast eskalacji). */
    SCB->CCR   |= SCB_CCR_DIV_0_TRP_Msk;
    SCB->SHCSR |= SCB_SHCSR_USGFAULTENA_Msk | SCB_SHCSR_BUSFAULTENA_Msk
                | SCB_SHCSR_MEMFAULTENA_Msk;

    /* Malowanie nieuzytej czesci stosu wzorcem (do pozniejszego watermark). */
    uint32_t sp  = __get_MSP();
    uint32_t lim = stack_limit();
    if (sp > lim + WSC_STACK_MARGIN) {
        for (uint32_t a = lim; a < (sp - WSC_STACK_MARGIN); a += 4u) {
            *(volatile uint32_t *)a = WSC_STACK_FILL;
        }
    }

    /* PVD: wykrywanie zbyt niskiego VDD (~2.9 V) — wczesne ostrzezenie o zasilaniu.
     * Tryb NORMAL: tylko flaga PWR->SR2.PVDO (bez przerwania), odpytywana okresowo. */
    PWR_PVDTypeDef pvd = {0};
    pvd.PVDLevel = PWR_PVDLEVEL_6;       /* prog ~2.9 V */
    pvd.Mode     = PWR_PVD_MODE_NORMAL;
    HAL_PWR_ConfigPVD(&pvd);
    HAL_PWR_EnablePVD();
}

void wsc_safety_fault(uint8_t kind)
{
    /* NMI moze pochodzic od 2-bit bledu ECC Flash (nieskorygowalny) — rozroznij. */
    if (kind == WSC_FAULT_NMI && (FLASH->ECCR & FLASH_ECCR_ECCD)) {
        kind = WSC_FAULT_FLASH_ECC;
        FLASH->ECCR |= FLASH_ECCR_ECCD;   /* zapis 1 kasuje flage */
    }
    s_rec.magic      = WSC_SAFETY_MAGIC;
    s_rec.last_fault = kind;
    if (s_rec.fault_count < 0xFFu) { s_rec.fault_count++; }
    s_rec.cfsr  = SCB->CFSR;
    s_rec.hfsr  = SCB->HFSR;
    s_rec.mmfar = SCB->MMFAR;
    s_rec.bfar  = SCB->BFAR;
    __DSB();
    NVIC_SystemReset();                  /* czysty reset zamiast zawieszenia */
}

void wsc_safety_boot_ok(uint32_t uptime_s)
{
    /* Po stabilnym czasie pracy uznaj start za udany — zeruj licznik petli resetow. */
    if (uptime_s >= 30u && s_rec.fault_count != 0u) {
        s_rec.fault_count = 0u;
    }
}

uint8_t  wsc_safety_last_fault(void)  { return s_rec.last_fault; }
uint8_t  wsc_safety_fault_count(void) { return s_rec.fault_count; }
uint16_t wsc_safety_boot_count(void)  { return s_rec.boot_count; }
uint32_t wsc_safety_cfsr(void)        { return s_rec.cfsr; }

uint32_t wsc_safety_stack_free(void)
{
    uint32_t lim = stack_limit();
    uint32_t a = lim;
    while (a < stack_top() && *(volatile uint32_t *)a == WSC_STACK_FILL) {
        a += 4u;
    }
    return a - lim;                      /* nieruszony zapas = wolny stos [B] */
}

bool wsc_safety_vdd_low(void)
{
    return (PWR->SR2 & PWR_SR2_PVDO) != 0u;
}
