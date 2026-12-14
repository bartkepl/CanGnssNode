/**
 * @file    gnss_diag.c
 * @brief   Ladunki komend diagnostyki GNSS — patrz gnss_diag.h, ADR 0008.
 */
#include "gnss_diag.h"
#include "gnss_cfg.h"
#include "gnss_port.h"
#include <string.h>

#define NMEA_FRESH_MS  3000u
#define GBS_FRESH      3u       /* GBS uznawany za biezacy przez tyle epok */

static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static uint16_t sat16(uint32_t v) { return (v > 65535u) ? 65535u : (uint16_t)v; }
static uint8_t  sat8(uint32_t v)  { return (v > 255u) ? 255u : (uint8_t)v; }

/* Pierwiastek calkowity (blad poziomy z bledow szerokosci i dlugosci). */
static uint32_t isqrt64(uint64_t x)
{
    uint64_t r = 0, bit = (uint64_t)1 << 62;
    while (bit > x) { bit >>= 2; }
    while (bit) {
        if (x >= r + bit) { x -= r + bit; r = (r >> 1) + bit; }
        else              { r >>= 1; }
        bit >>= 2;
    }
    return (uint32_t)r;
}

/* Biezacosc GBS: licznik GBS musi rosnac razem z epokami. */
static uint32_t s_gbs_count_seen, s_gbs_epoch;

void gnss_diag_build(uint8_t b[GNSS_DIAG_LEN])
{
    const gnss_nmea_t *nm = gnss_port_nmea();
    bool seen;
    uint32_t age;
    const gnss_fix_t *f = gnss_port_last_fix(&seen, &age);
    const bool fresh = seen && age < NMEA_FRESH_MS;
    gnss_port_diag_t d;
    gnss_port_diag(&d);

    if (nm->gbs_count != s_gbs_count_seen) { s_gbs_count_seen = nm->gbs_count; s_gbs_epoch = nm->epoch; }
    const bool gbs = nm->gbs_have && (nm->epoch - s_gbs_epoch) <= GBS_FRESH;

    memset(b, 0, GNSS_DIAG_LEN);
    uint8_t fl = 0u;
    if (gnss_port_ms_since_line() < NMEA_FRESH_MS)  { fl |= 0x01u; }
    if (d.pps_ok)                                   { fl |= 0x02u; }
    if (gnss_port_fix_valid())                      { fl |= 0x04u; }
    if (gnss_cfg_state() == GNSS_CFG_DONE)          { fl |= 0x08u; }
    if ((gnss_cfg_unsupported_mask() | gnss_cfg_failed_mask()) != 0u) { fl |= 0x10u; }
    if (gbs)                                        { fl |= 0x20u; }
    if (nm->jam_have)                               { fl |= 0x40u; }
    if (nm->version_have)                           { fl |= 0x80u; }
    b[0] = fl;

    b[1] = fresh ? f->fix_type : 0u;
    b[2] = fresh ? f->sats_used : 0u;
    b[3] = nm->sky.in_view;
    b[4] = nm->sky.tracked;
    uint8_t by[GNSS_SYS_COUNT];
    gnss_nmea_used_by_sys(nm, by);
    b[5] = by[GNSS_SYS_GPS];
    b[6] = by[GNSS_SYS_GLONASS];
    b[7] = by[GNSS_SYS_GALILEO];
    b[8] = by[GNSS_SYS_BDS];
    b[9] = by[GNSS_SYS_QZSS];
    b[10] = nm->sky.cn0_max;
    b[11] = nm->sky.cn0_avg;
    b[12] = nm->sky.cn0_top4;
    b[13] = nm->jam_have ? nm->jam : 0xFFu;

    put16(&b[14], fresh ? f->pdop_c : 0u);
    put16(&b[16], fresh ? f->hdop_c : 0u);
    put16(&b[18], fresh ? f->vdop_c : 0u);

    if (gbs) {
        const uint64_t la = nm->gbs_lat_cm, lo = nm->gbs_lon_cm;
        put16(&b[20], sat16(isqrt64(la * la + lo * lo)));
        put16(&b[22], sat16(nm->gbs_alt_cm));
    } else {
        put16(&b[20], 0xFFFFu);
        put16(&b[22], 0xFFFFu);
    }

    put16(&b[24], d.ttff_s);
    put16(&b[26], sat16(d.fix_losses));
    const uint32_t avail = d.epochs ? (uint32_t)(((uint64_t)d.epochs_valid * 10000u + d.epochs / 2u) / d.epochs) : 0u;
    put16(&b[28], (uint16_t)avail);

    int16_t ppm;
    uint16_t jit;
    if (gnss_port_pps_stats(&ppm, &jit)) {
        put16(&b[30], (uint16_t)ppm);
        put16(&b[32], jit);
    } else {
        put16(&b[30], 0x8000u);
        put16(&b[32], 0xFFFFu);
    }
    put16(&b[34], sat16(d.pps_missed));
    put16(&b[36], d.rmc_delay_ms);

    b[38] = gnss_cfg_baud_code();
    b[39] = d.link_load_pct;
    put16(&b[40], sat16(nm->cnt.err_checksum + nm->cnt.err_format + nm->cnt.err_overflow));
    put16(&b[42], sat16(d.uart_err));
    put16(&b[44], sat16(gnss_cfg_cmd_fail()));
    b[46] = sat8(gnss_cfg_module_restarts());
    b[47] = nm->easy_have ? nm->easy : 0xFFu;
}

void gnss_diag_info(uint8_t b[GNSS_INFO_LEN])
{
    const gnss_nmea_t *nm = gnss_port_nmea();
    memset(b, 0, GNSS_INFO_LEN);
    b[0] = gnss_cfg_baud_code();
    b[1] = gnss_cfg_state();
    put16(&b[2], gnss_cfg_ok_mask());
    put16(&b[4], gnss_cfg_unsupported_mask());
    put16(&b[6], gnss_cfg_failed_mask());
    if (nm->version_have) {
        memcpy(&b[8], nm->version, GNSS_NMEA_VERSION_MAX - 1u);   /* ostatni bajt zostaje 0 */
    }
}

size_t gnss_diag_sats(uint8_t rec[][GNSS_SAT_REC_LEN], size_t max)
{
    static gnss_sat_t s[GNSS_SATS_MAX];
    static bool u[GNSS_SATS_MAX];
    if (max > GNSS_SATS_MAX) { max = GNSS_SATS_MAX; }
    const size_t n = gnss_nmea_sats(gnss_port_nmea(), s, u, max);
    for (size_t i = 0; i < n; ++i) {
        rec[i][0] = (uint8_t)((s[i].sys & 0x0Fu) | (u[i] ? 0x80u : 0u));
        rec[i][1] = s[i].prn;
        rec[i][2] = (uint8_t)s[i].elev;
        put16(&rec[i][3], s[i].az);
        rec[i][5] = s[i].cn0;
    }
    return n;
}
