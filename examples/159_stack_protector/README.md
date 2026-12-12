# 159_stack_protector

The stack guard at the bottom of core 0's stack. `Kvasir::StackProtector` puts a 32-byte sentinel there
(`.stackProtector`, the first thing in the stack section) and checks it every main-loop turn; an overwritten sentinel
is a panic of its own cause, `Panic::Cause::stackOverflow`. A tour across the reboots the default fatal end makes:
boot 1 overwrites the highest sentinel word, boot 2 four words, boot 3 recurses deep into the stack but stops above the
guard, and checks the records of the two boots before.

## What it shows

- **`Kvasir::StackProtector`** (`Kvasir_SDK/src/kvasir/Runtime/StackProtector.hpp`): the sentinel, `turn()` in the
  main loop (or `turn()` as a `Hook::MainLoop` entry), and on a broken sentinel the crit line `stack overflow: N of 8
  StackProtector sentinel words at the stack bottom overwritten`, then the panic. Not an `assert`: it does not depend
  on `NDEBUG`.
- **The record**: cause `stack overflow` (16), **PC 0** - no program site: the check finds the damage a turn after it
  happened, wherever the loop is - and **detail = the sentinel words overwritten** (how deep the stack went into the
  guard). `__stack_chk_fail` is a different cause, `stack smash`, with its caller's PC (80_panic_reboot step 3).
- **A deep but intact stack**: frames down to ~500 bytes above the guard, no panic.
- **The boot report** at the next boot: `the run before this one ended in a panic: stack overflow, PC=0x00000000,
  detail N`.

The highest word goes first: the stack grows down onto the sentinel from above. A real overflow that runs past the
sentinel writes below the stack; on the RP2350 the core's stack limit (MSPLIM) faults first.

## Expected log

Feather RP2350 and Pico RP2040, sanitize, measured 2026-10-19:

```
STACKGUARD|STEP|0|the highest sentinel word overwritten
stack overflow: 1 of 8 StackProtector sentinel words at the stack bottom overwritten
...the run before this one ended in a panic: stack overflow, PC=0x00000000, detail 1, at ... us (1 since the last report)
STACKGUARD|CHECK|0|the highest sentinel word overwritten|stack overflow|PC=0x00000000|detail=1|ok
STACKGUARD|STEP|1|four sentinel words overwritten
...the run before this one ended in a panic: stack overflow, PC=0x00000000, detail 4, at ... us (1 since the last report)
STACKGUARD|CHECK|1|four sentinel words overwritten|stack overflow|PC=0x00000000|detail=4|ok
STACKGUARD|STEP|2|a deep recursion that stops above the guard
STACKGUARD|CHECK|2|a deep recursion that stops above the guard|no panic, 464 bytes above the guard at the deepest (...)|ok
STACKGUARD|DONE|ok=3|failed=0
```

(480 bytes on the Feather.) The `DONE` line repeats every 2 s.

## Running it

```
K=Kvasir_SDK/tools/kvasir_bench.py; B=test_examples/build; T=159_stack_protector_sanitize   # build_pico: the Pico
python3 $K printer start $B $T
python3 $K flash $B $T
python3 $K wait-for $B $T 'STACKGUARD\|DONE' --timeout 80
python3 $K ub $B $T
python3 $K printer stop $B $T
```
