# 166_log_fan_out_multicore

One log record of either core goes to several backends at once (`FanOutBackendMulticore`,
`Kvasir_SDK/uc_log/src/uc_log/FanOutBackend.hpp`). The example brings its own log backend (`Backend.hpp`, through
`EXAMPLES_LOG_BACKEND_HEADER`, like 132_log_fan_out) with two sinks:

- **`Rtt`**, the primary: an `RttLog` on two cores (`RingLayout<TwoCores<Kvasir::Sio::CpuId>>`), a thread ring and
  one ISR ring per core: 0 core 0 thread, 1 core 0 ISR, 2 core 1 thread (4 KiB), 3 core 1 ISR. It uses
  `IsrPolicy::SingleLevel<>` and `LossPolicy::Counted<>`.
- **`Counter`**: level-blind; it counts whole records per core and context (thread, interrupt).

Core 0 logs from its thread and a TIMER0 alarm (priority 3); core 1 from its thread and its own SysTick
(priority 2). It judges itself: `FANMC|DONE|ok=..|fail=..`.

## What it shows

- **`FanOutBackendMulticore<CoreId, Primary, Others...>`**: the fan-out's contexts are per core
  (`TwoCores<CoreId>`, the Contexts the RTT primary's `RingLayout` names too), so a record on core 1 never shares
  state with one on core 0. Every record of both
  threads and both interrupts reaches the counter, counted on the core and in the context it was logged from.
- **The per-core ISR contract, handed on**: the primary writes its own rings per core, so it declares
  `perCoreIsrContexts`, and the fan-out hands that on with the `SingleLevel` contract
  (`HW::ComBackend::perCoreIsrContexts`, a `static_assert`). Startup then holds "one interrupt level that may log"
  core by core: core 0's level 3 and core 1's level 2 are fine. Behind one core's contexts
  (`-DEXAMPLE166_SHARED_CONTEXTS`, `FanOutBackend`) the fan-out refuses the primary:

  ```
  error: static assertion failed due to requirement 'uc_log::SingleCore::Cores > 1 || ...': FanOutBackend: a
  sink's ISR contexts are per core - give FanOutBackendWith a multicore Contexts (FanOutBackendMulticore<CoreId, ...>, TwoCores<CoreId>)
  ```

- **Losses stay with the primary, per core**: a burst of 1000 records on core 1, each with a 96-byte payload,
  overflows its 4 KiB thread ring while a printer reads (about 100 KiB in 96 ms on the RP2350, 157 ms on the RP2040: more bytes than a J-Link read keeps
  up with - 400 or 4000 records without the payload drained as fast as the RP2350 wrote them, nothing lost). The
  counter still gets all 1000. Each "⚠ N log records lost" line goes in front of core 1's next record that fits, to
  RTT alone (the last one in front of "after the burst": the counter counts 1 record, not 2), and core 0's rings lose
  nothing.

## Wiring

None. RP2040 and RP2350 boards (the trees that build 14_multicore).

## Expected log

`166_log_fan_out_multicore_sanitize` under a printer: `ok=11|fail=0`, `kvasir_bench.py ub` = 0. The printer's
channel column: 0/1 core 0 thread/ISR, 2/3 core 1 thread/ISR. How many records are lost depends on how fast the
printer reads; sanitize runs of 2026-10-20: Feather RP2350 lost 535, 588, 522, 541 of 1000 (4 boots), Pico RP2040
815, 806, 813 (3 boots). Pico 2 W through a Kvasir probe (2026-12-07, 12 boots each): 459-484 with the probe's
release image, 908-933 with its sanitize image (2026-12-12: 446-497 over 36 boots, 896-926 sanitize); the burst is over in 35-39 ms there (a record that is dropped costs
no copy: the slower the reader, the shorter the burst). The check asks that some of the burst was kept, not that
records were lost. The numbers below are the Pico's first boot (185 burst lines arrived, 62 lost lines among them):

```
166_log_fan_out_multicore: core 1 running: true             ch 0
FANMC|THREAD|core 0|1 ... 50                                 ch 0
FANMC|THREAD|core 1|1 ... 50                                 ch 2
FANMC|ISR|core 0|1 ... 20                                    ch 1
FANMC|ISR|core 1|1 ... 20                                    ch 3
FANMC|COUNT|core 0 thread 50|core 0 ISR 20|core 1 thread 50|core 1 ISR 20
FANMC|CHECK|1|core 1 ran its phase|ok
FANMC|CHECK|1|core 0's thread records counted on core 0|ok
FANMC|CHECK|1|core 1's thread records counted on core 1|ok
FANMC|CHECK|1|core 0's interrupt records counted on core 0|ok
FANMC|CHECK|1|core 1's interrupt records counted on core 1|ok
FANMC|BURST|core 1|1 of 1000|0123456789abcdef...           ch 2
⚠ 1 log records lost on this channel (ring full, or no debugger)   ch 2
FANMC|BURST|core 1|... of 1000|...  (and more lost lines)   ch 2
FANMC|BURST|done: counter 1000 of 1000, core 1 thread ring lost 815
FANMC|CHECK|2|core 1 ran its burst|ok
FANMC|CHECK|2|the counter got every burst record, the RTT backend's losses aside|ok
FANMC|CHECK|2|core 1's thread ring (4 KiB) kept what a reader took of the burst|ok
FANMC|CHECK|2|core 0's rings lost nothing|ok
⚠ 118 log records lost on this channel (ring full, or no debugger)   ch 2
FANMC|BURST|core 1|after the burst                           ch 2
FANMC|CHECK|3|the lost line went to the RTT backend alone (counter: 1, not 2)|ok
FANMC|CHECK|3|every loss announced, on its own core's ring|ok
FANMC|DONE|ok=11|fail=0
```
