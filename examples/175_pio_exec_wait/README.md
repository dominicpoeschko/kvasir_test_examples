# 175_pio_exec_wait

`StateMachine::execWait()` - a forced instruction (written to `SMx_INSTR`) that waits until it has completed - is
bounded. State machine 0 of PIO0 runs a pinless echo (`pull`, `mov isr, osr`, `push`) and sits stalled in its `pull`.
Every second four checks run against it, one `PIOEXEC|CHECK` line each, then `PIOEXEC|DONE|ok=..|fail=..`. Both RP
chips.

## What it shows

- **`execWait(instr)`, the default form**: `Bound = Kvasir::Chip::PioExecBound` (1 ms, chip_rp_common
  `WaitBounds.hpp` - a choice: no datasheet bounds a stall, it waits for the caller's condition) under the image's wait
  policy (`Register/Wait.hpp`; Unbounded here, so it is the plain loop). Three forced instructions that do not stall -
  `set x, 5`, `mov isr, x`, `push` - complete at once ("Delay cycles are ignored on instructions written to the INSTR
  register, and execute immediately, ignoring the state machine clock divider", RP2040 datasheet 3.5.7 / RP2350 11.5.7)
  and put 5 into the RX FIFO while the program itself stays stalled in its `pull`.
- **`execWait<Bound, Policy>(instr)`** with `Bound::Polls<1000>` and `OnTimeout::Report`: `wait 1 irq 7` (nothing
  raises PIO IRQ 7) stalls for good. The wait gives up after its bound and returns `WaitResult{.timedOut = true}`, and
  `execWait` writes a NOP to INSTR: "This can be cleared by restarting the state machine, or writing a NOP to INSTR"
  (same sections). `execStalled()` (EXECCTRL.EXEC_STALLED, RP2040 Table 391 / RP2350 Table 1052) reads false again.
- **Recovery by itself**: the echo program answers afterwards (0x1234 in, 0x1234 out). Not with OUT EXEC / MOV EXEC
  programs: a stalled INSTR, and that NOP, overwrite their instruction latch (RP2350 11.5.7 CAUTION).
- The default bound as a compile-time fact (`static_assert`s).
- Self-judging: a failed check is a `FAIL` line; the machine is then disabled, its FIFOs emptied and restarted.

## Wiring

None.

## Expected log

`175_pio_exec_wait_sanitize` on the Feather RP2350 and on the Pico (`kvasir_bench.py ub` = 0); `_release_log` prints
the same:

```
board: ...
175_pio_exec_wait: execWait on PIO0 SM0 (echo program), default bound <n> polls, the stall check 1000 polls
PIOEXEC|CHECK|set/mov/push forced, pop 5|ok
PIOEXEC|CHECK|wait irq 7 timed out after its bound|ok
PIOEXEC|CHECK|the NOP cleared EXEC_STALLED|ok
PIOEXEC|CHECK|echo answers after the timeout|ok
PIOEXEC|DONE|ok=4|fail=0
...
```

and no `FAIL` line. The default bound's poll count is the chip's (1 ms at its ceiling clock, 4 cycles a poll, times
the SDK's margin). Wait for a round with `kvasir_bench.py wait-for <build> 175_pio_exec_wait_sanitize 'PIOEXEC\|DONE'`.
Board runs owed at CP8 (Feather + Pico).
