# 246_dma_flash_pause

A DMA copy out of the flash goes on over an erase, a program or a flash command. Nothing wired; RP2040 and RP2350. It
judges itself: `DMAPAUSE|DONE|ok=..|fail=..`. It erases and programs one sector a quarter into the flash.

## What it shows

- **`Kvasir::Flash::XipDisabler`** (`chip/rp_common/XipControl.hpp`, `DmaFlashPause.hpp`): while XIP is off the flash
  answers nobody, the DMA neither. Every erase, program, direct command and boot ROM flash call therefore first pauses
  the busy channels that name an address in the flash, and those that chain to one, and lets them go on afterwards.
  There is nothing to call. Two unpaced copies read a table in flash through the uncached window here, and the command
  comes at every point of them: no bus error, no wrong word.
- **Without it** (RP2350, `cmake -DEXAMPLES_DMA_FLASH_UNPAUSED=ON <build>`, off by default) XIP off and on again gives bus
  errors and wrong words. Under a page program the chip can hang, the QMI in direct mode and busy for good, until a
  reset; the example does not do that.
- **The other channels go on**: one that names no flash address notes the time every 20 us, through the whole erase.
- What a paused channel feeds runs dry meanwhile: an SPI or UART transfer out of the flash can run into its timeout in
  a 40 ms erase, and is then reported as failed. A source that must not stop lies in RAM.
- **Not covered**: a list of control blocks (`DmaBase::startControlBlocks`) that name flash addresses or lies in the
  flash, a channel that triggers itself (`TRIGGER_SELF`), a ring of channels one of which is done within about one flash
  read, and the XIP stream (`Xip.hpp`). Keep those away from a flash operation. Chains are tested on the host only.
- The cost (RP2350, 150 MHz, release): a flash operation takes 1.4 us longer with no channel running, and about 0.3 KiB of
  RAM. Interrupts are masked meanwhile, before the flash is off: 1.7 us with no channel, 7.8 us with two copies paused,
  28 us with two at the boot ROM's divider.
- `Kvasir::Qmi::jedecId()` (RP2350) is a flash command that wears nothing: 20 000 of them at the flash's normal clock,
  20 000 at the boot ROM's slow one, where the reads still on their way when a channel is paused take the longest.

## Expected log

Pico 2 W, `246_dma_flash_pause_sanitize`, 0 UB reports (the times vary):

```
boot: test_examples(... 246_dma_flash_pause_sanitize/size Clang-23.1.7) reset cause: coreReset
DMAPAUSE|CHECK|the sector lies behind the image|ok
DMAPAUSE|a command, no channel running|145161ns
DMAPAUSE|CHECK|a command takes less than 1 ms|ok
DMAPAUSE|both copies alone|173µs
DMAPAUSE|commands|20000 rounds, 11703 into a running copy|0 bus errors, 0 wrong words, 0 late|command 195888ns
DMAPAUSE|CHECK|commands|ok
DMAPAUSE|CHECK|every command had its answer|ok
DMAPAUSE|both copies alone|824µs
DMAPAUSE|commands, the flash at the boot ROM's divider|20000 rounds, 13178 into a running copy|0 bus errors, 0 wrong words, 0 late|command 541896ns
DMAPAUSE|CHECK|commands, the flash at the boot ROM's divider|ok
DMAPAUSE|CHECK|every command had its answer|ok
DMAPAUSE|the longest erase|38521µs
DMAPAUSE|programs and erases|20 rounds, 20 into a running copy|0 bus errors, 0 wrong words, 0 late|command 19739750ns
DMAPAUSE|CHECK|programs and erases|ok
DMAPAUSE|1918 time stamps over an erase of 38062µs, the longest gap 20µs
DMAPAUSE|CHECK|a channel that names no flash address goes on through an erase|ok
DMAPAUSE|DONE|ok=8|fail=0
```

With `EXAMPLES_DMA_FLASH_UNPAUSED` one more line and check, `ok=9`:

```
DMAPAUSE|XIP off and on past the pause|1000 rounds|1215 bus errors, 122582 wrong words
```

The RP2040 has not been measured: no board of it ran this. Its erases and programs run the same pause (12 channels, one
port of the XIP cache), the commands are the RP2350's.
