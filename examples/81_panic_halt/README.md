# 81_panic_halt

The debugging side of `Kvasir::Panic`. The default end reboots the chip; this image opts into the
halt: its `Panic::PanicReaction` is `OnPanic::Halt`, and its `Fault::FaultReaction` is `Fault::OnFault::Halt`
under a `Fault::HandlerFor<Kvasir::Fault::Options{.cleanUp = false}>` (the breakpoint loop, not the default panic
path; one hook form for every whole-image choice, `kvasir/Port/Hooks.hpp`). A panic records the cause and the site,
then stops on a breakpoint with the debugger attached. Which
fatal path runs is chosen from outside, by writing a number into `request` through the log
printer; `kvasir_bench.py crash` then reads the record and names it. `80_panic_reboot` is the
product side: the same paths, a handler of its own that reboots.

## What it shows

- **`Panic::OnPanic::Halt`**, named in one line:

  ```cpp
  template<>
  struct Kvasir::Panic::PanicReaction<Kvasir::Tag::User> {
      using type = Kvasir::Panic::OnPanic::Halt;
  };
  ```

  `Panic::record()` and `halt()` - `bkpt 5`, `bkpt 6` for a fault or
  a sanitizer report, `bkpt 7` for an unhandled interrupt. The core stops where the debugger sees
  it; the record in `.noInit` says why.
- **The record's site**: `raise()`'s caller, or for a library path (`abort`, `exit`,
  `__stack_chk_fail`, `operator new`, a sanitizer handler) the library function's caller - the
  line in *your* code. And its **detail**: an unhandled interrupt's exception number (IRQ = detail -
  16), `exit()`'s status.
- **A code path set off on a running board without halting it**: a `volatile` word the loop polls,
  written through the printer's control socket.
- **The boot report** (`Kvasir::Boot::Report<>` in the Startup list, before `main`): after the next reset the log names the panic that stopped the run.
  A bkpt that faults on the way out of the debugger's reset (always on the RP2040) is recognised
  by the fault handler as the panic's own stop and not reported as a second fault.

| request | path | `crash` says |
|---|---|---|
| 1 | `assert(zero != 0 && ...)` | assertion, at the assert's line |
| 2 | `std::abort()` | abort, at the call |
| 3 | `std::exit(7)` | abort, detail 7, at the call |
| 4 | 64 bytes past an 8-byte stack array | stack smash, in `smashStack()` |
| 5 | `1000 / zero` | RP2040: division by zero, in the SIO divider's wrapper (`divider.S`). RP2350: a UsageFault DIVBYZERO at that line (Kvasir sets CCR.DIV_0_TRP), the fault record and `bkpt 6` |
| 6 | `::operator new(16)` without `HEAP_SIZE` | allocation without a heap, at the call |
| 7 | I2C1's interrupt enabled and pended, no handler | unhandled interrupt, exception 40 = IRQ 24 (RP2040) / exception 53 = IRQ 37 (RP2350), no program site |
| 8 | `KVASIR_PANIC("requested over the probe: {}", 8)` | KVASIR_PANIC, at the call |

## Running it

```
python3 Kvasir_SDK/tools/kvasir_bench.py printer start test_examples/build 81_panic_halt_sanitize --jlink "<your J-Link>"
python3 Kvasir_SDK/tools/kvasir_bench.py flash test_examples/build 81_panic_halt_sanitize
# write 4 into `request` (its address: llvm-nm build/81_panic_halt_sanitize.elf | grep request)
python3 -c 'import sys; sys.path.insert(0, "Kvasir_SDK/uc_log/tools"); import uc_log_client as c; \
  from pathlib import Path; c.request(Path("test_examples/build/rtt_log/81_panic_halt_sanitize/control.sock"), \
  c.req_write([(0x2007978c, 4)]))'
python3 Kvasir_SDK/tools/kvasir_bench.py crash test_examples/build 81_panic_halt_sanitize
python3 Kvasir_SDK/tools/kvasir_bench.py reset test_examples/build 81_panic_halt_sanitize
```

## Wiring

None.

## Expected

`crash` after request 4 (Feather RP2350):

```
core halted ... in thread mode (a breakpoint or a debugger halted it)
the panic record in RAM (the first of 1 panic(s) since a boot line last reported one): stack smash,
  raised by the call before 0x100019fd  (anonymous namespace)::smashStack()  .../81_panic_halt/main.cpp
```

The log after the reset:

```
boot: 0.1.0+... reset cause: ...
the run before this one ended in a panic: stack smash, PC=0x100019fd, detail 0, at ... us (1 since the last report)
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
81_panic_halt: write 1..8 into `request` to set off a panic (...)
```

Without a debugger the breakpoint escalates to a HardFault and the fault handler's clean-up runs;
a product injects a handler instead (80_panic_reboot).
