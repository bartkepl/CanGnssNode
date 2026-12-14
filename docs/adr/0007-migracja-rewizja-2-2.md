# ADR 0007 — Przejście na rewizję 2.2 i wspólną bazę firmware

**Stan:** przyjęta
**Data:** 2026-12-14
**Dotyczy:** podmoduł `common/`, `device.yaml` (`CAL_POINT`, `CAL_DATE`,
`calibration_channels`), moduły `wsc_*` i `node_timesync`, `node_cal`,
`node_adc`, `wsc_app`, układ bitu CAN aplikacji, obraz `app-v0.2-build4`

## Kontekst

CanBusCommon przyjął dwa zgłoszenia tego węzła (2026-12-13):

- **Rewizja 2.2** ([ADR 0010 CanBusCommon](../../common/docs/adr/0010-kalibracja-w-wezle.md)).
  Kalibracja liczona w węźle staje się komendą wspólną:
  - `CAL_POINT` 0x23;
  - zdolność `CAL_POINT` (bit 22);
  - parametr uniwersalny `CAL_DATE` 0x0D;
  - sekcja `calibration_channels` w `device.yaml`;
  - normatywna kolejność odmów.
- **Wspólna baza firmware** ([ADR 0011 CanBusCommon](../../common/docs/adr/0011-wspolna-baza-firmware.md)).
  Katalog `common/firmware` z modułami `wsc_*`, konfiguracja płytki
  w `wsc_port.h`. Nowe moduły:
  - `wsc_timesync` — powstał z `node_timesync` tego węzła;
  - `wsc_cal` — silnik `CAL_POINT`.

W tej samej serii zapadła decyzja o taktowaniu bitu CAN
([ADR 0009 CanBusCommon](../../common/docs/adr/0009-taktowanie-bitu-can.md)).
Węzeł taktowany MSI bez korekty z LSE ma używać układu o tolerancji zegara
co najmniej 0,9 %. Układ BS1 6 / BS2 1 / SJW 1 daje 0,48 %, układ
BS1 5 / BS2 2 / SJW 2 daje 0,98 %.

Obraz build 3 (rewizja 2.1, `CAL_POINT` 0x85, `CAL_DATE` 0x38, własne
kopie `wsc_*`) nie był jeszcze wgrany ani kalibrowany.

## Rozważane warianty

- **Zostać przy rewizji 2.1.** Węzeł działa bez zmian, bo rewizja 2.2 jest
  zgodna wstecz. Odrzucone: kalibracja pozostałaby komendą urządzenia
  z numerem innym niż w CanGeigerProbe, a kreator kalibracji w CanSensorHub
  musiałby obsługiwać dwa warianty.
- **Rewizja 2.2 z zachowaniem lokalnych kopii `wsc_*`.** Odrzucone:
  kopie rozjeżdżają się z bazą wspólną. Różnice już teraz dotyczą
  `wsc_status`, filtrów w `wsc_can` i `wsc_timesync`.
- **Rewizja 2.2 i wspólna baza w jednym obrazie** — wybrane. Zmiana
  numerów parametrów i tak przywraca wartości domyślne w NVM. Lepiej, żeby
  stało się to raz, przed pierwszą kalibracją.

## Decyzja

1. **Podmoduł `common/`** przechodzi z `6f5bf52` na `5bae98f` (rewizja 2.2).
   `base_hash` zmienia się z `46c5b193bd6273b0` na `3a7233327025a3c7`.
2. **`device.yaml`:**
   - komenda urządzenia 0x85 i parametr 0x38 zostają usunięte;
   - dochodzi zdolność `CAL_POINT`;
   - `CAL_DATE` przechodzi do parametrów uniwersalnych (0x0D);
   - dochodzi sekcja `calibration_channels`: `SUPPLY_VOLTAGE` →
     `CAL_VIN_C0`/`CAL_VIN_C1`, `SUPPLY_CURRENT` →
     `CAL_ISENS_C0`/`CAL_ISENS_C1`;
   - wersja 0.2, build 4.
3. **Moduły wspólne bez kopii.** Pliki `wsc_*` i `node_timesync` zostają
   usunięte z `Core/`. Projekt CubeIDE kompiluje `common/firmware/Src`
   przez folder połączony `Core/WscSrc`. Nagłówki dołącza ścieżka
   `../../../common/firmware/Inc` (względem katalogu budowania). Folderu
   połączonego jako ścieżki nagłówków nie używa się, bo kompilator go nie
   widzi. Konfiguracja płytki jest w `Core/Inc/wsc_port.h`; wartości są
   takie same jak w dotychczasowych kopiach.
4. **Kalibracja na silniku `wsc_cal`.** Porty są w `node_cal`:
   - `nominal` — okno 16 pomiarów z `node_adc_window`. Okno niepełne albo
     z nasyceniem INA186 daje `ERR_NOT_READY`;
   - `rtc_unix` — MCP79410. Zwraca 0, gdy od startu nie było `SET_TIME`
     ani przyjętej synchronizacji;
   - `changed` — przeładowanie współczynników w `node_adc`;
   - odpowiedź 6 B z `SPREAD`.

   `node_adc` bierze współczynniki z `wsc_cal_coeffs`, czyli w jednostkach
   wielkości (mV, µA). Metrologia, punkty i kryteria
   [ADR 0006](0006-kalibracja-torow-mcu.md) pozostają bez zmian.
   Silnik przejmuje dwie reguły: minimalny odstęp punktów (5 % i co
   najmniej 1 jednostka zamiast 1 V / 2 mA) i normatywną kolejność odmów.
5. **Status przez settery.** `wsc_app` podaje stan do `wsc_status`:
   - czujniki według `node_sensors`; `SENSORS_OK` ⇔ NHEALTHY > 0, tak jak
     w build 3;
   - ADC;
   - I2C = odpowiedź MCP79410 przy starcie;
   - okno inicjalizacji: dwa okresy pomiaru, nie mniej niż 5 s, ustalane
     przy starcie.
6. **Filtry CAN po adresie.** `wsc_can` przyjmuje tylko ramki z polem NODE
   równym adresowi węzła albo 0xFF. Zmiana `NODE_ID` przeładowuje filtry.
7. **Kontrola konfiguracji z NVM.** Nagłówek strony WSC1 sprawdza tylko
   liczbę parametrów. Build 3 i build 4 mają po 34 parametry, ale
   `CAL_DATE` jest w innym miejscu tablicy, więc wartości byłyby
   przesunięte. Dlatego po odczycie każdy parametr RW przechodzi kontrolę
   zakresu `wsc_config_set`. Pierwsza odrzucona wartość przywraca wartości
   domyślne i ustawia `NVM_ERROR` do najbliższego udanego `SAVE_CONFIG`.
   Symulacja na tablicach build 3 i build 4: konfiguracja domyślna build 3
   zostaje odrzucona (pierwsza na `EN_IMU`). Kontrola jest sprawą węzła,
   nie standardu: format strony NVM nie jest przesyłany po magistrali.
8. **Układ bitu CAN aplikacji:** BS1 5 / BS2 2 / SJW 2, Prescaler 1,
   punkt próbkowania 75 %, zmiana w `.ioc` i w `main.c`. Aplikacja może
   pracować na MSI bez korekty, gdy MCP79410 nie daje LSE.
9. **Bootloader bez zmian.** Ma układ BS1 6 / BS2 1 z `6f5bf52`. Wgranie
   nowego wymaga SWD, a programowania przez CAN używa się bez programatora.
   Bootloader jest przebudowywany przy pierwszej pracy z SWD albo od razu,
   jeśli przy wgrywaniu przez CAN zaczną ginąć ramki `PROG_DATA` (objaw
   z CanGeigerProbe opisany w ADR 0009 CanBusCommon).

## Konsekwencje

- Wydanie build 4 czeka na CanSensorHub. Walidator ekosystemu zgłasza błąd,
  dopóki `DeviceCapability` nie zna bitu 22, a maska
  `CangnssnodeCapabilities` nie zawiera `CalPoint`. Zgłoszenie:
  `CanSensorHub/.local/zgloszenia/2026-12-13-CanGnssNode-kalibracja-torow.md`.
- Build 3 nie jest kalibrowany. Pierwszy start build 4 po build 3
  z zapisaną konfiguracją przywraca wartości domyślne (pkt 7).
- `CAPABILITIES` obrazu: 0x004237FF. Pełny zestaw docelowy: 0x005237FF.
- Zależność od `common/firmware` jest tymczasowa. Standard CanBusCommon
  ma obejmować wyłącznie to, co przesyłane jest po magistrali, niezależnie
  od platformy, więc kod zależny od MCU i płytki zostanie z niego kiedyś
  wyprowadzony. Dlatego:
  - węzeł nie zgłasza do CanBusCommon propozycji dotyczących firmware'u
    (modułów `wsc_*`, formatu NVM, konfiguracji projektu CubeIDE);
  - zależność jest trzymana w wąskim miejscu: folder połączony
    `Core/WscSrc`, ścieżka nagłówków i `wsc_port.h`. Przy wyprowadzeniu
    bazy z CanBusCommon zmieniają się tylko te trzy miejsca;
  - zmiany zachowania potrzebne węzłowi robi się po stronie węzła (porty,
    `wsc_app`), jak kontrola konfiguracji z pkt 7.
- Rekord `.noinit` przesuwa się na 0x20000DC4. Nadal leży powyżej RAM
  bootloadera (0x694).
