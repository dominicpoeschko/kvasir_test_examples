# 158_default_fatal_end

The default end of every fatal path. The image names no panic handler and keeps the board's `Fault::HandlerFor<>`: a
panic and a fault each record what happened, then the chip reboots - with a debugger attached or not, with a log
printer listening or not. A tour across those reboots: boot 1 sets off a `KVASIR_PANIC`, boot 2 an undefined
instruction (a fault), boot 3 checks both records and says the tally every 2 s.

## What it shows

- **The hooks' role names**: the default reaction `Panic::OnPanic::Default`, `Panic::FatalStartReaction`,
  `Fault::HandlerFor<>`; the table of hooks is in `kvasir/Port/Hooks.hpp`.
- **`Kvasir::Panic`'s default handler** (`Kvasir_SDK/src/kvasir/Runtime/Panic.hpp`, `OnPanic::Default`): the record,
  `uc_log::drain()`, then the chip's reboot through its late port hook `Port::Reboot<Tag::User>`
  (`Kvasir_SDK/src/kvasir/Port/Hooks.hpp`; chip_rp_common `Reboot.hpp`: the boot ROM's reboot, announced to the
  printer). A chip package without the hook keeps the halt.
- **`Fault::HandlerFor<>`'s default reaction `Fault::OnFault::Panic`** (the hook `Fault::FaultReaction`; was the
  action `Panic::FaultAction` of the positional `Fault::Handler<>`): a fault ends where a panic ends - the fault record and
  a panic record "fault" whose detail is the exception number (3 HardFault on the M0+, 6 UsageFault on the M33).
- **What the default does not look at**: halting debug. The image's own `Panic::FatalStartReaction` notes
  `Core::haltingDebug()` at each fatal start - `on` on the Feather under a printer, `off` there without one, `unknown`
  on the Pico - and every one of them reboots. An image that wants the halt names `Panic::OnPanic::Halt`
  (81_panic_halt); `OnPanic::Wait` waits for a watchdog; `OnPanic::Reset<R>` takes a reboot of its own.
- **The bounded wait before a fatal reset**: when the last fatal reset was announced to a listening printer and none
  listens now (it is still reconnecting, or it went away), the default waits up to 3 s for it, so the reset does not
  fall into its reconnect. Timed by the chip's microsecond counter: chip_rp_common's clock set-up starts the TIMER's
  tick in every image (this one clocks its loop with SysTick), so the wait is ~3 s when the printer has gone for good
  (before that, ~70 s on the Pico and ~100 s on the Feather of counted polls).
- **`Kvasir::Boot::logBoot()`**: the next boot names the panic and the fault.

## Expected log

Feather RP2350 and Pico RP2040, sanitize, measured 2026-10-19:

```
DEFAULT-END|STEP|0|KVASIR_PANIC in 5 s
...the run before this one ended in a panic: KVASIR_PANIC, PC=..., detail 0, at ... us
DEFAULT-END|BOOT|after step 0|record KVASIR_PANIC|detail 0|halting debug at the fatal start on      (Pico: unknown)
DEFAULT-END|STEP|1|udf (a fault) in 5 s
...the run before this one ended in a fault ...: PC=... (the udf)
...the run before this one ended in a panic: fault, PC=..., detail 6, at ... us                      (Pico: detail 3)
DEFAULT-END|BOOT|after step 1|record fault|detail 6|halting debug at the fatal start on
DEFAULT-END|DONE|reboots=2|panic=1|fault=1|fault detail=6|halting debug at the last fatal start=on|printer heard the last=1
```

The run without a printer (below) ends in `reboots=2|panic=1|fault=1|...|halting debug at the last fatal start=off|
printer heard the last=0` on the Feather (`unknown` on the Pico).

## Running it

```
K=Kvasir_SDK/tools/kvasir_bench.py; B=test_examples/build; T=158_default_fatal_end_sanitize   # build_pico: the Pico
python3 $K printer start $B $T
python3 $K flash $B $T
python3 $K wait-for $B $T 'DEFAULT-END\|DONE' --timeout 60
# the same tour unheard: a fresh start, the printer away, back after the tour
python3 $K reset $B $T
python3 $K printer stop $B $T
sleep 150
python3 $K printer start $B $T
python3 $K wait-for $B $T 'DEFAULT-END\|DONE' --from-now --timeout 10
python3 $K ub $B $T
python3 $K printer stop $B $T
```
