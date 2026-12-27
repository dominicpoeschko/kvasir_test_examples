# 245_dma_bus_error

A DMA bus error is an error, not a finished transfer. The channel that meets one stops and raises the same interrupt as
at the end of a transfer, so a program that only waits for its completion takes half a transfer for a whole one. The
example gives the DMA addresses it cannot read, once as a plain copy and twice as the source of a UART frame, and shows
that the program is told and that the next transfer on the same channel is right. It judges itself: one
`DMAERR|CHECK|...` line per check, then `DMAERR|DONE|ok=..|fail=..`.

| address | why the DMA cannot read it |
|---|---|
| 0xd0000000, the SIO | only the processors reach it (RP2350 datasheet 12.6.7, RP2040 2.3.1) |
| the end of the SRAM | nothing answers behind it: a frame that begins 12 bytes before it is cut there |

## What it shows

- **`DmaBase::busError<Channel>()`** (`chip/rp_common/DMA.hpp`): asked in or after the completion callback, which runs for
  a bus error too. `ready<Channel>()` stays false meanwhile.
- **`DmaBase::abort<Channel>()`** makes the channel usable again: the RP2350 refuses to start it before (12.6.7.1). It
  clears the error, so ask before it; `busErrors()` counts what it found.
- **`Kvasir::UART::UartBehavior`**: such a frame ends as `failed` at its deadline, counted in `txTimeouts()`, also when
  most of it was sent. The next `sendNocopy()` goes out whole.
- **UARTCR.LBE**, the PL011's own loopback: what the UART sends comes back into its receiver without a wire.

## Wiring

None. The UART's TX pin carries the frames as well.

## Expected log

```
DMAERR|copy from 0xd0000000: callback true, bus error true, ready false
DMAERR|CHECK|a copy from the SIO: called back, a bus error, not ready|ok
DMAERR|CHECK|abort() clears it and counts it|ok
DMAERR|CHECK|the next copy on the channel is right|ok
DMAERR|a frame from the SIO: failed after 3803µs, 0 bytes back, 0 other, bus errors +1, tx timeouts +1
DMAERR|CHECK|failed at its deadline, never succeeded; the bus error and the timeout counted|ok
DMAERR|CHECK|nothing sent that was not in the frame|ok
DMAERR|the frame after it: succeeded, 16 of 16 bytes back, 0 other
DMAERR|CHECK|the next frame goes out whole|ok
DMAERR|a frame over the end of the SRAM: failed after 3782µs, 12 bytes back, 0 other, bus errors +1, tx timeouts +1
DMAERR|CHECK|failed at its deadline, never succeeded; the bus error and the timeout counted|ok
DMAERR|CHECK|nothing sent that was not in the frame|ok
DMAERR|the frame after it: succeeded, 16 of 16 bytes back, 0 other
DMAERR|CHECK|the next frame goes out whole|ok
DMAERR|DONE|ok=9|fail=0
```

Run on an RP2350 (2026-12-26); on an RP2040 not yet.
