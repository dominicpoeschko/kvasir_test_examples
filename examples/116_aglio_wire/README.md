# 116_aglio_wire

aglio - the reflection-based binary serializer every Kvasir firmware already has through uc_log - as a
small command protocol: plain structs as the schema, every kind of type aglio serializes, aglio's packager
framing them with the SDK's CRC engine into a fixed-capacity buffer, and what the decoder does with a damaged
byte stream. It judges itself: one line per check, then `AGLIO|DONE|ok=..|fail=..`.

## What it shows

- **Structs are the schema.** `Wire::SetLed{Mode, Rgb, std::chrono::milliseconds}` and the rest are plain
  aggregates with a defaulted `operator==`; glaze's reflection finds the members. No macro, no description,
  no registration.
- **Every type kind aglio serializes**, each one round-tripped: `bool`, every integer width, `float`, `double`,
  enums, nested structs, `std::array`, `std::tuple`, `std::pair`, `std::chrono` durations, `std::optional`,
  `std::expected<T, E>` (`Response::result`, a `Fault` on the error side), `std::variant` (the request: its
  index is the command), and Kvasir's `StaticVector`, `StaticString`, `StaticMap` and `StaticSet` as
  length-prefixed ranges.
- **A variant with the same type twice.** `Answer = std::variant<Ack, Ack, SensorReport, Status>`: Ping and
  SetLed both answer with `Ack`, the index says which. An `Ack` sent as alternative 1 decodes as alternative 1.
  aglio serializes each alternative *type* in one out-of-line function, so the second `Ack` costs no code.
- **Fixed sizes at compile time.** `aglio::serialized_size_v<T, Size_t>` for a type whose encoding never
  varies (`SetLed` is 12 bytes, `Numbers` 43 although the struct is larger with its padding); a type with a
  range, an optional or a variant has none (`static_assert`s at the top of main.cpp).
- **Worst cases at compile time.** `aglio::max_serialized_size_v<T, Size_t>`: a range with a static capacity
  (`StaticString<16>`, `StaticVector<Sample, 8>`, `StaticMap`, `StaticSet`) has a largest encoding, and so has every
  request and response; `Packager::require_always_fits<Wire::Response>()` proves the largest frame
  (`max_packed_size`, `FrameOverhead` + the body) fits `MaxFrameSize` - a response that grew past it fails to build,
  naming both sizes. At run time a full `SensorReport` serializes to exactly its bound (`AGLIO|WORST`).
- **The bytes themselves**, against a golden written out by hand: little endian, no padding, a variant's index
  in one byte, a range's length in `Size_t` (here `std::uint16_t`) before its elements, an optional as a bool
  and the value if there is one.
- **Truncation and malformed input.** Every encoding cut at every length short of the whole is refused (no read
  past the end, no half value accepted); so are a variant index past the last alternative, nine elements into a
  `StaticVector<_, 8>` and seventeen characters into a `StaticString<16>`.
- **The packager.** `aglio::Packager<Protocol>` with a start marker (`0x55AA`), a length, a CRC-16/IBM-3740 from
  `Kvasir::Crc::Calc<Kvasir::Crc::Crc16Ccitt<>>` and a `MaxSize`, packing into `Kvasir::StaticVector<std::byte, N>`:
  a fixed-capacity buffer is written in place (`resize_and_overwrite`), and a package that does not fit is
  refused with the buffer left as it was.
- **A receive loop.** Junk and a start marker with nothing behind it, then three packages, the second with a
  flipped CRC bit, arriving in two reads with the cut inside the third: `unpack`, drop what it consumed,
  repeat. The first package comes out of the first read, the damaged one is skipped, the third comes out once
  the rest has arrived (`NeedMoreData` in between), nothing is left over.
- **A decoded struct in the log.** uc_log formats every reflected struct by its member names
  (`aglio/remote_fmt.hpp`): `UC_LOG_I("{}", setLed)`, enums by name, durations with their unit.
- **A frame built by the compiler.** `Packager::pack` and `unpack` run in constant evaluation as they run on the
  board: `cannedFrame` is a `constexpr Kvasir::StaticVector<std::byte, 32>` packed from a `constexpr` request - start
  marker, length and both CRCs from `Kvasir::Crc::Calc` - so the frame is constant data in flash. `static_assert`s
  check its length and start marker, that it unpacks to the request, and that a flipped bit is refused, all before
  there is an image. On the board the same request packed at run time gives the same 21 bytes
  (`AGLIO|CONSTEXPR`).
- **What it costs**: one `SetLed` packed and unpacked (a 21-byte package with its CRC), in cycles.
- **The schema as one number.** `aglio::shapeHashV<Size_t, Request, Response>`: the wire shape of the whole
  protocol (widths, member names, variant alternatives in order, the count type, aglio's `wireFormat`), the same
  from gcc and clang. No type names and no capacities: `static_assert`s show `StaticString<16>` and
  `StaticString<64>` hash alike, so do `Ping` and `Ack` (both `{sequence: u32}`), and `ReadSensors` does not.
- **A preamble.** `aglio::Preamble<"KvW1">`: what each end says first - 4 bytes of magic, then the schema hash,
  built by the compiler (`Hello::bytes(schema)`). `check` tells the same schema, another schema of the same
  protocol (an update would fix it) and something foreign; `mayBe` sniffs a protocol from its first bytes
  (`AGLIO|PREAMBLE`).
- **Fixed bytes and borrowed bytes.** `Chunk{aglio::Constant<"CH">, offset, aglio::BytesView<32>}`: the tag is two
  bytes on the wire with no count (anything else is refused), the data is read as a view into the frame - no
  copy, no buffer in the message (`max_serialized_size_v<Chunk>` = 2 + 4 + 2 + 32).
- **Strict framing.** `Packager::take` for a reliable stream (USB, TCP): a frame at the front, or why not -
  `needMore` with the bytes it needs (`wanted`: the header's size until the header is there, then the frame's; at
  every one of the 36 cuts), `tooLong` from a header alone that announces more than `maxSize` (which caps the whole
  frame), `malformed` for a flipped bit. Packed into caller memory with `aglio::SpanBuffer`, checked against
  `Packager::packedSize` (`AGLIO|TAKE`).
- **A whole buffer is one value**: `aglio::encode` / `decode` (a byte too many is refused) and, at compile time,
  `aglio::bytesOf` (`AGLIO|CODEC`).
- **The receive side written once.** `aglio::Inbox<Packager, StaticVector<std::byte, 40>>`: the preamble and three
  requests arrive 7 bytes per read straight into the inbox's room (`writable` + `commit`); the preamble is read by
  hand (`pending`, `consume`), the requests come out with `take`. The last frame stays pending - a `BytesView` in it
  valid - until the next call, or until `release()` drops it at once (as the example does after the last one). A 27-byte frame into a 16-byte inbox is `tooLong` at once, not a wait for bytes that
  cannot come (`AGLIO|INBOX`).

## Wiring

None.

## Expected log

`116_aglio_wire_sanitize` judges (then `kvasir_bench.py ub` = 0); the cycles are from
`116_aglio_wire_release_log`. Pico 2 W, 2026-11-13 (sanitize: `ok=33|fail=0`, 0 UB reports; first run
Feather RP2350, 2026-10-08):

```
116_aglio_wire: aglio's serializer and packager, CRC-16/IBM-3740 framing
AGLIO|TYPE|Numbers|43 B|equal:true|truncations refused:43/43|ok      (12 lines, one a value)
AGLIO|TYPE|Response/Fault|7 B|equal:true|truncations refused:7/7|ok
AGLIO|INDEX|Ack as alternative 1 decodes as alternative 1|ok
AGLIO|GOLDEN|SetLed|[0x01, 0x03, 0x10, 0x20, 0x30, 0xf4, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00]|ok
AGLIO|GOLDEN|SetName+optionals|[0x04, 0x00, 0x6c, 0x61, 0x6d, 0x70, 0x01, 0x34, 0x12, 0x00]|ok
AGLIO|MALFORMED|variant index 7:refused|9 into 8 samples:refused|17 into 16 chars:refused|ok
AGLIO|STREAM|48 B in 2 reads|packages:2 (1 after the first read)|NeedMoreData:2|left:0 B|ok
AGLIO|DECODED|@TYPENAME(Wire::SetLed){mode: breathe, color: @TYPENAME(Wire::Rgb){r: 1, g: 2, b: 3}, period: 2000ms}
AGLIO|PACK|too small refused:true|buffer untouched:true|status packed:63 B|ok
AGLIO|WORST|SensorReport 67 B of 67 B bound, its frame 81 B of the Response's 91 B (MaxSize 200)|ok
AGLIO|CONSTEXPR|21 B frame packed by the compiler|same as packed here:true|unpacks:true|ok
AGLIO|PREAMBLE|schema 0xffd38671c61e8f4c|same:true|other schema:true|foreign:true|prefix sniff:true|ok
AGLIO|TAKE|36 B frame|needMore at 36 of 36 cuts|data a view into the frame:true|tooLong from the header:true|malformed:true|ok
AGLIO|CODEC|encode:true|decode:true|a byte too many refused:true|ok
AGLIO|INBOX|73 B in 11 reads of 7 into 40 B|preamble:true|requests:3|a 27 B frame into 16 B:tooLong|ok
AGLIO|COST|SetLed pack+unpack (21 B package)|10869µs for 1000|1630 cycles each|ok
AGLIO|REPORT|@TYPENAME(Wire::SensorReport){uptime: 123456789µs, samples: [...], ...}
AGLIO|DONE|ok=37|fail=0
```

The PREAMBLE, TAKE, CODEC and INBOX lines ran on the Pico 2 W, 2026-12-04 (sanitize: `ok=37|fail=0`, 0 UB
reports; again on 2026-12-04 with the log read through the kvasir_probe after its stage-3 firmware, ok=37, 0 UB
reports); the board's schema hash equals the one gcc and clang compute on the host for the same types. Flash of the four checks (text):
+4.3 KB release_log, +8.2 KB sanitize (Pico 2 W 37384 -> 41688 / 63420 -> 71644; Pico 38596 -> 43060 /
66160 -> 74672), most of it the checks' own cut loops and lines; compiling main.cpp +0.7 s (12.0 -> 12.7 s).

Cycles per pack + unpack of the `SetLed` package on the Pico 2 W (M33, 150 MHz), 2026-11-13: 1630 (release_log), 7215
(sanitize). Built for the Pico (RP2040), not run there yet.
