# Rejestr decyzji (ADR)

Decyzje projektowe dotyczące wyłącznie tego repozytorium. Decyzje obejmujące
kilka repozytoriów rodziny zapisywane są w `common/docs/adr` (CanBusCommon).

Format: nagłówek z numerem, **Stan / Data / Dotyczy**, Kontekst, Rozważane
warianty, Decyzja, Konsekwencje.

| Nr | Tytuł | Stan |
|---|---|---|
| [0001](0001-spojna-migawka-pozycji.md) | Spójna migawka pozycji | przyjęta |
| [0002](0002-realizacja-wzorca-czasu.md) | Realizacja wzorca czasu | przyjęta (poziom 1) · provisional (poziom 2) |
| [0003](0003-sytuacje-i-tryby-gnss.md) | Wykrywanie sytuacji i tryby pracy odbiornika | przyjęta, progi do strojenia |
| [0004](0004-imu-przerwania-i-zasilanie.md) | IMU: przerwania, zasilanie, orientacja montażu | przyjęta, rola klucza do potwierdzenia pomiarem |
| [0005](0005-baza-aplikacji-mpswp.md) | Baza aplikacji według MPSWP | przyjęta |
| [0006](0006-kalibracja-torow-mcu.md) | Kalibracja torów pomiarowych MCU | przyjęta; numery komendy i parametru zmienione przez 0007 |
| [0007](0007-migracja-rewizja-2-2.md) | Przejście na rewizję 2.2 i wspólną bazę firmware | przyjęta |
| [0008](0008-diagnostyka-i-konfiguracja-gnss.md) | Diagnostyka i konfiguracja odbiornika GNSS | przyjęta; obsługa PMTK285, PQJAM i System ID w GSA do potwierdzenia na module |
| [0009](0009-rewizja-2-3-struktura-platformowa.md) | Rewizja 2.3 i struktura platformowa CanBusCommon | przyjęta |

Decyzje warstwy wspólnej, z których węzeł korzysta wprost:
- ADR 0006 CanBusCommon — bootloader wyłącznie CAN;
- ADR 0007 CanBusCommon — wspólna oś czasu i węzeł wzorcowy czasu;
- ADR 0008 CanBusCommon — automatyczna retransmisja CAN obowiązkowa;
- ADR 0009 CanBusCommon — taktowanie bitu CAN z marginesem na zegar RC;
- ADR 0010 CanBusCommon — kalibracja liczona w węźle (`CAL_POINT` 0x23);
- ADR 0011 CanBusCommon — wspólna baza firmware;
- ADR 0012 CanBusCommon — standard i realizacje platformowe
  (`common/platforms/st/stm32l4`);
- ADR 0013 CanBusCommon — węzeł bez potwierdzeń (tryb „sam na magistrali”).
