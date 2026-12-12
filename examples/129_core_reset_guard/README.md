# 129_core_reset_guard

RP2040 only. A reset of core 0 alone - `AIRCR.SYSRESETREQ`, from the image itself, from third-party code or written by a
debugger - while core 1 keeps fetching its code from flash, made a clean boot by `Kvasir::CoreResetGuard`
(chip_rp2040 `src/chip/CoreResetGuard.hpp`), and reported as what it was.

## Why

SYSRESETREQ resets only the M0+ core that asks (RP2040 datasheet 2.4.2.9). Core 1, DMA and the XIP block run on. The
boot ROM then takes the SSI out of XIP mode and reads boot2 over it in plain SPI (2.8.1.2) while core 1's fetches go
through the same SSI. Without the guard such a reset under flash traffic can leave the boot ROM in its SPI transfer
loop for good (flash unreadable until a watchdog reset or a power cycle), or XIP cache lines filled in that window
hold junk for the whole next boot. A flush in FirstInitStep (chip_rp2040, every image) cleans the cache once the image runs; nothing in an
image can help a boot that never reaches it - except the boot ROM's watchdog boot.

## What it shows

- **`Kvasir::CoreResetGuard`, on by default for every image that starts core 1**: `Kvasir::Startup::SecondaryCore`
  arms it before it launches core 1 (no line of its own in the list; `Kvasir::Startup::NoCoreResetGuard` in the
  SecondaryCore's list opts out; a RAM_ONLY image goes without, a single-core image can list it). Its `runtimeInit` copies a 150-byte routine into its own section in SRAM5 (`.core_reset_guard`,
  chip_rp2040 `linker/chip.ld`, below the 256 bytes the boot ROM loads boot2 into), compares the copy, and arms the
  boot ROM's watchdog boot (2.8.1.1: SCRATCH4..7). On every non-POR/BOR reset the ROM, before it touches the SSI,
  zeroes SCRATCH4 and jumps there. The routine (registers only): writes the reset kind it saw into SCRATCH3, aborts
  every DMA channel if DMA is out of reset, puts core 1 back into the ROM's holding pen (PSM FRCE_OFF.PROC1 set and
  released), flushes the XIP cache, and enters the ROM's reset handler again with the ROM's stack pointer - the ROM
  boots flash with nothing else on the SSI. No second reset; WATCHDOG.REASON stays as the reset left it.
- **`Kvasir::CoreResetGuard::armed()` says whether the vector is set** (the boot ROM's watchdog boot armed for the
  routine); a copy that does not compare leaves it unarmed without a line of its own. `CRG|BOOT` logs it.
- **The routine is checked at every link**: it carries `KVASIR_RAM_FUNC_MARK`'s label, so `check_ram_funcs.py` fails
  the build unless it lies in RAM and reaches nothing in flash; the linker asserts its place.
- **The end of the flash image lies behind the routine's load image** (`CRG|IMAGE`): `_LINKER_image_end_flash_`
  (Kvasir_SDK `linker/common.ld`; chip_rp2040 `linker/chip.ld` moves it past `.core_reset_guard`, whose load image
  follows `.data`'s) is what `Kvasir::Flash::Region::outsideImage()` compares a region with. Before, it compared with
  `.data`'s load end and missed the routine's bytes: a region right behind `.data` could have erased the routine's
  flash copy. The line judges `end` = the routine's load address + its size, and `end` > `.data`'s load end;
  `elf_image.py` fails a link that loads a flash section past the symbol.
- **`PM::resetCause()` = `core_reset`** after such a reset (REASON and CHIP_RESET do not change on it): the routine
  tells it from a watchdog reset by the image's clocks (a reset of core 0 alone leaves clk_sys / clk_ref on the image's
  sources, every Kvasir watchdog reset puts them back on clk_ref / ROSC) and a marker in XIP_CTRL.STREAM_ADDR; the
  first `resetCause()` call takes the word and clears it. A watchdog timeout and `Bootrom::reboot()` are still
  reported as themselves.
- **Debugger resets and downloads stay as they were**: the chip's pre-reset commands (chip_rp2040 `cmake/chip.cmake`
  -> J-Link scripts and the printer) clear SCRATCH4 and SCRATCH3 first - a download overwrites the RAM the vector
  points at.
- **The XIP cache checked by the image itself**, at every boot and before every step's reset: each word of the image
  read through the cache-check alias (0x11..., a hit gives the cached line, a miss allocates nothing) and the bypass
  alias (0x13...), RP2040 datasheet 2.6.3.1. A wrong line logs `CRG|XIP|<n> wrong words in the XIP cache, first at
  <address>`; `crgXip` (`.noInit`, cleared by `crgRequest 1`) counts checks, checks with wrong lines, wrong words, and
  keeps the first wrong address and its step - so a tour run with no probe attached is judged too.
- **Core 1 as the load**: `core1Main` runs from flash on purpose (a checksum over a 16 KB table, float arithmetic), so
  the SSI is busy all the time.

## Run it

```
kvasir_bench.py flash build_pico 129_core_reset_guard_sanitize
kvasir_bench.py poke build_pico 129_core_reset_guard_sanitize crgRequest 1     # the tour below
kvasir_bench.py wait-for build_pico 129_core_reset_guard_sanitize 'CRG\|DONE' --timeout 120
kvasir_bench.py ub build_pico 129_core_reset_guard_sanitize
```

The tour: step 1 SYSRESETREQ from core 0 with core 1 running (expect `core_reset`), 2 a watchdog timeout, announced
to the printer (expect `watchdog_timer`), 3 `Bootrom::reboot()` (expect `watchdog_force`), 4..23 SYSRESETREQ again.
Each step waits first, bounded at 3 s, until a printer that listened in the boot before listens again
(`Kvasir::AnnouncedReset::waitForPrinter`): a reset that falls into the printer's reconnect is not announced, and
the J-Link DLL then parks the RP2040 in its boot ROM. Each step also sets its expectation before it drains the log,
so a reset that comes first (a probe's recovery) is judged as that step, and the tour goes on. `crgRequest 2` is one
SYSRESETREQ outside a tour, 3 one announced watchdog timeout. Host scripts read `crgBoots` (`.noInit`),
`crgLastCause` (`PM::ResetCause` + 1) and `crgXip` over SWD, so a run with no debugger session open during the boots
can be judged too.

## Wiring

None.

## Expected log

Pico, `129_core_reset_guard_sanitize` (the IMAGE line 2026-10-18, every boot of the tour; `ub` = 0):

```
CRG|IMAGE|end=0x10008b8c|guard load end=0x10008b8c|data load end=0x10008ae0|ok
CRG|BOOT|cause=core_reset|guard armed=true
CRG|STEP|1|expected core_reset|got core_reset|ok
...
CRG|DONE|ok=23|failed=0
```
