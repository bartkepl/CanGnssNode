/**
 * @file    wsc_clock.c
 * @brief   Opcjonalny LSE + autotrim MSI — patrz wsc_clock.h.
 */
#include "wsc_clock.h"
#include "main.h"

static volatile bool s_active;

bool wsc_clock_lse_active(void)
{
    return s_active;
}

bool wsc_clock_lse_trim(uint32_t timeout_ms)
{
    if (s_active) {
        return true;                       /* juz wlaczone */
    }

    HAL_PWR_EnableBkUpAccess();             /* dostep do domeny backup (BDCR) */
    __HAL_RCC_LSE_CONFIG(RCC_LSE_BYPASS);   /* LSE w trybie bypass (zegar z MCP79410) */

    uint32_t t0 = HAL_GetTick();
    while (!__HAL_RCC_GET_FLAG(RCC_FLAG_LSERDY)) {
        if ((uint32_t)(HAL_GetTick() - t0) >= timeout_ms) {
            __HAL_RCC_LSE_CONFIG(RCC_LSE_OFF);   /* brak sygnalu -> zostaw goly MSI */
            return false;
        }
    }

    HAL_RCCEx_EnableMSIPLLMode();           /* sprzetowy autotrim MSI do LSE */
    s_active = true;
    return true;
}
