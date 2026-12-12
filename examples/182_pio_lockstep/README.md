# 182_pio_lockstep

The `Pio::StateMachine` extras no other example or driver used (chip_rp_common `PioStateMachine.hpp`): machines started
in step, the input synchroniser bypassed, the TX FIFO drained through the machine, and on the RP2350 the RX FIFO as
registers. No wiring: three pins, read back by the PIO through their own pads. Every second one round of checks, one
`PIOSYNC|CHECK` line each, then `PIOSYNC|DONE|ok=..|fail=..` (counts since boot). Both RP chips; the register checks
on the RP2350 only.

## What it shows

- **`Pio::startInSync<A, B>()`**: the two machines' enables and clock-divider restarts in one CTRL write, so they run
  in lockstep from the same cycle (CTRL.CLKDIV_RESTART: "the execution clocks of those state machines will run in
  precise lockstep", RP2040 datasheet md l.21035, RP2350 md l.49689). Both run `CountToEdge` - `jmp pin` + `jmp x--`,
  two cycles a turn - until their jmp pin, the same SIO output, goes high, and push the count. In step the counts are
  equal in every round. For contrast the same machines started by two `setEnabled()` calls: A counts 2-3 turns more
  (logged, not judged - it is the core's store timing). The machines must be configured `startEnabled = false`
  (a `static_assert`).
- **`foreignPads` for a jmp pin**: the edge pin is the PinConfig's SIO output; A and B map it and leave the pad alone.
- **`inputSyncBypass`**: S and Y each drive their own pin high (`set pins, 1`) and sample it on the next eight cycles
  (`in pins, 1`). The edge is the machine's own, so the eight samples are the same in every round. S reads through the
  2-flip-flop input synchroniser, Y with it bypassed (INPUT_SYNC_BYPASS, set by the machine's Startup step for its own
  bits, OR-ed into the instance's register). The synchroniser "adds two cycles of latency to input sampling" (RP2040
  datasheet 3.5.6.3, md l.19240; RP2350 11.5.6.3, md l.47919): S sees its high on sample 4, Y on sample 2.
  (A first version compared two SIO-driven pins, one bypassed, in the lockstep pair: 3 of 62 rounds showed no
  difference - the two pads' delays differ, and the SIO edge's phase against the PIO loop drifts. A machine's own edge
  has neither problem.)
- **`drainTxFifo()`**: PIO1 SM2 stays stopped with three words in its TX FIFO (`txLevel()` 3); `drainTxFifo()` empties
  it through the machine (`pull noblock` executed until TXEMPTY, autopull being off: pico-sdk `pio_sm_drain_tx_fifo`),
  and the OSR holds the last word (`mov isr, osr` + `push` executed, then popped).
- **RP2350: `rxEntry<I>()` / `setRxEntry<I>()`** - the RX FIFO's four entries as registers (RXFx_PUTGETn, with exactly
  one of FJOIN_RX_PUT / FJOIN_RX_GET set: RP2350 datasheet 11.4.8.2 / 11.4.9.2, md l.47048 / l.47099). PIO1 SM0
  (`.fifo txput`) writes entry 1 with the inverse of each word it pulls (`mov rxfifo[1], isr`), the processor reads it;
  PIO1 SM1 (`.fifo txget`) reads entry 2 (`mov osr, rxfifo[2]`), the processor writes it, and the machine shows it as
  PIO IRQ flag 0 (set while the entry is not zero). The FIFO mode comes from the program's `.fifo` directive.

## Wiring

None. The pins `HW::Pin::pio_out0..2` (Feather D10..D12, Pico GPIO10..12) are driven: wire nothing else to them.

## Expected log

`182_pio_lockstep_sanitize`, 2026-10-21 (`kvasir_bench.py ub` = 0). Feather RP2350, every round the same:

```
182_pio_lockstep: PIO0 SM0/1 count to an edge on GPIO10, SM2/3 sample their own edge on GPIO11 (synchronised) / GPIO12 (bypassed), PIO1 SM2 drains
PIOSYNC|in step: A 913 turns, B 913
PIOSYNC|CHECK|started in step: A and B counted the same|ok
PIOSYNC|one after the other: A 916 turns, B 913 - A ran 3 turns longer
PIOSYNC|own edge: S (synchronised) samples 0xf8, 3 low; Y (bypassed) 0xfe, 1 low
PIOSYNC|CHECK|the bypassed synchroniser: Y saw its edge two cycles earlier than S|ok
PIOSYNC|CHECK|three words in the stopped machine's TX FIFO|ok
PIOSYNC|CHECK|drainTxFifo emptied it through the machine|ok
PIOSYNC|CHECK|the OSR holds the last word|ok
PIOSYNC|CHECK|txput: rxEntry<1>() reads what the machine wrote (~0x12345678)|ok
PIOSYNC|CHECK|txget: setRxEntry<2>(5) - the machine read it, IRQ flag 0 set|ok
PIOSYNC|CHECK|txget: setRxEntry<2>(0) - the machine read it, IRQ flag 0 clear|ok
PIOSYNC|DONE|ok=8|fail=0
...
```

25 rounds: A = B in all 25, the samples `0xf8` / `0xfe` in all 25, `ok=168|fail=0` after 21. The Pico runs the
first five checks a round (no register machines): 13 rounds, `in step: A 1116 turns, B 1116` (one round 1419 / 1419),
`one after the other` 3 turns, the samples `0xf8` / `0xfe` in all 13, `ok=65|fail=0`, ub 0.
