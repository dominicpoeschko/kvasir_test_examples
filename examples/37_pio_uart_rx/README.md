# 37_pio_uart_rx

A UART receiver made of one PIO state machine, interrupt driven. The hardware UART sends a
line once a second; jumpered back into the PIO's RX pin, each received byte arrives
through a PIO interrupt into a queue, and the loop logs the line together with how many
interrupts it took. pico-examples' `pio/uart_rx` (the `uart_rx_intr` variant).

## What it shows

- **`Kvasir::Pio::RxNotEmptyIrq` / `TxNotFullIrq` / `FlagIrq`** (`chip/rp_common/PioIrq.hpp`):
  one Startup entry per interrupt source on one of a PIO instance's two NVIC lines - a state
  machine's RX FIFO not empty or TX FIFO not full, or a program-raised IRQ flag - each with its
  own handler. Any number share a line; Startup generates the line's ISR
  (`kvasir/StartUp/SharedIsr.hpp`). A flag is cleared after its handler.
- **`jmpPin`**: the program's `jmp pin good_stop` tests the RX line where the stop bit
  belongs. A low there is a framing error or a break, which the program reports with
  `irq 4 rel` (flag 4 for machine 0, `RxSm::relativeFlag(4)`) instead of pushing the byte.
  The RP2040 routes flags 0..3 to the NVIC only, so there the loop polls the sticky flag
  (`RxSm::irqFlags()`) instead of taking it as an interrupt source.
- **`inPullUp`**: the RX pad's pull-up keeps an undriven line idle high.
- **The byte in the top of the word.** Shift right with a manual push after 8 bits leaves
  the data in bits 31..24: `word >> 24`.
- **ISR to loop** through `Kvasir::Atomic::Queue`, as 07 does with the hardware UART.
- **`CyclesPerBit`**: the program's delays are written in it (`RxProgram`, built by the
  compiler's PIO assembler), and the state machine's clock divider is computed from it, so
  the program and the divider cannot disagree.

## Wiring

A jumper from TX to RX (GPIO0 to GPIO1). Pulling RX to ground briefly produces framing
errors in the count.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
37_pio_uart_rx: PIO0 SM0 receives at 115200 baud on GPIO1 (8 cycles a bit, PIO0_IRQ_0: FIFO + flag 4); UART0 sends on TX every 1s
round 1: 40 bytes in 40 PIO interrupts, 0 framing errors, 0 dropped so far: Hello, world from PIO with interrupts!
```

(One interrupt per byte: the FIFO source fires as soon as one word is there and the loop
is otherwise idle. Under load several bytes queue up per interrupt.)
