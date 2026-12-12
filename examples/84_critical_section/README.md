# 84_critical_section

One counter, three writers - core 0's main loop, core 1, and a timer interrupt on core 0 - and not
one increment lost, because every writer goes through `Kvasir::criticalSection<Tag>`. The same
increments without it run alongside and show what the section is for.

## What it shows

- **`Kvasir::criticalSection<Tag>(f)`** (`kvasir/Atomic/CriticalSection.hpp`): `f` runs with its
  data excluded from everything else that uses the same tag, and its result comes back
  (`auto const total = criticalSection<CounterTag>([] { return counter; });`). The tag names the
  data, not the code.
- **The policy, per build**: `IrqMask` on one core (PRIMASK), `IrqMaskAndLock` in a multicore build
  like this one (PRIMASK, then a spinlock per tag), a `std::mutex` per tag on the host.
- **The image's policy, a late hook** - the whole firmware's sections go through it:

  ```cpp
  template<>
  struct Kvasir::Atomic::CriticalSectionPolicy<Kvasir::Tag::User> { using type = CountingPolicy; };
  ```

  (one hook form for every whole-image choice, `kvasir/Port/Hooks.hpp`).

  `CountingPolicy` is `IrqMaskAndLock` with two counters per tag, written under the lock: how often
  the section was entered, and how often the lock was already taken when it came (by the other
  core). It satisfies the `CriticalSectionPolicyShape` concept (checked by a `static_assert`).
- **What it costs**: the time per increment is logged, and `main.cpp`'s header has the
  instructions of a guarded increment from `llvm-objdump -d` for both chips: `mrs primask; cpsid
  i`, the lock (`ldaexb`/`strexb` on the M33; on the M0+, which has no exclusives, a call to
  `__atomic_exchange_1` - the atomic shim's SIO spinlock), the plain increments, the unlock (`stlb`
  / `dmb; strb`), `msr primask` + `isb` (PRIMASK back as found, `Core::IrqState::restore()`).
- **A second core** set up as in 14_multicore: `CORE1_STACK_SIZE 8k`, `HW::TimerClock` for both
  cores, `SecondaryCore` with a `LaunchTimeout` and its own fault handler, listed last. The timer
  interrupt is `Kvasir::Timer::Alarm` re-armed from its handler (23_timer_alarm).

Per round: 100 000 increments from each core and 2 000 from the alarm (every 50 us), checked against
the exact sum; five rounds.

## Wiring

None.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
84_critical_section: 100000 increments from each core and 2000 from an alarm every 50us, 5 rounds, core 1 running: true
CRIT|ROUND|1|guarded=202000|expected=202000|ok|unguarded=1xxxxx (xxxxx lost)|core 0 took ...us (...ns per guarded + unguarded increment)
...
CRIT|DONE|rounds=5|ok=5|fail=0|entries=...|contended=...|unguarded_lost=...
```

`entries` is every section entered (the three writers' increments plus the final reads);
`contended` how often a core found the lock taken. `unguarded_lost` is the volatile counter's
shortfall: increments that two writers made on the same old value. It is not judged - it depends on
timing, and on the RP2040 the slower lock leaves a different window - but it is rarely 0.

## Run it

From `kvasir_work`, the Feather on its probe (`build_pico` and the Pico's probe for the RP2040):

```
B=test_examples/build T=84_critical_section_sanitize
JLINK_PROBE="Base Black" python3 Kvasir_SDK/tools/kvasir_bench.py printer start $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py flash $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py wait-for --timeout 30 $B $T 'CRIT\|DONE'
```
