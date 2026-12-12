# 33_uart_fifo

UART0 with its 32-entry FIFOs switched on, looped back to itself. Once a second a 64-byte
burst goes out by DMA and comes back through the receive interrupt; the log says how many
interrupts the burst cost and whether every byte survived. pico-examples' `uart_advanced`
(the FIFO switch and the interrupt-driven receive, without the flow-control part).

## What it shows

- **`fifo = true`** in the UART config (`chip/rp_common/UART.hpp`) - the default since
  2026-09-23, spelled out here with its levels; `fifo = false` switches the FIFOs off.
  It sets `UARTLCR_H.FEN`, the trigger levels `rxFifoLevel` / `txFifoLevel`
  (`Kvasir::UART::FifoLevel::ratio1to8` .. `ratio7to8`, default `ratio1to2` = 16 of 32) and enables the
  receive-timeout interrupt, which delivers a burst's tail that never reaches the level.
- **What the FIFO buys.** Without it every byte is an interrupt: 64 for this burst. With
  it the receive interrupt fires four times at half full and once more on the timeout.
  The driver counts its receive interrupts in `rxInterrupts`.
- **The ISR drains the FIFO** until `UARTFR.RXFE`, so a burst is bounded by the queue
  between ISR and loop (256 bytes in this example), not by the FIFO.
- **The DMA transmit** is 07's `sendNocopy()`; the TX FIFO makes the DMA's requests
  coarser too. The receive side is 07's `Uart::receive()`.
- **The burst's wire time** (64 frames of ten bits at the config's baud rate, 5555 us) is
  computed from the config and `static_assert`ed against the 100 ms receive window.
- **A receive error in the stream.** Once a round TX sends a break (`UARTLCR_H.BRK` for
  three frames; the datasheet asks for two). The receiver loads one 0 character with its
  error bits set in `UARTDR`, and the driver queues it as an empty optional, in order -
  not as a 0 byte. The check expects exactly one such marker and no byte.

## Wiring

A jumper from the UART's TX to its RX: GPIO0 to GPIO1 on both boards. Nothing else may
drive RX.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
33_uart_fifo: UART0 at 115200 baud, FIFOs on (rx level 1/2), 64-byte bursts (5556us on the wire) TX -> RX every 1s
round 1: 64 of 64 bytes back in 5 receive interrupts, 0 overruns, verified
uart rx character error: DR 0x0500
round 1: break sent, 1 error marker(s) and 0 byte(s) received, as expected
round 2: 64 of 64 bytes back in 5 receive interrupts, 0 overruns, verified
round 2: break sent, 1 error marker(s) and 0 byte(s) received, as expected
```

The break character carries BE and FE (DR 0x0500); the driver's line for it is rate limited.

With `fifo = false` the same burst reports 64 interrupts. Without the jumper: "nothing
received - is TX jumpered to RX?".
