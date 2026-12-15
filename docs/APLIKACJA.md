# Aplikacja CanGnssNode — opis oprogramowania

Dokument opisuje aplikację węzła w stanie bieżącego etapu: budowę, sekwencję
startu, protokół widoczny na magistrali, rozmieszczenie pamięci i mechanizmy
niezawodności. Decyzje uzasadniają ADR-y w [adr/](adr/), a kolejność etapów
określa [PLAN.md](PLAN.md) §7.

**Stan:** etap E2, obraz `app-v0.4` build 7. Protokół: CanBusCommon profil 2,
rewizja 2.3, `DEVICE_TYPE` 0x0003, adres domyślny 0x20.

## 1. Budowa

Warstwa aplikacji ma układ aplikacji MPSWP
([ADR 0005](adr/0005-baza-aplikacji-mpswp.md)). Moduły `wsc_*` pochodzą ze
wspólnej bazy firmware `common/platforms/st/stm32l4/firmware` (ADR 0011
i 0012 CanBusCommon, [ADR 0007](adr/0007-migracja-rewizja-2-2.md),
[ADR 0009](adr/0009-rewizja-2-3-struktura-platformowa.md)) i nie mają kopii w `Core/`.
Projekt CubeIDE kompiluje je przez folder połączony `Core/WscSrc`, a
konfigurację płytki daje `Core/Inc/wsc_port.h`. Moduły `node_*` i `gnss_*`
są właściwe dla tego węzła, a `wsc_app` jest jego warstwą aplikacji.

| Moduł | Rola | Pochodzenie |
|---|---|---|
| `wsc_app` | rozdzielnik komend, zadania cykliczne, start, pętla główna | układ wg MPSWP, treść własna |
| `wsc_can` | kolejki CAN, filtry NODE / 0xFF, liczniki, odzysk po bus-off | `common/…/firmware` |
| `wsc_clock` | LSE (bypass z MFP MCP79410) i autotrim MSI | `common/…/firmware` |
| `wsc_mcp79410` | RTC: start, wyjście 32,768 kHz, czas | `common/…/firmware` |
| `wsc_config`, `wsc_nvm_flash` | parametry z `device.yaml`, zapis w ostatniej stronie flash; zakresy w dziedzinie typu | `common/…/firmware` |
| `wsc_safety` | obsługa wyjątków CPU, rekord usterek w `.noinit`, PVD, zapas stosu | `common/…/firmware` |
| `wsc_watchdog` | IWDG, 4 s | `common/…/firmware` |
| `wsc_sched` | planista zadań cyklicznych | `common/…/firmware` |
| `wsc_selftest` | POST i autotest okresowy, CRC wobec metadanych bootloadera | `common/…/firmware` |
| `wsc_status` | obraz `GET_STATUS`, alarm krytyczny; stan czujników i ADC podaje `wsc_app` | `common/…/firmware` |
| `wsc_timesync` | odbiorca `SET_TIME_SYNC` (zdolność `TIME_SYNC`) | `common/…/firmware` (z `node_timesync` tego węzła) |
| `wsc_cal` | silnik `CAL_POINT` / `CAL_DATE` | `common/…/firmware` |
| `node_cal` | porty `wsc_cal`: okno toru, czas RTC, przeładowanie korekcji | własny ([ADR 0007](adr/0007-migracja-rewizja-2-2.md)) |
| `node_sensors` | stan czujników, kanały telemetrii, odczyty `READ_SENSOR` | własny |
| `node_adc` | napięcie i prąd zasilania z kalibracją i oknem kalibracyjnym, VDDA, temperatura MCU | własny ([ADR 0006](adr/0006-kalibracja-torow-mcu.md)) |
| `gnss_port`, `gnss_nmea` | NMEA po USART2 (DMA), PPS na TIM2_CH2, PMTK; statystyka PPS, opóźnienie RMC, zajętość łącza, ważność rozwiązania | własny |
| `gnss_cfg` | szukanie prędkości łącza, PMTK251, konfiguracja L76-L z parametrów węzła | własny ([ADR 0008](adr/0008-diagnostyka-i-konfiguracja-gnss.md)) |
| `gnss_diag` | ładunki `GET_GNSS_DIAG`, `GET_SATS`, `GET_GNSS_INFO` | własny ([ADR 0008](adr/0008-diagnostyka-i-konfiguracja-gnss.md)) |
| `protocol_gen` | tablice i stałe z `device.yaml` | generowany (`common/protocol/generate.py`) |

## 2. Start

Kolejność w `wsc_app_init()`, wywoływanej po inicjalizacji peryferiów
CubeMX:

1. `wsc_safety_early_init`:
   - pułapka dzielenia przez zero;
   - osobne procedury obsługi wyjątków;
   - malowanie stosu;
   - PVD na progu ok. 2,9 V;
   - odczyt rekordu usterek i licznik startów.
2. POST (`wsc_selftest_post`):
   - test marszowy SRAM2 i bufora w SRAM1;
   - CRC32 obrazu wobec metadanych bootloadera;
   - wzorzec CRC całego obszaru programu;
   - ścieżka ALU;
   - zakres zegara.
3. Przyczyna resetu z `RCC_CSR`, a potem skasowanie flag. Bootloader flag
   nie kasuje, bo przechodzi do aplikacji skokiem, bez resetu.
4. Parametry z NVM. Gdy brak ważnej strony albo którakolwiek wartość jest
   spoza zakresu (§5), wartości domyślne. Okno startowe statusu, adres
   węzła z `NODE_ID`, transceiver w trybie normalnym, terminacja według
   `CAN_TERMINATION`.
5. MCP79410: start oscylatora i wyjście 32,768 kHz. Potem LSE w trybie
   bypass i autotrim MSI (MSIPLL).
6. Sonda FXOS8700CQ: zasilenie, `WHO_AM_I`, wyłączenie. Do etapu E5 IMU
   pozostaje bez zasilania.
7. Start ADC, portów kalibracji, portu GNSS z progami ważności rozwiązania,
   automatu łącza i konfiguracji GNSS (§4.8), odbiorcy osi czasu i CAN
   z filtrami na własny adres i 0xFF.
8. Zdarzenie `BOOT`, a po nim `SENSOR_FAULT` dla czujnika zadeklarowanego,
   który nie odpowiada.
9. Zadania cykliczne, a na końcu watchdog: po wszystkich operacjach
   blokujących.

## 3. Pętla główna i zadania

Każda iteracja `wsc_app_run()` wykonuje kolejno:

- odświeżenie watchdoga;
- kontrolę i odzysk CAN;
- obsługę żądań;
- `gnss_port_poll`, `gnss_cfg_run`, `node_sensors_run`, `wsc_timesync_run`;
- odświeżenie statusu co 200 ms;
- nadawanie;
- planistę zadań.

Przy `LOW_POWER` = 1 rdzeń zasypia (`WFI`) do najbliższego przerwania.
Przerwania budzące to: SysTick co 1 ms, CAN, DMA i PPS.

| Zadanie | Okres | Treść |
|---|---|---|
| telemetria | `TELEMETRY_PERIOD` (2000 ms) | kanały aktywne. Przy pierwszym wywołaniu najpierw sondowanie konfliktu adresów |
| HEARTBEAT | `HEARTBEAT_PERIOD` (10 000 ms) | diagnostyka cykliczna; dokończenie autotrimu, gdy LSE pojawiło się później |
| autotest | 2000 ms | porcja CRC obszaru programu (4096 słów), test bufora RAM, licznik korekt ECC |
| pomiar ADC | `MEASURE_PERIOD` (1000 ms) | sekwencja 4 kanałów, 16× nadpróbkowanie |

**Konflikt adresów.** Przed pierwszą telemetrią węzeł wysyła `PING` pod
własny adres i przez 250 ms czeka na odpowiedź. Odpowiedź oznacza inny
węzeł o tym samym adresie. Węzeł nadaje wtedy `ADDR_CONFLICT`, ustawia
flagę w `GET_STATUS_EXT` i wstrzymuje telemetrię. Komendy obsługuje dalej.
Adresu nie zmienia samoczynnie.

## 4. Protokół

### 4.1 Zdolności

`CAPABILITIES` = **0x004237FF**. Zgłoszone są wyłącznie zdolności
zaimplementowane w obrazie:

| Zgłoszone | Bity |
|---|---|
| `TELEMETRY`, `SENSORS`, `PARAMS_NV`, `RTC`, `BOOTLOADER`, `TIME_SYNC`, `LIST_PARAMS`, `LIST_CHANNELS`, `COUNTERS`, `SELF_TEST`, `CAL_LOCK`, `ADDR_CONFLICT_DETECT`, `STATUS_EXT`, `GNSS`, `CAL_POINT` | 0–10, 12, 13, 17, 22 |

| Niezgłoszone | Kiedy dojdzie |
|---|---|
| `TIME_SOURCE` (bit 20) | E4 |
| `TIME_SYNC_PRECISE` (bit 21) | E4b |
| `RANGE_LIMITS`, `SENSOR_FUSION`, `OUTPUTS`, `DISPLAY` | nie dotyczą węzła |

Pełny zestaw docelowy z `device.yaml` to 0x005237FF.

### 4.2 Komendy

| Opcode | Komenda | Odpowiedź |
|---|---|---|
| 0x00 | `PING` | OK |
| 0x01 | `GET_INFO` | `STREAM` 28 B |
| 0x02 | `READ_AVG` | flagi + wartość; kanał spoza listy → `ERR_BAD_PARAM` |
| 0x03 | `READ_SENSOR` | `STREAM`, rekordy 6 B; czujnik nieobecny lub w awarii → `ERR_SENSOR_ABSENT`; bez danych → `ERR_NOT_READY` |
| 0x04 | `READ_PARAM` | wartość według typu; parametr nieodsłonięty → `ERR_BAD_PARAM` |
| 0x05 | `WRITE_PARAM` | szczegóły pod tabelą |
| 0x06 | `LIST_SENSORS` | `STREAM`, rekordy 2 B |
| 0x07 | `SAVE_CONFIG` | OK; błąd zapisu → `ERR_BUSY` i flaga `NVM_ERROR` |
| 0x08 | `LOAD_DEFAULTS` | bajt 0x5A; parametry działające w biegu stosowane od razu |
| 0x09 | `GET_TIME` | 7 B binarnie z MCP79410 |
| 0x0A | `SET_TIME` | 7 B; pola poza zakresem → `ERR_OUT_OF_RANGE` |
| 0x0B | `GET_STATUS` | 7 B |
| 0x0C | `RESET` | bajt 0xA5; OK, reset po 60 ms |
| 0x0D | `ENTER_BOOTLOADER` | bajt 0xB0; OK, znacznik w SRAM2, reset po 200 ms |
| 0x12 | `GET_CAPABILITIES` | u32 |
| 0x13 | `LIST_PARAMS` | `STREAM`, rekordy 3 B, tylko parametry odsłonięte |
| 0x14 | `LIST_CHANNELS` | `STREAM`, rekordy 2 B, bit 0 = kanał aktywny |
| 0x15 | `SET_TIME_SYNC` | bez odpowiedzi (§4.6) |
| 0x16 | `GET_COUNTERS` | `STREAM` 16 B |
| 0x20 | `GET_STATUS_EXT` | `STREAM` 13 B |
| 0x21 | `SELF_TEST` | OK + maska wyników (jak POST) |
| 0x22 | `CLEAR_COUNTERS` | OK |
| 0x23 | `CAL_POINT` | punkt kalibracji toru zasilania (§4.7) |
| 0x80 | `READ_FIX` | `STREAM` 32 B; bez epoki → `ERR_NOT_READY` |
| 0x81 | `GET_GNSS_TIME` | 7 B: UNIX, ms, jakość |
| 0x82 | `GET_SKY` | `STREAM` 8 B |
| 0x83 | `GNSS_RESTART` | bajt 0xC5, typ 1–4 (PMTK101–104); TTFF od nowa, konfiguracja wysyłana ponownie |
| 0x86 | `GET_GNSS_DIAG` | `STREAM` 48 B (§4.8) |
| 0x87 | `GET_SATS` | `STREAM`, rekord 6 B na segment; bez stanu nieba → `ERR_NOT_READY` (§4.8) |
| 0x88 | `GET_GNSS_INFO` | `STREAM` 40 B (§4.8) |
| pozostałe | — | `ERR_UNKNOWN_CMD`, w tym `MAG_CAL` (E5), dawny `CAL_POINT` 0x85, opcode'y wycofane 0x0E–0x11 i zakres bootloadera 0x70–0x7F |

`WRITE_PARAM` (0x05) odrzuca zapis w tej kolejności:

- `ERR_BAD_PARAM` — parametr nieodsłonięty albo za krótki ładunek;
- `ERR_READONLY` — parametr tylko do odczytu albo parametr kalibracyjny
  przy `CAL_LOCK` = 1;
- `ERR_OUT_OF_RANGE` — wartość spoza min–max albo niedozwolona maska
  `GNSS_CONSTELLATIONS` (BDS razem z GLONASS lub Galileo, sam QZSS).

Po udanym zapisie węzeł:

1. odpowiada z dotychczasowego adresu;
2. stosuje parametr;
3. nadaje `CONFIG_CHANGED`.

Odpowiedzi `STREAM` powtarzają `ARG` żądania. Segmenty pośrednie transferów
rekordowych niosą całkowitą liczbę rekordów, a transferów bez rekordów —
pełne 7 B.

### 4.3 Parametry

Wartości wszystkich 40 parametrów z `device.yaml` są w NVM. Na magistrali
odsłonięte są te, których funkcja jest częścią obrazu
([ADR 0005](adr/0005-baza-aplikacji-mpswp.md) pkt 4):

| Id | Parametr | Działanie w obrazie E2 |
|---|---|---|
| 0x01 | `NODE_ID` | adres od razu po odpowiedzi |
| 0x02 | `TELEMETRY_PERIOD` | okres zadania telemetrii |
| 0x03 | `MEASURE_PERIOD` | okres pomiaru ADC; okno startowe statusu = 2 okresy, nie mniej niż 5 s |
| 0x04 | `CAN_TERMINATION` | rezystor 120 Ω (PA10) |
| 0x07 | `LOW_POWER` | `WFI` w pętli głównej |
| 0x09 | `CAL_LOCK` | blokada zapisu parametrów kalibracyjnych (domyślnie 1) |
| 0x0A | `HEARTBEAT_PERIOD` | okres HEARTBEAT |
| 0x0D | `CAL_DATE` | czas UNIX ostatniej kalibracji; wpisuje go `CAL_POINT` |
| 0x34–0x35 | `CAL_VIN_C0`, `CAL_VIN_C1` | `V = c1 · V_nom + c0` w kanale `SUPPLY_VOLTAGE` |
| 0x36–0x37 | `CAL_ISENS_C0`, `CAL_ISENS_C1` | `I = c1 · I_nom + c0` w kanale `SUPPLY_CURRENT` |
| 0x12 | `GNSS_CONSTELLATIONS` | PMTK353 i PMTK352; bity GPS, GLONASS, Galileo, BDS, QZSS; domyślnie 0x17 |
| 0x13 | `GNSS_SBAS` | PMTK313 |
| 0x15 | `GNSS_MIN_SATS` | próg ważności rozwiązania (pozycja, `READ_FIX` `VALID`) |
| 0x16 | `GNSS_MAX_HDOP` | próg ważności rozwiązania |
| 0x1A | `GNSS_NAV_MODE` | PMTK886: normalny, fitness, lotniczy, balon, stacjonarny |
| 0x1B | `GNSS_AIC` | PMTK286 |
| 0x1C | `GNSS_STATIC_NAV` | PMTK386, cm/s; domyślnie 0 (wyłączony) |
| 0x1D | `GNSS_PPS_MODE` | PMTK285, impuls 100 ms; domyślnie 2 (tylko 3D) |
| 0x1E | `GNSS_ELEV_MASK` | PMTK311; domyślnie 5° |
| 0x1F | `GNSS_BAUD` | PMTK251; domyślnie 2 (38 400 bit/s) |

Zmiana parametru GNSS wysyła konfigurację do modułu ponownie (§4.8).

Parametry odsłaniane w kolejnych etapach:

| Etap | Parametry |
|---|---|
| E3 | 0x10, 0x14, 0x17, 0x18: aktywacja odbiornika, polityka trybów, uśrednianie |
| E4 | 0x0B, 0x0C, 0x19: wzorzec czasu |
| E5 | 0x11, 0x20–0x25, 0x30–0x33: IMU, kompas, orientacja montażu |

Zmiana parametru działa od razu. Trwała jest dopiero po `SAVE_CONFIG`.

### 4.4 Telemetria

Ramka 8 B:

| Pole | Treść |
|---|---|
| `seq` | licznik liczony według pozycji kanału |
| flagi | `VALID`, liczba źródeł = 1 |
| wartość | i32 |
| `qual` | 0 |

| Kanał | Wielkość | Jednostka | Uwagi |
|---|---|---|---|
| 0x50–0x51 | `LATITUDE`, `LONGITUDE` | 1e-7° | `VALID` przy migawce młodszej niż 3 s, spełniającej `GNSS_MIN_SATS` i `GNSS_MAX_HDOP` (także `ALTITUDE`, `SPEED`, `COURSE`) |
| 0x52 | `ALTITUDE` | 0,01 m | wysokość nad elipsoidą WGS84 ([ADR 0001](adr/0001-spojna-migawka-pozycji.md)) |
| 0x53–0x54 | `SPEED`, `COURSE` | 0,01 m/s, 0,01° | |
| 0x55 | `SATELLITES` | — | `VALID`, gdy płyną świeże epoki, także bez fixu |
| 0x56 | `HDOP` | 0,01 | |
| 0x57 | `FIX_TYPE` | — | |
| 0x12 | `SUPPLY_VOLTAGE` | mV | z kalibracją `CAL_VIN_*` |
| 0x13 | `SUPPLY_CURRENT` | µA | z kalibracją `CAL_ISENS_*`; `CLAMPED` przy nasyceniu INA186 |
| 0x0A | `MCU_TEMP` | 0,01 °C | |
| 0x0B | `VDDA` | mV | |

Kanały IMU 0x66–0x69 nie mają źródła do etapu E5. Nie są nadawane,
a `LIST_CHANNELS` zgłasza je jako nieaktywne. Kanały GNSS są nadawane od
pierwszego cyklu, przy braku danych z `VALID` = 0.

### 4.5 Zdarzenia

| Źródło (OBJ) | Zdarzenie | Ładunek |
|---|---|---|
| 0x00 | `BOOT` | przyczyna resetu, `PROTO_VERSION`, `LAST_FAULT`, `FAULT_COUNT`, `BOOT_COUNT` (młodszy bajt), `POST_MASK` |
| 0x00 | `HEARTBEAT` | uptime s, bus-off, błędy I2C, ramki porzucone, czujniki dostarczające dane, flagi `LSE`, `VDD_LOW`, `STACK_LOW`, `RESET_LOOP`, `SELFTEST`, `TIME_SYNCED` |
| 0x00 | `BUS_RECOVERED` | — |
| 0x00 | `CRITICAL_ALARM` | `SYS`, `ERR` w chwili narastającego zbocza warunku krytycznego |
| 0x00 | `ADDR_CONFLICT` | adres |
| 0x00 | `CONFIG_CHANGED` | id parametru, źródło 0 (CAN) |
| 0x20, 0x21 | `SENSOR_FAULT` / `SENSOR_BACK` | — |

Warunek krytyczny to:

- żaden czujnik nie dostarcza danych po oknie startowym; albo
- FPU jest wyłączone.

### 4.6 Status i oś czasu

**`GET_STATUS`.** Bitmapy `PRESENT` i `FAULT` mają pozycje według
`mpc_sensor_ids`:

| Pozycja | Czujnik |
|---|---|
| 0 | GNSS |
| 1 | FXOS8700CQ |
| 2 | ORIENTATION |
| 3 | SUPPLY_MON |
| 4 | MCU |

Flagi bajtu SYS:

- `SENSORS_OK` ⇔ NHEALTHY > 0;
- `NO_SENSORS` ⇔ NHEALTHY = 0 po oknie startowym;
- `I2C_OK` ⇔ MCP79410 odpowiedział przy starcie.

Stany czujników w `LIST_SENSORS` i w bitmapach:

| Czujnik | Stan |
|---|---|
| GNSS | obecny, gdy płyną poprawne linie NMEA; po 5 s bez nich awaria (okres obejmuje szukanie prędkości łącza) |
| FXOS8700CQ | obecny albo w awarii według sondy przy starcie |
| ORIENTATION | nieobecny (E5) |
| SUPPLY_MON, MCU | obecne po pierwszym pomiarze |

**`GET_STATUS_EXT`** (13 B):

| Pole | Treść |
|---|---|
| `ERR2` | `ADDR_CONFLICT`, `CAL_LOCKED`, `TIME_UNSYNCED` (brak przyjętej synchronizacji od startu), `RESET_LOOP` |
| uptime | s |
| `BOOT_COUNT` | |
| `LAST_FAULT` | |
| `POST_MASK` | maska lepka z POST i testów okresowych |
| `TIME_SOURCE` | 0xFF bez synchronizacji |
| `TIME_AGE_S` | 0xFFFF bez synchronizacji |

**`SET_TIME_SYNC`.** Węzeł przyjmuje ramkę od 4 B i nie odpowiada.

Przyjęcie zależy od jakości źródła. Kolejność rangi, od najważniejszego:

1. `FIX`;
2. `PPS`;
3. brak `HOLDOVER`.

Źródło o niższej randze niż bieżące jest odrzucane. Wyjątek: bieżące
źródło milczy dłużej niż dwa swoje zmierzone okresy.

MCP79410 liczy pełne sekundy. Zapis jest więc odkładany do początku
następnej sekundy, na podstawie pola `MS`. Bit `TIME_SYNCED` w HEARTBEAT
utrzymuje się przez 3600 s od przyjęcia.

`SET_TIME` (0x0A) ustawia zegar, ale nie jest synchronizacją osi czasu:
nie zmienia `TIME_SOURCE`.

### 4.7 Kalibracja torów zasilania

Decyzję i procedurę opisuje [ADR 0006](adr/0006-kalibracja-torow-mcu.md),
komendę wspólną i silnik — [ADR 0007](adr/0007-migracja-rewizja-2-2.md)
(rewizja 2.2), a wyniki trafiają do protokołu według
[szablonu](pomiary/kalibracja-SZABLON.md). Model jest liniowy:
`y = c1 · y_nom + c0`. Korekcja działa w `node_adc`, więc telemetria,
`READ_AVG` i `READ_SENSOR` widzą tę samą wartość.

Wartość nominalna jest liczona bez obcinania, z krokiem ok. 2,2 mV
i 2 µA.

**`CAL_POINT` (0x23).** Obsługuje wspólny silnik `wsc_cal`; tory
kalibrowane wymienia sekcja `calibration_channels` w `device.yaml`.

- ARG = 0x12 (`SUPPLY_VOLTAGE`) albo 0x13 (`SUPPLY_CURRENT`); każdy tor
  kalibruje się osobno.
- Dane 5 B:
  - `[0]` punkt: 0 = A, 1 = B;
  - `[1]` wskazanie miernika, i32 w mV albo µA.
- Odpowiedź 6 B:
  - `[0]` średnia nominalna z okna 16 ostatnich pomiarów, i32;
  - `[4]` rozrzut okna, max − min, u16.
- Po punkcie B węzeł:
  1. liczy c1 i c0;
  2. wpisuje `CAL_*_C0/C1` i `CAL_DATE`;
  3. nadaje trzy zdarzenia `CONFIG_CHANGED`.

  Gdy którykolwiek współczynnik wychodzi poza zakres, nic nie jest
  zapisywane.
- Trwałość daje dopiero `SAVE_CONFIG`.

Kody odmowy, w kolejności sprawdzania (normatywnej):

| Kod | Kiedy |
|---|---|
| `ERR_BAD_PARAM` | inny kanał, dane inne niż 5 B, numer punktu > 1 |
| `ERR_READONLY` | `CAL_LOCK` = 1 |
| `ERR_NOT_READY` | niepełne okno (pierwsze 16 s), pomiar nasycony w oknie, punkt B bez A, para starsza niż 600 s |
| `ERR_OUT_OF_RANGE` | punkty bliżej niż 5 % większej z wartości albo niż 1 jednostka, współczynnik poza zakresem parametru |

**Przebieg dla jednego toru** (jeden multimetr):

1. `WRITE_PARAM` `CAL_LOCK` = 0.
2. Punkt A:
   - ustawić warunki;
   - odczekać, aż multimetr i węzeł uśrednią 16 s;
   - `CAL_POINT` A ze wskazaniem multimetru.

   Przy dużym rozrzucie punkt się powtarza.
3. Punkt B tak samo. W odpowiedzi węzeł podaje swoją średnią, a nowe
   współczynniki można odczytać `READ_PARAM`.
4. Sprawdzenie w trzecim punkcie: odczyt telemetrii po kalibracji wobec
   multimetru.
5. `WRITE_PARAM` `CAL_LOCK` = 1, potem `SAVE_CONFIG`.

**Punkty kalibracji:**

| Tor | Multimetr | Punkt A | Punkt B | Sprawdzenie |
|---|---|---|---|---|
| napięcie | na katodzie D7 (`V_zas`) | 9 V | 24 V | 12 V |
| prąd | szeregowo w zasilaniu, 12 V | bez obciążenia | 150 Ω na 3,3 V z J2 | 24 V |

Wskazanie zasilacza nie jest używane.

Kalibracja ginie przy aktualizacji zmieniającej liczbę parametrów i po
`LOAD_DEFAULTS`. Współczynniki przywraca się wtedy z protokołu
(`WRITE_PARAM` 0x34–0x37 i 0x0D przy `CAL_LOCK` = 0) albo kalibruje od nowa.

### 4.8 Diagnostyka i konfiguracja odbiornika GNSS

Decyzję opisuje [ADR 0008](adr/0008-diagnostyka-i-konfiguracja-gnss.md),
układy ładunków — `device.yaml` (komendy 0x86–0x88).

**Łącze.** Automat `gnss_cfg` szuka prędkości, z jaką nadaje L76-L, po
1,2 s na prędkość. Kolejność: zadana `GNSS_BAUD`, 9600, pozostałe.
Moduł znaleziony przy innej prędkości dostaje PMTK251 i węzeł przechodzi
na prędkość zadaną. Po trzech nieudanych próbach zostaje przy znalezionej,
a bit 0 maski `CFG_FAILED` jest ustawiony. Utrata linii na 3 s, na
przykład po pełnym zimnym starcie, który przywraca w module 9600, wraca
do szukania.

**Konfiguracja** idzie po ustaleniu łącza, po każdej zmianie parametru
GNSS, po komunikacie startu modułu (PMTK010,001) i po `GNSS_RESTART`.
Każda komenda czeka na potwierdzenie do 1 s, najwyżej trzy próby:

| Bit | Komenda | Treść |
|---|---|---|
| 0 | PMTK251 | prędkość łącza |
| 1 | PMTK314 | zdania RMC, GGA, GSA, GSV, GBS; bez VTG i GLL |
| 2 | PMTK353 | GPS, GLONASS, Galileo, BDS |
| 3 | PMTK352 | QZSS |
| 4 | PMTK313 | SBAS |
| 5 | PMTK886 | tryb nawigacji |
| 6 | PMTK286 | AIC |
| 7 | PMTK386 | próg nawigacji statycznej |
| 8 | PMTK285 | tryb PPS, impuls 100 ms; pomijane przy 9600 bit/s |
| 9 | PMTK311 | maska elewacji |
| 10 | PQJAM | wykrywanie zakłóceń, bez zapisu w module |
| 11 | PMTK869 | zapytanie o stan EASY |
| 12 | PMTK605 | zapytanie o wersję (PMTK705) |

`GET_GNSS_INFO` podaje prędkość, stan automatu, maski pozycji
potwierdzonych, nieobsługiwanych i nieudanych oraz wersję modułu.

**`GET_GNSS_DIAG`** zbiera wskaźniki pracy odbiornika:

| Grupa | Wskaźniki | Jak czytać (progi orientacyjne) |
|---|---|---|
| niebo | satelity użyte / widoczne / śledzone, użyte w podziale na systemy, C/N0 max / średnie / 4 najsilniejszych | `CN0_TOP4` ≥ 40 dB-Hz przy otwartym niebie świadczy o dobrej antenie; wyraźnie niższe — antena, kabel albo zasłonięcie |
| geometria | PDOP, HDOP, VDOP | HDOP < 1,5 dobra, > 5 słaba |
| dokładność | błąd poziomy i pionowy z GBS | szacunek modułu (oczekiwany błąd), nie pomiar |
| dostępność | TTFF, utraty, odsetek epok z ważnym rozwiązaniem | w spoczynku przy otwartym niebie odsetek bliski 100 % |
| PPS | odchyłka zegara MCU [0,1 ppm], rozrzut okresu, zgubione impulsy, opóźnienie RMC | odchyłka rozstrzyga hipotezę MSIPLL (−576 ppm); opóźnienie RMC < 1000 ms potwierdza, że zdanie opisuje poprzednie zbocze (ADR 0002) |
| łącze | prędkość, zajętość, błędy NMEA i UART, komendy nieudane, restarty modułu | zajętość > 80 % — podnieść `GNSS_BAUD`; błędy rosnące w czasie — zakłócenia linii UART |
| moduł | stan zakłóceń (PMTKSPF), EASY | 255 = moduł nie podał |

Liczniki zeruje `CLEAR_COUNTERS`, poza TTFF.

**`GET_SATS`** podaje każdego satelitę z ostatnich serii GSV: system, PRN,
elewację, azymut, C/N0 i flagę „użyty”. Flaga pochodzi z GSA poprzedniej
epoki. Rekordy służą hostowi do wykresu polarnego nieba.

## 5. Pamięć

| Obszar | Adres | Rozmiar | Zawartość |
|---|---|---|---|
| bootloader | 0x08000000 | 14 KB | `CanGnssNode_BL` |
| metadane bootloadera | 0x08003800 | 2 KB | `{magic "BLM1", app_len, app_crc32}`, zapisywane przy `VERIFY` |
| aplikacja | 0x08004000 | do 238 KB | obraz; `VTOR` = 0x08004000 |
| NVM | 0x0803F800 | 2 KB (strona 127) | parametry; nie kasowana przez `ERASE` bootloadera |
| RAM (SRAM1) | 0x20000000 | 48 KB | `.data`, `.bss`, `.noinit`, stos 1 KB |
| SRAM2 | 0x10000000 | 16 KB | znacznik wejścia do bootloadera, a poza nim obszar testu marszowego |

**Strona NVM:** `[MAGIC "WSC1"][COUNT][wartości int32 × COUNT][suma]`,
dopełniona do pełnych 8 B. Wartości są zapisane w kolejności
`mpc_param_table`.

Strona zostaje odrzucona, gdy:

- `COUNT` różni się od liczby parametrów obrazu; albo
- suma się nie zgadza.

Węzeł startuje wtedy z wartościami domyślnymi. Zmiana liczby parametrów
w `device.yaml` oznacza więc powrót do wartości domyślnych po aktualizacji.

Nagłówek nie identyfikuje układu tablicy. Obraz o tej samej liczbie
parametrów, ale innej kolejności, odczytałby wartości przesunięte. Dlatego
po odczycie każdy parametr RW przechodzi kontrolę zakresu. Pierwsza
odrzucona wartość przywraca wartości domyślne i ustawia `NVM_ERROR` do
najbliższego udanego `SAVE_CONFIG`
([ADR 0007](adr/0007-migracja-rewizja-2-2.md) pkt 7).

**`.noinit`.** Sekcja przeżywa reset miękki. Przy zaniku zasilania magic
rekordu się nie zgadza i rekord jest zakładany od nowa.

Bootloader po każdym resecie używa RAM 0x20000000–0x20000694 (`.data`,
`.bss`) i stosu od góry pamięci. Rekord aplikacji leży pod 0x200016BC
(mapa linkera obrazu E2 build 6), więc się nie nakładają. Każde zmniejszenie
`.data` + `.bss` aplikacji poniżej 0x694 B wymaga ponownego sprawdzenia
mapy.

## 6. Niezawodność

| Mechanizm | Działanie |
|---|---|
| watchdog IWDG | 4 s, zamrażany przy zatrzymaniu rdzenia w debugerze |
| wyjątki CPU | NMI (z rozpoznaniem 2-bitowego błędu ECC flash), HardFault, MemManage, BusFault, UsageFault. Każdy zapisuje rodzaj i rejestry CFSR/HFSR/MMFAR/BFAR do `.noinit` i wykonuje czysty reset |
| pętla resetów | `FAULT_COUNT` ≥ 3 → flaga `RESET_LOOP` w HEARTBEAT i `ERR2`; licznik zerowany po 30 s stabilnej pracy |
| POST | `POST_MASK` w `BOOT`; wynik lepki, łączony z testami okresowymi |
| test okresowy | CRC obszaru programu porcjami (pełny przebieg ok. 30 s), bufor RAM, licznik korekt ECC |
| PVD | VDD < ok. 2,9 V → flaga `VDD_LOW` |
| stos | zapas < 128 B → flaga `STACK_LOW` |
| CAN | automatyczna retransmisja (ADR 0008 CanBusCommon); tryb „sam na magistrali” bez retransmisji do skutku (ADR 0013 CanBusCommon, §11); układ bitu BS1 5 / BS2 2 / SJW 2, tolerancja zegara ok. 0,98 % (ADR 0009 CanBusCommon); odzysk po bus-off z `BUS_RECOVERED` |

## 7. Weryfikacja etapu

Kryterium E2 to `canconf` na poziomie `full` z wynikiem 0 FAIL. Wynik
badania trafia do `MANIFEST.txt` wydania.

**Przebieg:**

1. Obraz `releases/app-v0.3-build5` wgrany przez CanSensorHub. Pierwsza
   aktualizacja z działającej aplikacji przez `ENTER_BOOTLOADER`.
2. `BOOT`:
   - `POST_MASK` = 0;
   - `BOOT_COUNT` ≥ 1;
   - `LAST_FAULT` = 0 po zimnym starcie.
3. `canconf` przez adapter slcan (500 kbit/s), przy zamkniętym CanSensorHub.
   Kolejno poziomy `readonly`, `write` i `full`, węzeł 0x20.
4. Zapis konfiguracji: `WRITE_PARAM` `TELEMETRY_PERIOD`, `SAVE_CONFIG`,
   zanik zasilania. Wartość ma się zachować.
5. Kalibracja torów zasilania według §4.7 i protokół w `docs/pomiary/`.
6. Odbiornik GNSS (§4.8), wyniki w `docs/pomiary/`:
   - `GET_GNSS_INFO`: stan 3 (gotowe), prędkość 38 400 bit/s, maska
     `CFG_FAILED` = 0, wersja modułu; pozycje nieobsługiwane odnotować;
   - `GET_GNSS_DIAG` po 15 min przy otwartym niebie: `CN0_TOP4`, satelity
     w podziale na systemy, HDOP, błąd z GBS, zajętość łącza;
   - odchyłka zegara MCU i opóźnienie RMC (zagadnienia otwarte E1);
   - `GET_SATS`: wykres nieba w CanSensorHub.
7. Doba pracy: liczniki strat i bus-off zerowe, brak resetów, odsetek epok
   z ważnym rozwiązaniem, zgubione impulsy PPS i błędy NMEA zapisane
   w protokole.

Obraz E2 nie jest wzorcem czasu. Kontrole SYN-001, SYN-002 i SYN-004
dotyczą wzorca i nabierają znaczenia dopiero przy `TIME_SOURCE` w E4.
Kontrole SYN-003 i SYN-005 sprawdzają w E2, że węzeł nie nadaje
`SET_TIME_SYNC` ani zdarzeń synchronizacji.

## 8. Zmiany względem obrazu E1

- Kanał `ALTITUDE` podaje wysokość nad elipsoidą, zgodnie z rejestrem
  i ADR 0001. Obraz E1 podawał wysokość nad geoidą.
- Nasycenie INA186 oznaczane jest flagą `CLAMPED` zamiast `RANGE_WARN`.
- Kanały GNSS są nadawane od pierwszego cyklu telemetrii, a nie dopiero po
  ustaleniu stanu odbiornika.
- `BOOT` niesie `LAST_FAULT`, `FAULT_COUNT` i `BOOT_COUNT`; w E1 były to
  zera.
- Doszły:
  - watchdog;
  - parametry z NVM;
  - komendy `READ_PARAM`, `WRITE_PARAM`, `SAVE_CONFIG`, `LOAD_DEFAULTS`,
    `LIST_*`, `READ_SENSOR`, `GET_STATUS_EXT`, `SELF_TEST`;
  - odbiór `SET_TIME_SYNC`;
  - wykrywanie konfliktu adresów;
  - `CRITICAL_ALARM`, `CONFIG_CHANGED`.

## 9. Zmiany w obrazie E2 build 3

- Kalibracja torów zasilania liczona w węźle: `CAL_POINT` (0x85),
  `CAL_DATE` (0x38), korekcja w `node_adc` (ADR 0006).
- Przeliczenie napięcia i prądu bez obcinania. Build 2 obcinał do pełnych
  mV na pinie ADC, co dawało krok 11 mV i 10 µA.
- `wsc_config` porównuje zakresy parametrów bez znaku bez znaku. Bez tej
  poprawki zapis parametru u32 o granicy powyżej INT32_MAX był zawsze
  odrzucany.
- Liczba parametrów 33 → 34. Pierwszy start po aktualizacji przywraca
  wartości domyślne.

## 10. Zmiany w obrazie E2 build 4

Przejście na rewizję 2.2 i wspólną bazę firmware
([ADR 0007](adr/0007-migracja-rewizja-2-2.md)):

- `CAL_POINT` 0x85 → wspólne 0x23, `CAL_DATE` 0x38 → uniwersalne 0x0D,
  zdolność `CAL_POINT`; komendę obsługuje silnik `wsc_cal`. Zmieniają się
  reguła odstępu punktów i kolejność odmów (§4.7).
- Moduły `wsc_*` i odbiorca osi czasu z `common/firmware`, bez kopii
  w `Core/`.
- Filtry CAN przyjmują tylko ramki z polem NODE równym adresowi węzła albo
  0xFF.
- Układ bitu CAN aplikacji BS1 5 / BS2 2 / SJW 2 (próbkowanie 75 %).
  Bootloader pozostaje przy BS1 6 / BS2 1 do najbliższej pracy z SWD.
- Kontrola zakresów konfiguracji wczytanej z NVM (§5).
- Liczba parametrów bez zmian (34), ale inny układ tablicy. Pierwszy start
  po build 3 z zapisaną konfiguracją przywraca wartości domyślne
  i ustawia `NVM_ERROR`.

## 11. Zmiany w obrazie E2 build 7

Rewizja 2.3 CanBusCommon i nowa struktura podmodułu
([ADR 0009](adr/0009-rewizja-2-3-struktura-platformowa.md), `common`
75aa8ec). Na magistrali bez zmian:

- moduły `wsc_*` i bootloader ze ścieżek `common/platforms/st/stm32l4/…`;
- `base_hash` `bcdd836c933aa769` (liczony z treści), wyłącznie stała
  w `protocol_gen.h`, nienadawana na magistralę;
- wersja 0.4 (`fw_version_minor` 4), build 7.

Ten sam kod przy build 6 daje obraz bajtowo identyczny z `app-v0.3-build6`,
a bootloader — identyczny z budowanym przed zmianą. Konfiguracja
i kalibracja w NVM zostają.

## 11b. Zmiany w obrazie E2 build 6

Tryb „sam na magistrali”
([ADR 0013 CanBusCommon](../common/docs/adr/0013-wezel-bez-potwierdzen.md),
`common` 86880b8). Działa, gdy na magistrali nie ma odbiorcy, który
potwierdza ramki (ACK).

- **Wejście.** `wsc_can` wykrywa stan error-passive z błędem ACK. Przerywa
  wtedy nadawanie i porzuca zaległe ramki, licząc je do `TX_DROPPED`.
- **W trybie.** Telemetria nie jest nadawana, a liczniki SEQ rosną dalej,
  więc odbiorca widzi stratę jako lukę. Sondą jest HEARTBEAT, najwyżej
  jeden na okres `HEARTBEAT_PERIOD` pomniejszony o 200 ms zapasu na rozrzut
  zadania. Sonda bez ACK jest przerywana po 3 ms.
- **Wyjście.** Pierwsza ramka potwierdzona albo odebrana kończy tryb. Węzeł
  od razu nadaje HEARTBEAT.

Protokół, `base_hash` i układ parametrów są bez zmian względem build 5.
Konfiguracja i kalibracja zapisane w NVM przez build 5 pozostają ważne.

## 11a. Zmiany w obrazie E2 build 5

Diagnostyka i konfiguracja odbiornika GNSS
([ADR 0008](adr/0008-diagnostyka-i-konfiguracja-gnss.md)):

- Komendy `GET_GNSS_DIAG` (0x86), `GET_SATS` (0x87), `GET_GNSS_INFO` (0x88).
- Węzeł konfiguruje L76-L i ustala prędkość łącza (domyślnie 38 400 bit/s
  zamiast 9600).
- Odsłonięte parametry 0x12, 0x13, 0x15, 0x16; nowe 0x1A–0x1F. Maska
  `GNSS_CONSTELLATIONS` ma nowe znaczenie bitów (dochodzi BDS).
- Pozycja, wysokość, prędkość, kurs i `VALID` w `READ_FIX` uwzględniają
  progi `GNSS_MIN_SATS` i `GNSS_MAX_HDOP`.
- Awaria czujnika GNSS po 5 s bez NMEA zamiast 3 s.
- Liczba parametrów 34 → 40. Pierwszy start po aktualizacji przywraca
  wartości domyślne wraz z kalibracją.
