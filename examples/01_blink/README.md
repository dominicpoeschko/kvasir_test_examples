# 01_blink

The red LED on GPIO7 toggles every 500 ms. The smallest complete Kvasir program, and the one
to read first: every other example has the same four parts.

## What it shows

- **A pin configuration.** `HW::PinConfig` lists `makeOutput(Pin::led{})`; `PinConfigBase`
  (in `common/Board.hpp`) releases the GPIO blocks from reset. Startup applies both at boot.
- **Driving a pin.** `apply(toggle(HW::Pin::led{}))`, or `set` / `clear`. Each is a single
  write to the SIO's atomic set/clear/xor register.
- **The Startup list.** `Kvasir::Startup::Startup<ClockSettings, Clock, ComBackend,
  FaultHandler, StackProtector, PinConfig>`: the clock tree, the SysTick clock, the RTT log
  backend, the fault handler, the stack canary and the pins. `template struct Kvasir::Startup::Start<Startup>;` makes it
  the reset handler and vector table.
- **A non-blocking loop.** `Clock::now()` against a deadline, `next += Period` to keep the
  period exact (catch-up); `next = now + Period` would be the restart-from-now dialect that
  never bursts after a stall. The other examples write the two as `HW::Every<Clock>::due()`
  / `skipTo()` from `common/Periodic.hpp`. `Clock::delay<std::chrono::milliseconds, 500>()`
  is the blocking alternative.
- **The board banner.** `HW::logBoardBanner()` is every example's first line: the board,
  the chip variant, the core clock and the flash size, so a log from the wrong tree says so.

## Wiring

None.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
01_blink: LED on GPIO7 toggles every 500ms
```

and the LED blinking at 1 Hz.
