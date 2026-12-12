# 214_systick_short_interval

`Clock::ShortInterval` of the SysTick clock (`core_cortex_common/Systick.hpp`, `SystickClockBase`): short intervals
on the SysTick counter alone - one register read - where `Clock::now()` pairs the counter with its overrun word and
the pending flag (a retry loop and 64-bit arithmetic). Every number is taken against the chip's own 1 MHz TIMER
(`HW::TimerClock`), a second clock. It judges itself: `SHORT|DONE|ok=..|fail=..`.

## What it shows

- **`stamp()` / `since(stamp)` / `wait(d)`**: a `Stamp` is the counter's value; `since()` is the clock's `duration`
  from it to now, right for an interval shorter than one reload (2^24 ticks: 112 ms at 150 MHz, 134 ms at 125 MHz,
  349 ms at 48 MHz) - a longer one reads short by whole reloads. `wait()` busy-waits on it; a wait of a reload or
  longer is `Clock::delay()`.
- **What a read costs** against `Clock::now()`, each over 1000 reads.
- **`wait()` from 10 us to 50 ms** as long as asked, within the TIMER's microsecond (after one warm-up call: the first
  call runs from flash through the XIP cache's misses, +3 us on the RP2350).
- **An interval across the counter's reload** (0 -> 2^24 - 1) reads right.
- **What it is for**: microsecond work in a busy loop. kvasir_devices `OneWire` in its checked mode
  (`OneWireSlotTiming::checked`) takes it as its `SlotTimer` by default when the bus's Clock has one - on the SAM D21
  of the jbc solder station `Clock::now()` took ~4 us in the sanitize build, and four of them pushed every read slot
  past its 15 us.

## Wiring

None.

## Expected log

Pico 2 W (RP2350, 150 MHz), `214_systick_short_interval_sanitize` (2026-11-07; then `kvasir_bench.py ub` = 0):

```
214_systick_short_interval: SysTick at 150000000 Hz, one reload 16777216 ticks
SHORT|read cost|now() 743 ns|stamp() 62 ns|since() 95 ns
SHORT|CHECK|stamp() and since() cheaper than now()|ok
SHORT|wait|10µs asked|12µs on the TIMER
SHORT|wait|100µs asked|101µs on the TIMER
SHORT|wait|1000µs asked|1001µs on the TIMER
SHORT|wait|10000µs asked|10001µs on the TIMER
SHORT|wait|50000µs asked|50001µs on the TIMER
SHORT|CHECK|wait(10 us .. 50 ms): as long as asked, within 1 us + 0.1 %|ok
SHORT|across the reload|since() 1005µs|TIMER 1006µs
SHORT|CHECK|since() across the counter's reload|ok
SHORT|wait past a reload|200000µs asked|200003µs on the TIMER
SHORT|CHECK|wait() longer than a reload is delay(): as long as asked|ok
SHORT|DONE|ok=4|fail=0
```

RP2040 (`build_pico`): built warning-free; not run (no Pico on a probe that day).
