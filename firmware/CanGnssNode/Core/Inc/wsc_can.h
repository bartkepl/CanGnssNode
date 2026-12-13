/**
 * @file    wsc_can.h
 * @brief   WeatherStationCan — warstwa transportu CAN (bxCAN, rozszerzone ID 29-bit).
 *
 * Nieblokujaca: odbior w przerwaniu RX FIFO0 -> bufor pierscieniowy,
 * nadawanie przez kolejke programowa oprozniana w wsc_can_poll().
 */
#ifndef WSC_CAN_H
#define WSC_CAN_H

#include "main.h"        /* CAN_HandleTypeDef, stm32l4xx_hal.h */
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t id;          /* rozszerzony identyfikator 29-bit */
    uint8_t  dlc;         /* 0..8 */
    uint8_t  data[8];
} wsc_frame_t;

/** Konfiguruje filtr (accept-all ext), startuje CAN i wlacza przerwanie RX. */
void wsc_can_init(CAN_HandleTypeDef *hcan);

/** Kolejkuje ramke do wyslania (true = zakolejkowano). */
bool wsc_can_send(uint32_t ext_id, const uint8_t *data, uint8_t len);

/** Pobiera jedna odebrana ramke (false = brak). */
/** Nadanie z oczekiwaniem na miejsce w kolejce. Uzywac dla odpowiedzi
 *  wieloramkowych: porzucony segment dociera do hosta jako luka w danych,
 *  a nie jako blad transmisji. */
bool wsc_can_send_wait(uint32_t ext_id, const uint8_t *data, uint8_t len,
                       uint32_t timeout_ms);

bool wsc_can_recv(wsc_frame_t *out);

/** Oproznia kolejke TX do wolnych skrzynek; wywolywac cyklicznie w petli glownej. */
void wsc_can_poll(void);

/** Diagnostyka: liczba odrzuconych ramek (przepelnienie buforow). */
/** Suma obu przyczyn odrzucenia — zgodnosc z dotychczasowymi wywolaniami. */
uint32_t wsc_can_dropped(void);

/** Liczniki rozdzielone wg przyczyny: TX wskazuje wezel nadajacy szybciej, niz
 *  magistrala przyjmuje; RX — wezel nienadazajacy z obsluga ruchu. */
uint32_t wsc_can_tx_dropped(void);
uint32_t wsc_can_rx_dropped(void);
uint32_t wsc_can_rx_count(void);
uint32_t wsc_can_tx_count(void);

/** Zerowanie licznikow (komenda CLEAR_COUNTERS). */
void wsc_can_clear_counters(void);

/** Sprawdza stan bus-off i w razie potrzeby restartuje CAN. Wolac okresowo. */
void wsc_can_health(void);

/** Liczba odzyskow z bus-off. */
uint32_t wsc_can_busoff_count(void);

/** true (jednorazowo) po wykonaniu odzysku — do wyslania EVENT BUS_RECOVERED. */
bool wsc_can_take_recovered(void);

#ifdef __cplusplus
}
#endif

#endif /* WSC_CAN_H */
