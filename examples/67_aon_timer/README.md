# 67_aon_timer

The always-on timer: the RP2350's replacement for the RP2040's RTC. A 64-bit millisecond
counter in the always-on domain, ticking from the crystal, set to the build's date and
time on a cold boot and read once a second as a calendar date, next to SysTick for
comparison. pico-examples' `rtc/hello_rtc`, on the block the RP2350 has instead.

## What it shows

- **`Kvasir::Powman::AonTimer<CrystalHz, UseCrystal>`** (`chip/rp_common/Powman.hpp`),
  new for this example: the POWMAN timer as a Startup-list peripheral, its 1 kHz tick
  derived from the crystal (or from the low-power oscillator, which keeps going in the
  low-power states), `now()` and `set()`, and the password every POWMAN write carries.
- **A counter as a calendar**: the reading is a `std::chrono::sys_time<milliseconds>`,
  and `<chrono>`'s own calendar types split it - `floor<days>`, `year_month_day`,
  `hh_mm_ss` - so a year, a month and a day are distinct types and no civil-from-days
  arithmetic lives in the example; nothing in the hardware knows about months.
- **The build epoch at compile time**: `__DATE__` / `__TIME__` go through a `consteval`
  parser into a `constexpr sys_seconds`, with `static_assert`s that the parse succeeded
  and the date is after 2024: a mis-parse is a build error, not a clock set to 1970.
  The log prints the `sys_time` as its milliseconds since the epoch (that is how
  remote_fmt serialises a time_point: the duration since the clock's epoch).
- **Always on**: the counter runs through a software reset, and the example checks it. The first boot shows three
  seconds, keeps the last reading in `.noInit` and reboots itself (`Bootrom::reboot()`, announced); the next boot's
  clock must not be behind that reading (`AON|CHECK|kept_running_across_reboot`). Setting POWMAN TIMER.RUN loads the
  counter from SET_TIME (RP2350 datasheet 6.4), so `AonTimer::runtimeInit()` writes the stopped count into SET_TIME
  before it starts the timer again. Before it did (2026-11-23, Pico 2 W): `-2000ms after the last reading|FAIL` - the
  clock had fallen back to the build time the first boot set; with it `199ms ... |ok`. RP2350 only: the RP2040's RTC
  is reset at every boot.

## On the RP2040 (pico, pico_w)

The RP2040 has no always-on timer but an RTC, the block pico-examples' `rtc/hello_rtc` was
written for: **`Kvasir::Rtc::Rtc<CrystalHz>`** (`chip/rp_common/Rtc.hpp`, new for this
example) feeds clk_rtc from the crystal through /256, sets the block's own divider for a
1 Hz tick, and `set()` / `now()` work in calendar fields (`Kvasir::Rtc::DateTime`, with
the Unix-seconds conversions the hardware does not do). The RTC is reset at every boot,
so the "kept running" branch never happens there, and the milliseconds in the log are
whole seconds.

**The RTC's recovery**: `set()` stops the block, loads the time and starts it again, and
each step waits for RTC_ACTIVE to follow - bounded (`Rtc::SyncBound`, 8 clk_rtc periods: a
write takes 2 to arrive, RP2040 datasheet 4.8.4). A clk_rtc that does not run (another owner
of CLOCKS stopped it, or the crystal) never lets RTC_ACTIVE change: `set()` then sets clk_rtc
up again (`Rtc::clockSetup`, the clock half of `powerClockEnable`) and loads once more, and
returns false only if that did not help either (`[[nodiscard]]`; nothing waits for ever, a
later `set()` tries again). `clockRestarts()` counts the set-ups. The example stops clk_rtc
right after the first `set()` and sets the time again: one set-up, the clock counts on.

## Wiring

None.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
67_aon_timer: POWMAN timer from the 12000000 Hz crystal, read every 1s
clock was at 3ms: set to the build time
2026-09-06 14:03:08 UTC (1788703388000ms; SysTick 1000ms since start, aon 1000ms)
...
AON|REBOOT|the last reading kept, rebooting to check the clock runs on
clock kept running across the reset: 1795453040611ms
AON|CHECK|kept_running_across_reboot|199ms after the last reading|>= 0ms|ok
```

Pico (RP2040), measured 2026-10-21 (sanitize, `kvasir_bench.py ub` 0):

```
67_aon_timer: RTC from the 12000000 Hz crystal, read every 1s
clock was at -1350000000ms: set to the build time
clk_rtc stopped, set again: ok (clk_rtc set up 1 time(s) by set())
2026-10-21 18:41:45 UTC (1792608105000ms; SysTick 0ms since start, aon 1000ms)
2026-10-21 18:41:46 UTC (1792608106000ms; SysTick 1000ms since start, aon 2000ms)
```

The RTC counts whole seconds from its own divider's phase, so "aon" runs up to a second ahead of SysTick.
