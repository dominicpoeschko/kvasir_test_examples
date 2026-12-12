# 25_usb_serial

The board as a USB serial port with a small command line on it. The Kvasir take on
pico-examples' `hello_usb`, plus what a device does with the port.

## What it shows

- **`Kvasir::USB::CdcAcm<HW::UsbBackend, Clock, Config>`**: kvasir_devices' USB device with
  the CDC-ACM class, on the chip's controller (`HW::UsbBackend`, which the board header
  names), as one Startup-list entry. Raspberry Pi's vendor id with the Pico SDK's CDC
  product id, so the host binds its stock driver.
- **The receive queue** (`getRecvBuffer().popInto`) and **bounded sends** (`isSendReady`,
  `send`): a host that stops reading must never hang the firmware. One function, `say()`,
  is where a reply the host did not take is discarded, and its comment says why.
- **The chip's serial number** as the USB serial string (`Kvasir::serialNumberString()`
  for the descriptor, `Kvasir::serialNumberView()` where a view is enough), so two boards
  are told apart.
- **Replies in a `Kvasir::StaticString`** (`put`, `putUint`); the temperature as signed
  tenths of a degree from `HW::Adc::toDeciCelsius`, so a cold board prints `-3.2 C`
  instead of wrapping.
- **`Kvasir::Bootrom::resetToUsbBoot()`**: into the bootrom's mass-storage mode from software,
  which is how a firmware update usually starts; **`Kvasir::Bootrom::reboot()`** for a restart.

## Wiring

The board's USB connector to a PC. `/dev/ttyACM0` on Linux (`screen /dev/ttyACM0` or
`picocom`), a COM port on Windows.

## Expected

On the port:

```
Kvasir 25_usb_serial: type help
help
help | id | led on|off|toggle | temp | uptime | reboot | bootsel
temp
temp 27.3 C
led toggle
led on
```

`bootsel` makes the board reappear as a USB drive; drag a `.uf2` onto it, or `reboot`
from the debugger.
