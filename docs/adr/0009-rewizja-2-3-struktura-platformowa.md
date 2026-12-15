# 0009. Rewizja 2.3 i struktura platformowa CanBusCommon

**Stan:** przyjęta · **Data:** 2026-12-15
**Dotyczy:** podmoduł `common/`, projekty CubeIDE aplikacji i bootloadera,
wersja obrazu

## Kontekst

CanBusCommon 75aa8ec rozdzielił standard od realizacji
(ADR 0012 CanBusCommon). Kod STM32L4 przeniesiono do `platforms/st/stm32l4/`:

- moduły `wsc_*`;
- bootloader;
- `test_firmware.py`.

W starych katalogach `firmware/` i `bootloader/` zostały tylko pliki README.

Rewizja 2.3 nie zmienia magistrali: numery, układy ładunków i wartości bitów
są te same. Zmieniają się:

- sposób liczenia `base_hash`, teraz z treści plików
  (`3a7233327025a3c7` → `bcdd836c933aa769`);
- opisy pól, bez nazw jednej platformy.

W węźle `base_hash` występuje tylko jako stała `MPC_COMMON_BASE_HASH`
w `protocol_gen.h`. Nie jest używana w kodzie, nie trafia do `GET_INFO`
i nie wpływa na zapis w NVM.

## Rozważane warianty

1. **Podbić podmoduł, poprawić ścieżki, zbudować build 7 bez wydania.**
   Odbiór E2 trwałby na build 6.
2. **To samo, z podbiciem wersji i wydaniem build 7 do odbioru.**
3. **Zostać na 531117b.** Odkłada poprawkę ścieżek, której i tak nie da się
   uniknąć, i oddala węzeł od reszty rodziny.

## Decyzja

Wariant 2, na polecenie operatora:

- Podmoduł `common` na 75aa8ec.
- Aplikacja: folder połączony `Core/WscSrc` →
  `common/platforms/st/stm32l4/firmware/Src`, ścieżka nagłówków →
  `common/platforms/st/stm32l4/firmware/Inc` (Debug i Release).
- Bootloader: folder połączony `Core/Common` →
  `common/platforms/st/stm32l4/bootloader`.
- Regeneracja kodu protokołu.
- Kontrola tożsamości przed podbiciem wersji:
  - aplikacja zbudowana z nowych ścieżek przy build 6 ma SHA-256 `.bin`
    równy `app-v0.3-build6` (`50e47184…a02d`);
  - bootloader jest bajtowo identyczny z budowanym przed zmianą.
- Wersja 0.4 (`fw_version_minor` 4), build 7, wydana jako
  `releases/app-v0.4-build7`. Na niej powtarza się `canconf full` i dalsze
  próby odbioru E2.

## Konsekwencje

- **Bez zmian:** ramki, `CAPABILITIES`, układ parametrów, NVM (konfiguracja
  i kalibracja zostają), kopie protokołu w CanSensorHub.
- **Zmienia się `GET_INFO`:** wersja 0.4 build 7.
- **Bootloader** nie wymaga ponownego wgrania: obraz jest identyczny.
- **Test firmware:**
  `python common/platforms/st/stm32l4/tools/test_firmware.py`.
- **Zależność od realizacji STM32L4 nadal tymczasowa**, jak w
  [ADR 0007](0007-migracja-rewizja-2-2.md): zmienia się tylko ścieżka.
