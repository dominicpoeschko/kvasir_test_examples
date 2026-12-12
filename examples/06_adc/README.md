# 06_adc

One-shot conversions of A0 and the chip's temperature sensor, twice a second.

## What it shows

- **`Kvasir::ADC::ADCBase<Config>`** over `HW::AdcConfig<true, Pin::a0>` from
  `common/Buses.hpp`: the pins (as a `brigand::list`), the ADC clock (48 MHz, clk_adc),
  whether the temperature sensor is on, and a sample rate and interrupt priority that only
  the free-running behaviours use (inert for a polled conversion). The listed pins are
  switched to analog by the driver and are not in a `PinConfig`.
- **`tryReadOnce<Channel>()`.** Selects the channel, starts one conversion, returns the
  12-bit result as an `optional`: `nullopt` when the READY poll ran out (an ADC that is off
  or wedged), which the example logs as `no conversion` instead of a stale value
  (`readOnce<Channel>()` is the form that hands back whatever RESULT holds). The channel
  is a compile-time fact from the chip package: `channelOf(Pin::a0{})` for a pin
  (GPIO26..29 are channels 0..3), `TempChannel` for the sensor (4 on the RP2040 and RP2350A,
  8 on the RP2350B); a channel the config did not enable is a build error.
- **Scaling.** `raw * 3.3 / 4096` volts; `27 - (V - 0.706) / 0.001721` degrees for the
  sensor (RP2350 datasheet 12.4.6).
- **The other behaviours.** `ADCDmaBehavior` (free-running into ping-pong buffers with a
  callback per buffer) and `ADCIsrBehavior` (a callback per sample) use the same config.

## Wiring

None needed. A0 floats around mid-scale when open; tie it to GND or 3V3 to see the ends of
the range, or put a potentiometer between 3V3, A0 and GND.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
06_adc: A0 (GPIO26, channel 0) and the temperature sensor (channel 4), one conversion each per 500ms
A0 2047 = 1.649 V | temperature raw  874 = 27.3 C
A0 2051 = 1.652 V | temperature raw  873 = 27.6 C
```

The sensor's absolute error is a few degrees; the trend is what it is good for.
