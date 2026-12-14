# ADR 0008 — Diagnostyka i konfiguracja odbiornika GNSS

**Stan:** przyjęta
**Data:** 2026-12-14
**Dotyczy:** `device.yaml` (komendy 0x86–0x88, parametry `GNSS_*`),
moduły `gnss_nmea`, `gnss_port`, `gnss_cfg`, `gnss_diag`, `node_sensors`,
`wsc_app`, obraz `app-v0.3-build5`

## Kontekst

Odbiór E2 oraz etapy E3 i E4 wymagają oceny odbiornika L76-L z samej
magistrali, bez programatora SWD. Do oceny należą:

- czy moduł pracuje i przyjmuje konfigurację;
- jakość odbioru: antena, jej położenie, zakłócenia;
- zachowanie impulsu PPS.

Otwarte pozostaje zagadnienie z E1: odchyłka zegara MCU (hipoteza MSIPLL,
−576 ppm) i przyporządkowanie zdania NMEA do zbocza PPS
([ADR 0002](0002-realizacja-wzorca-czasu.md)).

Obraz build 4 udostępnia `READ_FIX`, `GET_SKY`, `GET_GNSS_TIME`,
`GNSS_RESTART` i `SENSOR_FAULT` przy braku NMEA. Liczniki parsera, okres PPS
i potwierdzenia PMTK są w węźle, ale nie wychodzą na magistralę. Parametry
odbiornika (0x10, 0x12–0x18) zaplanowano na E3. Moduł nie jest konfigurowany.

Źródło składni komend: Quectel *Lx0&Lx6&LC86L&LG77L GNSS Protocol
Specification* V2.1 (2022-04-01). Ustalenia z tego dokumentu dla L76-L:

- konstelacje GPS, GLONASS, Galileo, BDS i QZSS. PMTK353 nie pozwala
  łączyć BDS z GLONASS ani z Galileo;
- zdania domyślne: RMC, GGA, GSV, GSA, VTG, GLL i GBS. GBS niesie
  oczekiwany błąd szerokości, długości i wysokości. Zdania GST nie ma;
- `$GPTXT ... ANTSTATUS` nie jest obsługiwane na L76-L. Stanu anteny nie
  da się odczytać;
- PMTK285 (konfiguracja PPS) wymaga łącza co najmniej 19 200 bit/s;
- PMTK251 zmienia prędkość łącza do pełnego zimnego startu albo trybu
  Standby. Reset MCU jej nie zmienia;
- dostępne są PMTK886 (tryb nawigacji), PMTK286 (AIC), PMTK386 (próg
  statyczny), PMTK311 (maska elewacji), PMTK605/705 (wersja),
  PMTK869 (EASY), PQJAM i PMTKSPF (wykrywanie zakłóceń).

Strumień przy trzech konstelacjach (RMC, GGA, 2–3 × GSA, 8–10 × GSV, VTG,
GLL, GBS) to około 1000 B na epokę. Łącze 9600 bit/s przenosi 960 B/s,
więc jest przepełnione. Seria zdań przechodzi wtedy na następną sekundę,
co psuje przyporządkowanie epoki do PPS.

## Rozważane warianty

1. **Surowe NMEA przez CAN.** Odrzucone: przepustowość magistrali, a host
   musiałby parsować NMEA.
2. **Wskaźniki jakości jako kanały telemetrii.** Wymagają nowych wielkości
   w rejestrze CanBusCommon. Operator na razie nie akceptuje rozszerzenia
   standardu. Odłożone.
3. **Komendy własne węzła i parametry konfiguracji modułu**, wszystko
   w zakresie DEVICE SPECIFIC. Wybrane.

## Decyzja

1. **`GET_GNSS_DIAG` (0x86), `STREAM` 48 B.** Układ jest w `device.yaml`.
   Zawartość:

   | Grupa | Pola |
   |---|---|
   | stan | flagi (NMEA, PPS, rozwiązanie ważne, konfiguracja potwierdzona, konfiguracja z błędem, GBS bieżące, stan zakłóceń znany, wersja znana), typ rozwiązania |
   | niebo | satelity użyte / widoczne / śledzone, użyte w podziale na systemy, C/N0 maksymalne, średnie i średnie czterech najsilniejszych, stan zakłóceń, PDOP/HDOP/VDOP |
   | dokładność | błąd poziomy i pionowy z GBS w cm (poziomy = √(lat² + lon²)) |
   | dostępność | TTFF, utraty rozwiązania, odsetek epok z ważnym rozwiązaniem |
   | PPS | odchyłka zegara MCU w 0,1 ppm (okno 16 okresów), rozrzut okresu, zgubione impulsy, opóźnienie końca RMC względem zbocza |
   | łącze | prędkość, zajętość w %, błędy NMEA i UART, komendy nieudane, restarty modułu, stan EASY |

   Odchyłka zegara jest ujemna, gdy zegar MCU jest wolniejszy od PPS.
   Rozstrzyga ona hipotezę MSIPLL bez osobnego pomiaru. Opóźnienie RMC
   rozstrzyga przyporządkowanie z ADR 0002.

2. **`GET_SATS` (0x87), `STREAM`.** Jeden rekord 6 B na segment, wzorem
   `READ_SENSOR`:
   - system i flaga „użyty”;
   - PRN;
   - elewacja i azymut;
   - C/N0.

   Flaga „użyty” pochodzi z GSA poprzedniej epoki. GSA bieżącej epoki
   przychodzą po publikacji migawki, więc lista jest kompletna dopiero na
   początku następnej. System satelity ustala System ID z GSA. Gdy go nie
   ma, decyduje talker i zakres numerów (numeracja MTK: 65–99 GLONASS,
   193–202 QZSS, 301–336 Galileo).

3. **`GET_GNSS_INFO` (0x88), `STREAM` 40 B.** Zawiera:
   - prędkość łącza;
   - stan automatu konfiguracji;
   - maski pozycji konfiguracji: potwierdzone, nieobsługiwane, nieudane;
   - wersję oprogramowania modułu (PMTK705).

4. **Łącze i konfiguracja (`gnss_cfg`).** Automat w pętli głównej:
   1. Szuka prędkości modułu, po 1,2 s na każdą. Kolejność: zadana
      `GNSS_BAUD`, 9600, pozostałe.
   2. Przestawia moduł na prędkość zadaną (PMTK251, do trzech prób).
   3. Wysyła konfigurację, każdą komendę z oczekiwaniem na potwierdzenie
      (do trzech prób po 1 s).

   Konfiguracja jest wysyłana:
   - przy każdym starcie;
   - po zmianie parametru;
   - po komunikacie startu modułu (PMTK010,001);
   - po `GNSS_RESTART`.

   Utrata linii na 3 s wraca do szukania prędkości, bo pełny zimny start
   przywraca w module 9600. Źródłem prawdy jest NVM węzła. Polecenia PQ
   węzeł wysyła bez zapisu w pamięci modułu.

   Konfiguracja obejmuje:
   - PMTK314: zdania RMC, GGA, GSA, GSV i GBS, bez VTG i GLL, których węzeł
     nie używa;
   - PMTK353 i PMTK352: konstelacje;
   - PMTK313: SBAS;
   - PMTK886: tryb nawigacji;
   - PMTK286: AIC;
   - PMTK386: próg statyczny;
   - PMTK285: PPS z impulsem 100 ms, tylko przy łączu ≥ 19 200 bit/s;
   - PMTK311: maska elewacji;
   - PQJAM: włączenie wykrywania zakłóceń;
   - zapytania PMTK869 (EASY) i PMTK605 (wersja).

5. **Parametry.** Odsłonięte z E3: `GNSS_CONSTELLATIONS` (0x12), `GNSS_SBAS`
   (0x13), `GNSS_MIN_SATS` (0x15) i `GNSS_MAX_HDOP` (0x16).

   Maska `GNSS_CONSTELLATIONS` dostaje nowe znaczenie bitów: GPS, GLONASS,
   Galileo, BDS, QZSS. Domyślnie 0x17, czyli GPS, GLONASS, Galileo i QZSS.
   Zakazane połączenia z BDS dają `ERR_OUT_OF_RANGE`. Ta sama kontrola
   działa przy wczytaniu z NVM.

   Nowe parametry:

   | Id | Nazwa | Polecenie | Wartość domyślna |
   |---|---|---|---|
   | 0x1A | `GNSS_NAV_MODE` | PMTK886 | 0, normalny |
   | 0x1B | `GNSS_AIC` | PMTK286 | 0, jak w module |
   | 0x1C | `GNSS_STATIC_NAV` | PMTK386 | 0, wyłączony |
   | 0x1D | `GNSS_PPS_MODE` | PMTK285 | 2, tylko przy rozwiązaniu 3D |
   | 0x1E | `GNSS_ELEV_MASK` | PMTK311 | 5° |
   | 0x1F | `GNSS_BAUD` | PMTK251 | 2, czyli 38 400 bit/s |

   Uzasadnienie wartości domyślnych:
   - **`GNSS_STATIC_NAV`:** moduł domyślnie ma 0,4 m/s. Węzeł sam uśrednia
     pozycję w spoczynku, a zamrażanie pozycji w module zaciemniałoby ocenę
     rozrzutu.
   - **`GNSS_PPS_MODE`:** wzorzec czasu nie powinien brać impulsu
     z odbiornika bez rozwiązania 3D.
   - **`GNSS_BAUD`:** 38 400 bit/s daje czterokrotny zapas nad strumieniem
     i spełnia warunek PMTK285.

   `EN_GNSS`, `GNSS_POWER_POLICY` i uśrednianie zostają w E3.

6. **Ważność rozwiązania.** Pozycja, wysokość, prędkość, kurs i flaga
   `VALID` w `READ_FIX` wymagają rozwiązania z co najmniej `GNSS_MIN_SATS`
   satelitami i HDOP nie większym niż `GNSS_MAX_HDOP`. Kanały `SATELLITES`,
   `HDOP` i `FIX_TYPE` pozostają ważne przy świeżej migawce.

7. **Okres karencji czujnika GNSS** rośnie z 3 s do 5 s, bo obejmuje
   szukanie prędkości łącza.

8. **Liczniki diagnostyki** zeruje `CLEAR_COUNTERS`. TTFF się nie zeruje:
   liczy się od startu węzła albo od `GNSS_RESTART`. Moduł bez zasilania
   podtrzymania nie traci rozwiązania przy resecie samego MCU, więc TTFF po
   takim resecie jest krótki.

Autotest odbiornika w `SELF_TEST` (PMTK000) odrzucono. Zmieniałby
znaczenie wspólnego pola `POST_MASK`, a oczekiwanie na odpowiedź modułu
blokowałoby obsługę magistrali. Tę samą informację dają flagi NMEA
i konfiguracji w `GET_GNSS_DIAG`.

## Konsekwencje

- **Obraz `app-v0.3-build5`** zamyka E2 zamiast build 4. Parametrów jest 40,
  a nie 34, więc pierwszy start przywraca wartości domyślne wraz
  z kalibracją. Build 4 służy tylko do szybkiej próby: wgranie
  i `canconf full`. Kalibracja torów zasilania i doba pracy odbywają się na
  build 5.
- **Rozmiar:** kod rośnie o 6,7 KB (45,7 KB), RAM o 2,3 KB (7,3 KB).
  `.noinit` leży nadal powyżej obszaru RAM bootloadera.
- **Zgłoszenie do CanSensorHub:** zakładka diagnostyki z tabelą wskaźników,
  wykres polarny nieba z `GET_SATS` i edycja nowych parametrów.
- **Wartości do sprawdzenia na module.** Nie są pewne:
  - czy L76-L obsługuje PMTK285 i PQJAM;
  - czy podaje System ID w GSA;
  - czy wysyła PMTKSPF.

  Wynik widać w masce `CFG_UNSUPPORTED` oraz w flagach `JAM_KNOWN` i `GBS`.
  Pozycja nieobsługiwana nie blokuje pozostałych.
- **PMTK286 (AIC):** producent zaleca przed nim zimny start. Węzeł go nie
  wymusza. Po włączeniu AIC warto wykonać `GNSS_RESTART` typu 3.
- **E3 się skraca:** zostaje polityka trybów, uśrednianie, zdarzenia
  `FIX_ACQUIRED` / `FIX_LOST` i pomiar TTFF w obudowie.
- **Telemetria okresowa wskaźników jakości** (wariant 2) zostaje do
  ewentualnej decyzji o rozszerzeniu rejestru CanBusCommon.
