# Protokół kalibracji torów MCU — egzemplarz #<nr>, <RRRR-MM-DD>

Procedura: [ADR 0006](../adr/0006-kalibracja-torow-mcu.md), część
metrologiczna. Kopię pliku zapisuje się jako `kalibracja-<RRRR-MM-DD>.md`.

## Warunki

| Pozycja | Wartość |
|---|---|
| Egzemplarz (UID z `GET_INFO`) | |
| Obraz aplikacji | `app-v…-build…` |
| Przyrząd | HP 34401A, nr …, wzorcowanie ważne do … |
| Nastawy przyrządu | NPLC 10, MATH/STATS, ok. 16 s na punkt |
| Temperatura otoczenia (informacyjnie) | … °C |
| `MCU_TEMP` na początku / na końcu | … / … °C |
| Nagrzewanie | … min |

## VDDA (sprawdzenie)

| 34401A na 3,3 V (J2) | `VDDA` węzła | Odchyłka | Kryterium | Wynik |
|---|---|---|---|---|
| … mV | … mV | … % | ±1 % | |

## Napięcie zasilania (`SUPPLY_VOLTAGE`, 34401A na katodzie D7)

| Punkt | 34401A [mV] | Średnia węzła X [mV] | Rozrzut [mV] |
|---|---|---|---|
| A (9 V) | | | |
| B (24 V) | | | |

Wynik `CAL_POINT` B: `CAL_VIN_C0` = … V, `CAL_VIN_C1` = …

| Sprawdzenie | 34401A [mV] | `SUPPLY_VOLTAGE` po kalibracji [mV] | Odchyłka | Kryterium | Wynik |
|---|---|---|---|---|---|
| 12 V | | | | ±0,5 % ±20 mV | |

## Prąd zasilania (`SUPPLY_CURRENT`, 34401A szeregowo, 12 V)

| Punkt | Warunki | 34401A [µA] | Średnia węzła X [µA] | Rozrzut [µA] |
|---|---|---|---|---|
| A | bez obciążenia, GNSS śledzi | | | |
| B | 150 Ω na 3,3 V (J2) | | | |

Wynik `CAL_POINT` B: `CAL_ISENS_C0` = … A, `CAL_ISENS_C1` = …

| Sprawdzenie | 34401A [µA] | `SUPPLY_CURRENT` po kalibracji [µA] | Odchyłka | Kryterium | Wynik |
|---|---|---|---|---|---|
| 24 V, bez obciążenia | | | | ±2 % ±20 µA | |

## Zamknięcie

| Pozycja | Wartość |
|---|---|
| `CAL_DATE` | … (UNIX) |
| `CAL_LOCK` = 1, potem `SAVE_CONFIG` | wykonane / niewykonane |
| Odczyt kontrolny parametrów 0x34–0x37 i `CAL_DATE` 0x0D po restarcie | zgodny / niezgodny |

Odtworzenie po utracie kalibracji: przy `CAL_LOCK` = 0 wpisać
`WRITE_PARAM` 0x34–0x37 i 0x0D z wartościami powyżej, potem `CAL_LOCK` = 1
i `SAVE_CONFIG`.
