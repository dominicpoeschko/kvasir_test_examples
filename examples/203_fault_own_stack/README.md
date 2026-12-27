# 203_fault_own_stack

The fault handler on a stack of its own: `Kvasir::Fault::HandlerFor<{.stackBytes = 2048}>`. `main()` keeps 24 KiB in
its own frame - more than the default fault reserve of 16 KiB - and faults from a function it calls, below that block.
Two boots; the second judges the first: `OWNSTACK|DONE|ok=..|fail=..`. Nothing wired; both chips.

## What it shows

- **`Fault::Options::stackBytes`** (`kvasir/Runtime/FaultHandler.hpp`). Without it the handler sets its SP below a
  reserve under the stack's top (`reserveBytes`, 16 KiB, at most half the stack) and runs its record, clean-up and
  reaction there: here that is inside main's block, and its pushes would overwrite what main held. With it the
  handler's entry saves the registers, clears MSPLIM (Armv8-M), and moves SP to the top of `Detail::faultStack`, 2 KiB
  in `.bss`: the faulting context's frames survive whatever their depth. `HandlerFor<...>::ownStackTop()` is its top.
  The boot core's handler only (a `static_assert`).
- **The hook `Kvasir::Fault::FaultReaction`.** The reaction runs on the handler's stack after the record and the
  clean-up (the fatal start). Here it counts main's block word by word, notes its own SP into `.noInit`, and reboots
  through the boot ROM; the next boot reads the verdict and the fault record (`Boot::takePrevious()`).
- **`STACK_BOUND_CHECK` on it** (Kvasir_SDK `cmake/tools/stack_bound.py`, `own_stack()`): the static bound finds the
  handler's stack by its `faultStack` symbol, whose end the entry loads, and checks the handler's path plus one nested
  exception frame against its size and that it does not overlap the main stack; the reserve rule ("the live frames
  must stay above the reserve") does not apply. The report line:

  ```
  fault Kvasir::Fault::HandlerFor<Kvasir::Fault::Option... (own SP) 1152 B; its own stack 2048 B at 0x20078e60; 36 B on the interrupted stack
  ```

  With `Kvasir::Fault::HandlerFor<>` in the Startup list instead, the link fails:

  ```
  stack_bound: 203_fault_own_stack_sanitize.elf: STACK_BOUND_CHECK failed: core 0: bound without the fault class 25908 B > the fault reserve 16384 B (a fault would overwrite the live frames)
  ```

  A bigger `reserveBytes` would cover main here, the stack being large; on a part whose main holds more than half its
  stack none does (the handler caps the reserve at half), and the own stack does not depend on the depth at all.
- **A naked entry has no code but its asm** (found with this example, 2026-11-03): the own stack's top was first an
  asm operand `ownStackTop()`, and clang's `-Oz` sanitize build put `bl ownStackTop` ahead of the asm - which
  overwrote LR, the EXC_RETURN, before the entry saved it: the record read `EXC_RETURN=0x10000625`, took its frame
  from PSP (0) and held no PC. The top is now added up by the assembler (`ldr r0, =faultStack + 2048`).

## Expected log

Feather RP2350, `203_fault_own_stack_sanitize` (2026-11-03, clang, `kvasir_bench.py ub` = 0):

```
boot: test_examples(... 203_fault_own_stack_sanitize ...) reset cause: coreReset
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
OWNSTACK|STEP|24576 B held in main's frame from 0x200729cc, SP 0x20072978: a udf below it
COREFAULT type(usageFault) forced(false) info(undefinedInstruction) flags(0x00000001) address(none) registers: PC=0x10003998 ...
boot: test_examples(... 203_fault_own_stack_sanitize ...) reset cause: watchdogTimer
the run before this one ended in a fault on core 0 (1 since the last report, this is the first): CFSR 0x00010000 HFSR 0x00000000 ...
  PC=0x10003998 LR=0x100036a9 SP=0x20072978 xPSR=0x69000000 EXC_RETURN=0xfffffff9 CONTROL=0x0 ...
  R4=0x20078a78 ... MSP=0x20072958 PSP=0x00000000 MSPLIM=0x20000018 ...
  type(usageFault) forced(false) info(undefinedInstruction) address(none)
OWNSTACK|VERDICT|intact 6144 of 6144 words|reaction SP 0x20079660|own stack 0x20078e60..0x20079660|block from 0x200729cc
OWNSTACK|CHECK|one fault recorded|ok
OWNSTACK|CHECK|the stacked PC is faultBelow()'s udf|ok
OWNSTACK|CHECK|the faulting SP lies under main's block|ok
OWNSTACK|CHECK|the reaction ran on the handler's own stack|ok
OWNSTACK|CHECK|main's block intact after the record, the clean-up and the reaction|ok
OWNSTACK|DONE|ok=5|fail=0
```

The boot report's `type(...)` line is newer than this run: it is written here from the CFSR shown.

The reaction's SP is the own stack's top exactly: a `[[noreturn]]` reaction saves no registers.

## Run it

```sh
K=Kvasir_SDK/tools/kvasir_bench.py; B=test_examples/build; T=203_fault_own_stack_sanitize
python3 $K printer start $B $T && python3 $K flash $B $T && python3 $K wait-for $B $T 'OWNSTACK\|DONE' --timeout 60
python3 $K ub $B $T; python3 $K printer stop $B $T
```
