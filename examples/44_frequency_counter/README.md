# 44_frequency_counter

What every clock in the chip really runs at. Every two seconds the clock block's frequency
counter measures the two PLLs, the oscillators, the GPIN inputs and the derived clocks
against the crystal, and checks clk_sys against a pass window. pico-examples'
`clocks/hello_48MHz` prints these numbers after switching clocks; here the counter is the
point.

## What it shows

- **`Kvasir::Clocks::FrequencyCounter<ClkRefHz>`** (`chip/rp_common/ClockOutput.hpp`), new
  for this example: `measure(Source, interval)` returns kHz with a 1/32 kHz fraction and the
  status flags, `check(Source, minKhz, maxKhz)` the hardware's PASS of a window. Register
  pokes only: it also runs from RAM, which is how `Clocks::Resus` (43) verifies its repair.
- **The cost and the resolution of a count**: 0.98 us * 2^interval; 251 us at the default
  interval 8, 4 ms at 12 (the log shows both for clk_sys). The two intervals are named
  constants, and `countTime(interval)` turns one into a `std::chrono` duration for the log,
  with `static_assert`s on the two values. `Frequency::hundredths()` gives the fraction for
  the `{}.{:02} kHz` line.
- **What it cannot see**: the reference is clk_ref, i.e. the crystal, so a wrong crystal
  shows as every ratio being right. What it can: the PLL settings, the ring oscillator the
  boot runs on, the LPOSC behind the AON timer, an external clock on GPIN0/1.

## Wiring

None. An external clock on GPIN0 (GPIO20) or GPIN1 (GPIO22) shows up in the log.

## Expected log

Feather RP2350 (150 MHz):

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
44_frequency_counter: reference clk_ref = 12000 kHz, interval 2^8 = 251us per count
 pll_sys:  150000.00 kHz
 pll_usb:   48000.00 kHz
    rosc:   11556.00 kHz
    xosc:   12000.00 kHz
   lposc:      32.00 kHz
   gpin0:       0.00 kHz
   gpin1:       0.00 kHz
 clk_ref:   12004.00 kHz
 clk_sys:  150000.00 kHz
clk_peri:  150000.00 kHz
 clk_usb:   48000.00 kHz
 clk_adc:   48000.00 kHz
clk_hstx:       0.00 kHz
clk_sys at interval 2^12 (4014us per count): 150000.25 kHz, 150000250 Hz, in 4002us
clk_sys within 149000..151000 kHz: PASS; within 100000..135000 kHz: FAIL
```

The RP2040 has no LPOSC and no HSTX clock; those two rows are absent there (their `Source`
names exist only with the RP2350 header, so the table guards them with `__has_include`).
The ring
oscillator reads 11.5 MHz here and 11.1 MHz on the same board at 200 MHz clk_sys, where the
core voltage is 1.15 V instead of 1.10 V; it is a ring of inverters, not a reference.
