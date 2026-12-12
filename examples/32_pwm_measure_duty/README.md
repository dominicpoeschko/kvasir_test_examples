# 32_pwm_measure_duty

One PWM slice drives a 1 kHz signal through a series of duty cycles; a second slice in
counter mode measures the duty cycle of that signal and the two are logged side by side.
pico-examples' `pwm/measure_duty_cycle`.

## What it shows

- **`Kvasir::PWM::Counter<Pin, Config>`** (`chip/rp_common/pwm.hpp`), new for this example:
  a slice whose 16-bit counter advances on its B input instead of free-running. `mode` is
  `CountMode::level` (one count per divider tick while the input is high), `rising` or
  `falling` (one per edge); `clockDiv` and `top` are the slice's as for a PWM. It is a
  Startup-list peripheral that owns its pin and the slice's counter.
- **Duty cycle from a count.** In level mode with the divider at 100 the counter runs at
  1.5 MHz while the input is high (the 150 MHz RP2350; 1.25 MHz on the 125 MHz RP2040); over
  a 10 ms window a 100 % signal produces 15000 counts (12500 on the RP2040), so count / that
  maximum is the duty cycle. The maximum is derived from the window and `countRate` and is a
  `static_assert` against the 16-bit counter, as are the test duties against `top + 1` and
  the per-mille scale of the log.
  The same slice with `rising` counts pulses.
- **`count()`, `resetCount()`, `setEnabled()`** from the loop; the driving PWM is 05's.
- **Build-time checks.** A counter on an A pin, or on the same slice as the output, is a
  compile error (the B input is the only one that reaches the divider; a free-running and a
  gated counter cannot share a slice). The drivers' public `Slice` / `ChannelA` say where
  each pin landed, for the log and for the asserts.

## Wiring

A jumper between `pwm_out` and `pwm_in`: D10 to D9 on the Feather, GPIO14 to GPIO13 on the
Pico 2.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
32_pwm_measure_duty: 1000 Hz PWM on slice 5 A, counter on slice 4 B (level mode, div 100), 10ms windows every 1s
output duty 0.0 %, measured 0.0 % (count 0)
output duty 10.0 %, measured 10.0 % (count 1500)
output duty 50.0 %, measured 50.0 % (count 7500)
output duty 90.0 %, measured 90.0 % (count 13500)
output duty 100.0 %, measured 100.0 % (count 15000)
```

The measured value is within a count or two of the output. On the Pico / Pico W (125 MHz)
the counts are 0, 1250, 6250, 11250 and 12500 for the same duties. Without the jumper every
measurement reads 0 %.
