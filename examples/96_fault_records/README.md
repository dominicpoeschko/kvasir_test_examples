# 96_fault_records

The fault record every image keeps, `Kvasir::CrashRecord::Full` (`Kvasir_SDK/src/kvasir/Runtime/CrashRecord.hpp`),
here with a copy of the faulting stack, across reboots. A tour like 80_panic_reboot's: each boot checks what the previous boot's fault left behind, then sets
off the next fault; the last boot prints `FAULTREC|DONE|ok=..|failed=..|skipped=..`.

## What it shows

- **The fault handler by name**: `Fault::HandlerFor<Kvasir::Fault::Options{.cleanUp = false}>` with the hook
  `Fault::FaultReaction` = `RebootAction`.
- **Every image records this; one line chooses the options**, here a 256-byte stack copy: the late hook
  `template<> struct Kvasir::CrashRecord::RecordFormat<Kvasir::Tag::User> { using type =
  Kvasir::CrashRecord::Full<{.stackBytes = 256}>; };` before anything instantiates the fault handler (one hook form
  for every whole-image choice, the table in `kvasir/Port/Hooks.hpp`). Without it an image records `Full<>` (no stack
  copy), in the same records `lastFault` / `lastPanic`.
- **What is recorded** (`Kvasir::Fault::FullRecord`, 33 words): the stacked frame, r4-r11 at the handler's
  entry, EXC_RETURN, MSP, PSP, CONTROL, MSPLIM/PSPLIM on the M33, CFSR/HFSR/MMFAR/BFAR/SHCSR/ICSR (the
  Armv6-M M0+ has only ICSR), which core, the faulting SP, and a 256-byte copy of the faulting stack
  (`Kvasir::Fault::lastStack<256>`). Written by the fault handler's entry **before** the clean-up action
  runs, and in images without uc_log too.
- **`Kvasir::Boot::takePrevious()` and the record formatters**: the records taken once at boot and printed
  through `Kvasir::Fault::logFault(Fault::FullRecord)` (three lines: status registers, frame, the rest; on a core with
  fault status registers a fourth that names the fault) and `Kvasir::Panic::logPanic(Panic::FullRecord)` (one line)
  (`kvasir/Runtime/CrashLog.hpp`) - the one copy of each text, the same lines `logBoot(cause, previous)` prints. Code
  that takes a record itself (a boot guard, a product's own report) formats it with them.
- **`Kvasir::Persistent<T, Tag>`** (`kvasir/Util/Persistent.hpp`), what the records are made of: a value in
  `.noInit` behind its kind's id (`Tag::id`, the validity magic) and with a CRC-32, so a flipped bit or garbage after
  a power-on reads as "nothing" (the last check flips one bit of a stored record in place with the record's test hook
  `Kvasir::Test::corruptStoredRecord(record, bit)`). A record is for the boots of the image that wrote it.
- `kvasir_bench.py crash` decodes the same records over the probe (CFSR bits by name, the snapshot's code
  addresses), and the printer's Inspect tab (Health) shows them (`Kvasir::Fault::lastFault`: count, exception,
  core, pc/lr symbolised, CFSR by name; "no stacked frame" when the frame was not readable;
  `Kvasir::Panic::lastPanic`: cause, site, core) and clears them ("Clear records": the id word to 0).

The steps: `udf` (UNDEFINSTR), a load from 0x30000000 where no bus slave is (PRECISERR + BFARVALID, BFAR
= 0x30000000), `ldrd` at an odd address (UNALIGNED), and a stack overflow (STKOF; the frame is lost, MSP sits
at MSPLIM or less than one recursion frame above it), and a `udf` with PSP at 0x30000020 (exception entry stacks to
0x30000000, where no bus slave is: STKERR on the M33; the handler must not read that frame - `frameValid` clear, PC
and SP 0, PSP = 0x30000000 in the record, a stack snapshot of 0 bytes from 0x30000000). The asm steps load marker
values into r4-r11 in the same block that faults, and the record must hold them. On the M0+ every fault is a HardFault (ICSR.VECTACTIVE 3); the `ldrd` and the overflow
are M33-only (no LDRD in Thumb-1, no stack limit: an overflow there locks the core up).

## Wiring

None.

## Expected log

Feather RP2350, `96_fault_records_sanitize` (2026-10-04, step 4 added 2026-10-17; then `kvasir_bench.py ub` = 0):

```
the run before this one ended in a fault on core 0 (1 since the last report, this is the first): CFSR 0x00010000 HFSR 0x00000000 ...
  type(usageFault) forced(false) info(undefinedInstruction) address(none)
FAULTREC|CHECK|0|udf|ok|cfsr=0x00010000|bfar=0xe000ed38|pc=0x100025c0|sp=0x20078eb4|stack=256B from 0x20078eb4
FAULTREC|CHECK|1|load from 0x30000000|ok|cfsr=0x00008200|bfar=0x30000000|pc=0x10002622|sp=0x20078eb4|stack=256B from 0x20078eb4
FAULTREC|CHECK|2|ldrd at an odd address|ok|cfsr=0x01000000|bfar=0xe000ed38|pc=0x100025ea|sp=0x20078eb4|stack=256B from 0x20078eb4
FAULTREC|STKOF|msp=0x20000000|msplim=0x20000000|above the limit by 0 B
FAULTREC|CHECK|3|stack overflow|ok|cfsr=0x00100000|bfar=0xe000ed38|pc=0x00000000|sp=0x00000000|stack=256B from 0x20000000
FAULTREC|CHECK|4|udf with PSP at 0x30000020|ok|cfsr=0x00011000|bfar=0xe000ed38|pc=0x00000000|sp=0x00000000|stack=0B from 0x30000000
FAULTREC|CHECK|crc|stored true / one bit flipped false|ok
FAULTREC|DONE|ok=6|failed=0|skipped=0
```

The boot report names each of the five faults so (`Fault::Core::logRecorded`); the line is newer than this run and
written here from the CFSR shown. The M0+ has no fault status registers and no such line.

Pico (RP2040), the same image for the M0+:

```
FAULTREC|CHECK|0|udf|ok|cfsr=0x00000000|bfar=0x00000000|pc=0x1000246e|sp=0x20037460|stack=256B from 0x20037460
FAULTREC|CHECK|1|load from 0x30000000|ok|cfsr=0x00000000|bfar=0x00000000|pc=0x100024ac|sp=0x20037460|stack=256B from 0x20037460
FAULTREC|SKIP|2|ldrd at an odd address|not on this core
FAULTREC|SKIP|3|stack overflow|not on this core
FAULTREC|CHECK|4|udf with PSP at 0x30000020|ok|cfsr=0x00000000|bfar=0x00000000|pc=0x00000000|sp=0x00000000|stack=0B from 0x30000000
FAULTREC|CHECK|crc|stored true / one bit flipped false|ok
FAULTREC|DONE|ok=4|failed=0|skipped=2
```

Where MSP stands after the overflow depends on the layout, not on the handler: `recurse()`'s own `push` / `sub sp`
crosses MSPLIM first and faults without moving SP (Armv8-M ARM B3.21 IBJHX, RQFPF); only when the exception frame
then does not fit above the limit is SP set to the limit itself (RZLZG). When it fits, MSP stays above the limit by
less than one recursion frame. Any change of the stack's size or of the frames above `recurse()` moves where the
recursion steps meet the limit, so the check is `msplim <= msp < msplim + one recursion frame`, not `msp == msplim`.

BFAR/MMFAR read back their own register address when not valid on the RP2350 (0xe000ed38), 0 on the M0+.
