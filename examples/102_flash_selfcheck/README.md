# 102_flash_selfcheck

The firmware checks its own flash image: `Kvasir::ImageCheck` (`Kvasir_SDK/src/kvasir/Runtime/ImageCheck.hpp`). The
build writes the image's segments and their CRC-32 into a descriptor in flash (`IMAGE_CRC`,
`Kvasir_SDK/cmake/tools/patch_image_crc.py`); a software pass paced by the main loop and a DMA stream pass each
compute the CRC and compare. It judges itself: `IMAGE|DONE|ok=..|fail=..`.

## What it shows

- **`IMAGE_CRC`** in `add_example` (forwarded to `kvasir_executable_variants`): the descriptor
  (`kvasir/Util/ImageDescriptor.hpp`, 76 bytes after `.rodata`) and the post-link step that fills it with exactly
  the records of `<name>_flash.hex` - what J-Link programs and the log printer checks - minus the descriptor's own
  bytes. Without the option nothing of it is in an image (release images byte-identical, checked).
- **`Checker<Software<16, Kvasir::Flash::UncachedRead>, EveryTurn<1024>>` in the Startup list**: one 1 KiB chunk
  per `Hook::MainLoop` turn, read through the uncached XIP window (`Kvasir::Flash::uncached`: 0x13000000 on the
  RP2040, 0x14000000 on the RP2350).
- **`Checker<RpStream<Dma, ch0>>`** (`chip/rp_common/ImageCheck.hpp`): the XIP stream FIFO into a DMA channel with
  the CRC sniffer on it, no CPU per byte; `runPass()` for a whole pass.
- **The printer's number**: the same segments with the descriptor's bytes is the printer's "build" in its
  `firmware matches` line; the example logs it as `IMAGE|PRINTER|build=...`.
- **The mismatch reaction**, the late hook `MismatchReaction` (`template<> struct
  Kvasir::ImageCheck::MismatchReaction<Kvasir::Tag::User> { using type = IC::OnMismatch::Call<&Collect::mismatch>; };`;
  `OnMismatch::Log` by default, `OnMismatch::Panic` in a field image) and, with `KVASIR_IMAGE_CRC_TEST` (debug, sanitize), `Test::corruptNextPass()`: one flipped byte makes a
  corrupt pass, the next one is clean.
- **The uncached window leaves the XIP cache alone**: the cache's access counter grows by at least a word per word
  more in a pass through the cached window than through the uncached one.
- **The default `OnMismatch::Log` is not a fatal path**: step 4b calls it directly (an error "image corrupt" line, on
  purpose; crit is only for a path that ends the run); a counting `Kvasir::Panic::FatalStartReaction` stays where it was - its line neither switches outputs
  off nor puts the log into panic mode (before, every corrupt pass did both). `OnMismatch::PanicAfter<N>` starts the
  fatal path before its line on the N-th pass only (host test `kvasir_test_image_check_fatal`).
- **The boot report** (`Kvasir::Boot::Report<>` in the Startup list) before `main` and its banner.

## Wiring

None.

## Expected log

Feather RP2350, `102_flash_selfcheck_sanitize` (2026-10-04; `kvasir_bench.py ub` = 0):

```
IMAGE|DESCRIPTOR|segments=2|bytes=18608|crc=0xb6361960
IMAGE|SEGMENT|0|0x10000000|...
IMAGE|SEGMENT|1|0x10004...|...
IMAGE|CHECK|the build patched the descriptor|ok
image check: 2 segment(s), 18608 bytes, crc 0xb6361960
image check: pass 1 ok (crc 0xb6361960)
IMAGE|PASS|software|crc=0xb6361960|10245µs|turns=19
IMAGE|CHECK|software pass, one 1 KiB chunk a turn, equals the descriptor|ok
IMAGE|PASS|stream|crc=0xb6361960|683µs|dropped=0
IMAGE|CHECK|stream pass equals the descriptor|ok
IMAGE|PRINTER|build=a18ff5f8
IMAGE|MISMATCH|got=0x107b3ac0|want=0xb6361960
IMAGE|CHECK|a flipped byte: corrupt, the policy called once with the computed CRC|ok
IMAGE|CHECK|the next pass is clean again|ok
image check: CRC 0x..., the image was built with 0x...: image corrupt        (error, on purpose: step 4b)
IMAGE|CHECK|the default Log policy's line does not start a fatal path|ok
IMAGE|CACHE|cached_pass_accesses=1019318|uncached_pass_accesses=941714|words=4652
IMAGE|CHECK|the uncached window leaves the XIP cache alone|ok
IMAGE|DONE|ok=7|fail=0
```

(2026-10-17, with step 4b and the boot report first: Feather and Pico `ok=7|fail=0`, 0 UB.)

and the printer's own line, with the same number: `firmware matches 102_flash_selfcheck_sanitize_flash.hex (build
a18ff5f8, ...)`.

Pico (RP2040), the same image: 17 156 bytes in 2 segments, software pass 13 844 µs (17 turns), stream 1 883 µs,
`ok=6|fail=0` before step 4b (now 7), printer build = `IMAGE|PRINTER`, 0 UB.

`release_log` has no `KVASIR_IMAGE_CRC_TEST`: it logs `IMAGE|SKIP|corruption check` instead of the two flip checks
(`ok=5`).

## Run it

```
B=test_examples/build T=102_flash_selfcheck_sanitize
JLINK_PROBE="Base Black" python3 Kvasir_SDK/tools/kvasir_bench.py printer start $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py flash $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py wait-for --timeout 40 $B $T 'IMAGE\|DONE'
python3 Kvasir_SDK/tools/kvasir_bench.py messages $B $T --grep 'firmware matches'   # == IMAGE|PRINTER|build
```

The SAM backend (`Kvasir::ImageCheck::SamDsu`, the DSU's CRC32 command) has no board here: it runs in psu_hmi (SAM
C21) - DSU = software = descriptor at every debug/sanitize boot - and in samd21_bench's `image` firmware (SAM D21).
