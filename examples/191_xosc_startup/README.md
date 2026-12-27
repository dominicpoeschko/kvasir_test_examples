# 191_xosc_startup

When the RP clock init takes the crystal as started. XOSC.STATUS.STABLE only means that XOSC.STARTUP.DELAY has run
out. Nothing in the XOSC looks at the oscillation itself. A crystal that builds up slowly after a power-on or a RUN-pin
reset can therefore be switched to before it runs. The hook `Kvasir::Clocks::XoscStartupConfig` picks what the init
waits for:

- `XoscMeasured` (the default): a short startup delay, then the frequency counter counts clk_xosc against clk_ref on
  the ROSC until the counts agree.
- `XoscDelay`: a long startup delay alone.

This image names its own, stricter measured config through the hook and checks at every boot what the init did with it.

## What it shows

- **The hook** `template<> struct Kvasir::Clocks::XoscStartupConfig<Kvasir::Tag::User> { using type = Xosc; };` with
  `Xosc` derived from `Kvasir::Clocks::XoscMeasured`: `startupMs` 2, `agree` 8 counts in a row within 1/2^`toleranceShift`
  = 1/512 (the default: 1 ms, 4, 1/256; `interval` 10 = ~1 ms a count, at most `maxCounts` 256). A crystal that does
  not settle in them is switched off again and the boot stops at `InitResult::xoscNotStable`, the same as with no
  crystal at all.
- **XOSC.STARTUP.DELAY** as the config's `startupMs` gives it, in 256 crystal periods (pico-sdk's formula:
  `((12 MHz / 1000 + 128) / 256) * 2 = 94`).
- **`Kvasir::Clocks::initResult()`** `ok` after the measured start. The frequency counter reads clk_sys and clk_xosc at
  their frequencies.
- **`ClockSettings::crystalStarted()`** at run time, with clk_ref on the crystal: true without a count, and the crystal
  stays on. The run-time callers (the degraded boot's and the resus's retries) never switch off the crystal that clk_ref
  runs from.
- **`Kvasir::Chip::XoscStableBoundFor<startupMs>`**: the bound of the STABLE wait is three times the delay and never
  under 100 ms. At 2 ms that is 100 ms: 1 250 000 polls at the RP2350's 25 MHz clk_ref ceiling on the ROSC.
- **`Kvasir::Clocks::lastInitCrystalCheck()`**: this boot's check in its own terms (`Clocks::CrystalCheck`). It shows
  how many reads STABLE took, how many counts, the best run, and the worst step between two counts against the
  tolerance (`worstStepFrom >> toleranceShift`). After a plain reset the crystal is still running: STABLE after 1
  read. After a RUN-pin reset it starts cold: thousands. 204_clock_tree_checks shows the rest of the record.
- **The worst step split at the run that settled the check** (`worstStepSettled`, `worstStepBeforeSettled`, each with
  its count before it, and `countsDiscarded`): a crystal still starting up into the first counts shows its steps
  before the run and its counts as discarded, not as a worst step next to the tolerance. `worstStep` is the larger of
  the two halves, and the counts before the run are `counts - agree`. On this bench every boot settles in the minimum
  counts, so the part before the run stays 0; chip_rp_common's `tests/crystal_counts_test.cpp` feeds the counting
  (`Clocks::Detail::CrystalCounts`) a start-up, a run broken by a failed count and a check that never settles.

Nothing is wired. A plain `kvasir_bench.py reset` (SYSRESETREQ) keeps the crystal running and shows nothing of the cold
start. The probe's pin reset (`--line`) restarts it from cold.

## Running it

```sh
K=Kvasir_SDK/tools/kvasir_bench.py; B=test_examples/build; T=191_xosc_startup_sanitize
python3 $K printer start $B $T && python3 $K flash $B $T --no-build && python3 $K wait-for $B $T 'XOSC\|DONE'
for i in $(seq 10); do python3 $K reset $B $T --line; python3 $K wait-for $B $T 'XOSC\|DONE' --timeout 20; done
python3 $K ub $B $T; python3 $K printer stop $B $T
```

Run on the Feather (an RP2350 A2) on 2026-10-28, sanitize: the flash boot and 10 RUN-pin boots `ok=6|fail=0`, ub 0.
With the record (2026-11-04, the Pico 2 + W5500, an A2 too, `JLINK_PROBE="<your J-Link>"`, `B=test_examples/build_pico2`): the
flash boot and 10 RUN-pin boots `ok=7|fail=0`, ub 0. The RUN-pin boots found STABLE after 8008..9192 reads, and every
one settled in the minimum 8 counts, worst step 96..352 against a tolerance of ~1567. The Pico tree builds it
(expected the same eight checks, the STABLE bound counted at the RP2040's 12 MHz); its run is owed.
With the split (2026-11-10, the Pico 2 W, an A2, Base Black, `B=test_examples/build_pico2w`): the flash boot and 10
RUN-pin boots `ok=8|fail=0`, ub 0; STABLE after 7571..9115 reads, every one settled in 8 counts, worst step in the
settled run 128..384 against a tolerance of ~1710, nothing before it, 0 discarded.

## Expected log

```
XOSC|BOOT|reset runLow|STARTUP.DELAY 94 (2 ms)|agree 8 within 1/512|initResult ok|STABLE bound 1250000 polls
XOSC|CHECK|STARTUP.DELAY is the hook's startupMs|ok
XOSC|CHECK|the clock init finished on the measured crystal|ok
XOSC|RECORD|settled|STABLE after 8289 reads|8 counts, best run 8|worst step 128 on 875808 (tolerance 1710)
XOSC|SPLIT|in the settled run 128 on 875808|before it 0 on 0|0 count(s) discarded
XOSC|CHECK|the boot's record: settled, with the hook's agree and tolerance|ok
XOSC|CHECK|the record's worst step split at the settled run, the counts before it discarded|ok
XOSC|FREQ|clk_sys 150004 kHz|clk_xosc 12000 kHz
XOSC|CHECK|clk_sys at its frequency|ok
XOSC|CHECK|the crystal at its frequency|ok
XOSC|CHECK|crystalStarted() with clk_ref on the crystal|ok
XOSC|CHECK|the crystal still enabled and stable|ok
XOSC|DONE|ok=8|fail=0
```

After a flash or a plain reset the first line says `reset coreReset`, and the record `STABLE after 1 reads`.
