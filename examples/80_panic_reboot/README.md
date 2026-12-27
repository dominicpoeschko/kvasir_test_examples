# 80_panic_reboot

Every fatal path once, each ending in a reboot, and every next boot saying which one it was. A
tour across boots: boot *k* checks the panic boot *k-1* recorded against the cause it set off,
then sets off the next one. The last boot prints the tally.

## What it shows

- **The hooks' role names**: `Panic::PanicReaction`, `Panic::FatalStartReaction`, `Fault::HandlerFor<Kvasir::Fault::Options{.cleanUp =
  false}>`; one hook form for every whole-image choice, the table in `kvasir/Port/Hooks.hpp`.
- **`Kvasir::Panic`** (`kvasir/Runtime/Panic.hpp`): one end for every fatal path - `assert`,
  `abort()` and `exit()`, a smashed stack (`__stack_chk_fail`), a division by zero, `new` without a
  heap, an unhandled interrupt, a fatal sanitizer report, a fault (`Fault::HandlerFor`'s default reaction
  `Fault::OnFault::Panic`), `KVASIR_PANIC`, a failed `FMT_ASSERT` and `std::terminate()`.
- **`std::terminate`, the SDK's in every image** (`kvasir/StartUp/Runtime/Cxx.hpp`): libc++ calls it on its unreachable
  paths (a `noexcept` function left, `std::visit` of a valueless variant, a library's error end) and the freestanding
  libc++ defines none. The SDK's is the abort panic (the default terminate handler is `std::abort`) at its caller's
  site; an application defines no `std::terminate` of its own.
- **`fmt::assert_fail`, the SDK's end of a failed `FMT_ASSERT`** (`kvasir/StartUp/Runtime/PanicEntry.hpp`): the cross
  build defines `FMT_ASSERT` (remote_fmt's CMakeLists, every TU, whatever `NDEBUG` says) to call fmt's reporter with
  the condition's text, and only fmt's library object, which no firmware links, would define it. The SDK defines it
  where the log brought fmt into main's TU (`FMT_VERSION`): `assert()`'s end - the `libc/libc++ assert(...)` line,
  then the assertion panic at the site of the function that failed its check (`setOff` here; inside fmt it would be
  fmt's function, e.g. `to_unsigned` of a negative value). Not in `release` (no log, no fmt): there the step is a
  `SKIP`.
- **The application's handler**, injected like a critical-section policy:

  ```cpp
  struct RebootOnPanic {
      [[noreturn]] static void operator()(Kvasir::Panic::Info const& info) {
          Kvasir::Panic::record(info);   // the next boot's log names it
          Kvasir::Bootrom::reboot();
      }
  };
  template<>
  struct Kvasir::Panic::PanicReaction<Kvasir::Tag::User> {
      using type = RebootOnPanic;
  };
  ```

  It runs with the interrupts masked and maybe on a broken stack: it records and reboots,
  nothing else. Each path logs its own line before it panics.
- **What every fatal path does first, `Panic::FatalStartReaction`** (a late hook): the outputs off before
  anything else - before the path's log line, which with `LossPolicy::Counted` may wait up to
  250 ms for the printer, and before the handler. Register writes only, from any context, safe
  to run again:

  ```cpp
  struct OutputsOff {
      static void operator()() { apply(clear(HW::Pin::led{})); }   // a product: Startup::SafeStateOf<Startup> (157)
  };
  template<>
  struct Kvasir::Panic::FatalStartReaction<Kvasir::Tag::User> {
      using type = OutputsOff;
  };
  ```

  The example turns the LED on before each step and counts the starts in `.noInit`; the next boot
  checks that the start ran before the handler: `fatal starts=2` on every path - `beginFatal()`
  before the line, and the dispatch again after interrupts are masked (on the fault path the
  dump's `beginFatal()`, then the dispatch of the panic `Fault::OnFault::Panic` raises).
- **The record** (`Panic::lastPanic`, CRC-checked in `.noInit`, every image's): the cause, the **site** - for a library
  path (`exit`, `abort`, `__stack_chk_fail`, `operator new`, a sanitizer handler) the caller's
  address, not the library function's - and a **detail**: an unhandled interrupt's exception
  number (IRQ = detail - 16), `exit()`'s status - and a **time**: the chip's free-running microsecond counter when the
  record was written (`Kvasir::Port::FreeRunningUs`, a chip hook in `kvasir/Port/Hooks.hpp`; RP: the TIMER, counting
  from its release in that boot, so every boot starts again near 0). Each step reads the same counter right before it
  sets its panic off (`.noInit`); the next boot checks the record's time lies after it, less than 2 s later (`time=`,
  `... us after the set-off`; a path whose log line waits for the printer takes longer). A chip without the hook
  records 0 and its boot line names no time.
- **`Kvasir::Boot::logBoot()`** at the next boot prints it with the version, the reset cause and
  a fault frame if there was one: `the run before this one ended in a panic: <cause>, PC=..., detail ..., at ... us`.
- **`PM::resetCause()`**: a tour boot is a watchdog reboot; anything else (a flash, a power-on, a
  debugger reset) starts the tour over.

| step | set off by | cause recorded |
|---|---|---|
| 0 | `assert(false)` | assertion |
| 1 | `std::abort()` | abort |
| 2 | `std::exit(3)` | abort, detail 3 (checked: a different detail is a FAIL; with newlib too) |
| 3 | 64 bytes written past an 8-byte stack array | stack smash (site: the smashing function) |
| 4 | `1000 / zero` | division by zero on the RP2040 (the SIO divider's wrapper calls `__aeabi_idiv0`); **fault** on the RP2350 (UsageFault DIVBYZERO: the M33 divides in hardware, and Kvasir's fault setup sets CCR.DIV_0_TRP) |
| 5 | `::operator new(16)` without `HEAP_SIZE` | allocation without a heap |
| 6 | the I2C1 interrupt enabled and pended, no handler | unhandled interrupt, detail = I2C1's exception number |
| 7 | `__builtin_unreachable()` reached | undefined behaviour - **sanitize variant only** |
| 8 | `udf #0` | fault (the fault frame is logged too) |
| 9 | `KVASIR_PANIC("tour step {}: on purpose", 9)` | KVASIR_PANIC |
| 10 | `FMT_ASSERT(zero != 0, "on purpose")` | assertion (site: the function with the `FMT_ASSERT`) - **log variants only** |
| 11 | `std::terminate()` | abort (site: the caller of `std::terminate`) |

A step that has no path on this core or build is logged as `PANIC|SKIP` and not counted as a
failure.

## Running it

Flash `80_panic_reboot_sanitize` (or `release_log`; `release` runs the tour without a word) and
read the log: the tour takes about two seconds. Again: flash again, or reset it from the debugger.
With a log printer attached, use one that knows announced resets:
`Kvasir::Bootrom::reboot()` tells it to stay off the chip while it reboots - on the RP2040 a probe
access during the reset makes the J-Link recover the chip through the Rescue DP, and the boot ROM
then stays in its safe loop. So the tour's first step waits up to 3 s for a printer to listen: a
flash or reset by the printer starts the first boot while its J-Link is still reconnecting (without
a printer the tour starts 3 s late).

Through a Kvasir probe (a `--backend probe` printer, Pico 2 W, 2026-12-06): the probe holds DHCSR.C_DEBUGEN while a
printer uses the target, also behind a reset by the line (whose cold reset clears it), so a tour started by
`kvasir_bench.py reset --line` answers 12 of 12 announced resets (3 of 3 tours). Before the probe held the bit: 0 of
12 - the firmware announces only with C_DEBUGEN set, every step rebooted unannounced.

## Wiring

None.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
boot: 0.1.0+... reset cause: ...
80_panic_reboot: reset cause ...: the tour starts (12 steps)
PANIC|STEP|0|assert(false)|expecting assertion
assertion failed ...
board: ...
boot: 0.1.0+... reset cause: watchdog_timer
the run before this one ended in a panic: assertion, PC=0x1000..., detail 0, at 177290 us (1 since the last report)
PANIC|CHECK|0|assert(false)|assertion|ok|PC=0x1000...|detail=0|count=1|fatal starts=2|time=177290 us|50 us after the set-off
PANIC|STEP|1|std::abort()|expecting abort
...
...
PANIC|STEP|10|a failed FMT_ASSERT (fmt::assert_fail)|expecting assertion
libc/libc++ assert(zero != 0) main.cpp:222
board: ...
the run before this one ended in a panic: assertion, PC=0x10003afb, detail 0, at 1579952 us (1 since the last report)
PANIC|CHECK|10|a failed FMT_ASSERT (fmt::assert_fail)|assertion|ok|PC=0x10003afb|detail=0|count=1|fatal starts=2|time=1579952 us|40 us after the set-off
PANIC|STEP|11|std::terminate()|expecting abort
board: ...
the run before this one ended in a panic: abort, PC=0x1000..., detail 0, at ... us (1 since the last report)
PANIC|CHECK|11|std::terminate()|abort|ok|PC=0x1000...|detail=0|count=1|fatal starts=2|time=... us|... us after the set-off
PANIC|DONE|ok=12|failed=0|skipped=0                                 (sanitize; release_log: ok=11, skipped=1 - no UB step)
```

The times (Feather, sanitize, 2026-10-23): step 0's panic at 177 ms of its boot (the tour's first step waits for the
printer only as long as it takes), steps 1-10 at 1.57..1.59 s (each tour boot first waits for the printer that heard
the reboot), 25..185 us after the set-off (the fault steps' dump is the 168/185). The TIMER starts again in every boot
(the reboot's watchdog reset runs the RESETS stage), so the times do not add up across the tour. The Pico: 452 ms,
then 1.84..1.86 s, 41..250 us after the set-off.

On the Feather RP2350 and the Pico (sanitize, `kvasir_bench.py ub` = 0): `ok=11|failed=0|skipped=0`,
`fatal starts=2` on all eleven steps (2026-10-21, with the FMT_ASSERT step; 2026-10-19 it was 1 before the dispatch ran
the start too); 2026-10-24 on the Feather with the `std::terminate` step: `ok=12|failed=0|skipped=0`, its PC
`setOff`'s call (`0x10003b7d`). The fault step's record has the exception number as its detail: 3 (HardFault) on the Pico, 6
(UsageFault) on the Feather. The FMT_ASSERT step's PC is `setOff`'s line with the macro (Feather `0x10002dc3`, Pico
`0x10002b8b`, `main.cpp:222`).

Lines written in the last milliseconds before a reboot can be missing from the log (RTT drops
what nobody reads in time); the tally counts on the device. `PC` symbolised: `llvm-addr2line -f
-C -e build/80_panic_reboot_sanitize.elf <PC - 2>`.
