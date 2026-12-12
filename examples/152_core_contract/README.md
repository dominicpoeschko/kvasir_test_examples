# 152_core_contract

What the core package states about itself (`core/Features.hpp`, `cortex_common/Debug.hpp`, `core/Special.hpp`), and
the core primitives the layers above use instead of their own asm. It judges itself: `CORE|DONE|ok=..|fail=..`.

## What it shows

- **`core/Features.hpp`**: the `KVASIR_CORE_*` macros of this core, each 0 or 1, for `#if` tests above the core
  (the SDK derives them in `kvasir/Port/Capabilities.hpp`, the core asserts it agrees; never `if constexpr`). Cortex-M33: Armv8-M Mainline, cycle
  counter, DHCSR readable, stack limits, fault status all 1. Cortex-M0+: Armv6-M 1, the rest 0.
- **`Kvasir::Core::haltingDebug()`**: `on` / `off` where the core reads DHCSR.C_DEBUGEN (Cortex-M33), `unknown` where
  software cannot read it (Cortex-M0+: "Software cannot access the debug registers", DDI0484C). Judged against
  `KVASIR_CORE_HAS_DEBUGEN_READ`. On the Feather it reads `off` this early under the printer: the printer's session
  start clears C_DEBUGEN for some milliseconds after it starts an image (kvasir-sdk, "IMAGE_CRC" entry).
- **`Kvasir::Core::exceptionNumber()` / `ipsr()`**: 0 in thread mode; inside an interrupt 16 + IRQ. The interrupt is
  a spare NVIC line pended by software (RP2040 line 26, RP2350 line 46), so the exception is 42 or 62.
- **`Kvasir::Nvic::IsrsFor<F, Indexes>`**: the spare line's handler is installed through it; a `static_assert` shows
  it is the same type as the hand-written `brigand::list<Nvic::Isr<F, Index<N>>>`.
- **The one PRIMASK API, `core/InterruptMask.hpp`**: a `Kvasir::Core::IrqGuard` nested in another, PRIMASK read back
  (`irqsMasked()`) after each step - the inner guard found 1 (`wasMasked()`) and writes 1 back, the outer one found 0
  and writes 0 back. Every restore is `msr primask` + `isb`.
- **`Kvasir::Core::IrqState` over two functions** (the split form a lock's lock/unlock uses): `saveAndMask()` found 0,
  the spare line pended while masked is held, and taken AT `restore()` - the handler's count is read by the
  instruction right after the `isb` and is already up.
- **`Kvasir::Nvic::CountedLineMask<Indexes, Depth>`**: masked twice, the line pended, unmasked once - not taken;
  after the outer unmask it is taken at once. The depth counter is the caller's own variable.
- **`Kvasir::Core::spinCycles<N>()` / `spinCycles(n)`, `core/Delay.hpp`**: the one counted wait (a `subs; bne` loop:
  at least two cycles a turn, no nop - "not suitable for timing loops", DDI0419E A6.7.47). 10 000 cycles asked for,
  counted by SysTick (the processor clock, 24 bits) with interrupts masked: at least N, at most 3 N, both forms (the
  run-time count through a `volatile`). The chip's clock set-up, the USB buffer-control delay and the XIP-off
  chip-select dwells use it; RAM-function safe (Kvasir_SDK tests/ram_funcs CASE 12).
- **`Startup::Core::SecondaryCoreTraits::cpacrEnable`** of this core: CP10/CP11 on the Cortex-M33, 0 on the
  Cortex-M0+ (no coprocessors).

## Wiring

None.

## Expected log

Feather RP2350, `152_core_contract_sanitize`, flashed through the printer (2026-10-24, the SPIN lines 2026-10-25,
`kvasir_bench.py ub` = 0):

```
CORE|FEATURES|armv6m=0|armv7em=0|armv8mMain=1|cycleCounter=1|debugenRead=1|stackLimits=1|faultStatus=1
CORE|SECONDARY|cpacrEnable=0x00f00000
CORE|HALTING|off
CORE|CHECK|haltingDebug() is unknown exactly where DHCSR cannot be read|ok
CORE|CHECK|thread mode: exception number 0|ok
CORE|CHECK|the spare line's handler ran (installed through Nvic::IsrsFor)|ok
CORE|ISR|exception=62
CORE|CHECK|inside it: exception number 16 + IRQ|ok
CORE|CHECK|the inner IrqGuard found PRIMASK = 1, the outer 0|ok
CORE|CHECK|PRIMASK 1 inside, and still 1 after the inner IrqGuard|ok
CORE|CHECK|PRIMASK 0 after the outer IrqGuard|ok
CORE|CHECK|IrqState::saveAndMask(): found 0, PRIMASK 1, a pended line held|ok
CORE|CHECK|the pended line is taken at IrqState::restore() (msr primask + isb)|ok
CORE|CHECK|masked twice, unmasked once: the line stays masked|ok
CORE|CHECK|after the outer unmask the pended line is taken|ok
CORE|SPIN|asked=10000|compileTime=15032|runTime=15070
CORE|CHECK|spinCycles<N>() takes at least N cycles|ok
CORE|CHECK|spinCycles(n) takes at least n cycles|ok
CORE|DONE|ok=13|fail=0
```

Pico (RP2040), the same run: `armv6m=1` and every other macro 0, `cpacrEnable=0x00000000`, `CORE|HALTING|unknown`,
`CORE|ISR|exception=42`, `CORE|SPIN|asked=10000|compileTime=15156|runTime=15209` (5000 turns, three cycles each as measured on both
cores), `CORE|DONE|ok=13|fail=0`.
