# 127_clean_start

An image started the way a bootloader or a debugger starts it - not from a reset. Each step leaves one piece of core
or clock state a reset would have cleared, then jumps into the image's own reset vector the way a bootloader does
(MSP from the vector table's word 0, `bx` to word 1, no reset); the start after the jump checks from `main` that
Startup put it back. It judges itself: `CLEAN|DONE|ok=..|failed=..|skipped=..`.

## What it shows

- **The naked reset entry** (`Kvasir_SDK/src/kvasir/StartUp/StartUp.hpp`, `KVASIR_RESET_ENTRY_ASM`): `cpsid i`,
  MSPLIM/PSPLIM = 0 (M33), CONTROL = 0, MSP = the vector table's word 0, then the C++ body. Nothing the compiler
  emits runs before it, so a stale MSPLIM above SP (a `sub sp` in the prologue would be the STKOF UsageFault) or
  CONTROL.SPSEL = 1 cannot break the start. A post-link check (`cmake/tools/check_reset_entry.py`) refuses an image
  whose entry has a prologue again.
- **`Detail::cleanCore()`** (the core package's `Core::cleanCore()`, core_cortex_*/src/core/StartUp.hpp, on the
  pieces of core_cortex_common `CleanCore.hpp`), first in the body: SysTick stopped, PendSV/SysTick pending cleared, VTOR, and on the
  M33 FAULTMASK, CFSR/HFSR and FPCCR.LSPACT. Its VTOR write is the only one of a start (the RP2350's chip package has
  none of its own): step 9 leaves VTOR on a RAM copy of the table and checks that the start puts it back.
- **The RP clock switches** (chip_rp_common `clock_config.hpp`): clk_ref and clk_sys onto their glitchless sources
  with a `CLK_*_SELECTED` poll before PLL_SYS is reset, AUXSRC changed only while the glitchless mux is away from it,
  CLK_SYS_DIV (and the RP2350's CLK_PERI_DIV) written - a divider an image before left is undone.
- **RP2040**: `PROC0_NMI_MASK` = 0 and core 1 parked by FirstInitStep (chip_rp2040 `StartUp.hpp`), as the RP2350
  already parked it.
- **The watchdog stopped until the image arms it** (FirstInitStep, chip_rp2040 and chip_rp2350 `StartUp.hpp`): only
  a chip-level reset resets the watchdog itself (RP2350 datasheet 12.9.1, RP2040 4.7.1), so a watchdog reboot of the
  image before leaves CTRL.ENABLE set, and an image that never uses the watchdog would be bitten.
- **How a jump is told from a reset**: the tour record is in `.noInit`, which survives every kind of reset as well;
  the jump also sets the NVIC priority of an IRQ no list uses (the RP2040's IRQ 26, the RP2350's SPAREIRQ 46), which
  every reset sets back to 0 (DDI0419E B3.4.7, DDI0553B.y D1.2.185) and Startup never writes. A flash or a debugger
  reset in the middle of a tour therefore starts it afresh.

| step | left behind | M33 | M0+ |
|---|---|---|---|
| 0 | SysTick running, TICKINT, 100-cycle reload, PRIMASK clear | yes | yes |
| 1 | PendSV pending (no handler: the unhandled-interrupt panic if taken), PRIMASK set | yes | yes |
| 2 | CONTROL.SPSEL = 1, PSP in a `.noInit` buffer | yes | yes |
| 3 | MSPLIM 8 bytes below the initial SP | yes | - |
| 4 | FAULTMASK = 1, PRIMASK = 0, the spare IRQ enabled and pending (M0+: PRIMASK = 1) | yes | yes |
| 5 | `PROC0_NMI_MASK` set | - | yes |
| 6 | CLK_SYS_DIV = 2 (RP2350 also CLK_PERI_DIV = 2): clk_sys at half speed | yes | yes |
| 7 | a UsageFault (`udf`) taken and returned from by a handler of the example's own: CFSR.UNDEFINSTR set | yes | - |
| 8 | the watchdog enabled with its longest timeout (LOAD 0xFFFFFF), pause bits clear | yes | yes |
| 9 | VTOR on an unchanged RAM copy of the vector table, as a boot ROM or bootloader running the image from a copy leaves it | yes | yes |

Every start also checks CONTROL = 0, IPSR = 0, FAULTMASK = 0 and MSPLIM = the stack's bottom (M33). Step 6 measures
clk_sys against the TIMER (crystal): SysTick cycles in 2 ms of TIMER time, in per mille of `HW::clockSpeedValue`.

## Wiring

None.

## Expected log

Feather RP2350, `127_clean_start_sanitize` (`kvasir_bench.py ub` = 0 afterwards):

```
127_clean_start: a fresh start; 10 steps, each a jump into the reset vector
CLEAN|STEP|0|SysTick running, PRIMASK clear -> jump
boot: test_examples(...) reset cause: por
CLEAN|CORE|CONTROL=0x0 IPSR=0 MSPLIM=0x20000000 FAULTMASK=0 VTOR=0x10000000
CLEAN|CHECK|0|SysTick running, PRIMASK clear|reached main|SysTick as SystickClock wrote it|ok
...
CLEAN|CHECK|4|FAULTMASK, IRQ pending|reached main|FAULTMASK 0, the spare IRQ neither enabled nor pending|ok
CLEAN|SKIP|5|PROC0_NMI_MASK set|not on this core
CLEAN|CLOCK|clk_sys 999 per mille of 150000000 Hz|SYS_DIV.INT=1 PERI_DIV.INT=1
CLEAN|CHECK|6|clk_sys / clk_peri divided by 2|reached main|dividers 1|ok
CLEAN|FAULT|before the jump CFSR=0x00010000 HFSR=0x00000000|now CFSR=0x00000000 HFSR=0x00000000
CLEAN|CHECK|7|a UsageFault returned from|reached main|CFSR 0, HFSR 0|ok
CLEAN|WATCHDOG|CTRL=0x00fffffe
CLEAN|CHECK|8|the watchdog left running|reached main|WATCHDOG CTRL.ENABLE 0|ok
CLEAN|CORE|CONTROL=0x0 IPSR=0 MSPLIM=0x20000000 FAULTMASK=0 VTOR=0x10000000
CLEAN|CHECK|9|VTOR on a RAM copy|reached main|VTOR on the image's own table|ok
CLEAN|DONE|ok=9|failed=0|skipped=1
```

Pico (RP2040): `CLEAN|DONE|ok=8|failed=0|skipped=2` (steps 3 and 7 skipped, step 5 `PROC0_NMI_MASK 0`, clk_sys
about 1000 per mille of 125 MHz). The reset cause is the last real reset's: a jump is not one.

## Run it

Debugger resets with clk_sys on PLL_SYS (the clocks keep running through SYSRESETREQ), each followed by the whole
tour:

```sh
K=Kvasir_SDK/tools/kvasir_bench.py; B=test_examples/build; T=127_clean_start_sanitize
for i in $(seq 50); do python3 $K reset $B $T; python3 $K wait-for $B $T 'CLEAN\|DONE' --timeout 20; done
```

## Why

- **Interrupts masked before a start without a reset**: a debugger or bootloader that starts the image with PRIMASK
  clear and an exception pending has it taken before the entry's first instruction - with a stale MSPLIM a STKOF
  lockup. No image code runs before it, so whoever starts an image without a reset masks interrupts first.
- **Each jump is announced** (`Kvasir::AnnouncedReset::announce(200ms)`, a 100 ms pause without a printer): the start
  after a jump builds the RTT control block anew, and a probe read in flight would write its old read offset back
  over it - stale lines, `corrupted data` and `resync` messages in the printer.
