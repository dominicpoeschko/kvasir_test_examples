# 73_wifi_blink

The Pico 2 W's LED, which is not on a GPIO but on the radio (WL_GPIO0): blinking it means
bringing the CYW43439 up over its PIO SPI bus, loading its firmware, and setting a GPIO on
the far side. pico-examples' `pico_w/wifi/blink`. Pico 2 W only (`-DEXAMPLES_BOARD=pico2_w`).

## What it shows

- **The radio as two Startup-list peripherals**: `Kvasir::CYW43::PioSpi` (the half-duplex
  bus in PIO0 SM0, `kvasir/Net/drivers/Cyw43/Cyw43PioSpi.hpp`) and `Cyw43Raw`
  (`Cyw43Raw.hpp`), whose bring-up downloads the firmware and the CLM blob. No network is
  joined.
- **`eth.led(on)`**: the request is remembered and goes out once the firmware is up, with
  the driver's next poll, so even a blink polls `Kvasir::Net::Node`.

## Wiring

None.

## Expected log

```
board: Raspberry Pi Pico 2 W (RP2350A, 150 MHz, 4 MiB flash)
73_wifi_blink: the LED behind the radio, every 1s
cyw43: firmware loaded ...
```
