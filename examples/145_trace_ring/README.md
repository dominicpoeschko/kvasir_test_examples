# 145_trace_ring

A `Kvasir::Trace::Ring` (`Kvasir_SDK/src/kvasir/Util/Trace.hpp`) recorded from an interrupt. TIMER0's alarm 0 fires
every millisecond; each firing records its comparator time, its number and the LED level into
`Ring<"edges", 64, "us", "n", "level">`. After 100 records (past the first wrap) the loop stops the recording, reads
the ring back with `forEach()` and judges it, then lets the interrupt record on for the outside view. It judges
itself: `TRACE|DONE|ok=..|fail=..`.

## What it shows

- **`record()` from an interrupt**: three stores and the count, no log line, so the trace does not move the timing it
  traces (the notebook's "A race in an interrupt: Trace::Ring" technique).
- **`forEach()` gives the kept records oldest first, also after the wrap**: 64 kept of 100 written, numbers
  consecutive, comparator times 1000 us apart, the last one the newest.
- **`count()` is the records ever written**, not the kept ones; `clear()` empties the ring.
- **One writer**: `forEach()` runs while the interrupt does not record (a flag the handler checks, then one period
  of settling), as Trace.hpp asks.
- **The outside view**: the ring describes itself (a constant `descriptor` with the layout string
  `edges:us,n,level` next to the RAM `storage`), so a running core's ring is read by its symbol:

  ```
  python3 Kvasir_SDK/tools/kvasir_bench.py trace test_examples/build 145_trace_ring_sanitize edges --last 8 --delta
  ```

  and the printer's Inspect tab (trace page) decodes the same two objects.
- The host side: `Kvasir_SDK/tests/trace_tests.cpp` (order across the wrap, layout, descriptor, value conversion),
  `trace_must_fail/` (capacity, field count, `record()` arity) and `trace_cross_tests.cpp` (uc_log's decoder against
  a real ring).

## Wiring

None.

## Expected log

Feather RP2350, `145_trace_ring_sanitize` (2026-10-18; `kvasir_bench.py ub` = 0):

```
boot: test_examples(...) reset cause: run_low
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
145_trace_ring: TIMER0 alarm 0 every 1ms, one record per firing into a 64-record Trace::Ring
TRACE|CHECK|count = records written|ok
TRACE|CHECK|the ring keeps its capacity after the wrap|ok
TRACE|CHECK|oldest first after the wrap|ok
TRACE|CHECK|records 1 ms apart (comparator times)|ok
TRACE|CHECK|the newest record is the last one written|ok
TRACE|ROW|us=97344|n=97|level=0
TRACE|ROW|us=98344|n=98|level=0
TRACE|ROW|us=99344|n=99|level=0
TRACE|ROW|us=100344|n=100|level=0
TRACE|CHECK|clear() empties the ring|ok
TRACE|DONE|ok=6|fail=0
```

`kvasir_bench.py trace ... edges --last 6 --delta` a second later:

```
trace 'edges': 1434 records written, capacity 64, 6 shown (6 more were written while reading)
        #         us          n      level
     1428    1531344       1531          1
     1429    1532344       1532          1   (+1000)
     1430    1533344       1533          1   (+1000)
     1431    1534344       1534          1   (+1000)
     1432    1535344       1535          1   (+1000)
     1433    1536344       1536          0   (+1000)
```

The Pico (RP2040, EDU) gives the same lines with its own timer phase (`TRACE|ROW|us=97611|n=97|level=0` ...),
`TRACE|DONE|ok=6|fail=0`, `ub` = 0.
