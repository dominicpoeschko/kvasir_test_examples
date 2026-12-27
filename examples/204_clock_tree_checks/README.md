# 204_clock_tree_checks

The RP clock init's crystal check made explainable, and flash writes held to the clock the flash timing was made for.
This is a RAM image. It reads only data through XIP, as an image that a decryption stage loaded does, so it can run
clk_sys at a clock its flash timing was not made for and show what that does to a read and to a write. RP2350 only:
the RP2040's SSI timing does not depend on clk_sys that way.

## What it shows

- **The crystal check's record**, `Kvasir::Clocks::lastInitCrystalCheck()`: why the crystal counted as started. It
  holds the STABLE reads, the frequency counter's counts of clk_xosc against clk_ref on the ring oscillator (how many,
  the best run, the worst step between two counts), the ROSC as the stage before the image left it (CTRL, FREQA,
  randomisation), and clk_ref's divisor as counted. `DegradedBoot<...>::report().bootCrystal` holds a copy of the
  boot's record, kept apart from a later run of the init. `clk_ref ~... kHz` is worked out from the record:
  `refKhz x 12 MHz / count`.
- **The worst step split at the run that settled the check** (`CLKTREE|SPLIT`): `worstStepSettled` in the run (the
  last `agree` counts), `worstStepBeforeSettled` before it (the step into the run included), each with its count
  before it, and `countsDiscarded`. Judged for the boot's record and the rerun's: `worstStep` is the larger half (the
  part before the run on a tie), the run's step lies within the tolerance, `countsDiscarded = counts - agree`. A
  crystal running already settles in the minimum counts, so the part before the run is 0 here; the host test
  (chip_rp_common `tests/crystal_counts_test.cpp`) has a start-up, a broken run and a check that never settles.
- **The ROSC's drive randomisation off** after the clock init: `Clocks::roscRandomisationOff()`, run first by
  `Clocks::onRingOscillator()` (`XoscStartupConfig::roscRandomisationOff`, on by default).
- **clk_sys counted against the crystal**: `Clocks::clkSysKhz()`. Then `Clocks::xipTimingTrusted()` and
  `Clocks::onVerifiedFullClock()` at the full clock, and `Report::slowFlash` false.
- **The same answers on a count the caller made**: `Clocks::xipTimingTrustedAt(khz)` and
  `Clocks::onVerifiedFullClockAt(khz)`, for a report that must not wait the ~0.25 ms a count masks interrupts for
  (its caller counts in the background). True on the count above, false on none (0) and on one at half the clock.
  They count nothing: FC0_RESULT still holds a clk_xosc count made before them, and they return in ~1 us, while
  `xipTimingTrusted()` + `onVerifiedFullClock()` take two clk_sys counts, ~0.5 ms (FC0_INTERVAL 8: 0.98 us x 2^8
  each). On the crystal below, `xipTimingTrustedAt()` is false on that 12 MHz count but true on a full-clock one: the
  answer is as old as the count it is given, which is why a flash write asks `xipTimingTrusted()`.
  `onVerifiedFullClockAt()` is false there on any count (clk_sys is not on PLL_SYS).
- **The ROSC as picotool's decryption stage leaves it**: FREQ_RANGE HIGH (stepped up through MEDIUM), every drive 7,
  randomisation on, DIV 2 (`enc_bootloader.c` `runtime_init_clocks`). Then the clock init runs again with interrupts
  masked, the way a resus repair runs it. Results:
  - `CLK_REF_DIV` is 20 (4 for the A3+ boot ROM's ROSC), keeping clk_ref under its 25 MHz ceiling;
  - the randomisation goes off before the counts, and the drives and the range are kept;
  - the check settles in 4 counts;
  - the boot's record stays apart from the rerun's.

  Afterwards the ROSC gets its registers back. Nothing runs from it then, so neither the range nor the drives can
  glitch a clock in use.
- **Flash writes held to the clock** (`Flash::Region`, here the sixth sector from the flash's end):
  - At the full clock, an erase and a program go through.
  - With clk_sys on the crystal (12 MHz) and the full clock's timing still in M0_TIMING, `xipTimingTrusted()` is
    false and `Region::erase` / `program` return false without touching the flash.
  - With the 200 MHz timing (RXDELAY 3 at CLKDIV 2) at 12 MHz, every word reads wrong. The byte stream comes back one
    SCK late, one bit per quad lane: `0x0f66177b` reads `0xf56076b1`. This is the field failure: a sector rewritten
    from such a read is the data shifted.
  - Under `Flash::XipGuard` the boot ROM's `flash_exit_xip` sets its own 03h timing (CLKDIV 12, RXDELAY 2), and the
    same read is right at 12 MHz. `Bootrom::explicitBuy` reads the TBYB sector under that guard.
  - Back on PLL_SYS the erase goes through.
- **A run-time try** (`ClockSettings::crystalStarted()`) with clk_ref on the crystal: `alreadyOnCrystal`, in
  `Clocks::lastTryCrystalCheck()`.

Nothing is wired. 205_clock_checks_off shows the same queries with the record and the counts switched off.

## Run it

```sh
K=Kvasir_SDK/tools/kvasir_bench.py; B=test_examples/build_pico2; T=204_clock_tree_checks_sanitize
python3 $K flash $B $T --jlink "<your J-Link>"
python3 $K wait-for $B $T --jlink "<your J-Link>" 'CLKTREE\|DONE' --timeout 40
python3 $K ub $B $T --jlink "<your J-Link>"
```

Ran on the Pico 2 + W5500 (an RP2350 **A2**: the boot ROM leaves ROSC DIV 8 and no randomisation) on 2026-11-04,
clang sanitize, 3 runs: `CLKTREE|DONE|ok=30|fail=0`, ub 0. An A3+ boot shows `randomisation on` and `CLK_REF_DIV 4` in
the boot's record.

With the split and the `...At()` queries (2026-11-10, the Pico 2 W, an A2 too, on Base Black,
`B=test_examples/build_pico2w`, no `JLINK_PROBE`): clang sanitize, 2 runs, `CLKTREE|DONE|ok=38|fail=0`, ub 0. A
`kvasir_bench.py log` shows only its last lines: the run's .rttlog (`<tree>/rtt_log/<target>/`) has all of them.

## Expected log

```
board: Raspberry Pi Pico 2 W (RP2350A, 150 MHz, 4 MiB flash)
CLKTREE|CHECK|the boot's crystal check left its record|ok
CLKTREE|RECORD|boot|settled|STABLE after 1 of 1250000 reads|4 counts (0 zero), best run 4 of 4, worst step 224 on 876576|counts 876416..876864, last 876864
CLKTREE|SPLIT|boot|worst step in the settled run 224 on 876576|before it 0 on 0|0 count(s) discarded
CLKTREE|REFERENCE|boot|ROSC found CTRL 0x00fabaa0 FREQA 0x00000000, randomisation off|counted CTRL 0x00fabaa0 FREQA 0x00000000 DIV 0xaa08|CLK_REF_DIV 1, clk_ref ~10948 kHz
CLKTREE|CHECK|the boot's check settled (XoscMeasured, at least `agree` counts)|ok
CLKTREE|CHECK|the worst step split at the settled run: worstStep the larger half, the counts before the run discarded|ok
CLKTREE|CHECK|clk_ref ran within its 25 MHz ceiling while the crystal was counted|ok
CLKTREE|CHECK|DegradedBoot::Report::bootCrystal is the boot's record|ok
CLKTREE|CHECK|the ROSC's randomisation is off after the clock init|ok
CLKTREE|TIMING|full clock|M0_TIMING RXDELAY 2 CLKDIV 2
CLKTREE|CLK_SYS|150000 kHz against the crystal
CLKTREE|CHECK|clk_sys counts at the full clock against the crystal|ok
CLKTREE|CHECK|xipTimingTrusted() at the full clock|ok
CLKTREE|CHECK|onVerifiedFullClock()|ok
CLKTREE|CHECK|the flash on its full timing (no slowFlash)|ok
CLKTREE|CHECK|xipTimingTrustedAt() / onVerifiedFullClockAt() on that count|ok
CLKTREE|CHECK|both false on no count and on a count at half the clock|ok
CLKTREE|AT|on the caller's count 1µs, FC0_RESULT 0x0005dc00 -> 0x0005dc00|counting 504µs, FC0_RESULT -> 0x00493e00
CLKTREE|CHECK|the ...At() queries count nothing: FC0 still holds the clk_xosc count, back in under 20 us|ok
CLKTREE|CHECK|xipTimingTrusted() and onVerifiedFullClock() count clk_sys again, ~0.25 ms each|ok
CLKTREE|ROSC|as the decryption stage leaves it: CTRL 0x00fabfa7 FREQA 0x969677ff FREQB 0x96967777 DIV 0x0000aa02
CLKTREE|CHECK|the ROSC randomised, HIGH, every drive 7, DIV 2 (set up)|ok
CLKTREE|CHECK|the clock init finished on the decryption stage's ROSC|ok
CLKTREE|RECORD|again|settled|STABLE after 1 of 1250000 reads|4 counts (0 zero), best run 4 of 4, worst step 160 on 1597216|counts 1597120..1597440, last 1597440
CLKTREE|SPLIT|again|worst step in the settled run 160 on 1597216|before it 0 on 0|0 count(s) discarded
CLKTREE|REFERENCE|again|ROSC found CTRL 0x00fabfa7 FREQA 0x969677ff, randomisation on|counted CTRL 0x00fabfa7 FREQA 0x96967777 DIV 0xaa02|CLK_REF_DIV 20, clk_ref ~6009 kHz
CLKTREE|CHECK|the record found the ROSC randomised, HIGH|ok
CLKTREE|CHECK|CLK_REF_DIV 20 for the raised ROSC (4 for the A3+ boot ROM's)|ok
CLKTREE|CHECK|clk_ref within its ceiling while counted|ok
CLKTREE|CHECK|the check settled against the de-randomised ROSC|ok
CLKTREE|CHECK|the rerun's worst step split holds too|ok
CLKTREE|CHECK|randomisation off, the drives kept as found|ok
CLKTREE|CHECK|the boot's record kept apart from the rerun's|ok
CLKTREE|CHECK|back at the full clock, verified|ok
CLKTREE|CHECK|the ROSC put back as found|ok
CLKTREE|CHECK|erase + program at the full clock, read back right|ok
CLKTREE|TIMING|on the crystal|M0_TIMING RXDELAY 2 CLKDIV 2
CLKTREE|CLK_SYS|12004 kHz against the crystal
CLKTREE|CHECK|clk_sys on the crystal, counted|ok
CLKTREE|CHECK|xipTimingTrusted() false: the full timing at 12 MHz|ok
CLKTREE|CHECK|xipTimingTrustedAt() false on this count, true on a full-clock one: as old as the count it is given|ok
CLKTREE|CHECK|onVerifiedFullClockAt() false on any count: clk_sys is not on PLL_SYS|ok
CLKTREE|CHECK|Flash::Region::erase refused|ok
CLKTREE|CHECK|Flash::Region::program refused|ok
CLKTREE|READ|full timing at 12 MHz: 0 of 64 words differ (RXDELAY = CLKDIV samples on the edge)
CLKTREE|TIMING|200 MHz timing on the crystal|M0_TIMING RXDELAY 3 CLKDIV 2
CLKTREE|READ|RXDELAY 3 CLKDIV 2 at 12 MHz: 64 of 64 words differ, word 0 0xf56076b1 for 0x0f66177b
CLKTREE|CHECK|the 200 MHz timing at 12 MHz reads every word wrong|ok
CLKTREE|CHECK|xipTimingTrusted() false for it too|ok
CLKTREE|READ|under XipGuard at 12 MHz: M0_TIMING RXDELAY 2 CLKDIV 12, 0 of 64 words differ
CLKTREE|CHECK|under XipGuard (Bootrom::explicitBuy's read): the boot ROM's own timing reads right at 12 MHz|ok
CLKTREE|CHECK|back on PLL_SYS: trusted again|ok
CLKTREE|CHECK|and the erase goes through|ok
CLKTREE|CHECK|a run-time try with clk_ref on the crystal: alreadyOnCrystal, recorded|ok
CLKTREE|DONE|ok=38|fail=0
```

The full timing at 12 MHz (RXDELAY 2 = CLKDIV 2) samples on the edge the next bit is launched on, so whether it reads
right depends on the board's pad and flash delays. It is logged, not judged. The counts and the worst steps differ
from boot to boot.
