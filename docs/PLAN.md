# Plan realizacji oprogramowania

**Stan na: 2026-12-15** · Dotyczy: firmware aplikacji i bootloadera węzła,
integracja z magistralą CanBusCommon (profil 2, rewizja 2.3).

Dokument określa zakres, założenia i kolejność prac nad oprogramowaniem
węzła. Decyzje projektowe zapisywane są jako ADR w
[`docs/adr/`](adr/README.md). Wymagania standardu dotyczące wzorca czasu
zebrane są w [`WYMAGANIA_CZAS_2.1.md`](WYMAGANIA_CZAS_2.1.md); przy
rozbieżności rozstrzyga `common/protocol/common.yaml`.

## 1. Zakres

Węzeł jest zgodny z profilem 2 standardu
[CanBusCommon](https://github.com/bartkepl/CanBusCommon) od pierwszej
wersji:

- podmoduł `common/`, opis urządzenia [`protocol/device.yaml`](../protocol/device.yaml),
  kod protokołu generowany (`common/protocol/generate.py`), zgodność
  sprawdzana walidatorem ekosystemu;
- wspólny bootloader CAN w wersji wire 1.1, wyłącznie z transportem CAN
  (ADR 0006 CanBusCommon);
- automatyczna retransmisja sprzętowa CAN w aplikacji i w bootloaderze
  (ADR 0008 CanBusCommon);
- układ bitu CAN z tolerancją zegara ok. 0,98 % (ADR 0009 CanBusCommon):
  aplikacja od build 4, bootloader przy najbliższej pracy z SWD;
- kalibracja torów liczona w węźle, `CAL_POINT` 0x23 (rewizja 2.2,
  ADR 0010 CanBusCommon);
- **wzorzec czasu magistrali** (`TIME_SOURCE`, ADR 0007 CanBusCommon):
  czas UTC z GNSS zdyscyplinowany impulsem PPS;
- baza firmware według aplikacji MPSWP ([ADR 0005](adr/0005-baza-aplikacji-mpswp.md)):
  - moduły `wsc_*` ze wspólnej bazy `common/platforms/st/stm32l4/firmware`
    (ADR 0011 i 0012 CanBusCommon, [ADR 0007](adr/0007-migracja-rewizja-2-2.md),
    [ADR 0009](adr/0009-rewizja-2-3-struktura-platformowa.md)), bez kopii
    w repozytorium: planista, NVM we flashu, bezpieczeństwo i autotest,
    IWDG, status, CAN, zegar, MCP79410, odbiorca osi czasu, silnik
    kalibracji;
  - opis aplikacji: [APLIKACJA.md](APLIKACJA.md);
- warstwa specyficzna: odbiornik GNSS, IMU, wykrywanie sytuacji;
- odbiór warstwy wspólnej testerem zgodności `canconf`.

Numery z rejestrów wspólnych:

| Element | Wartość |
|---|---|
| `DEVICE_TYPE` | `0x0003` |
| Zakres adresów | `0x20`–`0x2F`, domyślny `0x20`; bootloader `0x20` |
| Czujniki | `GNSS` 0x20, `FXOS8700CQ` 0x21, `ORIENTATION` 0x23, `SUPPLY_MON` 0x11, `MCU` 0x0C |
| Wielkości nawigacyjne | 0x50–0x57 (`LATITUDE` … `FIX_TYPE`) |
| Orientacja i ruch | 0x60–0x69 (`ACCEL_*`, `MAG_*`, `PITCH`, `ROLL`, `HEADING_MAG`, `MOTION_STATE`) |
| Zasilanie | `SUPPLY_VOLTAGE` 0x12, `SUPPLY_CURRENT` 0x13 |
| Zdolności specyficzne | `GNSS` (bit 17), `TIME_SOURCE` (bit 20) |

## 2. Założenia

| Założenie | Konsekwencja |
|---|---|
| Węzeł pracuje na wspólnej magistrali z MPSWP i MPCC | Stały nasłuch, transceiver w trybie normalnym, bez Stop 2 — jak w planie bazy |
| Praca stacjonarna albo mobilna, zależnie od sytuacji | Stan ruchu rozpoznawany z IMU i GNSS; od niego zależy tryb odbiornika i uśrednianie pozycji ([ADR 0003](adr/0003-sytuacje-i-tryby-gnss.md)) |
| IMU służy do wykrywania sytuacji, jako kompas i do zdarzeń nagłych | Funkcje sprzętowe FXOS8700CQ (transient, freefall) na przerwaniu, niezależnie od GNSS |
| Antena pasywna ATIGG1540-1 na IPX, bez strojenia | Sieć dopasowania C11/C12 pozostaje DNP; C/N0 z `GET_SKY` służy ocenie położenia anteny w insercie |
| Magistrala 500 kbit/s | Jak pozostałe węzły |
| Retransmisja sprzętowa CAN obowiązkowa (ADR 0008 CanBusCommon) | `AutoRetransmission = ENABLE` w obu projektach; bootloader wymusza `NART = 0` sam. Ramka bez potwierdzenia (węzeł sam na magistrali) czeka w skrzynce do skutku — `wsc_can_send_wait()` po swoim limicie porzuca ramkę z `TX_DROPPED`, odświeżając watchdog |
| Jeden egzemplarz | Ewidencja przy odbiorze |

## 3. Mapa sprzętowa MCU

Przypisanie pinów odczytane z płytki (`pcb/gnss_node.kicad_pcb`, układ U1).

| Pin | Sygnał | Funkcja |
|---|---|---|
| PA1 | `GPS_PPS` | TIM2_CH2, przechwytywanie zbocza narastającego |
| PA2 / PA3 | `GPS_RX` / `GPS_TX` | USART2 ↔ L76-L (I/O modułu 2,8 V, dzielnik R47/R49) |
| PA5 | `GPS_RESET` | wyjście; stan wysoki = reset modułu przez Q4 |
| PA6 | `VIN_SENSE` | ADC1 IN11 — dzielnik 1 MΩ / 100 kΩ |
| PA7 | `I_SENS` | ADC1 IN12 — INA186A4 (G = 200, shunt 0,5 Ω) |
| PB0 | `EN_I_SENS` | wyjście — włączenie INA186 |
| PA9 | `CAN_STBY` | wyjście — ATA6561 STBY, stan niski = tryb normalny |
| PA10 | `CAN_R_CTRL` | wyjście — terminacja split (PhotoMOS), stan wysoki = załączona |
| PA11 / PA12 | `CAN_RX` / `CAN_TX` | bxCAN |
| PA15 | — | wejście połączone z `CAN_RX` przez 10 Ω (rezerwa) |
| PB4 | `IMU_EN` | wyjście — klucz zasilania IMU (Q5/Q6), R41 trzyma wyłączone |
| PB5 | `IMU_INT` | EXTI5 — INT1 i INT2 FXOS8700CQ przez R38/R39 |
| PB6 / PB7 | I2C1 | MCP79410 (0x6F, EEPROM 0x57), FXOS8700CQ (0x1F) |
| PC14 | `CLK` | MFP MCP79410 (32,768 kHz) — LSE w trybie bypass, podciągnięcie R18 |
| PA13 / PA14 / PB3 | SWD + SWO | Tag-Connect |
| PA0, PA4, PA8, PB1, PC15 | — | niepodłączone |

Właściwości sprzętu istotne dla firmware:

- **L76-L** ma zasilanie VCC bez klucza, a piny `STANDBY` i `FORCE_ON` są
  niepodłączone: dostępne są tryby Full On, Periodic, AlwaysLocate i Standby
  (PMTK161, wybudzenie bajtem na UART); trybu Backup nie ma. Moduł nie jest
  resetowany przy resecie MCU, więc rozwiązanie przeżywa aktualizację
  aplikacji — start aplikacji nie resetuje odbiornika.
- **BT1** (MS621FE) podtrzymuje jednocześnie V_BCKP odbiornika (efemerydy,
  szybki start) i VBAT układu MCP79410.
- **FXOS8700CQ**: wyjścia INT1 i INT2 są połączone przez rezystory na jedno
  wejście, więc oba pracują jako open-drain z podciąganiem w MCU
  ([ADR 0004](adr/0004-imu-przerwania-i-zasilanie.md)).

## 4. Opis urządzenia

Pełny opis: [`protocol/device.yaml`](../protocol/device.yaml). Zarys:

- **Telemetria (16 kanałów):** nawigacja 0x50–0x57 z jednej migawki
  rozwiązania ([ADR 0001](adr/0001-spojna-migawka-pozycji.md)), `PITCH`,
  `ROLL`, `HEADING_MAG`, `MOTION_STATE`, `SUPPLY_VOLTAGE`,
  `SUPPLY_CURRENT`, `MCU_TEMP`, `VDDA`. Surowe `ACCEL_*` i `MAG_*` przez
  `READ_SENSOR`.
- **Komendy własne:** `READ_FIX` (spójna migawka, także wysokość n.p.m.),
  `GET_GNSS_TIME`, `GET_SKY` (C/N0, DOP), `GNSS_RESTART` (bajt
  zabezpieczający 0xC5), `MAG_CAL`.
- **Zdarzenia własne:** `FIX_ACQUIRED`, `FIX_LOST`, `SITUATION_CHANGED`,
  `SHOCK`, `FREEFALL`, `TILT_ALARM`. Awaria czujnika — uniwersalne
  `SENSOR_FAULT` z identyfikatorem z rejestru.
- **Parametry własne:** aktywność GNSS i IMU, konstelacje, SBAS, polityka
  trybu odbiornika, progi ważności rozwiązania, uśrednianie w spoczynku,
  `PRECISE_SYNC_PERIOD`, progi IMU i stanu ruchu, deklinacja; kalibracyjne
  (`CAL_LOCK`): offsety hard-iron, orientacja montażu, tory VIN i prądu.

Wymagania warstwy wspólnej (`common/docs/integracja.md` §6) obowiązują jak
w planie bazy.

## 5. Wzorzec czasu

Wymagania: [`WYMAGANIA_CZAS_2.1.md`](WYMAGANIA_CZAS_2.1.md); realizacja:
[ADR 0002](adr/0002-realizacja-wzorca-czasu.md).

- **Poziom 1 (normatywny):** `SET_TIME_SYNC` z własnym adresem w `ARG`,
  7 B z `QUALITY`, nadawany tuż po zboczu PPS co `TIME_SYNC_PERIOD`;
  holdover przez `TIME_HOLDOVER`; milczenie bez wzorca; reguła wyboru
  źródła; pola `TIME_SOURCE` i `TIME_AGE_S` w `GET_STATUS_EXT`.
- **Poziom 2 (provisional):** para `TIME_SYNC` / `TIME_FOLLOW_UP` ze
  znacznikiem SOF z licznika TTCM, co `PRECISE_SYNC_PERIOD`. Wynik pomiaru
  odchyłki uzupełnia ADR 0007 CanBusCommon.
- Podstawa czasu: TIM2 (32 bit, 4 MHz) z przechwyceniem PPS i ciągłym
  pomiarem liczby taktów na sekundę. RTC MCP79410 ustawiany na zboczu PPS.

## 6. Strategia poboru prądu

Środki bazy (MSI 4 MHz, Range 2, `WFI`, ADC skanami, INA186 na czas pomiaru,
R18 do sprawdzenia) obowiązują bez zmian. Dominującym odbiornikiem jest L76-L
(kilkanaście–kilkadziesiąt mA w akwizycji i śledzeniu), dlatego zasadniczą
oszczędność daje polityka trybu odbiornika zależna od stanu ruchu
([ADR 0003](adr/0003-sytuacje-i-tryby-gnss.md)). Wyjścia MCU pracują bez
wewnętrznych podciągnięć (ok. 80 µA na pin w stanie wysokim); stany po
resecie zapewniają rezystory na płytce.

## 7. Etapy

| Etap | Zakres | Kryterium zakończenia |
|---|---|---|
| **E0** Specyfikacja | podmoduł `common/`; `device.yaml`, generacja i walidacja; projekty CubeIDE aplikacji i bootloadera; ten plan i ADR-y; parser NMEA z testami uruchamianymi na PC | walidator bez błędów, `generate.py --check` aktualne, testy parsera zaliczone |
| **E1** Uruchomienie sprzętu | jak w planie bazy, a ponadto: komunikacja z L76-L, PPS, `WHO_AM_I` FXOS8700CQ, zasilanie wsteczne IMU z linii I2C przy `IMU_EN` = 0, przyporządkowanie zdania NMEA do zbocza PPS | ramki na magistrali, aplikacja wgrana przez bootloader CAN |
| **E2** Warstwa wspólna | moduły bazy MPSWP (ADR 0005); parametry w NVM, pełny zestaw komend wspólnych, odbiorca `SET_TIME_SYNC`, wykrywanie konfliktu adresów; kalibracja torów zasilania `CAL_POINT` (ADR 0006); diagnostyka i konfiguracja odbiornika GNSS (ADR 0008); `TX_FRAMES` liczone przy zakończeniu nadania z `TXOK = 1`, a nie przy zleceniu (ADR 0008 CanBusCommon, pkt 4) | `canconf` poziom `full`: 0 FAIL; obraz `app-v0.3` w `releases/`; protokół kalibracji egzemplarza #1; protokół diagnostyki GNSS |
| **E3** GNSS | polityka trybów L76-L, uśrednianie w spoczynku, `EN_GNSS`, zdarzenia rozwiązania, `SENSOR_FAULT` przy braku NMEA, pomiar TTFF | rozwiązanie w obudowie z insertem; CanSensorLoggerPi rejestruje bez zmian w rejestratorze |
| **E4** Wzorzec czasu, poziom 1 | podstawa czasu TIM2, dyscyplina RTC, `SET_TIME_SYNC`, holdover, wybór źródła, status | `canconf`: SYN-001, SYN-002, SYN-004, SYN-005, CMD-010, CMD-016 PASS; MPSWP i MPCC zgodne z czasem hosta do 1 s |
| **E4b** Wzorzec czasu, poziom 2 | TTCM, `TIME_SYNC` + `TIME_FOLLOW_UP`, pomiar analizatorem | odchyłka odbiorcy od PPS ≤ 50 µs (p99) |
| **E5** IMU | odczyty, orientacja montażu, kompas z kompensacją pochylenia, `MAG_CAL` | kurs magnetyczny zgodny z kursem GNSS w ruchu (po deklinacji) |
| **E6** Sytuacje i energia | klasyfikator stanu ruchu, funkcje sprzętowe FXOS, polityka trybów L76-L, tryb rejestracji surowych danych | zdarzenia potwierdzone próbami, budżet prądu zmierzony |
| **E7** Hosty | moduł w CanSensorHub (mapa, niebo, IMU, narzędzie kalibracji magnetometru), dedykowany widok w CanSensorLoggerPi | — |
| **E8** Odbiór | praca ciągła 24 h, testy terenowe (dokładność, TTFF), wersja 1.0, wpis egzemplarza w `node_addresses.yaml` | — |

Każdy obraz wgrany na sprzęt trafia przed wgraniem do `releases/` wraz
z `MANIFEST.txt`, według zasad wspólnych dla rodziny węzłów.

Procedurę E1 opisuje [E1_URUCHOMIENIE.md](E1_URUCHOMIENIE.md). Obraz
uruchomieniowy `app-v0.0` (`node_app.c`) nadaje wyłącznie ramki CanBusCommon
i zgłasza w `CAPABILITIES` tylko zaimplementowane zdolności (TELEMETRY, RTC,
BOOTLOADER, COUNTERS, GNSS). Obserwacje etapu są dostępne z magistrali:
`BOOT`, `HEARTBEAT`, `GET_STATUS`, `GET_COUNTERS`, telemetria zasilania i GNSS,
`SENSOR_FAULT` / `SENSOR_BACK` dla GNSS i FXOS8700CQ, `READ_FIX`, `GET_SKY`
i `GET_GNSS_TIME` (przyporządkowanie NMEA do PPS). `TX_FRAMES` jest liczone
przy `TXOK = 1` już w obrazie E1.

### Stan etapów (2026-12-14)

| Etap | Stan |
|---|---|
| E0 | zakończony |
| E1 | w toku |
| E2 | build 7 (rewizja 2.3, ADR 0009) wydany do `canconf` i odbioru; build 6: `canconf` i tryb „sam” sprawdzone |

**E1.** Wyniki są w [pomiary/E1.md](pomiary/E1.md).

Zaliczone:

- bootloader;
- wgranie przez CAN;
- `BOOT`, POST;
- telemetria zasilania i temperatury.

L76-L wlutowany: odbiornik nadaje NMEA, liczba satelitów jest `VALID`.

Pozostaje:

- porównanie z przyrządami (kroki 6.2–6.4);
- PPS i przyporządkowanie NMEA do zbocza;
- FXOS8700CQ i zasilanie wsteczne IMU, do czasu wlutowania układu;
- wyjście do bootloadera z aplikacji (krok 4.4).

**E2.** Obraz `app-v0.4-build7`. Bazę określa
[ADR 0005](adr/0005-baza-aplikacji-mpswp.md), kalibrację torów zasilania
[ADR 0006](adr/0006-kalibracja-torow-mcu.md), przejście na rewizję 2.2
i wspólną bazę firmware [ADR 0007](adr/0007-migracja-rewizja-2-2.md),
a diagnostykę i konfigurację odbiornika GNSS
[ADR 0008](adr/0008-diagnostyka-i-konfiguracja-gnss.md). Opis zawiera
[APLIKACJA.md](APLIKACJA.md).

Build 5: kompilacja Release 0 błędów, 0 ostrzeżeń, 45 656 B kodu, 7,3 KB
RAM. Pliki nowe i zmienione bez ostrzeżeń także przy `-Wextra -Wconversion
-Wshadow`. Testy parsera NMEA na PC: 204/204. Walidator ekosystemu: 94/94.
Wydany jako `releases/app-v0.3-build5` (`app_len` 45 736, `app_crc32`
0xFD477C00); na sprzęt nie wgrany.

Build 6: build 5 z trybem „sam na magistrali” (ADR 0013 CanBusCommon,
`common` 86880b8), wymaganym od aplikacji każdego węzła w najbliższym
wydaniu. Kompilacja Release 0 błędów, 0 ostrzeżeń, 46 248 B kodu.
Walidator 94/94, testy parsera 204/204. Protokół bez zmian względem
build 5. Wydany jako `releases/app-v0.3-build6` (`app_len` 46 336,
`app_crc32` 0x9F4197AC).

Build 7: rewizja 2.3 CanBusCommon i ścieżki `common/platforms/st/stm32l4`
([ADR 0009](adr/0009-rewizja-2-3-struktura-platformowa.md), `common`
75aa8ec), wersja 0.4. Ten sam kod przy build 6 dał obraz bajtowo identyczny
z `app-v0.3-build6`, bootloader bez zmian. Kompilacja Release 0 błędów,
0 ostrzeżeń, 46 252 B kodu; walidator 94/94, testy parsera 204/204,
test firmware wspólnego bez błędów. Na build 6 zaliczono `canconf full`
(jedyny FAIL to błąd testera, poprawiony w canconf 1.3.1) i tryb „sam na
magistrali”.
Wydany jako `releases/app-v0.4-build7` (`app_len` 46 344, `app_crc32`
0xEF84269A).

Build 4 jest wydany jako `releases/app-v0.2-build4` (`app_len` 38 960,
`app_crc32` 0xEB412535). Walidator 94/94 razem z kopiami C# w CanSensorHub
(`dba172b`). Służy do szybkiej próby (wgranie, `canconf full`). Build 5
zmienia liczbę parametrów, więc kalibracja i doba pracy odbywają się na
build 5.

W obrazie poprawiono dwa błędy E1:

- wysokość nad elipsoidą zamiast nad geoidą;
- `CLAMPED` zamiast `RANGE_WARN` przy nasyceniu INA186.

Build 3 (`app-v0.1-build3`) dołożył kalibrację torów zasilania (`CAL_POINT`
0x85, `CAL_DATE` 0x38), przeliczenie bez obcinania i porównanie zakresów
u32 bez znaku. Nie był wgrywany ani kalibrowany. Build 4:

- rewizja 2.2: `CAL_POINT` 0x23, `CAL_DATE` 0x0D, zdolność `CAL_POINT`,
  silnik `wsc_cal`;
- moduły `wsc_*` z `common/firmware`, filtry CAN po adresie;
- układ bitu CAN BS1 5 / BS2 2 / SJW 2;
- kontrola zakresów konfiguracji z NVM.

Build 5:

- `GET_GNSS_DIAG`, `GET_SATS`, `GET_GNSS_INFO`;
- konfiguracja L76-L z parametrów węzła, łącze 38 400 bit/s z wykrywaniem
  prędkości;
- progi ważności rozwiązania `GNSS_MIN_SATS`, `GNSS_MAX_HDOP`.

Build 2 (`app-v0.1-build2`) nie był wgrywany.

Odbiór według [APLIKACJA.md](APLIKACJA.md) §7:

1. wgranie przez Hub;
2. `canconf full`;
3. zapis konfiguracji;
4. kalibracja torów zasilania z protokołem;
5. diagnostyka GNSS z protokołem (APLIKACJA §7 krok 6);
6. doba pracy.

## 8. Konfiguracja CubeMX — stan

### 8.1 Aplikacja — `firmware/CanGnssNode/CanGnssNode.ioc`

| Blok | Ustawienie |
|---|---|
| RCC | MSI 4 MHz (Range 6), AHB/APB /1; Voltage Scale 2; LSE, HSI, PLL wyłączone (LSE bypass i tryb PLL MSI włącza kod) |
| CAN1 | Prescaler 1, BS1 5 TQ, BS2 2 TQ, SJW 2 → 500 kbit/s, 75 % (ADR 0009 CanBusCommon, od build 4); Transmit FIFO Priority, Time Triggered Mode, Automatic Retransmission: ENABLE (wymaganie ADR 0008); Automatic Bus-Off: DISABLE |
| TIM2 | wewnętrzny, prescaler 0, okres 0xFFFFFFFF; CH2 input capture, zbocze narastające, filtr 4 |
| USART2 | 9600 8N1 przy starcie, overrun wyłączony; RX DMA1 Ch6 circular, TX DMA1 Ch7 normal. Prędkość roboczą (domyślnie 38 400) ustawia w biegu `gnss_cfg` (ADR 0008) |
| I2C1 | 100 kHz (Timing 0x00100D14); RX DMA2 Ch6, TX DMA2 Ch7 |
| ADC1 | IN11, IN12, VREFINT, TEMP (640,5 / 247,5 / 640,5 / 640,5 cyklu); scan, bez trybu ciągłego, wyzwalanie programowe; oversampling 16×, przesunięcie 2; DMA1 Ch1 normal |
| GPIO | PA5, PA9, PA10, PB0, PB4 — wyjścia Low bez podciągnięć; PB5 EXTI falling z pull-up; PA15 wejście |
| NVIC | 0: CAN1_TX, CAN1_RX0, TIM2 · 1: CAN1_SCE · 2: USART2, DMA1 Ch6/Ch7, EXTI9_5 · 3: I2C1 EV/ER, DMA2 Ch6/Ch7, DMA1 Ch1 · 15: SysTick |

Poza CubeMX: linker `FLASH ORIGIN 0x08004000, LENGTH 0x3B800`, sekcja
`.noinit (NOLOAD)`; `SCB->VTOR = 0x08004000` w `USER CODE 1`.

### 8.2 Bootloader — `firmware/CanGnssNode_BL/CanGnssNode_BL.ioc`

| Blok | Ustawienie |
|---|---|
| RCC | MSI 4 MHz |
| CAN1 | Prescaler 1, BS1 6 TQ, BS2 1 TQ, SJW 1 (87,5 %), Time Triggered Mode: DISABLE; bez NVIC (odpytywanie FIFO). Retransmisję wymusza też `bl_can_setup()` wspólnych źródeł, niezależnie od `.ioc`. Od podmodułu `5bae98f` `bl_can_setup()` wymusza też BS1 5 / BS2 2 / SJW 2 (ADR 0009 CanBusCommon); wgrany obraz bootloadera pochodzi z `6f5bf52` i ma jeszcze układ 87,5 %, przebudowa przy najbliższej pracy z SWD ([ADR 0007](adr/0007-migracja-rewizja-2-2.md) pkt 9) |
| GPIO | PA9 `CAN_S`, PA10 `CAN_R_CTRL` — wyjścia Low bez podciągnięć |
| Pozostałe | bez USART, ADC, TIM; PA5 i PB4 w stanie po resecie |

Poza CubeMX: folder połączony `Core/Common` → `common/platforms/st/stm32l4/bootloader`,
[`bl_board.h`](../firmware/CanGnssNode_BL/Core/Inc/bl_board.h)
(`BL_NODE_ID 0x20`, `BL_DEVICE_TYPE 0x0003`, `BL_VER_MINOR 1`),
`bl_core_run(&hcan1)` w `USER CODE 2`, linker `FLASH LENGTH = 16K`.

## 9. Zagadnienia otwarte

- **Przyporządkowanie zdania NMEA do zbocza PPS** — rozstrzyga pomiar w E1;
  od niego zależy, czy `UNIX` w `SET_TIME_SYNC` to sekunda zbocza, czy
  następna.
- **Zasilanie wsteczne IMU** z linii I2C przy wyłączonym kluczu — pomiar
  w E1; wynik określa rolę klucza ([ADR 0004](adr/0004-imu-przerwania-i-zasilanie.md)).
- **Zakres INA186** — przy wejściu 7 V i pełnym poborze odbiornika tor
  prądu zbliża się do nasycenia (ok. 30 mA); sprawdzenie w E1. Ogranicza
  też punkt B kalibracji prądu (ADR 0006).
- **Podciągnięcie R18** wyjścia MFP — jak w planie bazy.
- **Częstotliwość MSI po autotrimie.** Okres telemetrii w E1 odbiega od
  nominału o ok. 400–500 ppm.

  Hipoteza: MSIPLL zamyka pętlę na 122 × 32 768 Hz = 3 997 696 Hz, czyli
  −576 ppm od 4 MHz. SysTick i okresy zadań są wtedy liczone w tej
  podstawie.

  Rozstrzyga okres PPS zmierzony w TIM2: przy prawdziwej hipotezie
  ok. 3 997 696 taktów. Przed E4 podstawa czasu ma być liczona
  z rzeczywistej częstotliwości.
- **Zapas RAM między bootloaderem a `.noinit`.** Rekord usterek aplikacji
  leży pod 0x200016BC (build 6), a bootloader zajmuje RAM do 0x20000694. Zmiana
  rozmiaru `.data` i `.bss` aplikacji wymaga sprawdzenia mapy.

  Rozwiązanie trwałe: stały adres `.noinit` w skrypcie linkera, powyżej
  obszaru bootloadera.
