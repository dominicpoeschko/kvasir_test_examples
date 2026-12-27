# 111_ram_image_check

A `RAM_ONLY` image that checks its own code while it runs: `Kvasir::ImageCheck` (`kvasir/Runtime/ImageCheck.hpp`) on a
RAM image. `102_flash_selfcheck` is the flash counterpart. With `IMAGE_CRC` on a `RAM_ONLY` image the build's
descriptor covers what must not change in SRAM - the vector table, the code, the constants, the RAM functions - and
leaves `.data` out. Then it shows what a stray write into a constant does to the check: one bit of the constant read
flipped by the checker's test hook, then read as it is again. It judges itself: `RAMIMAGE|DONE|ok=..|fail=..`.

## What it shows

- **`RAM_ONLY` and `IMAGE_CRC` together** in `add_example` (forwarded to `kvasir_executable_variants`):
  `cmake/tools/patch_image_crc.py` finds the descriptor in SRAM and covers the read-only sections there. The build
  says which: `image crc: 3 segment(s), 12742 bytes, crc 0x..., checked in RAM: .vectors .text (left out: .data)`.
- **What the descriptor's segments hold**: the vector table, code, a constant, a `KVASIR_RAM_FUNC_ATTRIBUTES`
  function (input section `.ramfunc`, which a RAM-only image links into `.text`) - and not `.data`, not the
  descriptor itself, not the RP2350's picobin block behind the vectors (`.after_vectors`; the chip's
  `kvasir_chip(IMAGE_CRC_EXCLUDE)`, because `picotool seal` rewrites it).
- **`Checker<Software<>, EveryTurn<1024>>`** in the Startup list: the default reader, plain memory. The RP flash
  readers (`Flash::UncachedRead`, `RpStream`) address the XIP window, not SRAM.
- **`.data` changes while the image runs** and the check stays ok.
- **A corruption**: one flipped bit of a constant is a corrupt pass, `consecutiveCorrupt()` counts them, the pass
  after them is an ok pass that ends the count. The bit is flipped by ImageCheck's test hook
  `IC::Test::corruptPasses(address, n)` (`KVASIR_IMAGE_CRC_TEST`, set for every variant of this example in
  test_examples/CMakeLists.txt): the Software backend reads the byte at the address with bit 0 flipped in each of the
  next n passes - the same CRC a pass over the image with that bit flipped in SRAM gets, through the same reader,
  CRC, compare and `MismatchReaction`.
- **`OnMismatch::PanicAfter<3>`**, the late hook `MismatchReaction` (`template<> struct
  Kvasir::ImageCheck::MismatchReaction<Kvasir::Tag::User> { using type = IC::OnMismatch::PanicAfter<3>; };`): each
  corrupt pass is one error line with its place in the row (a crit line only on
  the pass that ends the run - Kvasir_SDK `Runtime/Check.hpp`'s log levels); the third would be the
  panic (`Panic::Cause::imageCorrupt`). The example reaches the third only while a debugger has halting debug
  enabled (`ImageCheck::CoreDebug`: DHCSR.C_DEBUGEN, which the RP2350's M33 can read and the RP2040's M0+ cannot) -
  there the policy reports it and does not panic, because a debugger's software breakpoint is such a write.
- **The probe's halting-debug enable is not there from the start**: with the log printer on the Feather it was set at
  the image's first instruction, off from 4..14 ms and on again from 74..99 ms (measured 2026-10-06). The example
  waits until it has been on for 200 ms (at most 2 s) before the debugger step.

## Running it

```
python3 Kvasir_SDK/tools/kvasir_bench.py printer start test_examples/build 111_ram_image_check_sanitize --jlink "<your J-Link>"
python3 Kvasir_SDK/tools/kvasir_bench.py flash test_examples/build 111_ram_image_check_sanitize   # a RAM load
python3 Kvasir_SDK/tools/kvasir_bench.py wait-for test_examples/build 111_ram_image_check_sanitize 'RAMIMAGE\|DONE'
```

A RAM load: the flash is not touched, and a reset of the board boots what was in it before.

## Wiring

None.

## Expected log

RP2350 (Feather) under the log printer:

```
RAMIMAGE|SEGMENT|0|0x20000000|272
RAMIMAGE|SEGMENT|1|0x20000124|....
RAMIMAGE|SEGMENT|2|0x2000....|...
RAMIMAGE|DESCRIPTOR|segments=3|bytes=.....|crc=0x........
RAMIMAGE|CHECK|the build patched the descriptor|ok
RAMIMAGE|CHECK|every segment lies in SRAM|ok
RAMIMAGE|CHECK|the vector table is covered|ok
RAMIMAGE|CHECK|a constant is covered|ok
RAMIMAGE|CHECK|code is covered|ok
RAMIMAGE|CHECK|a RAM function is covered|ok
RAMIMAGE|CHECK|.data is left out|ok
RAMIMAGE|CHECK|the descriptor itself is left out|ok
RAMIMAGE|INFO|.after_vectors 0x20000110, 20 bytes
RAMIMAGE|CHECK|the block behind the vectors is left out|ok
image check: 3 segment(s), ..... bytes, crc 0x........
image check: pass 1 ok (crc 0x........)
RAMIMAGE|PASS|crc=0x........|turns=13
RAMIMAGE|CHECK|a pass over the running image, one 1 KiB chunk a turn, equals the descriptor|ok
RAMIMAGE|CHECK|.data changed, the pass is still ok|ok
image check: CRC 0x........, the image was built with 0x........: image corrupt (1 of 3 in a row, debugger attached: no panic)
RAMIMAGE|CHECK|one flipped bit of a constant: a corrupt pass|ok
image check: CRC 0x........, the image was built with 0x........: image corrupt (2 of 3 in a row, debugger attached: no panic)
RAMIMAGE|CHECK|the second corrupt pass in a row|ok
image check: CRC 0x........, the image was built with 0x........: image corrupt (3 of 3 in a row, debugger attached: no panic)
RAMIMAGE|CHECK|the third in a row under a debugger: reported, no panic|ok
image check: pass 6 ok (crc 0x........)
RAMIMAGE|CHECK|the bit put back: an ok pass, the count starts again|ok
RAMIMAGE|DONE|ok=15|fail=0
```

The three `image corrupt` lines are error lines (the run goes on under the debugger) and belong to the run. Without a probe (a UF2 load) the RP2350 logs
`RAMIMAGE|INFO|no debugger kept halting debug enabled for 200ms within 2s` and
`RAMIMAGE|SKIP|the third corrupt pass: ...` instead of the third: `ok=14`.

RP2040 (Pico): two segments (no picobin block: `RAMIMAGE|SKIP|nothing behind the vectors on this chip`), the corrupt
lines end in `(1 of 3 in a row)` / `(2 of 3 in a row)`, the third is skipped (the M0+ cannot ask for a debugger):
`RAMIMAGE|DONE|ok=13|fail=0`.

Run on the Feather (15/0) and the Pico (13/0) on 2026-10-06, sanitize, 0 sanitizer reports; the image went on
passing its own check afterwards (`ImageCheck::passes()` read over the probe: 969 a few seconds later).
