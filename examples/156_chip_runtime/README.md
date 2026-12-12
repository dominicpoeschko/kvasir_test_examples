# 156_chip_runtime

The chip runtime contract every chip package spells the same: `Kvasir::Chip::debuggerPresent()`, the
`Kvasir::Chip::DebuggerPresent` functor for uc_log, `Kvasir::Chip::reboot()` and the port hook
`Kvasir::Port::Reboot<Tag::User>`
- and what the next boot says after each reboot. A tour across boots: boot 1 reboots through the function, boot 2
checks the reset cause and reboots through the hook, boot 3 checks again and prints the tally.

## What it shows

- **`Chip::debuggerPresent()`** (`chip/rp_common/DebuggerPresent.hpp`, no includes): `true` on the RP chips, a
  constant - they keep no "a probe was seen" bit, and DHCSR.C_DEBUGEN is no gate for logging (a printer's own reset
  clears it until its next session, see 112_late_boot_lines). The SAM chips read DSU STATUSB.DBGPRES (samd21_bench
  `wdt`), the STM32 is `true` as well. `Chip::DebuggerPresent` is what a ComBackend takes as uc_log's
  `DebuggerPresentFunction`:

  ```cpp
  #include "chip/rp_common/DebuggerPresent.hpp"   // before uc_log: it includes nothing
  template<> struct uc_log::ComBackend<uc_log::Tag::User>
    : uc_log::RttLog<Kvasir::Chip::DebuggerPresent, uc_log::Rings<1024, 256>> {};
  ```

- **`Chip::reboot()` and `Port::Reboot<Tag::User>`** (`chip/rp_common/Reboot.hpp`; `kvasir/Port/Hooks.hpp` declares
  the hook, the SDK names it as `Port::LateT<Port::Reboot<Tag::User>, Dep>`): the whole chip restarts from the boot ROM
  (`Bootrom::reboot()`), told to the log printer first (`AnnouncedReset`). The next boot's `PM::resetCause()` is
  `watchdog_timer` on the RP2350 (the boot ROM's reboot) and `watchdog_force` on the RP2040 (the raw watchdog
  trigger); `PM::resetKind()` `watchdogTimeout` / `watchdogForced`. On the SAM and STM32 chips the same name is a
  system reset request (`syst` / `software` at the next boot).
- **A tour across reboots** kept in `.noInit` (as 80_panic_reboot): a marker set in the 50 ms before the example's
  own reboot makes the next boot a tour boot; a flash, a power-on or a debugger reset starts the tour over. Before
  each reboot after the first the example waits for a printer that heard the last one to listen again
  (`AnnouncedReset::waitForPrinter`), so no reset falls into its reconnect.

| check | passes when |
|---|---|
| `debuggerPresent() is true` | the constant is true |
| `after Chip::reboot(): the reboot's reset cause` | the next boot reads the expected cause and kind |
| `after Port::Reboot<Tag::User>{}(): the reboot's reset cause` | the same, through the hook |

## Wiring

None.

## Expected log

Feather RP2350, `156_chip_runtime_sanitize`, flashed through the printer (2026-10-19):

```
boot: test_examples(...) reset cause: run_low
RUNTIME|DEBUGGER|present=true|functor=true
RUNTIME|CAUSE|run_low|kind=external
RUNTIME|START|reset cause run_low: the tour starts
RUNTIME|CHECK|debuggerPresent() is true|ok
RUNTIME|STEP|1|Chip::reboot()
boot: test_examples(...) reset cause: watchdog_timer
RUNTIME|DEBUGGER|present=true|functor=true
RUNTIME|CAUSE|watchdog_timer|kind=watchdogTimeout
RUNTIME|CHECK|after Chip::reboot(): the reboot's reset cause|ok
RUNTIME|STEP|2|Port::Reboot<Tag::User>{}()
boot: test_examples(...) reset cause: watchdog_timer
RUNTIME|DEBUGGER|present=true|functor=true
RUNTIME|CAUSE|watchdog_timer|kind=watchdogTimeout
RUNTIME|CHECK|after Port::Reboot<Tag::User>{}(): the reboot's reset cause|ok
RUNTIME|DONE|ok=3|fail=0
RUNTIME|HEARTBEAT|1
```

Both boards 2026-10-19 (`kvasir_bench.py ub` = 0 on each). Pico (RP2040): the flash's boot read `watchdog_timer`
(the printer's reset), then `reset cause: watchdog_force`, `kind=watchdogForced` after each reboot,
`RUNTIME|DONE|ok=3|fail=0`. Built warning-free with gcc too (`build_gcc`).
