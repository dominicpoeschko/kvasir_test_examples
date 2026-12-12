# 233_i2c_internal_pullup

The RP2350's internal pull-ups on SDA and SCL, for an I2C bus that has none of its own. The loop scans the bus every
5 s to show that it works.

## What it shows

- **The pad's `PUE` bit switches the internal pull-up on.** The I2C driver sets its two pins up without a pull, so the
  example does it: `apply(set(Pad<HW::Pin::sda>::pue), ...)`.
- **At boot, in `initStepPeripheryConfig`**: that Startup step runs after `initStepPinConfig`, where the driver sets its
  pins up (and clears `PUE`).
- **Once a loop turn, after `I2c::turn()`**: the driver's bus recovery sets the pins up again, without the pull. Set at
  boot only, the pull-ups are gone after the first recovery, and a bus without others never works again.

The internal pull-ups are weak: 32 to 86 kOhm at 3.3 V (RP2350 datasheet, Digital IO characteristics), where I2C
usually has 2.2 to 10 kOhm. Hence 100 kHz here, and short wires only. The datasheet wants external ones too (12.2.1.3).

## Wiring

None, or any I2C device on the board's I2C header. Without pull-ups on the bus the example shows the most: most
breakouts bring their own.

## Expected log

Nothing attached: every address is a NAK, none a bus fault.

```
board: Raspberry Pi Pico 2 + W5500 (c001 breakout) (RP2350A, 150 MHz, 4 MiB flash)
233_i2c_internal_pullup: I2C0 on GPIO4 (SDA) / GPIO5 (SCL), internal pull-ups on
scan #1: 0 device(s), 0 bus fault(s)
scan #2: 0 device(s), 0 bus fault(s)
```

Without the pull-ups both lines read low: `i2c scan: 0x.. bus fault (not a NAK)` and
`recovery #N complete -- SDA LOW, SCL LOW`.
