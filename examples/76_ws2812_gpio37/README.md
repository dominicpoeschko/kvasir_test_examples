# 76_ws2812_gpio37

`13_ws2812_neopixel` with the LED moved to **GPIO 37**, which is past the 32 pins a PIO state
machine can name. RP2350B only (`-DEXAMPLES_BOARD=rp2350b`): the RP2350A has 30 GPIOs, so on
every other board in this tree `PinLocation<0, 37>` does not compile.

## The problem it exists for

PINCTRL's four mapping bases (`set`, `out`, `sideset`, `in`) and EXECCTRL's `jmp_pin` are
**five bits** each. A state machine can therefore name 32 GPIOs, and the instance-wide
`GPIOBASE` register says which 32 by relocating the machines' GPIO 0 in the system numbering.
Only 0 and 16 are supported (only bit 4 of the register is writable), so on the RP2350B's 48
pins:

| GPIOBASE | the machine's pin 0..31 is |
| -------- | -------------------------- |
| 0        | GPIO 0..31                 |
| 16       | GPIO 16..47                |

GPIO 37 exists only in the second window, as pin 21. Writing 37 into a five-bit field loses
the top bit and leaves 5 — a different pad, silently. That is the bug this example pins down:
the driver now derives the window from the pin, programs `GPIOBASE` before it writes any
mapping, and puts `pin - GpioBase` into PINCTRL.

## What it shows

- **A pin above 31 driven by a PIO.** `WS2812<..., HW::Pin::neopixel, ...>` with no `GpioBase`
  in its config: the driver derives 16 from GPIO 37 itself. A config that said `GpioBase = 0`
  would be a `static_assert`, not a wrong pad.
- **The window is the instance's, not the machine's.** Both peripherals here run on PIO0, so
  both must want the same window. `BlinkSm`'s pins are on GPIO 24, which fits either window,
  so it would derive 0 on its own; its config names `GpioBase = 16` to agree. Two drivers on
  one instance that disagree provide `GpioBaseResource<0, 0>` and `GpioBaseResource<0, 16>`,
  which is a Startup double-provide build error.
- **`Kvasir::Pio::StateMachine` remaps too.** `setPins = {Pin::d24}` with the window at 16
  becomes `PINCTRL.SET_BASE = 8`, and an empty mapping keeps base 0 rather than underflowing.
- Everything `13_ws2812_neopixel` shows: the DMA-fed pixel buffer, the asynchronous `send()`,
  the reset time between frames. The colour wheel is 13's `ColorWheel.hpp` and the blink
  half period 22's `HalfPeriod.hpp`, both included by relative path rather than copied.

## Wiring

A WS2812-family LED on **GPIO 37** (data), with 5 V (or 3V3) and ground. Optionally a scope or
an LED on **GPIO 24** for the blink state machine, and an LED on **GPIO 7**.

## Expected log

```
board: generic RP2350B (RP2350B, 150 MHz, 4 MiB flash)
76_ws2812_gpio37: NeoPixel on GPIO37, PIO0 SM0, GPIOBASE 16, PINCTRL base 21
PIO0 SM1 runs the blink program at offset 4 on GPIO24 at 2 Hz, same window
around the wheel once, 360 frames in 7200ms
```

then `around the wheel once` every 7.2 s, the LED on GPIO 7 toggling with it, GPIO 24 blinking
at 2 Hz throughout, and the NeoPixel cycling through the hues.

The two numbers in the first line are the whole test: **GPIOBASE 16** and **PINCTRL base 21**.
Before the fix the driver wrote 37 into a five-bit field, and the pixel — if anything happened
at all — came out on GPIO 5.
