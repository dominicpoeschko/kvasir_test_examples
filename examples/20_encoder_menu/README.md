# 20_encoder_menu

A rotary encoder with a push switch drives a menu on the OLED: turn to move the cursor,
press to act on the entry, hold to reboot. The classic front panel.

## What it shows

- **kvasir_devices' `Kvasir::RotaryEncoder` and `Kvasir::PushButton`**: two interrupt-side
  decoders. One `GpioIrq` on the three pins (all in one group of eight GPIOs) calls each
  one's `edgeCallback()` for the edges that are its own.
- **PushButton's events**: `releaseShort` and `longPress` (800 ms held), timed from the edges
  in the interrupt, queued, and delivered to the loop by `Button::handler(callback)`. The type is
  the one `Event::Type` every button has (`hit`, `releaseShort`, `longPress`, `releaseLong`); the
  two this config leaves off are never delivered, and the switch names them all.
- **The encoder count**: four edges per detent; the loop turns the count into cursor
  moves.
- **A menu as data**: an `enum class Entry` of the entries, an array of checked literals
  sized by it, a cursor of the enum's type, a `Model` the page draws from. The two rows are
  asserted to fit the panel's height; the blink rate is clamped and its toggle interval is
  a duration derived from the rate, not a bare millisecond count.
- **`Kvasir::Bootrom::reboot()`** from the hold gesture.

## Wiring

An encoder's A and B on `enc_a` / `enc_b`, its switch on `enc_sw`, the common to GND
(Feather: D9, D10, D11; the pins' pull-ups are on). The OLED on the I2C header.

## Expected

The panel shows two menu rows, the cursor row inverted, the blink rate in the corner.
Turning moves the cursor, a press activates:

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
20_encoder_menu: encoder on enc_a/enc_b, switch on enc_sw, menu on the OLED
cursor 1 (count 4)
press #1: activate 'Blink on/off': led false blinking true at 2 Hz
```

Holding the switch for 800 ms logs `long press: rebooting` and restarts the board.
