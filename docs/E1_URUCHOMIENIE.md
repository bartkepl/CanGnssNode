# E1 — Uruchomienie sprzętu

**Stan na: 2026-12-13** · Dotyczy: egzemplarze płytki `hw-v1.0`, montaż
etapowy (najpierw bez L76-L i FXOS8700CQ).

Procedura uruchomienia płytki od pierwszego zasilenia do aplikacji wgranej
przez bootloader CAN. Kolejność kroków jest celowa: każdy krok korzysta tylko
z elementów sprawdzonych wcześniej. Wyniki zapisywane są w
`docs/pomiary/E1.md` (tabela na końcu dokumentu).

Kryterium zakończenia etapu (PLAN.md §7): ramki na magistrali, aplikacja
wgrana przez bootloader CAN, wyniki kroków 1–9 zapisane.

## Zasady

- **Diagnostyka wyłącznie przez magistralę.** Programator SWD służy do
  pierwszego wgrania bootloadera i do odzysku przy błędzie nie do
  zdiagnozowania inaczej. Każda obserwacja firmware w tej procedurze jest
  ramką CanBusCommon: zdarzeniem, telemetrią albo odpowiedzią na komendę
  uniwersalną lub własną z `protocol/device.yaml`.
- **Węzeł potwierdzający na magistrali.** Bez drugiego węzła (adapter hosta
  potwierdza ramki) automatyczna retransmisja (ADR 0008 CanBusCommon) nadaje
  ramkę bez przerwy; pobór i obraz magistrali odpowiadają wtedy ciągłemu
  nadawaniu.
- **Każdy obraz wgrany na sprzęt trafia przed wgraniem do `releases/`**
  (`common/tools/archive_release.py`, `MANIFEST.txt`).

## Warunki wstępne

| Element | Stan wymagany |
|---|---|
| U4 (L76-L), U5 (FXOS8700CQ) | w pierwszym podejściu niezamontowane; kroki 7 i 8 po montażu |
| U5 — pady | na `hw-v1.0` pady U5 są pod maską (footprint bez warstwy maski, poprawiony w `e38805a`); przed montażem FXOS maska zeskrobana z 16 padów |
| BT1 (MS621FE) | dowolnie; przy montażu sprawdzona polaryzacja (+ do `V_BCKP`) |
| Zasilacz | laboratoryjny, 12 V, ograniczenie 50 mA |
| Przyrządy | multimetr, oscyloskop, adapter CAN hosta (CanSensorHub), programator SWD (UniProg) tylko do kroku 3 |
| Firmware | `CanGnssNode_BL` (bootloader 1.1), obraz aplikacji `app-v0.0-build1` z `releases/` |

## 1. Kontrola przed zasileniem

1. Oględziny: mostki pod IC1 (LT8606, DFN raster 0,45 mm), U1 (QFN32), IC8,
   U3, Y1; polaryzacja D6, D8 (katoda do szyny), D7 (katoda do `V_zas`),
   D27, D10, D9, tranzystory Q1–Q6, BT1.
2. Wartości elementów krytycznych:

   | Element | Wartość | Skutek zamiany |
   |---|---|---|
   | R3 | 187 kΩ | R3 = 18,2 kΩ (zamiana z R1) daje ok. 43 V na szynie +5 V |
   | R1 | 18,2 kΩ | częstotliwość LT8606 |
   | R2 | 1 MΩ | +5 V = 0,778 × (1 + R2/R3) = 4,94 V |
   | R4 / R5 | 1 MΩ / 187 kΩ | próg startu ok. 6,3 V |
   | R27 | 0,5 Ω | bocznik pomiaru prądu |

3. Rezystancje (bez zasilania):

   | Między | Oczekiwane | Alarm |
   |---|---|---|
   | `V_zas` – GND | rośnie przy ładowaniu C20, > 100 kΩ | < 1 kΩ |
   | +5 V – GND | > 10 kΩ | < 100 Ω |
   | +3,3 V – GND | > 1 kΩ | < 50 Ω |
   | +5 V – +3,3 V | brak zwarcia | ≈ 0 Ω |
   | CAN_H – CAN_L | > 10 kΩ (terminacja wyłączona) | ≈ 118 Ω |
   | `V_BCKP` (z BT1) | napięcie ogniwa 2,5–3,1 V | 0 V lub ujemne |

## 2. Pierwsze zasilenie

1. 12 V, ograniczenie 50 mA. Prąd spoczynkowy z pustym MCU zapisać jako
   odniesienie (kilka mA).
2. Napięcia: +5 V = 4,94 V ± 2 %, +3,3 V = 3,30 V ± 2 %, VDDA (za FB3)
   ≈ +3,3 V, INTVCC LT8606 ≈ 3,4 V, `VIN_SENSE` ≈ `V_zas`/11.
3. Próg pracy: zmniejszać Vin do zaniku +5 V (oczekiwane ok. 6 V), zwiększać
   do 32 V.
4. Temperatura LT8606, L1, MCP1700, R27 po minucie pracy.
5. Odwrotna polaryzacja (12 V, ograniczenie 10 mA): prąd ≈ 0 (D7).

## 3. Bootloader (SWD)

1. Wgranie `CanGnssNode_BL` przez SWD (Tag-Connect J2).
2. Na fabrycznie czystym STM32L4 po pierwszym zapisie start nadal prowadzi do
   pamięci systemowej (flaga `PEMPTY`, FLASH_SR bit 17). Zanik zasilania albo
   skasowanie flagi (zapis 1 do bitu 17) i reset kończą ten stan.
3. Bez aplikacji bootloader zostaje w trybie programowania: CAN_H–CAN_L
   ≈ 118 Ω przy zasilonej płytce (terminacja załączona), STBY ATA6561 w stanie
   niskim, przyrost poboru ok. 7 mA (PhotoMOS terminacji).
4. CanSensorHub, narzędzie bootloadera, moduł CanGnssNode: `HELLO` z adresu
   0x20 zwraca wersję 1.1, `device_type` = 0x0003, `app_valid` = 0.

## 4. Aplikacja przez bootloader CAN

1. Obraz `releases/app-v0.0-build1/CanGnssNode.bin`, CanSensorHub bez
   komendy wejścia do bootloadera (aplikacji jeszcze nie ma).
2. Po `GO` węzeł nadaje zdarzenie `BOOT` (źródło 0x00):
   `RESET_CAUSE` = przyczyna ostatniego resetu sprzętowego (skok z
   bootloadera nie jest resetem, a bootloader nie kasuje flag `RCC_CSR`;
   po włączeniu zasilania 0x30, BOR_POR + PIN), `PROTO_VERSION` = 1,
   `POST_MASK` = 0 (test SRAM2 i CRC obrazu względem metadanych bootloadera
   zaliczone). Bit `SOFT` pojawia się po cyklu z kroku 4.
3. `GET_INFO`: wersja 0.0, build 1, węzeł 0x20, `DEVICE_TYPE` 0x0003, profil 2,
   `CAPABILITIES` = 0x0002_0119 (TELEMETRY, RTC, BOOTLOADER, COUNTERS, GNSS —
   wyłącznie zdolności obrazu E1).
4. Pełny cykl aktualizacji: `ENTER_BOOTLOADER` (bajt 0xB0) z działającej
   aplikacji, ponowne wgranie tego samego obrazu, `BOOT` po skoku.
5. Okno „knock”: wyłączenie zasilania, `HELLO` wysyłane w pętli podczas
   włączenia — bootloader zostaje w trybie programowania.

## 5. Zegar: MCP79410 i LSE

1. `GET_STATUS`: bity `RTC_OK` (MCP79410 odpowiada na I2C, oscylator
   wystartowany) i `LSE_ACTIVE` (wyjście MFP 32,768 kHz przyjęte jako LSE,
   autotrim MSI aktywny). Ten sam stan niesie bit `LSE` w `HEARTBEAT`.
2. Oscyloskop na PC14: przebieg 32,768 kHz, zbocza przy R18 = 10 kΩ.
3. `SET_TIME` / `GET_TIME`: zapis i odczyt czasu, różnica po minucie ≤ 1 s.
4. Próby R18 (10 kΩ → 47 kΩ → 100 kΩ): kształt zboczy na PC14, `LSE_ACTIVE`,
   pobór prądu. Wartość docelowa do PLAN.md §9.
5. Po zaniku zasilania (z BT1): `GET_TIME` po ponownym włączeniu zachowuje
   czas.

## 6. Tory ADC i magistrala

1. Telemetria co `TELEMETRY_PERIOD` (2 s): `SUPPLY_VOLTAGE` (0x12),
   `SUPPLY_CURRENT` (0x13), `MCU_TEMP` (0x0A), `VDDA` (0x0B), znacznik `VALID`.
2. `SUPPLY_VOLTAGE` wobec multimetru na `V_zas` przy 7, 12, 24 i 32 V.
3. `SUPPLY_CURRENT` wobec amperomierza w szeregu z zasilaczem. INA186A4
   (G = 200, 0,5 Ω) nasyca się przy ok. 33 mA; ramka niesie wtedy znacznik
   `RANGE_WARN`. Pomiar przy 7 V (największy prąd wejściowy) rozstrzyga
   zagadnienie otwarte PLAN.md §9.
4. `VDDA` ≈ 3,30 V; `MCU_TEMP` zgodna z temperaturą otoczenia ± 3 °C po
   ustaleniu.
5. `GET_COUNTERS`: `TX_FRAMES` rośnie o liczbę ramek nadanych (liczone przy
   TXOK = 1), `TX_DROPPED` = 0, `BUSOFF` = 0.
6. Magistrala z MPSWP i MPCC: brak kolizji adresów, `HEARTBEAT` co 10 s
   z każdego węzła.

## 7. GNSS (po montażu L76-L)

Do montażu L76-L węzeł zgłasza `SENSOR_FAULT` dla czujnika `GNSS` (0x20)
3 s po starcie, a `GET_STATUS` ma bit czujnika w polu `FAULT`.

1. Po montażu: `SENSOR_BACK` dla `GNSS`, kanały 0x50–0x57 w telemetrii
   (bez rozwiązania `VALID` = 0).
2. `GET_SKY`: satelity widoczne i C/N0 — ocena anteny ATIGG1540-1.
3. Rozwiązanie: `READ_FIX` (32 B) i kanały pozycji z `VALID` = 1. Czas od
   włączenia do rozwiązania zapisany jako TTFF (zimny start).
4. Oscyloskop na PA1: impuls PPS co 1 s po uzyskaniu rozwiązania.
5. **Przyporządkowanie zdania RMC do zbocza PPS** (ADR 0002): obraz przyjmuje,
   że czas w RMC opisuje zbocze poprzedzające zdanie. `GET_GNSS_TIME`
   porównany z zegarem hosta zsynchronizowanym przez NTP: różnica ≈ 0 s
   (z dokładnością opóźnień hosta) potwierdza hipotezę, różnica ≈ 1 s ją
   obala. `QUALITY` = 0x03 (FIX + PPS) przy regularnym PPS. Wynik zapisywany
   w ADR 0002.
6. `GNSS_RESTART` (0xC5, typ 3 = zimny): odpowiedź `OK`, utrata i ponowne
   uzyskanie rozwiązania.

## 8. IMU (po montażu FXOS8700CQ)

Obraz E1 przy starcie załącza zasilanie IMU (`IMU_EN`), odczytuje
`WHO_AM_I` i wyłącza zasilanie. Bez odpowiedzi 0xC7 węzeł zgłasza
`SENSOR_FAULT` dla czujnika `FXOS8700CQ` (0x21).

1. Po montażu: brak `SENSOR_FAULT` dla 0x21 po starcie, bit czujnika w polu
   `PRESENT` odpowiedzi `GET_STATUS`.
2. **Zasilanie wsteczne z linii I2C** (ADR 0004): przy `IMU_EN` = 0 napięcie
   na C58–C60 (za FB7). Wartość powyżej ok. 1 V oznacza zasilanie układu przez
   diody ochronne wejść SDA/SCL. Równolegle `GET_TIME` w pętli: błędy I2C
   (`I2C_ERR` w `GET_COUNTERS` i `HEARTBEAT`) wskazują obciążenie magistrali
   przez wyłączony układ.

## 9. Pobór prądu

| Stan | Oczekiwane (12 V) |
|---|---|
| Pusty MCU | kilka mA |
| Bootloader, terminacja załączona | + ok. 7 mA |
| Aplikacja E1, bez L76-L | do zmierzenia |
| Aplikacja E1, L76-L śledzi | + ok. 25 mA po stronie 3,3 V |

## Zapis wyników — `docs/pomiary/E1.md`

| Krok | Wielkość | Oczekiwane | Zmierzone | Przyrząd | Data | Uwagi |
|---|---|---|---|---|---|---|
| 2.2 | +5 V | 4,94 V | | | | |
| … | | | | | | |

Rozbieżności z oczekiwaniami trafiają do PLAN.md §9 albo — gdy zmieniają
decyzję — do ADR.
