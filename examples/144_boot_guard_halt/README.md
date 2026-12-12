# 144_boot_guard_halt

A boot loop that ends in a halt next to a gated watchdog: `Kvasir::BootGuard::OnLimit::Halt<Startup, Stop>`
(`Kvasir_SDK/src/kvasir/Runtime/BootGuardRules.hpp`). Three failed runs in a row - two panics and a starved health check,
each run with a health-supervised, gated watchdog armed - reach the guard's limit. At the next boot the guard's `Halt`
policy runs before `main`: the `Hook::SafeState` entries (LED off), the watchdog stopped through the supervisor's
`holdOff()`, then `wfi` for good. A reset that is no power-on leaves it halted ("still halted"). The bench then clears
the record, and the boot after it judges the tour: `HALT|DONE|ok=..|fail=..`.

## What it shows

- **The safe state on every path**: `Halt` runs `Startup::SafeStateOf<Startup>` (both cores' `Hook::SafeState`
  entries). A list with such an entry also names a fatal start that runs them (`Start<>` refuses it otherwise,
  `kvasir/StartUp/SafeState.hpp`); this one is the image's own - it marks "on a fatal path" first, so the entry counts
  only `Halt`'s runs, then calls `SafeStateOf<::Startup>`.
- **`LimitReaction` = `OnLimit::Halt<Startup, Health>` with a gated watchdog** (the late hook, `template<> struct
  Kvasir::BootGuard::LimitReaction<Kvasir::Tag::User> { using type = Kvasir::BootGuard::OnLimit::Halt<::Startup,
  ::Health>; };`): the second parameter is what stops the watchdog.
  For a gated one (`Config::gatedFeed`, every call takes the supervisor's `FeedKey`) it is the `Health::Supervisor`
  that owns it: its `holdOff()` is the keyed disarm, valid here because the guard's `runtimeInit` runs before the
  supervisor's first `service()`. `void` (no watchdog) and an ungated watchdog with a plain `disarm()` work as before.
  `Halt<Startup, Watchdog>` with the gated watchdog itself does not compile ("W::disarm() takes the health supervisor's
  FeedKey ... pass the Health::Supervisor instead"), nor does a supervisor over a watchdog that cannot be stopped ("this
  supervisor's watchdog cannot be stopped (an STM32 IWDG)") - the SDK's `boot_guard_must_fail` test.
- **The halt holds**: no boot line within 3 x the watchdog's 1000 ms after the policy line, and the watchdog was running
  when `Halt` stopped it: the `SafeState` hook reads WATCHDOG CTRL.ENABLE (1 on both boards). The watchdog is in the
  Startup list on purpose: its enable step arms it at every boot before the runtime inits (main's `Health::holdOff()`
  stops it again in every other boot). Without that the stop would be a no-op nobody could see: on the RP2350 the
  watchdog read ENABLE 0 at the guard after a panic's reboot and after its own reset (measured; every chip-level reset
  resets the watchdog block, RP2350 data sheet 7.3.1). The mutation check: with `Halt<::Startup>` (nothing stopped) the
  Feather rebooted into "still halted" again within the 4 s.
- **The guard's persistent `halted` flag**: every boot after it gives `boot guard: still halted ...: the policy runs`
  and halts again, until a power-on or brown-out (`Rules::resetOnPowerOn`, default) - by design, the policy an
  application chooses when a person is expected to look; Kvasir's own firmwares use `SafeMode` (every error recovers by
  itself). Which reset a bench reset is: a SYSRESETREQ (a poke of AIRCR) stays halted on the Feather, the printer's
  reset reads as `run_low` there (stays halted) or `por` (leaves it); on the Pico the printer's reset stays halted.
- **The third failure is a starved check**: the loop stops checking in, the supervisor's `StopFeeding` policy logs and
  records it ("KHLT"), announces the reset and stops feeding; the guard counts the watchdog reset as "health check
  starved". The boot after the halt reports it (`Health::logReport()`).
- A `.noInit` tour across the boots, as 97 and 98 do; `releaseHalt` (a word the bench writes) tells the boot after the
  halt from a new flash, which starts the tour over.

## Wiring

None.

## Run

The halt is the point, so the tour needs the bench for its end:

```
K=Kvasir_SDK/tools/kvasir_bench.py; B=test_examples/build; T=144_boot_guard_halt_sanitize
python3 $K poke --stale-ok $B $T 'Kvasir::BootGuard::state$' 0     # a halted record of an earlier run would halt at once
python3 $K flash $B $T
python3 $K wait-for $B $T 'the policy runs' --timeout 60
python3 $K wait-for $B $T 'boot: ' --from-now --timeout 4             # exit 2 (timeout) = the halt holds
python3 $K poke $B $T 0xE000ED0C 0x05FA0004                          # SYSRESETREQ; on the Pico: python3 $K reset $B $T
python3 $K wait-for $B $T 'still halted' --from-now --timeout 8
python3 $K wait-for $B $T 'boot: ' --from-now --timeout 4             # exit 2 again
python3 $K poke $B $T releaseHalt 0x60D0                              # the next boot judges the tour
python3 $K poke $B $T 'Kvasir::BootGuard::state$' 0                  # the record cleared: what a power-on does
python3 $K reset $B $T
python3 $K wait-for $B $T 'HALT\|DONE' --timeout 15
python3 $K ub $B $T
```

**Before another BootGuard image runs on the board** (97, 126, ...) the record must be fresh: a power-on, or the poke
of `Kvasir::BootGuard::state` above. A halted record makes 97's tour start at "still halted"; a new flash of 144 itself
halts at once.

## Expected log

Feather RP2350 and Pico, `144_boot_guard_halt_sanitize` (2026-10-18; `kvasir_bench.py ub` = 0 on both; both 4 s waits
timed out on both). The Feather:

```
boot guard: fresh, 0 failed run(s) in a row (last: none), limit 3 (boot 1, 0 failure(s) in all)
boot: test_examples(...) reset cause: run_low
144_boot_guard_halt: the tour starts (limit 3, a gated watchdog of 1000ms under a supervisor)
boot loop on purpose
boot guard: failure, 1 failed run(s) in a row (last: panic), limit 3 (boot 1, 1 failure(s) in all)
boot: test_examples(...) reset cause: watchdog_timer
the run before this one ended in a panic: KVASIR_PANIC, PC=0x1000264f, detail 0, at ... us (1 since the last report)
HALT|CHECK|loop1|verdict=failure|consecutive=1|halts=0|watchdog at halt=0|ok
boot loop on purpose
boot guard: failure, 2 failed run(s) in a row (last: panic), limit 3 (boot 2, 2 failure(s) in all)
...
HALT|CHECK|loop2|verdict=failure|consecutive=2|halts=0|watchdog at halt=0|ok
HALT|STEP|the third failure, a starved check: the watchdog bites, the next boot reaches the limit and halts (LED off, the watchdog stopped, no reboot)
health: check 'loop' silent 310 ms (allowed 300 ms): watchdog reset follows
boot guard: failure, 3 failed run(s) in a row (last: health check starved), limit 3: the policy runs (boot 3, 3 failure(s) in all)
                                                       (halted: no line for 4 s; then SYSRESETREQ)
boot guard: still halted, 3 failed run(s) in a row (last: health check starved), limit 3: the policy runs (boot 4, 3 failure(s) in all)
                                                       (halted: no line for 4 s; then releaseHalt, the record cleared, reset)
boot guard: fresh, 0 failed run(s) in a row (last: none), limit 3 (boot 1, 0 failure(s) in all)
boot: test_examples(...) reset cause: run_low
health: the run before this one starved check 'loop' (#0): silent 310 ms, allowed 300 ms, 1159 ms after boot; checks past half their window 0x1
HALT|CHECK|the record cleared: a fresh start|verdict=fresh|consecutive=0|halts=2|watchdog at halt=1|ok
HALT|CHECK|halted at the limit, and again after a reset (still halted)|verdict=fresh|consecutive=0|halts=2|watchdog at halt=1|ok
HALT|CHECK|the gated watchdog was running when Halt stopped it|verdict=fresh|consecutive=0|halts=2|watchdog at halt=1|ok
HALT|DONE|ok=5|fail=0
```

The Pico prints the same (125 MHz; the last boot's reset cause `watchdog_timer`), `HALT|DONE|ok=5|fail=0`.
