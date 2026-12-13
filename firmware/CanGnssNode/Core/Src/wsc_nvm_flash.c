/**
 * @file    wsc_nvm_flash.c
 * @brief   Backend pamieci nieulotnej = ostatnia strona Flash (STM32L432KC).
 *
 * Pochodzenie: MPSWP @ 8a686e9, bez zmian w logice (baza E2, ADR 0005).
 *
 * Nadpisuje slabe symbole z wsc_config.c (wsc_nvm_load/store). Aby przejsc na
 * FRAM (FM24CL16B), wystarczy zastapic ten plik implementacja I2C — interfejs
 * (wsc_nvm_load/store) pozostaje bez zmian.
 *
 * Uklad strony: [MAGIC][COUNT][values int32 x COUNT][CRC], dopelnione do
 * wielokrotnosci doubleword (8 B) wymaganej przez programator Flash L4.
 */
#include "wsc_config.h"
#include "main.h"

#define NVM_ADDR   0x0803F800u    /* ostatnia strona 2 KB (256 KB Flash) */
#define NVM_PAGE   127u
#define NVM_MAGIC  0x57534331u     /* "WSC1" */

static uint32_t crc_simple(const int32_t *v, uint32_t n)
{
    uint32_t c = 0x12345678u;
    for (uint32_t i = 0; i < n; ++i) {
        c = ((c << 1) | (c >> 31)) ^ (uint32_t)v[i];
    }
    return c;
}

int wsc_nvm_load(int32_t *vals, uint32_t n)
{
    const uint32_t *p = (const uint32_t *)NVM_ADDR;
    if (p[0] != NVM_MAGIC || p[1] != n) {
        return -1;
    }
    const int32_t *src = (const int32_t *)(NVM_ADDR + 8u);
    for (uint32_t i = 0; i < n; ++i) {
        vals[i] = src[i];
    }
    uint32_t stored = *(const uint32_t *)(NVM_ADDR + 8u + n * 4u);
    return (crc_simple(vals, n) == stored) ? 0 : -1;
}

int wsc_nvm_store(const int32_t *vals, uint32_t n)
{
    uint32_t words[2u + MPC_PARAM_COUNT + 2u];
    uint32_t wc = 0;
    words[wc++] = NVM_MAGIC;
    words[wc++] = n;
    for (uint32_t i = 0; i < n; ++i) {
        words[wc++] = (uint32_t)vals[i];
    }
    words[wc++] = crc_simple(vals, n);
    if (wc & 1u) {
        words[wc++] = 0xFFFFFFFFu;    /* dopelnienie do doubleword */
    }

    HAL_FLASH_Unlock();

    FLASH_EraseInitTypeDef e = {0};
    e.TypeErase = FLASH_TYPEERASE_PAGES;
    e.Banks     = FLASH_BANK_1;
    e.Page      = NVM_PAGE;
    e.NbPages   = 1;
    uint32_t err = 0;
    if (HAL_FLASHEx_Erase(&e, &err) != HAL_OK) {
        HAL_FLASH_Lock();
        return -1;
    }

    int rc = 0;
    uint32_t addr = NVM_ADDR;
    for (uint32_t i = 0; i < wc; i += 2u) {
        uint64_t dw = ((uint64_t)words[i + 1u] << 32) | words[i];
        if (HAL_FLASH_Program(FLASH_TYPEPROGRAM_DOUBLEWORD, addr, dw) != HAL_OK) {
            rc = -1;
            break;
        }
        addr += 8u;
    }

    HAL_FLASH_Lock();
    return rc;
}
