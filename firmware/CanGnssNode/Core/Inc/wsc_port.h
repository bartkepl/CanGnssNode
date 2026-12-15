/**
 * @file    wsc_port.h
 * @brief   Konfiguracja wspolnych modulow firmware (CanBusCommon/firmware)
 *          dla plytki CanGnssNode (STM32L432KC, bootloader 16 KB).
 *
 *  Wzor: common/platforms/st/stm32l4/firmware/wsc_port.h.template
 *  (ADR 0011, 0012 CanBusCommon).
 *  Wartosci jak w lokalnych kopiach wsc_* do build 3 (ADR 0005 wezla).
 */
#ifndef WSC_PORT_H
#define WSC_PORT_H

/* --- Pamiec nieulotna parametrow (wsc_nvm_flash.c) ----------------------- */
/* Ostatnia strona 2 KB Flash; STM32L432KCUX_FLASH.ld konczy FLASH przed nia
 * (ORIGIN 0x08004000, LENGTH 0x3B800). */
#define WSC_NVM_ADDR          0x0803F800u
#define WSC_NVM_PAGE          127u

/* --- Autotest (wsc_selftest.c) -------------------------------------------- */
#define WSC_APP_BASE          0x08004000u
#define WSC_APP_END           WSC_NVM_ADDR
/* POST porownuje CRC32 obrazu z metadanymi zapisanymi przez wspolny
 * bootloader przy VERIFY (common/platforms/st/stm32l4/bootloader). */
#define WSC_SELFTEST_BL_META  1
#define WSC_BL_META_ADDR      0x08003800u
/* SRAM2 testowana destrukcyjnie w calosci (POST i SELF_TEST, nie test
 * okresowy); linker jej nie uzywa. Slowo zadania bootloadera (0x10000000)
 * zapisuje ENTER_BOOTLOADER tuz przed resetem. */
#define WSC_SRAM2_BASE        0x10000000u
#define WSC_SRAM2_BYTES       (16u * 1024u)

/* --- Transport CAN (wsc_can.c) -------------------------------------------- */
#define WSC_CAN_RX_DEPTH      16u
#define WSC_CAN_TX_DEPTH      16u

/* Tryb "sam na magistrali" (ADR 0013 CanBusCommon). Okres sondy ustawia
 * wsc_app.c z HEARTBEAT_PERIOD (wsc_can_set_probe_period). */
#define WSC_CAN_ALONE_ENABLE        1
#define WSC_CAN_ALONE_PROBE_MS      10000u
#define WSC_CAN_ALONE_PROBE_TMO_MS  3u

#endif /* WSC_PORT_H */
