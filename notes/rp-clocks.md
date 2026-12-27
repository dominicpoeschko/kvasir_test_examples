# RP chip-package examples: clocks, chip identity, SRAM banks, flash records

Split from [rp-chip.md](rp-chip.md) (flash, boot ROM, DMA, PIO, UART, GPIO) on 2026-12-25.

## Clocks, chip identity and SRAM banks

- **191_xosc_startup: when the crystal counts as started** (2026-10-28, dominic's kv.diff in chip_rp_common):
  `Clocks::XoscStartupConfig` names a stricter `XoscMeasured` (2 ms delay, 8 counts within 1/512); every boot checks
  STARTUP.DELAY (94), `initResult` ok, clk_sys/clk_xosc via FC0, `crystalStarted()` with clk_ref on the crystal. Judge
  with `kvasir_bench.py reset --line` (cold crystal); a plain reset keeps the crystal running. F sanitize: flash + 10
  RUN-pin boots `XOSC|DONE|ok=6|fail=0`, ub 0. P built only (its probe EDU held the AMOLED).
- **147_chip_identity: the chip comes from the package** (2026-10-18, refactor plan 3.13): no board header defines
  `Chip::part` (one that does is a redefinition error); `CMakeLists.txt` sets chip_rp2350's `KVASIR_RP2350_MPU` per
  board (FORCE). That day, sanitize, ub 0: F `ok=7` (PACKAGE_SEL 1 = QFN60, CHIP_ID revision 0x2 part 0x0004
  manufacturer 0x493), P `ok=6` (revision 0x2 part 0x0002 manufacturer 0x927 - the RP2040's field is 11:0, stop bit
  included). `rp2350b` builds it, not run (no board). Since 2026-10-21 (refactor 126, CD9) one name,
  `Kvasir::Chip::Part`/`part` (`PinConfig::ChipVariant`/`CurrentChip` gone): second-name check dropped, ok=6 / ok=5
  (not run yet).
- **192_scratch_bank_contention: SRAM4/SRAM5 vs the striped banks, with BUSCTRL's counters** (2026-10-31,
  plans/modm_ideas 01 step 0; RP2040_ONLY, `SCRATCH_BANKS`). P release_log: core 1's kernel in SRAM4 0 contested of
  1 024 000 accesses, +2.4 % against a memset on core 0, +0.35 % with a DMA copy too, equal idle; a handler in SRAM5
  enters no more evenly than a cache-hot flash one. Sanitize 0 UB. BUSCTRL needs a `powerClockEnable` entry
  (FirstInitStep holds it in reset); counters clear with `Register::reset(field)`. Traps: **sanitize shows ~255 000
  contested SRAM2 accesses in every case** (core 1's stack spills; release_log ~30) - read contention from release_log;
  **the first interval after arming an alarm from thread mode is short** (~200-1100 cycles) - leave it out of a jitter
  figure. The LSP's "no member sram0_contested" / "SecondaryCore needs a multicore build" on a new example = the
  editor's stale compile database, not the build.
- **204_clock_tree_checks / 205_clock_checks_off: the crystal check's record, flash writes held to the clock**
  (2026-11-04, the aps handover kvasir-clock-tree.patch, reviewed). 204: RAM_ONLY, RP2350_ONLY, `DEVICE_DONE CLKTREE`;
  205: both chips, `DEVICE_DONE CLKOFF`. Run on the Pico 2 + W5500 (`JLINK_PROBE=EDU`, `build_pico2`; an RP2350 **A2**:
  ROSC DIV 8, no randomisation at boot), clang sanitize, ub 0: 204 3x `ok=30`; 205 flash + 5 RUN-pin boots `ok=9`; 191
  (record line added) flash + 10 RUN-pin boots `ok=7`; regression 186 `ok=20` (the degraded notes carry the record),
  43 `ok=7`, 15 three boots, 107 `boots=33 ok=67`. gcc trees build them warning-free. Techniques: a RAM image can run
  clk_sys on clk_ref (CLK_SYS_CTRL.SRC, glitchless) with the full flash timing and read data only - RXDELAY 3 CLKDIV 2
  at 12 MHz reads every word one SCK late (`0x0f66177b` as `0xf56076b1`: one bit per quad lane); the decryption
  stage's ROSC is set up at run time (nothing runs from the ROSC then) and the init rerun masked: CLK_REF_DIV 20,
  clk_ref ~7.2 MHz, 4 counts; put the ROSC's registers back afterwards (a non-reset CTRL makes the next boot ROM skip
  its own ROSC set-up). The RP2040 runs are owed.
- **206_flash_op_record: the flash operation a reset caught, and each one's masked time** (2026-11-04, the aps flash-op
  handover, reworked: `Flash::opInFlightAtBoot()` / `opTimes()`, the boot report's line, `explicitBuy` recorded). Tour
  of three boots: watchdog `LOAD` from the measured page time bites a third into a 15-page program under `IrqGuard`;
  the next boot names it. Pico 2 W (Base Black, A2) clang sanitize `FLASHOP|DONE|ok=9|fail=0`, ub 0; 199 rerun there
  `TBYB|DONE|ok=149` (no spurious record on its reboots), 204 `ok=30`. That board's flash erased a blank sector in
  1.4 ms, a written one in 33.6 ms. EDU went to another session's wiznet printer mid-run: switch boards, never stop
  a printer you did not start.
- **211_flash_busy_boot: a bite in a sector erase boots again, not BOOTSEL** (2026-11-05, the rp2350_kvasir handover's FlashBusyBoot, reworked: REASON carried across the routine's own reset, `Flash::BusyBoot::atBoot()` + boot line, no `gnu::used`). Erase of a written sector 34.7 ms, bite at 11.6 ms: the vector routine read the status 1322 times (gcc-llvm: 1229 of 35.4 ms), then reset; the next boot `watchdogTimer` (carried, `reasonCarried`). Also `explicitBuy` with the watchdog on (still on after), the image's own `footprint()` [0x110, 0x124) and no signer. Pico 2 W (Base Black, A2) clang + gcc-llvm sanitize `BUSYBOOT|DONE|ok=12|fail=0`, ub 0; 206 rerun `ok=9` (its bite in a program now goes through the routine too: 2 reads, status 0x02 - and its watchdog check needs the carry), 199 `TBYB|DONE|ok=149` (real buys under the guard). The board was another session's, lent until 21:30: ask before taking one that has a printer. Negative control (scratch tree, guard never arms): booted 3/3 after the bite, `ok=9|fail=3` - this board's ROM outlasts the erase with its 16-mode search (README).
- **211 + the POWMAN step** (2026-11-06): FlashBusyBoot's `entry()` takes SYSCFG out of reset before its reset's
  AUXCTRL bit 0 and records whether POWMAN read on the LPOSC (check 13). Pico 2 W (Base Black) clang + gcc-llvm
  sanitize `ok=13|fail=0` (1452 / 1325 status reads, `powman on lposc true`), ub 0; 206 `ok=9`. Negative control
  (release taken out, swapped header for one build of build_pico2w): `ok=12|fail=1` - the write is lost while SYSCFG
  is held (kvasir-chip-rp watchdog-reset-cause.md). Routine 380 -> 428 B on clang release.
- **204 + 191: the worst step split at the settled run, the checks on a caller's count** (2026-11-10, the aps
  loop/crystal handover, reworked: the counting in chip_rp_common `CrystalCounts.hpp`, host-tested). 204 `ok=38`
  (split judged for the boot's and the rerun's record; `xipTimingTrustedAt()` / `onVerifiedFullClockAt()` on the
  count, on 0, on half; FC0_RESULT unchanged across them, ~1 us vs 504 us for the two counting ones; on the crystal
  `xipTimingTrustedAt(fullKhz)` true - as old as its count). 191 `ok=8` on the flash boot + 10 RUN-pin boots. Pico 2 W
  (Base Black, A2) clang sanitize, ub 0. Every check settled in the minimum counts, 0 discarded: the part before the
  run is the host test's. `kvasir_bench.py log` prints only its last lines; the .rttlog has the whole run.
