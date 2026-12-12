# 118_static_function_publish

A callback slot that an interrupt calls, replaced by thread code while the interrupt keeps coming - the shape of
every driver's completion callback (DMA, ADC, PIO I2S, UART). A timer alarm fires every 3 µs and calls the slot;
the main loop replaces it, as fast as it can for a second per phase, with a callback of the same type whose four
captured words belong together (`b == ~a`, `c == a + 1`, `d == a ^ 0xA5A5A5A5`). Then it measures what one call
costs (cycles and stack) for callbacks of 4 to 128 bytes in slots of 4 to 128 bytes. It judges itself:
`PUBLISH|DONE|ok=..|fail=..`.

## What it shows

- **`Kvasir::StaticFunction<R(Args...), Size>::publish(f)`** (`kvasir/Util/StaticFunction.hpp`): the invoker is
  cleared, the captures written, the new invoker stored last, each a whole word (`std::atomic_ref`) or kept in
  order by a compiler fence. An interrupt in between sees the old callback, none (`if(slot)` is false: the call
  does not happen), or the new one - never half of each.
- **`slot = callable`** goes through `publish()` too.
- **Copy and move assignment of a StaticFunction stay trivial** (queues of requests need trivially copyable
  types) and are not safe against a live interrupt. The `PLAIN` phase shows why: every callback is the same
  lambda type, so the invoker never changes, and an interrupt between two capture words calls a whole function
  over half-new captures. Not judged - it is the reason for `publish()`.
- **A call copies the callback, not the slot**: the invoker copies its own function object (`sizeof` of the
  lambda) before calling it, so a callback that replaces itself keeps its captures, and a 4-byte callback in a
  128-byte slot costs what it costs in a 4-byte slot (`COST` lines; judged: the stack of the two must match within
  8 bytes). Cycles from the DWT counter on the RP2350, SysTick on the RP2040; the stack from the caller of a
  `noinline` one-call function to the callback's body. The release build keeps a small copy in registers.
- A slot replaced in a tight loop is often empty when the interrupt looks (40 % here): a driver publishes once,
  before it starts the transfer whose interrupt calls it.

## Wiring

None.

## Expected log

Feather RP2350, 2026-10-09, sanitize, 0 UB reports (clang):

```
PUBLISH|PLAIN|replaced ... times|250001 ticks|250001 calls|2247 torn|0 found empty|ok
PUBLISH|PUBLISH|replaced 5138688 times|271803 ticks|184594 calls|0 torn|87209 found empty|ok
PUBLISH|ASSIGN_CALLABLE|replaced 4925824 times|287320 ticks|138055 calls|0 torn|149265 found empty|ok
PUBLISH|COST|slot 4 B|callback 4 B|60 cycles per call|8 B stack per call
PUBLISH|COST|slot 16 B|callback 4 B|60 cycles per call|8 B stack per call
PUBLISH|COST|slot 16 B|callback 16 B|139 cycles per call|40 B stack per call
PUBLISH|COST|slot 128 B|callback 4 B|60 cycles per call|8 B stack per call
PUBLISH|COST|slot 128 B|callback 128 B|240 cycles per call|152 B stack per call
PUBLISH|COST|4-byte callback: 8 B stack in a 128-byte slot, 8 B in a 4-byte one|ok
PUBLISH|DONE|ok=3|fail=0|plain assignment tore 2247 of 250001 calls
```

release_log, the same day: every COST line 20-22 cycles and 0 B (the copy stays in registers). With the call
copying the whole slot (before 2026-10-09) release_log read 35 / 57 / 57 / 155 / 157 cycles and 16 / 40 / 40 / 152 /
152 B for the five COST lines, and the check said MISMATCH.

Raspberry Pi Pico (RP2040), 2026-10-31: sanitize `PUBLISH|DONE|ok=3|fail=0|plain assignment tore 273 of 200001 calls`,
0 UB; COST lines 88 / 88 / 156 / 89 / 281 cycles and 40 / 40 / 72 / 40 / 184 B. release_log 38 / 38 / 40 / 39 / 41
cycles and 16 B on every line (the M0+ cannot keep a copy in registers the way the M33 does, but it no longer grows
with the slot).

2026-10-08, sanitize (clang, then gcc), before the COST phase:

```
PUBLISH|PLAIN|replaced 7790016 times|250002 ticks|250002 calls|48 torn|0 found empty|ok
PUBLISH|PUBLISH|replaced 4684928 times|279559 ticks|161328 calls|0 torn|118231 found empty|ok
PUBLISH|ASSIGN_CALLABLE|replaced 5001600 times|255279 ticks|234167 calls|0 torn|21112 found empty|ok
PUBLISH|DONE|ok=2|fail=0|plain assignment tore 48 of 250002 calls

gcc:  PLAIN ... 199983 calls|31481 torn ...   PUBLISH ... 0 torn ...   ASSIGN_CALLABLE ... 0 torn ...
```

The plain phase's torn count depends on how the compiler copies the captures (clang: words, 48 in a quarter of a
million calls; gcc: smaller pieces, one call in six). The Pico ran it on 2026-10-31 (above).
