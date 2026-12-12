# 05_pwm_fade

The LED breathes: a 1 kHz PWM on GPIO7 whose duty cycle follows a gamma-corrected triangle,
two seconds up and two down.
A second PWM on the board's `pwm_out` pin (Feather GPIO10, Pico GPIO14) runs at 100 kHz, 50 %
duty, configured by `frequency` and `minTop` instead of `top`.

## What it shows

- **`Kvasir::PWM::PWM<Pin, Config>`.** The config names `clockSpeed` (the PWM counts
  clk_sys), `frequency`, and optionally `top` (the counter's full scale), `invert` and
  `initDuty`. The 8.4-bit divider is computed at compile time and a frequency that cannot be
  reached is a build error. GPIO7 maps to slice 3, channel B; the driver knows.
- **The driver owns its pin.** `PinConfig` has no pins here: listing GPIO7 in it as well
  would be two owners of one pin, which Startup refuses.
- **`setDuty(0..top)`** from the loop; **`InitialTop`** is the full-scale value, known at
  compile time, so the gamma ramp is a `constexpr` table over it rather than a register
  read feeding a divide every step.
- **Gamma.** Perceived brightness goes roughly with the square of the duty cycle, so the
  ramp is squared before it becomes a duty.
- **The divider as a build-time check.** `LedPwm::InitialDiv16` is `static_assert`ed
  against `clk_sys * 16 / ((top + 1) * frequency)` from the board's `clockSpeedValue`: 585 at
  150 MHz, 488 on a 125 MHz RP2040.
- **`frequency` + `minTop` instead of `top`.** The driver searches DIV and TOP at compile time
  for the frequency exactly, with TOP at least `minTop` (here 1024 steps of duty), and logs
  what it chose: TOP 1199 at divider 20/16 on the 150 MHz Feather, TOP 1249 at 16/16 on the
  125 MHz Pico. On the Pico `minTop` changes the choice: without it the search takes TOP 999 at
  20/16 (until the minTop fix in chip_rp_common `pwm.hpp`, a given `minTop` was ignored and that
  is what it got). `static_assert`s hold `MinTop`, TOP >= minTop and the exact frequency.
- **The same `minTop` at run time.** `isValidFrequency()` and `setFrequency()` search with it
  too: 50 kHz is valid, 130 kHz is refused (it needs a TOP below 1024 at these clocks), and
  `isValidFrequency()` logs the driver's reason as a warning, `cant reach min top`.
- **`setFrequency()` returns `Kvasir::Result<void, PwmError>`** (`[[nodiscard]]`): a frequency from
  outside is an environmental value (Kvasir_SDK `Runtime/Check.hpp`'s class E), so a refused one writes
  nothing and says why (`PwmError::minTopUnreachable` here) instead of asserting; the caller
  decides. The search itself is
  `PwmMath.hpp`, free of registers and logging, so its refusal is a value at compile time and a
  log line only in the driver's run-time functions.

## Wiring

None. The second PWM's square wave is on `pwm_out` for a scope or a logic analyser.

## Expected log

Feather RP2350, `05_pwm_fade_sanitize` (`kvasir_bench.py ub` = 0):

```
boot: test_examples(...) reset cause: por
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
05_pwm_fade: 1000 Hz PWM on GPIO7, top 4095, divider 585/16, 2000ms up and 2000ms down
05_pwm_fade: second PWM on GPIO10: 100000 Hz from frequency + minTop 1024 -> top 1199, divider 20/16
cant reach min top
05_pwm_fade: run-time check with minTop 1024: 50000 Hz valid true, 130000 Hz valid false
05_pwm_fade: setFrequency(130000) refused (minTop unreachable), the tone stays at 100000 Hz
one breath
one breath
```

every four seconds, with the LED fading in and out (`cant reach min top` is a warning from the
driver, `pwm.hpp`, for the refused 130 kHz). The Pico (RP2040, 125 MHz):

```
05_pwm_fade: 1000 Hz PWM on GPIO25, top 4095, divider 488/16, 2000ms up and 2000ms down
05_pwm_fade: second PWM on GPIO14: 100000 Hz from frequency + minTop 1024 -> top 1249, divider 16/16
cant reach min top
05_pwm_fade: run-time check with minTop 1024: 50000 Hz valid true, 130000 Hz valid false
05_pwm_fade: setFrequency(130000) refused (minTop unreachable), the tone stays at 100000 Hz
```

Run on both boards (Feather on Base Black, Pico on EDU, sanitize): these lines, 0 sanitizer reports.
