# 43_clock_resus

The system clock dies and is resuscitated. Every five seconds the example powers the
system PLL down, which stops clk_sys; the clock block notices within 255 reference clock
cycles, switches clk_sys to the crystal and raises the clocks interrupt, whose handler
rebuilds the clock tree, verifies it and puts the flash back to full speed. The second time
a fault outlasts the event: the handler's repair fails, the board runs on the 12 MHz crystal,
and the main loop's retry repairs the clock once the fault has gone. pico-examples'
`clocks/hello_resus`. Three events, then the example judges itself: `RESUS|CHECK|...` lines
and `RESUS|DONE|ok=..|fail=..`.

## What it shows

- **`Kvasir::Startup::RamVectorTable<>`** (`kvasir/StartUp/RamVectorTable.hpp`), new for
  this example: the vector table copied to RAM before the NVIC is enabled, VTOR pointed at
  it. A resus leaves the core on 12 MHz with the QSPI flash timed for the full clock, so
  a vector fetched from flash is garbage and the chip locks up (measured); `Resus` claims
  the table, so leaving it out of the Startup list is a build error. `Kvasir::isFlashBinary()`
  still says `true` ("flash image"): it asks where the image's own table is linked, not where
  VTOR points.
- **`Kvasir::Clocks::Resus<ClockSettings, TimeClock, Config>`** (`chip/rp_common/ClockOutput.hpp`):
  the detector with its `timeout` and the handler, from RAM: a flash timing that reads at
  12 MHz first, clk_sys explicitly on clk_ref, the resus released, `coreClockInit()` (the
  boot's PLL bring-up), then the frequency counter has to agree with the clock the
  ClockSettings provide before the full-speed timing goes back. `Config::onResus(bool
  repaired)` is called from the interrupt; `report()` has the counts and the frequencies
  the handler saw.
- **A failed repair is no latch**: `Resus::turn()`, a `Hook::MainLoop` entry (the loop runs
  `Startup::run<Kvasir::Hook::MainLoop>()`), tries the repair again in thread mode on a doubling
  pause (`Kvasir::Backoff`: 100 ms, 200 ms, 400 ms, ... up to 10 s) until it passes, then puts the
  flash timing the handler found back. A try waits for the sources with interrupts ON
  (`DefaultClockSettings::crystalStarted` - a crystal that is not stable is looked at by the next
  try - and `startSources`: the PLLs, nothing switched) and masks them only for the switch
  (`switchToSources`), the frequency count and the flash timing. A 1 ms TIMER alarm
  (`TickAlarm`) keeps the longest gap between its calls while the retries fail: ~1.1 ms on the
  Feather (the 132c retry masked interrupts ~50 ms for each try of a PLL that did not lock). The handler itself only marks the retry due. The pauses run on
  `TimeClock`, here the TIMER: it counts clk_ref, so they stay true while clk_sys is slow (a
  SysTick clock would run 12.5 times slow on the Feather meanwhile). `report()` has `retries`,
  `recoveries` and `retryPending`.
- **The failed repair is a PLL that does not lock**: while `repairBlocked` is set, the
  ClockSettings the Resus handler runs (`RepairClockSettings` in main.cpp, not the Startup
  list's) starts a DMA channel that keeps PLL_SYS powered down (`HW::ClockSaboteur`,
  `common/ClockSaboteur.hpp`; one `DmaBase` channel in the list, no callbacks) and leaves it
  running, so the main loop's retries meet it too; main stops it when it clears the flag. Every wait of that init is bounded (`chip/rp_common/clock_config.hpp`): the lock
  wait gives up at `Chip::PllLockBound`, clk_sys stays on clk_ref = the crystal, and
  `report().initResult` says `PLL_SYS did not lock` (`Kvasir::Clocks::initResult()`, read from
  the registers). The verify refuses it - a failed repair like any other. Event 2 sets it; 1 s
  later (TIMER) the example clears it, and the retry after that repairs. Before the bounded
  waits such a PLL hung the handler (or the retry) with interrupts masked.
- **No wait without a bound, PRIMASK set or not**: the switch to clk_ref is waited for with
  `Chip::ClkSelectedBound` and `OnTimeout::Report` (a field compare, always inlined: no call
  into flash from the RAM handler); one that does not show in CLK_SYS_SELECTED is counted in
  `report().selectTimeouts` and the handler goes on - `coreClockInit()` switches the clocks
  again and the verify judges the result. A healthy chip switches within two clk_ref cycles,
  so the count stays 0 here (the path needs a clk_ref that stops, which stops the core too).
- **`Config::panicOnFailure`** (not set here): a repair the frequency counter refuses ends in
  `Panic::raiseAt(Panic::Cause::clockFailure, 0, kHz after)` instead of the retry; the panic
  handler makes the outputs safe and the reboot brings the clocks up from the start. The next
  boot's report would say "clock restart failed" (`kvasir_bench.py` and uc_log's printer know
  the cause).
- **A fault that looks real**: the PLL's power-down bits, which is what a supply glitch on
  the PLL would do.
- **The cost**: about a millisecond at 12 MHz per event. SysTick (the log clock here) counts
  that slow clock, so this example's timestamps fall behind by that much each time - and
  during the second event's outage by much more: the second's 1 s shows as ~80 ms (Feather)
  or ~100 ms (Pico) of log time. The TIMER does not.

## Wiring

None. The LED is on while the PLL is down.

## Expected log

From `43_clock_resus_sanitize` on the Feather RP2350 (150 MHz, 2026-10-22; `kvasir_bench.py
ub` = 0; the event lines end `, status released, clk_ref switch timeouts 0`):

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
43_clock_resus: resus armed (timeout 255 clk_ref cycles), vector table in RAM: true, flash image: true; breaking the system PLL every 5s
clk_sys 150004 kHz, clk_ref 12004 kHz (frequency counter)
powering the system PLL down
resus event #1: handler found clk_sys at 12008 kHz, 150000 kHz after its repair (flash back at full speed, clock init: ok); clk_sys now 150004 kHz, ...
RESUS|CHECK|the handler repairs the clock|ok
a fault that outlasts the event: every repair fails for 1s
powering the system PLL down
resus event #2: handler found clk_sys at 12008 kHz, 12008 kHz after its repair (REPAIR FAILED, flash left slow, retried by the main loop, clock init: PLL_SYS did not lock); clk_sys now 12008 kHz, ...
RESUS|CHECK|the repair under the fault fails: PLL_SYS did not lock, clk_sys stays on clk_ref, a retry is due|ok
RESUS|CHECK|while the fault lasts the main loop's retries fail too (PLL_SYS did not lock)|ok
longest gap between 1 ms timer interrupts during 3 failed retries: 1149 us
RESUS|CHECK|a retry waits for the PLL with interrupts on: no 1 ms timer interrupt held back 5 ms|ok
the fault is gone after 3 failed retries: the next retry may repair
repaired later by the main loop: retry 4, clk_sys 150000 kHz after it, 150000 kHz now
RESUS|CHECK|the main loop's retry repairs the clock once the fault has gone|ok
powering the system PLL down
resus event #3: handler found clk_sys at 12008 kHz, 150004 kHz after its repair (flash back at full speed, clock init: ok); clk_sys now 150000 kHz, ...
RESUS|CHECK|the handler repairs the clock|ok
RESUS|CHECK|three events, one failed repair, recovered once, nothing pending|ok
RESUS|DONE|ok=7|fail=0
```

On the Pico (RP2040, 125 MHz, `ub` = 0) the injection of step 132b (clk_sys put back on clk_ref) gave the same lines
with 125000 / 12000 kHz, `retry 4` and `RESUS|DONE|ok=6|fail=0`; the run with the PLL that does not lock and the
interrupt-gap check (`ok=7` expected) is owed (the Pico needs a BOOTSEL start first, see 186's README).
