# 231_usb_bulk_sessions

A USB vendor bulk interface (kvasir_devices `SimpleBulk`) with a session protocol of its own, the shape the Kvasir
probe's USB link has: the host restarts the interface and begins a session with a vendor request, keeps it with
`alive`, ends it with `close` - or goes quiet, and the board ends it by halting both endpoints. A host tool on libusb
runs five sessions and judges what it reads; the board judges what it saw.

## What it shows

- **`SimpleBulk::newSession()`** at the vendor `open`, inside the USB interrupt: what the session before left is gone
  - the answers queued for the host and never read, the messages received and not yet served - while the OUT
  endpoint stays armed with its toggle, so the host may write the moment the request is acknowledged. Session 3 is
  opened without a SET_INTERFACE right behind two unread answers of session 2: its first Pong is its own.
- **`SimpleBulk::halt()`**: a session the board has not heard of for 1 s (no Ping, no `alive`) ends with both
  endpoints halted; every transfer of the host then STALLs (`LIBUSB_ERROR_PIPE`) until it restarts the interface.
  SET_INTERFACE (SimpleBulk's `restart`: the toggles at DATA0, the halt ended, what was queued dropped) and a new
  `open` bring it back.
- **A mixin without an interface** (`SessionRequests` in main.cpp): vendor requests to interface 0 (`bmRequestType`
  0x41) answered in the interrupt and counted in atomics the loop reads - `open` (wValue: the host's number for the
  session, which every Ping carries), `close` (wValue: the Pongs the host read), `alive`, `done` (the host's failures).
- **Framed messages**: each `send()` is one transfer the host reads whole (12 B Pongs), the host's 8 B Pings come out
  of the receive queue; [Wire.hpp](Wire.hpp) is all the two ends share (no USB, no log: the host compiles it as it is).
- **Judged at both ends**: the tool prints a line per step and `USBSESS|HOST|PASS` (exit 0); the board logs every
  session's end (closed by the host with the counts compared, superseded by an open, halted) and, at `done`,
  `USBSESS|DONE|ok=4|fail=0`: five sessions as planned, exactly one ended by its halt, no Ping of another session and
  every close's count equal to the board's, the host's failures 0.
- **The test fails without the feature**: with the `newSession()` call taken out of the open (a mutant, 2026-12-05),
  step 3 reads `Ping 33533/0 answered by Pong 33532/50` - session 2's left-over - and the board says
  `USBSESS|DONE|ok=3|fail=1`.

## Wiring

The board's USB connector to the PC, beside its debug probe. The device is `2e8a:000a` "Kvasir examples
231_usb_bulk_sessions_<variant>", vendor class: no stock driver binds it, and libusb needs the user to be allowed to
open it (a udev rule for `2e8a:000a`, as the bench's `98-usb-playground-uucp.rules` gives the `uucp` group).

## Running it

```sh
cmake -S tests -B build_host -G Ninja && cmake --build build_host --target usb_sessions_host   # needs libusb-1.0
ninja -C build_pico2w 231_usb_bulk_sessions_sanitize
python3 -B ../Kvasir_SDK/tools/kvasir_bench.py flash build_pico2w 231_usb_bulk_sessions_sanitize
build_host/usb_sessions_host            # [--serial <the board's>] with more than one such board
```

## Expected

Pico 2 W, 2026-12-05, sanitize, flashed and logged through the bench's Kvasir probe, the tool on the host's USB;
`ub` 0. The tool:

```
USBSESS|HOST|board E6865062D6D1F748 on bus 1 address 20
USBSESS|HOST|1|session 33211|200 Pings answered and closed
USBSESS|HOST|2|session 33212|50 Pings answered, 2 answers left unread
USBSESS|HOST|3|session 33213|no left-over of session 33212: 50 Pings answered
USBSESS|HOST|4|session 33214|quiet for 1500 ms: the next write STALLed (halted)
USBSESS|HOST|5|session 33215|after SET_INTERFACE: 100 Pings answered
USBSESS|HOST|PASS
```

The board:

```
USBSESS|START|vendor bulk interface 0, 5 sessions planned, alive every 200ms, a session unheard for 1000ms ends by a halt
USBSESS|OPEN|session 33211
USBSESS|END|session 33211|closed by the host, every answer read|200 answered|0 Pings of another session|0 not sent
USBSESS|OPEN|session 33212
USBSESS|END|session 33212|superseded by a new open|52 answered|0 Pings of another session|0 not sent
USBSESS|OPEN|session 33213
USBSESS|END|session 33213|closed by the host, every answer read|50 answered|0 Pings of another session|0 not sent
USBSESS|OPEN|session 33214
USBSESS|END|session 33214|the host went quiet: both endpoints halted|20 answered|0 Pings of another session|0 not sent
USBSESS|OPEN|session 33215
USBSESS|END|session 33215|closed by the host, every answer read|100 answered|0 Pings of another session|0 not sent
USBSESS|JUDGE|5 sessions (5 planned)|3 closed by the host|1 halted by the board|1 superseded|0 foreign Pings|0 counts differ|the host's failures 0
USBSESS|DONE|ok=4|fail=0
```

The session numbers are the tool's (from its clock): another run's left-overs never carry them.
