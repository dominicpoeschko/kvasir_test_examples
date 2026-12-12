# 117_uart_detach

A UART that lets go of its line for a peer that is not powered, and takes it back: UART0 starts detached
(`startDetached`), looped back to itself, is attached, detached in the middle of a DMA transmit and attached
again. It judges itself: one line per check, then `DETACH|DONE|ok=..|fail=..`.

## What it shows

- **`UartConfig::startDetached = true`.** The port comes up with both pins as inputs without pulls - the
  pad's function select is SIO (5), PUE and PDE off, IE on, OD on - and its receive interrupts masked. An
  unpowered module is neither fed through its input by an idle-high TX nor read as an endless break on a
  line it holds low. The example reads `IO_BANK0 GPIOn_CTRL.FUNCSEL` and `PADS_BANK0 GPIOn` back for both pins.
- **A transmit while detached reaches no pin**: nothing comes back over the loop, no receive interrupt runs.
- **`Uart::setAttached(true)`**: FUNCSEL is UART (2) again, the receive FIFO is drained and its error flags
  (UARTRSR, UARTICR) cleared, the receive interrupts unmasked; a 64-byte burst comes back whole, nothing stale
  in front of it.
- **`Uart::setAttached(false)` during a 256-byte DMA transmit**: the DMA stops and the pins float; what the
  transmitter still held (32 FIFO entries and the shift register) is thrown away by a block reset of the UART
  (RESETS), because the PL011 has no FIFO flush - UARTLCR_H.FEN only switches to character mode. The block is
  configured again with receive masked, and `transferInProgress()` is false when `setAttached()` returns: measured
  idle 2 µs after the detach, where the unflushed FIFO took 2854 µs (33 frames, 2865 µs predicted). No receive
  interrupt after the cut, and the echo after attaching again is clean.
- **`Uart::rxBreaks()`** (since 2026-11-16): a break on the line - a peer that resets, loses its supply or lets go
  of the line holds it low longer than a frame - is a state of the line, not a character broken on its way. The
  receive interrupt counts it (UARTDR.BE) and pushes it as an empty optional, and logs no character error.
  `UARTLCR_H.BRK`, held for four frames ("at least two complete frames", RP2350 datasheet 12.1.8), sends one over
  the loopback; the echo after it is clean.
- **`Uart::attached()`**, and two things that do not compile: `startDetached` on a transmit-only UART (no
  `rxPinLocation`: only the receiving `UartBehavior` has `setAttached()`) and on a `UartStream` - either would
  leave its pins floating for good.

## Wiring

A jumper from TX to RX (GPIO0 to GPIO1 on the Feather and the Pico), as for 33_uart_fifo. Without it the echo
checks fail ("nothing came back") and the rest passes.

## Expected log

`117_uart_detach_sanitize` on the Feather RP2350, 2026-10-08 (0 UB reports):

```
DETACH|BOOT|attached=false|ok
DETACH|PIN|boot|tx|funcsel=5|pue=false|pde=false|ie=true|od=true|ok
DETACH|PIN|boot|rx|funcsel=5|pue=false|pde=false|ie=true|od=true|ok
DETACH|QUIET|sent 64 B detached|received 0+0 errors|rx interrupts 0|ok
DETACH|PIN|attached|tx|funcsel=2|pue=false|pde=false|ie=true|od=false|ok
DETACH|PIN|attached|rx|funcsel=2|pue=false|pde=false|ie=true|od=false|ok
DETACH|ECHO|attached|stale before:0+0 errors|64 of 64 back|0 errors|ok
DETACH|CUT|256 B sent, detached after 5555µs|idle 2µs later (unflushed FIFO: 2865µs)|64 B back before|0+0 errors, 0 rx interrupts after|ok
DETACH|PIN|cut|tx|funcsel=5|pue=false|pde=false|ie=true|od=true|ok
DETACH|PIN|cut|rx|funcsel=5|pue=false|pde=false|ie=true|od=true|ok
DETACH|PIN|again|tx|funcsel=2|pue=false|pde=false|ie=true|od=false|ok
DETACH|PIN|again|rx|funcsel=2|pue=false|pde=false|ie=true|od=false|ok
DETACH|ECHO|again|stale before:0+0 errors|64 of 64 back|0 errors|ok
DETACH|BREAK|rxBreaks +1|received 0+1 empty|ok
DETACH|ECHO|after the break|stale before:0+0 errors|64 of 64 back|0 errors|ok
DETACH|DONE|ok=16|fail=0
```

The BREAK and its echo came with the break count (2026-11-16): ran on the Pico 2 W, which has no jumper - the five
loopback checks failed as expected (`DETACH|DONE|ok=11|fail=5`, `rxBreaks +0`), the pin and quiet checks passed, 0
UB. The break run with the jumper (Feather or a jumpered Pico 2 W) is owed; the lines above for it are the expected
ones, not a capture.

Built for the Pico (RP2040), not run there yet (the bench's Pico has no TX-RX jumper).
