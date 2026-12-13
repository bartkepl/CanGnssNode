/**
 * @file    wsc_mcp79410.c
 * @brief   Sterownik MCP79410 — patrz wsc_mcp79410.h.
 *
 * Rejestry RTCC: 0x00 sec(ST=b7), 0x01 min, 0x02 hour, 0x03 wday(VBATEN=b3),
 *                0x04 date, 0x05 month, 0x06 year, 0x07 control.
 * Control 0x07: SQWEN=b6, RS1:RS0=b1:b0 (11 => 32,768 kHz na MFP), EXTOSC=b3.
 */
#include "wsc_mcp79410.h"

#define MCP_ADDR8     (0x6Fu << 1)
#define REG_SEC       0x00u
#define REG_WDAY      0x03u
#define REG_CTRL      0x07u
#define BIT_ST        0x80u
#define BIT_VBATEN    0x08u
#define CTRL_SQW_32K  0x43u    /* SQWEN | RS=11 (32,768 kHz), EXTOSC=0 */
#define MCP_TMO       50u

static I2C_HandleTypeDef *s_hi2c;

bool wsc_mcp79410_init(I2C_HandleTypeDef *hi2c)
{
    s_hi2c = hi2c;
    uint8_t v;

    /* Start oscylatora (ST=1) zachowujac pozostale bity sekund */
    if (HAL_I2C_Mem_Read(hi2c, MCP_ADDR8, REG_SEC, I2C_MEMADD_SIZE_8BIT, &v, 1, MCP_TMO) != HAL_OK) {
        return false;            /* uklad nie odpowiada */
    }
    v |= BIT_ST;
    if (HAL_I2C_Mem_Write(hi2c, MCP_ADDR8, REG_SEC, I2C_MEMADD_SIZE_8BIT, &v, 1, MCP_TMO) != HAL_OK) {
        return false;
    }

    /* Wlacz podtrzymanie bateryjne (VBATEN) */
    if (HAL_I2C_Mem_Read(hi2c, MCP_ADDR8, REG_WDAY, I2C_MEMADD_SIZE_8BIT, &v, 1, MCP_TMO) == HAL_OK) {
        v |= BIT_VBATEN;
        (void)HAL_I2C_Mem_Write(hi2c, MCP_ADDR8, REG_WDAY, I2C_MEMADD_SIZE_8BIT, &v, 1, MCP_TMO);
    }

    /* Wyjscie 32,768 kHz na MFP (zasili LSE MCU) */
    v = CTRL_SQW_32K;
    (void)HAL_I2C_Mem_Write(hi2c, MCP_ADDR8, REG_CTRL, I2C_MEMADD_SIZE_8BIT, &v, 1, MCP_TMO);
    return true;
}

static uint8_t bcd2bin(uint8_t v) { return (uint8_t)((v >> 4) * 10u + (v & 0x0Fu)); }
static uint8_t bin2bcd(uint8_t v) { return (uint8_t)(((v / 10u) << 4) | (v % 10u)); }

/* Format wymiany (zwykle liczby, nie BCD): [sek,min,godz,dzien,miesiac,rok(00-99),dow(1-7)] */
bool wsc_mcp79410_read_time(uint8_t out[7])
{
    if (s_hi2c == 0) { return false; }
    uint8_t r[7];
    if (HAL_I2C_Mem_Read(s_hi2c, MCP_ADDR8, REG_SEC, I2C_MEMADD_SIZE_8BIT, r, 7, MCP_TMO) != HAL_OK) {
        return false;
    }
    out[0] = bcd2bin(r[0] & 0x7Fu);   /* sek (bez ST)        */
    out[1] = bcd2bin(r[1] & 0x7Fu);   /* min                 */
    out[2] = bcd2bin(r[2] & 0x3Fu);   /* godz (24h)          */
    out[3] = bcd2bin(r[4] & 0x3Fu);   /* dzien miesiaca      */
    out[4] = bcd2bin(r[5] & 0x1Fu);   /* miesiac             */
    out[5] = bcd2bin(r[6]);           /* rok 00-99           */
    out[6] = (uint8_t)(r[3] & 0x07u); /* dzien tygodnia 1-7  */
    return true;
}

/* --------------------------------------------------------------------------- */
/*  Konwersja uniksowego znacznika czasu na date kalendarzowa (algorytm Howarda
 *  Hinnanta, civil_from_days). Bez zaleznosci od <time.h>, ktore na tym MCU
 *  ciagneloby lokalizacje i alokacje.                                         */
static void civil_from_days(int32_t z, int32_t *y, uint32_t *m, uint32_t *d)
{
    z += 719468;
    const int32_t  era = (z >= 0 ? z : z - 146096) / 146097;
    const uint32_t doe = (uint32_t)(z - era * 146097);                  /* [0, 146096] */
    const uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365; /* [0, 399] */
    const int32_t  yr  = (int32_t)yoe + era * 400;
    const uint32_t doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);    /* [0, 365] */
    const uint32_t mp  = (5u * doy + 2u) / 153u;                        /* [0, 11]  */
    const uint32_t dd  = doy - (153u * mp + 2u) / 5u + 1u;              /* [1, 31]  */
    const uint32_t mm  = (mp < 10u) ? (mp + 3u) : (mp - 9u);            /* [1, 12]  */
    *y = yr + (int32_t)(mm <= 2u);
    *m = mm;
    *d = dd;
}

bool wsc_mcp79410_set_unix(uint32_t unix_s)
{
    const uint32_t days = unix_s / 86400u;
    const uint32_t sod  = unix_s % 86400u;          /* sekundy od polnocy UTC */

    int32_t  year;
    uint32_t month, day;
    civil_from_days((int32_t)days, &year, &month, &day);

    /* 1970-01-01 byl czwartkiem. Przy numeracji 1 = niedziela daje to
     * (days + 4) % 7 + 1. MCP79410 nie interpretuje tego pola, wymaga jedynie
     * zakresu 1..7 i spojnosci. */
    const uint8_t dow = (uint8_t)(((days + 4u) % 7u) + 1u);

    const uint8_t t[7] = {
        (uint8_t)(sod % 60u),           /* sekundy   */
        (uint8_t)((sod / 60u) % 60u),   /* minuty    */
        (uint8_t)(sod / 3600u),         /* godziny   */
        (uint8_t)day,
        (uint8_t)month,
        (uint8_t)((uint32_t)year % 100u),
        dow,
    };
    return wsc_mcp79410_write_time(t);
}

bool wsc_mcp79410_write_time(const uint8_t in[7])
{
    if (s_hi2c == 0) { return false; }
    uint8_t r[7];
    r[0] = (uint8_t)(bin2bcd(in[0]) | BIT_ST);        /* sek + ST (osc on)        */
    r[1] = bin2bcd(in[1]);                            /* min                      */
    r[2] = (uint8_t)(bin2bcd(in[2]) & 0x3Fu);         /* godz, 24h (bit6=0)       */
    r[3] = (uint8_t)((in[6] & 0x07u) | BIT_VBATEN);   /* dow + VBATEN             */
    r[4] = bin2bcd(in[3]);                            /* dzien                    */
    r[5] = bin2bcd(in[4]);                            /* miesiac                  */
    r[6] = bin2bcd(in[5]);                            /* rok                      */
    return HAL_I2C_Mem_Write(s_hi2c, MCP_ADDR8, REG_SEC, I2C_MEMADD_SIZE_8BIT, r, 7, MCP_TMO) == HAL_OK;
}
