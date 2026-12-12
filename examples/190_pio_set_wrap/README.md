# 190_pio_set_wrap

`StateMachine::setWrap<Bottom, Top>()` - another wrap of one machine at run time - and `StateMachine::restartState()`,
the restart without a jump (chip_rp_common `PioStateMachine.hpp`). No wiring. Every second one round of checks, one
`PIOWRAP|CHECK` line each, then `PIOWRAP|DONE|ok=..|fail=..`. Both RP chips.

## What it shows

- **`setWrap<Bottom, Top>()`** (pico-sdk `pio_sm_set_wrap`): EXECCTRL WRAP_BOTTOM / WRAP_TOP of this machine ("After
  reaching this address, execution is wrapped to wrap_bottom", RP2040 datasheet md l.21344 / l.21345, RP2350 md
  l.50023 / l.50024), both offsets in the program, relocated by its offset - A and B load the program at offset 16, so
  a wrap left unrelocated would point at empty slots 0..4 and the counts would fail. Machines A and B (PIO0 SM0, SM1) run the
  same five-instruction program - `jmp x-- next` and four `nop`s - so X goes down once per pass through the wrap. Each
  round one runs the program's own wrap (5 instructions a pass) and the other `setWrap<0, 2>()` (3 a pass); then they
  swap, and `setWrap<0, 4>()` puts the program's wrap back.
- **Counted without a FIFO in the loop**: X is preloaded with `mov x, ~null` and read with the machine stopped by two
  forced instructions (`mov isr, x`, `push`), so nothing in the measured loop can stall. Started in step
  (`Pio::startInSync<A, B>()`) and stopped in step (one store to CTRL's CLR alias), both machines ran the same number
  of cycles: 3 x (passes of the short wrap) and 5 x (passes of the long one) agree within one pass, and the passes
  times their length are the 1 ms gate in PIO cycles (divider 1, clk_sys) within 1 %.
- **`restartState()`**: SM_RESTART and CLKDIV_RESTART of this machine in one SET-alias store, no `jmp` (pico-sdk
  `pio_sm_restart` + `pio_sm_clkdiv_restart`; `restart()` and `restartAt()` add a jump, which with autopull on pulls
  from the TX FIFO). Machine C (SM2, `jmp park` at offset 8) is given a forced `wait 1 irq 7` - nothing raises IRQ 7 -
  and EXECCTRL.EXEC_STALLED reads 1; `restartState()` clears "any stalled instruction written to SMx_INSTR"
  (CTRL.SM_RESTART, RP2040 datasheet md l.21036, RP2350 md l.49690) and it reads 0. The PC is logged before and
  after: the RP2040's row says SM_RESTART does not affect it, the RP2350's row does not name it; both chips keep it
  (`pc 8 -> 8`).
- **Must-fail**: `-DEXAMPLE190_WRAP_OUTSIDE` asks for `setWrap<0, 5>()` on the five-instruction program; the compile
  stops at setWrap's `static_assert` ("setWrap<Bottom, Top>: both are offsets inside the program"). ctest
  `190_pio_set_wrap_outside`, label `must_fail` (`ctest --test-dir <tree> -L must_fail`).
- Self-judging: a failed check is a `FAIL` line.

## Wiring

None.

## Expected log

`190_pio_set_wrap_sanitize` on the Feather RP2350 (150 MHz) and on the Pico (125 MHz), `kvasir_bench.py ub` = 0;
`_release_log` prints the same:

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
190_pio_set_wrap: PIO0 SM0/SM1 count passes of a 3- and a 5-instruction wrap over a 1 ms gate (150000 cycles), SM2 for restartState
PIOWRAP|A 3-wrap: 50091 passes (150273 cycles), B 5-wrap: 30055 passes (150275 cycles), 2 apart, gate 150000 cycles
PIOWRAP|CHECK|A 3:B 5 in step, within one pass|ok
PIOWRAP|CHECK|passes x length = the 1 ms gate within 1 %|ok
PIOWRAP|B 3-wrap: 50070 passes (150210 cycles), A 5-wrap: 30042 passes (150210 cycles), 0 apart, gate 150000 cycles
PIOWRAP|CHECK|A 5:B 3 in step, within one pass|ok
PIOWRAP|CHECK|passes x length = the 1 ms gate within 1 %|ok
PIOWRAP|restartState: EXEC_STALLED true -> false, pc 8 -> 8
PIOWRAP|CHECK|restartState cleared the stalled forced wait|ok
PIOWRAP|DONE|ok=5|fail=0
...
```

The Pico counts 41728 / 25037 passes (125 184 / 125 185 cycles, 1 apart) against a 125 000-cycle gate. The gate is
a SysTick wait, so its length varies by a few hundred cycles; the "apart" figure stays below one pass (5 cycles).
Wait for a round with `kvasir_bench.py wait-for <build> 190_pio_set_wrap_sanitize 'PIOWRAP\|DONE'`. Run 2026-10-25
on F and P: every round `ok`, ub 0.
