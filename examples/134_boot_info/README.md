# 134_boot_info

What the RP2350's boot ROM says about this boot, and flash data read the way an image the boot ROM launched from an
A/B partition must read it. It judges itself: `BOOTINFO|DONE|ok=..|fail=..`.

## What it shows

- **The untranslated window** (`Kvasir::Flash::XipUntranslatedBase`, `Kvasir::Flash::untranslated()`, in
  `chip/rp_common/flash.hpp`). An image launched from a partition runs with the QMI's address translation mapping
  `0x10000000` onto that partition alone. A read of a data partition through `0x10000000` is then a bus fault.
  `0x1c000000` (RP2350 data sheet 4.4, "XIP, Uncached + Untranslated") reads flash byte for byte. The RP2040 has no
  translation and uses its uncached `0x13000000`. `FlashRegion::read` reads there. On
  this board (no partition table) translation is the identity, so both windows must give the same bytes.
- **The placement check in flash bytes** (`Region::outsideImage()`): a region over the image is refused, one past it
  accepted. On the RP2350 the image's end goes through the boot ROM's `flash_runtime_to_storage_addr`, so the check
  also holds in a partitioned image, where the image is linked at `0x10000000` but lies at the partition's base. The
  ROM answers in the XIP space (`0x10001000` -> `0x10001000` here), not as a byte offset; the example checks that.
- **The image end it compares with** (`BOOTINFO|image end`): `_LINKER_image_end_flash_` (Kvasir_SDK
  `linker/common.ld`), every section loaded into flash. Nothing is loaded after `.data` in this single-core image, so
  it must equal `.data`'s load end; in a multicore RP2040 image it lies past the CoreResetGuard routine (129).
- **RP2350: `Kvasir::Bootrom::bootInfo()`**, the boot ROM's `get_sys_info(BOOT_INFO)` (data sheet 5.4.8.17): TBYB and
  update flags, partition (`254`, i.e. -2, on this board without a partition table), boot type, diagnostic. **`trialBoot()`** is BUY_PENDING on a FLASH_UPDATE
  boot. It is the check chip_rp2350's `FirstInitStep` uses to leave the boot ROM's 16.7 s watchdog of a TBYB trial
  running (5.1.17). BUY_PENDING alone can be stale after a boot through BOOTSEL.
- **RP2350: `Kvasir::Bootrom::explicitBuy(scratch)`** (5.4.8.4) on an image that is no trial returns 0 and leaves
  the image's first sector as it was. It runs with interrupts masked, and after the printer's firmware check (107's
  note on flash operations early in a boot).

A real trial (a TBYB image in an A/B partition table, started with a FLASH_UPDATE boot) needs a partitioned board.
This example does not set one up.

## Wiring

None.

## Expected log

Feather RP2350, `134_boot_info_sanitize`, flashed by the printer (2026-10-15, the image end lines 2026-10-18;
`kvasir_bench.py ub` = 0):

```
BOOTINFO|untranslated window 0x1c000000
BOOTINFO|CHECK|the image's first bytes: the same through both windows|ok
BOOTINFO|CHECK|the last sector: the same through both windows|ok
BOOTINFO|CHECK|Region::read gives the last sector's bytes|ok
BOOTINFO|CHECK|a region over the image is refused|ok
BOOTINFO|CHECK|a region past the image is accepted|ok
BOOTINFO|image end 0x100039c0
BOOTINFO|CHECK|the image ends at .data's load end (nothing loaded after it)|ok
BOOTINFO|valid=true|tbyb_and_update=0x00|partition=254|boot_type=0x00|diagnostic=0x0000500d
BOOTINFO|CHECK|the boot ROM answered BOOT_INFO|ok
BOOTINFO|runtime 0x10001000 is storage 0x10001000
BOOTINFO|CHECK|flash_runtime_to_storage_addr: the XIP address itself without a partition table|ok
BOOTINFO|CHECK|a debugger-flashed image is no TBYB trial|ok
BOOTINFO|explicit_buy=0
BOOTINFO|CHECK|explicit_buy on an image that is no trial returns 0|ok
BOOTINFO|CHECK|and leaves the image's first sector as it was|ok
BOOTINFO|DONE|ok=11|fail=0
```

The RP2040 trees run the first six checks only: Pico, `134_boot_info_sanitize` (2026-10-18; `ub` = 0): untranslated
window `0x13000000`, `image end 0x10002e50`, `BOOTINFO|DONE|ok=6|fail=0`.
