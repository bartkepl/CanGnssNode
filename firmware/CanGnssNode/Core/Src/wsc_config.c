/**
 * @file    wsc_config.c
 * @brief   Magazyn parametrow — patrz wsc_config.h.
 *
 * Pochodzenie: MPSWP @ 8a686e9 (baza E2, ADR 0005). Zmiana wzgledem MPSWP:
 * typy bez znaku porownywane z zakresem bez znaku (u32 > INT32_MAX, ADR 0006).
 */
#include "wsc_config.h"
#include <string.h>

/* Kopia robocza wartosci, indeksowana tak jak mpc_param_table[].
 * Dla parametrow f32 przechowuje wzorzec bitowy (reinterpretacja). */
static int32_t s_values[MPC_PARAM_COUNT];

static int find_index(uint8_t id)
{
    for (uint32_t i = 0; i < MPC_PARAM_COUNT; ++i) {
        if (mpc_param_table[i].id == id) {
            return (int)i;
        }
    }
    return -1;
}

uint8_t wsc_param_type_size(uint8_t type)
{
    switch (type) {
        case MPC_PTYPE_U8:  return 1u;
        case MPC_PTYPE_U16: return 2u;
        case MPC_PTYPE_I16: return 2u;
        case MPC_PTYPE_U32: return 4u;
        case MPC_PTYPE_I32: return 4u;
        case MPC_PTYPE_F32: return 4u;
        default:            return 4u;
    }
}

const mpc_param_desc_t *wsc_config_desc(uint8_t id)
{
    int idx = find_index(id);
    return (idx < 0) ? (const mpc_param_desc_t *)0 : &mpc_param_table[idx];
}

void wsc_config_load_defaults(void)
{
    for (uint32_t i = 0; i < MPC_PARAM_COUNT; ++i) {
        s_values[i] = mpc_param_table[i].def;
    }
}

void wsc_config_init(void)
{
    if (wsc_nvm_load(s_values, MPC_PARAM_COUNT) != 0) {
        wsc_config_load_defaults();
    }
}

int wsc_config_get(uint8_t id, int32_t *out)
{
    int idx = find_index(id);
    if (idx < 0) {
        return MPC_ERR_BAD_PARAM;
    }
    if (out != 0) {
        *out = s_values[idx];
    }
    return MPC_OK;
}

int wsc_config_set(uint8_t id, int32_t val)
{
    int idx = find_index(id);
    if (idx < 0) {
        return MPC_ERR_BAD_PARAM;
    }
    const mpc_param_desc_t *pd = &mpc_param_table[idx];
    if (pd->access != MPC_ACC_RW) {
        return MPC_ERR_READONLY;
    }
    if (pd->type == MPC_PTYPE_F32) {
        float v, lo, hi;                         /* val to wzorzec bitowy float */
        memcpy(&v, &val, 4);
        memcpy(&lo, &pd->min, 4);
        memcpy(&hi, &pd->max, 4);
        if (v < lo || v > hi) {
            return MPC_ERR_OUT_OF_RANGE;
        }
    } else if (pd->type == MPC_PTYPE_U8 || pd->type == MPC_PTYPE_U16 ||
               pd->type == MPC_PTYPE_U32) {
        /* Typy bez znaku porownywane bez znaku: granice u32 powyzej
         * INT32_MAX (CAL_DATE: 4294967295) trafiaja do pola int32_t jako
         * wartosci ujemne i porownanie ze znakiem odrzucaloby kazdy zapis.
         * Poprawka jak w CanGeigerProbe (ADR 0006). */
        const uint32_t u = (uint32_t)val;
        if (u < (uint32_t)pd->min || u > (uint32_t)pd->max) {
            return MPC_ERR_OUT_OF_RANGE;
        }
    } else if (val < pd->min || val > pd->max) {
        return MPC_ERR_OUT_OF_RANGE;
    }
    s_values[idx] = val;
    return MPC_OK;
}

int wsc_config_get_f32(uint8_t id, float *out)
{
    int idx = find_index(id);
    if (idx < 0) {
        return MPC_ERR_BAD_PARAM;
    }
    if (out != 0) {
        memcpy(out, &s_values[idx], 4);
    }
    return MPC_OK;
}

int wsc_config_save(void)
{
    return wsc_nvm_store(s_values, MPC_PARAM_COUNT);
}

/* --------------------------------------------------------------------------- */
/* Domyslny backend NVM = RAM (no-op). Aby uzyc Flash/FRAM, zdefiniuj te        */
/* funkcje w osobnym pliku (silny symbol) — np. wsc_nvm_flash.c.                */
/* --------------------------------------------------------------------------- */
__attribute__((weak)) int wsc_nvm_load(int32_t *vals, uint32_t n)
{
    (void)vals;
    (void)n;
    return -1;          /* brak trwalego zrodla -> uzyj wartosci domyslnych */
}

__attribute__((weak)) int wsc_nvm_store(const int32_t *vals, uint32_t n)
{
    (void)vals;
    (void)n;
    return 0;           /* RAM: "zapis" udany (ulotny) */
}
