# 107_flash_cells

Settings in flash that survive a power cut at any moment: `Kvasir::Flash::CellStore`
(`Kvasir_SDK/src/kvasir/Runtime/CellStore.hpp`). A boot counter and a blink period live in a ring of 256-byte cells over
the flash's last two sectors; every boot appends a cell, and a sector is erased only when the ring comes back to it -
never the one holding the newest value. `15_flash_eeprom` stores the same `Settings` in the same region, so this
continues its count. A tour of 33 reboots checks the ring on the board; its last boot shows `CellEeprom`'s retry of a
save the flash refused. It judges itself: `CELLS|DONE|...|ok=..|fail=..`.

## What it shows

- **`CellStore<Region, Settings>`** over `chip/rp_common/FlashRegion.hpp`'s `Region<FlashBytes - 8 KiB, 2>`:
  `load(T&)` mounts (reads every cell header; the valid cell with the highest sequence is the newest), `store(v)`
  appends one cell and returns `Written` (sequence, block, cell, `erased`) or a `CellError`; `stats()` (cells
  scanned, invalid, torn).
- **The cell**: a 16-byte header (the magic `KCEL`, sequence, length, CRC-32 over header and payload) and the
  payload, the rest of the 256 bytes 0xFF. The magic tells a written cell from erased or torn flash; a cell is for the
  image that wrote it (no layout version: one of another length loads as nothing). A cell the power cut short is invalid or torn and skipped; the previous one is
  still the newest. The host test (`Kvasir_SDK/tests/cell_store_tests.cpp`) cuts the power at every flash operation
  of a scenario for several shapes; this example shows the ring on the board.
- **The wear**: one 256-byte page program per boot (~0.6 ms), a sector erase only every 16th (~60 ms on the
  Feather, ~35 ms on the Pico). 2 sectors x 16 cells x 100 000 erase cycles = 3.2 million stores, against 100 000
  for a record erased at every write (`15_flash_eeprom`'s raw `eraseAndWrite` record).
- **`CellEeprom<Store, Clock>`**, the RAM copy over the same store, listed in the Startup list: `value()` loads the
  newest cell once, `writeValue()` stores the copy. A store the flash refuses is not lost: it stays `pending()`
  (`retry()`: failures, the last `CellError`, when next) and the CellEeprom's `Hook::MainLoop` entry (`turn()`, run by
  `Startup::run<Kvasir::Hook::MainLoop>()`) stores it again after 1 s, 2 s, 4 s ... up to 10 min, until the flash takes
  it - no person, button or power cycle needed. The last boot of the tour makes the region refuse two programs (`Region`
  here wraps the flash region with a `refuse` count, a stand-in for a flash that is locked or busy for a while) and
  waits for the save to land: refused at 0 s and 1 s, in at 3 s, then read back after a fresh mount.
- **The placement check**: `Region::outsideImage()` - a region that the firmware image reaches is refused, nothing
  read or written (a crit line).
- **Writing flash early in a boot with a printer attached**: the example waits for a listening printer
  (`AnnouncedReset::waitForPrinter`) and 500 ms more before it writes. A printer reads the whole image for its
  firmware check right after it arms; an erase or program in that moment (XIP off) left the RP2350's QMI stuck in
  direct mode (`kvasir_bench.py chip B T qmi`) on 2026-10-04.

## Wiring

None.

## Expected log

Feather RP2350, `107_flash_cells_sanitize`, after `15_flash_eeprom` had counted to 1 (the shape of the 2026-10-04 run,
`kvasir_bench.py ub` = 0, with the import gone: 15's cell is loaded as it is; the cell numbers and times of the
first lines are not re-measured since):

```
107_flash_cells: store at 0x107fe000, 2 x 4096 B, 32 cells of 256 B, Settings 8 B
CELLS|MOUNT|sequence=1|block=0|cell=0|scanned=32|invalid=0|torn=0|...|loaded
CELLS|STORE|boot count 2|sequence=2|block=0|cell=1|615µs|no erase
CELLS|MOUNT|sequence=2|block=0|cell=1|scanned=32|invalid=0|torn=0|...|loaded
CELLS|STORE|boot count 3|sequence=3|block=0|cell=2|...|no erase
CELLS|CHECK|the newest cell is the last boot's, the new one the next sequence|ok
CELLS|CHECK|an erase only at a sector's first cell|ok
...
CELLS|STORE|boot count 17|sequence=17|block=1|cell=0|...|...      (erased first if the sector held cells)
...
CELLS|STORE|boot count 33|sequence=33|block=0|cell=0|61822µs|erased a sector first
CELLS|STORE|boot count 35|sequence=35|block=0|cell=2|575µs|no erase
CELLS|CHECK|the ring came back to a sector and erased it|ok
CELLS|CHECK|CellEeprom: value() is the newest cell, this boot's|ok
2078.600 ms error [flash.celleeprom] cell store: not stored (flash, failure 1, retry in 1000ms)
CELLS|RETRY|first save|refused|pending=true|failures=1
3078.696 ms error [flash.celleeprom] cell store: not stored (flash, failure 2, retry in 2000ms)
5079.258 ms info  [flash.celleeprom] cell store: stored after 2 failures
CELLS|RETRY|in after 3000ms|pending=false|refusals left=0|reloaded the saved value
CELLS|CHECK|CellEeprom: two refused stores, then in by its MainLoop entry at 1 s + 2 s|ok
CELLS|DONE|boots=33|erases=3|ok=67|fail=0
```

The CellEeprom part measured 2026-10-21 on both boards (`ub` 0): Feather `in after 3000ms`, Pico `in after 3001ms`,
`ok=67|fail=0` each. A board that still held cells of another layout (a magic of its own) mounted them as `torn=19`
and `empty` - torn cells are skipped, the first store erased the sector.

On an erased chip the first line says `empty` and the tour starts at sequence 1. Pico (RP2040), the same tour on
2026-10-04 (then after an import): the erases at sequences 17 (36 ms) and 33, `ok=65|fail=0`, 0 UB (before the
CellEeprom part, which adds two checks).

## Run it

```
B=test_examples/build
JLINK_PROBE="Base Black" python3 Kvasir_SDK/tools/kvasir_bench.py printer start $B 15_flash_eeprom_sanitize
python3 Kvasir_SDK/tools/kvasir_bench.py flash $B 15_flash_eeprom_sanitize      # optional: a count to continue
python3 Kvasir_SDK/tools/kvasir_bench.py printer stop $B 15_flash_eeprom_sanitize
JLINK_PROBE="Base Black" python3 Kvasir_SDK/tools/kvasir_bench.py printer start $B 107_flash_cells_sanitize
python3 Kvasir_SDK/tools/kvasir_bench.py flash $B 107_flash_cells_sanitize
python3 Kvasir_SDK/tools/kvasir_bench.py wait-for --timeout 360 $B 107_flash_cells_sanitize 'CELLS\|DONE'
```

The power cut by hand: unplug
the board during the blink, or just after a reset; the next boot's sequence is the last one logged or one more.
