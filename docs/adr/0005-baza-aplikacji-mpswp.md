# 0005. Baza aplikacji wzorowana na MPSWP

**Stan:** przyjęta ·
**Data:** 2026-12-13 ·
**Dotyczy:** `firmware/CanGnssNode/Core` (etap E2 i dalsze), PLAN.md §7

## Kontekst

- Plan z etapu E0 zakładał, że baza aplikacji (moduły `wsc_*`) zostanie
  przejęta z MPCC i będzie wspólna z CanGeigerProbe. Obraz E1 używał z tej
  bazy tylko `wsc_can`, `wsc_clock` i `wsc_mcp79410`.
- MPSWP i MPCC mają tę samą rodzinę modułów `wsc_*`. Najdojrzalsza jest
  aplikacja MPSWP (v3.4 build 15): badanie `canconf` na poziomie readonly
  dało 84 PASS, 0 FAIL i 1 WARN, a test doby pracy zakończył się bez resetów
  i bez straconych ramek.
- Nadrzędnym wymaganiem rodziny jest zgodność z CanBusCommon (profil 2,
  rewizja 2.1): CONFORMANCE.md i katalog kontroli testera `canconf`.
  MPSWP powstał wcześniej niż część wymagań rewizji 2.1 (odbiorca osi
  czasu, status rozszerzony 13 B).

## Rozważane warianty

1. **Baza z MPCC** (plan E0). Ten sam zestaw modułów, ale aplikacja mniej
   sprawdzona w długiej pracy.
2. **Baza z MPSWP.** Moduły i układ warstwy aplikacji w wersji najdłużej
   sprawdzanej na sprzęcie.
3. **Własna aplikacja** rozwijana z obrazu E1. Mniej kodu, ale bez
   sprawdzonych mechanizmów niezawodności (rekord usterek, watchdog,
   autotesty okresowe).

## Decyzja

Wariant 2. Gdy MPSWP i CanBusCommon się różnią, rozstrzyga CanBusCommon.

1. **Moduły przejęte bez zmian w logice** (znacznik pochodzenia w nagłówku
   pliku: MPSWP @ 8a686e9): `wsc_config`, `wsc_nvm_flash`, `wsc_safety`,
   `wsc_watchdog`, `wsc_sched`. Z obrazu E1 pozostają `wsc_can`,
   `wsc_clock` i `wsc_mcp79410` (MPCC @ 351806e, ta sama rodzina).
2. **Moduły przejęte ze zmianami:**
   - `wsc_selftest`: POST porównuje dodatkowo CRC32 obrazu z metadanymi
     bootloadera. MPSWP ustala wzorzec CRC dopiero przy starcie, więc nie
     wykrywa uszkodzenia obecnego już w chwili uruchomienia.
   - `wsc_status`: stan czujników z `node_sensors`. `SENSORS_OK`
     i `NO_SENSORS` liczone z liczby czujników dostarczających dane, czyli
     tak, jak sprawdza je kontrola CMD-006. Bez VBAT, bo płytka nie ma
     baterii na wejściu ADC.
3. **Warstwa aplikacji** `wsc_app` ma układ MPSWP: planista zadań,
   rozdzielnik komend, zadania telemetrii, HEARTBEAT i autotestu okresowego,
   sondowanie konfliktu adresów, odłożony reset. Część zależna od węzła
   jest w modułach własnych:
   - `node_sensors`: stan czujników, kanały, odczyty `READ_SENSOR`;
   - `node_timesync`: odbiorca osi czasu;
   - `node_adc`: tory analogowe;
   - `gnss_port` i `gnss_nmea`: odbiornik GNSS.
4. **Odstępstwa od MPSWP wymagane przez CanBusCommon:**
   - **`CAPABILITIES`** zgłasza wyłącznie zdolności zaimplementowane
     w obrazie, a nie pełny zestaw z `device.yaml` (CAP-010, CAP-011).
   - **Parametry funkcji przyszłych etapów są niewidoczne na magistrali.**
     `LIST_PARAMS` ich nie wymienia, a `READ_PARAM` i `WRITE_PARAM` zwracają
     `ERR_BAD_PARAM`. Parametr bez działania jest tym samym, czym zdolność
     zgłoszona bez implementacji. Ponadto tester rozstrzyga zdolność
     `TIME_SOURCE` po obecności parametru 0x0B. Wartości wszystkich
     parametrów z `device.yaml` są przechowywane w NVM od początku; kolejne
     etapy tylko je odsłaniają.
   - **Nasycenie wzmacniacza prądu (INA186)** jest oznaczane flagą
     `CLAMPED` (bit 5), a nie `RANGE_WARN`. `RANGE_WARN` wymaga zdolności
     `RANGE_LIMITS` (TLM-006, SEN-010), której węzeł nie ma. Obraz E1
     ustawiał `RANGE_WARN`.
   - **`SET_TIME_SYNC`** obsługiwane według reguły odbiorcy rewizji 2.1
     (czas.md):
     - wybór źródła według jakości;
     - zapamiętanie `ARG` i chwili przyjęcia;
     - zapis MCP79410 odłożony do pełnej sekundy;
     - bit `TIME_SYNCED` w HEARTBEAT.

     MPSWP przyjmuje każdą ramkę.
   - **`GET_STATUS_EXT`** ma 13 B z polami `TIME_SOURCE` i `TIME_AGE_S`.
     Flaga `TIME_UNSYNCED` oznacza brak przyjętej synchronizacji od startu,
     spójnie z CMD-016.
5. **Odstępstwa od MPSWP wynikające z tego węzła:**
   - `LOAD_DEFAULTS` od razu stosuje wszystkie parametry działające w biegu,
     w tym adres i terminację. Dzięki temu `NODE_ID` odczytany po komendzie
     zgadza się z adresem.
   - `SET_TIME` sprawdza zakres pól (`ERR_OUT_OF_RANGE`).
   - Odpowiedzi `STREAM` powtarzają `ARG` żądania.
6. **Nieprzejęte:**
   - `wsc_i2c` (nieblokujący menedżer I2C) — wchodzi w E5 razem z IMU,
     które pierwsze potrzebuje ciągłego ruchu na magistrali I2C;
   - `wsc_fusion`, `wsc_calib`, `wsc_limits` — fuzja, kalibracja
     wielomianowa i limity zakresów nie dotyczą tego węzła;
   - `wsc_adc`, `wsc_sensors`, `drv_sensors` — zastąpione modułami
     `node_adc` i `node_sensors`.

## Konsekwencje

- Plan E0 (baza z MPCC, wspólna z CanGeigerProbe) zostaje zastąpiony.
  Moduły obu źródeł są tej samej rodziny, więc CanGeigerProbe może przejąć
  zmiany z tego repozytorium bez przebudowy.
- Moduły `wsc_*` są kopiowane między repozytoriami ze znacznikiem
  pochodzenia. Rozbieżności śledzi się porównaniem plików. Przeniesienie
  bazy firmware do CanBusCommon to sprawa warstwy wspólnej; propozycja
  została zgłoszona do skrzynki CanBusCommon.
- Obraz każdego etapu zgłasza w `CAPABILITIES` i `LIST_PARAMS` inny
  podzbiór niż `device.yaml`. Hosty generujące tabele z `device.yaml`
  (CanSensorHub) muszą przyjmować `ERR_BAD_PARAM` dla parametru
  nieodsłoniętego jako stan prawidłowy.
