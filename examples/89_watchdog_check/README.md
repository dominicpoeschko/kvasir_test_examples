# 89_watchdog_check

The watchdog checked against the data sheet, on the chip, across the resets it makes. A tour over
boots like `80_panic_reboot`: each boot judges what the step before it set off, then sets off the
next. One line per check, `WATCHDOG|CHECK|name|measured|expected|ok` (or `FAIL`), and
`WATCHDOG|DONE|ok=..|failed=..` at the end. `11_watchdog` is the plain usage example; this one is
the test.

## What it shows

- **`Kvasir::Watchdog<Config>`** with its numbers pinned by `static_assert`: the 1 us tick
  (`CyclesPerTick` 12 from the 12 MHz clk_ref), `Ticks`, `ReloadValue` (doubled on the RP2040 for
  erratum RP2040-E1), the longest 1 us-tick timeout (LOAD 0xffffff, RP2350 Table 1360; 0xfffffe on
  the RP2040), a coarser tick past it (20 s = 15 cycles a tick) and the driver's limit, 714 s on
  the RP2350 (the 9-bit tick divider at 511, Table 663). `arm()` / `disarm()` / `feed()` /
  `trigger()` / `remainingTicks()` / `causedReset()`, and `pauseOnDebug` in the config.
- **The timeout measured to the microsecond across the reset it causes**: the old run writes the
  TIMER's time since the feed into `SCRATCH0` in a tight loop until the reset cuts it off. The TIMER
  is reset with everything else, the scratch registers are not (RP2350 data sheet 12.9.5 md l.63998,
  RP2040 4.7.4 md l.30104), so a word written *before* the reset is the timeout and no clock has to
  survive it. `SCRATCH0` because no SDK path writes it (chip_rp_common `WatchdogBoot.hpp`'s owner
  table): `SCRATCH1` is the chip-reset mark every boot's first step writes, so a time kept there is
  gone before main reads it. Early by at most one tick + 2 us (the counter decrements on
  the tick input, whose phase has nothing to do with the feed - the first decrement comes anywhere
  within a tick; the two TIMER reads round down and the last store precedes the reset by a loop
  turn), late by at most 10 us. TIMER and watchdog tick divide the same clk_ref, so the crystal's own error cancels: this checks the
  divider, LOAD and E1 arithmetic and the hardware's counting, not the crystal.
- **The step before every reset of ours (RP2350)**: both reset paths - `Watchdog::trigger()` and
  `Rp::watchdogReboot()` - end in the one reset owner (chip_rp_common `WatchdogReset.hpp`), which runs
  `WatchdogDomains::beforeReset()`: the watchdog tick, then `forcePowmanOnLposc()` - SYSCFG.AUXCTRL bit 0 (Table
  1317 md l.67304) and a bounded wait (1 ms, `Chip::PowmanLposcBound`) for POWMAN SEQ_CFG.USING_FAST_POWCK to read 0
  (Table 523 md l.26186), then CTRL.TRIGGER whether the wait ended or timed out. Step `powman_lposc_wait` runs the
  force and its wait in a boot without the reset (the result, the time, `releasePowmanLposc()` and POWMAN back on
  clk_ref); after the trigger and the boot ROM reboot the next boot checks that the bit was released (clock_config.hpp
  vregInit), POWMAN runs on clk_ref and the AON timer counts 100 ms in 100 ms of TIMER time (a bit left set ran it at
  ~2.7 Hz).
- **The counting rate in one boot**: `CTRL.TIME` against the TIMER over 20 ms, in raw decrements
  (two per microsecond on the RP2040), and the value a feed loads.
- **Feeding**: a 200 ms watchdog fed every 20 ms for 2 s, the counter never below 180 ms.
- **REASON and `PM::resetCause()`** after a timeout (TIMER), a `CTRL.TRIGGER` (FORCE) and a
  `Kvasir::Bootrom::reboot()` (RP2350: TIMER - the boot ROM's `reboot()` arms a 1 ms watchdog;
  RP2040: FORCE - Kvasir's raw trigger path); `causedReset()`; `SCRATCH2/3` through each reset -
  except the RP2350's boot ROM `reboot()`, which writes its p0/p1 there (5.4.8.24: 0, 0 from Kvasir)
  (`SCRATCH4..7` belong to the boot ROM's watchdog boot vector, RP2350 5.2.4 / RP2040 2.8.1.1);
  the reboot clearing `SCRATCH4`.
- **What a reset leaves in the watchdog**: after the boot ROM's reboot (and after any timeout)
  `CTRL.ENABLE` is still set - the watchdog is reset by chip-level resets only (RP2350 12.9.1) - and
  nothing feeds it. **FirstInitStep stops it** (chip_rp2040 / chip_rp2350 `StartUp.hpp`), so the
  CTRL this example reads first in `main()` has ENABLE 0 after every kind of reset (`*_left_enable`
  checks; the case itself is 127_clean_start's step 8). A firmware with `Kvasir::Watchdog` in its list
  is armed by the list's own step, after it. The `disarm()` first thing in `main()` stays (it costs nothing).
- **Every failure named at the end** (`WATCHDOG|FAILED|step k|check|measured`): steps that reset
  within a second of each other leave no log of their own (the printer stays off the chip for 1.5 s
  after an announced reset, and each boot starts a fresh RTT ring), so the tour keeps the first four
  failures in `.noInit`.
- **Pause on debug**, which needs a debugger halt: write 1 into `request` and the firmware arms a
  1 s watchdog with the pause bits set and stops feeding.

| step | what | judged by the next boot |
|---|---|---|
| 0 | rate, 1 us tick | in this boot |
| 1 | rate, 1.25 us tick (RP2350) | in this boot |
| 2 | 200 ms fed every 20 ms for 2 s | in this boot |
| 3 | `CTRL.TRIGGER` | REASON force, scratch |
| 4 | `Kvasir::Bootrom::reboot()` | REASON (chip-dependent), scratch, SCRATCH4 cleared, CTRL.ENABLE left |
| 5..9 | 50 ms, 200 ms, 1 s, max 1 us tick (16.777215 s / RP2040 8.388607 s), 20 s (RP2350) | REASON timer, measured timeout, scratch, CTRL.ENABLE left |
| 10 | 1 s with PAUSE_JTAG on, printer reading | info only: how long JTAG accesses stretched it |

The whole tour takes about 45 s on the RP2350 (25 s on the RP2040).

## Running it

```
JLINK_PROBE="Base Black" python3 Kvasir_SDK/tools/kvasir_bench.py printer start test_examples/build 89_watchdog_check_sanitize
python3 Kvasir_SDK/tools/kvasir_bench.py flash test_examples/build 89_watchdog_check_sanitize
python3 Kvasir_SDK/tools/kvasir_bench.py wait-for test_examples/build 89_watchdog_check_sanitize 'WATCHDOG\|DONE' --timeout 120
python3 Kvasir_SDK/tools/kvasir_bench.py log test_examples/build 89_watchdog_check_sanitize --grep 'WATCHDOG' --last 200
```

## Pause on debug

The watchdog's PAUSE_DBG0/1 bits (RP2350 Table 1359, RP2040 Table 567) stop the counter while a
core is halted. The TIMER pauses too (its DBGPAUSE resets to 0x6), so the run time it measures is
1 s whatever the halt; on the RP2350 the always-on timer, which does not pause, gives the wall time.
A watchdog that ran on through the halt would fire after 1 s of *wall* time, i.e. with less than
1 s of run time - the check fails then. With the printer stopped, one JLinkExe command file
(`request`'s address: `llvm-nm test_examples/build/89_watchdog_check_sanitize.elf | grep request`):

```
python3 Kvasir_SDK/tools/kvasir_bench.py printer stop test_examples/build 89_watchdog_check_sanitize
cat > /tmp/pause.jlink <<EOF
w4 <request> 1
Sleep 300
h
Sleep 3000
g
Sleep 2000
q
EOF
JLinkExe -NoGui 1 -SelectEmuBySN <Base Black's serial> -device RP2350_M33_0 -if SWD -speed 4000 \
    -autoconnect 1 -CommanderScript /tmp/pause.jlink
JLINK_PROBE="Base Black" python3 Kvasir_SDK/tools/kvasir_bench.py printer start test_examples/build 89_watchdog_check_sanitize
python3 Kvasir_SDK/tools/kvasir_bench.py log test_examples/build 89_watchdog_check_sanitize --grep 'PAUSE|CHECK' --last 10
```

Expected: `WATCHDOG|PAUSE|run ~1000000 us (TIMER), wall ~4300 ms (AON timer) ... halted ~3300 ms`
and `WATCHDOG|CHECK|pause_on_debug_run_time|...|ok`. With the printer running the request can also
be written through its control socket (as in `81_panic_halt`), but then nothing halts the core
and wall = run time.

## Wiring

None.

## The RP2040: CTRL.TIME does not follow the counter

On the Pico, `CTRL.TIME` keeps an old value while the counter runs down: armed for 2.1 s with the
pause bits clear, it reads 0x1E8480 for two seconds, then the watchdog resets the chip on time.
The RP2040 datasheet and its errata do not mention it;
the pico-sdk does (`watchdog_get_time_remaining_us`: "On RP2040 this method returns the last value
set instead of the remaining time due to a h/w bug"). So on the RP2040:

- `Kvasir::Watchdog::remainingTicks()` does not compile (`requires(!Rp2040)`);
- the rate steps and the pause-on-debug step are skipped (`WATCHDOG|SKIP|..|not on this chip`) - the
  timeout steps measure the RP2040's rate and E1 doubling instead, to the microsecond;
- the feed check counts the feeds and is passed by not being reset (a reset there is judged a FAIL
  by the next boot).

## With a log printer on an RP2040

Two things keep a printer from turning a reset into the J-Link's Rescue-DP recovery:

- every deliberate reset is announced, and a timeout step asks the printer to stay away for the
  timeout plus 1 s (`AnnouncedReset::announce(stayAwayMs)`) - otherwise a long timeout fires into
  the reconnected printer and the chip ends in the boot ROM's safe loop;
- a tour boot whose previous step had a printer listening waits (up to ~3 s) until the printer is
  back and armed (`AnnouncedReset::waitForPrinter`) before it sets off the next step - otherwise
  the quick steps after a reset fall into the printer's reconnect.

## Expected log

```
WATCHDOG|BOOT|cause=dp_reset_req|...|caused_reset=false|ctrl=0x07000000|time=0
89_watchdog_check: reset cause ...: the tour starts (12 steps)
WATCHDOG|CHECK|caused_reset_matches_cause|0x0|0x0|ok
WATCHDOG|STEP|0|rate_1us_tick
WATCHDOG|CHECK|load_after_feed|...|999992..1000000|ok
WATCHDOG|CHECK|rate_1us_tick|1000000/s|999000..1001000/s|ok
...
WATCHDOG|STEP|3|powman_lposc_wait
WATCHDOG|INFO|powman onto the LPOSC: switched true after 215 us, back on clk_ref after 191 us
WATCHDOG|CHECK|powman_lposc_wait_time|215us|0..1000us|ok
...
WATCHDOG|STEP|4|ctrl_trigger
WATCHDOG|BOOT|cause=watchdog_force|...
WATCHDOG|JUDGE|4|ctrl_trigger
WATCHDOG|CHECK|reason_force|0x1|0x1|ok
...
WATCHDOG|CHECK|powman_auxctrl_released|0x0|0x0|ok
WATCHDOG|CHECK|powman_fast_after_reset|0x1|0x1|ok
WATCHDOG|CHECK|aon_ms_in_100ms_after_reset|100ms|99..101ms|ok
...
WATCHDOG|JUDGE|6|timeout_50ms
WATCHDOG|CHECK|timeout_50ms|50001us|49997..50010us|ok
...
WATCHDOG|DONE|ok=72|failed=0
```

On the Feather RP2350: `ok=72|failed=0` (2026-10-25, the one reset owner: the LPOSC wait 215 us, POWMAN
back on clk_ref 191 us after the release, the AON timer 100 ms in 100 ms after both resets; before that day 61 checks; 1 s: 999998..1000000 us, 16.7 s max: 16777214 us, 20 s on
the 1.25 us tick: 19999999 us), pause check with a 3 s halt `run 999998 us, wall 4011 ms`. On the
Pico RP2040: `ok=48|failed=0` (50 ms: 50000 us, 1 s: 999999 us, the 8.39 s maximum: 8388607 us). Lines of boots that reset while the
printer is away are not in the log; the DONE line names every failure (`WATCHDOG|FAILED|...`).
