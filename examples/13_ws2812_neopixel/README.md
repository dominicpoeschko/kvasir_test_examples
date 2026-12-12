# 13_ws2812_neopixel

The on-board NeoPixel walks around the colour wheel, one degree of hue every 20 ms. A PIO
state machine makes the bit timing, a DMA channel feeds it, the CPU computes a colour per
frame.

## What it shows

- **A PIO driver.** `Kvasir::Pio::WS2812<Clock, Pin, Dma, channel, priority, Config>`. The
  PIO program (`chip/rp_common/pio/Ws2812Program.hpp`) is built by the compiler, its
  cycles a config value (`Cycles`); the Startup list loads it into the
  instruction memory, configures the state machine's clock divider, shift registers and
  pins, and starts it.
- **Resources.** The driver *provides* the state machine and the instruction slots it uses
  and *claims* the DMA channel, the pin and the clock: two drivers on one state machine, or
  two programs loaded on top of each other, are build errors.
- **Timing checked at compile time.** From `clockSpeedValue` and the 800 kHz bit rate the driver
  derives the four pulse widths and checks each against the WS2812/WS2812B/SK6812/WL-ICLED
  datasheets' windows.
- **Asynchronous `send()`.** The driver holds no pixel buffer: the span handed to `send()`
  must stay untouched until `ready()` is true. One buffer is enough, because `ready()` gates
  every write to it (a frame is 30 us of data and 60 us of reset, the period 20 ms).
  `turn()` has to be polled for the driver to notice the end of a frame. The 60 us reset
  time between frames is a config value (`ResetTime`) because not every part of the family
  accepts the same one.
- **A period that does not burst.** `HW::Every<Clock>` paces the frames; when the driver
  is not ready at a deadline the schedule restarts from now (`skipTo`), so missed frames
  are skipped rather than sent back to back later.
- **An explicit DMA channel set** (`Kvasir::DMA::Channels<ch0>`) with its interrupt line.
- **A constexpr colour wheel.** `ColorWheel.hpp` (`namespace ws2812`, shared with
  `76_ws2812_gpio37`): `wheelColor()` is `constexpr` and a 360-entry `Wheel` table is built from
  it at compile time (1080 bytes of flash), with the three primaries pinned by
  `static_assert`; a frame is one table lookup.

## Wiring

None.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
13_ws2812_neopixel: PIO0 SM0 on GPIO21, 800 kHz, 12 cycles a bit, divider 15.625, a frame every 20ms
around the wheel once, 360 frames in 7200ms
```

every 7.2 s, the red LED toggling with it, the NeoPixel cycling through the hues at a
brightness that is comfortable to look at.
