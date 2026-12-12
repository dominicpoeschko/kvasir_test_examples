# 10_timer_clock

The two `std::chrono` clocks Kvasir offers on the RP2350, side by side.

| | SysTick (`Kvasir::Systick::SystickClockBase`) | TIMER0 (`Kvasir::Timer::TimerClockBase`) |
|---|---|---|
| counts | the 150 MHz core clock, 6.7 ns | clk_ref divided to 1 MHz, 1 us |
| width | 24 bits in hardware, 64 with the overrun interrupt | 64 bits in hardware |
| scope | per core | one for the whole chip |
| interrupt | yes (overrun) | none |
| use it when | you need nanoseconds on one core | both cores need the same time, or no ISR is wanted |

## What it shows

- **Both clocks in one Startup list.** This example's `Clock` is TIMER0; SysTick is listed
  too, for the comparison and because the log timestamps come from it.
- **`time_point` arithmetic** and `duration_cast`, exactly as on a PC: deadlines, uptime,
  elapsed time.
- **Measuring**: a busy delay on each clock timed by the other (`Clock::delay(duration)`;
  `delay<Duration, N>()` is the constexpr form, `delayUntil(time_point)` the absolute one),
  and how many loop turns fit in a second. The two clocks are read back to back for the
  "same instant" line.

## Wiring

None.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
10_timer_clock: TIMER0 (1us) next to SysTick (1[1/150000000]s = 6.66667ns)
TIMER0 delay of 500us measured by SysTick: 500us; SysTick delay of 500us measured by TIMER0: 500us
second 1: TIMER0 1000312us, SysTick 1000401us, 1234567 loop turns since the last line
```

The two readings differ by a constant offset (each clock starts when its Startup entry
runs); both come from the same crystal, so they do not drift apart. SysTick's tick is a
duration whose unit is the core clock's period (`1[1/150000000]s`: one 150 MHz cycle,
exact), printed next to the same tick as a float number of nanoseconds.
