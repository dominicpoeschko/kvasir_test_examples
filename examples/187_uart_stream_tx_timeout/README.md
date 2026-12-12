# 187_uart_stream_tx_timeout

A `Kvasir::UART::UartStream`'s transmit side tells a peer that holds the line (CTS deasserted) from a DMA completion that
never comes, and its receive side comes back after its channel died. A stall the peer asks for is waited out however
long it lasts; with CTS asserted, or without CTS, no progress for twice a character frame plus 1 ms ends the run in
flight: sent if the channel moved every byte, else given up and counted, the DMA and the UART set up again if they were
reset or switched off, and the next run goes out. Two images of one source: `187_uart_stream_tx_timeout` (CTS on GPIO2)
and `187_uart_stream_tx_timeout_nocts` (no CTS). Each judges itself: `STREAMTO|CHECK|...` lines, then
`STREAMTO|DONE|ok=..|fail=..`.

## What it shows

- **`Kvasir::UART::UartStream<Config, Clock, Dma, Tx, Rx>`** (`chip/rp_common/UARTStream.hpp`): the clock is a required
  argument, as on the queue UART (`UartBehavior<Config, Clock, ...>`, 180). It times the transmit side's watch, which
  runs in the producer's calls (`write`, `writeReserve`, `writeCommit`, `txFree`, `txIdle`, `txFailed`).
  `Uart::txStallTimeout` is the bound: 1173 us at 115200 baud 8N1 (twice 86.8 us + 1 ms, a `static_assert`).
- **Progress** is the TX channel's TRANS_COUNT moving (one transfer per character the FIFO sends: credit-based DREQs),
  its completion pending behind masked interrupts (`DmaBase::completionPending<Ch>()`, INTSn), or - with CTS - CTS
  deasserted (UARTFR.CTS 0) or changed since the last look (UARTRIS.CTSRMIS), counted only while the UART could send
  (out of reset, UARTEN, TXE, TXDMAE) and holds characters (UARTFR.TXFE 0).
- **CTS without wiring**: the peer's CTS is forced at the pad's input to the UART through IO_BANK0 GPIO2_CTRL.INOVER
  (low = asserted, high = deasserted). GPIO2 is UART0's CTS on both chips and an input only (on the Feather it is the
  I2C header's SDA). Held deasserted for 50 ms in the middle of a 256-byte run: no timeout, the run finishes once CTS
  comes back, every byte over the jumper. Toggled every 3 ms through 1 KiB and every 0.3 ms (faster than the bound)
  through 256 bytes: no timeout either.
- **A dead channel under a toggling peer**: the channel aborted 2 ms into a run while CTS toggles every 0.3 ms. Each
  asserted phase lets characters out; once the TX FIFO ran dry a toggle is no progress any more, and the run is given up
  within the FIFO's drain at half speed plus the bound (5.6 + 1.2 ms). Before, a toggle always counted, and a peer that
  kept toggling hid the loss for as long as it did.
- **The UART reset or disabled while the peer holds CTS**: given up at the bound with CTS still held (a UART that cannot
  send is no peer's stall); before, a deasserted CTS counted as progress and the loss was found only once the peer let
  go.
- **Long interrupts while main polls**: a DMA channel paced by the DMA's timer 0 (clk_sys / 65535) ends every 8 transfers
  in the DMA interrupt, which busy-waits 2 ms - longer than the bound - and starts it again; four 256-byte runs go out
  while main polls `txFree()` in a tight loop (~17 such interrupts). No give-up, every byte over the jumper: the watch
  reads its clock with the interrupts held off. Read before them (the first version of the watch), an interrupt that
  came between the clock and the look dated the progress that look saw to before the interrupt, and the next look -
  microseconds later, nothing moved yet - gave the healthy run up (one run of two on the Feather: `tx timeouts 1`,
  848 of 1024 bytes back).
- **A completion interrupt that is no completion** (`common/ForcedCompletion.hpp`: DMA channel 2, paced by the DMA's
  timer 1, writes INTF0 = the TX channel's bit, then 0 - the interrupt forced for ~10 us) 2 ms into a 256-byte run: the
  completion callback ends a run only when the channel is done with it (TRANS_COUNT 0 and READ_ADDR at the run's end),
  so the run goes on, `txFree()` is the same before and after, a 64-byte write right after queues behind the run, and
  all 320 bytes come back once and in order. The old callback committed the run at once, freed its bytes and started
  the next write on the live channel - what a completion that arrives late on another core looks like.
- **A lost interrupt enable** (INTE0's TX bit cleared 2 ms into a run): the channel moves every byte, its completion never
  comes. The watch finds the run done in the hardware, ends it as sent at the bound, writes INTE0 again and counts it in
  `txTimeouts()` - but `txFailed()` stays false and every byte comes back.
- **The completion and the give-up at the same moment** (a race sweep, 112 runs of 40 bytes): each run's channel paused
  (CTRL.EN cleared) with at most 1, 4, 8 or 12 transfers to go, let go (EN set: a running channel ignores the trigger)
  between 3 us before and 3 us after the bound, right before a look, a few cycles later each time - the last transfers
  land before, inside or after the look that gives up. Exactly one ends each run: sent (every byte back, no timeout) or
  given up (`txFailed`, one timeout, the transfers it stopped missing); the line counts both, and a run counted failed
  whose bytes all came back fails the check.
- **Lost completions**, each forced 2 ms into a 256-byte run (as 180 does for the queue UART): the channel aborted
  behind the driver's back, the UART block reset, UARTCR.TXE cleared, UARTDMACR.TXDMAE cleared (the UART left enabled:
  set up again at the give-up - before, every later run timed out too), the DMA block held in reset. Given up at the
  bound after the last progress the watch saw (`given up after` ~1190 us); the DMA held in reset at the watch's first
  look (nothing of it can move or be read, so even the run's start is no progress, and the last look that saw progress
  was during the run before). `txTimeouts()` counts each, `txFailed()` says so until the next write that takes bytes,
  the buffer is free again, and the next run goes out by its completions - on the Feather back over the jumper byte for
  byte, after the DMA reset too.
- **The receive side after a DMA reset**: the ring's channel went with the DMA; the reader's next look (`readReserve`,
  `available` finding nothing, or `rxLost()`) finds it reset (CTRL.RING_SIZE reads 0) and starts it again at the next
  whole segment with the ring emptied: `rxLost().restarts` + 1, and the next run comes back. **A run held across a
  restart is void** (Feather): 64 bytes in the ring, `readReserve()` held, a DMA reset pulse, `rxLost()` - then
  `readCommit()` of the held run returns false, `rxLost().dropped` + 64, nothing left to read. **The receive DMA
  switched off at the UART** (UARTDMACR.RXDMAE cleared while nothing arrives): the reader's next look sets the UART up
  again (`restarts` + 1). **The ring's channel aborted in the middle of a segment** (`Dma::abort` after a 16-byte run
  came back): CHAN_ABORT "clears the transfer counter" (RP2040 datasheet 2.5.5.3 md l.5721, RP2350 12.6.8.3 md
  l.59241) and `abort` cleared EN, so the count of 0 is no segment's end - the reader is shown nothing new (`0
  available`), its look finds the channel dead (EN clear) and starts it again (`restarts` + 1, `dropped` + 0), and the
  next run comes back. Before the 132d review a 0 with RING_SIZE intact counted as the segment's end and handed the
  reader the rest of the segment - slots from a ring ago - as received (the line logs the state that did it:
  `TRANS_COUNT 0, EN false, RING_SIZE 9`).
- **One side's repair counted by the other** (132e): every lost-completion step reads `rxLost()` after its give-up. A
  give-up that set up a UART whose receive side was down - the block reset, or disabled - adds one restart there
  (`receive side restarted 1 time(s)`, the ring keeps its place: its channel only waited for the UART); a fault of the
  transmit side alone (channel aborted, TXE, TXDMAE) adds none. Before, the receive side's loss after a UART reset the
  transmit side repaired was in no counter. The other way round, **a UART reset the reader's look repairs first**
  (pulsed 2 ms into a 256-byte run, `rxLost()` right after it): the run goes on and ends by its completion (`idle after`
  ~17.4 ms, before the run's 22.2 ms on the wire: the FIFO's 32 characters and the shift register's went with the
  reset), but not as sent - `txFailed`, one timeout more - and 200 of 256 bytes come back. Before, it ended as sent.
- **The reader's look writes INTE0 again only for its own channel or a DMA reset**: the TX channel's bit cleared (as an
  abort of that channel holds it clear against RP2040-E13) stays cleared through `available()` and `rxLost()`; the ring
  channel's own bit cleared comes back at the next look. Before, every empty look wrote the whole mask - also in the
  middle of another channel's abort (`DmaBase::abort` now holds its bits, and `setUpAgainIfReset()` leaves them alone).
- `idle after` in the lines is when the transmitter has emptied what it already held (up to 32 characters in the FIFO),
  after the give-up - plus, where the 256-byte write wrapped the 512-byte buffer, the second contiguous run of it:
  only the run in flight is given up, the next one goes out after it (e.g. 128 + 128 bytes: ~14 ms after the give-up).
- The receive ring is 512 bytes, not 1024: it is aligned to its size, and on the RP2040 a 1 KiB alignment did not fit
  in the stack's 1 KiB margin (Kvasir_SDK `linker/common.ld`, `LENGTH(ram) / 256`) once `.bss` grew by 12 bytes.

## Wiring

- **Feather RP2350**: jumper GPIO0 (TX) to GPIO1 (RX), the one 33, 106, 180 use.
- **Pico (RP2040)**: nothing; the receive checks are left out there (`LoopbackWired`).

## Run it

```sh
K=Kvasir_SDK/tools/kvasir_bench.py; B=test_examples/build
for T in 187_uart_stream_tx_timeout_sanitize 187_uart_stream_tx_timeout_nocts_sanitize; do
  python3 $K flash $B $T && python3 $K wait-for $B $T 'STREAMTO\|DONE' --timeout 60 && python3 $K ub $B $T
done
```

## Expected log

From `187_uart_stream_tx_timeout_sanitize` on the Feather RP2350 (2026-10-22, step 132e; `kvasir_bench.py ub` = 0; one
`STREAMTO|CHECK|...|ok` line after each step, 49 in all):

```
boot: test_examples(0.3.0+3cf0f7d.dirty 2026-10-22 10:25:08 187_uart_stream_tx_timeout_sanitize/size Clang-23.1.1) reset cause: core_reset
187_uart_stream_tx_timeout: UART0 115200 baud, CTS on GPIO2 (forced through INOVER); stall bound 1173 us
STREAMTO|a whole run: 256 of 256 bytes back, 0 wrong
STREAMTO|a whole run: idle after 22277 us (22223 us on the wire), tx timeouts 0
STREAMTO|CTS held 50 ms: tx timeouts 0 while held, idle after 72170 us, 256 of 256 bytes back, 0 wrong
STREAMTO|CTS every 3 ms: toggled 58 times, 1024 bytes out in 174869 us, tx timeouts 0, 1024 back, 0 wrong
STREAMTO|CTS every 0.3 ms: toggled 127 times, 256 bytes out in 38431 us, tx timeouts 0, 256 back, 0 wrong
STREAMTO|long interrupts: 17 of 2000 us while polling, 1024 bytes out in 90850 us, tx timeouts 0, txFailed false, 1024 back, 0 wrong
STREAMTO|a forced completion 2000 us into a run: fired true, free 256 before, 256 after; idle after 25739 us, tx timeouts 0, txFailed false, 320 of 320 back, 0 wrong
STREAMTO|interrupt enable lost 2000 us into a run: ended after 18536 us, INTE0 written again true, tx timeouts 1, txFailed false, 256 back, 0 wrong
STREAMTO|the next run: 64 of 64 bytes back, 0 wrong
STREAMTO|the next run: idle after 5567 us (5556 us on the wire), tx timeouts 1
STREAMTO|race sweep: 112 runs: 0 sent early, 74 sent at the bound, 38 given up; 0 inconsistent; tx timeouts 39
STREAMTO|channel aborted elsewhere: given up after 1188 us (bound 1173 us), 0 bytes queued behind it, idle after 2858 us, tx timeouts 40, txFailed true
STREAMTO|channel aborted elsewhere: receive side restarted 0 time(s), 0 element(s) dropped
STREAMTO|the next run: 64 of 64 bytes back, 0 wrong
STREAMTO|the next run: idle after 5569 us (5556 us on the wire), tx timeouts 40
STREAMTO|channel aborted, CTS toggled every 300 us: given up after 5737 us (within 8729 us), tx timeouts 41, txFailed true
STREAMTO|the next run: 64 of 64 bytes back, 0 wrong
STREAMTO|the next run: idle after 5567 us (5556 us on the wire), tx timeouts 41
STREAMTO|UART block reset: given up after 1189 us (bound 1173 us), 128 bytes queued behind it, idle after 12299 us, tx timeouts 42, txFailed true
STREAMTO|UART block reset: receive side restarted 1 time(s), 0 element(s) dropped
STREAMTO|the next run: 64 of 64 bytes back, 0 wrong
STREAMTO|the next run: idle after 5567 us (5556 us on the wire), tx timeouts 42
STREAMTO|UART reset while the peer holds CTS: given up after 1181 us (bound 1173 us), 0 bytes queued behind it, idle after 1187 us, tx timeouts 43, txFailed true
STREAMTO|UART reset while the peer holds CTS: receive side restarted 1 time(s), 0 element(s) dropped
STREAMTO|the next run: 64 of 64 bytes back, 0 wrong
STREAMTO|the next run: idle after 5568 us (5556 us on the wire), tx timeouts 43
STREAMTO|UART disabled while the peer holds CTS: given up after 1182 us (bound 1173 us), 0 bytes queued behind it, idle after 4050 us, tx timeouts 44, txFailed true
STREAMTO|UART disabled while the peer holds CTS: receive side restarted 1 time(s), 0 element(s) dropped
STREAMTO|the next run: 64 of 64 bytes back, 0 wrong
STREAMTO|the next run: idle after 5565 us (5556 us on the wire), tx timeouts 44
STREAMTO|UART reset under a run, repaired by the reader's look: restarts +1, idle after 17367 us (the run's 22223 us on the wire), tx timeouts 45, txFailed true, 200 of 256 bytes back
STREAMTO|the next run: 64 of 64 bytes back, 0 wrong
STREAMTO|the next run: idle after 5566 us (5556 us on the wire), tx timeouts 45
STREAMTO|UARTCR.TXE cleared: given up after 1186 us (bound 1173 us), 0 bytes queued behind it, idle after 3962 us, tx timeouts 46, txFailed true
STREAMTO|UARTCR.TXE cleared: receive side restarted 0 time(s), 0 element(s) dropped
STREAMTO|the next run: 64 of 64 bytes back, 0 wrong
STREAMTO|the next run: idle after 5567 us (5556 us on the wire), tx timeouts 46
STREAMTO|UARTDMACR.TXDMAE cleared: given up after 1188 us (bound 1173 us), 192 bytes queued behind it, idle after 19527 us, tx timeouts 47, txFailed true
STREAMTO|UARTDMACR.TXDMAE cleared: receive side restarted 0 time(s), 0 element(s) dropped
STREAMTO|the next run: 64 of 64 bytes back, 0 wrong
STREAMTO|the next run: idle after 5568 us (5556 us on the wire), tx timeouts 47
STREAMTO|DMA block held in reset: given up after 11 us (bound 1173 us), 0 bytes queued behind it, idle after 2863 us, tx timeouts 48, txFailed true
STREAMTO|DMA block held in reset: receive side restarted 1 time(s), 0 element(s) dropped
STREAMTO|the next run: 64 of 64 bytes back, 0 wrong
STREAMTO|the next run: idle after 5571 us (5556 us on the wire), tx timeouts 48
STREAMTO|a run of 64 held across a DMA reset: restarts +1, dropped +64, readCommit false, 0 left to read
STREAMTO|the next run: 64 of 64 bytes back, 0 wrong
STREAMTO|the next run: idle after 5568 us (5556 us on the wire), tx timeouts 48
STREAMTO|receive channel aborted after 16 of 16 bytes back: TRANS_COUNT 0, EN false, RING_SIZE 9; 0 available, restarts +1, dropped +0
STREAMTO|the next run: 64 of 64 bytes back, 0 wrong
STREAMTO|the next run: idle after 5570 us (5556 us on the wire), tx timeouts 48
STREAMTO|receive DMA switched off: 0 available, restarts +1, RXDMAE true again
STREAMTO|the next run: 64 of 64 bytes back, 0 wrong
STREAMTO|the next run: idle after 5565 us (5556 us on the wire), tx timeouts 48
STREAMTO|reader's looks: another channel's cleared enable left true, its own lost enable back true
STREAMTO|DONE|ok=49|fail=0
```

`idle after` is the give-up plus the characters the transmitter still held, 86.8 us each: the FIFO's (32 when it stood
full: the TXE fault, 1186 + 32 x 86.8 = 3964 us; 33 with the shift register after the DMA reset, 11 + 33 x 86.8 = 2875;
none after a UART reset, which empties it) and the `bytes queued behind it` of a write that wrapped the buffer (the UART
reset: 1189 + 128 x 86.8 = 12299 us). Which step's write wraps depends on where the buffer stands, so the queued bytes
move from step to step when a step is added. That is the "14 ms idle after the DMA-reset give-up" step 132c saw in the
no-CTS image: 128 bytes queued then.

`187_uart_stream_tx_timeout_nocts_sanitize`, same board and source: the CTS steps left out, `race sweep: 112 runs: 2 sent
early, 77 sent at the bound, 33 given up; 0 inconsistent`, `STREAMTO|DONE|ok=36|fail=0`, `ub` = 0. The CTS image passed
three times (race 72/40 and 71/41 before the header's formatting pass, 74/38 on the final source). **Pico (RP2040, no jumper)**, same day:
`ok=47` (race 0 early, 100 at the bound, 12 given up) and the no-CTS image `ok=34` (race 2/78/32), `ub` = 0 each - the
two jumper checks fewer; `UART reset under a run, repaired by the reader's look: restarts +1, idle after 17375 us ...,
txFailed true, 0 of 256 bytes back`.
