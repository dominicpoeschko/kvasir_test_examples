# 198_boot_locks

The RP2350 boot ROM's boot locks around the ROM calls that check them, `load_partition_table` and `explicit_buy` with
XIP off around them, and the boot ROM's block walk read back from the image's own flash (`chip/PicobinReader.hpp`).
RP2350_ONLY, nothing wired. It judges itself: `BOOTLOCKS|DONE|ok=..|fail=..`.

## What it shows

- **`Kvasir::Bootrom::BootLockGuard<BootLock::x>`** (`chip/rp_common/BootLock.hpp`): claims BOOTRAM BOOTLOCKn for its
  scope (a read claims, a write releases: RP2350 datasheet 4.3 Table 448; the SVD marks the read with `readAction`);
  `held()` says whether it got it, a nested guard of the same lock does not. `bootLockCheckingOn()`: lock 7 claimed.
- **Lock checking on**, as a pico-sdk boot stage (picotool's decryption bootloader) leaves it: the example claims lock
  7 itself. A raw ROM call then answers `BOOTROM_ERROR_LOCK_REQUIRED` (-19) - `RomFunctions::getPartitionTableInfo`,
  `RomFunctions::otpAccess` - while the `Bootrom::` wrappers take their lock (pico-bootrom `inline_s_lock_check`:
  SHA-256 for the partition table calls, OTP for `otp_access` and `explicit_buy`'s rollback rows) and succeed.
- **`Bootrom::loadPartitionTable(workarea, forceReload)`**: the ROM rescans the flash, setting the QMI to serial 03h at
  clk_sys / 6 itself without taking the flash out of continuous read first, and leaves it so. The wrapper runs it
  from RAM inside an `XipGuard`: the QMI's read mode (continuous EBh, `M0_RFMT 0x000482a8`, `M0_RCMD 0x0000a0eb`) is
  the image's again afterwards - and after `explicitBuy()` too, which erases and programs in direct mode the same way.
  Called raw (the way the patch had it, a one-off experiment on 2026-11-02) the QMI stayed at `M0_RFMT 0x00001000`,
  `M0_RCMD 0x00000003`, `M0_TIMING 0x60007206` for the rest of the run, and the flash walk below took 1.8 ms instead
  of 0.5 ms.
- **`Kvasir::Picobin::walk()` over flash** (untranslated, `Flash::xipUntranslatedBase`): a closed loop, its IMAGE_DEF
  the one `chip/StartUp.hpp` writes (`Kvasir::Startup::imageDef`, at 0x110), executable, bought, accepted, no VERSION;
  `partitionTable()` finds a table exactly when `get_partition_table_info` says the boot ROM has one.
- **`Picobin::Walker`** fed the boot ROM's reads one at a time (a block search reads at most 512 bytes, a hash's
  load map pieces up to `maxReadBytes`; copied out as a PICOBOOT client would receive them) ends where the walk over
  memory does: 2 reads for this image, which has no hash.
- **`Picobin::partitionTable()`** is the boot ROM's slot search (`FlashWalker`: slot 0, and slot 1 at 4 KiB unless
  slot 0 decides alone): none on a plain board, as `get_partition_table_info` says.

- **`Kvasir::Picobin::bootRulesOfThisChip()`** (`chip/PicobinRules.hpp`): the boot ROM's revision (its byte at 0x13:
  the Feather has the A2 ROM) and the OTP flags the flash boot reads; **`Picobin::predictBoot(flash, rules)`**: the
  whole flash boot predicted - on a plain board, this image from its own IMAGE_DEF. The `release` variant writes
  `bootLocksResult` {done 0x600dd0e5, ok, fail} for `kvasir_bench.py peek` (no log there).

## Expected log

Feather RP2350, `198_boot_locks_sanitize` (2026-11-02, `kvasir_bench.py ub` = 0):

```
boot: test_examples(... 198_boot_locks_sanitize ...) reset cause: coreReset
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
BOOTLOCKS|CHECK|lock checking is off after a Kvasir boot|ok
BOOTLOCKS|CHECK|a guard claims the SHA-256 lock|ok
BOOTLOCKS|CHECK|a nested guard of the same lock does not|ok
BOOTLOCKS|CHECK|and the lock is free again after the guard|ok
BOOTLOCKS|MODE|M0_RFMT 0x000482a8|M0_RCMD 0x0000a0eb|M0_TIMING 0x40002202
BOOTLOCKS|CHECK|lock 7 claimed: checking on|ok
BOOTLOCKS|RAW|get_partition_table_info -19
BOOTLOCKS|CHECK|a raw get_partition_table_info answers LOCK_REQUIRED|ok
BOOTLOCKS|CHECK|Bootrom::getPartitionTableInfo takes the lock and answers|ok
BOOTLOCKS|CHECK|a raw otp_access answers LOCK_REQUIRED|ok
BOOTLOCKS|OTP|rc 0|CHIPID0 0x06518c|CHIPID1 0x2a61a3
BOOTLOCKS|CHECK|Bootrom::otpAccess takes the lock and reads|ok
BOOTLOCKS|LOAD|load_partition_table 0
BOOTLOCKS|CHECK|Bootrom::loadPartitionTable (forced) takes the lock and loads|ok
BOOTLOCKS|CHECK|the QMI reads in the image's mode again after it|ok
BOOTLOCKS|CHECK|Bootrom::explicitBuy on an image that is no trial: 0|ok
BOOTLOCKS|CHECK|and the QMI's mode is the image's after it too|ok
BOOTLOCKS|CHECK|checking off again with lock 7 released|ok
BOOTLOCKS|ROM_PT|rc 4|count word 0x00000000
BOOTLOCKS|WALK|outcome 3|first block 0x110|IMAGE_DEF at 0x110 (StartUp's at 0x110)|flags 0x1021
BOOTLOCKS|CHECK|the walk over flash finds a closed loop|ok
BOOTLOCKS|CHECK|its IMAGE_DEF is the one chip/StartUp.hpp writes|ok
BOOTLOCKS|CHECK|an executable, bought, accepted, without a version|ok
BOOTLOCKS|CHECK|a partition table read from flash exactly when the boot ROM has one|ok
BOOTLOCKS|WALKER|2 reads of at most 4096 bytes
BOOTLOCKS|CHECK|Walker fed one read at a time ends where the walk over memory does|ok
BOOTLOCKS|RULES|boot ROM A2|slot size 4096|secure false
BOOTLOCKS|CHECK|Picobin::romVersion is the boot ROM's version byte|ok
BOOTLOCKS|CHECK|Picobin::predictBoot: this flash image boots, from its own IMAGE_DEF|ok
BOOTLOCKS|DONE|ok=21|fail=0
```

The CHIPID words are the chip's own. On a board 199 left partitioned, `ROM_PT` says `count word 0x00000102` and the
table check reads both sides as "has one"; a flash over the probe rewrites sector 0 and the board is plain again.

## Run it

```bash
python3 Kvasir_SDK/tools/kvasir_bench.py flash test_examples/build 198_boot_locks_sanitize
python3 Kvasir_SDK/tools/kvasir_bench.py wait-for test_examples/build 198_boot_locks_sanitize 'BOOTLOCKS\|DONE' --timeout 20
```
