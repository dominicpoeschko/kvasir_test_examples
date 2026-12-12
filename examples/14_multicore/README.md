# 14_multicore

Both cores. Core 1 comes up from its own Startup list, runs a task worker and rings a
doorbell four times a second (on the RP2040, which has no doorbells, it writes a word into
the SIO FIFO instead). Core 0 posts work to it, gets the results through futures, counts
the rings from an interrupt and toggles the LED per ring. Both cores log. Builds for every
board, RP2350 and RP2040.

The rules (own, do not share; no chip-wide configuration from core 0 after launch; shared
data through `Kvasir::Atomic`; never wait unbounded on the other core) are in `main.cpp`'s
head; this is the smallest program that exercises the pieces.

## What it shows

- **`CORE1_STACK_SIZE 8k` in `CMakeLists.txt`.** Sizes core 1's stack and defines
  `KVASIR_MULTICORE`. `common/HWConfigCommon.hpp` keys on that define to select the per-core
  RTT log backend (one buffer per core and context) and TIMER0 as the log clock. SysTick is
  per core and cannot be read from the other one, which is why this example's `Clock` is
  TIMER0.
- **`Kvasir::Startup::SecondaryCore<&core1Main, ...>`.** Core 1's Startup list. Everything
  in it belongs to core 1: init steps run there, ISRs go into core 1's vector table. Listed
  last in core 0's list, it is launched after core 0's own entries and `main()` starts with
  both cores configured. `LaunchTimeout<Clock, LaunchTimeoutMs>` bounds the wait (a count
  of milliseconds: a `std::chrono` duration is not a structural type, so it cannot be a
  template argument).
- **A fault handler for core 1** on core 1's stack, with a reserve smaller than the stack.
- **`Kvasir::Multicore::TaskQueue`.** `post(lambda)` on core 0 returns a `Future`; core 1
  runs the lambda from `poll()` (or `run()` as a dedicated worker). Captures and results are
  trivially copyable and size-limited; there is no heap. `waitUntil(deadline)` is the bounded
  wait, because the other core may be halted by a debugger or a fault. With
  `OverflowPolicy = OverflowPolicyIgnore` in the config a full queue returns an invalid
  `Future` (the default policy asserts); both post sites check `valid()` and log a warning.
- **`Kvasir::Sio::Doorbell<N>`** and **`DoorbellIrq<N, F, priority>`**: core 1 rings,
  core 0 takes the `sio_bell` interrupt (RP2350). On the RP2040 the same heartbeat is a word
  in the SIO FIFO and core 0 takes it with **`Kvasir::Sio::FifoIsr<F>`**; the example picks
  one of the two at compile time from the chip variant.
- **`Kvasir::Sio::cpuId()`**, and logging from core 1 (the printer shows buffer 2 or 3 on
  those lines).
- **The work is over a `constexpr` table** with a `constexpr` checksum: the expected answer
  is known at build time, so core 1's result is checked, and there is no table that core 1
  could see half filled.

## Where the stacks live

- **Core 0's stack** is at the top of `ram`. **Core 1's** is the `.stack1` section in `ram`, `CORE1_STACK_SIZE` bytes,
  filled with a pattern at launch (`stackHighWater()`).
- **On the RP2040, `ram` is SRAM0..3** (256 KiB, striped word by word over the four banks). SRAM4 and SRAM5 (4 KiB
  each, not striped, datasheet 2.6.2) are outside it and hold nothing unless an image asks for them.
- **`14_multicore_scratch`** (RP2040 trees only) is this source with `CORE1_STACK_PLACEMENT scratch`, which puts
  core 1's stack at the bottom of SRAM4, and `SCRATCH_BANKS`. With that, `[[KVASIR_CORE1_CODE]]` copies `core1Main`
  into SRAM4 and `[[KVASIR_CORE0_BSS]]` puts `rings` in SRAM5. The stack is 3k there because stack and code share the
  4 KiB bank. util.cmake refuses a stack bigger than the bank, or `scratch` on a chip without one, at configure time.
  Without `SCRATCH_BANKS` the attributes are empty and the image is the same as this one.
- **Both are opt-in.** `192_scratch_bank_contention` measures what they buy: nothing while core 0 is idle, 2.4 % for
  a memory-bound kernel on core 1 against a memset on core 0, 0.35 % with a DMA copy on top. A handler in SRAM5 enters
  no more evenly than one the XIP cache keeps hot.

## Wiring

None.

## Expected log

```
hello from core 1
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
14_multicore: core 0 up, core 1 running: true, stack 8192 bytes
round 1: core 1 says checksum 0x1a2b3c4d (3us round trip), expected 0x1a2b3c4d (match), 4 rings so far, core 1 stack high water 412 bytes
this line was logged by core 1
```

The LED toggles four times a second, once per ring, driven by core 1's rings and core 0's
pin.
