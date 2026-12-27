# 15_flash_eeprom

Settings that survive a power cycle. A boot counter and the blink period live in a `Kvasir::Flash::CellStore` over the
flash's last two sectors; every boot loads them, increments the counter, picks a new period from it and stores them
again. Next to it the raw building block: a checksummed record written with `eraseAndWrite` into a sector of its own
and read back.

## What it shows

- **`Kvasir::Flash::CellStore<Region, Settings>`** (`Kvasir_SDK/src/kvasir/Runtime/CellStore.hpp`) over
  `chip/rp_common/FlashRegion.hpp`'s `Region<FlashBytes - 8 KiB, 2>`. `load(settings)` is false on a fresh chip,
  which keeps the defaults (`empty` in the log); `store(settings)` appends one 256-byte cell and returns `Written`
  (sequence, `erased`) or a `CellError`. One page program per boot, a sector erase every 16th; a power cut at any
  moment keeps the previous value. `107_flash_cells` uses the same region and type: it continues this count and
  tours the ring.
- **`Kvasir::Flash::eraseAndWrite(address, bytes)`.** Erases the sector and programs the bytes page by page through
  the boot ROM's flash routines, with interrupts masked while they run from RAM: a layout of your own
  (`{Settings v; uint16_t crc}`), erased at every write and not safe against a power cut in the middle. Read back
  through `Kvasir::Flash::untranslated(address)` (the uncached, untranslated XIP window) and checked
  (`read back ok`).
- **What T needs**, as `static_assert`s: `is_trivially_copyable_v<Settings>`, the record within a sector; the blink
  cycle's first, last and wrap-around values are pinned the same way, with `HW::msg` printing the offending period.
- **A duration in the record.** `blinkPeriod` is a `std::chrono::duration<std::uint32_t, std::milli>`, as trivially
  copyable as a bare `uint32_t` and never a unitless number on either side of the flash.
- **A CRC-16 from the DMA sniffer** for the raw record. `Kvasir::DmaCrc::calcCrc<crc16, Dma, channel>(bytes)`
  (`chip/rp_common/DmaCrc.hpp`) reads the bytes with a DMA channel past the controller's sniff unit, which accumulates
  the checksum. It returns a `Kvasir::Result`: a transfer that times out or hits a bus error is a `Failure`, never a
  CRC value - a failed CRC at the write programs nothing (an error line), one at the read-back does not verify the
  record. The store's own CRC handles it as a failed read: a `store()` writes nothing (`CellError::crc`), a mount
  checks that cell again with the software CRC.
- **The store's CRC on the sniffer.** `Kvasir::DmaCrc::Sniffer<Dma, ch0>` is the image's CRC engine (the hook
  `Kvasir::Crc::ImageEngines<Tag::User>`, `using type = ...`), so the store's default CRC,
  `Kvasir::Crc::ImageEngine<CRC-32/ISO-HDLC>`, runs on the sniffer (a `static_assert` says so). Listed in the Startup
  list, the entry claims ch0 (the raw record's `calcCrc` runs there too, one call after the other). The cell just
  written is read back and its CRC compared with the software's `Kvasir::Crc::Crc32` (`cell CRC-32 ... match`): the
  same CRC, so `107_flash_cells`, which keeps the software engine, reads the cells this example writes and back.
- **Where.** The store at `XipBase + FlashBytes - 2 * SectorSize` (0x107FE000 on the Feather's 8 MiB part,
  0x103FE000 on a Pico 2, 0x101FE000 on a Pico), the raw record in the 11th sector from the end (0x107F5000 on the
  Feather), clear of what survives a switch between firmwares: i2c_testing's boot record in the 4th and 3rd and, on a
  Pico W's 2 MiB, the radio's networks in the 5th and 4th (a `static_assert`). The firmware images sit at the start of
  the flash, far below; `Region::outsideImage()` checks it at run time.
- **The boot report** (`Kvasir::Boot::Report<>` in the Startup list).

## Wiring

None.

## Expected log

First boot after a chip erase on the Feather (a Pico 2 says `0x103fe000`, a Pico `0x101fe000`; the lines are the
code's, the times the Feather's sanitize run of 2026-10-20; the Pico took 1919 / 36401 µs and 693 / 38094 µs):

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
15_flash_eeprom: store at 0x107fe000 (empty): boot count 0, blink period 500ms
stored: boot count 1, blink period 200ms as sequence 1 (1441µs, no erase) - power cycle to see it stick
cell CRC-32 0x........ (the sniffer's), software 0x........: match
eraseAndWrite: record at 0x107f5000 (58947µs, read back ok)
```

Every boot after that:

```
15_flash_eeprom: store at 0x107fe000 (loaded): boot count 1, blink period 200ms
stored: boot count 2, blink period 300ms as sequence 2 (588µs, no erase) - power cycle to see it stick
cell CRC-32 0x........ (the sniffer's), software 0x........: match
eraseAndWrite: record at 0x107f5000 (57545µs, read back ok)
```

The store is one page program (well under a millisecond) except every 16th boot; the raw write is dominated by its
sector erase every time (the W25Q64JV's typical 45 ms, up to 400 ms by its datasheet), with interrupts masked for all
of it. The LED blinks at the period read from flash. Reflashing the firmware does not touch either sector; a full
chip erase does.

Do not `reset` the board right after a boot: the raw record's erase and program run for ~60 ms from shortly after
reset, and a second reset in that window loses that record (the store keeps its previous cell).
