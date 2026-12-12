# 149_crash_record_format

A crash-record format of the application's own: `Kvasir::CrashRecord::Format`, the extension point in
`Kvasir_SDK/src/kvasir/Runtime/CrashRecord.hpp`. The format here keeps the default (`Full<>`) panic record and adds what the
application wants besides - a count of every panic since the tour started, in a CRC-checked `.noInit` record of its
own (`Kvasir::Persistent`). A tour across boots: each boot checks what the panic of the boot before left behind,
through the SDK's own readers (`Boot::takePrevious`, `logBoot`), then sets off the next panic; the last boot prints
`FORMAT|DONE|ok=..|failed=..`.

## What it shows

- **A format is a struct with its `options`, a `Panic` part and a `Fault` part** (`CrashRecord::Format<P>`),
  injected with one line before anything instantiates the panic path - as `Full<{...}>` is:

  ```cpp
  struct CountingFormat {
      using Default = Kvasir::CrashRecord::Full<>;
      static constexpr Kvasir::CrashRecord::Options options = Default::options;
      struct Panic : Default::Panic {   // recorded(), cause(), take(): Full's
          static void record(Kvasir::Panic::Info const& info) {
              Example::panicsInAll.update([](std::uint32_t& n) { n = n + 1; });
              Default::Panic::record(info);
          }
      };
      using Fault = Default::Fault;
  };
  template<> struct Kvasir::CrashRecord::RecordFormat<Kvasir::Tag::User> { using type = CountingFormat; };
  ```

  (the late hook `RecordFormat`; the table of hooks is in `kvasir/Port/Hooks.hpp`)

- **The Panic part's four operations** (`CrashRecord::PanicPart`, `Runtime/Panic.hpp`): `recorded()`, `cause()`,
  `record(Info)` (from the panic handler: interrupts masked, no log, no wait), `take()` (once, for the boot report).
  Here three are inherited from Full's and `record()` is replaced.
- **The Fault part reused** (`using Fault = Full<>::Fault`; its members: `CrashRecord::FaultPart`,
  `Runtime/FaultRecord.hpp`). The fault handler writes `Fault::lastFault` (and `lastStack<N>`) with the format's
  `options`, so a Fault part of its own reads those.
- **Nobody asks which format it is**: `Panic::record`, `takeLastPanic`, the fault handler's panic check,
  `Boot::takePrevious`/`logBoot` and `BootGuard` all call the format's parts (`CrashRecord::Records<Anchor>`).
- A part that lacks an operation is a compile error naming `CrashRecord::PanicPart` / `FaultPart` (host test
  `Kvasir_SDK/tests/crash_record_format_tests.cpp`).

## Wiring

None.

## Running it

```
K=Kvasir_SDK/tools/kvasir_bench.py
JLINK_PROBE='Base Black' python3 -B $K flash test_examples/build 149_crash_record_format_sanitize
python3 -B $K wait-for test_examples/build 149_crash_record_format_sanitize 'FORMAT.DONE' --timeout 60
python3 -B $K ub test_examples/build 149_crash_record_format_sanitize
```

## Expected log

Feather RP2350 and Pico, `149_crash_record_format_sanitize` (`kvasir_bench.py ub` = 0 on both; the PC differs per
board):

```
149_crash_record_format: reset cause run_low: the tour starts (3 panics)
FORMAT|STEP|0|KVASIR_PANIC
the run before this one ended in a panic: KVASIR_PANIC, PC=0x10000f43, detail 0 (1 since the last report)
FORMAT|CHECK|0|panic recorded true|panics in all 1|ok
FORMAT|STEP|1|KVASIR_PANIC
the run before this one ended in a panic: KVASIR_PANIC, PC=0x10000f43, detail 0 (1 since the last report)
FORMAT|CHECK|1|panic recorded true|panics in all 2|ok
FORMAT|STEP|2|KVASIR_PANIC
the run before this one ended in a panic: KVASIR_PANIC, PC=0x10000f43, detail 0 (1 since the last report)
FORMAT|CHECK|2|panic recorded true|panics in all 3|ok
FORMAT|DONE|ok=3|failed=0
```

`Panic::lastPanic` counts the panics since the last report (1 each boot: the boot report takes it); the format's own
record counts every panic of the tour. The format keeps Full's panic record, the one crash-record format.
