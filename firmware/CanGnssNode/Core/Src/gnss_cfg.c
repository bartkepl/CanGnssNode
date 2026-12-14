/**
 * @file    gnss_cfg.c
 * @brief   Lacze i konfiguracja odbiornika L76-L — patrz gnss_cfg.h, ADR 0008.
 *
 * Skladnia komend: Quectel "Lx0&Lx6&LC86L&LG77L GNSS Protocol Specification"
 * V2.1 (2022-04-01), rozdz. 2.3 i 2.4.
 */
#include "gnss_cfg.h"
#include "gnss_port.h"
#include "protocol_gen.h"
#include "wsc_config.h"
#include <string.h>

#define HUNT_WINDOW_MS     1200u    /* > 1 s: co najmniej jedna seria NMEA  */
#define HUNT_MIN_LINES     2u
#define SWITCH_SETTLE_MS   200u
#define SWITCH_TRIES_MAX   3u
#define REPLY_TIMEOUT_MS   1000u
#define CMD_TRIES          3u
#define LINK_LOST_MS       3000u

static const uint32_t k_baud[5] = { 9600u, 19200u, 38400u, 57600u, 115200u };
#define BAUD_COUNT  5u
#define BAUD_9600   0u

/* Pozycje konfiguracji = bity masek GET_GNSS_INFO (device.yaml). */
enum {
    IT_BAUD = 0,   /* PMTK251 — realizuje SWITCH, nie CONFIG */
    IT_NMEA,       /* PMTK314 */
    IT_CONST,      /* PMTK353 */
    IT_QZSS,       /* PMTK352 */
    IT_SBAS,       /* PMTK313 */
    IT_NAV,        /* PMTK886 */
    IT_AIC,        /* PMTK286 */
    IT_STATIC,     /* PMTK386 */
    IT_PPS,        /* PMTK285 */
    IT_ELEV,       /* PMTK311 */
    IT_JAM,        /* PQJAM   */
    IT_EASY,       /* PMTK869 zapytanie */
    IT_VERSION,    /* PMTK605 zapytanie */
    IT_COUNT
};

static uint8_t  s_state;
static uint8_t  s_hunt_idx;
static uint8_t  s_hunt_order[BAUD_COUNT];
static uint8_t  s_linked = GNSS_CFG_BAUD_NONE;
static uint8_t  s_target;
static uint8_t  s_switch_tries;
static bool     s_switch_sent;
static uint32_t s_t0;
static uint32_t s_lines0;

static uint8_t  s_item;
static uint8_t  s_tries;
static bool     s_waiting;

static uint16_t s_ok, s_unsup, s_failed;
static uint32_t s_cmd_fail;
static uint32_t s_startup_seen;
static uint32_t s_restart_base;
static bool     s_request;

/* ---------------------------------------------------------------- narzedzia */
static int32_t prm(uint8_t id, int32_t fallback)
{
    int32_t v = fallback;
    (void)wsc_config_get(id, &v);
    return v;
}

static char *put_str(char *p, const char *s)
{
    while (*s) { *p++ = *s++; }
    *p = '\0';
    return p;
}

static char *put_u(char *p, uint32_t v)
{
    char t[10];
    unsigned n = 0;
    do { t[n++] = (char)('0' + (v % 10u)); v /= 10u; } while (v && n < sizeof t);
    while (n) { *p++ = t[--n]; }
    *p = '\0';
    return p;
}

static uint8_t target_code(void)
{
    const int32_t c = prm(MPC_PARAM_GNSS_BAUD, 2);
    return (c >= 0 && c < (int32_t)BAUD_COUNT) ? (uint8_t)c : 2u;
}

/* ---------------------------------------------------------------- HUNT */
static void hunt_try(uint32_t now)
{
    gnss_port_set_baud(k_baud[s_hunt_order[s_hunt_idx]]);
    s_t0 = now;
    s_lines0 = gnss_port_nmea()->cnt.lines_ok;
}

static void enter_hunt(uint32_t now)
{
    s_state = GNSS_CFG_HUNT;
    s_linked = GNSS_CFG_BAUD_NONE;
    s_target = target_code();
    /* Kolejnosc: zadana, 9600 (domyslna modulu po zimnym starcie), reszta. */
    uint8_t n = 0;
    s_hunt_order[n++] = s_target;
    if (s_target != BAUD_9600) { s_hunt_order[n++] = BAUD_9600; }
    for (uint8_t c = 0; c < BAUD_COUNT; ++c) {
        if (c != s_target && c != BAUD_9600) { s_hunt_order[n++] = c; }
    }
    s_hunt_idx = 0;
    hunt_try(now);
}

static void enter_config(uint32_t now)
{
    s_state = GNSS_CFG_CONFIG;
    s_item = IT_NMEA;
    s_tries = 0;
    s_waiting = false;
    s_ok = 0u; s_unsup = 0u; s_failed = 0u;
    if (s_linked == s_target) { s_ok |= (uint16_t)(1u << IT_BAUD); }
    else                      { s_failed |= (uint16_t)(1u << IT_BAUD); }
    s_t0 = now;
    s_request = false;
    s_startup_seen = gnss_port_nmea()->startup_count;
}

/* ---------------------------------------------------------------- CONFIG */
/* Tresc komendy pozycji; false = pozycja pominieta. */
static bool build(uint8_t it, char *b)
{
    char *p = b;
    switch (it) {
        case IT_NMEA:
            /* GLL, RMC, VTG, GGA, GSA, GSV, Res1..Res14, GBS, Res16 — bez GLL
             * i VTG (wezel ich nie uzywa), z GBS (szacunek bledu). */
            (void)put_str(p, "PMTK314,0,1,0,1,1,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0");
            return true;
        case IT_CONST: {
            const uint32_t m = (uint32_t)prm(MPC_PARAM_GNSS_CONSTELLATIONS, 23);
            p = put_str(p, "PMTK353,");
            p = put_u(p, m & 1u);        p = put_str(p, ",");
            p = put_u(p, (m >> 1) & 1u); p = put_str(p, ",");
            p = put_u(p, (m >> 2) & 1u); p = put_str(p, ",0,");
            (void)put_u(p, (m >> 3) & 1u);
            return true;
        }
        case IT_QZSS:   /* PMTK352: 0 = QZSS wlaczone */
            p = put_str(p, "PMTK352,");
            (void)put_u(p, ((uint32_t)prm(MPC_PARAM_GNSS_CONSTELLATIONS, 23) & 0x10u) ? 0u : 1u);
            return true;
        case IT_SBAS:
            p = put_str(p, "PMTK313,");
            (void)put_u(p, prm(MPC_PARAM_GNSS_SBAS, 1) ? 1u : 0u);
            return true;
        case IT_NAV:
            p = put_str(p, "PMTK886,");
            (void)put_u(p, (uint32_t)prm(MPC_PARAM_GNSS_NAV_MODE, 0));
            return true;
        case IT_AIC:
            p = put_str(p, "PMTK286,");
            (void)put_u(p, prm(MPC_PARAM_GNSS_AIC, 0) ? 1u : 0u);
            return true;
        case IT_STATIC: {
            const uint32_t cms = (uint32_t)prm(MPC_PARAM_GNSS_STATIC_NAV, 0);
            p = put_str(p, "PMTK386,");
            p = put_u(p, cms / 100u);
            p = put_str(p, ".");
            if ((cms % 100u) < 10u) { p = put_str(p, "0"); }
            (void)put_u(p, cms % 100u);
            return true;
        }
        case IT_PPS:
            /* PMTK285 wymaga co najmniej 19200 bit/s (specyfikacja 2.3.18). */
            if (gnss_port_baud() < 19200u) { return false; }
            p = put_str(p, "PMTK285,");
            p = put_u(p, (uint32_t)prm(MPC_PARAM_GNSS_PPS_MODE, 2));
            (void)put_str(p, ",100");
            return true;
        case IT_ELEV:
            p = put_str(p, "PMTK311,");
            (void)put_u(p, (uint32_t)prm(MPC_PARAM_GNSS_ELEV_MASK, 5));
            return true;
        case IT_JAM:     /* wlaczenie bez zapisu w pamieci modulu */
            (void)put_str(p, "PQJAM,W,1,0");
            return true;
        case IT_EASY:
            (void)put_str(p, "PMTK869,0");
            return true;
        case IT_VERSION:
            (void)put_str(p, "PMTK605");
            return true;
        default:
            return false;
    }
}

static uint16_t ack_code(uint8_t it)
{
    static const uint16_t k[IT_COUNT] = {
        251u, 314u, 353u, 352u, 313u, 886u, 286u, 386u, 285u, 311u, GNSS_ACK_PQJAM, 0u, 0u
    };
    return k[it];
}

static void item_done(uint8_t result_flag)
{
    const uint16_t bit = (uint16_t)(1u << s_item);
    if (result_flag == 3u)      { s_ok |= bit; }
    else if (result_flag == 1u) { s_unsup |= bit; s_cmd_fail++; }
    else                        { s_failed |= bit; s_cmd_fail++; }
    s_item++;
    s_tries = 0;
    s_waiting = false;
}

static void config_step(uint32_t now)
{
    gnss_nmea_t *nm = gnss_port_nmea();
    if (s_item >= IT_COUNT) { s_state = GNSS_CFG_DONE; return; }

    if (!s_waiting) {
        char body[72];
        if (!build(s_item, body)) {           /* pominieta: zadnego bitu */
            s_item++;
            return;
        }
        if (!gnss_port_tx_idle()) { return; }
        uint16_t c; uint8_t fl;
        while (gnss_nmea_take_ack(nm, &c, &fl)) { }   /* stare potwierdzenia */
        if (s_item == IT_VERSION) { nm->version_have = false; }
        if (s_item == IT_EASY)    { nm->easy_have = false; }
        if (!gnss_port_send_pmtk(body)) { return; }
        s_waiting = true;
        s_t0 = now;
        return;
    }

    /* Odpowiedz */
    if (s_item == IT_VERSION && nm->version_have) { item_done(3u); return; }
    if (s_item == IT_EASY && nm->easy_have)       { item_done(3u); return; }
    uint16_t c; uint8_t fl;
    while (gnss_nmea_take_ack(nm, &c, &fl)) {
        if (ack_code(s_item) != 0u && c == ack_code(s_item)) { item_done(fl); return; }
    }
    if ((uint32_t)(now - s_t0) >= REPLY_TIMEOUT_MS) {
        s_waiting = false;
        if (++s_tries >= CMD_TRIES) { item_done(0u); }
    }
}

/* ---------------------------------------------------------------- API */
void gnss_cfg_init(void)
{
    s_restart_base = 0u;
    s_cmd_fail = 0u;
    enter_hunt(HAL_GetTick());          /* okno pierwszej proby od teraz */
}

void gnss_cfg_run(uint32_t now)
{
    gnss_nmea_t *nm = gnss_port_nmea();

    switch (s_state) {
        case GNSS_CFG_HUNT:
            if (nm->cnt.lines_ok - s_lines0 >= HUNT_MIN_LINES) {
                s_linked = s_hunt_order[s_hunt_idx];
                s_target = target_code();        /* parametr mogl sie zmienic */
                if (s_linked != s_target && s_switch_tries < SWITCH_TRIES_MAX) {
                    s_state = GNSS_CFG_SWITCH;
                    s_switch_sent = false;
                } else {
                    enter_config(now);
                }
            } else if ((uint32_t)(now - s_t0) >= HUNT_WINDOW_MS) {
                s_hunt_idx = (uint8_t)((s_hunt_idx + 1u) % BAUD_COUNT);
                hunt_try(now);
            }
            break;

        case GNSS_CFG_SWITCH:
            if (!s_switch_sent) {
                if (!gnss_port_tx_idle()) { break; }
                char body[24];
                (void)put_u(put_str(body, "PMTK251,"), k_baud[s_target]);
                if (gnss_port_send_pmtk(body)) {
                    s_switch_sent = true;
                    s_switch_tries++;
                    s_t0 = now;
                }
            } else if ((uint32_t)(now - s_t0) >= SWITCH_SETTLE_MS && gnss_port_tx_idle()) {
                enter_hunt(now);                 /* zadana predkosc jako pierwsza */
            }
            break;

        case GNSS_CFG_CONFIG:
            if (gnss_port_ms_since_line() > LINK_LOST_MS) { s_switch_tries = 0; enter_hunt(now); break; }
            config_step(now);
            break;

        default: /* DONE */
            if (gnss_port_ms_since_line() > LINK_LOST_MS) {
                s_switch_tries = 0;
                enter_hunt(now);
            } else if (s_request || nm->startup_count != s_startup_seen) {
                enter_config(now);
            }
            break;
    }
}

void gnss_cfg_request(void)
{
    /* Zmiana predkosci wymaga ponownego szukania; reszta — tylko konfiguracji. */
    if (target_code() != s_target && s_state != GNSS_CFG_HUNT) {
        s_switch_tries = 0;
        s_state = GNSS_CFG_SWITCH;
        s_switch_sent = false;
        s_target = target_code();
        return;
    }
    s_request = true;
}

void gnss_cfg_on_restart(void)
{
    s_request = true;
}

bool gnss_cfg_constellations_ok(int32_t mask)
{
    if ((mask & 0x0F) == 0) { return false; }                     /* sam QZSS */
    if ((mask & 0x08) && (mask & 0x06)) { return false; }         /* BDS z GLONASS/Galileo */
    return true;
}

uint8_t  gnss_cfg_state(void)              { return s_state; }
uint8_t  gnss_cfg_baud_code(void)          { return (s_state == GNSS_CFG_HUNT) ? GNSS_CFG_BAUD_NONE : s_linked; }
uint16_t gnss_cfg_ok_mask(void)            { return s_ok; }
uint16_t gnss_cfg_unsupported_mask(void)   { return s_unsup; }
uint16_t gnss_cfg_failed_mask(void)        { return s_failed; }
uint32_t gnss_cfg_cmd_fail(void)           { return s_cmd_fail; }
uint32_t gnss_cfg_module_restarts(void)    { return gnss_port_nmea()->startup_count - s_restart_base; }

void gnss_cfg_clear_counters(void)
{
    s_cmd_fail = 0u;
    s_restart_base = gnss_port_nmea()->startup_count;
}
