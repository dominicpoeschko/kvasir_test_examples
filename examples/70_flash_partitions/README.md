# 70_flash_partitions

What the bootrom knows about the flash, and what the QMI can ask the chip directly. At
boot: the picobin partition table (if there is one), the storage addresses a few runtime
addresses map to, and, through the QMI's direct mode, the flash's JEDEC id, unique id and
status register. Then a slow blink to show XIP is back. pico-examples'
`flash/partition_info` and `flash/ssi_dma`.

## What it shows

- **`Kvasir::Bootrom::getPartitionTableInfo`** (`chip/rp_common/BootInfo.hpp`,
  new): the bootrom's view of the partition table; `Bootrom::PtInfoFlags` select what the words
  after the echoed flags describe (count and unpartitioned space, each partition's
  location and permission flags, its id), `Bootrom::PtInfo::PartitionCountMask` /
  `HasPartitionTable` split the count word.
- **`chip/picobin.hpp`'s names for the words**: `PartitionPermission::S_R .. NSBOOT_W`
  for the permission letters, `PartitionFlags::HAS_ID`, and `firstSector()` /
  `lastSector()` for the two 13-bit sector fields (the inverse of
  `permissions_and_location()`); the sector addresses come from `Kvasir::Flash::XipBase`
  and `SectorSize`.
- **`Kvasir::Bootrom::flashRuntimeToStorageAddr`**, asked at every MiB mark of `HW::Board::FlashBytes`: the QMI's rolling-window translation, which lets a
  partition appear at 0x10000000 while living elsewhere in the chip.
- **`Kvasir::Qmi::direct(tx, rx)`** (`chip/rp_common/Qmi.hpp`, new) and the helpers
  `jedecId()`, `uniqueId()`, `status()`: the flash controller as a plain SPI master. XIP
  is off while direct mode is on, so the transaction runs from RAM with interrupts off and
  the XIP guard restores the memory-mapped mode after.

## Wiring

None.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
70_flash_partitions: the bootrom's partition table, address translation, and the QMI in direct mode
partition table: none, 0 partitions; unpartitioned space sectors 0..1023 permissions srSRbB
runtime 0x10000000 -> storage 0x10000000
...
runtime 0x10700000 -> storage 0x10700000
flash chip: JEDEC 0xef 0x40 0x16 (4194304 bytes), unique id 0xe4625c8a2f3a1b07, status 0x00
```
