# 157_safe_state

One safe state for every fatal path. The image's outputs - the LED, a PWM output and an entry in core 1's list - say
what "off" means as `Hook::SafeState` entries; one line makes `Startup::SafeStateOf<Startup>` the image's
`Panic::FatalStartReaction`, and every fatal path runs it. A tour across reboots: each boot checks how often the entries of
both cores ran on the path the boot before set off and what the PWM output was left at, then sets off the next path.
The panics end in the default handler (record, then the chip's reboot): the image names no handler of its own.

## What it shows

- **The hooks' role names**: `Panic::FatalStartReaction`, core 1's `Fault::HandlerFor<Kvasir::Fault::Options{.reserveBytes =
  2048}, Core1StackTop>`; the table of hooks is in `kvasir/Port/Hooks.hpp`.
- **`Kvasir::Startup::SafeStateOf<S>`** (`Kvasir_SDK/src/kvasir/StartUp/SafeState.hpp`): every
  `Extend<Hook::SafeState, &f>` of both cores' lists - core 1's `SecondaryCore` list too - in list order, in one
  out-of-line function, without the hook profiler.
- **The one line**, after `using Startup = ...` and before `template struct Start<Startup>`:

  ```cpp
  template<>
  struct Kvasir::Panic::FatalStartReaction<Kvasir::Tag::User> {
      using type = Kvasir::Startup::SafeStateOf<::Startup>;
  };
  ```

  `::Startup`: inside the specialisation a plain `Startup` is the namespace `Kvasir::Startup`. Without the line,
  `Start<S>` does not compile ("the Startup list extends Kvasir::Hook::SafeState, but the fatal start does not run it:
  add ..."); after `template struct Start<Startup>` it is the compiler's "explicit specialization after instantiation".
- **How often it runs** (each entry counts its runs in `.noInit`):
  - a logged panic (`KVASIR_PANIC`): 2 - `beginFatal()` before the line, the dispatch after `cpsid i`;
  - a log-less `Panic::raise()`: 1 - the dispatch;
  - a fault with a log (this sanitize image): 3 - the fault handler's default clean-up (`Fault::Options::cleanUp`), the
    dump's `beginFatal()`, the dispatch of the panic `Fault::OnFault::Panic` raises; 2 in an image without a log;
  - a `KVASIR_PANIC` on core 1: 2, and core 0's entries ran too.
- **chip_rp_common PWM's opt-in `safeDuty`**: the driver's own SafeState entry writes the compare value (0 here);
  `Observer`, the next entry in list order, reads it back. Without `safeDuty` a PWM adds no entry.
- **The other core stopped after the safe state** (`Port::StopOtherCore`, chip_rp_common `StopOtherCore.hpp`): a
  panic on core 0 resets core 1 into the boot ROM right after the dispatch's safe state; a panic on core 1 parks core
  0 in its NMI (core 1 forces core 0's IO_QSPI interrupt, which core 0 routed to its NMI before the launch:
  `Multicore::Core0Park` in chip_rp_common `Multicore.hpp`; the PSM cannot stop core 0, RP2350-E19). The next boot
  counts the other core's loop turns after the last start: a handful on every step.
- **The default fatal end**: no `Panic::PanicReaction` of the image's own, every panic reboots the chip.

Not shown: a panic before the peripherals' init. The safe state then runs before the PWM block is out of reset; the
driver's entry reads `RESETS.RESET_DONE.PWM` first and does nothing. Nothing in an image can set off a panic that
early without a test hook in the start code.

## Expected log

Feather RP2350 and Pico RP2040, sanitize, measured 2026-10-19:

```
SAFE|STEP|0|KVASIR_PANIC on core 0
SAFE|CHECK|0|KVASIR_PANIC on core 0|cause=KVASIR_PANIC|core0 starts=2|core1 starts=2|expected 2|pwm cc=0|other core 1 (stopped): N turns after the safe state|ok
SAFE|STEP|1|Panic::raise(user), no line
SAFE|CHECK|1|Panic::raise(user), no line|cause=KVASIR_PANIC|core0 starts=1|core1 starts=1|expected 1|pwm cc=0|other core 1 (stopped): N turns after the safe state|ok
SAFE|STEP|2|an undefined instruction (udf) on core 0
SAFE|CHECK|2|an undefined instruction (udf) on core 0|cause=fault|core0 starts=3|core1 starts=3|expected 3|pwm cc=0|other core 1 (stopped): N turns after the safe state|ok
SAFE|STEP|3|KVASIR_PANIC on core 1
SAFE|CHECK|3|KVASIR_PANIC on core 1|cause=KVASIR_PANIC|core0 starts=2|core1 starts=2|expected 2|pwm cc=0|other core 0 (parked): N turns after the safe state|ok
SAFE|DONE|ok=4|failed=0
```

N was 3-4 on both boards on every step, the core-1 step too (measured after the NMI park; before it that step showed
4.6 M (Pico) / 5.5 M (Feather) turns of core 0).
Each boot also prints the boot report ("the run before this one ended in a panic: ..."; the fault step a fault record
and a panic "fault", detail 3 on the M0+, 6 on the M33). The `SAFE|DONE` line repeats every 2 s.

## Running it

```
K=Kvasir_SDK/tools/kvasir_bench.py; B=test_examples/build; T=157_safe_state_sanitize   # build_pico for the Pico
python3 $K printer start $B $T
python3 $K flash $B $T
python3 $K wait-for $B $T 'SAFE\|DONE' --timeout 80
python3 $K ub $B $T
python3 $K printer stop $B $T
```

A panic on core 1 takes about a second to reboot the chip under a printer (its line, the drain, the announced
reset): core 0 waits 5 s for it.
