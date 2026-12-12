# 153_port_contract

What the port contract (Kvasir_SDK `kvasir/Port/`) says about this build: what the SDK needs from the core and chip
packages, and the named check every `Start<>` runs. It judges itself: `PORT|DONE|ok=..|fail=..`, then a heartbeat.

## What it shows

- **`Port/Capabilities.hpp`**: the `KVASIR_CORE_*` macros (0 or 1) the SDK derives once from the compiler's
  architecture macros, for its `#if` tests. The core's `core/Features.hpp` (included here) asserts at compile time
  that its core agrees - a core whose facts differ stops the build there.
- **`PM::resetKind()`**: the chip's reset kind by name (`Port/ResetKind.hpp` has the enum and a fallback declaration
  that a chip without the function would hit, named by BootGuard's check). It matches the boot report's reset cause.
- **`Nvic::InterruptOffsetTraits<Kvasir::Tag::User>`** (`Port/Interrupts.hpp`, specialised by the chip on the core's
  `Core::InterruptRules`): the range begins at NMI, the chip's `end`, and how many slots are disabled (the core's
  reserved exceptions and the chip's gaps).
- **`Port::checkCore0<>`**: the check `Start<>` runs (the chip's FirstInitStep and interrupt traits, the core's
  `cleanCore()` and `Nvic::clearAllEnablesAndPending()`), called here for this Startup at compile time. A missing piece is a `Kvasir port: ...` static_assert naming it (Kvasir_SDK
  `tests/port_must_fail`).

## Wiring

None.

## Expected log

Feather RP2350, `153_port_contract_sanitize`, flashed through the printer (2026-10-18, `kvasir_bench.py ub` = 0):

```
boot: test_examples(...) reset cause: run_low
PORT|CAPABILITIES|armv6m=0|armv7em=0|armv8mMain=1|cycleCounter=1|debugenRead=1|stackLimits=1|faultStatus=1
PORT|RESETKIND|external
PORT|INTERRUPTS|begin=-14|end=52|disabled=5
PORT|CHECK|Port::checkCore0 holds for this Startup|ok
PORT|CHECK|the interrupt range begins at NMI|ok
PORT|CHECK|the chip has device interrupts|ok
PORT|CHECK|PM::resetKind() is the chip's, not the fallback|ok
PORT|DONE|ok=4|fail=0
PORT|HEARTBEAT|1
```

Pico (RP2040), the same run: `armv6m=1` and every other macro 0, `PORT|RESETKIND|watchdogTimeout` (boot report
`reset cause: watchdog_timer`), `PORT|INTERRUPTS|begin=-14|end=32|disabled=9`, `PORT|DONE|ok=4|fail=0`.
