# 101_bounded_wait

Bounded register waits, `Kvasir::Register::waitUntil` (`Kvasir_SDK/src/kvasir/Register/Wait.hpp`). The image
injects the `Panic` policy, so every converted chip wait of its own boot - the crystal, both PLLs, the resets -
already ran bounded; then it checks the bounds and policies one by one, and a timeout that panics across a reboot.
It judges itself: `WAIT|DONE|ok=..|fail=..`.

## What it shows

- **One line turns the chip packages' waits into bounded ones**, the late hook `template<> struct
  Kvasir::Register::WaitPolicy<Kvasir::Tag::User> { using type = Kvasir::Register::OnTimeout::Panic; };` before
  anything instantiates a chip wait (one hook form for every whole-image choice, the table in
  `kvasir/Port/Hooks.hpp`). Without it every converted site is the `while(!cond) {}` it was, byte for byte (checked on the RP2350
  and RP2040 examples, rp2350_template, samd21_bench, water_mix and psu302 release images).
- **Bounds**: `Bound::Polls<N>`, `Bound::Microseconds<Us, CpuHz>` (a datasheet time as polls at the chip's fastest
  clock: a slower clock only makes the real time longer, never shorter) and `Bound::Until<Clock>` (a caller's
  deadline, with a poll ceiling).
- **`Kvasir::Register::MicrosecondsBound<Us>`**: `Bound::Microseconds<Us, CpuHzCeiling<Tag::User>::value>`. The
  SDK's hook `CpuHzCeiling` is 0 until a chip package specialises it - each chip's `chip/WaitBounds.hpp` does, with
  the value in the specialisation (RP2350 266 MHz, RP2040 200 MHz from `Rp::ChipTraits::cpuHzCeiling`, SAM D21 48,
  C21 64, E5x 120, STM32F413 100). Without
  the specialisation a bound is the compile error "no chip package specialised Kvasir::Register::CpuHzCeiling<Tag::User>";
  the example static_asserts that the bound is `Bound::Microseconds` at the chip's ceiling.
- **Policies**: `OnTimeout::Report` (the caller gets a `WaitResult`), `Count` (counts, carries on - safe in a RAM
  function), `Panic` (`Panic::Cause::timeout`, the polled register's address as the detail).
- **A deterministic timeout on real silicon**: the chip StartUp holds SPI1 in reset, so `RESETS.RESET_DONE.spi1`
  never sets.

## Wiring

None.

## Expected log

Feather RP2350, `101_bounded_wait_sanitize` (2026-10-04; then `kvasir_bench.py ub` = 0):

```
WAIT|CHECK|already true: 1 poll|ok
WAIT|never true|66500 polls|3638µs (500us at the ceiling clock, x2 margin)
WAIT|CHECK|never true: polls bound|ok
WAIT|deadline, interrupts masked|7248 polls|2001µs
WAIT|CHECK|never true: TIMER deadline with interrupts masked|ok
WAIT|CHECK|Count policy|ok
WAIT|STEP|panic on RESET_DONE.spi1 (0x40020008), the next boot checks the record
boot: ... reset cause: watchdog_timer
the run before this one ended in a panic: register wait timed out, PC=..., detail 1073872904, at ... us (1 since the last report)
WAIT|PANIC|cause=register wait timed out|detail=0x40020008|expected 0x40020008
WAIT|CHECK|panic record: cause timeout, detail the register|ok
WAIT|DONE|ok=5|fail=0
```

Pico (RP2040): the same with 50 000 polls in 4720 µs, 4352 polls in 2002 µs, and RESET_DONE at 0x4000c008.
The 500 µs bound takes 3.6-4.7 ms in the sanitize images: 500 µs is converted at the ceiling clock (266 / 200
MHz) and 4 cycles a poll, and the real polls are slower - a bound ends late, never early.
