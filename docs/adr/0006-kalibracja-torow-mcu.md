# ADR 0006 — Kalibracja torów pomiarowych MCU

**Stan:** przyjęta; numery i silnik komendy zmienione przez [ADR 0007](0007-migracja-rewizja-2-2.md)
**Data:** 2026-12-13
**Dotyczy:** `node_adc` (przeliczenie i korekcja), `wsc_app` (`CAL_POINT`),
`wsc_config` (zakresy typów bez znaku), parametry `CAL_VIN_*`,
`CAL_ISENS_*`, `CAL_DATE`, procedura kalibracji z multimetrem HP 34401A

## Kontekst

MCU mierzy dwie wielkości przez elementy, których kalibracja fabryczna ST
nie obejmuje. Tory są takie same jak w CanGeigerProbe.

| Kanał | Układ | Główne źródła błędu |
|---|---|---|
| `SUPPLY_VOLTAGE` | `V_zas` (za D7) → dzielnik R25 1 MΩ / R26 100 kΩ → IN11 | tolerancja dzielnika (do ok. ±2 %), VREFINT_CAL, impedancja źródła 91 kΩ |
| `SUPPLY_CURRENT` | bocznik R27 0,5 Ω → INA186A4 (G = 200) → IN12 | offset wzmacniacza × 200 (rząd 100 µA), tolerancja bocznika i wzmocnienia, nasycenie przy ok. 32 mA |

Bez kalibracji błąd sięga ok. ±2,5 % i jest liniowy (wzmocnienie
i offset).

`VDDA` i `MCU_TEMP` korzystają z kalibracji fabrycznej (VREFINT_CAL,
TS_CAL1/2) i nie mają współczynników użytkownika.

Stan wyjściowy w obrazie `app-v0.1` build 2:

- współczynniki 0x34–0x37 istnieją, ale brak procedury;
- przeliczenie obcina wynik do pełnych mV na pinie ADC przed mnożeniem
  przez dzielnik, co daje krok 11 mV i 10 µA;
- pobór węzła waha się z pracą odbiornika GNSS.

Dostępne przyrządy:

- jeden multimetr HP 34401A;
- zasilacz laboratoryjny o niedokładnym wskazaniu;
- termometr (wartość informacyjna).

Kalibracja nie musi przeżyć aktualizacji firmware'u. Utracona jest
odtwarzana z protokołu albo powtarzana.

CanGeigerProbe rozstrzygnął tę samą sprawę w swoim ADR 0004, a ta decyzja
go przejmuje.

## Rozważane warianty

| Wariant | Ocena |
|---|---|
| A. Współczynniki liczone na hoście i wpisywane `WRITE_PARAM` | odrzucony — operator musi znać wartości nominalne węzła, a host liczyć; łatwo o pomyłkę |
| B. Węzeł zbiera pary (odczyt własny, wskazanie miernika) i sam liczy c0, c1 | **przyjęty**, jak w CanGeigerProbe ADR 0004 |
| C. Zapis NVM odporny na zmianę tablicy parametrów (rekordy według id) | odrzucony — utrata kalibracji przy aktualizacji jest dopuszczalna |
| D. Dwa multimetry, napięcie i prąd mierzone jednocześnie | odrzucony — każdy tor kalibrowany osobno, jednym przyrządem |

## Decyzja

### Część programowa

1. **Model liniowy** `y = c1 · y_nom + c0` dla `SUPPLY_VOLTAGE`
   i `SUPPLY_CURRENT`.
   - c0 w V albo A, c1 bez wymiaru.
   - Nieliniowość ADC, INA186 i dzielnika w zakresie pracy jest pomijalna.
2. **Korekcja w jednym miejscu** — `node_adc`, zaraz po przeliczeniu
   nominalnym. Telemetria, `READ_AVG` i `READ_SENSOR` widzą tę samą
   wartość. Flaga `CLAMPED` jest liczona z surowego odczytu ADC.
3. **Współczynniki w pamięci podręcznej** `node_adc`, wczytywane przy
   starcie oraz po `WRITE_PARAM`, `LOAD_DEFAULTS` i `CAL_POINT`.
4. **Przeliczenie bez obcinania:**
   - VDDA i napięcia na pinach liczone w µV, z zaokrąglaniem;
   - krok wyniku ok. 2,2 mV i 2 µA, czyli rozdzielczość 14-bitowego ADC
     po nadpróbkowaniu.
5. **Okno kalibracyjne:**
   - `node_adc` trzyma 16 ostatnich wartości nominalnych każdego toru, co
     daje 16 s przy `MEASURE_PERIOD` = 1 s;
   - zapamiętuje też, czy pomiar był nasycony.
6. **Komenda urządzenia `CAL_POINT` (0x85).** Rdzeń CanBusCommon bez zmian.
   - ARG = wielkość: 0x12 `SUPPLY_VOLTAGE` albo 0x13 `SUPPLY_CURRENT`.
     Każdy tor ma osobną parę punktów i osobne współczynniki.
   - Dane 5 B: numer punktu u8 (0 = A, 1 = B) i wskazanie miernika i32
     w jednostkach wielkości (mV, µA).
   - Węzeł paruje wskazanie ze średnią nominalną okna, bez korekcji.
     Bieżące współczynniki nie mają więc znaczenia, a zerowanie ich przed
     kalibracją jest zbędne.
   - Odpowiedź 6 B: średnia nominalna i32 i rozrzut okna u16 (max − min),
     w jednostkach wielkości. Rozrzut pokazuje operatorowi, czy punkt był
     stabilny.
   - Po punkcie B węzeł:
     1. liczy `c1 = (ref_B − ref_A) / (x_B − x_A)` i
        `c0 = ref_A − c1 · x_A`;
     2. sprawdza zakresy parametrów;
     3. wpisuje `CAL_*_C0/C1` i `CAL_DATE`;
     4. nadaje `CONFIG_CHANGED` dla każdego z nich.

     Gdy którykolwiek współczynnik wychodzi poza zakres, nic nie jest
     zapisywane.
   - Kody błędów:

     | Kod | Kiedy |
     |---|---|
     | `ERR_READONLY` | `CAL_LOCK` = 1 |
     | `ERR_NOT_READY` | niepełne okno, nasycony pomiar w oknie, punkt B bez A |
     | `ERR_OUT_OF_RANGE` | punkty bliżej niż 1 V albo 2 mA, współczynniki poza zakresem |
     | `ERR_BAD_PARAM` | inny kanał, krótkie dane |

   - Para A/B wygasa po 10 min i przy restarcie. Zmiany są trwałe dopiero
     po `SAVE_CONFIG`.
   - Numer 0x85 jest tymczasowy. W CanGeigerProbe ta sama komenda ma numer
     0x83, a u nas 0x83 zajmuje `GNSS_RESTART`. Do CanBusCommon zgłoszono
     propozycję komendy wspólnej.
7. **`CAL_DATE`** — parametr 0x38, u32, czas UNIX ostatniej kalibracji,
   kalibracyjny.
   - Węzeł wpisuje go przy punkcie B z MCP79410.
   - Wpisuje 0, gdy zegar nie był ustawiany od startu, czyli nie było
     `SET_TIME` ani przyjętego `SET_TIME_SYNC`.
   - Ręcznie można go zmienić przy `CAL_LOCK` = 0.
8. **Zakresy typów bez znaku** w `wsc_config` porównywane bez znaku.
   Granica u32 `CAL_DATE` (4294967295) leży w polu int32 jako −1, więc
   porównanie ze znakiem odrzucałoby każdy zapis. Poprawka jak
   w CanGeigerProbe.
9. **Utrata przy zmianie tablicy parametrów.** Zapis NVM zawiera liczbę
   parametrów, a zmiana tablicy przywraca wartości domyślne razem ze
   współczynnikami.
   - Parametr 0x38 dochodzi przed pierwszą kalibracją.
   - Po każdej aktualizacji zmieniającej liczbę parametrów współczynniki
     wpisuje się z protokołu (`WRITE_PARAM` przy `CAL_LOCK` = 0) albo
     kalibruje od nowa.

### Część metrologiczna

1. **`SUPPLY_VOLTAGE` to napięcie zasilania mierzone w `V_zas`**, za D7.
   - Spadek na D7 nie jest kompensowany: pomiar ma wskazywać, czy
     przetwornica dostaje dość napięcia.
   - Multimetr przykłada się do `V_zas` (katoda D7), nie do złącza.
     Wskazanie zasilacza nie jest używane.
2. **Kalibracja napięcia:**

   | Punkt | Napięcie |
   |---|---|
   | A | 9 V |
   | B | 24 V |
   | sprawdzenie | 12 V |

3. **Kalibracja prądu:** 34401A jako amperomierz szeregowo w zasilaniu,
   przy napięciu roboczym 12 V.

   | Punkt | Warunki | Prąd (szacunek) |
   |---|---|---|
   | A | bez dodatkowego obciążenia, GNSS śledzi satelity od kilku minut | ok. 20 mA |
   | B | dociążenie szyny 3,3 V rezystorem ok. 150 Ω, 0,25 W, z pinów VCC/GND złącza J2 (TC2030) | ok. 27 mA |
   | sprawdzenie | 24 V, bez obciążenia | — |

   - Prąd dzielnika R25/R26 (ok. 11 µA przy 12 V) płynie poza bocznikiem
     i trafia do c0.
   - Każdy punkt musi być bez `CLAMPED`.
   - Rozpiętość punktów jest mała, bo węzeł nie schodzi poniżej ok. 20 mA,
     a offset wynika z ekstrapolacji.
   - Od E3 punkt A wykonuje się przy `EN_GNSS` = 0 (ok. 5 mA), a
     kalibrację prądu się powtarza.
4. **Pomiar w punkcie.** Multimetr uśrednia przez ok. 16 s: funkcja
   MATH/STATS 34401A, NPLC 10. `CAL_POINT` wysyła się na końcu tego okna,
   bo węzeł uśrednia swoje 16 s wstecz. Punkt powtarza się, gdy rozrzut
   węzła przekracza:
   - 20 mV dla napięcia;
   - 200 µA dla prądu.
5. **Sprawdzenie** w punkcie niebiorącym udziału w dopasowaniu.
   Kryteria jak w CanGeigerProbe:
   - `SUPPLY_VOLTAGE` ±0,5 % ±20 mV;
   - `SUPPLY_CURRENT` ±2 % ±20 µA.
6. **`VDDA`:** sprawdzenie 34401A na 3,3 V przy J2. Kryterium ±1 %.
   Odchyłka VDDA wchodzi do c1 obu torów w chwili kalibracji.
7. **Warunki i ślad.** Protokół `docs/pomiary/kalibracja-<data>.md`
   według [szablonu](../pomiary/kalibracja-SZABLON.md) zawiera:
   - nagrzewanie ok. 10 min;
   - temperaturę otoczenia (informacyjnie) i `MCU_TEMP`;
   - przyrząd (model, numer, ważność wzorcowania);
   - punkty, współczynniki i wynik sprawdzenia.

   Protokół służy też do odtworzenia współczynników po ich utracie.
8. **Dryft** temperaturowy sprawdzany w dobowym teście E8. Człon
   temperaturowy wprowadza się tylko, jeśli dryft okaże się istotny.

## Konsekwencje

- `device.yaml` dostaje komendę 0x85 i parametr 0x38 (zakres urządzenia);
  rdzeń CanBusCommon bez zmian.
- Liczba parametrów rośnie z 33 do 34, więc pierwsza aktualizacja
  przywraca wartości domyślne. Przed kalibracją jest to bez skutków.
- Zgłoszenie do CanBusCommon: `CAL_POINT` jako komenda wspólnej praktyki
  i `CAL_DATE` jako parametr wspólny, żeby oba węzły i host używały
  jednego numeru.
- Zgłoszenie do CanSensorHub: okno „Kalibracja toru”, wspólne
  z CanGeigerProbe — pole wskazania miernika, punkty A/B, średnia
  i rozrzut, blokada i zapis.
- Kalibracja egzemplarza #1 wchodzi do zamknięcia E2, po zaliczeniu
  `canconf`.

## Zmiana 2026-12-14 (ADR 0007)

Zgłoszenie do CanBusCommon przyjęto w rewizji 2.2. Od obrazu build 4:

- `CAL_POINT` ma numer wspólny 0x23 (zamiast 0x85);
- `CAL_DATE` jest parametrem uniwersalnym 0x0D (zamiast 0x38);
- komendę obsługuje wspólny silnik `wsc_cal`. Minimalny odstęp punktów
  wynosi 5 % i co najmniej 1 jednostkę (zamiast 1 V / 2 mA). Kolejność
  odmów jest normatywna: `ERR_BAD_PARAM`, `ERR_READONLY`, `ERR_NOT_READY`,
  `ERR_OUT_OF_RANGE`.

Model, okno, punkty pomiarowe i kryteria pozostają bez zmian. Punkty
z części metrologicznej (pkt 2 i 3: 9/24 V, ok. 20/27 mA) spełniają nową
regułę odstępu.
