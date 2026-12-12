# 162_reaction_ignore

The `Ignore` reactions, the register wait's `Log` and the boot guard's `Count`, each named through its component's late
hook (the table of hooks is the header comment of `Kvasir_SDK/src/kvasir/Port/Hooks.hpp`). Boot 1: two register waits
time out under `OnTimeout::Log`, a starved health check, a failed soft check and a corrupt image check pass are
ignored - the run goes on through all of them - then a `KVASIR_PANIC` ends the run (the default reaction records and
reboots). Boot 2: the boot guard (limit 1) starts at its limit and `OnLimit::Count` counts it.
`IGNORE|DONE|ok=..|fail=..`.

## What it shows

- **`Register::WaitPolicy` = `OnTimeout::Log`**: a wait that times out only stores the register's address and counts -
  a wait runs before logging works (the clock set-up), in an interrupt or in a RAM function with the flash unreadable,
  and `Register/Wait.hpp` is read by the log's own config header. The line comes from **`Register::TimeoutReport`**
  (`kvasir/Register/WaitLog.hpp`), a `Hook::MainLoop` entry in the Startup list: one warning per batch of new timeouts,
  `register wait: 2 timeout(s), the last on the register at 0x...` (`RESETS.RESET_DONE`: the chip StartUp holds SPI1
  in reset).
- **`Health::StarvationReaction` = `OnStarvation::Ignore`**: no line of its own, the watchdog (500 ms, gated) fed
  through a 450 ms silence, a fresh window, and the starvation record still written (`takeLastStarvation()`).
- **`Check::SoftFailureReaction` = `OnSoftFailure::Ignore`**: the soft check's own error line, false, no panic - also
  in the sanitize variant.
- **`ImageCheck::MismatchReaction` = `OnMismatch::Ignore`**: a flipped byte (`KVASIR_IMAGE_CRC_TEST`) is a corrupt
  pass and nothing else; the next pass is clean.
- **`BootGuard::LimitReaction` = `OnLimit::Count`**: `limits` is 0 in boot 1, 1 in boot 2, which starts at the limit
  (the guard writes its own line in both).

New with the completed reaction vocabulary (every name on every component). Host test:
`Kvasir_SDK/tests/reactions_ignore_tests.cpp`.

## Wiring

None.

## Running it

The guard's count must start fresh: a power-on, or the bench's poke before the flash:

```
K=Kvasir_SDK/tools/kvasir_bench.py; B=test_examples/build; T=162_reaction_ignore_sanitize   # build_pico: the Pico
python3 $K printer start $B $T
python3 $K poke --stale-ok $B $T 'Kvasir::BootGuard::state$' 0
python3 $K flash $B $T
python3 $K wait-for $B $T 'IGNORE\|DONE' --timeout 120
python3 $K ub $B $T
python3 $K printer stop $B $T
```

## Expected log

Feather RP2350 and Pico, `162_reaction_ignore_sanitize` (2026-10-19; `kvasir_bench.py ub` = 0 on both):

```
boot guard: fresh, 0 failed run(s) in a row (last: none), limit 1 (boot 1, 0 failure(s) in all)
IGNORE|CHECK|boot 1 below the guard's limit: not counted|ok
register wait: 2 timeout(s), the last on the register at 0x40020008      (Pico: 0x4000c008)
IGNORE|CHECK|two waits time out: counted in the wait, one line from the main loop|ok
IGNORE|CHECK|a silent check: ignored, fed through it, the starvation record written|ok
SOFT_CHECK(depth < 8U) failed: depth 9 over 8
IGNORE|CHECK|a failed soft check: false, the run goes on|ok
IGNORE|CHECK|a corrupt pass: ignored, the next clean|ok
IGNORE|STEP|a panic for the boot guard
tour: a failed run for the boot guard
boot guard: failure, 1 failed run(s) in a row (last: panic), limit 1: the policy runs (boot 2, 1 failure(s) in all)
the run before this one ended in a panic: KVASIR_PANIC, PC=0x..., detail 0, at ... us (1 since the last report)
IGNORE|CHECK|boot 2 starts at the guard's limit: counted once|ok
IGNORE|DONE|ok=6|fail=0
```
