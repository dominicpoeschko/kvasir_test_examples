# 07_uart_echo

UART0 on the TX/RX header pins, 115200 8N1. A banner at boot; every line typed comes back as
`echo: <line>`.

## What it shows

- **`Kvasir::UART::UartBehavior<Config, Clock, Dma, channel, priority, RxBufferSize>`.** The
  config names the instance, the pins, the baud rate and the frame format; the divisors are
  computed at compile time and checked against a 0.5 % tolerance. Pins the instance cannot
  reach are rejected. The clock times the transmit timeout (180_uart_tx_timeout).
- **Receive through the interrupt into a queue.** The ISR pushes each byte into a
  `Kvasir::Atomic::Queue` of `std::optional<std::byte>`; the loop takes them out one at a
  time with `Uart::receive(optional&)`. An empty optional marks an RX overrun.
- **Transmit by DMA.** `sendNocopy(span)` starts a channel; the buffer must stay untouched
  until `transferInProgress()` is false, so every send - the banner at boot, each echo -
  sits behind that check. Buffers that outlive the transfer, not temporaries. The transmit
  buffer is sized from its pieces (`Prefix.size() + LineCapacity + Eol.size()`), and the
  echo is assembled with `std::ranges::copy`.
- **The DMA controller as a Startup entry.** `Kvasir::DMA::DmaBase<Config>` owns channels
  and the DMA interrupt; a driver's channel is checked against its DmaBase at compile time.

## Wiring

A 3.3 V USB-serial adapter: its RX to the board's **TX** (GPIO0), its TX to **RX** (GPIO1),
GND to GND. A terminal at 115200 8N1.

## Expected

In the terminal:

```
Kvasir 07_uart_echo: type a line and press Enter
hello
echo: hello
```

In the log:

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
07_uart_echo: UART0 TX GPIO0 / RX GPIO1, 115200 baud
echoed line #1 (5 bytes)
```

The LED toggles per echoed line. Lines longer than 128 bytes are echoed in pieces, and no
byte is lost: the one that did not fit is carried over and starts the next piece.
