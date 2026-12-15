/**
 * @file    wsc_app.c
 * @brief   Warstwa aplikacji CanGnssNode, etap E2 — patrz wsc_app.h.
 *
 * Pochodzenie: uklad i obsluga komend wg MPSWP wsc_app.c @ 8a686e9
 * (ADR 0005). Odstepstwa od MPSWP wynikajace z CanBusCommon i z tego wezla:
 *   - CAPABILITIES zglasza tylko zdolnosci zaimplementowane w obrazie
 *     (APP_CAPABILITIES), nie pelny zestaw z device.yaml,
 *   - parametry funkcji przyszlych etapow sa niewidoczne (param_exposed):
 *     LIST_PARAMS ich nie wymienia, READ/WRITE_PARAM zwraca ERR_BAD_PARAM,
 *   - LOAD_DEFAULTS stosuje od razu wszystkie parametry dzialajace w biegu
 *     (MPSWP zostawial do restartu m.in. adres i terminacje),
 *   - SET_TIME_SYNC wg reguly odbiorcy rewizji 2.1 (wsc_timesync),
 *   - SET_TIME sprawdza zakres pol,
 *   - odpowiedzi STREAM powtarzaja ARG zadania,
 *   - CAL_POINT 0x23: kalibracja torow MCU liczona w wezle (rewizja 2.2,
 *     silnik wsc_cal, porty w node_cal; metrologia ADR 0006, migracja ADR 0007),
 *   - konfiguracja z NVM sprawdzana zakresami po odczycie (ADR 0007),
 *   - diagnostyka i konfiguracja odbiornika GNSS: GET_GNSS_DIAG, GET_SATS,
 *     GET_GNSS_INFO, parametry GNSS_* (gnss_cfg, gnss_diag; ADR 0008).
 *   - tryb "sam na magistrali" (ADR 0013 CanBusCommon): telemetria wstrzymana
 *     (SEQ rosnie), sonda = HEARTBEAT co HEARTBEAT_PERIOD, HEARTBEAT po powrocie.
 *
 * Moduly wsc_* pochodza z common/platforms/st/stm32l4/firmware (ADR 0011, 0012 CanBusCommon), konfiguracja
 * plytki w wsc_port.h.
 */
#include "wsc_app.h"
#include "protocol_gen.h"
#include "wsc_can.h"
#include "wsc_sched.h"
#include "wsc_config.h"
#include "wsc_clock.h"
#include "wsc_mcp79410.h"
#include "wsc_watchdog.h"
#include "wsc_status.h"
#include "wsc_safety.h"
#include "wsc_selftest.h"
#include "node_adc.h"
#include "node_sensors.h"
#include "node_cal.h"
#include "wsc_cal.h"
#include "wsc_timesync.h"
#include "gnss_port.h"
#include "gnss_cfg.h"
#include "gnss_diag.h"
#include <string.h>

extern ADC_HandleTypeDef  hadc1;
extern CAN_HandleTypeDef  hcan1;
extern I2C_HandleTypeDef  hi2c1;
extern UART_HandleTypeDef huart2;
extern TIM_HandleTypeDef  htim2;

/* Zdolnosci obrazu E2 — tylko zaimplementowane (CONFORMANCE.md, CAP-010/011).
 * TIME_SOURCE dochodzi w E4 (wzorzec czasu), wraz z parametrami 0x0B/0x0C. */
#define APP_CAPABILITIES (MPC_CAP_TELEMETRY | MPC_CAP_SENSORS | MPC_CAP_PARAMS_NV | \
                          MPC_CAP_RTC | MPC_CAP_BOOTLOADER | MPC_CAP_TIME_SYNC |       \
                          MPC_CAP_LIST_PARAMS | MPC_CAP_LIST_CHANNELS |                \
                          MPC_CAP_COUNTERS | MPC_CAP_SELF_TEST | MPC_CAP_CAL_LOCK |     \
                          MPC_CAP_ADDR_CONFLICT_DETECT | MPC_CAP_STATUS_EXT |          \
                          MPC_CAP_GNSS | MPC_CAP_CAL_POINT)

#define STREAM_TX_TIMEOUT_MS 50u
#define RESET_DELAY_MS       60u
#define BL_DELAY_MS          200u
#define STATUS_PERIOD_MS     200u
#define SELFTEST_PERIOD_MS   2000u
#define WATCHDOG_MS          4000u
#define ADDR_PROBE_MS        250u
#define ALONE_PROBE_MARGIN_MS 200u  /* zapas okresu sondy trybu "sam" wzgledem HEARTBEAT */
#define READINGS_MAX         8
#define STATUS_GRACE_MIN_MS  5000u   /* okno inicjalizacji statusu, min. */

#define BL_BOOT_REQ_ADDR     0x10000000u
#define BL_BOOT_REQ_MAGIC    0xB00710ADu

#define FXOS_ADDR8           (0x1Fu << 1)
#define FXOS_REG_WHO_AM_I    0x0Du
#define FXOS_WHO_AM_I        0xC7u

static uint8_t  s_node = MPC_NODE_DEFAULT;
static uint8_t  s_seq[MPC_CHANNEL_COUNT];      /* licznik wg POZYCJI kanalu */
static int      s_tlm_task = -1;
static int      s_hb_task  = -1;
static uint8_t  s_reset_cause;
static bool     s_low_power;
static bool     s_reset_pending;
static uint32_t s_reset_at;
static uint32_t s_reset_delay;
static uint32_t s_status_last;
static uint32_t s_i2c_err;
static bool     s_addr_conflict;
static bool     s_addr_probe_done;
static bool     s_cfg_reset;        /* NVM odrzucona po kontroli zakresow    */

/* ============================================================================
 *  Parametry widoczne w obrazie E2
 * ========================================================================== */
/* Parametr jest widoczny, gdy funkcja, ktora steruje, jest czescia obrazu.
 * Parametr bez dzialania bylby tym samym, czym zdolnosc zgloszona bez
 * implementacji (CAP-010): host konfigurowalby cos, czego nie ma. Ponadto
 * obecnosc parametru 0x0B rozstrzyga w testerze zdolnosc TIME_SOURCE (CAP-011).
 * Wartosci wszystkich parametrow z device.yaml sa przechowywane w NVM od
 * poczatku; kolejne etapy tylko odslaniaja je na magistrali. */
static bool param_exposed(uint8_t id)
{
    switch (id) {
        case MPC_PARAM_NODE_ID:
        case MPC_PARAM_TELEMETRY_PERIOD:
        case MPC_PARAM_MEASURE_PERIOD:
        case MPC_PARAM_CAN_TERMINATION:
        case MPC_PARAM_LOW_POWER:
        case MPC_PARAM_CAL_LOCK:
        case MPC_PARAM_HEARTBEAT_PERIOD:
        case MPC_PARAM_CAL_VIN_C0:
        case MPC_PARAM_CAL_VIN_C1:
        case MPC_PARAM_CAL_ISENS_C0:
        case MPC_PARAM_CAL_ISENS_C1:
        case MPC_PARAM_CAL_DATE:
        case MPC_PARAM_GNSS_CONSTELLATIONS:     /* ADR 0008 */
        case MPC_PARAM_GNSS_SBAS:
        case MPC_PARAM_GNSS_MIN_SATS:
        case MPC_PARAM_GNSS_MAX_HDOP:
        case MPC_PARAM_GNSS_NAV_MODE:
        case MPC_PARAM_GNSS_AIC:
        case MPC_PARAM_GNSS_STATIC_NAV:
        case MPC_PARAM_GNSS_PPS_MODE:
        case MPC_PARAM_GNSS_ELEV_MASK:
        case MPC_PARAM_GNSS_BAUD:
            return true;
        default:
            return false;   /* E3: EN_GNSS, GNSS_POWER_POLICY, STATIC_*; E4: TIME_*, PRECISE_*;
                               E5: EN_IMU, IMU_*, MAG_*, CAL_MAG_*, CAL_MOUNT_ORIENT */
    }
}

static int32_t param_i32(uint8_t id, int32_t fallback)
{
    int32_t v = fallback;
    (void)wsc_config_get(id, &v);
    return v;
}

/* ============================================================================
 *  Nadawanie
 * ========================================================================== */
static void put_u16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static uint8_t  sat8(uint32_t v)  { return (v > 255u) ? 255u : (uint8_t)v; }
static uint16_t sat16(uint32_t v) { return (v > 65535u) ? 65535u : (uint16_t)v; }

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

static void send_segment(uint8_t op, uint8_t arg, uint8_t idx, bool last,
                         const uint8_t *payload, uint8_t len)
{
    uint8_t d[8];
    if (len > MPC_STREAM_MAX_PAYLOAD) { len = MPC_STREAM_MAX_PAYLOAD; }
    d[0] = (uint8_t)((idx & MPC_STREAM_IMASK) | (last ? MPC_STREAM_LAST : 0u));
    if (payload != NULL && len > 0u) { memcpy(&d[1], payload, len); }
    /* Odpowiedz wieloramkowa czeka na miejsce w kolejce nadawczej: brakujacy
     * segment dotarlby do hosta jako krotszy bufor, nie jako blad. */
    (void)wsc_can_send_wait(MPC_ID_PACK(MPC_FUNC_STREAM, s_node, op, arg), d,
                            (uint8_t)(1u + len), STREAM_TX_TIMEOUT_MS);
}

/* Transfer bez struktury rekordowej: segmenty pelne (7 B), ostatni krotszy. */
static void send_stream_blob(uint8_t op, uint8_t arg, const uint8_t *buf, uint8_t len)
{
    uint8_t idx = 0u, off = 0u;
    do {
        uint8_t n = (uint8_t)(len - off);
        if (n > MPC_STREAM_MAX_PAYLOAD) { n = MPC_STREAM_MAX_PAYLOAD; }
        const bool last = (uint8_t)(off + n) >= len;
        send_segment(op, arg, idx++, last, &buf[off], n);
        off = (uint8_t)(off + n);
    } while (off < len);
}

/* ============================================================================
 *  Zdarzenia czujnikow, CAN I/O
 * ========================================================================== */
static void on_sensor_event(uint8_t sensor_id, bool fault)
{
    send_event(sensor_id, fault ? MPC_EVT_SENSOR_FAULT : MPC_EVT_SENSOR_BACK, NULL, 0u);
}

static void config_changed(uint8_t param_id)
{
    uint8_t d[MPC_EVT_CONFIG_CHANGED_LEN];
    d[MPC_EVT_CONFIG_CHANGED_OFF_PARAM_ID] = param_id;
    d[MPC_EVT_CONFIG_CHANGED_OFF_SOURCE]   = MPC_EVT_CONFIG_CHANGED_SOURCE_CAN;
    send_event(MPC_EVTSRC_SYSTEM, MPC_EVT_CONFIG_CHANGED, d, sizeof(d));
}

/* ATA6561 w trybie normalnym (STBY nisko), terminacja wg CAN_TERMINATION. */
static void apply_can_io(void)
{
    HAL_GPIO_WritePin(CAN_STBY_GPIO_Port, CAN_STBY_Pin, GPIO_PIN_RESET);
    HAL_GPIO_WritePin(CAN_R_CTRL_GPIO_Port, CAN_R_CTRL_Pin,
                      param_i32(MPC_PARAM_CAN_TERMINATION, 1) ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

/* Parametry dzialajace w biegu — po WRITE_PARAM i LOAD_DEFAULTS. */
/* Okres sondy trybu "sam" (ADR 0013 CanBusCommon) = HEARTBEAT_PERIOD, z zapasem:
 * HEARTBEAT odchyla sie od rytmu o czas zadania (lse_trim do 100 ms), wiec bez
 * zapasu co drugi bylby odrzucony jako sonda. HEARTBEAT_PERIOD >= 1000 ms. */
static void apply_probe_period(void)
{
    const uint32_t hb_ms = (uint32_t)param_i32(MPC_PARAM_HEARTBEAT_PERIOD, 10000);
    wsc_can_set_probe_period((hb_ms > ALONE_PROBE_MARGIN_MS) ? hb_ms - ALONE_PROBE_MARGIN_MS : hb_ms);
}

static void apply_param(uint8_t id)
{
    switch (id) {
        case MPC_PARAM_NODE_ID: {
            const uint8_t node = (uint8_t)param_i32(MPC_PARAM_NODE_ID, MPC_NODE_DEFAULT);
            if (node != s_node) {
                s_node = node;
                wsc_can_set_node(node);      /* filtry sprzetowe NODE / 0xFF */
            }
            break;
        }
        case MPC_PARAM_TELEMETRY_PERIOD:
            wsc_sched_set_period(s_tlm_task, (uint32_t)param_i32(id, 2000));
            break;
        case MPC_PARAM_HEARTBEAT_PERIOD:
            wsc_sched_set_period(s_hb_task, (uint32_t)param_i32(id, 10000));
            apply_probe_period();
            break;
        case MPC_PARAM_CAN_TERMINATION:
            apply_can_io();
            break;
        case MPC_PARAM_LOW_POWER:
            s_low_power = param_i32(id, 1) != 0;
            break;
        case MPC_PARAM_CAL_VIN_C0:
        case MPC_PARAM_CAL_VIN_C1:
        case MPC_PARAM_CAL_ISENS_C0:
        case MPC_PARAM_CAL_ISENS_C1:
            node_adc_reload_cal();
            break;
        case MPC_PARAM_GNSS_MIN_SATS:
        case MPC_PARAM_GNSS_MAX_HDOP:
            gnss_port_set_validity((uint8_t)param_i32(MPC_PARAM_GNSS_MIN_SATS, 4),
                                   (uint16_t)param_i32(MPC_PARAM_GNSS_MAX_HDOP, 500));
            break;
        case MPC_PARAM_GNSS_CONSTELLATIONS:
        case MPC_PARAM_GNSS_SBAS:
        case MPC_PARAM_GNSS_NAV_MODE:
        case MPC_PARAM_GNSS_AIC:
        case MPC_PARAM_GNSS_STATIC_NAV:
        case MPC_PARAM_GNSS_PPS_MODE:
        case MPC_PARAM_GNSS_ELEV_MASK:
        case MPC_PARAM_GNSS_BAUD:
            gnss_cfg_request();              /* wyslanie konfiguracji do modulu */
            break;
        default:
            break;   /* MEASURE_PERIOD, CAL_LOCK, CAL_DATE: czytane przy uzyciu */
    }
}

static void apply_all_params(void)
{
    for (uint32_t i = 0; i < MPC_PARAM_COUNT; ++i) {
        apply_param(mpc_param_table[i].id);
    }
}

/* Kontrola konfiguracji wczytanej z NVM (ADR 0007). Naglowek strony WSC1
 * sprawdza tylko liczbe parametrow; obraz o tej samej liczbie, ale innym
 * ukladzie (build 3 -> 4: CAL_DATE 0x38 -> 0x0D) przesunalby wartosci.
 * Kazda wartosc parametru RW musi przejsc kontrole zakresu wsc_config_set;
 * pierwsza odrzucona przywraca wartosci domyslne. */
static bool config_in_range(void)
{
    for (uint32_t i = 0; i < MPC_PARAM_COUNT; ++i) {
        const mpc_param_desc_t *pd = &mpc_param_table[i];
        if (pd->access != MPC_ACC_RW) { continue; }
        int32_t v = pd->def;
        (void)wsc_config_get(pd->id, &v);
        if (wsc_config_set(pd->id, v) != MPC_OK) { return false; }
    }
    return gnss_cfg_constellations_ok(param_i32(MPC_PARAM_GNSS_CONSTELLATIONS, 23));
}

/* Obraz statusu: stan czujnikow i ADC podaje wezel (wsc_status, ADR 0011). */
static void status_update(void)
{
    uint16_t present = 0u;
    uint16_t fault   = 0u;
    for (uint8_t i = 0; i < MPC_SENSOR_COUNT && i < 16u; ++i) {
        const node_sensor_state_t st = node_sensors_state(i);
        if (st == NS_PRESENT) { present |= (uint16_t)(1u << i); }
        if (st == NS_FAULT)   { fault   |= (uint16_t)(1u << i); }
    }
    /* SENSORS_OK i NO_SENSORS z liczby czujnikow dostarczajacych dane
     * (NHEALTHY) — tak, jak sprawdza je CMD-006. */
    const uint8_t nhealthy = node_sensors_delivering();
    wsc_status_set_sensors(present, fault, nhealthy, nhealthy > 0u);
    wsc_status_set_adc_ok(node_adc_get()->valid);
    wsc_status_refresh();
}

/* ============================================================================
 *  Komendy
 * ========================================================================== */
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
    put_u32(&b[MPC_INFO_OFF_CAPABILITIES], APP_CAPABILITIES);
    send_stream_blob(MPC_REQ_GET_INFO, arg, b, sizeof(b));
}

static void cmd_read_param(uint8_t arg)
{
    int32_t v;
    if (!param_exposed(arg) || wsc_config_get(arg, &v) != MPC_OK) {
        send_response(MPC_REQ_READ_PARAM, arg, MPC_ERR_BAD_PARAM, NULL, 0u);
        return;
    }
    const mpc_param_desc_t *pd = wsc_config_desc(arg);
    uint8_t d[4];
    put_u32(d, (uint32_t)v);
    send_response(MPC_REQ_READ_PARAM, arg, MPC_OK, d, wsc_param_type_size(pd->type));
}

/* Wartosc z ladunku wg typu parametru, z rozszerzeniem znaku dla typow ze znakiem. */
static bool decode_param(const mpc_param_desc_t *pd, const uint8_t *data, uint8_t dlc, int32_t *out)
{
    const uint8_t sz = wsc_param_type_size(pd->type);
    if (dlc < sz) { return false; }
    switch (pd->type) {
        case MPC_PTYPE_U8:  *out = (int32_t)data[0]; break;
        case MPC_PTYPE_U16: *out = (int32_t)(uint16_t)(data[0] | (data[1] << 8)); break;
        case MPC_PTYPE_I16: *out = (int32_t)(int16_t)(uint16_t)(data[0] | (data[1] << 8)); break;
        default: {
            uint32_t u = (uint32_t)data[0] | ((uint32_t)data[1] << 8) |
                         ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
            memcpy(out, &u, 4);
            break;
        }
    }
    return true;
}

static void cmd_write_param(const wsc_frame_t *f, uint8_t arg)
{
    const mpc_param_desc_t *pd = wsc_config_desc(arg);
    if (pd == NULL || !param_exposed(arg)) {
        send_response(MPC_REQ_WRITE_PARAM, arg, MPC_ERR_BAD_PARAM, NULL, 0u);
        return;
    }
    if (pd->access != MPC_ACC_RW) {
        send_response(MPC_REQ_WRITE_PARAM, arg, MPC_ERR_READONLY, NULL, 0u);
        return;
    }
    /* Blokada kalibracji: metrologii wezla nie zmienia jedna przypadkowa ramka. */
    if ((pd->flags & MPC_PFLAG_CALIBRATION) != 0u && param_i32(MPC_PARAM_CAL_LOCK, 1) != 0) {
        send_response(MPC_REQ_WRITE_PARAM, arg, MPC_ERR_READONLY, NULL, 0u);
        return;
    }
    int32_t v;
    if (!decode_param(pd, f->data, f->dlc, &v)) {
        send_response(MPC_REQ_WRITE_PARAM, arg, MPC_ERR_BAD_PARAM, NULL, 0u);
        return;
    }
    /* Wykluczenia konstelacji L76-L (PMTK353): BDS bez GLONASS i Galileo. */
    if (arg == MPC_PARAM_GNSS_CONSTELLATIONS && !gnss_cfg_constellations_ok(v)) {
        send_response(MPC_REQ_WRITE_PARAM, arg, MPC_ERR_OUT_OF_RANGE, NULL, 0u);
        return;
    }
    const int st = wsc_config_set(arg, v);
    /* Odpowiedz z dotychczasowego adresu, dopiero potem zmiana NODE_ID. */
    send_response(MPC_REQ_WRITE_PARAM, arg, (uint8_t)st, NULL, 0u);
    if (st == MPC_OK) {
        apply_param(arg);
        config_changed(arg);
    }
}

static void cmd_list_params(uint8_t arg)
{
    uint8_t buf[MPC_REC_PARAM_ENTRY_LEN * MPC_REC_PARAM_ENTRY_PER_SEG];
    uint8_t n = 0u, idx = 0u;
    uint32_t remaining = 0u;
    for (uint32_t i = 0; i < MPC_PARAM_COUNT; ++i) {
        if (param_exposed(mpc_param_table[i].id)) { remaining++; }
    }
    for (uint32_t i = 0; i < MPC_PARAM_COUNT; ++i) {
        const mpc_param_desc_t *pd = &mpc_param_table[i];
        if (!param_exposed(pd->id)) { continue; }
        uint8_t fl = 0u;
        if (pd->access  == MPC_ACC_RW)            { fl |= 0x01u; }
        if (pd->storage == MPC_STORE_NV)          { fl |= 0x02u; }
        if (pd->flags & MPC_PFLAG_CALIBRATION)    { fl |= 0x04u; }
        buf[n + MPC_REC_PARAM_ENTRY_OFF_ID]    = pd->id;
        buf[n + MPC_REC_PARAM_ENTRY_OFF_TYPE]  = pd->type;
        buf[n + MPC_REC_PARAM_ENTRY_OFF_FLAGS] = fl;
        n = (uint8_t)(n + MPC_REC_PARAM_ENTRY_LEN);
        remaining--;
        if (n == sizeof(buf) || remaining == 0u) {
            send_segment(MPC_REQ_LIST_PARAMS, arg, idx++, remaining == 0u, buf, n);
            n = 0u;
        }
    }
}

static void cmd_list_sensors(uint8_t arg)
{
    uint8_t buf[MPC_REC_SENSOR_ENTRY_LEN * MPC_REC_SENSOR_ENTRY_PER_SEG];
    uint8_t n = 0u, idx = 0u;
    for (uint8_t i = 0; i < MPC_SENSOR_COUNT; ++i) {
        buf[n + MPC_REC_SENSOR_ENTRY_OFF_SENSOR] = mpc_sensor_ids[i];
        buf[n + MPC_REC_SENSOR_ENTRY_OFF_STATUS] = node_sensors_list_status(i);
        n = (uint8_t)(n + MPC_REC_SENSOR_ENTRY_LEN);
        const bool last = (i + 1u) == MPC_SENSOR_COUNT;
        if (n == sizeof(buf) || last) {
            send_segment(MPC_REQ_LIST_SENSORS, arg, idx++, last, buf, n);
            n = 0u;
        }
    }
}

static void cmd_list_channels(uint8_t arg)
{
    uint8_t buf[MPC_REC_CHANNEL_ENTRY_LEN * MPC_REC_CHANNEL_ENTRY_PER_SEG];
    uint8_t n = 0u, idx = 0u;
    for (uint8_t i = 0; i < MPC_CHANNEL_COUNT; ++i) {
        const uint8_t ch = mpc_channel_ids[i];
        buf[n + MPC_REC_CHANNEL_ENTRY_OFF_QUANTITY] = ch;
        buf[n + MPC_REC_CHANNEL_ENTRY_OFF_FLAGS]    = node_sensors_channel_active(ch) ? 0x01u : 0x00u;
        n = (uint8_t)(n + MPC_REC_CHANNEL_ENTRY_LEN);
        const bool last = (i + 1u) == MPC_CHANNEL_COUNT;
        if (n == sizeof(buf) || last) {
            send_segment(MPC_REQ_LIST_CHANNELS, arg, idx++, last, buf, n);
            n = 0u;
        }
    }
}

static void cmd_read_sensor(uint8_t sensor_id)
{
    node_reading_t r[READINGS_MAX];
    const int n = node_sensors_readings(sensor_id, r, READINGS_MAX);
    if (n == -1) { send_response(MPC_REQ_READ_SENSOR, sensor_id, MPC_ERR_BAD_PARAM, NULL, 0u); return; }
    if (n == -2) { send_response(MPC_REQ_READ_SENSOR, sensor_id, MPC_ERR_SENSOR_ABSENT, NULL, 0u); return; }
    if (n == 0)  { send_response(MPC_REQ_READ_SENSOR, sensor_id, MPC_ERR_NOT_READY, NULL, 0u); return; }
    for (int i = 0; i < n; ++i) {
        uint8_t p[MPC_REC_SENSOR_READING_LEN];
        p[MPC_REC_SENSOR_READING_OFF_QTY] = r[i].qty;
        put_u32(&p[MPC_REC_SENSOR_READING_OFF_VALUE], (uint32_t)r[i].value);
        p[MPC_REC_SENSOR_READING_OFF_READING_STATUS] = r[i].status;
        send_segment(MPC_REQ_READ_SENSOR, sensor_id, (uint8_t)i, (i + 1) == n, p, sizeof(p));
    }
}

static void cmd_read_avg(uint8_t arg)
{
    /* Kanal spoza listy: jawny kod. VALID = 0 opisuje kanal istniejacy bez danych. */
    bool listed = false;
    for (uint32_t i = 0; i < MPC_CHANNEL_COUNT; ++i) {
        if (mpc_channel_ids[i] == arg) { listed = true; break; }
    }
    if (!listed) { send_response(MPC_REQ_READ_AVG, arg, MPC_ERR_BAD_PARAM, NULL, 0u); return; }
    int32_t v = 0;
    uint8_t fl = 0u;
    if (!node_sensors_channel(arg, &v, &fl)) { v = 0; fl = 0u; }
    uint8_t d[MPC_READ_AVG_LEN];
    d[MPC_READ_AVG_OFF_FLAGS] = fl;
    put_u32(&d[MPC_READ_AVG_OFF_VALUE], (uint32_t)v);
    send_response(MPC_REQ_READ_AVG, arg, MPC_OK, d, MPC_READ_AVG_LEN);
}

static bool time_fields_ok(const uint8_t *t)
{
    return t[MPC_TIME_OFF_SEC] < 60u && t[MPC_TIME_OFF_MIN] < 60u && t[MPC_TIME_OFF_HOUR] < 24u &&
           t[MPC_TIME_OFF_DAY] >= 1u && t[MPC_TIME_OFF_DAY] <= 31u &&
           t[MPC_TIME_OFF_MONTH] >= 1u && t[MPC_TIME_OFF_MONTH] <= 12u &&
           t[MPC_TIME_OFF_YEAR] < 100u &&
           t[MPC_TIME_OFF_WDAY] >= 1u && t[MPC_TIME_OFF_WDAY] <= 7u;
}

/* CAL_POINT 0x23 (rewizja 2.2, ADR 0010 CanBusCommon): silnik wsc_cal,
 * porty w node_cal. Kolejnosc odmow normatywna — prowadzi ja silnik. */
static void cmd_cal_point(const wsc_frame_t *f, uint8_t arg)
{
    uint8_t d[MPC_CAL_POINT_RESP_LEN];
    uint8_t dlen = 0u;
    uint8_t changed[WSC_CAL_MAX_CHANGED];
    uint8_t nch = 0u;
    const uint8_t st = wsc_cal_point(arg, f->data, f->dlc, HAL_GetTick(),
                                     d, &dlen, changed, &nch);
    if (st != MPC_OK) {
        send_response(MPC_REQ_CAL_POINT, arg, st, NULL, 0u);
        return;
    }
    send_response(MPC_REQ_CAL_POINT, arg, MPC_OK, d, dlen);
    for (uint8_t i = 0; i < nch; ++i) { config_changed(changed[i]); }
}

static void cmd_status_ext(uint8_t arg)
{
    const uint32_t now = HAL_GetTick();
    uint8_t d[MPC_STATUS_EXT_LEN];
    memset(d, 0, sizeof(d));
    uint8_t err2 = 0u;
    if (s_addr_conflict)                              { err2 |= MPC_STATUS_ERR2_ADDR_CONFLICT; }
    if (param_i32(MPC_PARAM_CAL_LOCK, 1) != 0)        { err2 |= MPC_STATUS_ERR2_CAL_LOCKED; }
    if (wsc_timesync_source() == MPC_TIME_SOURCE_NONE) { err2 |= MPC_STATUS_ERR2_TIME_UNSYNCED; }
    if (wsc_safety_fault_count() >= 3u)               { err2 |= MPC_STATUS_ERR2_RESET_LOOP; }
    d[MPC_STATUS_EXT_OFF_ERR2] = err2;
    put_u32(&d[MPC_STATUS_EXT_OFF_UPTIME_S], now / 1000u);
    put_u16(&d[MPC_STATUS_EXT_OFF_BOOT_COUNT], wsc_safety_boot_count());
    d[MPC_STATUS_EXT_OFF_LAST_FAULT]  = wsc_safety_last_fault();
    d[MPC_STATUS_EXT_OFF_POST_MASK]   = wsc_selftest_fail();
    d[MPC_STATUS_EXT_OFF_TIME_SOURCE] = wsc_timesync_source();
    put_u16(&d[MPC_STATUS_EXT_OFF_TIME_AGE_S], wsc_timesync_age_s(now));
    send_stream_blob(MPC_REQ_GET_STATUS_EXT, arg, d, sizeof(d));
}

static uint32_t i2c_errors(void)
{
    return s_i2c_err + wsc_timesync_rtc_errors();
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
    put_u16(&b[MPC_COUNTERS_OFF_I2C_ERR],    sat16(i2c_errors()));
    send_stream_blob(MPC_REQ_GET_COUNTERS, arg, b, sizeof(b));
}

/* ---- Komendy wlasne wezla (device.yaml) ---------------------------------- */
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
    /* VALID: rozwiazanie spelnia GNSS_MIN_SATS i GNSS_MAX_HDOP (ADR 0008). */
    b[31] = (uint8_t)((gnss_port_fix_valid() ? 0x01u : 0u) | ((q & GNSS_Q_PPS) ? 0x04u : 0u));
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
    if (ok) {
        gnss_port_restart_acq();       /* TTFF od restartu */
        gnss_cfg_on_restart();         /* pelny zimny start kasuje konfiguracje */
    }
}

/* ---- Diagnostyka GNSS (ADR 0008) ------------------------------------------ */
static void cmd_gnss_diag(uint8_t arg)
{
    uint8_t b[GNSS_DIAG_LEN];
    gnss_diag_build(b);
    send_stream_blob(MPC_REQ_GET_GNSS_DIAG, arg, b, sizeof(b));
}

static void cmd_gnss_info(uint8_t arg)
{
    uint8_t b[GNSS_INFO_LEN];
    gnss_diag_info(b);
    send_stream_blob(MPC_REQ_GET_GNSS_INFO, arg, b, sizeof(b));
}

static void cmd_get_sats(uint8_t arg)
{
    static uint8_t rec[GNSS_SATS_MAX][GNSS_SAT_REC_LEN];
    const size_t n = gnss_diag_sats(rec, GNSS_SATS_MAX);
    if (n == 0u) {
        send_response(MPC_REQ_GET_SATS, arg, MPC_ERR_NOT_READY, NULL, 0u);
        return;
    }
    for (size_t i = 0; i < n; ++i) {      /* rekord na segment, jak READ_SENSOR */
        send_segment(MPC_REQ_GET_SATS, arg, (uint8_t)i, (i + 1u) == n, rec[i], GNSS_SAT_REC_LEN);
    }
}

static void cmd_get_gnss_time(uint8_t arg)
{
    uint32_t us;
    uint16_t ms;
    const uint8_t q = gnss_port_time_now(&us, &ms);
    uint8_t d[7];
    put_u32(&d[0], us);
    put_u16(&d[4], ms);
    d[6] = q;
    send_response(MPC_REQ_GET_GNSS_TIME, arg, MPC_OK, d, 7u);
}

static void schedule_reset(uint32_t delay_ms)
{
    s_reset_pending = true;
    s_reset_at = HAL_GetTick();
    s_reset_delay = delay_ms;
}

/* ---- Rozdzielnik ---------------------------------------------------------- */
static void handle_request(const wsc_frame_t *f)
{
    const uint8_t node = (uint8_t)MPC_ID_NODE(f->id);
    const uint8_t op   = (uint8_t)MPC_ID_OBJ(f->id);
    const uint8_t arg  = (uint8_t)MPC_ID_ARG(f->id);

    /* SET_TIME_SYNC: rozgloszenie bez odpowiedzi; ARG = adres zrodla. */
    if (op == MPC_REQ_SET_TIME_SYNC) {
        if (node == MPC_NODE_BROADCAST || node == s_node) {
            wsc_timesync_rx(arg, f->data, f->dlc, HAL_GetTick());
        }
        return;
    }
    if (node != s_node && node != MPC_NODE_BROADCAST) { return; }

    switch (op) {
        case MPC_REQ_PING:
            send_response(op, arg, MPC_OK, NULL, 0u);
            break;

        case MPC_REQ_GET_INFO:        cmd_get_info(arg); break;
        case MPC_REQ_READ_AVG:        cmd_read_avg(arg); break;
        case MPC_REQ_READ_SENSOR:     cmd_read_sensor(arg); break;
        case MPC_REQ_READ_PARAM:      cmd_read_param(arg); break;
        case MPC_REQ_WRITE_PARAM:     cmd_write_param(f, arg); break;
        case MPC_REQ_LIST_SENSORS:    cmd_list_sensors(arg); break;
        case MPC_REQ_LIST_PARAMS:     cmd_list_params(arg); break;
        case MPC_REQ_LIST_CHANNELS:   cmd_list_channels(arg); break;
        case MPC_REQ_GET_STATUS_EXT:  cmd_status_ext(arg); break;
        case MPC_REQ_GET_COUNTERS:    cmd_get_counters(arg); break;

        case MPC_REQ_SAVE_CONFIG: {
            const int rc = wsc_config_save();
            wsc_status_note_nvm_error(rc != 0);
            send_response(op, arg, (rc == 0) ? MPC_OK : MPC_ERR_BUSY, NULL, 0u);
            break;
        }

        case MPC_REQ_LOAD_DEFAULTS:
            /* Kasuje konfiguracje wraz z kalibracja: ochrona bajtem 0x5A. */
            if (f->dlc < 1u || f->data[0] != MPC_GUARD_LOAD_DEFAULTS) {
                send_response(op, arg, MPC_ERR_BAD_PARAM, NULL, 0u);
                break;
            }
            wsc_config_load_defaults();
            wsc_cal_reset();                 /* porzucenie punktow A */
            send_response(op, arg, MPC_OK, NULL, 0u);
            apply_all_params();
            break;

        case MPC_REQ_GET_TIME: {
            uint8_t t[MPC_TIME_LEN];
            if (wsc_mcp79410_read_time(t)) { send_response(op, arg, MPC_OK, t, MPC_TIME_LEN); }
            else { s_i2c_err++; send_response(op, arg, MPC_ERR_SENSOR_ABSENT, NULL, 0u); }
            break;
        }

        case MPC_REQ_SET_TIME:
            if (f->dlc < MPC_TIME_LEN) { send_response(op, arg, MPC_ERR_BAD_PARAM, NULL, 0u); break; }
            if (!time_fields_ok(f->data)) { send_response(op, arg, MPC_ERR_OUT_OF_RANGE, NULL, 0u); break; }
            if (wsc_mcp79410_write_time(f->data)) { node_cal_rtc_set(); send_response(op, arg, MPC_OK, NULL, 0u); }
            else { s_i2c_err++; send_response(op, arg, MPC_ERR_SENSOR_ABSENT, NULL, 0u); }
            break;

        case MPC_REQ_GET_STATUS: {
            status_update();
            uint8_t st[MPC_STATUS_LEN];
            wsc_status_snapshot(st);
            send_response(op, arg, MPC_OK, st, MPC_STATUS_LEN);
            break;
        }

        case MPC_REQ_RESET:
            if (f->dlc < 1u || f->data[0] != MPC_GUARD_RESET) {
                send_response(op, arg, MPC_ERR_BAD_PARAM, NULL, 0u);
                break;
            }
            send_response(op, arg, MPC_OK, NULL, 0u);   /* ACK przed resetem */
            schedule_reset(RESET_DELAY_MS);
            break;

        case MPC_REQ_ENTER_BOOTLOADER:
            if (f->dlc < 1u || f->data[0] != MPC_GUARD_ENTER_BOOTLOADER) {
                send_response(op, arg, MPC_ERR_BAD_PARAM, NULL, 0u);
                break;
            }
            send_response(op, arg, MPC_OK, NULL, 0u);
            *(volatile uint32_t *)BL_BOOT_REQ_ADDR = BL_BOOT_REQ_MAGIC;   /* czytany przez BL */
            schedule_reset(BL_DELAY_MS);
            break;

        case MPC_REQ_GET_CAPABILITIES: {
            uint8_t c[4];
            put_u32(c, APP_CAPABILITIES);
            send_response(op, arg, MPC_OK, c, 4u);
            break;
        }

        case MPC_REQ_SELF_TEST: {
            /* Ten sam zestaw co POST; testy RAM sa destrukcyjne tylko dla SRAM2
             * i bufora autotestu. */
            const uint8_t mask = wsc_selftest_post();
            send_response(op, arg, MPC_OK, &mask, 1u);
            break;
        }

        case MPC_REQ_CLEAR_COUNTERS:
            wsc_can_clear_counters();
            s_i2c_err = 0u;
            gnss_port_clear_counters();
            gnss_cfg_clear_counters();
            send_response(op, arg, MPC_OK, NULL, 0u);
            break;

        case MPC_REQ_READ_FIX:      cmd_read_fix(arg); break;
        case MPC_REQ_GET_GNSS_TIME: cmd_get_gnss_time(arg); break;
        case MPC_REQ_GET_SKY:       cmd_get_sky(arg); break;
        case MPC_REQ_GNSS_RESTART:  cmd_gnss_restart(f, arg); break;
        case MPC_REQ_GET_GNSS_DIAG: cmd_gnss_diag(arg); break;
        case MPC_REQ_GET_SATS:      cmd_get_sats(arg); break;
        case MPC_REQ_GET_GNSS_INFO: cmd_gnss_info(arg); break;
        case MPC_REQ_CAL_POINT:     cmd_cal_point(f, arg); break;

        default:
            /* MAG_CAL (E5), opcode'y wycofane, zakres bootloadera, nieprzydzielone. */
            send_response(op, arg, MPC_ERR_UNKNOWN_CMD, NULL, 0u);
            break;
    }
}

/* ============================================================================
 *  Konflikt adresow (registry/node_addresses.yaml)
 * ========================================================================== */
/* Dwa wezly o tym samym NODE mieszaja odpowiedzi i telemetrie. Wezel nie
 * zmienia adresu samoczynnie (zerwaloby to powiazanie danych z egzemplarzem):
 * zglasza ADDR_CONFLICT i wstrzymuje telemetrie, REQUEST dziala dalej. */
static void addr_conflict_probe(void)
{
    (void)wsc_can_send(MPC_ID_PACK(MPC_FUNC_REQUEST, s_node, MPC_REQ_PING, 0u), NULL, 0u);
    const uint32_t t0 = HAL_GetTick();
    while ((uint32_t)(HAL_GetTick() - t0) < ADDR_PROBE_MS) {
        wsc_watchdog_refresh();
        wsc_can_poll();
        wsc_frame_t f;
        while (wsc_can_recv(&f)) {
            if (MPC_ID_FUNC(f.id) == MPC_FUNC_RESPONSE && MPC_ID_NODE(f.id) == s_node &&
                MPC_ID_OBJ(f.id) == MPC_REQ_PING) {
                s_addr_conflict = true;
                uint8_t d[MPC_EVT_ADDR_CONFLICT_LEN] = { s_node };
                send_event(MPC_EVTSRC_SYSTEM, MPC_EVT_ADDR_CONFLICT, d, sizeof(d));
                s_addr_probe_done = true;
                return;
            }
            if (MPC_ID_FUNC(f.id) == MPC_FUNC_REQUEST) { handle_request(&f); }
        }
    }
    s_addr_probe_done = true;
}

/* ============================================================================
 *  Zadania cykliczne
 * ========================================================================== */
static void task_telemetry(void *ctx)
{
    (void)ctx;
    if (!s_addr_probe_done) { addr_conflict_probe(); }
    if (s_addr_conflict) { return; }
    for (uint32_t i = 0; i < MPC_CHANNEL_COUNT; ++i) {
        const uint8_t qty = mpc_channel_ids[i];
        int32_t v;
        uint8_t fl;
        if (!node_sensors_channel(qty, &v, &fl)) { continue; }   /* kanal bez zrodla */
        if (wsc_can_alone()) {
            /* Nikt nie potwierdza ramek (ADR 0013 CanBusCommon): bez nadawania,
             * zeby sonda trybu byl HEARTBEAT; SEQ rosnie, strata widoczna jako luka. */
            s_seq[i]++;
            continue;
        }
        uint8_t d[8];
        d[MPC_TLM_OFF_SEQ]   = s_seq[i]++;
        d[MPC_TLM_OFF_FLAGS] = fl;
        put_u32(&d[MPC_TLM_OFF_VALUE], (uint32_t)v);
        put_u16(&d[MPC_TLM_OFF_QUAL], 0u);
        (void)wsc_can_send(MPC_ID_PACK(MPC_FUNC_TELEMETRY, s_node, qty, 0u), d, 8u);
    }
}

static void task_heartbeat(void *ctx)
{
    (void)ctx;
    /* LSE moze pojawic sie pozniej (rozruch oscylatora MCP79410) — dokoncz trim. */
    if (!wsc_clock_lse_active()) { (void)wsc_clock_lse_trim(100u); }

    const uint32_t now = HAL_GetTick();
    const uint16_t up = (uint16_t)(now / 1000u);
    uint8_t flags = 0u;
    if (wsc_clock_lse_active())          { flags |= MPC_EVT_HEARTBEAT_FLAGS_LSE; }
    if (wsc_safety_vdd_low())            { flags |= MPC_EVT_HEARTBEAT_FLAGS_VDD_LOW; }
    if (wsc_safety_stack_free() < 128u)  { flags |= MPC_EVT_HEARTBEAT_FLAGS_STACK_LOW; }
    if (wsc_safety_fault_count() >= 3u)  { flags |= MPC_EVT_HEARTBEAT_FLAGS_RESET_LOOP; }
    if (wsc_selftest_fail() != 0u)       { flags |= MPC_EVT_HEARTBEAT_FLAGS_SELFTEST; }
    if (wsc_timesync_synced(now))       { flags |= MPC_EVT_HEARTBEAT_FLAGS_TIME_SYNCED; }

    uint8_t d[MPC_EVT_HEARTBEAT_LEN];
    put_u16(&d[MPC_EVT_HEARTBEAT_OFF_UPTIME_S], up);
    d[MPC_EVT_HEARTBEAT_OFF_BUSOFF]   = sat8(wsc_can_busoff_count());
    d[MPC_EVT_HEARTBEAT_OFF_I2C_ERR]  = sat8(i2c_errors());
    d[MPC_EVT_HEARTBEAT_OFF_CAN_DROP] = sat8(wsc_can_dropped());
    d[MPC_EVT_HEARTBEAT_OFF_SENSORS]  = node_sensors_delivering();
    d[MPC_EVT_HEARTBEAT_OFF_FLAGS]    = flags;
    send_event(MPC_EVTSRC_SYSTEM, MPC_EVT_HEARTBEAT, d, sizeof(d));

    wsc_safety_boot_ok(now / 1000u);   /* po stabilnej pracy kasuje licznik petli resetow */
}

static void task_selftest(void *ctx)
{
    (void)ctx;
    wsc_selftest_periodic();
}

/* ============================================================================
 *  Start
 * ========================================================================== */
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

/* Sonda FXOS8700CQ: zasilenie (Q5/Q6), WHO_AM_I, wylaczenie. Pozostawienie IMU
 * bez zasilania do etapu E5 pozwala zmierzyc zasilanie wsteczne z linii I2C. */
static bool fxos_probe(void)
{
    HAL_GPIO_WritePin(IMU_EN_GPIO_Port, IMU_EN_Pin, GPIO_PIN_SET);
    HAL_Delay(5u);
    uint8_t who = 0u;
    const HAL_StatusTypeDef st = HAL_I2C_Mem_Read(&hi2c1, FXOS_ADDR8, FXOS_REG_WHO_AM_I,
                                                  I2C_MEMADD_SIZE_8BIT, &who, 1u, 20u);
    HAL_GPIO_WritePin(IMU_EN_GPIO_Port, IMU_EN_Pin, GPIO_PIN_RESET);
    return (st == HAL_OK) && (who == FXOS_WHO_AM_I);
}

static void send_boot(void)
{
    uint8_t d[MPC_EVT_BOOT_LEN];
    d[MPC_EVT_BOOT_OFF_RESET_CAUSE]   = s_reset_cause;
    d[MPC_EVT_BOOT_OFF_PROTO_VERSION] = MPC_PROTO_VERSION;
    d[MPC_EVT_BOOT_OFF_LAST_FAULT]    = wsc_safety_last_fault();
    d[MPC_EVT_BOOT_OFF_FAULT_COUNT]   = wsc_safety_fault_count();
    d[MPC_EVT_BOOT_OFF_BOOT_COUNT]    = (uint8_t)wsc_safety_boot_count();
    d[MPC_EVT_BOOT_OFF_POST_MASK]     = wsc_selftest_fail();
    send_event(MPC_EVTSRC_SYSTEM, MPC_EVT_BOOT, d, sizeof(d));
}

void wsc_app_init(void)
{
    memset(s_seq, 0, sizeof(s_seq));
    wsc_safety_early_init();            /* pulapki, PVD, malowanie stosu, rekord diag. */
    (void)wsc_selftest_post();          /* RAM, CRC obrazu, CPU, zegar                 */
    s_reset_cause = read_reset_cause();

    wsc_config_init();
    s_cfg_reset = !config_in_range();
    if (s_cfg_reset) { wsc_config_load_defaults(); }

    /* Okno inicjalizacji: dwa okresy pomiaru, nie mniej niz 5 s. */
    uint32_t grace = 2u * (uint32_t)param_i32(MPC_PARAM_MEASURE_PERIOD, 1000);
    if (grace < STATUS_GRACE_MIN_MS) { grace = STATUS_GRACE_MIN_MS; }
    wsc_status_init(grace);
    wsc_status_set_reset_cause(s_reset_cause);
    wsc_status_set_config_ok(true);
    wsc_status_note_nvm_error(s_cfg_reset);
    s_node = (uint8_t)param_i32(MPC_PARAM_NODE_ID, MPC_NODE_DEFAULT);
    s_low_power = param_i32(MPC_PARAM_LOW_POWER, 1) != 0;
    apply_can_io();

    /* RTC z wyjsciem 32,768 kHz na MFP, potem LSE (bypass) i autotrim MSI. */
    const bool rtc_ok = wsc_mcp79410_init(&hi2c1);
    if (!rtc_ok) { s_i2c_err++; }
    wsc_status_set_rtc_ok(rtc_ok);
    wsc_status_set_i2c_ok(rtc_ok);
    (void)wsc_clock_lse_trim(1000u);

    const bool fxos = fxos_probe();
    node_adc_init(&hadc1);
    node_cal_init();
    gnss_port_init(&huart2, &htim2);
    gnss_port_set_validity((uint8_t)param_i32(MPC_PARAM_GNSS_MIN_SATS, 4),
                           (uint16_t)param_i32(MPC_PARAM_GNSS_MAX_HDOP, 500));
    gnss_cfg_init();                    /* szukanie predkosci i konfiguracja L76-L */
    wsc_timesync_init(wsc_mcp79410_set_unix);
    wsc_can_init(&hcan1, s_node);
    apply_probe_period();

    send_boot();
    node_sensors_init(fxos, on_sensor_event);   /* SENSOR_FAULT FXOS po BOOT */

    wsc_sched_init();
    s_tlm_task = wsc_sched_add(task_telemetry, NULL, (uint32_t)param_i32(MPC_PARAM_TELEMETRY_PERIOD, 2000));
    s_hb_task  = wsc_sched_add(task_heartbeat, NULL, (uint32_t)param_i32(MPC_PARAM_HEARTBEAT_PERIOD, 10000));
    (void)wsc_sched_add(task_selftest, NULL, SELFTEST_PERIOD_MS);

    /* Watchdog na koncu — po blokujacych inicjalizacjach. */
    wsc_watchdog_init(WATCHDOG_MS);
}

void wsc_app_run(void)
{
    const uint32_t now = HAL_GetTick();
    wsc_watchdog_refresh();

    wsc_can_health();
    if (wsc_can_take_recovered()) {
        send_event(MPC_EVTSRC_SYSTEM, MPC_EVT_BUS_RECOVERED, NULL, 0u);
    }
    if (wsc_can_take_back()) {
        task_heartbeat(NULL);    /* powrot z trybu "sam": od razu stan wezla */
    }

    wsc_frame_t f;
    while (wsc_can_recv(&f)) {
        if (MPC_ID_FUNC(f.id) == MPC_FUNC_REQUEST) { handle_request(&f); }
    }

    gnss_port_poll();
    gnss_cfg_run(now);
    node_sensors_run(now);
    wsc_timesync_run(now);

    if ((uint32_t)(now - s_status_last) >= STATUS_PERIOD_MS) {
        s_status_last = now;
        status_update();
        uint8_t alarm[MPC_EVT_CRITICAL_ALARM_LEN];
        if (wsc_status_take_alarm(alarm)) {
            send_event(MPC_EVTSRC_SYSTEM, MPC_EVT_CRITICAL_ALARM, alarm, sizeof(alarm));
        }
    }

    wsc_can_poll();
    wsc_sched_run(HAL_GetTick());

    /* Odlozony reset: po ACK i czasie na oproznienie kolejki nadawczej. */
    if (s_reset_pending && (uint32_t)(HAL_GetTick() - s_reset_at) >= s_reset_delay) {
        wsc_can_poll();
        NVIC_SystemReset();
    }

    /* Uspienie rdzenia do najblizszego przerwania (SysTick 1 ms, CAN, DMA,
     * PPS). Zdarzenie juz zgloszone konczy WFI od razu. */
    if (s_low_power) {
        __WFI();
    }
}
