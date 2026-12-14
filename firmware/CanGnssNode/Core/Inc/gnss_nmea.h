/**
 * @file    gnss_nmea.h
 * @brief   Parser strumienia NMEA 0183 odbiornika Quectel L76-L (MTK).
 *
 *  Modul nie zalezy od HAL ani od sprzetu: przyjmuje bajty odebrane z UART,
 *  sklada linie, sprawdza sume kontrolna i dekoduje zdania RMC, GGA, GSA,
 *  GSV, GBS, potwierdzenia PMTK001 i PQ oraz odpowiedzi PMTK705 (wersja),
 *  PMTK869 (EASY) i PMTKSPF (zaklocenia) — ADR 0008. Wszystkie przeliczenia sa calkowitoliczbowe
 *  i daja wartosci w jednostkach rejestru wielkosci CanBusCommon:
 *    LAT/LON 1e-7 deg, wysokosc 0.01 m, predkosc 0.01 m/s, kurs 0.01 deg,
 *    DOP 0.01.
 *
 *  Migawka rozwiazania (ADR 0001) powstaje z RMC i GGA o tym samym czasie
 *  UTC oraz z pierwszego GSA po nich. Gdy GSA jest wylaczone, migawka jest
 *  publikowana przy rozpoczeciu nastepnej epoki.
 *
 *  Modul jest testowany na PC (tests/test_gnss_nmea.c), takze wejsciem
 *  blednym: zla suma, brak sumy, linia ucieta, przepelnienie bufora, znaki
 *  spoza ASCII.
 */
#ifndef GNSS_NMEA_H
#define GNSS_NMEA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Najdluzsza przyjmowana linia bez "\r\n" (NMEA: 82 znaki; zapas na PMTK). */
#define GNSS_NMEA_LINE_MAX     100u
/** Najwiecej pol w zdaniu (GSV i GSA maja ich najwiecej: 20 i 18). */
#define GNSS_NMEA_FIELDS_MAX   24u
/** Liczba rozrozniane systemow w GSV (GP, GL, GA, BD/GB, GQ/QZ, inne). */
#define GNSS_NMEA_TALKERS      6u
/** Po ilu epokach bez GSV dany system przestaje sie liczyc do stanu nieba. */
#define GNSS_NMEA_SKY_STALE    10u
/** Najwiecej satelitow zapamietanych z jednej serii GSV (jednego systemu). */
#define GNSS_NMEA_SATS_PER_SYS 16u
/** Najwiecej satelitow uzytych zapamietanych z GSA jednej epoki. */
#define GNSS_NMEA_USED_MAX     48u
/** Dlugosc bufora wersji modulu (PMTK705 Rel_String, z '\0'). */
#define GNSS_NMEA_VERSION_MAX  32u
/** Pseudo-numer komendy w potwierdzeniu "$PQJAM,W,OK|ERROR". */
#define GNSS_ACK_PQJAM         1001u

/** Systemy satelitarne: numeracja System ID NMEA 4.10, SBAS = 6. */
enum {
    GNSS_SYS_UNKNOWN = 0,
    GNSS_SYS_GPS     = 1,
    GNSS_SYS_GLONASS = 2,
    GNSS_SYS_GALILEO = 3,
    GNSS_SYS_BDS     = 4,
    GNSS_SYS_QZSS    = 5,
    GNSS_SYS_SBAS    = 6,
    GNSS_SYS_COUNT   = 7,
};

#define GNSS_ELEV_NONE  (-128)
#define GNSS_AZ_NONE    0xFFFFu

/** Satelita z GSV. */
typedef struct {
    uint16_t az;            /**< azymut, deg; GNSS_AZ_NONE = brak           */
    uint8_t  sys;           /**< GNSS_SYS_*                                 */
    uint8_t  prn;           /**< numer w systemie (numeracja NMEA)          */
    int8_t   elev;          /**< elewacja, deg; GNSS_ELEV_NONE = brak       */
    uint8_t  cn0;           /**< C/N0, dB-Hz; 0 = nie sledzony              */
} gnss_sat_t;

/** Satelita uzyty w rozwiazaniu (GSA). */
typedef struct {
    uint8_t sys;
    uint8_t prn;
} gnss_used_t;

/** Typ rozwiazania — kodowanie wielkosci FIX_TYPE (0x57). */
enum {
    GNSS_FIX_NONE = 0,
    GNSS_FIX_2D   = 1,
    GNSS_FIX_3D   = 2,
    GNSS_FIX_DGPS = 3,
};

/** Migawka jednej epoki rozwiazania. */
typedef struct {
    uint32_t unix_s;        /**< czas UTC epoki (z RMC), s od 1970-01-01   */
    uint16_t ms;            /**< milisekundy czasu epoki                    */
    bool     time_valid;    /**< RMC ze statusem 'A' i pelna data           */

    bool     pos_valid;     /**< pozycja obecna (RMC 'A' albo GGA jakosc>0) */
    int32_t  lat_e7;        /**< szerokosc, 1e-7 deg, + = polnoc            */
    int32_t  lon_e7;        /**< dlugosc, 1e-7 deg, + = wschod              */

    bool     alt_valid;
    int32_t  alt_msl_cm;    /**< wysokosc nad geoida, 0.01 m (GGA)          */
    int32_t  geoid_sep_cm;  /**< separacja geoidy, 0.01 m (GGA)             */
    int32_t  alt_ell_cm;    /**< wysokosc nad elipsoida = msl + separacja   */

    uint16_t speed_cms;     /**< predkosc nad ziemia, 0.01 m/s              */
    bool     course_valid;
    uint16_t course_cdeg;   /**< kurs nad ziemia, 0.01 deg, 0..35999        */

    uint8_t  sats_used;     /**< satelity uzyte (GGA)                       */
    uint8_t  gga_quality;   /**< 0 brak, 1 GPS, 2 DGPS/SBAS, 6 szacowanie   */
    uint8_t  gsa_mode;      /**< 0 nieznany, 1 brak, 2 = 2D, 3 = 3D         */
    uint16_t hdop_c;        /**< HDOP x100 (0 = brak)                       */
    uint16_t pdop_c;        /**< PDOP x100 (0 = brak)                       */
    uint16_t vdop_c;        /**< VDOP x100 (0 = brak)                       */

    uint8_t  fix_type;      /**< GNSS_FIX_* (kodowanie FIX_TYPE)            */
} gnss_fix_t;

/** Stan nieba z GSV, sumowany po systemach. */
typedef struct {
    uint8_t in_view;        /**< satelity widoczne                          */
    uint8_t tracked;        /**< satelity sledzone (SNR > 0)                */
    uint8_t cn0_max;        /**< najwyzszy C/N0, dB-Hz                      */
    uint8_t cn0_avg;        /**< sredni C/N0 satelitow sledzonych, dB-Hz    */
    uint8_t cn0_top4;       /**< sredni C/N0 czterech najsilniejszych       */
} gnss_sky_t;

/** Liczniki diagnostyczne strumienia. */
typedef struct {
    uint32_t lines_ok;      /**< linie z poprawna suma, rozpoznane          */
    uint32_t lines_ignored; /**< poprawna suma, zdanie nieobslugiwane       */
    uint32_t err_checksum;  /**< zla suma kontrolna                         */
    uint32_t err_format;    /**< brak sumy, zle pole, znak spoza ASCII      */
    uint32_t err_overflow;  /**< linia dluzsza niz GNSS_NMEA_LINE_MAX       */
    uint32_t fixes;         /**< opublikowane migawki                       */
    uint32_t bytes;         /**< bajty podane parserowi                     */
} gnss_nmea_counters_t;

/** Akumulator GSV jednego systemu. */
typedef struct {
    uint8_t  expect_next;   /**< numer oczekiwanego zdania serii, 0 = brak  */
    uint8_t  total;
    uint8_t  in_view;
    uint8_t  tracked, cn0_max;
    uint16_t cn0_sum;
    /* ostatnia kompletna seria */
    bool     have;
    uint32_t epoch;         /**< nr epoki, w ktorej seria sie zakonczyla    */
    uint8_t  c_in_view, c_tracked, c_cn0_max;
    uint16_t c_cn0_sum;
    /* satelity: seria w budowie i ostatnia kompletna */
    gnss_sat_t w_sat[GNSS_NMEA_SATS_PER_SYS];
    uint8_t    w_n;
    gnss_sat_t c_sat[GNSS_NMEA_SATS_PER_SYS];
    uint8_t    c_n;
} gnss_nmea_gsv_t;

/** Stan parsera — przydzielany przez wywolujacego, bez alokacji. */
typedef struct {
    char     line[GNSS_NMEA_LINE_MAX + 1u];
    uint16_t len;
    bool     in_line;       /**< od '$' do konca linii                      */
    bool     discard;       /**< biezaca linia odrzucona (przepelnienie)    */

    gnss_fix_t work;        /**< epoka w budowie                            */
    uint32_t work_tod_ms;   /**< czas dnia epoki w budowie                  */
    uint8_t  work_have;     /**< bity GNSS_NMEA_HAVE_*                      */

    gnss_fix_t fix;         /**< ostatnia opublikowana migawka              */
    bool     fix_new;
    uint32_t epoch;         /**< licznik opublikowanych epok                */

    uint32_t rmc_count;     /**< przyjete zdania RMC (opoznienie wzgl. PPS) */

    gnss_nmea_gsv_t gsv[GNSS_NMEA_TALKERS];
    gnss_sky_t sky;

    /* satelity uzyte: GSA epoki w budowie i poprzedniej (kompletnej) */
    gnss_used_t used_work[GNSS_NMEA_USED_MAX];
    uint8_t     nused_work;
    gnss_used_t used[GNSS_NMEA_USED_MAX];
    uint8_t     nused;
    bool        used_have;

    /* GBS: oczekiwany blad pozycji, 0.01 m */
    bool     gbs_have;
    uint32_t gbs_count;
    uint32_t gbs_lat_cm, gbs_lon_cm, gbs_alt_cm;

    uint16_t ack_cmd;       /**< ostatnie PMTK001 (albo GNSS_ACK_PQ*): komenda */
    uint8_t  ack_flag;      /**< 0 bledna, 1 nieobslugiwana, 2 nieudana, 3 OK */
    bool     ack_new;
    bool     startup_seen;  /**< PMTK010 — modul wystartowal                */
    uint32_t startup_count; /**< liczba komunikatow PMTK010,001             */

    char     version[GNSS_NMEA_VERSION_MAX];   /**< PMTK705 Rel_String      */
    bool     version_have;
    uint8_t  easy;          /**< PMTK869: bit7 wlaczone, bity 0-1 dni       */
    bool     easy_have;
    uint8_t  jam;           /**< PMTKSPF: stan zaklocen                     */
    bool     jam_have;

    gnss_nmea_counters_t cnt;
} gnss_nmea_t;

void   gnss_nmea_init(gnss_nmea_t *p);

/** Podaje bajty odebrane z UART (dowolnie podzielone). */
void   gnss_nmea_feed(gnss_nmea_t *p, const uint8_t *data, size_t n);

/** Przetwarza jedna pelna linie (bez "\r\n"). Zwraca true, gdy rozpoznana. */
bool   gnss_nmea_process_line(gnss_nmea_t *p, const char *line, size_t len);

/** Pobiera nowa migawke; false, gdy od ostatniego pobrania nie bylo nowej. */
bool   gnss_nmea_take_fix(gnss_nmea_t *p, gnss_fix_t *out);

/** Pobiera nowe potwierdzenie PMTK001. */
bool   gnss_nmea_take_ack(gnss_nmea_t *p, uint16_t *cmd, uint8_t *flag);

/**
 * Lista satelitow z ostatnich kompletnych serii GSV (systemy nieprzeterminowane),
 * z flaga uzycia wg GSA. Zwraca liczbe rekordow (<= max).
 */
size_t gnss_nmea_sats(const gnss_nmea_t *p, gnss_sat_t *out, bool *used, size_t max);

/** Liczba satelitow uzytych (GSA poprzedniej epoki) w podziale na systemy. */
void   gnss_nmea_used_by_sys(const gnss_nmea_t *p, uint8_t out[GNSS_SYS_COUNT]);

/**
 * Sklada zdanie do wyslania: "$" + body + "*HH\r\n" + '\0'.
 * @return dlugosc bez '\0'; 0, gdy bufor za maly albo body zawiera '$'/'*'.
 */
size_t gnss_nmea_build(char *out, size_t cap, const char *body);

/** Dni od 1970-01-01 dla daty kalendarza gregorianskiego. */
int32_t gnss_nmea_days_from_civil(int32_t y, uint32_t m, uint32_t d);

#ifdef __cplusplus
}
#endif

#endif /* GNSS_NMEA_H */
