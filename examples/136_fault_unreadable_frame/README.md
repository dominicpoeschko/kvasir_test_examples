# 136_fault_unreadable_frame

The fault record (`Kvasir::Fault::lastFault`, CRC-checked, every image's - `Kvasir::CrashRecord::Full`) when the
faulting context's stack pointer is wild. A tour like 96_fault_records': each boot checks what the previous boot's
fault left behind, then sets off the next fault; the fault handler's action (`Kvasir::Bootrom::reboot()`) restarts
the chip. The last boot prints `BADFRAME|DONE|ok=..|failed=..|skipped=..`.

## What it shows

- **A fault whose exception frame cannot be read.** The first step points PSP at 0x30000020, where no bus slave
  answers (RP2040 / RP2350 datasheet 2.2, "unmapped address ranges raise a bus error"), switches thread mode onto
  PSP and executes `udf`. Exception entry stacks to 0x30000000 and fails; the handler still runs, with PSP there.
  The fault handler's record (`HandlerFor::record`, `Kvasir_SDK/src/kvasir/Runtime/FaultHandler.hpp`) checks the frame first
  (`Detail::frameReadable`: inside `ram`, or inside the handler's own stack) and does not read it. Instead:
  - the record gets count 1, **`frameValid` clear and the frame's registers 0 (PC 0: no frame)**, and the real
    EXC_RETURN, r4-r11, MSP/PSP and fault status registers (`Boot::Previous::fault`);
  - the handler logs **no line** for it (no COREFAULT dump: it would read the frame); the next boot's report has the
    record;
  - the fault action runs (here: a reboot).
- **A stacking error counts as "no frame" too** (M33): a stack overflow into MSPLIM sets CFSR.STKOF, and the frame is
  not (wholly) stacked: `frameValid` clear.
- **Control steps: a readable frame is still read.** `udf` on MSP with markers in r0-r3 - the record holds the PC and
  the markers. In the `_scratch` variant (RP2040 only: `CORE1_STACK_SIZE 3k`, `CORE1_STACK_PLACEMENT scratch`) core 1
  executes `udf` on its stack in the SRAM4 scratch bank (0x20040000), which lies **outside** the linker's `ram`
  region; its handler (`Fault::HandlerFor<..., Core1StackTop>`) accepts the frame because it lies inside its own stack.
- **The boot report** (`Kvasir::Boot::takePrevious()` / `logBoot(cause, previous)`) on every boot: three lines per
  fault ("ended in a fault on core N ...").

Before the guard (2026-10-17, the same example against the unguarded SDK): on the
**Pico (RP2040)** the handler's read of the frame was a precise data fault at priority -1, a **lockup** (Armv6-M ARM
DDI0419E B1.5.15, Table B1-7): `core halted: pc=0xfffffffe ... psp=0x30000000 exception=3`, no record, no line, no
reboot - only the printer's lockup recovery reset the board after 2 s. On the **Feather (RP2350)** the read raised a
BusFault inside the BusFault handler, which escalated to a HardFault; that handler recorded **the nested fault**
(EXC_RETURN 0xfffffff1). The Full record logs nothing for an unreadable frame.

On the M0+ a stack overflow below RAM can lock the core up during exception entry, before any handler runs (no stack
limit; 96_fault_records' README): no handler can help there, so the overflow step is M33-only.

## Wiring

None.

## Expected log

Feather RP2350, `136_fault_unreadable_frame_sanitize` (2026-10-19, `kvasir_bench.py ub` = 0):

```
BADFRAME|STEP|0|udf with PSP at 0x30000020
boot: ... reset cause: watchdog_timer
the run before this one ended in a fault on core 0 (1 since the last report, this is the first): CFSR 0x00011000 HFSR 0x00000000 MMFAR ... flags 0x8036
  PC=0x00000000 LR=0x00000000 SP=0x00000000 xPSR=0x00000000 EXC_RETURN=0xfffffffd CONTROL=0x0 R0=0x0 R1=0x0 R2=0x0 R3=0x0 R12=0x0
  R4=0x0 ... MSP=0x20079160 PSP=0x30000000 MSPLIM=0x20000010 PSPLIM=0x00000000 SFSR=0x0 SFAR=...
  type(usageFault) forced(false) info(undefinedInstruction) address(none)
BADFRAME|CHECK|0|udf with PSP at 0x30000020|ok|pc=0x00000000|r0=0x00000000|exc_return=0xfffffffd
BADFRAME|STEP|1|udf on MSP (control)
COREFAULT type(UsageFault) forced(false) info(UndefinedInstruction) flags(0x00000001) address(none) registers: PC=0x10001570 R0=0x13600000 R1=0x13601111 R2=0x13602222 R3=0x13603333 ...
the run before this one ended in a fault on core 0 (...): CFSR 0x00010000 ... flags 0x8037
  PC=0x10001570 LR=0x10001051 SP=0x20079160 xPSR=0x69000000 EXC_RETURN=0xfffffff9 ... R0=0x13600000 ...
  type(usageFault) forced(false) info(undefinedInstruction) address(none)
BADFRAME|CHECK|1|udf on MSP (control)|ok|pc=0x10001570|r0=0x13600000|exc_return=0xfffffff9
BADFRAME|STEP|2|stack overflow (STKOF)
the run before this one ended in a fault on core 0 (...): CFSR 0x00100000 ... flags 0x8036
  PC=0x00000000 LR=0x00000000 SP=0x00000000 ... EXC_RETURN=0xfffffff9 ...
  type(usageFault) forced(false) info(stackOverflow) address(none)
BADFRAME|CHECK|2|stack overflow (STKOF)|ok|pc=0x00000000|r0=0x00000000|exc_return=0xfffffff9
BADFRAME|SKIP|3|udf on core 1's stack (control)|not on this core
BADFRAME|DONE|ok=3|failed=0|skipped=1
```

CFSR 0x00011000 is STKERR (bit 12, the failed stacking) plus UNDEFINSTR (bit 16, the `udf`); 0x00100000 is STKOF
(bit 20). `flags` bit 0 (`frameValid`) is clear on the two steps without a frame, bits 15:12 = 8 (Armv8-M).
The boot report's `type(...)` line says it in words - the only words for a step without a frame, which has no COREFAULT
line. It is newer than this run and written here from the CFSR shown; the M0+ has none.

Pico (RP2040), `136_fault_unreadable_frame_sanitize` (no fault status registers: CFSR/HFSR read 0, every fault is
the HardFault):

```
the run before this one ended in a fault on core 0 (...): CFSR 0x00000000 HFSR 0x00000000 ... ICSR 0x00400003 flags 0x6002
  PC=0x00000000 LR=0x00000000 SP=0x00000000 xPSR=0x00000000 EXC_RETURN=0xfffffffd ...
BADFRAME|CHECK|0|udf with PSP at 0x30000020|ok|pc=0x00000000|r0=0x00000000|exc_return=0xfffffffd
BADFRAME|CHECK|1|udf on MSP (control)|ok|pc=0x1000141a|r0=0x13600000|exc_return=0xfffffff9
BADFRAME|SKIP|2|stack overflow (STKOF)|not on this core
BADFRAME|SKIP|3|udf on core 1's stack (control)|not on this core
BADFRAME|DONE|ok=2|failed=0|skipped=2
```

Pico, `136_fault_unreadable_frame_scratch_sanitize`: the same, plus core 1's fault on its SRAM4 stack (PC in core 1's
scratch-bank code, `flags` 0x6103: core 1, frame valid):

```
COREFAULT type(HardFault) info(EscalatedFault) flags(0x000003) address(none) registers: PC=0x20040c1e R0=0x13600000 R1=0x13601111 R2=0x13602222 R3=0x13603333 ...
the run before this one ended in a fault on core 1 (...): CFSR 0x00000000 ... flags 0x6103
  PC=0x20040c1e LR=0x10003d2f SP=0x20040c00 ...
BADFRAME|CHECK|3|udf on core 1's stack (control)|ok|pc=0x20040c1e|r0=0x13600000|exc_return=0xfffffff9
BADFRAME|DONE|ok=3|failed=0|skipped=1
```

Every run: 0 UB, no lockup message from the printer.

## Run it

```
K=Kvasir_SDK/tools/kvasir_bench.py B=test_examples/build T=136_fault_unreadable_frame_sanitize
python3 $K flash $B $T && python3 $K wait-for --timeout 60 $B $T 'BADFRAME\|DONE'
python3 $K ub $B $T
# the core-1 control (RP2040): B=test_examples/build_pico T=136_fault_unreadable_frame_scratch_sanitize
```
