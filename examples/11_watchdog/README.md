# 11_watchdog

A one-second watchdog. The loop feeds it every 250 ms while blinking fast; after ten seconds
it stops feeding on purpose, the chip resets, and the boot log names the cause.

## What it shows

- **`Kvasir::Watchdog<Config>`.** `overrunTime` as a `std::chrono` duration, `clockSpeed`
  the crystal (the watchdog's tick generator counts clk_ref, not the core clock; with the
  clock tree declared, the wrong one does not compile). The tick divider and reload value
  are computed at compile time; the Startup list arms it.
- **`feed()`** reloads the counter. Feeding less often than the timeout is the point: a
  stuck loop stops feeding. `static_assert(FeedPeriod < WatchdogConfig::overrunTime)` keeps
  the two numbers in the right order.
- **`Kvasir::PM::resetCause()`** and **`Watchdog::causedReset()`** at boot.
- **Under a debugger** the watchdog pauses while a core is halted, so a breakpoint does not
  reset the chip from under you.
- **`Kvasir::Bootrom::reboot()`** is the deliberate restart, through the same mechanism (its
  reset cause: `watchdog_timer` on the RP2350, whose boot ROM arms a 1 ms watchdog, `watchdog_force`
  on the RP2040). `89_watchdog_check` is the test of all of this.

## Wiring

None.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
11_watchdog: reset cause watchdog_force, watchdog caused it: true
feeding a 1s watchdog every 250ms for 10s, then stopping
alive, 9s until the loop stalls
...
alive, 0s until the loop stalls
stalling now: no more feeds, the watchdog fires within 1s
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
11_watchdog: reset cause watchdog_timer, watchdog caused it: true
feeding a 1s watchdog every 250ms for 10s, then stopping
```

The first boot after flashing says `watchdog_force`: the log printer's attach resets the
chip through the watchdog's force bit. Every cycle after that is `watchdog_timer`. The LED
blinks at 5 Hz while feeding and stays on during the stall.
