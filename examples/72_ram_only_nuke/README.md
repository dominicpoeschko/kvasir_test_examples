# 72_ram_only_nuke

An image that lives in RAM and erases the whole flash: every sector wiped, "NUKE" written
into the first page so picotool can tell, three blinks, and back into BOOTSEL.
pico-examples' `flash/nuke`.

## What it shows

- **`RAM_ONLY`** in `add_example()` and in the SDK's `kvasir_executable_variants()` /
  `target_configure_kvasir()` (new for this example): the chip's RAM-only linker file
  (`chip/linker/chip_ram_only.ld`, everything in SRAM, no flash region) and the define
  `KVASIR_RAM_ONLY`. The UF2 the build produces targets 0x20000000; the bootrom loads it
  into RAM and runs it without touching the flash.
- **Why**: code that erases the flash cannot run from it. The bootrom's flash functions
  are RAM-resident anyway, but an image that is entirely in RAM is what makes "erase
  everything" safe.
- **`Kvasir::Bootrom::flashErase` / `flashWrite`**, each under its own interrupt guard as the chip's
  `flash.hpp` does it, the eyecatcher read back through XIP afterwards (the guard flushed the
  cache), and **`Kvasir::Bootrom::resetToUsbBoot()`**, which never returns.
- **The flash's size from the board header** (`HW::Board::FlashBytes`: 8 MiB on the
  Feather, 4 MiB on the Pico 2, 2 MiB on the Pico) and its geometry from the chip package
  (`Kvasir::Flash::SectorSize` / `PageSize`); the sector count is derived and checked at
  build time.

## Running it

Hold BOOTSEL, plug the board in, and copy `build/72_ram_only_nuke_release_flash.uf2` onto
the RPI-RP2 drive: the bootrom loads it into RAM and runs it. Or with picotool:

```
picotool load -x build/72_ram_only_nuke_release.elf
```

The J-Link `flash_*` targets write flash and are not the way to run this one.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
72_ram_only_nuke: running from RAM; erasing 8388608 bytes of flash (2048 sectors)
erased; eyecatcher "NUKE" read back through XIP; rebooting into BOOTSEL
```

after which the board shows up as a drive with an empty flash.
