/**
 * @file    node_app.c
 * @brief   Aplikacja CanGnssNode, obraz etapu E1 — patrz node_app.h.
 */
#include "node_app.h"
#include "protocol_gen.h"
#include "wsc_can.h"
#include "wsc_clock.h"
#include "wsc_mcp79410.h"
#include "node_adc.h"
#include "gnss_port.h"
#include <string.h>

extern ADC_HandleTypeDef  hadc1;
extern CAN_HandleTypeDef  hcan1;
extern I2C_HandleTypeDef  hi2c1;
extern UART_HandleTypeDef huart2;
extern TIM_HandleTypeDef  htim2;

/* Zdolnosci obrazu E1 — tylko to, co zaimplementowane (CONFORMANCE.md). */
#define E1_CAPABILITIES  (MPC_CAP_TELEMETRY | MPC_CAP_RTC | MPC_CAP_BOOTLOADER | \
                          MPC_CAP_COUNTERS | MPC_CAP_GNSS)

#define ADC_PERIOD_MS        500u
#define GNSS_GRACE_MS        3000u     /* brak NMEA dluzej -> SENSOR_FAULT */
#define FIX_STALE_MS         3000u
#define STREAM_TX_TIMEOUT_MS 50u
#define RESET_DELAY_MS       60u
#define BL_DELAY_MS          200u

#define FXOS_ADDR8           (0x1Fu << 1)
#define FXOS_REG_WHO_AM_I    0x0Du
#define FXOS_WHO_AM_I        0xC7u

/* Metadane bootloadera (common/bootloader/bl.h) — do testu CRC obrazu. */
#define BL_META_ADDR         0x08003800u
#define BL_META_MAGIC        0x314D4C42u
#define APP_BASE             0x08004000u
#define APP_MAX              0x3B800u
#define BL_BOOT_REQ_ADDR     0x10000000u
#define BL_BOOT_REQ_MAGIC    0xB00710ADu
#define SRAM2_BASE_ADDR      0x10000000u
#define SRAM2_WORDS          (16384u / 4u)

/* Indeksy czujnikow wg mpc_sensor_ids (bitmapy PRESENT/FAULT w GET_STATUS). */
enum { SI_GNSS = 0, SI_FXOS, SI_ORIENT, SI_SUPPLY, SI_MCU };

typedef enum { SS_NONE = 0, SS_PRESENT, SS_FAULT } sensor_state_t;

static uint8_t   s_node;
static uint16_t  s_tlm_period;
static uint16_t  s_hb_period;
static uint8_t   s_seq[MPC_CHANNEL_COUNT];

static uint8_t   s_reset_cause;
static uint8_t   s_post_mask;
static bool      s_rtc_ok;
static bool      s_i2c_ok;
static uint32_t  s_i2c_err;
static sensor_state_t s_sensor[MPC_SENSOR_COUNT];

static bool      s_reset_pending;
static uint32_t  s_reset_at;
static uint32_t  s_reset_delay;

static uint32_t  s_t_adc;
static uint32_t  s_t_tlm;
static uint32_t  s_t_hb;

/* --------------------------------------------------------------------------- */
static void put_u16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static uint8_t sat8(uint32_t v) { return (v > 255u) ? 255u : (uint8_t)v; }
static uint16_t sat16(uint32_t v) { return (v > 65535u) ? 65535u : (uint16_t)v; }

static int32_t param_default(uint8_t id, int32_t fallback)
{
    for (uint32_t i = 0; i < MPC_PARAM_COUNT; ++i) {
        if (mpc_param_table[i].id == id) { return mpc_param_table[i].def; }
    }
    return fallback;
}

/* --------------------------------------------------------------------------- */
static void send_event(uint8_t src, uint8_t code, const uint8_t *data, uint8_t len)
{
    (void)wsc_can_send(MPC_ID_PACK(MPC_FUNC_EVENT, s_node, src, code), data, len);
}

static void send_response(uint8_t op, uint8_t arg, uint8_t status, const uint8_t *data, uint8_t len)
{
    uint8_t d[8];
    if (len > MPC_RESPONSE_MAX_DATA) { len = MPC_RESPONSE_MAX_DATA; }
    d[0] = status;
    if (data != NULL && len > 0u) { memcpy(&d[1], data, len); }
    (void)wsc_can_send(MPC_ID_PACK(MPC_FUNC_RESPONSE, s_node, op, arg), d, (uint8_t)(1u + len));
}

/* Transfer bez struktury rekordowej: segmenty wypelniane do 7 B. */
static void send_stream_blob(uint8_t op, uint8_t arg, const uint8_t *buf, uint8_t len)
{
    uint8_t idx = 0u;
    uint8_t off = 0u;
    do {
        uint8_t n = (uint8_t)(len - off);
        if (n > MPC_STREAM_MAX_PAYLOAD) { n = MPC_STREAM_MAX_PAYLOAD; }
        const bool last = (uint8_t)(off + n) >= len;
        uint8_t d[8];
        d[0] = (uint8_t)((idx & MPC_STREAM_IMASK) | (last ? MPC_STREAM_LAST : 0u));
        memcpy(&d[1], &buf[off], n);
        (void)wsc_can_send_wait(MPC_ID_PACK(MPC_FUNC_STREAM, s_node, op, arg), d,
                                (uint8_t)(1u + n), STREAM_TX_TIMEOUT_MS);
        off = (uint8_t)(off + n);
        idx++;
    } while (off < len);
}

/* --------------------------------------------------------------------------- */
static uint8_t read_reset_cause(void)
{
    const uint32_t csr = RCC->CSR;
    uint8_t c = 0u;
    if (csr & RCC_CSR_LPWRRSTF) { c |= MPC_EVT_BOOT_RESET_CAUSE_LPWR; }
    if (csr & RCC_CSR_WWDGRSTF) { c |= MPC_EVT_BOOT_RESET_CAUSE_WWDG; }
    if (csr & RCC_CSR_IWDGRSTF) { c |= MPC_EVT_BOOT_RESET_CAUSE_IWDG; }
    if (csr & RCC_CSR_SFTRSTF)  { c |= MPC_EVT_BOOT_RESET_CAUSE_SOFT; }
    if (csr & RCC_CSR_BORRSTF)  { c |= MPC_EVT_BOOT_RESET_CAUSE_BOR_POR; }
    if (csr & RCC_CSR_PINRSTF)  { c |= MPC_EVT_BOOT_RESET_CAUSE_PIN; }
    if (csr & RCC_CSR_OBLRSTF)  { c |= MPC_EVT_BOOT_RESET_CAUSE_OBL; }
    RCC->CSR |= RCC_CSR_RMVF;   /* bootloader flag nie kasuje — robi to aplikacja */
    return c;
}

/* Test marszowy SRAM2 (March C-). SRAM2 nie przechowuje danych aplikacji;
 * magic bootloadera zostal juz skonsumowany przez BL. */
static bool post_ram(void)
{
    volatile uint32_t *m = (volatile uint32_t *)SRAM2_BASE_ADDR;
    uint32_t i;
    for (i = 0; i < SRAM2_WORDS; ++i) { m[i] = 0u; }
    for (i = 0; i < SRAM2_WORDS; ++i) { if (m[i] != 0u) { return false; } m[i] = 0xFFFFFFFFu; }
    for (i = 0; i < SRAM2_WORDS; ++i) { if (m[i] != 0xFFFFFFFFu) { return false; } m[i] = 0u; }
    for (i = SRAM2_WORDS; i-- > 0u;) { if (m[i] != 0u) { return false; } m[i] = 0xFFFFFFFFu; }
    for (i = SRAM2_WORDS; i-- > 0u;) { if (m[i] != 0xFFFFFFFFu) { return false; } m[i] = 0u; }
    for (i = 0; i < SRAM2_WORDS; ++i) { if (m[i] != 0u) { return false; } }
    return true;
}

/* CRC32 (zlib) obrazu wzgledem metadanych bootloadera, sprzetowa jednostka CRC.
 * Brak metadanych (obraz wgrany z pominieciem bootloadera) -> test pominiety. */
static bool post_flash(void)
{
    const uint32_t *meta = (const uint32_t *)BL_META_ADDR;
    const uint32_t len = meta[1];
    if (meta[0] != BL_META_MAGIC || len == 0u || len > APP_MAX) {
        return true;
    }
    __HAL_RCC_CRC_CLK_ENABLE();
    CRC->POL  = 0x04C11DB7u;
    CRC->INIT = 0xFFFFFFFFu;
    CRC->CR   = CRC_CR_REV_OUT | CRC_CR_REV_IN_0 | CRC_CR_RESET;   /* odwrocenie bajtow i wyniku */
    const uint8_t *p = (const uint8_t *)APP_BASE;
    for (uint32_t i = 0; i < len; ++i) {
        *(volatile uint8_t *)&CRC->DR = p[i];
    }
    const uint32_t crc = CRC->DR ^ 0xFFFFFFFFu;
    __HAL_RCC_CRC_CLK_DISABLE();
    return crc == meta[2];
}

/* --------------------------------------------------------------------------- */
static bool fxos_probe(void)
{
    /* Zasilenie IMU (Q5/Q6), odczyt WHO_AM_I, wylaczenie. Pozostawienie IMU
     * bez zasilania pozwala zmierzyc zasilanie wsteczne z linii I2C (E1). */
    HAL_GPIO_WritePin(IMU_EN_GPIO_Port, IMU_EN_Pin, GPIO_PIN_SET);
    HAL_Delay(5u);
    uint8_t who = 0u;
    const HAL_StatusTypeDef st = HAL_I2C_Mem_Read(&hi2c1, FXOS_ADDR8, FXOS_REG_WHO_AM_I,
                                                  I2C_MEMADD_SIZE_8BIT, &who, 1u, 20u);
    HAL_GPIO_WritePin(IMU_EN_GPIO_Port, IMU_EN_Pin, GPIO_PIN_RESET);
    return (st == HAL_OK) && (who == FXOS_WHO_AM_I);
}

static void set_sensor(uint8_t idx, sensor_state_t st)
{
    const sensor_state_t old = s_sensor[idx];
    if (old == st) { return; }
    s_sensor[idx] = st;
    if (st == SS_FAULT) {
        send_event(mpc_sensor_ids[idx], MPC_EVT_SENSOR_FAULT, NULL, 0u);
    } else if (st == SS_PRESENT && old == SS_FAULT) {
        send_event(mpc_sensor_ids[idx], MPC_EVT_SENSOR_BACK, NULL, 0u);
    }
}

static uint8_t sensors_delivering(void)
{
    uint8_t n = 0u;
    for (uint32_t i = 0; i < MPC_SENSOR_COUNT; ++i) {
        if (s_sensor[i] == SS_PRESENT) { n++; }
    }
    return n;
}

/* --------------------------------------------------------------------------- */
/* Wartosc kanalu w jednostkach rejestru wielkosci; false = kanal bez zrodla w E1. */
static bool channel_value(uint8_t qty, int32_t *value, uint8_t *flags)
{
    const node_adc_t *a = node_adc_get();
    bool seen;
    uint32_t age;
    const gnss_fix_t *f = gnss_port_last_fix(&seen, &age);
    const bool gnss_on = (s_sensor[SI_GNSS] != SS_NONE);
    const bool fresh = seen && (age < FIX_STALE_MS);
    bool valid;

    *flags = 0u;
    switch (qty) {
        case MPC_QTY_SUPPLY_VOLTAGE: *value = a->vin_mv;    valid = a->valid; break;
        case MPC_QTY_SUPPLY_CURRENT: *value = a->iin_ua;    valid = a->valid;
            if (a->iin_saturated) { *flags |= MPC_TLM_FLAG_RANGE_WARN; }
            break;
        case MPC_QTY_MCU_TEMP:       *value = a->temp_cdeg; valid = a->valid; break;
        case MPC_QTY_VDDA:           *value = (int32_t)a->vdda_mv; valid = a->valid; break;

        case MPC_QTY_LATITUDE:   if (!gnss_on) { return false; } *value = f->lat_e7;     valid = fresh && f->pos_valid; break;
        case MPC_QTY_LONGITUDE:  if (!gnss_on) { return false; } *value = f->lon_e7;     valid = fresh && f->pos_valid; break;
        case MPC_QTY_ALTITUDE:   if (!gnss_on) { return false; } *value = f->alt_msl_cm; valid = fresh && f->alt_valid; break;
        case MPC_QTY_SPEED:      if (!gnss_on) { return false; } *value = (int32_t)f->speed_cms;   valid = fresh && f->pos_valid; break;
        case MPC_QTY_COURSE:     if (!gnss_on) { return false; } *value = (int32_t)f->course_cdeg; valid = fresh && f->course_valid; break;
        case MPC_QTY_SATELLITES: if (!gnss_on) { return false; } *value = (int32_t)f->sats_used;   valid = fresh; break;
        case MPC_QTY_HDOP:       if (!gnss_on) { return false; } *value = (int32_t)f->hdop_c;      valid = fresh && f->hdop_c > 0u; break;
        case MPC_QTY_FIX_TYPE:   if (!gnss_on) { return false; } *value = (int32_t)f->fix_type;    valid = fresh; break;

        default: return false;   /* kanaly IMU: od etapu E5 */
    }
    if (valid) {
        *flags |= (uint8_t)(MPC_TLM_FLAG_VALID | (1u << MPC_TLM_SRC_SHIFT));
    } else {
        *value = 0;
    }
    return true;
}

static void send_telemetry(void)
{
    for (uint32_t i = 0; i < MPC_CHANNEL_COUNT; ++i) {
        const uint8_t qty = mpc_channel_ids[i];
        int32_t v;
        uint8_t fl;
        if (!channel_value(qty, &v, &fl)) { continue; }
        uint8_t d[8];
        d[MPC_TLM_OFF_SEQ]   = s_seq[i]++;          /* licznik wg pozycji kanalu */
        d[MPC_TLM_OFF_FLAGS] = fl;
        put_u32(&d[MPC_TLM_OFF_VALUE], (uint32_t)v);
        put_u16(&d[MPC_TLM_OFF_QUAL], 0u);
        (void)wsc_can_send(MPC_ID_PACK(MPC_FUNC_TELEMETRY, s_node, qty, 0u), d, 8u);
    }
}

static void send_heartbeat(void)
{
    uint8_t d[MPC_EVT_HEARTBEAT_LEN];
    memset(d, 0, sizeof(d));
    put_u16(&d[MPC_EVT_HEARTBEAT_OFF_UPTIME_S], (uint16_t)(HAL_GetTick() / 1000u));
    d[MPC_EVT_HEARTBEAT_OFF_BUSOFF]   = sat8(wsc_can_busoff_count());
    d[MPC_EVT_HEARTBEAT_OFF_I2C_ERR]  = sat8(s_i2c_err);
    d[MPC_EVT_HEARTBEAT_OFF_CAN_DROP] = sat8(wsc_can_dropped());
    d[MPC_EVT_HEARTBEAT_OFF_SENSORS]  = sensors_delivering();
    d[MPC_EVT_HEARTBEAT_OFF_FLAGS]    = wsc_clock_lse_active() ? MPC_EVT_HEARTBEAT_FLAGS_LSE : 0u;
    send_event(MPC_EVTSRC_SYSTEM, MPC_EVT_HEARTBEAT, d, sizeof(d));
}

static void send_boot(void)
{
    uint8_t d[MPC_EVT_BOOT_LEN];
    memset(d, 0, sizeof(d));
    d[MPC_EVT_BOOT_OFF_RESET_CAUSE]   = s_reset_cause;
    d[MPC_EVT_BOOT_OFF_PROTO_VERSION] = MPC_PROTO_VERSION;
    d[MPC_EVT_BOOT_OFF_LAST_FAULT]    = 0u;   /* rejestr usterek w NVM: etap E2 */
    d[MPC_EVT_BOOT_OFF_FAULT_COUNT]   = 0u;
    d[MPC_EVT_BOOT_OFF_BOOT_COUNT]    = 0u;
    d[MPC_EVT_BOOT_OFF_POST_MASK]     = s_post_mask;
    send_event(MPC_EVTSRC_SYSTEM, MPC_EVT_BOOT, d, sizeof(d));
}

/* --------------------------------------------------------------------------- */
static void build_status(uint8_t st[MPC_STATUS_LEN])
{
    uint8_t sys = MPC_STATUS_SYS_CAN_OK | MPC_STATUS_SYS_CONFIG_OK;
    if (wsc_clock_lse_active())    { sys |= MPC_STATUS_SYS_LSE_ACTIVE; }
    if (s_rtc_ok)                  { sys |= MPC_STATUS_SYS_RTC_OK; }
    if (s_i2c_ok)                  { sys |= MPC_STATUS_SYS_I2C_OK; }
    if (node_adc_get()->valid)     { sys |= MPC_STATUS_SYS_ADC_OK; }
    if ((SCB->CPACR & (0xFu << 20)) == (0xFu << 20)) { sys |= MPC_STATUS_SYS_FPU_OK; }

    uint16_t present = 0u, fault = 0u;
    for (uint32_t i = 0; i < MPC_SENSOR_COUNT; ++i) {
        if (s_sensor[i] == SS_PRESENT) { present |= (uint16_t)(1u << i); }
        if (s_sensor[i] == SS_FAULT)   { fault   |= (uint16_t)(1u << i); }
    }
    if (present != 0u) { sys |= MPC_STATUS_SYS_SENSORS_OK; }

    uint8_t err = 0u;
    if (fault != 0u)                       { err |= MPC_STATUS_ERR_SENSOR_FAULT; }
    if (present == 0u)                     { err |= MPC_STATUS_ERR_NO_SENSORS; }
    if (s_reset_cause & (MPC_EVT_BOOT_RESET_CAUSE_IWDG | MPC_EVT_BOOT_RESET_CAUSE_WWDG)) {
        err |= MPC_STATUS_ERR_WDT_RESET;
    }
    if (wsc_can_busoff_count() != 0u)      { err |= MPC_STATUS_ERR_CAN_BUSOFF; }

    memset(st, 0, MPC_STATUS_LEN);
    st[MPC_STATUS_OFF_SYS] = sys;
    st[MPC_STATUS_OFF_ERR] = err;
    put_u16(&st[MPC_STATUS_OFF_PRESENT], present);
    put_u16(&st[MPC_STATUS_OFF_FAULT], fault);
    st[MPC_STATUS_OFF_NHEALTHY] = sensors_delivering();
}

static void cmd_get_info(uint8_t arg)
{
    uint8_t b[MPC_INFO_LEN];
    memset(b, 0, sizeof(b));                    /* jawne zerowanie (CONFORMANCE) */
    b[MPC_INFO_OFF_PROTO_VERSION] = MPC_PROTO_VERSION;
    b[MPC_INFO_OFF_FW_MAJOR]      = MPC_FW_VERSION_MAJOR;
    b[MPC_INFO_OFF_FW_MINOR]      = MPC_FW_VERSION_MINOR;
    b[MPC_INFO_OFF_NODE]          = s_node;
    b[MPC_INFO_OFF_HW_MAJOR]      = MPC_HW_VERSION_MAJOR;
    b[MPC_INFO_OFF_HW_MINOR]      = MPC_HW_VERSION_MINOR;
    put_u16(&b[MPC_INFO_OFF_BUILD_REVISION], MPC_BUILD_REVISION);
#ifdef DEBUG
    b[MPC_INFO_OFF_BUILD_FLAGS]   = MPC_INFO_FLAG_DEBUG;
#endif
    memcpy(&b[MPC_INFO_OFF_UID], (const void *)UID_BASE, 12u);
    put_u16(&b[MPC_INFO_OFF_DEVICE_TYPE], MPC_DEVICE_TYPE);
    b[MPC_INFO_OFF_PROFILE_VERSION] = MPC_PROFILE_VERSION;
    put_u32(&b[MPC_INFO_OFF_CAPABILITIES], E1_CAPABILITIES);
    send_stream_blob(MPC_REQ_GET_INFO, arg, b, sizeof(b));
}

static void cmd_get_counters(uint8_t arg)
{
    uint8_t b[MPC_COUNTERS_LEN];
    memset(b, 0, sizeof(b));
    put_u32(&b[MPC_COUNTERS_OFF_RX_FRAMES],  wsc_can_rx_count());
    put_u32(&b[MPC_COUNTERS_OFF_TX_FRAMES],  wsc_can_tx_count());
    put_u16(&b[MPC_COUNTERS_OFF_TX_DROPPED], sat16(wsc_can_tx_dropped()));
    put_u16(&b[MPC_COUNTERS_OFF_RX_DROPPED], sat16(wsc_can_rx_dropped()));
    put_u16(&b[MPC_COUNTERS_OFF_BUSOFF],     sat16(wsc_can_busoff_count()));
    put_u16(&b[MPC_COUNTERS_OFF_I2C_ERR],    sat16(s_i2c_err));
    send_stream_blob(MPC_REQ_GET_COUNTERS, arg, b, sizeof(b));
}

/* READ_FIX: 32 B wg device.yaml. */
static void cmd_read_fix(uint8_t arg)
{
    bool seen;
    uint32_t age;
    const gnss_fix_t *f = gnss_port_last_fix(&seen, &age);
    if (!seen) {
        send_response(MPC_REQ_READ_FIX, arg, MPC_ERR_NOT_READY, NULL, 0u);
        return;
    }
    uint8_t b[32];
    memset(b, 0, sizeof(b));
    put_u32(&b[0], f->unix_s);
    put_u16(&b[4], f->ms);
    put_u32(&b[6], (uint32_t)f->lat_e7);
    put_u32(&b[10], (uint32_t)f->lon_e7);
    put_u32(&b[14], (uint32_t)f->alt_ell_cm);
    put_u32(&b[18], (uint32_t)f->alt_msl_cm);
    put_u16(&b[22], f->speed_cms);
    put_u16(&b[24], f->course_cdeg);
    b[26] = f->sats_used;
    b[27] = f->fix_type;
    put_u16(&b[28], f->hdop_c);
    b[30] = sat8(age / 1000u);
    uint32_t us;
    uint16_t ms;
    const uint8_t q = gnss_port_time_now(&us, &ms);
    b[31] = (uint8_t)((f->pos_valid ? 0x01u : 0u) | ((q & GNSS_Q_PPS) ? 0x04u : 0u));
    send_stream_blob(MPC_REQ_READ_FIX, arg, b, sizeof(b));
}

static void cmd_get_sky(uint8_t arg)
{
    bool seen;
    uint32_t age;
    const gnss_fix_t *f = gnss_port_last_fix(&seen, &age);
    const gnss_sky_t *s = gnss_port_sky();
    uint8_t b[8];
    b[0] = s->in_view;
    b[1] = seen ? f->sats_used : 0u;
    b[2] = s->cn0_max;
    b[3] = s->cn0_avg;
    put_u16(&b[4], seen ? f->pdop_c : 0u);
    put_u16(&b[6], seen ? f->vdop_c : 0u);
    send_stream_blob(MPC_REQ_GET_SKY, arg, b, sizeof(b));
}

static void cmd_gnss_restart(const wsc_frame_t *f, uint8_t arg)
{
    static const char *const k_cmd[5] = { NULL, "PMTK101", "PMTK102", "PMTK103", "PMTK104" };
    if (f->dlc < 2u || f->data[0] != MPC_GUARD_GNSS_RESTART || f->data[1] < 1u || f->data[1] > 4u) {
        send_response(MPC_REQ_GNSS_RESTART, arg, MPC_ERR_BAD_PARAM, NULL, 0u);
        return;
    }
    const bool ok = gnss_port_send_pmtk(k_cmd[f->data[1]]);
    send_response(MPC_REQ_GNSS_RESTART, arg, ok ? MPC_OK : MPC_ERR_BUSY, NULL, 0u);
}

static void handle_request(const wsc_frame_t *f)
{
    const uint8_t node = (uint8_t)MPC_ID_NODE(f->id);
    const uint8_t op   = (uint8_t)MPC_ID_OBJ(f->id);
    const uint8_t arg  = (uint8_t)MPC_ID_ARG(f->id);
    if (node != s_node && node != MPC_NODE_BROADCAST) { return; }

    switch (op) {
        case MPC_REQ_PING:
            send_response(op, arg, MPC_OK, NULL, 0u);
            break;

        case MPC_REQ_GET_INFO:
            cmd_get_info(arg);
            break;

        case MPC_REQ_GET_STATUS: {
            uint8_t st[MPC_STATUS_LEN];
            build_status(st);
            send_response(op, arg, MPC_OK, st, MPC_STATUS_LEN);
            break;
        }

        case MPC_REQ_GET_CAPABILITIES: {
            uint8_t c[4];
            put_u32(c, E1_CAPABILITIES);
            send_response(op, arg, MPC_OK, c, 4u);
            break;
        }

        case MPC_REQ_READ_AVG: {
            bool listed = false;
            for (uint32_t i = 0; i < MPC_CHANNEL_COUNT; ++i) {
                if (mpc_channel_ids[i] == arg) { listed = true; break; }
            }
            if (!listed) { send_response(op, arg, MPC_ERR_BAD_PARAM, NULL, 0u); break; }
            int32_t v = 0;
            uint8_t fl = 0u;
            if (!channel_value(arg, &v, &fl)) { v = 0; fl = 0u; }   /* kanal bez danych: VALID = 0 */
            uint8_t d[MPC_READ_AVG_LEN];
            d[MPC_READ_AVG_OFF_FLAGS] = fl;
            put_u32(&d[MPC_READ_AVG_OFF_VALUE], (uint32_t)v);
            send_response(op, arg, MPC_OK, d, MPC_READ_AVG_LEN);
            break;
        }

        case MPC_REQ_GET_TIME: {
            uint8_t t[MPC_TIME_LEN];
            if (wsc_mcp79410_read_time(t)) { send_response(op, arg, MPC_OK, t, MPC_TIME_LEN); }
            else { s_i2c_err++; send_response(op, arg, MPC_ERR_SENSOR_ABSENT, NULL, 0u); }
            break;
        }

        case MPC_REQ_SET_TIME:
            if (f->dlc < MPC_TIME_LEN) { send_response(op, arg, MPC_ERR_BAD_PARAM, NULL, 0u); break; }
            if (wsc_mcp79410_write_time(f->data)) { send_response(op, arg, MPC_OK, NULL, 0u); }
            else { s_i2c_err++; send_response(op, arg, MPC_ERR_SENSOR_ABSENT, NULL, 0u); }
            break;

        case MPC_REQ_RESET:
            if (f->dlc < 1u || f->data[0] != MPC_GUARD_RESET) {
                send_response(op, arg, MPC_ERR_BAD_PARAM, NULL, 0u);
                break;
            }
            send_response(op, arg, MPC_OK, NULL, 0u);
            s_reset_pending = true;
            s_reset_at = HAL_GetTick();
            s_reset_delay = RESET_DELAY_MS;
            break;

        case MPC_REQ_ENTER_BOOTLOADER:
            if (f->dlc < 1u || f->data[0] != MPC_GUARD_ENTER_BOOTLOADER) {
                send_response(op, arg, MPC_ERR_BAD_PARAM, NULL, 0u);
                break;
            }
            send_response(op, arg, MPC_OK, NULL, 0u);
            *(volatile uint32_t *)BL_BOOT_REQ_ADDR = BL_BOOT_REQ_MAGIC;   /* czytany przez BL po resecie */
            s_reset_pending = true;
            s_reset_at = HAL_GetTick();
            s_reset_delay = BL_DELAY_MS;
            break;

        case MPC_REQ_GET_COUNTERS:
            cmd_get_counters(arg);
            break;

        case MPC_REQ_CLEAR_COUNTERS:
            wsc_can_clear_counters();
            s_i2c_err = 0u;
            send_response(op, arg, MPC_OK, NULL, 0u);
            break;

        case MPC_REQ_SET_TIME_SYNC:
            /* Rozgloszenie bez odpowiedzi (CONFORMANCE). Odbior synchronizacji
             * nie jest zdolnoscia tego obrazu (TIME_SYNC nie zgloszone). */
            break;

        case MPC_REQ_READ_FIX:      cmd_read_fix(arg); break;
        case MPC_REQ_GET_SKY:       cmd_get_sky(arg); break;
        case MPC_REQ_GNSS_RESTART:  cmd_gnss_restart(f, arg); break;

        case MPC_REQ_GET_GNSS_TIME: {
            uint32_t us;
            uint16_t ms;
            const uint8_t q = gnss_port_time_now(&us, &ms);
            uint8_t d[7];
            put_u32(&d[0], us);
            put_u16(&d[4], ms);
            d[6] = q;
            send_response(op, arg, MPC_OK, d, 7u);
            break;
        }

        default:
            send_response(op, arg, MPC_ERR_UNKNOWN_CMD, NULL, 0u);
            break;
    }
}

/* --------------------------------------------------------------------------- */
void node_app_init(void)
{
    s_reset_cause = read_reset_cause();

    s_node       = MPC_NODE_DEFAULT;
    s_tlm_period = (uint16_t)param_default(MPC_PARAM_TELEMETRY_PERIOD, 2000);
    s_hb_period  = (uint16_t)param_default(MPC_PARAM_HEARTBEAT_PERIOD, 10000);

    /* Magistrala: ATA6561 w trybie normalnym, terminacja wg CAN_TERMINATION. */
    HAL_GPIO_WritePin(CAN_STBY_GPIO_Port, CAN_STBY_Pin, GPIO_PIN_RESET);
    HAL_GPIO_WritePin(CAN_R_CTRL_GPIO_Port, CAN_R_CTRL_Pin,
                      param_default(MPC_PARAM_CAN_TERMINATION, 1) ? GPIO_PIN_SET : GPIO_PIN_RESET);

    /* POST: maska usterek, zero = komplet zaliczony. */
    s_post_mask = 0u;
    if (!post_ram())   { s_post_mask |= MPC_EVT_BOOT_POST_MASK_RAM; }
    if (!post_flash()) { s_post_mask |= MPC_EVT_BOOT_POST_MASK_FLASH; }

    /* RTC z wyjsciem 32,768 kHz na MFP, potem LSE (bypass) i autotrim MSI. */
    s_rtc_ok = wsc_mcp79410_init(&hi2c1);
    s_i2c_ok = s_rtc_ok;
    if (!s_rtc_ok) { s_i2c_err++; }
    (void)wsc_clock_lse_trim(1000u);

    memset(s_sensor, 0, sizeof(s_sensor));
    s_sensor[SI_FXOS] = fxos_probe() ? SS_PRESENT : SS_NONE;

    node_adc_init(&hadc1);
    gnss_port_init(&huart2, &htim2);
    wsc_can_init(&hcan1);

    send_boot();
    if (s_sensor[SI_FXOS] == SS_NONE) {
        set_sensor(SI_FXOS, SS_FAULT);     /* zadeklarowany w device.yaml, nie odpowiada */
    }

    const uint32_t now = HAL_GetTick();
    s_t_adc = now;
    s_t_tlm = now;
    s_t_hb  = now;
    node_adc_start();
}

void node_app_poll(void)
{
    const uint32_t now = HAL_GetTick();

    wsc_frame_t f;
    while (wsc_can_recv(&f)) {
        if (MPC_ID_FUNC(f.id) == MPC_FUNC_REQUEST) { handle_request(&f); }
    }

    gnss_port_poll();

    if (node_adc_poll()) {
        set_sensor(SI_SUPPLY, SS_PRESENT);
        set_sensor(SI_MCU, SS_PRESENT);
    }
    if ((uint32_t)(now - s_t_adc) >= ADC_PERIOD_MS) {
        s_t_adc = now;
        node_adc_start();
    }

    /* GNSS: obecny, gdy plyna poprawne linie NMEA; po okresie startowym brak = awaria. */
    const uint32_t since = gnss_port_ms_since_line();
    if (since < GNSS_GRACE_MS) {
        set_sensor(SI_GNSS, SS_PRESENT);
    } else if (now >= GNSS_GRACE_MS) {
        set_sensor(SI_GNSS, SS_FAULT);
    }

    if ((uint32_t)(now - s_t_tlm) >= s_tlm_period) {
        s_t_tlm = now;
        send_telemetry();
    }
    if ((uint32_t)(now - s_t_hb) >= s_hb_period) {
        s_t_hb = now;
        send_heartbeat();
    }

    wsc_can_health();
    if (wsc_can_take_recovered()) {
        send_event(MPC_EVTSRC_SYSTEM, MPC_EVT_BUS_RECOVERED, NULL, 0u);
    }
    wsc_can_poll();

    if (s_reset_pending && (uint32_t)(now - s_reset_at) >= s_reset_delay) {
        wsc_can_poll();
        NVIC_SystemReset();
    }
}
