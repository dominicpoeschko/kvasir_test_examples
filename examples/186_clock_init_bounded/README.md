# 186_clock_init_bounded

Every wait of the RP clock init is bounded, and a clock init that keeps failing at boot ends in a degraded boot - in
every RP image - that switches the clock tree up once the sources come back. A crystal that does not start or a PLL
that does not lock makes `DefaultClockSettings::coreClockInit()` give up at that step instead of hanging the boot (or a
resus repair, with interrupts masked); `Kvasir::Clocks::initResult()` reads from the registers where it stopped. At
boot the image panics with `Panic::Cause::clockInit` and reboots - up to `Kvasir::Clocks::DegradedBoot`'s limit; the
next boot runs on a degraded tree, only as far down as the failure needs (the ring oscillator without a crystal, the
crystal when only PLL_SYS failed), says why in its boot report, and its main loop tries the crystal and the PLLs again
on a backoff. A healthy board cannot be made to fail its clock init, so a DMA channel breaks one source on purpose,
over and over, while an init runs (`HW::ClockSaboteur`, `common/ClockSaboteur.hpp`). A tour across six boots (three
failed boots: `FailedBoots`, the entry's default); it judges itself: `CLKINIT|CHECK|...` lines, then
`CLKINIT|DONE|ok=..|fail=..`.

## What it shows

- **`Kvasir::Clocks::initResult()` / `initFinished()`** (`chip/rp_common/clock_config.hpp`): coreClockInit runs before
  `initMemory()` and writes registers only (kvasir_work CLAUDE.md "coreClockInit only sets up clocks"), so the outcome
  is read back afterwards. Its first step turns clk_usb and clk_adc off and its last turns them on from PLL_USB: both
  running from PLL_USB = every wait held (one load each in the boot that works). Otherwise the first fact of the
  finished tree that does not hold names the step: `core voltage not set` (RP2350 above 150 MHz), `crystal oscillator
  not stable`, `PLL_SYS did not lock`, `PLL_USB did not lock`, `clock switch did not take`; `degraded, on a fallback
  tree` for DegradedBoot's trees (`Kvasir::Clocks::degradedTree()` says which).
- **The bounds** (`chip/rp_common/WaitBounds.hpp`), each counted at the clock the wait runs on:
  `Chip::XoscStableBoundFor<StartupMs>` (three times the startup delay, never under 100 ms: 100 ms for the default
  `Clocks::XoscMeasured`, whose 1 ms delay is followed by its frequency counts) at clk_ref's ceiling on the ring oscillator
  (`Rp::ChipTraits::clkRefOnRoscHzCeiling`: RP2040 12 MHz, RP2350 25 MHz, clk_ref's maximum); `Chip::PllLockBound<Hz>`
  (10 ms, no datasheet time) at the crystal for PLL_SYS and at PLL_SYS for PLL_USB.
- **clk_ref on the ROSC divided to its ceiling** (`Kvasir::Clocks::onRingOscillator()`): the divisor comes from ROSC.DIV
  (an RP2350 A3+ boot ROM runs the ROSC at divisor 2, up to 96 MHz: CLK_REF_DIV 4), a growing divisor before the
  source, a shrinking one after it. The Feather is an A2 (ROSC.DIV 8: CLK_REF_DIV 1 at the 25 MHz ceiling).
- **At run time** (interrupts masked, the flash on the timing that reads at any clk_sys - as the resus handler runs
  it): PLL_SYS powered down faster than it can lock gives `PLL_SYS did not lock` after the bound (40 ms on the Feather:
  60 000 polls at 12 MHz) with clk_sys at 12 MHz; the crystal switched off gives `crystal oscillator not stable` with
  clk_sys on the ROSC. A second, undisturbed init repairs the tree each time.
- **DegradedBoot is in every RP image, not in this list**: the chip adds `Kvasir::Clocks::DegradedBoot<ClockSettings>` to
  every primary Startup list for the list's ClockSettings (`Startup::ChipEntries`, `chip/rp_common/DegradedBoot.hpp`;
  listed by hand it is a compile error). Here the ClockSettings is `BootClockSettings`, derived from the board's
  `DefaultClockSettings::Settings`: its tree is judged (`initFinished`), degraded (`degradedClockInit`) and switched up
  (`startSources`, `switchToSources`, `flashAfterSwitchUp`) by Settings' members. The example names
  `DegradedBoot<BootClockSettings>` only for its `report()`.
- **At boot, the crystal: three boots that panic**: the first boot writes `CrystalMagic | 4` into WATCHDOG SCRATCH0 and
  reboots (`Chip::reboot()`, the printer asked to stay away 30 s). Each of the next boots' own ClockSettings
  (`BootClockSettings`, registers only) counts the word down and breaks the crystal during its init; DegradedBoot counts
  the failed boots in `.noInit` (its `postMemoryInit`, after initMemory), `DefaultClockSettings::peripheryClockInit()`
  raises `Panic::Cause::clockInit` (detail = the `InitResult`) for the first `FailedBoots` of them, the default reaction
  records it and reboots. The first of them stopped at the crystal, before the TIMER's tick: `clockInitFailed` releases
  the TIMER before its log line and the record, and the record keeps the TIMER's time (`Port::FreeRunningUs`, the panic
  record's `timeUs()`). A time that is not 0 in the next report is the check that the release happened.
- **The fourth runs degraded on the ring oscillator**: clk_ref and clk_sys on the ROSC, clk_ref divided to the
  crystal's frequency at most (Feather: ROSC.DIV 8, CLK_REF_DIV 2) so the TIMER's and the watchdog's ticks - CYCLES =
  the crystal's MHz of clk_ref - last at least their microsecond (slow, never fast: a watchdog bites late, never early),
  clk_peri on clk_sys, clk_usb and clk_adc on the ROSC; the boot report says why (`boot: clocks degraded: ...`, the
  chip's `Port::StartNotes` line in `Boot::logBoot`), right after the reset cause and before the panic record ("3 since
  the last report"). The frequency counter sees clk_sys equal to clk_ref.
- **The switch-up**: `DegradedBoot::turn()` in the main loop (`Startup::run<Kvasir::Hook::MainLoop>()`) tries on a
  backoff (100 ms, 200 ms, ... up to 10 s, on the TIMER). The example keeps the crystal off with the saboteur first:
  two tries fail (`crystal oscillator not stable`), without holding the loop (`crystalStarted()` starts the crystal and
  looks again at the next try). Then it lets it start: the next try brings PLL_SYS and PLL_USB up with interrupts on
  (`startSources`), switches with interrupts masked (`switchToSources`), and writes the flash's full-speed divider
  (`flashAfterSwitchUp`): clk_sys 150 MHz, `initResult` ok. RP2350: the degraded boot's `peripheryClockInit` set the
  flash's read mode up already (quad enable, continuous EBh) with the final timing but the boot's divider, so the
  switch-up writes `M0_TIMING.CLKDIV` alone - the one field the QMI takes while it fetches (RP2350 datasheet, M0_TIMING):
  QMI `M0_RFMT`, `M0_RCMD` and the rest of `M0_TIMING` read the same before and after it (no XIP-off command, no mode
  change, nothing that needs an idle QMI at run time, while another core could fetch from flash).
- **At boot, PLL_SYS alone, right after**: the next boot's init breaks only PLL_SYS (`PllMagic | 1`). No boot finished
  its init since the crystal's failures, so DegradedBoot's count still stands and this boot runs degraded at once, no
  panic - **on the crystal, which runs**: clk_ref (undivided) and clk_sys on the XOSC, the TIMER's tick 12 cycles of the
  crystal (exact), the boot report names `PLL_SYS did not lock` and the crystal tree. Its tries fail while the saboteur
  keeps PLL_SYS down (`PLL_SYS did not lock`, clk_sys stays on the crystal: the saboteur moves clk_sys only when it runs
  from PLL_SYS), then it switches up.
- **USB re-attach**: the image is a CDC device (`Kvasir::USB::CdcAcm`). While clk_usb runs from the ROSC or the crystal
  the host cannot enumerate it and gives up; after each switch-up DegradedBoot takes it off the bus (the D+ pull-up,
  `USB::Rp::Reattach`, `chip/rp_common/usb/Reattach.hpp`) for 200 ms and puts it back, and the host enumerates it again
  (`Usb::isConfigured()`). Judged only when a host enumerated the device at the tour's start (a board without a USB
  cable logs `no host ... not judged`).
- **The RP2350's bus filter**: ACCESSCTRL lets the DMA write neither PLL_SYS nor XOSC by default (RP2350 datasheet 10.6,
  Table 996); the saboteur opens it for its run with field writes that name the `PASSWORD` key (0xacce, a write key
  of the chip's SVD since step 132d).

## Wiring

None.

## Run it

```sh
K=Kvasir_SDK/tools/kvasir_bench.py; B=test_examples/build; T=186_clock_init_bounded_sanitize
python3 $K printer start $B $T && python3 $K flash $B $T --no-build \
  && python3 $K wait-for $B $T 'CLKINIT\|DONE' --timeout 400 && python3 $K ub $B $T
```

One printer for the whole tour (`printer start` first): the reboots' lines are its history. The three panic boots
fall into the printer's 30 s stay-away; their lines are not read ("3 boots passed unread"), their records are. The USB
checks need the board's USB port on a host (the Feather and the Pico on this bench are); without one they are logged,
not judged.

## Expected log

From `186_clock_init_bounded_sanitize` on the Feather RP2350 (2026-10-22, step 132e; the TIMER check 2026-10-23, step
132f; `kvasir_bench.py ub` = 0; the USB device's own debug lines - bus resets, the address, "Device configured" - left
out). The log's time is SysTick's: on the ROSC it runs clockSpeedValue / clk_sys slow. The read-mode check is the RP2350's
(QMI): the Pico's tour ends `ok=19`, its panic at 3860 us (ROSC.DIV 16 there: CLK_REF_DIV 1 on the ROSC at the
crystal's 12 MHz too).

```
186_clock_init_bounded: reset cause core_reset: the tour starts
CLKINIT|BOUNDS|XOSC stable: 1250000 polls (100 ms at 25000000 Hz, clk_ref's ceiling on the ROSC)|PLL_SYS lock: 60000 polls (10 ms at 12000000 Hz, the crystal)
CLKINIT|boot: initResult ok, clk_sys 150004 kHz
CLKINIT|CHECK|the boot's clock init finished: initResult ok, clk_sys at full speed, not degraded|ok
CLKINIT|USB|a host enumerated the device: true
CLKINIT|PLL_SYS broken: initResult PLL_SYS did not lock after 48439 us, clk_sys 12008 kHz; repaired: ok, 150000 kHz
CLKINIT|CHECK|a PLL that does not lock: the init gives up after its bound, clk_sys on the crystal|ok
CLKINIT|CHECK|the next init repairs the tree|ok
CLKINIT|crystal broken: initResult crystal oscillator not stable, clk_ref on the ROSC at ROSC.DIV 8 / CLK_REF_DIV 1; repaired: ok, 150000 kHz
CLKINIT|CHECK|a crystal that does not start: the init gives up|ok
CLKINIT|CHECK|clk_ref on the ROSC divided to its ceiling|ok
CLKINIT|CHECK|the next init repairs the tree|ok
CLKINIT|STEP|the next 4 boots break the crystal during their clock init: 3 panic, then one runs degraded
⚠ 3 boots passed unread (boots that logged 399 -> 402)
boot: ... reset cause: watchdog_timer
boot: clocks degraded: the clock init failed in 4 boots in a row (crystal oscillator not stable), this one runs on the ring oscillator - no USB; the ADC, SysTick and the dividers computed for the full clock off; the TIMER and the watchdog slow, never fast; the crystal and the PLLs are retried from the main loop
the run before this one ended in a panic: clock init failed, PC=0x10008229, detail 2, at 4719 us (3 since the last report)
CLKINIT|previous boot: panic clock init failed, detail 2 (crystal oscillator not stable), at 4719 us of the TIMER, 3 since the last report
CLKINIT|CHECK|the broken boots before this one panicked: clock init failed, the crystal not stable, FailedBoots of them|ok
CLKINIT|CHECK|the clock-init panic released the TIMER first: the record's TIMER time is not 0|ok
CLKINIT|degraded: true, on the ring oscillator, cause crystal oscillator not stable, after 3 failed boots; initResult degraded, on a fallback tree, clk_sys on clk_ref true, clk_ref on the ROSC true at ROSC.DIV 8 / CLK_REF_DIV 2, clk_sys / clk_ref x 12000 kHz = 12008 kHz
CLKINIT|CHECK|the next boot runs degraded on the ring oscillator: DegradedBoot names the crystal and the boots before it|ok
CLKINIT|CHECK|the tree: clk_sys on clk_ref on the ROSC, clk_usb on the ROSC (initResult degraded)|ok
CLKINIT|CHECK|clk_ref on the ROSC at most at the crystal's frequency: the TIMER's tick slow, never fast|ok
CLKINIT|crystal kept off: 2 tries, the last crystal oscillator not stable, still degraded: true, USB configured false
CLKINIT|CHECK|while the crystal stays off every try fails and the boot stays degraded|ok
clocks: switched up from the ring oscillator after 4 tries: crystal and PLLs running, ok; the USB device off the bus for a re-attach
CLKINIT|switched up: true after 4 tries; initResult ok, clk_sys 150000 kHz
CLKINIT|CHECK|the crystal starts: the main loop switches the tree up, full speed, initResult ok|ok
CLKINIT|flash read mode: degraded RFMT 0x482a8 RCMD 0xa0eb TIMING 0x40002204, switched up RFMT 0x482a8 RCMD 0xa0eb TIMING 0x40002202
CLKINIT|CHECK|the degraded boot set the flash's read mode up: the switch-up changed CLKDIV only|ok
clocks: the USB device is back on the bus: the host enumerates it again
CLKINIT|USB|after the switch-up from the ring oscillator: off the bus true, enumerated again true
CLKINIT|CHECK|the USB device re-attaches after the switch-up: the host enumerates it again|ok
CLKINIT|STEP|the next boot breaks PLL_SYS alone: it runs degraded at once, on the crystal
boot: ... reset cause: watchdog_timer
boot: clocks degraded: the clock init failed in 4 boots in a row (PLL_SYS did not lock), this one runs on the crystal - no USB; the ADC, SysTick and the dividers computed for the full clock off by clockSpeedValue / the crystal; the TIMER and the watchdog exact; the crystal and the PLLs are retried from the main loop
CLKINIT|previous boot: panic record false; degraded true, on the crystal, cause PLL_SYS did not lock, after 3 failed boots
CLKINIT|CHECK|a boot whose init fails after a switch-up runs degraded at once: PLL_SYS did not lock, on the crystal|ok
CLKINIT|degraded on the crystal: initResult degraded, on a fallback tree, clk_ref on the XOSC true / CLK_REF_DIV 1, clk_sys on clk_ref true, 12008 kHz, TIMER tick 12 cycles
CLKINIT|CHECK|the tree: clk_ref and clk_sys on the crystal, the TIMER and the watchdog ticking exact microseconds|ok
CLKINIT|PLL_SYS kept down: 2 tries, the last PLL_SYS did not lock, still degraded: true, still on the crystal true
CLKINIT|CHECK|while PLL_SYS stays down every try fails and the boot stays on the crystal|ok
clocks: switched up from the crystal after 3 tries: crystal and PLLs running, ok; the USB device off the bus for a re-attach
CLKINIT|switched up: true after 3 tries; initResult ok, clk_sys 150000 kHz
CLKINIT|CHECK|PLL_SYS locks: the main loop switches up from the crystal, full speed, initResult ok|ok
clocks: the USB device is back on the bus: the host enumerates it again
CLKINIT|USB|after the switch-up from the crystal: off the bus true, enumerated again true
CLKINIT|CHECK|the USB device re-attaches after the switch-up: the host enumerates it again|ok
CLKINIT|DONE|ok=20|fail=0
```
