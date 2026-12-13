/**
 * @file    wsc_can.c
 * @brief   Warstwa transportu CAN — patrz wsc_can.h.
 *
 * Zrodlo: MPCC firmware (351806e), modul bazy wsc_. Zmiany w CanGnssNode:
 * bez watchdoga (E1), TX_FRAMES przy TXOK (ADR 0008 pkt 4).
 *
 * Bufory SPSC (single-producer/single-consumer):
 *   - RX: producent = ISR (HAL_CAN_RxFifo0MsgPendingCallback), konsument = petla glowna.
 *   - TX: producent/konsument = petla glowna (kolejka oprozniana w wsc_can_poll()).
 */
#include "wsc_can.h"
/* E1: bez watchdoga; w E2 wraca wsc_watchdog_refresh() */
#include <string.h>

#define WSC_RX_DEPTH 16u           /* potega dwojki */
#define WSC_TX_DEPTH 16u
#define WSC_RX_MASK  (WSC_RX_DEPTH - 1u)
#define WSC_TX_MASK  (WSC_TX_DEPTH - 1u)

static CAN_HandleTypeDef *s_hcan;

static wsc_frame_t      s_rx[WSC_RX_DEPTH];
static volatile uint16_t s_rx_head;   /* zapis: ISR  */
static volatile uint16_t s_rx_tail;   /* zapis: main */

static wsc_frame_t      s_tx[WSC_TX_DEPTH];
static uint16_t          s_tx_head;
static uint16_t          s_tx_tail;

static volatile uint32_t s_tx_dropped;   /* kolejka nadawcza pelna          */
static volatile uint32_t s_rx_dropped;   /* bufor odbiorczy pelny           */
static volatile uint32_t s_rx_frames;    /* ramki odebrane (zapis: ISR)     */
static volatile uint32_t s_tx_frames;    /* ramki nadane (TXOK=1), ADR 0008 */
static uint32_t          s_busoff;
static bool              s_recovered;

/* --------------------------------------------------------------------------- */
void wsc_can_init(CAN_HandleTypeDef *hcan)
{
    s_hcan = hcan;
    s_rx_head = s_rx_tail = 0;
    s_tx_head = s_tx_tail = 0;
    s_tx_dropped = 0;
    s_rx_dropped = 0;
    s_rx_frames = 0;
    s_tx_frames = 0;
    s_busoff = 0;
    s_recovered = false;

    /* Filtr: przyjmij wszystko (maska = 0), kierunek na FIFO0. */
    CAN_FilterTypeDef f;
    f.FilterBank           = 0;
    f.FilterMode           = CAN_FILTERMODE_IDMASK;
    f.FilterScale          = CAN_FILTERSCALE_32BIT;
    f.FilterIdHigh         = 0x0000;
    f.FilterIdLow          = 0x0000;
    f.FilterMaskIdHigh     = 0x0000;
    f.FilterMaskIdLow      = 0x0000;
    f.FilterFIFOAssignment = CAN_RX_FIFO0;
    f.FilterActivation     = ENABLE;
    f.SlaveStartFilterBank = 14;
    (void)HAL_CAN_ConfigFilter(hcan, &f);

    (void)HAL_CAN_Start(hcan);
    (void)HAL_CAN_ActivateNotification(hcan, CAN_IT_RX_FIFO0_MSG_PENDING | CAN_IT_TX_MAILBOX_EMPTY);
}

/* --------------------------------------------------------------------------- */
bool wsc_can_send_wait(uint32_t ext_id, const uint8_t *data, uint8_t len,
                       uint32_t timeout_ms)
{
    /* Odpowiedz wieloramkowa potrafi miec kilkadziesiat segmentow, a kolejkowane
     * sa szybciej, niz magistrala zdazy je wyslac. Przy przepelnionej kolejce
     * wsc_can_send() porzuca nadmiar po cichu — odbiorca dostaje wtedy transfer
     * z luka, ktory wyglada jak dane, a nie jak blad transmisji.
     *
     * Dlatego nadawca odpowiedzi czeka na miejsce, oprozniajac kolejke w tym
     * czasie. Petla glowna i tak nie ma w tym momencie nic innego do zrobienia. */
    uint32_t t0 = HAL_GetTick();
    for (;;) {
        uint16_t next = (uint16_t)((s_tx_head + 1u) & WSC_TX_MASK);
        if (next != s_tx_tail) {
            break;                       /* jest miejsce */
        }
        if ((HAL_GetTick() - t0) >= timeout_ms) {
            s_tx_dropped++;              /* magistrala nie odbiera - porzuc */
            return false;
        }
        wsc_can_poll();
        /* E1: brak IWDG */
    }
    return wsc_can_send(ext_id, data, len);
}

bool wsc_can_send(uint32_t ext_id, const uint8_t *data, uint8_t len)
{
    if (len > 8u) {
        len = 8u;
    }
    uint16_t next = (uint16_t)((s_tx_head + 1u) & WSC_TX_MASK);
    if (next == s_tx_tail) {           /* kolejka pelna */
        s_tx_dropped++;
        return false;
    }
    wsc_frame_t *slot = &s_tx[s_tx_head];
    slot->id  = ext_id;
    slot->dlc = len;
    if (data != NULL && len > 0u) {
        memcpy(slot->data, data, len);
    }
    s_tx_head = next;

    wsc_can_poll();                    /* sprobuj wyslac od razu */
    return true;
}

/* --------------------------------------------------------------------------- */
bool wsc_can_recv(wsc_frame_t *out)
{
    if (s_rx_head == s_rx_tail) {
        return false;                  /* pusto */
    }
    *out = s_rx[s_rx_tail];
    s_rx_tail = (uint16_t)((s_rx_tail + 1u) & WSC_RX_MASK);
    return true;
}

/* --------------------------------------------------------------------------- */
void wsc_can_poll(void)
{
    if (s_hcan == NULL) {
        return;
    }
    while (s_tx_head != s_tx_tail &&
           HAL_CAN_GetTxMailboxesFreeLevel(s_hcan) > 0u) {
        wsc_frame_t *slot = &s_tx[s_tx_tail];
        CAN_TxHeaderTypeDef th;
        th.StdId              = 0;
        th.ExtId              = slot->id;
        th.IDE                = CAN_ID_EXT;
        th.RTR                = CAN_RTR_DATA;
        th.DLC                = slot->dlc;
        th.TransmitGlobalTime = DISABLE;

        uint32_t mailbox;
        if (HAL_CAN_AddTxMessage(s_hcan, &th, slot->data, &mailbox) != HAL_OK) {
            break;                     /* sprobuj ponownie przy nastepnym poll */
        }
        s_tx_tail = (uint16_t)((s_tx_tail + 1u) & WSC_TX_MASK);
    }
}

/* --------------------------------------------------------------------------- */
uint32_t wsc_can_dropped(void)
{
    /* Suma obu przyczyn — zachowana dla zgodnosci z dotychczasowymi wywolaniami
     * (m.in. pole can_drop zdarzenia HEARTBEAT). */
    return s_tx_dropped + s_rx_dropped;
}

uint32_t wsc_can_tx_dropped(void) { return s_tx_dropped; }
uint32_t wsc_can_rx_dropped(void) { return s_rx_dropped; }
uint32_t wsc_can_rx_count(void)   { return s_rx_frames; }
uint32_t wsc_can_tx_count(void)   { return s_tx_frames; }

void wsc_can_clear_counters(void)
{
    s_tx_dropped = 0;
    s_rx_dropped = 0;
    s_rx_frames = 0;
    s_tx_frames = 0;
    s_busoff = 0;
}

void wsc_can_health(void)
{
    if (s_hcan == NULL) {
        return;
    }
    if (s_hcan->Instance->ESR & CAN_ESR_BOFF) {
        /* bus-off (TEC>255): wymus restart (ABOM wylaczone w MX_CAN1_Init) */
        (void)HAL_CAN_Stop(s_hcan);
        (void)HAL_CAN_Start(s_hcan);
        (void)HAL_CAN_ActivateNotification(s_hcan, CAN_IT_RX_FIFO0_MSG_PENDING | CAN_IT_TX_MAILBOX_EMPTY);
        s_busoff++;
        s_recovered = true;
    }
}

uint32_t wsc_can_busoff_count(void)
{
    return s_busoff;
}

bool wsc_can_take_recovered(void)
{
    if (!s_recovered) {
        return false;
    }
    s_recovered = false;
    return true;
}

/* --------------------------------------------------------------------------- */
/* Callback HAL — wywolywany z CAN1_RX0_IRQHandler -> HAL_CAN_IRQHandler.       */
void HAL_CAN_RxFifo0MsgPendingCallback(CAN_HandleTypeDef *hcan)
{
    CAN_RxHeaderTypeDef rh;
    uint8_t d[8];

    while (HAL_CAN_GetRxFifoFillLevel(hcan, CAN_RX_FIFO0) > 0u) {
        if (HAL_CAN_GetRxMessage(hcan, CAN_RX_FIFO0, &rh, d) != HAL_OK) {
            break;
        }
        if (rh.IDE != CAN_ID_EXT) {
            continue;                  /* protokol uzywa wylacznie ramek rozszerzonych */
        }
        uint16_t next = (uint16_t)((s_rx_head + 1u) & WSC_RX_MASK);
        if (next == s_rx_tail) {
            s_rx_dropped++;            /* bufor RX pelny — petla glowna nie nadaza */
            continue;
        }
        wsc_frame_t *slot = &s_rx[s_rx_head];
        slot->id  = rh.ExtId;
        slot->dlc = (uint8_t)rh.DLC;
        memcpy(slot->data, d, 8);
        s_rx_head = next;
        s_rx_frames++;
    }
}

/* --------------------------------------------------------------------------- */
/* TX_FRAMES liczone przy zakonczeniu nadania z TXOK = 1, a nie przy zleceniu: */
/* z automatyczna retransmisja (ADR 0008 CanBusCommon, pkt 4) zlecenie nie     */
/* oznacza nadania. HAL wywoluje *CompleteCallback tylko dla TXOK = 1.        */
void HAL_CAN_TxMailbox0CompleteCallback(CAN_HandleTypeDef *hcan) { (void)hcan; s_tx_frames++; }
void HAL_CAN_TxMailbox1CompleteCallback(CAN_HandleTypeDef *hcan) { (void)hcan; s_tx_frames++; }
void HAL_CAN_TxMailbox2CompleteCallback(CAN_HandleTypeDef *hcan) { (void)hcan; s_tx_frames++; }
