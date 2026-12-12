# 155_hal_vocabulary

The SDK's HAL vocabulary (`Kvasir_SDK/src/kvasir/Hal/`) on a real Startup list. These are the names every chip
family shares for clocks, block owners, DMA channels, UART streams, SPI modes and bonded pins:

- `Hal/Clocks.hpp`: `Hal::Clk`, `Hal::Claim`, `Hal::hzOf`, `Hal::providersOf`, `Hal::ClockTag` (every clock claim needs a provider).
- `Hal/Owns.hpp`: `Hal::Owns<Regs>`, one owner per peripheral block, keyed by its base address.
- `Hal/Dma.hpp`: `Hal::DmaChannel<Controller, n>`.
- `Hal/Uart.hpp`: `Hal::Uart::DataBits/Parity/StopBits` and the concepts `ByteSource` and `ByteSink`.
- `Hal/Spi.hpp`: `Hal::ClockMode`.
- `Hal/Pins.hpp`: `Hal::Pins::isBonded` over each chip's bonded masks.

The example judges itself: `HAL|DONE|ok=..|fail=..`.

## What it shows

- **`Hal::Uart::ByteSink` / `ByteSource`**: `sendAll()` and `receiveFor()` in `main.cpp` take any family's UART by
  concept. The RP `UartBehavior`, the SAM SERCOM `UartBehavior` and the STM32 `Usart::Port` all fit. The RP one
  meets both concepts (a `static_assert`). On the Feather, a jumper from GPIO0 (TX) to GPIO1 (RX) loops an 8-byte
  frame back, and the frame is compared byte for byte. `send()` takes all of a span while nothing is in flight. It
  does not copy, so the bytes must stay valid until `txIdle()`. `txIdle()` is UARTFR.BUSY clear with no DMA running.
  An empty span starts nothing.
- **`Hal::hzOf<Clocks::ClkPeri, ClockSettings::Provides>()`**: this reads back the rate the clock tree programs
  clk_peri to. That is the number that the UART's and the SPI's `clockSpeed` claim (`Hal::Claim`). A config at
  another rate does not build.
- **`Hal::Owns<Regs>`**: the UART and SPI drivers provide their block's base address. A second driver on one block
  is Startup's "provided by two peripherals: peripheral block at 0x40070000".
- **`Hal::DmaChannel`**: the one DmaBase provides channels 0..2. The SPI claims 0 and 1, and the UART claims 2.
  The example reads all of this from the types with `Startup::ResourceIds` and logs it.
- **`Hal::ClockMode`**: the SPI's CPOL/CPHA, in the enum that the chip drivers and kvasir_devices' queued SPI share.

## Wiring

- **Feather RP2350**: jumper GPIO0 (TX) to GPIO1 (RX), the same jumper that 33 and 106 use.
- **Pico (RP2040)**: nothing. The bench Pico has no jumper, so on the RP2040 the example sends and waits for
  `txIdle()` only, and it says so (`LoopbackWired` in main.cpp, 5 checks instead of 6).

## Expected log

From `155_hal_vocabulary_sanitize` on the Feather RP2350 (2026-10-19; `kvasir_bench.py ub` = 0):

```
155_hal_vocabulary: Hal::Uart concepts, Hal::hzOf, Hal::Owns, Hal::DmaChannel, Hal::ClockMode
HAL|clk_peri 150000000 Hz (Hal::hzOf), the UART and the SPI claim 150000000 Hz
HAL|CHECK|the drivers claim the rate the clock tree provides|ok
HAL|DmaBase|provides DMA channel 0
HAL|DmaBase|provides DMA channel 1
HAL|DmaBase|provides DMA channel 2
HAL|SPI|provides block 0x40080000
HAL|SPI|claims DMA channel 0
HAL|SPI|claims DMA channel 1
HAL|UART|provides block 0x40070000
HAL|UART|claims DMA channel 2
HAL|CHECK|the UART owns its block by base address|ok
HAL|CHECK|SPI on channels 0 and 1, UART on 2, each claimed once|ok
HAL|SPI mode 0 (Hal::ClockMode)
HAL|CHECK|ByteSink: the frame taken, txIdle() once the last stop bit is out|ok
HAL|loopback: 8 of 8 bytes back, 0 marks
HAL|CHECK|ByteSource: the frame back over the TX -> RX jumper, byte for byte|ok
HAL|CHECK|an empty send takes nothing|ok
HAL|DONE|ok=6|fail=0
```

On the Pico (RP2040, 2026-10-19, `ub` = 0), clk_peri is 125000000 Hz and the block addresses are the RP2040's. In
place of the two loopback lines it logs:

```
HAL|loopback: not wired on this board, TX and txIdle() only
HAL|CHECK|an empty send takes nothing|ok
HAL|DONE|ok=5|fail=0
```

The SAM side of the same vocabulary (a SERCOM USART that claims `ClkSercomCore<n>` and a DMA channel) is
samd21_bench's `hal` main.
