# 168_block_gates

The block-gate check: a peripheral block's registers work only once its gate is open (on the RP chips: its RESETS
bit released). Each chip has one table of its gated blocks (`chip/Blocks.hpp`, read through
`Kvasir_SDK/src/kvasir/Hal/Block.hpp`'s `Hal::BlockGates` hook), and Startup refuses an image in which a
Startup-phase write goes into a block that no listed `powerClockEnable` opens. The same mechanism runs on the
RP2350, the RP2040 (which had no check before), the SAM D21/C21/E51 (their PM/MCLK clock masks) and the STM32F413
(its RCC enable bits). There is no switch to turn it off: an image it refuses lists the missing opener.

The example judges itself: `GATES|DONE|ok=..|fail=..`.

## What it shows

- **`Rp::Block<Regs>`** (`chip/rp_common/Block.hpp`): a driver's per-instance facts as one table row instead of an
  `if constexpr` ladder per driver - the `reset` and `resetDone` fields, the gate `id` (the RESET bit), `Irqs`, and
  `dreqTx` / `dreqRx` (a PIO row: `dreqTxOf<sm>()`, `dreqRxOf<sm>()`). The `static_assert`s check that the UART
  driver's `powerClockEnable`, `InterruptIndexs` and DMA requests are these rows, and the log prints the rows of the
  listed UART and SPI and of the unlisted PWM.
- **The check, at compile time**: a write into the UART block in `initStepPeripheryConfig` claims
  `Hal::Gate<id>`; `clear(reset)` in a `powerClockEnable` provides it. An entry with the write and no opener is
  refused (`static_assert(!ResourceCheck<...>::claimsProvided)`); listed in a real Startup list, the build stops
  with

  ```
  a peripheral claims a hardware resource nothing in any Startup list provides: ... a peripheral writes a block
  that no listed powerClockEnable opens (the id is the chip's gate number, Kvasir::Hal::BlockGates)
  ```

  (the text the SDK's `hal_must_fail` test pins). Only Startup-list actions are checked; a run-time `apply()` is not.
- **At run time**: RESET_DONE of the listed UART and SPI is set after Startup; the PWM, which no entry lists, is still
  held in reset by FirstInitStep.

## Wiring

None.

## Expected log

Build-checked on both trees (the run is owed at the checkpoint, on the Feather RP2350 and the Pico). On the Feather
RP2350 (UART0, SPI0; RP2350 RESETS bits: uart0 26, spi0 18, pwm 16; DREQs uart0 28/29, spi0 24/25):

```
168_block_gates: Rp::Block rows, the gate check, RESET_DONE of listed and unlisted blocks
GATES|UART at 0x40070000: gate id 26, tx DREQ 28, rx DREQ 29, out of reset: yes
GATES|SPI at 0x40080000: gate id 18, tx DREQ 24, rx DREQ 25, out of reset: yes
GATES|PWM at 0x400a8000: gate id 16, tx DREQ 63, rx DREQ 63, out of reset: no
GATES|CHECK|the listed UART and SPI are out of reset|ok
GATES|CHECK|the PWM, which no entry lists, is still held in reset|ok
GATES|CHECK|the UART's gate id is its RESET bit|ok
GATES|DONE|ok=3|fail=0
```

On the Pico (RP2040) the rows are the RP2040's (RESETS bits uart0 22, spi0 16, pwm 14, uart1 23, spi1 17; DREQs
uart0 20/21, spi0 16/17, uart1 22/23, spi1 18/19, RP2040 datasheet 2.14.3 and 2.5.3.1), for the board's UART and SPI
instances; the checks are the same.
