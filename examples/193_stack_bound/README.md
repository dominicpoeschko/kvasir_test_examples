# 193_stack_bound

The static worst-case stack bound of an image, next to the high water the board measured. Every image's post-link
writes the bound (Kvasir_SDK `cmake/tools/stack_bound.py`): `<target>_stack.txt` and `<target>_stack.json` next to the
ELF, per core. The firmware cannot know its own bound, because it is computed after the link. So the example logs only
what it measured, and `kvasir_bench.py stack` puts the two side by side.

## What it shows

- **A path the run does not take is in the bound.** `request` 1 runs a deep call chain once: `deepPath` -> `mid` (256 B
  of locals) -> `leaf` (512 B). `request` 2 runs the same chain through the function pointer `viaPointer`. The run
  takes neither unless asked; the bound counts the chain either way.
- **A function pointer, resolved by a note.** `notes.txt` (`STACK_BOUND_NOTES` in `add_example`) says what
  `viaPointer` calls: `calls main *deepPath`. Without that line the report says `!main: indirect call blx r1 @0x...`
  and the bound is a LOWER BOUND that names the call.
- **Interrupts nest by priority level.** TIMER alarm 0 at NVIC level 1 has a 1 KiB frame and preempts alarm 1 at
  level 2, which spins 300 us (`nested` counts the times it happened). SysTick stays at level 0. The bound sums the
  deepest handler of each level, plus one exception frame each (36 B: no FP instruction in the image), because only a
  strictly higher level preempts. The levels come from the table Startup leaves in the non-loaded section
  `.kvasir.isr_levels`. A handler that ends the run (an unhandled interrupt, the NMI, a fault on the stack) counts once,
  as the "fault class".
- **STACK_BOUND_CHECK.** A bound over `MIN_STACK_SIZE` (minus the 32-byte stack protector), over `CORE1_STACK_SIZE`,
  or over the fault handler's reserve fails the link. With the default 4 KiB, sanitize's 4144 B failed it, so the
  example takes `MIN_STACK_SIZE 8k`.
- **LOWER BOUND, and why - and STACK_BOUND_EXACT.** Every RP image here calls into the boot ROM (the flash's XIP
  functions, the ROM reboot). Since 2026-11-03 `chip_rp2350/stack_bound.txt` budgets each ROM function such an image
  calls (`rom <fn> <bytes>`: measured with `chip_rp2350/tools/rom_stack.py` on the A2 and A4 ROMs, the larger of the
  two), so on the RP2350 the bound is exact - and the example takes `STACK_BOUND_EXACT`: a LOWER BOUND (an indirect
  call or a ROM call no note covers) would fail the link like an overflow does. The RP2040's ROM has no budgets yet:
  its trees report a LOWER BOUND that names each caller, and keep `STACK_BOUND_CHECK` alone. Before the budgets the
  RP2350 report read `!Kvasir::Flash::XipDisabler::disable(): calls into the boot ROM (2 site(s), not measured)` and
  five lines like it.
- **`kvasir_bench.py stack`** prints `static bound N B (LOWER BOUND) (this ELF), measured M B` under the measured line.
  A measurement above a bound that is not a lower bound is an error (exit 1): a bug of the analysis.

The gap between "measured" and "bound" is what the run did not do: the request paths, the alarms preempting each other
at their deepest point, an error path (a UB report or a failed canary logs from where it happened, counted once).

## The report

`build/193_stack_bound_sanitize_stack.txt` (Feather, clang 23, 2026-11-03: no LOWER BOUND since the ROM budgets):

```
193_stack_bound_sanitize.elf: 214 functions, 203 frames from .stack_sizes, 9 read from the code (__aeabi_memclr, ...)
exception frame 36 B (basic: no FP instruction); levels from .kvasir.isr_levels
core 0  entry ResetISR                                                        1288 B LOWER BOUND
        level 1                Kvasir::Timer::Alarm<Kvasir::Timer::TimerC... +  1508 B  (vectors 16)
        fault class (once)     Kvasir::Nvic::DefaultIsrs::onIsr()            +   804 B  (vectors 2,3,4,5,6,7...)
        level 2                Kvasir::Timer::Alarm<Kvasir::Timer::TimerC... +   508 B  (vectors 17)
        level 0                Kvasir::Systick::SystickClockBase<Kvasir::... +    36 B  (vectors 15)
        bound                                                                4144 B   MIN_STACK_SIZE 8192 B - 32 B protector: ok
        fault Kvasir::Fault::HandlerFor<...> (own SP) 1152 B; room below its SP 479968 B, reserve 16384 B
deepest path, core 0: ResetISR 0 > Startup<...> 24 > main 48 > deepPath 8 > mid 280 > leaf 536 > ...
```

The other variants: release 2392 B, release_log 3080 B, debug 3304 B (2026-11-01, then each a LOWER BOUND for the ROM
calls alone).
`size_report.py stack build/193_stack_bound_sanitize.elf --notes chip_rp2350/stack_bound.txt --notes
examples/193_stack_bound/notes.txt --path` prints the same with the whole chain.

## Run it

```sh
K=Kvasir_SDK/tools/kvasir_bench.py; B=test_examples/build; T=193_stack_bound_sanitize
python3 $K printer start $B $T && python3 $K flash $B $T --no-build && python3 $K wait-for $B $T 'STACK\|USED'
python3 $K stack $B $T
python3 $K poke $B $T request 1 && python3 $K wait-for $B $T 'STACK\|DEEP'
python3 $K poke $B $T request 2 && python3 $K wait-for $B $T 'request 2'
python3 $K stack $B $T; python3 $K ub $B $T; python3 $K printer stop $B $T
```

To see the check fail the link: `MIN_STACK_SIZE 4k` in its `add_example` line (or `1k`), then build `193_stack_bound_
sanitize`: `stack_bound: 193_stack_bound_sanitize.elf: STACK_BOUND_CHECK failed: core 0: bound 4144 B > MIN_STACK_SIZE
4096 B - 32 B protector = 4064 B`, and the ELF is removed (as after every failed post-link step).

Run on the Feather (Base Black) on 2026-11-01, sanitize: measured 1328 B against the bound 4144 B before and after both
requests, 51 nested alarm entries in 12 s, ub 0. Pico (RP2040, a test_examples tree for board=pico), sanitize: bound
4264 B (release 2424, release_log 3184, debug 3488), measured 1368 B (a band painted through the printer: the plan's
`measure2.py`), ub 0; all four variants build warning-free there.

## Expected log

```
boot: test_examples(...) reset cause: coreReset
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
STACK|BOOT|stack 496416 B|static bound: <target>_stack.txt next to the ELF, kvasir_bench.py stack
STACK|USED|1368|big 99|small 137|nested 4               <- every second; nested grows when alarm 0 hits alarm 1
$ kvasir_bench.py poke build 193_stack_bound_sanitize request 1
STACK|DEEP|request 1|1
$ kvasir_bench.py poke build 193_stack_bound_sanitize request 2
STACK|DEEP|request 2|1
$ kvasir_bench.py stack build 193_stack_bound_sanitize
stack 0x20000018..0x20079338: 496416 bytes, deepest use so far 1328 bytes (0.3 %), 495048 bytes never touched
  core 0: static bound 4144 B (LOWER BOUND) (this ELF), measured 1328 B (32 % of it)
```

`STACK|USED` is the firmware's own count (`StackHighWater<>`), `stack` the printer's read of the same pattern: they
differ by a few words (where each starts counting).
