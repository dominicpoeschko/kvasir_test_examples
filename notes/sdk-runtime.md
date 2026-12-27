# SDK runtime examples: contracts, resets, health, logging

## Core, port and HAL contracts

- **152_core_contract: core primitives** (2026-10-18, refactor plan 3.4): that day, sanitize, ub 0, F and P
  `CORE|DONE|ok=11|fail=0`. F's `haltingDebug()` reads `off` at 0.4 ms under the printer: its session start clears
  C_DEBUGEN for a few ms (kvasir-sdk, IMAGE_CRC entry) - the check only asks `unknown` vs not. Spare lines 26
  (RP2040) / 46 (RP2350) pended by software: exception 42 / 62. Same day 90_announced_reset_sanitize failed its pause
  checks on both (F 4, P 3: measured pauses too short, the printer's status says it stayed away 1500/4000 ms) - also
  without 3.4's AnnouncedReset change (A/B from one snapshot), so not 3.4. Green since step 143 (its rounds 2-4), run
  again 2026-10-25 (step 148 P1): F and P `ANNOUNCE|DONE|ok=14|failed=0|skipped=0`, ub 0 - closed.
- **153_port_contract** (2026-10-18, refactor plan 3.5): that day, sanitize, ub 0, F and P `PORT|DONE|ok=4|fail=0`;
  `PM::resetKind()` read `external` (F, boot line `run_low`) and `watchdogTimeout` (P, `watchdog_timer`) after a
  printer flash.
- **155_hal_vocabulary: the SDK's `kvasir/Hal/`** (2026-10-19, refactor plan 3.14): that day, sanitize, ub 0: F
  `HAL|DONE|ok=6|fail=0` (8-byte frame back over the GPIO0 -> GPIO1 jumper, 0.3 ms after txIdle), P `ok=5|fail=0` (no
  jumper: `LoopbackWired` false on the RP2040, TX + txIdle only). DmaBase has 3 channels for `SpiStack<..., 3>` (SPI
  0/1) + the UART (2).

## Stack and memory protection

- **96's overflow check was layout-dependent** (2026-10-10): `msp == msplim` holds only when the exception frame does
  not fit above the limit; now `msplim <= msp < msplim + one recursion frame` (README: why, with a 144-B case).
- **122_image_protection: MPU, FPU flags, stack high-water mark** (2026-10-09, second aps batch):
  `Kvasir::Mpu::ImageProtection` (chip_rp2350 Mpu.hpp), `Fpu::ExceptionMonitor` (core_cortex_m33 Fpu.hpp),
  `StackHighWater<>`, driven by `kvasir_bench.py poke ... strayRequest N`; also `122_image_protection_ram` (RAM_ONLY,
  the other layout). `IMGPROT|DONE|ok=9|fail=0` F, flash + RAM image, clang + gcc, 0 UB. With a printer attached the
  MPU is off (C_DEBUGEN); `poke ... 0xE000EDF0 0xA05F0000` clears the bit under the running printer and the flash
  image's fault tour runs (IACCVIOL, then DACCVIOL with MMFAR). 43_clock_resus sets `panicOnFailure` (build only: its
  repair always verifies).
- **203_fault_own_stack: `Fault::HandlerFor<{.stackBytes = 2048}>`** (2026-11-03, the aps stack-bound handover):
  main holds 24 KiB (> the 16 KiB reserve), faults below it; the FaultReaction (on the handler's stack) counts main's
  block and notes its SP, the next boot judges. F sanitize `OWNSTACK|DONE|ok=5|fail=0`, 0 UB; with `HandlerFor<>`
  the link fails (STACK_BOUND_CHECK, quoted in the README). Its first run found the naked entry's `bl ownStackTop`
  (record without frame, EXC_RETURN 0x10000625): kvasir-sdk faults.md. All four variants exact, clang + gcc; P builds.
- **193 takes `STACK_BOUND_EXACT` on RP2350 trees** (2026-11-03): chip_rp2350's ROM budgets make every variant exact
  (clang + gcc); `if(EXAMPLES_CHIP_RP2040)` keeps it off the Pico trees (RP2040 ROM unbudgeted, LOWER BOUND). The
  debug variant first failed on AnnouncedReset's counter pointer inlined into `Panic::Detail::beforeFatalReset`
  (now `AnnouncedReset::Detail::readCounter`, noinline). `add_example` passes the keyword on.

## Clean starts, the core reset guard and ROM reboots

- **127_clean_start: a start that is not a reset** (2026-10-09, plans/zephyr_ideas/01): the image jumps into its own
  reset vector with one piece of state dirty per step (SysTick, PendSV, SPSEL, MSPLIM, FAULTMASK, NMI mask, clk_sys
  divider, CFSR; step 8 since 2026-10-10: watchdog left running, stopped by FirstInitStep; step 9 since 2026-10-18:
  VTOR left on a RAM copy, put back by `Core::cleanCore()`, the only VTOR write - refactor 1.5).
  `CLEAN|DONE|ok=9|failed=0|skipped=1` F, `ok=8|...|skipped=2` P since step 9 (before ok=8 / ok=7), sanitize, 0 UB; 50
  resets each 50/50. Jump vs reset is told by an NVIC priority (reset to 0 by every reset), not RAM: `.noInit` survives
  every reset too, and a RAM-only tour marker took a flash after a halted run for a jump. Since 2026-10-10 each jump is
  announced (`AnnouncedReset::announce(200ms)`): without, ~1 tour in 5 under a printer ended in stale lines and minutes
  of `resync` (RTT block re-init race, kvasir-printer); 13/13 F, 6/6 P after.
- **129_core_reset_guard: a reset of core 0 alone made a clean boot** (2026-10-10, kvasir_work plans/logger_stability
  L19b; RP2040_ONLY, a new add_example option): `Kvasir::CoreResetGuard` in the Startup list, core 1 loading the SSI
  from flash; tour via `crgRequest 1` (SYSRESETREQ, announced watchdog timeout, `Bootrom::reboot()`, 20x SYSRESETREQ:
  `CRG|DONE|ok=23|failed=0` P under a printer, sanitize, 0 UB), `crgRequest 2/3` single resets, `crgBoots`
  (`.noInit.crgBoots` - gcc refuses plain `.noInit` beside an inline variable) / `crgLastCause` for
  `plans/logger_stability/l19_detached.py --guard [--outside] [--watchdog] [--disarm]`. Each step calls
  `uc_log::drain()` first: a reset right after a line re-inits the rings before the printer read it (only step 23's
  line arrived before). 2026-10-18 (refactor 0.5): `CRG|IMAGE` judges `_LINKER_image_end_flash_` - P sanitize
  `end=0x10008b8c` = guard load end, `.data` ends at `0x10008ae0` (the 172 bytes `outsideImage()` used to miss); `ok` on
  every tour boot, `ok=23|failed=0`, 0 UB. 134 judges the single-core case (end = `.data`'s end: P `ok=6`, F `ok=11`);
  114's fragment moves the end itself (lld appends its top-level line after the chip's script), or elf_image.py fails it.
- **130_core_reset_guard_rp2350** (2026-10-11, kvasir_work plans/logger_stability L23; RP2350_ONLY):
  `Kvasir::CoreResetGuard` (chip_rp2350) in the Startup list; its RAM routine runs on the boot ROM's watchdog boot
  vector: parks core 1, aborts DMA, returns to the ROM. Core 1 checks a 64 KiB flash table from a RAM loop.
  `TakeRecord` (ahead of `Core1`) takes the previous boot's record, because core 1 rewrites it once launched (the first
  version read it in main() and got the new core 1's values). `xgRequest 1` (armed) / `2` (disarmed): image-side
  resets; `l23_guard.py`: debugger-side resets with no session during the boot. F, clang + gcc sanitize, 0 UB:
  disarmed every boot found ~500 junk words, armed none.
- **201_rom_reboot_masked: the boot ROM's reboots under a supervisor in a timer alarm** (2026-11-03, the aps handover's
  kv.diff in chip_rp_common `BootromReboot.hpp`: `Core::maskIrqs()` after `announce()` in `Bootrom::reboot()`,
  `rebootFlashUpdate()`, `resetToUsbBoot()`). `Health::Supervisor` at `period = 1ms` in a TIMER alarm (a turn lands in
  the ROM's 1 ms countdown almost every reboot), `StarvationReaction = OnStarvation::Panic`, ten reboots NORMAL /
  FLASH_UPDATE in turn; the alarm counts its turns with `Watchdog::remainingTicks() <= 1000` (the ROM's countdown, not
  the supervisor's 500 ms). F sanitize, unmasked library first: `ok=25|fail=25` (10/10 reboots a turn in the countdown,
  `loop` starved, every FLASH_UPDATE back as boot type 0x00); masked `ok=50|fail=0` twice, ub 0 all. P built only (EDU not
  available that day; expects `ok=30`).
- **202_rom_reboot_other_core: the same with code on both cores** (2026-11-03, dominic: core 1 stopped too). Every ROM
  reboot runs chip_rp_common `Rp::stopForRomReboot()` = `Core::maskIrqs()` + `Port::StopOtherCore` (core 0 resets core
  1, core 1 parks core 0 in its NMI). One `Health::Supervisor`, serviced by core 0's TIMER alarm or core 1's SysTick
  (166's tick) - the boot picks, the other core reboots; 12 reboots. F sanitize, mask alone: `ok=45|fail=27` (every
  core-0 reboot undone by core 1's turn; no core-1 reboot came at all - core 0 reboots after 2 s); with the stop
  `ok=60|fail=0`, ub 0; 157 `ok=4` and 201 `ok=50` again. P built only (expects `ok=36`).
- **225_announced_reset_feed: the bound watchdog through an announcement's wait** (2026-11-23, the WatchdogFor
  backport): a 200 ms watchdog, then `announceVia()` on the example's own block (armed, never acked) with the chip's
  microsecond counter - timedOut after ~0.5 s, the chip runs on; then the same wait with a Feed that does nothing, and
  the watchdog's reset cuts it (the printer asked to stay away 1 s first). WDFEED|DONE expects `ok=3`. Every example
  with one chip `Watchdog` alias binds it since that day; 89 and 90 (several configs) do not. Pico 2 W sanitize
  (scratch tree, the 11-17 printer): `WAIT|500ms`, the unfed boot's cause `watchdogTimer`, `ok=3|failed=0`, ub 0; P built.

## Health, boot guard and panics

- **126_health_recovery: a check's own recovery before the policy** (2026-10-10, plans/zephyr_ideas/13): `onStarved`
  on the check Config (a ladder of rungs, watchdog fed through it), a core 1 check recovered from core 0 (PSM reset +
  relaunch from the main loop), the KHRV record, BootGuard's `starvation` kind. Four boots, `RECOVERY|DONE|ok=15|fail=0`
  F sanitize + release_log (printer), P sanitize + release_log (no printer: tally read with JLinkExe), 0 UB. That night
  the printer could not run a watchdog tour on P (98 neither): **the SWD clock** - 15 MHz fails every attach (RUN-pin
  reset), 4 MHz parks the chip in the Rescue DP after watchdog reboots. Since 2026-10-10 the justfile gives board=pico
  the probe EDU and `-DSWD_SPEED=2000`: 98 ok=7, 126 ok=15, 127 ok=7 under the printer.
- **131_health_deferred, 132_log_fan_out, 80/43 extended: the 2026-10-12 rp2350_kvasir handover** (kv.diff; all F and
  P, sanitize, 0 UB). 131: Supervisor with `deferRecoveries` serviced from a TIMER alarm, `runRecoveries()` in a
  MainLoop entry; a hung loop is a NAMED starvation (98's hang has no record), `DEFER|DONE|ok=10|fail=0`. 132:
  `FanOutBackend<level-routing MultiChannel RTT, warn-and-up box, level-blind counter>` through
  `EXAMPLES_LOG_BACKEND_HEADER`, `FAN|DONE|ok=8|fail=0`; its SingleLevel ISR contract reaches Startup through the
  fan-out - first build failed on SysTick (level 0) beside the alarm (level 3) until `SilentLevels<0>`. 80:
  `Panic::FatalStartReaction` (LED off, counted in `.noInit`): `fatal starts=1` on all ten paths, fault path too (2
  since 2026-10-19: the dispatch runs it again, refactor 4.2). 43: `isFlashBinary()` says `true` with `RamVectorTable`
  (it read VTOR before and said RAM).
- **141..144: the D16 features kept by refactor plan 1.3a** (2026-10-18). 141 `Every32`/`Deadline32`/`setPeriod` (gaps
  measured; an Every's first `due()` is at construction - measure from the second), 142 `fromList` / `fromPowerOfTwo` /
  `errorPpb` (SAM D21 dividers, compile time), 143 `ProfileAllExceptPolicy` (RP2350_ONLY; 7 vectors wrapped, SysTick
  and the fault exceptions too, 40 B RAM each), 144 `BootGuard::Halt<Startup, Health>` with a gated watchdog. 144
  traps: the watchdog must be in the Startup list (a panic's reboot and a watchdog reset leave the RP2350's watchdog
  stopped at the guard - measured); a halted record survives every reset but power-on and makes the next guard image
  (97, 126, 144 itself) halt or start at "still halted" - clear `Kvasir::BootGuard::state` with `kvasir_bench.py poke
  --stale-ok ... 0` first; `reset --line` did not reset F on 2026-10-18 (it does on 2026-10-21: 177 saw `reset
  external` and the SRAM record gone, three pin pulses per `--line`) and a printer reset reads as `run_low` or `por`
  there; the end of the tour needs the bench (README "Run").
- **Health check fed from a part's link: `Kvasir::Health::LinkCheck<Part, C>`** (2026-10-19, refactor 4.6;
  `Health/LinkCheck.hpp`): a Startup entry, no check-in line in main; offline beats; the Config's onStarved is the
  part's recovery. 170_link_health: F and P ok=8, ub 0 (ok=11 since step 133b's bridge step: the hand-called
  `checkInIf`, a local of main).
- **176_adc_channel_attribution / 177_boot_guard_external** (2026-10-21, handover port, plans/kvasir_handover/PLAN.md):
  176 needs nothing wired (A0's own pull-up vs the temperature sensor); P's sanitize image drops the first buffer at
  500 kS/s (cold XIP cache in the DMA interrupt), hence the 100 ms warm-up. 177 driven by `kvasir_bench.py reset ...
  --line`: on F one `--line` = three pin resets (count +3), on P one; a plain `reset` on F after a `--line` also reads
  `external` (CHIP_RESET keeps HAD_RUN_LOW) and counts. `poke ... healthyRequest 1` resets the count. Mirror sectors 8
  and 7 from the flash end (clear of 15/107).

- **228_net_warm_restart** (2026-12-03): a planned restart (`Guard::plannedReset()` + `Bootrom::reboot()`) keeps
  the W5500's link: `Guard::report().verdict == planned` -> `W5500Raw::startWarm()` before the first poll. Ran on the
  Pico 2 + W5500 board (build_pico2, sanitize, via the EDU): warm boots get the address at 1093 ms, the host's link
  never goes down at them, 0 UB. Built P2, P2W (radio: no startWarm, cold every time) and P warning-free, four variants.
- **244_sanitizer_report** (2026-12-24): three steps with undefined behaviour (shift, add, negate) in a sanitize image, each
  one report, the run goes on; `kvasir_bench.py ub` ends with exit 3 on it **on purpose**. The two kinds that panic: 80, step
  7. Built for the Pico 2 (clang), not on a board yet.

## Logging and the Util blocks

- **118..121, rest of the aps handover** (2026-10-08, all F, sanitize, 0 UB): 118 `StaticFunction::publish` vs a 3 µs
  timer alarm (plain assignment tore 48 of 250k calls in clang, 31k of 200k in gcc; publish 0); 119 own black-box log
  backend with `kLevelFloor` (warn..crit one instantiation, -532 B; replays its records into RTT); 120
  `EngineFeatures::directOps` vs the table on the i2c bench's TCA9548A at 0x71 (leaves every channel closed); 121 a
  J-Link per target (`add_example(... JLINK_PROBE / JLINK_IP)`, cache `EXAMPLES_OWN_JLINK` - until 2026-12-06
  `EXAMPLES_OWN_JLINK_PROBE`, its default the tree's J-Link of its first configure, frozen; run with the F probe's
  serial 53002821, then `cmake -U` back). 121 found two bugs: JLinkExe takes a QUOTED serial for a nickname (`USB
  "53002821"` fails; jlink.cmake quotes nicknames only now); kvasir_bench took the probe from the cache only (now reads
  the target's log command).
- **123_log_loss: lost log lines say so** (2026-10-10, plans/zephyr_ideas/05): `common/HWConfigCommon.hpp` (both
  branches) and the two templates use `uc_log::LossPolicy::Counted<>`: every dropped line is counted and announced ("⚠
  N log records lost on this channel", module uc_log), a panic's lines wait for the printer. Cost: +480..590 B `.text`
  release_log, +60 B RAM; a line +96 cycles (F) / +160 (P) in 108. 123 needs `Counted` (reads `::lossLedger`). First
  tour (two boots, burst + panic): BURST lines + lost N = 3000 / 2000 per ring on F and P, the PANIC line arrives
  through a full ring; sanitize, 0 UB, also gcc. **Five steps since 2026-10-10**: burst, `KVASIR_PANIC`, a failed
  `KVASIR_CHECK_EQ`, a bus fault, a forced IRQ without a handler, each through a full ring - every crit line arrives;
  FILL + announced lost = 3000 per step (fault/IRQ lines on the ISR ring: the thread ring's tail is reported by the
  printer's ledger read). The IRQ step found the RP2040's vector table stopping at IRQ 25 (kvasir-sdk).
- **128_log_stress: the log path's soak instrument** (2026-10-10, kvasir_work plans/logger_stability): six producers,
  self-checking records judged by uc_log's `uc_log_log_stress_check` (exact text per record, every loss announced);
  requests poked into `logStressRequest` (modes, endings 3..6, delayed endings 13..16, throughput modes 7/8 with
  `logStressRate`); variants `_alt _single _perlevel _split _levels _nocheck`. Scenario/soak/throughput scripts live in
  the plan.

- **207_log_window: a log for the printer's window** (2026-11-05, kvasir_work plans/rtxui_window, decision Q3): levels,
  modules, a several-line message, `fmt::styled` values, a metric, a cut long line, markup as text, every 20th round a
  3 s flood (10 lines/ms). `fmt::fg(..) | fmt::emphasis::..` at run time links `fmt::report_error` in release_log /
  sanitize (LTO -Oz: undefined symbol) - the styles are `constexpr`. Built F tree, P tree, F gcc (every variant). **Ran
  on the Pico 2 W** (build_pico2w, sanitize, same day): 30000 flood lines/3 s, 0 lost, 0 UB; it found remote_fmt's
  parser refusing a terminal colour beside a background (frame dropped as "corrupted data", 46 bytes a round), fixed.- **217_metric_units: metrics of mp-units quantities and the printer's reading of their units** (2026-11-07):
  c℃, mA s, mA x a 1 MHz timer count (`(10⁻⁶ s) mA`, mp-units' scaled-unit notation), a gain in `(10⁻³ 1/℃)`, µs, and
  `"half-cycles"` by hand; static_asserts pin each `unit_symbol`. The printer shows °C, A·s, 1/°C, µs (uc_log
  `MetricUnit.hpp`); `kvasir_bench.py metrics --until 'tip < 30 °C'` / `'owed >= 21000 mA·s'` convert through the
  printer's `unit` request. Built P2W + P trees warning-free; **ran on the Pico 2 W** (build_pico2w, sanitize, same
  day): every README output, the RTXUI window's table, 0 UB. A big integer's `{:g}` hid digits in kvasir_bench's "sent"
  note (2.12e+10): printed whole since.
