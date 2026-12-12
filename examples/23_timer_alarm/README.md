# 23_timer_alarm

Hardware timer alarms. Alarm 0 of TIMER0 fires every millisecond and keeps a tick count
and the LED; alarm 1 is a one-shot the loop arms, to measure how late an interrupt runs.
pico-examples' `hello_timer` and `periodic_sampler`.

## What it shows

- **`Kvasir::Timer::Alarm<TimerClock, N, &handler>`** (`chip/rp_common/Timer.hpp`, added
  for this example): one of the block's four comparators as a Startup-list peripheral
  with its own interrupt line. Two alarms on one comparator is a build error; the clock
  has to be in the same core's list.
- **A periodic interrupt without drift**: the handler re-arms at `last + period`. An arm
  in the past fires at once (through the force register), so a late handler catches up
  rather than waiting for the counter to wrap.
- **`armIn(duration)`**, **`arm(time_point)`**, **`disarm()`**, **`armed()`** from the
  loop.
- **Latency**, measured with the clock the alarm runs on: the difference between the
  comparator value and the time the handler reads. The one-shot's deadline crosses from
  the loop to the handler as the comparator's own 32-bit word in a `std::atomic`, and
  every latency crosses back as the rep of a 32-bit `Lateness` duration - the widths the
  core loads and stores without a lock. The tick figure is reset every second; the
  one-shot figure is the worst since boot.

## Wiring

None.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
23_timer_alarm: TIMER0 alarm 0 every 1ms (LED every 500ms), alarm 1 one-shot from the loop
1000 ticks this second (1000 total), worst tick latency 2us this second | 3 one-shots, worst latency 2us since boot
```

The LED toggles every 500 ticks: `LedTogglePeriod / tickPeriod`, asserted to divide exactly.
