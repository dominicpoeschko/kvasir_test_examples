# 239_two_core_snapshot

Core 0 publishes a struct over and over, as fast as it can; core 1 takes the newest one it can get.
Neither waits for the other, no copy is ever torn, and the time stamp core 0 put in means the same on
core 1.

## What it shows

- **`Kvasir::Atomic::Seqlock<T>`** (`Atomic/Seqlock.hpp`): a mailbox for the latest value, one writer,
  any number of readers. `publish()` never waits; a reader whose copy was overtaken by a publish sees
  that and copies again. Right for state where only the newest counts; for work that must not be lost
  take a queue (14_multicore).
- **`tryRead(out, attempts)`**, the bounded read, for a writer on the other core: that core can stop in
  the middle of a publish (a fault, a breakpoint), and the unbounded `read()` would then never return.
  After a failed one the reader keeps the value it had.
- **`reset()` in a `primaryPrepare()`**: core 0 makes the mailbox core 1 writes fresh before it
  launches core 1.
- **The same struct without a Seqlock**, handed over word by word: `unprotected torn` counts how often
  core 1 got a mixture of two snapshots.
- **`Kvasir::Multicore::ClockSync<Reference, Target>`** (`Multicore/ClockSync.hpp`), an entry of core 1's
  list: each core has a SysTick of its own, started at its own time. During the launch the two cores
  meet, and core 1's clock takes over core 0's epoch. `uncertainty()` says how exactly.
- **Two clocks, two types**: their time points do not mix. What crosses the cores is the time since the
  epoch they share, a `std::chrono::duration`.

Each snapshot carries a check word made from its other fields, so core 1 can tell a torn one. A round
is one second; it passes when core 1 read at least 1000 snapshots in it, none of them torn, and when
the youngest it saw was not from the future (beyond `uncertainty()`) and less than 200 us old. Without
`ClockSync` that age would be negative, since core 1's SysTick started later than core 0's.

Seqlock needs only loads and stores, so it runs on the RP2040's Cortex-M0+ as on the RP2350.

## Wiring

None.

## Expected log

Pico 2 W, `239_two_core_snapshot_sanitize`, no sanitizer report; the RP2040 build has not run on a board yet. The
numbers depend on the run:

```
239_two_core_snapshot: 80 bytes a snapshot, core 1 running: true, clocks synchronised: true to within 2453ns
SNAPSHOT|ROUND|1|ok|published=44391|whole=35512|torn=0|busy=0|unprotected torn=1|age when first seen 12140ns to 31400ns
SNAPSHOT|ROUND|2|ok|published=88778|whole=71023|torn=0|busy=0|unprotected torn=1|age when first seen 12140ns to 32366ns
SNAPSHOT|ROUND|3|ok|published=133163|whole=106532|torn=0|busy=0|unprotected torn=2|age when first seen 12140ns to 32953ns
SNAPSHOT|ROUND|4|ok|published=177549|whole=142042|torn=0|busy=0|unprotected torn=3|age when first seen 12140ns to 36180ns
SNAPSHOT|ROUND|5|ok|published=221939|whole=177556|torn=0|busy=0|unprotected torn=4|age when first seen 12140ns to 36180ns
SNAPSHOT|DONE|rounds=5|ok=5|fail=0
```

The counts go on from round to round. `whole` is reads, not snapshots: core 1 may read one twice or
miss some. `busy` (a publish came into all 256 attempts) and `unprotected torn` are not judged, they
depend on timing. `unprotected torn` is a handful in a run: a mixture is rare, which is what makes it hard to find in a
product. At 0 the check word had nothing to find, and the run says nothing about the Seqlock.

## Run it

```
B=build_pico2w T=239_two_core_snapshot_sanitize
ninja -C $B $T
python3 -B ../Kvasir_SDK/tools/kvasir_bench.py flash $B $T
python3 -B ../Kvasir_SDK/tools/kvasir_bench.py wait-for --timeout 30 $B $T 'SNAPSHOT\|DONE'
python3 -B ../Kvasir_SDK/tools/kvasir_bench.py ub $B $T
```
