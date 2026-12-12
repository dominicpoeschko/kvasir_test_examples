# 42_clock_gpout

A clock on a pin: GPOUT0 drives clk_sys / 10, 15 MHz, on the board's clock output pin,
switched off and on every five seconds. pico-examples' `clocks/hello_gpout`.

## What it shows

- **`Kvasir::Clocks::Output<Pin, Source, DivInt, DivFrac16>`**
  (`chip/rp_common/ClockOutput.hpp`), new for this example: one of the four GPOUT
  generators as a Startup-list peripheral. The pin selects the generator (GPIO 13 / 21 are
  GPOUT0, 15 / 23 GPOUT1, 24 GPOUT2, 25 GPOUT3 on the RP2350A) and is configured to
  function 9 by the driver; any other pin is a build error.
- **Sources**: `clkSys`, `clkRef`, `clkUsb`, `clkAdc`, `clkPeri`, `clkHstx`, `pllSys`,
  `pllUsb`, `xosc`, `rosc`, `lposc`, `gpin0`, `gpin1`; a 16.16 divider.
- **`setEnabled()`** at run time, **`outputHz(sourceHz)`** for the arithmetic - `constexpr`,
  so the log's frequency is a build-time value and `clk_sys / Div` is a `static_assert`.

## Wiring

A scope or a frequency counter on `clk_out`: D13 on the Feather, GPIO21 on the Pico 2.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
42_clock_gpout: GPOUT0 on GPIO13: clk_sys / 10 = 15000000 Hz, toggled every 5s
clock output off
clock output on
```
