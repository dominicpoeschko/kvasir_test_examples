# 180_uart_tx_timeout

A UART transmit whose DMA completion never comes is given up after its timeout, and the UART is back for the next
frame without anybody resetting anything. The RP `UartBehavior` sends by DMA, and before this only the channel's
completion interrupt ended a transfer: a completion that was lost left `operationState()` at `ongoing` and `send()`
at 0 for the rest of the run. The example loses the completion five ways in the middle of a 64-byte frame, each on
purpose, forces a completion interrupt that is no completion, resets the UART while nothing is sent and once more
under a frame with `receive()` finding it first, and judges itself:
one `UARTTO|CHECK|...` line per check, then `UARTTO|DONE|ok=..|fail=..`.

| fault | what it does to the transfer |
|---|---|
| `Dma::abort<ch0>()` from main | the channel stopped and its callback slot cleared behind the driver's back |
| RESETS.UART0 set and cleared | the UART back at reset: no TX request any more, the channel stalls with bytes left; UARTEN reads 0 |
| UARTCR.TXE cleared (left so) | the UART enabled but not transmitting: the FIFO stays full, the channel stalls |
| UARTDMACR.TXDMAE cleared (left so) | no TX request: the channel stalls with bytes left |
| RESETS.DMA set (and left set) | every channel and INTE0 at their reset values: no channel, no completion interrupt |

## What it shows

- **`Kvasir::UART::UartBehavior<Config, Clock, Dma, channel, priority, RxBufferSize>`**
  (`chip/rp_common/UART.hpp`): the clock is a required argument, as on the SAM `UartBehavior` and the queued I2C and
  SPI masters. It times each transmit's deadline: twice the frame's time on the wire plus 1 ms
  (`Uart::txTimeout(n)`; 12111 us for 64 bytes 8N1 at 115200 baud, a `static_assert`).
- **Given up at the deadline**: `operationState()` says `ongoing` until then (checked right after the fault), and at
  the first call after it the driver gives the transfer up: the DMA taken out of reset and its interrupt enable
  written again if it was reset (`DmaBase::setUpAgainIfReset()`), the channel aborted, the UART set up again as at
  startup if it was reset, disabled or its transmit side switched off (UARTCR.UARTEN reads 0, its reset value: RP2040
  datasheet Table 454, RP2350 Table 1089; UARTCR.TXE or UARTDMACR.TXDMAE cleared - left so, every later frame timed out
  too until the driver checked them). A transfer the channel did finish (its count at 0, its read address at the
  frame's end) counts as sent, whatever happened to its interrupt. Measured here: 12116..12128 us after the send.
- **`failed` until the next `send()`**, `Uart::txTimeouts()` counting each one, and `txIdle()` true: a caller that
  polls the state sees the failure however late it looks.
- **The next frame**: after each fault a 16-byte frame completes by its DMA interrupt in microseconds (no new
  timeout counted). After the DMA reset that is the proof that INTE0 is back; on the Feather the frame also comes
  back byte for byte over the GPIO0 -> GPIO1 jumper, so after the UART reset the baud rate, the format and the
  receive interrupt are back too.
- **A completion interrupt that is no completion** (`common/ForcedCompletion.hpp`: DMA channel 1, paced by the DMA's
  timer 1, writes INTF0 = channel 0's bit, then 0 - the interrupt forced for ~10 us) 1 ms into the frame: the callback
  ends the transfer only when the channel is done with it, so the frame stays `ongoing`, succeeds by its own completion
  before its deadline and comes back whole. The old callback said `succeeded` at once - what a completion that arrives
  late on another core, after the transfer was given up and the next one started, looks like.
- **The receive side**: the UART reset while nothing is sent (its receive interrupts gone - no transmit timeout would
  notice). `receive()` with nothing queued finds the receive side dead (out of reset, UARTEN, RXE, UARTIMSC.RXIM while
  attached), sets the UART up again and hands out one empty optional for it; `Uart::rxRepairs()` counts it, and the
  next frame comes back.
- **One side's repair counted by the other** (132e): after each give-up, what `receive()` hands out until it has nothing
  more. The give-up that set the reset UART up again found its receive side down: `rxRepairs()` + 1 and one empty
  optional for the reader (queued by the receive interrupt before the first character after the set-up, or handed out
  by `receive()` when none came - here none: the TX FIFO went with the reset); a fault of the transmit side alone
  (channel aborted, DMA reset, TXE, TXDMAE) repairs nothing there. The other way round, **the UART reset 1 ms into a
  frame and `receive()` finding it first**: one empty optional, a repair, and the frame goes on and ends by its own
  completion ~1 ms later - but `failed`, counted in `txTimeouts()`: the reset threw away the 32 characters the TX FIFO
  held (a reset is told from a disabled UART by UARTIBRD reading 0, its reset value). Before, both losses were in no
  counter and the frame said `succeeded`.

## Wiring

- **Feather RP2350**: jumper GPIO0 (TX) to GPIO1 (RX), the one 33, 106 and 155 use.
- **Pico (RP2040)**: nothing. The bench Pico has no jumper: the next-frame checks there are TX only (the same
  checks, `LoopbackWired` in main.cpp).

## Expected log

From `180_uart_tx_timeout_sanitize` on the Feather RP2350 (2026-10-22, step 132e; `kvasir_bench.py ub` = 0):

```
180_uart_tx_timeout: a lost DMA completion given up, the UART and the DMA set up again
UARTTO|timeout of a 64-byte frame: 12111 us (5556 us on the wire, twice, + 1 ms), of 16 bytes: 3777 us
UARTTO|CHECK|a whole frame: succeeded by its DMA completion, no timeout|ok
UARTTO|channel aborted elsewhere: failed after 12125 us (timeout 12111 us), tx timeouts 1
UARTTO|CHECK|given up at its deadline, failed, counted|ok
UARTTO|CHECK|failed stays until the next send, the transmitter is free once its FIFO is empty|ok
UARTTO|channel aborted elsewhere: rx repairs +0, receive() 44 bytes, 0 empty optionals
UARTTO|CHECK|a fault of the transmit side alone: no receive repair|ok
UARTTO|after channel aborted elsewhere: 16 of 16 bytes back, 0 marks
UARTTO|after channel aborted elsewhere: next frame succeeded in 14 us, tx timeouts 1
UARTTO|CHECK|the next frame goes out by its DMA completion and comes back over the jumper|ok
UARTTO|UART block reset: failed after 12128 us (timeout 12111 us), tx timeouts 2
UARTTO|CHECK|given up at its deadline, failed, counted|ok
UARTTO|CHECK|failed stays until the next send, the transmitter is free once its FIFO is empty|ok
UARTTO|UART block reset: rx repairs +1, receive() 0 bytes, 1 empty optionals
UARTTO|CHECK|the receive side the give-up set up again: counted, an empty optional for the reader|ok
UARTTO|after UART block reset: 16 of 16 bytes back, 0 marks
UARTTO|after UART block reset: next frame succeeded in 9 us, tx timeouts 2
UARTTO|CHECK|the next frame goes out by its DMA completion and comes back over the jumper|ok
UARTTO|DMA block held in reset: failed after 12124 us (timeout 12111 us), tx timeouts 3
UARTTO|CHECK|given up at its deadline, failed, counted|ok
UARTTO|CHECK|failed stays until the next send, the transmitter is free once its FIFO is empty|ok
UARTTO|DMA block held in reset: rx repairs +0, receive() 44 bytes, 0 empty optionals
UARTTO|CHECK|a fault of the transmit side alone: no receive repair|ok
UARTTO|after DMA block held in reset: 16 of 16 bytes back, 0 marks
UARTTO|after DMA block held in reset: next frame succeeded in 11 us, tx timeouts 3
UARTTO|CHECK|the next frame goes out by its DMA completion and comes back over the jumper|ok
UARTTO|UARTCR.TXE cleared: failed after 12127 us (timeout 12111 us), tx timeouts 4
UARTTO|CHECK|given up at its deadline, failed, counted|ok
UARTTO|CHECK|failed stays until the next send, the transmitter is free once its FIFO is empty|ok
UARTTO|UARTCR.TXE cleared: rx repairs +0, receive() 44 bytes, 0 empty optionals
UARTTO|CHECK|a fault of the transmit side alone: no receive repair|ok
UARTTO|after UARTCR.TXE cleared: 16 of 16 bytes back, 0 marks
UARTTO|after UARTCR.TXE cleared: next frame succeeded in 10 us, tx timeouts 4
UARTTO|CHECK|the next frame goes out by its DMA completion and comes back over the jumper|ok
UARTTO|UARTDMACR.TXDMAE cleared: failed after 12125 us (timeout 12111 us), tx timeouts 5
UARTTO|CHECK|given up at its deadline, failed, counted|ok
UARTTO|CHECK|failed stays until the next send, the transmitter is free once its FIFO is empty|ok
UARTTO|UARTDMACR.TXDMAE cleared: rx repairs +0, receive() 44 bytes, 0 empty optionals
UARTTO|CHECK|a fault of the transmit side alone: no receive repair|ok
UARTTO|after UARTDMACR.TXDMAE cleared: 16 of 16 bytes back, 0 marks
UARTTO|after UARTDMACR.TXDMAE cleared: next frame succeeded in 10 us, tx timeouts 5
UARTTO|CHECK|the next frame goes out by its DMA completion and comes back over the jumper|ok
UARTTO|forced completion: 64 of 64 bytes back, 0 marks
UARTTO|forced completion 1000 us into the frame: fired true, still ongoing true, then succeeded after 2693 us, tx timeouts 5
UARTTO|CHECK|a forced completion ends nothing: the frame stays ongoing, succeeds by its own completion, whole|ok
UARTTO|UART reset while idle: receive() true an empty optional, rx repairs 2, UARTEN true
UARTTO|CHECK|a UART reset while idle: receive() sets it up again, one empty optional, counted|ok
UARTTO|after UART reset while idle: 16 of 16 bytes back, 0 marks
UARTTO|after UART reset while idle: next frame succeeded in 10 us, tx timeouts 5
UARTTO|CHECK|the next frame goes out by its DMA completion and comes back over the jumper|ok
UARTTO|UART reset 1 ms into the frame, repaired by receive(): empty optional true, rx repairs +1, then failed after 1020 us (timeout 12111 us), tx timeouts 6
UARTTO|CHECK|a reset receive() repaired under a frame: it ends by its completion but failed, counted|ok
UARTTO|after UART reset repaired by receive(): 16 of 16 bytes back, 0 marks
UARTTO|after UART reset repaired by receive(): next frame succeeded in 8 us, tx timeouts 6
UARTTO|CHECK|the next frame goes out by its DMA completion and comes back over the jumper|ok
UARTTO|CHECK|six transfers counted, the UART in use again|ok
UARTTO|DONE|ok=27|fail=0
```

The run before the example waited for the FIFO after a give-up failed two checks after `UARTCR.TXE cleared`: the
repaired UART still sent the 32 characters its FIFO had held (2.8 ms), so `txIdle()` read false right after the give-up
and the next `send()` 2 ms later found the transmitter busy - the transmitter emptying its FIFO, not a driver fault.

On the Pico (RP2040) the `bytes back` lines are missing and the next-frame check reads `the next frame goes out by its
DMA completion (no jumper on this board)`, and the receive side holds no bytes (`receive() 0 bytes`); 2026-10-22 (step
132e) it ended `UARTTO|DONE|ok=27|fail=0`, `ub` = 0: `UART block reset: rx repairs +1, receive() 0 bytes, 1 empty
optionals`, `UART reset 1 ms into the frame, repaired by receive(): empty optional true, rx repairs +1, then failed after
1033 us`.

The SAM side of the same recovery (a SERCOM reset under a transmit) is samd21_bench's `usart` main.
