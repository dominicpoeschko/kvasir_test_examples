# 150_register_traits

`Kvasir::Register::RegisterTraits` - a register's facts and its whole-word access under a public name - and
`Kvasir::Register::Mmio`, the register layer's one raw access, and `Kvasir::Memory` on it for memory that is not a
register (here the boot ROM). It judges itself: `RTRAITS|DONE|ok=..|fail=..`.

## What it shows

- **`RegisterTraits<R>`** (`kvasir/Register/Utility.hpp`) for `R` = a register's `Addr`, one of its `FieldLocation`s
  or an `Action` on it gives the same `address`, `RegType`, `writeIgnoredIfZeroMask` / `writeIgnoredIfOneMask`,
  `allBitsSetMask`, `mustSupplyMask`, `readHasSideEffect`, `writeOnlyRegister`, `writeBackActsMask`, `Mode`, and
  `read()` / `write()` of the whole word (always inlined, a RAM function may use them). static_asserts check the
  three forms against each other; the log line shows RESETS.RESET_DONE's facts. RESET_DONE is RESET + 8 (RP2040
  datasheet 2.14.3 Table 202, RP2350 datasheet 7.5.3 Table 566), also a static_assert.
- **A register picked at run time**: a fold over the candidate register types that calls
  `RegisterTraits<typename Reg::Addr>::read()` on the match - one word load, no cast, the host mock sees it. The index
  goes through an empty `asm` so the compiler cannot fold the choice; each pick is judged against `readWhole()` of the
  same register (RESET and RESET_DONE do not change while main runs).
- **`Register::Mmio<T>::load(address)`** (`kvasir/Register/Mmio.hpp`) is what `RegisterTraits::read()`,
  `readWhole`, `Register::Array` and the RP alias seam call: the only `reinterpret_cast` and the only mock branch of the
  register layer. Judged: the same word as `RegisterTraits::read()`.
- **`Register::Identity`, `identityOfAccess`, `masksMatchFields`**: the generated write-ignored masks of RESETS.RESET
  (every field read-write: identity `none`) and RESET_DONE (every field read-only: identity `zero`) follow from their
  fields - static_asserts over `Register::fieldMasks<R>` (the SDK view over the generated `fields`).

- **`Kvasir::Memory::load<T>` / `store<T>` / `loadWords`** (`kvasir/Register/Memory.hpp`): flash and XIP windows,
  OTP and NVM rows, ROM tables, calibration words, read as plain words of a width through `Mmio` - always inlined
  (a RAM function with XIP off may use them; `tests/ram_funcs` CASE 10) and seen by the host mock
  (`tests/memory_tests.cpp`). Not for registers: those stay on the field API. Here the boot ROM's fixed locations:
  the magic at 0x10 is `'M'`, `'u'`, `0x01` on the RP2040 (RP2040 datasheet 2.8.3 Table 164) and `'M'`, `'u'`,
  `0x02` on the RP2350 (RP2350 datasheet 5.4.1 Table 464), judged; the version byte at 0x13 and the first table
  pointer at 0x14 are logged. Three `loadWords` words from 0x10 are judged against the byte and halfword loads
  (little-endian).

## Wiring

None.

## Expected log

Feather RP2350, `150_register_traits_sanitize`, flashed by the printer (2026-10-18; `kvasir_bench.py ub` = 0):

```
RTRAITS|RESET_DONE|address=0x40020008|bytes=4|writeIgnoredIfZero=0xffffffff|writeIgnoredIfOne=0x00000000
RTRAITS|RESETS|RESET=0x1fcf393f|RESET_DONE=0x0070c6c0
RTRAITS|PICKED|which=0|word=0x1fcf393f
RTRAITS|CHECK|picked RESET at run time is readWhole(RESET)|ok
RTRAITS|PICKED|which=1|word=0x0070c6c0
RTRAITS|CHECK|picked RESET_DONE at run time is readWhole(RESET_DONE)|ok
RTRAITS|CHECK|Mmio::load(address) is RegisterTraits::read()|ok
RTRAITS|CHECK|RegisterTraits::read() is readWhole(FULLREGISTER)|ok
RTRAITS|ROM|magic=0x4d 0x75 0x02|version=2|first pointer=0x7cd4
RTRAITS|CHECK|Memory::load: the boot ROM magic is 'M', 'u', the chip's byte|ok
RTRAITS|ROM|words=0x0202754d 0x00757cd4 0x43280035
RTRAITS|CHECK|Memory::loadWords: the words hold the byte and halfword loads (little-endian)|ok
RTRAITS|DONE|ok=6|fail=0
```

Pico (RP2040), the same day, ub = 0: `address=0x4000c008`, `RESET=0x01f3cc9f|RESET_DONE=0x001c3360` (which blocks are
out of reset depends on the image), `RTRAITS|ROM|magic=0x4d 0x75 0x01|version=3|first pointer=0x007a`,
`RTRAITS|ROM|words=0x0301754d 0x00c4007a 0x0000001d`, the same checks, `RTRAITS|DONE|ok=6|fail=0`.
