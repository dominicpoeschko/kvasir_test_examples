# 232_swd_flash_writer

This board as a debug probe for a second RP2350. Its PIO drives the other chip's SWD (chip_rp_common
`pio/PioSwd.hpp`, the Phy), kvasir_devices' `Kvasir::Swd` runs the debug port, core 0's memory access port and the core
on it (`Dap`, `MemAp`, `CortexM`), and `Kvasir::Swd::Rp2350::FlashWriter` flashes two sectors of one 64 KiB unit of the
other chip's flash the way the Kvasir probe (kvasir_probe) flashes an image: planned by CRC-32, staged in the target's
RAM, erased and programmed by its boot ROM's routines, verified by the target's own SHA-256 of the flash, the image's
first sector programmed last. It is the stack the probe flashes with, without the probe around it.

## What it shows

- **PioSwd**: two state machines of PIO1 and DMA channels 2/3 move a burst of SWD transfers with no CPU inside it;
  `SwdPhy::clock()` is the SWCLK it runs at (50 MHz at clk_sys 150 MHz: two machine cycles low, one high).
- **`Dap::attach(true)`**: the RP2350's SW-DP woken from Dormant (its state at power-up and after RUN, RP2350
  datasheet 3.5.1), DPIDR read. The Dap has a clock (`SwdClock`, the timer's microseconds), so a WAIT is waited for by
  time (`waitPatience`), not by a count of tries.
- **`Rp2350::matchSecurity`**: core 0's access port set to Secure accesses where the chip allows them (3.5.9.1).
  Behind a RUN reset it comes up Non-secure, and the memory refuses it.
- **`CortexM`** on that port: CPUID; **`FlashWriter`**:
  - `open()`: the ROM's table walked, the chip reset by its watchdog into a stub, the flash connected and readable;
    the flash part waited for (05h) and its JEDEC id read (9Fh, `partId()`, `row()`, `size()`); clk_sys measured with
    the cycle counter and raised onto the ring oscillator where the chip's clock arrangement allows it
    (`clockInfo()`); `slots()`: the stages in the target's RAM.
  - `climbLadder()`: the fastest read mode (EBh, BBh, 0Bh) whose CRC of a sector equals the one read in 03h
    (`clockInfo().readMode`).
  - `planUnit()`: the unit's two sectors hashed by the target's DMA sniffer against their CRC-32s
    (`Kvasir::Crc::Crc32`), a sector of the unit the image does not have proven blank byte for byte before a larger
    erase covers it (`counts().proofs`), the erase kind of each half (`FlashPlan::decided`: block, half or sectors by
    the part's times). Commit order: where anything is written, the image's first sector is too.
  - `stage()`: the second sector into a stage in the target's RAM, its CRC-32 computed there.
  - `FlashPlan::eraseCalls()` / `programCalls()` + `startErase()` / `startProgram()` / `pollCall()`: the ROM's routines
    started and polled, one look a call; the call that erases the first sector comes first, the first sector is left
    out of the program calls.
  - `startReadable()`: the read mode selected and the XIP cache flushed behind the writes.
  - `startVerify()` / `pollVerify()`: the target's SHA-256 accelerator, fed by its DMA from the flash, against this
    board's sum of the bytes (FIPS 180-4, in software: the board may be an RP2040).
  - `stageFirst()` + `startProgramFirst()`: the commit, refused until the unit's other sectors are verified; then the
    first sector verified on its own.
  - `planUnit()` again: the same bytes found held - nothing wanted, nothing erased.
  - `close(false)`: the chip reset once more through its watchdog, so its clocks and its flash interface are as a
    reset leaves them, and the target's own image boots behind it.
- **Both sectors read back word by word** through the memory access port once the target's image runs again (after
  `bootTime`), compared with what was written.
- **The time of each step**, and the outcome as a record in RAM (`swdFlashResult`, `magic` 0x5D0EF1A6 written last).
  A board that is a probe is often one nobody decodes the log of; a debugger reads the record by its address.
- `SWDFLASH|DONE|ok=12|fail=0`: attach, the core, open, planned, both sectors wanted, the unit written, its SHA-256
  equal, the commit, held, close (the chip's reset), read back equal, the target's image running.

The sectors are `0x101EE000` (the image's first) and `0x101EF000`, the 18th and 17th from the end of a 2 MiB flash, in
the unit `0x101E0000`; no example uses them (notes/conventions.md, "flash cells": the last eight sectors lie in the
unit behind it). Each run writes patterns of its own: xorshift32 from `run x 0x9E3779B9`, with `run` a `.noInit`
count, the first sector's words first. So each run programs, and a host can check both sectors from the record's `run`
alone.

## Wiring

This board's GP0 to the other RP2350's SWCLK, GP1 to its SWDIO, GP2 to its RUN (left an input: never driven here),
and a common ground. That is the Kvasir probe board's wiring: a Pico 2 + W5500 (`build_pico2`, board `pico2_w5500`)
whose GP0/1/2 go to a Pico 2 W. It builds for every tree: the host side is chip_rp_common's and an RP2040 can drive
the wire too. The target must be an RP2350, since the writer knows that chip's ROM.

## Expected

**Not run on a board.** This flow (the step-2 writer: plan, stages, SHA-256, commit order) was built and compiled for
the board trees only; nothing below was measured. Its host twin is kvasir_devices' `swd_rp2350_flash_test` on the
simulated chip, whose unit costs (`unitCosts`, sim link 1 us a clock, W25Q32JV typical times) give the order of the
steps' times; a board on a faster link takes less for the SWD parts.

The log, as the image writes it (`...`: run-dependent):

```
SWDFLASH|START|run 1|the other chip's unit at 0x101e0000, sectors 0x101ee000 (first) and 0x101ef000
SWDFLASH|ATTACH|DPIDR 0x4c013477|in ...|SWCLK 50000000 Hz
SWDFLASH|CORE|CPUID 0x411fd210|CSW changed for Secure accesses: ...
SWDFLASH|OPEN|in ...|stages in the target's RAM: 3
SWDFLASH|CLOCK|raised: ...|measured: ...|clk_sys found ... to ...|limits from ...|flash divisor ...|windows checked: ...|lowered ...
SWDFLASH|PART|id 0x.. 0x.. 0x..|a row for it: ...|size ... bytes
SWDFLASH|PLAN|read mode ...|wanted 0xc000|owned 0x....|erase 0 1|blank proofs ...|in ...
SWDFLASH|WRITE|1 erase calls, 1 program calls|done: true|in ...
SWDFLASH|VERIFY|the unit's SHA-256 equal: true|in ...
SWDFLASH|COMMIT|the first sector programmed last and its SHA-256 equal: true|in ...
SWDFLASH|HELD|wanted 0x0000|in ...
SWDFLASH|READBACK|2048 words equal: true|in ...
SWDFLASH|DONE|ok=12|fail=0
```

`erase 0 1`: the first half untouched, the second by sector erases (two of eight sectors differ: 20h over the run
14..15). A unit whose other sectors are blank may go by 52h instead (`erase 0 2`), once they are proven blank.

The step-1 writer's run of 2026-12-05 on the bench's Kvasir probe board (one sector written and compared, `ok=8`,
`openUs 26645  writeUs 80670  heldUs 6461  readBackUs 6339`) is the last board run of this example; how it ran on the
probe board without losing the probe: kvasir_probe/notes/updates.md, 2026-12-05.
