/**
 * @file    node_adc.h
 * @brief   Tory analogowe CanGnssNode: napiecie i prad zasilania, VDDA, temperatura MCU.
 *
 * ADC1 w sekwencji 4 kanalow (CubeMX): IN11 VIN_SENSE (PA6), IN12 I_SENS
 * (PA7), VREFINT, czujnik temperatury. Nadprobkowanie 16x z przesunieciem 2
 * daje wynik 14-bitowy (0..16380). Przeliczenia ratiometryczne wzgledem
 * VREFINT, stale kalibracyjne z pamieci systemowej (VREFINT_CAL, TS_CAL1/2).
 *
 * Konwersja jest zlecana nieblokujaco (DMA, tryb normalny) i odbierana
 * w node_adc_poll(). Wyniki w jednostkach rejestru wielkosci CanBusCommon:
 * SUPPLY_VOLTAGE mV, SUPPLY_CURRENT uA, VDDA mV, MCU_TEMP 0,01 degC.
 *
 * Kalibracja torow zasilania (ADR 0006): y = c1 * y_nom + c0, stosowana
 * tylko tutaj, zaraz po przeliczeniu nominalnym — telemetria, READ_AVG
 * i READ_SENSOR widza te sama wartosc. Przeliczenie nominalne bez obcinania
 * (posrednio w uV): krok ok. 2,2 mV i 2 uA. Okno 16 ostatnich wartosci
 * nominalnych sluzy komendzie CAL_POINT.
 */
#ifndef NODE_ADC_H
#define NODE_ADC_H

#include "main.h"
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool     valid;           /**< co najmniej jeden komplet pomiarow       */
    uint32_t vdda_mv;         /**< VDDA z VREFINT                           */
    int32_t  vin_mv;          /**< napiecie V_zas (za D7), po kalibracji     */
    int32_t  iin_ua;          /**< prad wejsciowy, po kalibracji             */
    int32_t  vin_nom_mv;      /**< napiecie nominalne (dzielnik 1M/100k)     */
    int32_t  iin_nom_ua;      /**< prad nominalny (INA186A4, G 200, 0,5 Ohm) */
    bool     iin_saturated;   /**< wyjscie INA186 przy gornej granicy ADC   */
    int32_t  temp_cdeg;       /**< temperatura MCU, 0,01 degC               */
    uint16_t raw[4];          /**< surowe wyniki 14-bit: VIN, I, VREF, TEMP */
} node_adc_t;

/** Kalibracja ADC, zalaczenie INA186 (EN_I_SENS). */
void node_adc_init(ADC_HandleTypeDef *hadc);

/** Zleca konwersje sekwencji, gdy poprzednia sie zakonczyla. */
void node_adc_start(void);

/** Odbiera zakonczona konwersje i przelicza wyniki. true = nowy komplet. */
bool node_adc_poll(void);

/** Ostatnie wyniki. */
const node_adc_t *node_adc_get(void);

/** Wczytuje wspolczynniki CAL_VIN_* i CAL_ISENS_* przez wsc_cal_coeffs
 *  (start, WRITE_PARAM, LOAD_DEFAULTS, punkt B CAL_POINT). */
void node_adc_reload_cal(void);

/** Tory z oknem kalibracyjnym. */
typedef enum { NODE_ADC_CH_VIN = 0, NODE_ADC_CH_IIN = 1 } node_adc_ch_t;

/** Wynik okna kalibracyjnego. */
typedef enum {
    NODE_ADC_WIN_OK = 0,
    NODE_ADC_WIN_NOT_FULL,     /**< mniej niz NODE_ADC_WIN_LEN pomiarow       */
    NODE_ADC_WIN_CLAMPED,      /**< w oknie pomiar nasycony (tor pradu)       */
} node_adc_win_t;

#define NODE_ADC_WIN_LEN 16u

/** Srednia nominalna (bez korekcji) i rozrzut max - min z okna. */
node_adc_win_t node_adc_window(node_adc_ch_t ch, int32_t *avg, uint32_t *spread);

#ifdef __cplusplus
}
#endif

#endif /* NODE_ADC_H */
