# 238_usb_dev_loop

A board without a debug probe, developed over its USB cable alone. The image prints a line of text a
second on a USB serial port and carries the reset interface picotool looks for: one command reboots
the running board into its boot ROM, loads the next image and starts it. Nobody presses BOOTSEL.

## The command

```
picotool load -x -f build_pico2w/238_usb_dev_loop_release_log_flash.uf2
```

`-f` reboots the running image into BOOTSEL, `load` writes the flash, `-x` starts what was written.
With the build in front of it, that is the whole loop:

```
ninja -C build_pico2w 238_usb_dev_loop_release_log &&
    picotool load -x -f build_pico2w/238_usb_dev_loop_release_log_flash.uf2
```

## What it needs

- **picotool** built with USB support, and on Linux the right to open the board: its udev rules
  (`60-picotool.rules`) cover the ids used here, else `sudo`. On Windows the reset interface needs
  the WinUSB driver (kvasir_devices has `Kvasir::USB::WinUsb::Mixin` for that; not tried here).
- **One load the old way.** The first image comes over a probe, or with BOOTSEL held while the board
  is plugged in. From then on the image on the board has to carry the interface - so the image you
  load has to carry it too, or the next one needs the button again.
- **An image that gets as far as USB.** The USB interrupt serves the request, so a main loop that
  hangs does no harm. An image that dies before the USB entry of its Startup list, or hangs with
  interrupts masked, needs the button.
- **One such device on the PC.** picotool refuses `-f` when it finds several, and a Kvasir debug probe
  or a Pico SDK board with USB stdio counts. Then name the board:
  `picotool load -x -f --ser <serial> <file>.uf2`; the serial is part of the port's name in
  `/dev/serial/by-id/`.

## What it shows

- **`Kvasir::USB::Rp::ResetInterfaceWith`** (`chip/rp_common/usb/resetInterface.hpp`, over
  kvasir_devices' `USB/VendorReset.hpp`): one more mixin in the device's list, an interface without
  endpoints. `Kvasir::USB::Rp::ResetInterface` is the same without callbacks and goes into the list as
  it is.
- **Its callbacks**, one before BOOTSEL and one before a restart of the application (`picotool reboot
  -f`). Here both tell the boot guard (`Guard::plannedReset()`): on the RP2350 the boot ROM's reboot is
  a watchdog timeout, and without the call a requested restart would count as a hang.
- **The ids**: Raspberry Pi's vendor id with the Pico SDK's CDC product id, `2e8a:000a`. picotool asks
  only `2e8a:0009` and `2e8a:000a` for the interface; any other pair works with its `--vid` / `--pid`.
- **The serial string**: picotool reads it before the reboot and then looks for the same one among the
  boards in BOOTSEL. `Kvasir::serialNumberString()` is what the boot ROM reports there; a serial of
  your own would lose the board on the way.
- **The runtime of a product**, `Kvasir::Runtime::Standard` (164_runtime_standard), as in the
  rp2350_template and the rp2040_template. To bring the interface into a firmware made from one of
  them: `kvasir::devices` under `LIBRARIES` in its CMakeLists.txt, the includes, `UsbConfig`,
  `PlannedReset`, `ResetInterface` and `Usb` from here (`HW::UsbBackend` is
  `Kvasir::USB::Rp::Backend`, `chip/rp_common/usb.hpp`), and `Usb` in the Startup list.
- **Text for a reader that may not be there**: a line that cannot go out is dropped, and what comes in
  is thrown away, so neither side ever waits for the other.

## Wiring

The board's USB connector to the PC.

## Expected

**Not run on a board yet**: built for the RP2350 and the RP2040; the texts below are what the code and
picotool 2.3.1's source say, `...` depends on the run.

On the port (`cat /dev/serial/by-id/usb-Kvasir_examples_238_usb_dev_loop_*-if00`), a line a second:

```
hello from test_examples(... 238_usb_dev_loop_release_log/size Clang-...), up 1 s
hello from test_examples(... 238_usb_dev_loop_release_log/size Clang-...), up 2 s
```

Then the round trip: change `greeting` in `main.cpp`, give the command, open the port again.

```
Tracking device serial number ... for reboot
The device was asked to reboot into BOOTSEL mode so the command can be executed.
Loading into Flash: [==============================]  100%

The device was rebooted to start the application.
```

The port shows the new text, and `up` starts from the beginning. The serial number is the same before
and after.

With a probe as well, the log says after the board's banner:

```
238_usb_dev_loop: VID 0x2e8a PID 0x000a serial ...
```
