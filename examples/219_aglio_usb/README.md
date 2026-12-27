# 219_aglio_usb

aglio between two machines: the board on its USB serial port, a tool on the PC at the other end. Every kind of type
aglio serializes crosses the cable in both directions and is judged at both ends. 116_aglio_wire is aglio talking to
itself on the board; this is the board's bytes read by another compiler on another instruction set, and that
machine's bytes read by the board.

## What it shows

- **Every type kind aglio serializes, on real hardware against another machine**, 25 cases
  ([Wire.hpp](Wire.hpp)): every integer width, the character types and `std::byte`; `float` and `double` (a NaN, a
  negative zero, both infinities, a denormal - compared by their bits); enums (scoped, unscoped with an underlying
  type, 64 bits wide, over `bool`, a value without an enumerator); `bool`; `std::pair`, `std::tuple`, nested structs,
  an empty struct; `std::chrono` durations of several reps and periods; mp-units quantities (an offset unit among
  them); `std::optional` (nested too), `std::expected` (a `void` value too), `std::variant` (the same type twice:
  the index says which); contiguous ranges of numbers (bytes, text, 16/32/64-bit, floats, enums - copied at once),
  ranges of structs, strings, optionals and ranges, `std::array` of each, maps and sets.
- **One wire from two container families.** The board fills `Kvasir::StaticContainers`
  (`kvasir/Util/ContainerFamily.hpp`: `StaticVector`, `StaticString`, `StaticMap`, `StaticSet`); the tool
  `std::vector`, `std::string`, `std::map` and `std::set` - `Wire.hpp` takes the family as a parameter. The tool
  compares every frame the board sends byte for byte with the frame it packs itself.
- **A Hello that says which wire it speaks** (since 2026-12-04, aglio 0.3.7's Constant and shape hash): `Hello{
  aglio::Constant<"AGLI"> magic; std::uint64_t shape; }`. A frame whose first four body bytes are not "AGLI" does not
  read as a Hello at all - aglio compares them while reading -, and `shape` is `aglio::shapeHashV` of the whole wire
  (`Wire<...>::shape`: every type's kind, width, field names and order, aglio's encoding rules; not the container
  family, not the values). The board starts a run only for its own shape and logs `AGLIOUSB|HELLO|...: no run`
  otherwise, so a tool built from another `Wire.hpp` or another aglio is told apart before the first case instead
  of timing out on a frame neither end can read. The value is pinned (`wireShape` in Wire.hpp) and both ends compile
  only with it: the board's static containers under libc++ on the Cortex-M and the tool's std ones under libstdc++
  on x86-64 (gcc and clang) give the same `0x27c3ad283613ddbc`. Before, the Hello was a hand-made `u32` magic and a
  case count, compared by hand; the Hello frame is 6 B longer since (21 B).
- **The receive side on `aglio::Inbox`** at both ends: bytes go in at the back, frames come out at the front
  (`unpack`, which searches past what is no frame and drops it on its way), the last frame's bytes stay readable
  until the next call - the tool compares them with its own. On the board the inbox is a `StaticVector` of
  `Packager::maxFrameSize` (1024 B) - aglio refuses a smaller one for `unpack` at compile time - and takes what
  fits (`append`'s count); the rest goes in once the frames in it are served. Hello and Summary sizes are
  `Packager::packedSize` of one, not a sum by hand.
- **Both ends build their values themselves** (`Wire<...>::sample(number)`), so nothing is "decoded and compared
  with what was just decoded": a value that reads back wrong on one machine does not match the other's.
- **The board reads what comes back.** The tool answers each case with its own encoding of the same value; the board
  decodes it and compares it with its value. In front of every fifth answer the tool puts four bytes of junk and a
  copy of the frame with one CRC bit flipped: the board has to find the good frame behind them. For the two `bool`
  cases the tool sends the bools as bytes that are 2, 0xFF or 0x80 (the same wire, `Wire<..., std::uint8_t>`): each
  has to be read as `true` - alone, in a `std::array`, in a static vector, in an optional, a pair and a tuple.
- **What was read is wiped** (`Usb::wipeReceived()`, kvasir_devices BulkEndpoints.hpp, since 2026-11-16): after
  every chunk it reads, the board zeroes what it has read where it lay. That is the receive queue's free slots
  (`Atomic::Queue::wipeFree`) and the controller's OUT buffers in USB DPRAM (`wipeBuffers()`, chip_rp_common
  endpointOps.hpp), as a protocol whose requests carry secrets does. It is refused (false, nothing touched) while a
  packet waits in the controller; the next chunk wipes then. At the end of a run: `AGLIOUSB|WIPE|<n> wipes|<m>
  refused`. Pico 2 W, 2026-11-16, sanitize: 11 wipes, 25 refused, and the run as before (`ok=25`, `HOST|PASS`, 0
  UB): wiping between packets damaged none. Read through the printer after the run, the receive queue was zero
  past its head and tail.
- **Two CRCs.** The framing (`aglio::Packager`: start marker, length, CRC-16/IBM-3740 over header and body) takes
  `Kvasir::Crc::Calc` on the board and a bit-by-bit loop in the tool; both are held to the catalogue's check value
  by a `static_assert`.
- **Sizes pinned at compile time.** `static_assert(aglio::serializedSizeV<T, Size_t> == n)` for every message of
  fixed size, compiled on both machines, and `Packager::requireAlwaysFits<Frame>()` on the board: every case at its
  largest fits one frame.
- **What the first run found, and what aglio does about it since:** `std::chrono::hours` (and `minutes`, `days`,
  ...) count in a type the standard library chooses - `long` in libc++, 4 bytes on the board and 8 on the PC. The
  board's "durations" frame was 4 bytes shorter than the tool's, and neither end could read the other's. aglio now
  sends every duration of a minute or longer as a 32-bit count on every machine (a count that does not fit is
  refused), so `std::chrono::minutes`, `hours` and `days` are in the "durations" case as they are - next to a
  64-bit count of hours that travels as 32 bits too. `nanoseconds` to `seconds` count in 64 bits everywhere. What
  no library can fix is a `long`, a `std::size_t` or a `wchar_t` in a message: the size asserts above turn those
  into a compile error on the machine where they differ.
- **The protocol without the hardware** ([Device.hpp](Device.hpp)): bytes in, bytes out, no USB and no log. main.cpp
  adds the port; the tool runs the same code as its other end (`--loopback`, a ctest), a few bytes at a time. Before
  the run the loopback feeds the board's logic a Hello-shaped frame with "AGLX" for its magic (no run, no
  `otherShape`) and a Hello of another shape (refused): the ctest fails when either starts a run.

## Wiring

The board's USB connector to the PC (next to the debug probe). The port shows up as
`/dev/serial/by-id/usb-Kvasir_examples_219_aglio_usb_<variant>_<serial>-if00`; the tool finds it by that name.

## Running it

```sh
cmake -S tests -B build_host -G Ninja && cmake --build build_host --target aglio_usb_host   # the tool (host code)
ctest --test-dir build_host -R aglio_usb_loopback                                           # no board needed

just board=pico2w flash 219_aglio_usb sanitize       # or kvasir_bench.py flash build_pico2w 219_aglio_usb_sanitize
build_host/aglio_usb_host --verbose                  # --port /dev/ttyACM0 to name the port
```

## Expected

Pico 2 W, 2026-12-04 (`219_aglio_usb_sanitize` on aglio's stage-3 Hello, flashed through the kvasir_probe's
CMSIS-DAP with OpenOCD, the log through the probe; `kvasir_bench.py ub` = 0), two runs in a row. The per-case lines
between the `...` are the loopback's (`aglio_usb_host --loopback --verbose`), which match the run. The tool
(exit code 0):

```
port /dev/serial/by-id/usb-Kvasir_examples_219_aglio_usb_sanitize_E6865062D6D1F748-if00, wire shape 0x27c3ad283613ddbc
 0 integers/zero      42 B  value ok  bytes same
 1 integers/lowest    42 B  value ok  bytes same
 ...
 8 bools/true         36 B  value ok  bytes same
10 durations          70 B  value ok  bytes same
18 numbers/full      253 B  value ok  bytes same
 ...
24 empty              12 B  value ok  bytes same
host:  25 of 25 values as built here, 25 of 25 frames byte for byte as packed here
host:  1422 B sent (240 B of them noise), 1182 B received
board: ok=25 fail=0, 1422 B received, 1182 B sent
AGLIOUSB|HOST|PASS
```

The board's log of the same run (`kvasir_bench.py ub` = 0 afterwards):

```
219_aglio_usb: 25 cases for a host on the USB serial port (aglio_usb_host)
AGLIOUSB|START|25 cases|shape 0x27c3ad283613ddbc
AGLIOUSB|CASE|0|integers/zero|42 B sent|the host's encoding read back: ok
...
AGLIOUSB|CASE|8|bools/true|36 B sent|the host's encoding read back: ok
AGLIOUSB|CASE|10|durations|70 B sent|the host's encoding read back: ok
...
AGLIOUSB|CASE|24|empty|12 B sent|the host's encoding read back: ok
AGLIOUSB|DONE|ok=25|fail=0|received=1422 B|sent=1182 B
AGLIOUSB|WIPE|11 wipes of what was read|25 refused, a packet waiting
```

A run takes about 20 ms on the board. A tool that stops in the middle leaves
`AGLIOUSB|ABORT|at case N: the host went quiet or did not take the bytes` after three seconds, and the next Hello
starts a new run. A tool of another wire (another Wire.hpp, another aglio) gets no run: the board logs
`AGLIOUSB|HELLO|the host speaks shape 0x..., this board 0x27c3ad283613ddbc: no run` and the tool stops after its 20 s
with "board: no summary". A type whose size differs between the machines (a `long`) changes the shape too, so the
pin fails to compile on the machine where it differs; what the shape does not hold (an enumerator's meaning, a
unit) still shows only as a value mismatch.
