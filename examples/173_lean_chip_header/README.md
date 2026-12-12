# 173_lean_chip_header

The LED steps through four brightness levels, one every 500 ms, one log line per step. The image is built on the chip
core alone: `chip/chip.hpp` has no drivers, the PWM driver is included by name, and the image links neither
kvasir_devices nor mp-units.

## What it shows

- **`chip/chip.hpp` is the chip core.** Clocks, reset, Io, the chip's Startup hooks, the watchdog, reboot,
  `Register::atomic` on the alias windows (`rp_common/RegisterAlias.hpp`, a block of its own in the umbrella) - and no
  driver. Nothing in it comes from kvasir_devices. The SDK's Startup is `kvasir/StartUp/StartUp.hpp`, which the main TU
  includes itself (the one-TU rule, 188).
- **A driver by name.** `#include <chip/rp_common/pwm.hpp>`: every driver header includes the peripherals it uses.
  `chip/drivers.hpp` includes every driver of the chip at once. There is no `chip/all.hpp`.
- **An image without kvasir_devices.** `add_example(173_lean_chip_header NO_DEVICES)` leaves out the
  `kvasir::devices mp-units::mp-units` link every other example gets; an `#if __has_include(...)` `#error` in
  `main.cpp` prove that neither is on the include path. A firmware that uses a queued bus, the USB backend or an input
  driver links `kvasir::bus` (the headers the chip drivers build on, no mp-units) or `kvasir::devices`
  (`kvasir::bus` + mp-units, the part drivers).

## Wiring

None.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
173_lean_chip_header: chip core + pwm.hpp by name, no kvasir_devices; LED on GPIO7 steps every 500ms
lean header: step 0 duty 0/1000
lean header: step 1 duty 100/1000
lean header: step 2 duty 400/1000
lean header: step 3 duty 999/1000
lean header: step 4 duty 0/1000
```

(after the boot report line), and the LED at four brightness levels in turn.
