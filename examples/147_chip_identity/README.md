# 147_chip_identity

Which chip this image is for, as the chip package states it, and what the silicon says about itself. It judges
itself: `IDENT|DONE|ok=..|fail=..`.

## What it shows

- **The chip package states the chip.** `cmake/chip.cmake` passes `KVASIR_CHIP_RP2040` (chip_rp2040) or
  `KVASIR_CHIP_RP2350` plus `KVASIR_CHIP_RP2350A` / `KVASIR_CHIP_RP2350B` (chip_rp2350, chosen by the cache option
  `KVASIR_RP2350_MPU`, default `RP2350A`) to every TU of the image (`kvasir_chip(DEFINITIONS)`). `chip/rp_common/PinConfig.hpp`
  defines `Kvasir::Chip::Part` and `Kvasir::Chip::part` from them; no board header names the chip. This tree's
  `CMakeLists.txt` sets `KVASIR_RP2350_MPU` per board (`rp2350b` -> `RP2350B`).
- **`Kvasir::Chip::part` / `Kvasir::Chip::partName`** (`partName` in `chip/rp2040.hpp`, `chip/rp2350.hpp`, reached
  through `chip/Interrupt.hpp`): the part as a value and as text. The same headers stop the build when the package's
  macros are missing.
- **Which `KVASIR_CHIP_*` macros the TU sees**, each tested with `#if defined(...)` (gcc's `-Wundef` warns on a bare
  `#if KVASIR_CHIP_X`), judged against `Chip::part`.
- **`SYSINFO.CHIP_ID`** (revision, part, manufacturer) read through the field API and logged; PART is judged, and on
  the RP2350 MANUFACTURER too, against the reset values the datasheets of 2026-11 give (RP2350 release 9: PART 0x0004,
  MANUFACTURER 0x493; RP2040 release 13: PART 0x0002). The RP2040 table's MANUFACTURER 0x926 (bits 11:0) is not
  judged: the chip reads 0x927, the stop bit included. The releases before gave no values (reset "-"). SYSINFO is out
  of reset when main runs (both chips' `StartUp.hpp` release it).
- **RP2350: `SYSINFO.PACKAGE_SEL`** (12.15.1.2 Table 1426: 0 = QFN80 = RP2350B, 1 = QFN60 = RP2350A), judged against
  `Chip::part`: the run-time check that the CMake choice matches the silicon on the board.

## Wiring

None.

## Expected log

Feather RP2350 (RP2350A), `147_chip_identity_sanitize`, flashed by the printer (2026-10-18; `kvasir_bench.py ub` = 0;
the `CurrentChip` field and its check are gone since 2026-10-21 with the second name, not run since):

```
IDENT|part=RP2350A|partName=RP2350A
IDENT|macros|RP2040=false|RP2350=true|RP2350A=true|RP2350B=false
IDENT|CHECK|Chip::partName names Chip::part|ok
IDENT|CHECK|KVASIR_CHIP_RP2040 exactly on the RP2040|ok
IDENT|CHECK|KVASIR_CHIP_RP2350 exactly on an RP2350|ok
IDENT|CHECK|KVASIR_CHIP_RP2350A exactly on the RP2350A|ok
IDENT|CHECK|KVASIR_CHIP_RP2350B exactly on the RP2350B|ok
IDENT|CHIP_ID|revision=0x2|part=0x0004|manufacturer=0x493
IDENT|CHECK|CHIP_ID.PART 0x0004 and MANUFACTURER 0x493: an RP2350|ok
IDENT|PACKAGE_SEL|package_sel=1|QFN60 (RP2350A)
IDENT|CHECK|SYSINFO.PACKAGE_SEL is the package of Chip::part|ok
IDENT|DONE|ok=7|fail=0
```

Pico (RP2040), the same day, ub = 0: the same without the PACKAGE_SEL lines, `part=RP2040`, `RP2040=true`,
`IDENT|CHIP_ID|revision=0x2|part=0x0002|manufacturer=0x927` (the RP2040's MANUFACTURER field is bits 11:0, the stop
bit included; the RP2350's is 11:1), `IDENT|CHECK|CHIP_ID.PART is the RP2040's 0x0002|ok` and `IDENT|DONE|ok=6|fail=0`.
The `rp2350b` tree builds it with `part=RP2350B`; no RP2350B board is on the bench, so that one has not run.
