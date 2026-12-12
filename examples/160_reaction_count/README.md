# 160_reaction_count

The `Count` reactions, each named through its component's late hook (the table of hooks is the header comment of
`Kvasir_SDK/src/kvasir/Port/Hooks.hpp`). A health check that stops checking in, a failed soft check and a corrupt
image check pass are each counted - and the run goes on through all three. One boot, judged on the board:
`COUNT|DONE|ok=..|fail=..`.

## What it shows

- **`Health::StarvationReaction` = `OnStarvation::Count`**:

  ```cpp
  template<>
  struct Kvasir::Health::StarvationReaction<Kvasir::Tag::User> {
      using type = Kvasir::Health::OnStarvation::Count;
  };
  ```

  `OnStarvation::Count::starvations` grows, `keepFeeding` is true: the watchdog (500 ms, gated) is fed through a
  450 ms silence, and the check gets a fresh window and is counted again each time it runs out (4 times on both
  boards: at 110, 220, 330 and 440 ms of a 100 ms check).
- **`Check::SoftFailureReaction` = `OnSoftFailure::Count`**: `KVASIR_SOFT_CHECK` writes its error line, returns
  false, and `OnSoftFailure::Count::failures` grows - also in the sanitize variant, whose default
  (`KVASIR_SOFT_CHECK_ESCALATE`) would be `OnSoftFailure::Panic`.
- **`ImageCheck::MismatchReaction` = `OnMismatch::Count`**: one flipped byte (`IMAGE_CRC`, `KVASIR_IMAGE_CRC_TEST`
  in debug and sanitize, `Test::corruptNextPass()`) is a corrupt pass; `OnMismatch::Count::mismatches` grows, no line
  of its own, and the next pass is clean. release / release_log skip this step (`COUNT|SKIP|...`).
- **None of it is a fatal path**: the image's `Panic::FatalStartReaction` counts its runs and stays at 0.

One hook form, `On<Event>::` reactions with one meaning each: Count = a counter the reaction holds, no line of its
own, the run goes on. Host test:
`Kvasir_SDK/tests/reactions_count_tests.cpp`.

## Wiring

None.

## Expected log

Feather RP2350 and Pico, `160_reaction_count_sanitize` (2026-10-19; `kvasir_bench.py ub` = 0 on both):

```
COUNT|CHECK|healthy second: nothing counted|ok
COUNT|HEALTH|starvations=4
COUNT|CHECK|silent 450 ms: counted once per 100 ms window, the watchdog fed, then healthy again|ok
SOFT_CHECK(depth < 8U) failed: depth 9 over 8
SOFT_CHECK(depth < 4U) failed
COUNT|SOFT|failures=2
COUNT|CHECK|two failed soft checks: false, counted, the run goes on|ok
COUNT|CHECK|image check: a clean pass|ok
COUNT|IMAGE|mismatches=1
COUNT|CHECK|a flipped byte: a corrupt pass, counted|ok
COUNT|CHECK|the next pass is clean, the count stays|ok
COUNT|CHECK|no fatal path started|ok
COUNT|DONE|ok=7|fail=0
```
