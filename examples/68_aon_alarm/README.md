# 68_aon_alarm

The always-on timer's alarm: armed 1500 ms ahead, it fires in the `powman_timer`
interrupt and the handler re-arms it from the previous deadline, so the period does not
drift. Every alarm is logged with how late the interrupt ran. pico-examples'
`rtc/rtc_alarm` and `rtc/rtc_alarm_repeat`.

## What it shows

- **`Kvasir::Powman::Alarm<AonTimer, &callback, PowerUp>`** (`chip/rp_common/Powman.hpp`),
  new for this example: the timer's one comparator as a Startup-list peripheral with its
  NVIC line; `armAt()`, `armIn()`, `disarm()`, `armed()`. The alarm is disarmed before the
  callback so a re-arm inside it wins.
- **A drift-free period**: the next deadline is the last one plus the period. A handler
  that ran a period or more late (interrupts masked for a flash erase, say) skips the
  deadlines it missed rather than firing them back to back; `late` is the signal and the
  loop logs how many periods were skipped. "Write the deadline, then arm" is one function
  with a `std::atomic_signal_fence` between the two.
- **ISR to loop through 32-bit atomics only**: the alarm count, the lateness (as the
  clock's own rep) and the skipped periods cross; the 64-bit deadline the handler keeps
  does not. The loop derives "next at" from the counts and the first deadline, because a plain read of the handler's
  variable could tear between its two halves.
- **The alarm as a wake-up**: `PowerUp = true` sets `PWRUP_ON_ALARM`, which is what a
  low-power sleep would use to come back; the state itself is not entered here.

## On the RP2040 (pico, pico_w)

**`Kvasir::Rtc::Alarm<Rtc, &callback>`** (`chip/rp_common/Rtc.hpp`): the RTC's one alarm
is a calendar match (`IRQ_SETUP_0/1`, year to second, the day of the week left out), so
the period is 2 s rather than 1500 ms, and the match is disabled before the callback
because the interrupt stays asserted for the whole matching second. The RTC has to run
before it can match, so `main()` sets it to the epoch first. There is no power-up flag:
the RP2040's low-power modes are not entered from this alarm.

## Wiring

None. The LED toggles on every alarm.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
68_aon_alarm: wall-clock alarm every 1500ms, re-armed from the handler
alarm #1 at 1503ms, 0ms late, next at 3003ms (armed true)
alarm #2 at 3003ms, 0ms late, next at 4503ms (armed true)
```
