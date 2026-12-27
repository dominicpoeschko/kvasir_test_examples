# 122_image_protection

Three guards a firmware lists in its Startup list and then forgets about: the MPU over the image's own
layout, the FPU's exception flags, and the stack's high-water mark. A request word that
`kvasir_bench.py poke` writes sets each one off on a running board. Judges itself:
`IMGPROT|DONE|ok=..|fail=..`. Built twice: `122_image_protection_*` (flash image) and
`122_image_protection_ram_*` (RAM image), because the two layouts differ.

## What it shows

- **The hooks' role names**: `CrashRecord::RecordFormat` = `Full<{.stackBytes = 64}>`, the fault handler
  `Fault::HandlerFor<Kvasir::Fault::Options{.cleanUp = false}>` with `Fault::FaultReaction` = its `RebootAction`; the
  table of hooks is in `kvasir/Port/Hooks.hpp`.
- **`Kvasir::Mpu::ImageProtection`** (`chip_rp2350/src/chip/Mpu.hpp`, the RP2350's policy on the core's MPU
  mechanism, core_cortex_m33 `core/Mpu.hpp` `Kvasir::Core::Mpu`: regions, their words, programming, the barriers):
  the code and constants read-only, everything writable never executed, the regions taken from the linker scripts' symbols
  (`Kvasir::Mpu::imageLayout()`, one `IMGPROT|REGION` line each). Off while a debugger has halting debug
  enabled (DHCSR.C_DEBUGEN) - J-Link's flash loader runs from SRAM - and every main-loop turn follows the
  bit. `status()`: on/off, debugger, regions programmed and refused.
- **`.ramExec`** (Kvasir_SDK `linker/common_ram*.ld`): the one writable and executable range, where
  `Flash::XipDisabler` keeps the bootrom's XIP setup function it copies out of BOOTRAM.
- **`Kvasir::Fpu::ExceptionMonitor`** (`core_cortex_m33/src/core/Fpu.hpp`): FPSCR's cumulative invalid,
  divide-by-zero and overflow flags, taken and cleared once a turn; `counts()` = turns that raised each.
  The checks raise one flag each and the counts must move by exactly that one. A quiet NaN compared with
  `<` raises *invalid* only under gcc (`vcmpe`); clang 23 emits the quiet `vcmp` - both are checked.
- **`Kvasir::StackHighWater<>`** (`Kvasir_SDK/src/kvasir/Runtime/StackUsage.hpp`): StackUsage's paint at
  boot, counted again 256 words a turn. A 16 KiB call must show in the next pass, and
  `StackUsage::free()`'s whole scan must agree.
- **`kvasir_bench.py poke`**: one word written while the core runs, read before and after.
- **The MPU's catch, with no probe attached**: once C_DEBUGEN has read clear for a second, the flash image
  sets off a call into `.bss` (IACCVIOL), the fault handler reboots, the next boot checks the full fault
  record and sets off a write into the code (DACCVIOL, MMFAR = the target) - one word store of 0xFFFFFFFF through
  `Kvasir::Fault::Inject::writeToCode(address)` (`Kvasir_SDK/src/kvasir/Runtime/FaultInject.hpp`), also what request
  5 does. `IMGPROT|TOUR|...` lines,
  and the tally in every `IMGPROT|STATUS` line. The RAM image skips it: its reboot starts the flash.

## Requests

```
kvasir_bench.py poke build 122_image_protection_sanitize strayRequest 1 --confirm   # sqrt(-1): invalid
kvasir_bench.py poke build 122_image_protection_sanitize strayRequest 2 --confirm   # 1 / 0: divide by zero
kvasir_bench.py poke build 122_image_protection_sanitize strayRequest 3 --confirm   # FLT_MAX * 2: overflow
kvasir_bench.py poke build 122_image_protection_sanitize strayRequest 4 --confirm   # call into .bss
kvasir_bench.py poke build 122_image_protection_sanitize strayRequest 5 --confirm   # write into .text (MPU on only)
kvasir_bench.py poke build 122_image_protection_sanitize strayRequest 6 --confirm   # NaN compared with <
```

(`--confirm` only where the repo's `.kvasir_bench.json` asks for it; test_examples has none.)

**The MPU on with a probe attached** - refused by today's printer ("DHCSR is the probe's", 2026-10-21); instead stop
the printer, leave the board ~15 s without a probe session and start the printer again: the next `IMGPROT|STATUS`
shows `tour ok=2 fail=0` (run so on the Feather 2026-10-21). A printer that connects sets C_DEBUGEN again, and the
next turn turns the MPU off. Through a Kvasir probe the probe gives C_DEBUGEN back 0.5 s after its last client left
(its page: `target.debug_held 0`), so a wait of a few seconds is enough; run with 15 s on the Pico 2 W 2026-12-06:
`MPU on|debugger not attached`, both faults, then `tour ok=2 fail=0` with the printer back. With a printer attached
the MPU stays off there, also behind `reset --line` (`tour ok=0`, as on a J-Link).

The next `IMGPROT|STATUS` line (every 2 s) shows the counts.

## Wiring

None.

## Expected log

Feather RP2350, `122_image_protection_sanitize` under a printer (`kvasir_bench.py ub` = 0 afterwards; the same
`ok=9|fail=0` for `_ram_sanitize` and in the gcc tree, where the NaN check reads "raises invalid (gcc:
vcmpe)|invalid +1"):

```
122_image_protection: flash image, MPU off, debugger not attached, 4 regions programmed, 0 refused
IMGPROT|REGION|0x10000000..0x10004c20|read-only|execute
IMGPROT|REGION|0x20000000..0x20079320|read/write|no execute
IMGPROT|REGION|0x20079320..0x20079640|read/write|execute
IMGPROT|REGION|0x20079640..0x20082000|read/write|no execute
IMGPROT|CHECK|every non-empty layout region programmed|ok
IMGPROT|CHECK|MPU on exactly while no debugger is attached (200 ms in)|ok
IMGPROT|FPU|sqrt(-1) raises invalid|invalid +1 divByZero +0 overflow +0
IMGPROT|FPU|a NaN compared with < raises nothing (clang: vcmp)|invalid +0 divByZero +0 overflow +0
IMGPROT|FPU|1 / 0 raises divide by zero|invalid +0 divByZero +1 overflow +0
IMGPROT|FPU|FLT_MAX * 2 raises overflow|invalid +0 divByZero +0 overflow +1
IMGPROT|STACK|size 496416 B|free 493728 B, 479388 B after a 16384 B call|full scan 479388 B|4 passes
IMGPROT|CHECK|a call into .bss returns while the MPU is off|ok
IMGPROT|DONE|ok=9|fail=0
IMGPROT|STATUS|MPU off|debugger attached|fpu invalid 1 divByZero 1 overflow 1|stack free 479388 B|tour ok=0 fail=0
```

The first line says "debugger not attached" when it falls into the printer's start gap; the check 200 ms in is the
one that counts. The RAM image's layout: vectors `0x20000000..0x20000140` read-only no execute, the code
`..0x20004b40` read-only execute, `.ramExec` `..0x20004c40`, the rest read/write no execute (the empty low RAM is
no region).

The tour, after the DHCSR poke (each step a reboot; the boot report shows the record):

```
COREFAULT type(MemManageFault) forced(false) info(InstructionAccessViolation) ... PC=0x200796b4   (codeInData)
the run before this one ended in a fault on core 0 ...: CFSR 0x00000082 HFSR 0x00000000 MMFAR 0x10001f90 ...
  type(memManageFault) forced(false) info(dataAccessViolation) address(optional(0x10001f90))
IMGPROT|TOUR|write into .text|cfsr=0x00000082|mmfar=0x10001f90|pc=0x1000261e|ok
IMGPROT|STATUS|MPU off|debugger attached|...|tour ok=2 fail=0
```

The boot report's `type(...)` line is newer than this run: it is written here from the CFSR shown.

The RAM image's code is caught the same way: request 5 with the MPU on leaves CFSR 0x82 and MMFAR = its
`codeTarget()` in `Kvasir::Fault::lastFault`, read with `peek --direct` after the reboot into flash.
