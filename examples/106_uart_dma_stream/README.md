# 106_uart_dma_stream

The board's UART streamed by DMA both ways, looped back to itself: `Kvasir::UART::UartStream`
(`chip/rp_common/UARTStream.hpp`) with a `Kvasir::Atomic::BipBuffer` behind the transmitter and a DMA ring behind the
receiver, at 1 MBaud. It judges itself: `UARTSTREAM|DONE|ok=..|fail=..`.

## What it shows

- **The bip buffer behind TX** (`Kvasir_SDK/src/kvasir/Atomic/BipBuffer.hpp`): `write()` copies, `writeReserve(n)` /
  `writeCommit(k)` fill the buffer in place (the loop alternates both). Every contiguous run is one DMA sequence; the
  channel's completion callback starts the next, so a writer never waits for the line and never hands the DMA a
  buffer it still owns.
- **RX as a DMA ring read in place**: `readReserve()` is a span of the ring itself, `readCommit(k)` frees it. The ring
  (2048 B, 4 segments) is re-armed per segment from the DMA interrupt, the read cursor comes from `TRANS_COUNT`
  (RP2040-E12: `WRITE_ADDR` of a wrapping transfer reads wrong).
- **The receive-timeout interrupt while the DMA drains the FIFO**: one round with `UARTIMSC.RTIM` set counts it
  (`Uart::receiveTimeouts()`); 0 in 64 KiB on the Feather - the stream keeps it off.
- **How long interrupts may be masked** before the ring stalls, from the config: `maskBudgetChars` = three free
  segments, 15.36 ms at 1 MBaud. A round masks interrupts for half of that in the middle of 8 KiB and loses nothing.
- **A reader that falls a ring behind**: it sleeps while 8 KiB arrive. The ring fills (2048 B) and stalls, the FIFO
  takes 32 more characters, the rest is an overrun - both counted in `rxLost()`, and every byte that did arrive is the
  stream's start, intact. The next 4 KiB come through again.
- **`receive()`**, the queue UART's interface on top (what `Gnss::Nmea` / `Ubx` were written against): the stall
  round's overruns as one empty optional, then the bytes, then a break as one empty optional (and its 0 character -
  `std::byte` elements drop UARTDR's flags; `RxRing<..., std::uint16_t>` keeps them per character).
- **RTS/CTS**: a second stream type with `rtsPinLocation` / `ctsPinLocation` is compiled (pins and `UARTCR.RTSEN/CTSEN`)
  but not run - UART0's CTS/RTS are GPIO2/3, the board's I2C header. `RtsCtsJumper = true` and a GPIO3 -> GPIO2 jumper
  run the whole example with flow control.

## Wiring

A jumper from TX to RX: GPIO0 -> GPIO1 on the Feather and the Picos (as 33_uart_fifo).

## Run it

```sh
K=Kvasir_SDK/tools/kvasir_bench.py; B=test_examples/build; T=106_uart_dma_stream_sanitize
python3 $K flash $B $T && python3 $K wait-for $B $T 'UARTSTREAM\|DONE' --timeout 20 && python3 $K ub $B $T
```

## Expected log

Feather RP2350 (2026-10-04, sanitize and release_log alike, 0 UB):

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
106_uart_dma_stream: UART0 1000000 baud, TX bip 1024 B on ch2, RX ring 2048 B (4 x 512) on ch3
ring covers 15360µs of masked interrupts (1536 chars) before it stalls
receive-timeout interrupts with the DMA draining: 0 in 65536 B
round 1: 65536 B out, 65536 B back in place in 655ms, 0 bad, 0 overruns, 0 stalls
masked round: interrupts off 7680µs after 1 KiB, 8192 of 8192 B back, 0 bad, 0 stalls
stall round: reader paused 86ms -> 2080 B back (2048 ring + 32 FIFO), 0 bad, 1 stall(s), 1 overrun(s)
after the stall: 4096 of 4096 B back, 0 bad
receive(): 512 of 512 B, 0 bad; break: 1 marker(s), 1 byte(s), 1 break(s) counted
UARTSTREAM|DONE|ok=10|fail=0
```

(one `UARTSTREAM|CHECK|...|ok` line per check between them.) The Pico on the bench has no TX -> RX jumper (33_uart_fifo
receives nothing there either): its run sent the 64 KiB and went idle, every receive check failed.
