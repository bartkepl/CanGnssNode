/**
 * @file    wsc_mcp79410.h
 * @brief   RTC MCP79410: start oscylatora, wyjscie 32,768 kHz (CLKOUT->LSE), czas.
 *
 * Operacje blokujace (krotkie, jednorazowe / sporadyczne). Wolac tylko gdy
 * magistrala I2C jest bezczynna (wsc_i2c_idle()).
 *
 * UWAGA zegarowa: po potwierdzeniu, ze MFP wystawia 32,768 kHz, mozna w CubeMX
 * przywrocic LSE (BYPASS) + HAL_RCCEx_EnableMSIPLLMode (patrz docs/PLAN.md).
 */
#ifndef WSC_MCP79410_H
#define WSC_MCP79410_H

#include "main.h"
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Start oscylatora, VBATEN, wyjscie SQW 32,768 kHz. true gdy uklad odpowiada. */
bool wsc_mcp79410_init(I2C_HandleTypeDef *hi2c);

/** Odczyt 7 bajtow czasu (BCD: sec,min,hour,wday/day,date,month,year). */
bool wsc_mcp79410_read_time(uint8_t out[7]);

/** Zapis 7 bajtow czasu (BCD); bity ST i VBATEN sa zachowywane. */
bool wsc_mcp79410_write_time(const uint8_t in[7]);

/** Ustawienie zegara z uniksowego znacznika czasu (UTC). Uzywane przez
 *  rozgloszeniowa komende SET_TIME_SYNC, ktora niesie unix u32, a nie BCD. */
bool wsc_mcp79410_set_unix(uint32_t unix_s);

#ifdef __cplusplus
}
#endif

#endif /* WSC_MCP79410_H */
