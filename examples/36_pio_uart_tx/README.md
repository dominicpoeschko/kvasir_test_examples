# 36_pio_uart_tx

A UART transmitter made of one PIO state machine: 8N1 at 115200 baud on the TX pin, one
line a second. With TX jumpered to RX the hardware UART receives the line and the log
shows it. pico-examples' `pio/uart_tx`.

## What it shows

- **A side-set program.** `TxProgram` declares side-set 1 opt (`a.sideSet(1, true)`): the start and stop
  bits come from the side-set, the data from `out pins`, both on the same GPIO. The
  config names the pin as `outPins` and `sidesetPins` (configured once) and sets
  `sidesetOptional`.
- **`pinsInitialHigh`** (new in `chip/rp_common/PioStateMachine.hpp`): the TX line is
  driven high before the machine starts, so it idles correctly and the first start bit is
  clean.
- **The divider from a baud rate.** The program exports its `CyclesPerBit` (`.define
  public`, eight), so `clockDiv = clk_sys / (CyclesPerBit * baud)` (162.76 here); the 16.8
  fixed-point divider is set from the double at compile time, and the baud rate it really
  produces is asserted within 1 % of the request. The receive buffer is sized from the
  text, and the receive window is asserted to be longer than the text's wire time.
- **`joinTx`**: an eight-deep FIFO for a machine that only transmits.
- **A receive-only hardware UART** (`txPinLocation = NotUsed`), because the PIO owns TX;
  `Uart::receive()` hands the bytes to the loop.
- **A driver over a state machine.** `PioUartTx` derives from `Kvasir::Pio::StartupOf<TxSm>`:
  the base gives Startup the machine's entry (`Provides`, `Claims`, the init steps, the runtime
  inits), the driver exposes only `tryPush()`. A driver that adds to one of them (a DMA claim,
  a chip-select pin) redeclares just that member. The machine's debug reads
  `StateMachine::pc()`, `pinCtrl()` and `enabledMask()` are logged once at the start.

## Wiring

A jumper from TX to RX (GPIO0 to GPIO1), or a 3.3 V USB-serial adapter's RX on the TX pin
to watch the text arrive on a terminal.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
36_pio_uart_tx: PIO0 SM0 transmits at 115200 baud (8 cycles per bit, divider 162.76) on the TX pin; UART0 listens on RX; a line every 1s
TX machine: pc 0 (offset 0), PINCTRL 0x40100000, enabled machines 0x1
round 1: sent 26 bytes, UART received 26: Hello, world! (from PIO)
```
