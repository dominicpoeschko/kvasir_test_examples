# 199_tbyb_ab_update

A/B updates with try-before-you-buy (RP2350 datasheet 5.1.16, 5.1.17), done by the image to itself on a board it
partitions itself: an upgrade whose hash is wrong, which the boot ROM refuses; the hashed upgrade with a trial left
unbought and one bought; then a downgrade whose buy erases the image with the higher version. At every boot `chip/PicobinReader.hpp`
predicts what the boot ROM did - which partition it booted, which table it loaded, whether a hash holds, what a buy
will erase - and the prediction is judged. Then partition table slot 1: a newer table there, the same with a broken
hash, an older one booted as a flash update of slot 1. RP2350_ONLY, a flash of at least 4 MiB, nothing wired. A tour
across thirteen boots that judges itself: `TBYB|DONE|ok=..|fail=..`.

## The board

A probe flashes the image to flash byte 0, where no partition table can be. The first boot therefore installs
picotool's default A/B table (`json/default-pt.json`, made with `picotool partition create`, embedded as words: A
sectors 2..512, B 513..1023 linked to A, hashed): it copies itself into B, then - one RAM routine with XIP off, since
it rewrites the sectors it is running from - writes the table into sector 0, erases A's first sector and reboots
through the boot ROM. From then on the boot ROM boots partitions. **The next flash over the probe rewrites sector 0:
the board is a plain image again**; the partitions' contents stay in flash and are ignored. Nothing else is needed - no
BOOTSEL, no USB, no picotool on the board.

## The tour

P is the partition the tour starts from (B), Q the other (A). The copies are this very image with their block loop
changed, the way `picotool seal --hash` changes a binary: the **upgrade** is sealed on the board by
`Picobin::sealOf()` - a second IMAGE_DEF appended right behind the image (TBYB, `VERSION 1.0`, a LOAD_MAP over the
copy, HASH_DEF and HASH_VALUE) and the first block's link pointed at it (the boot ROM launches the last IMAGE_DEF of the
loop); the **downgrade** is the plain image again (one IMAGE_DEF, no VERSION: 0.0) with TBYB set. Every flash update
reboot points the boot ROM's diagnostics at the A/B pair, and the boot after it judges what BOOT_DIAGNOSTIC says.

| boot | partition, boot type | what happens |
|---|---|---|
| 0 | plain flash image | install the table, copy to B |
| 1 | P, normal | `getPartitionTableInfo` = the slot search over flash; `loadPartitionTable(forced)`; an upgrade into Q whose hash is wrong by one bit: Picobin says `bad`, `chooseAb` says a flash update of Q comes back to P; `rebootFlashUpdate(Q)` |
| 2 | P, FLASH_UPDATE | the boot ROM refused Q; the correct upgrade into Q, its hash `ok`; `rebootFlashUpdate(Q)` |
| 3 | Q, FLASH_UPDATE, buy pending | no buy: `Bootrom::reboot()` |
| 4 | P, normal | an unbought TBYB image loses a normal boot whatever its version; `rebootFlashUpdate(Q)` |
| 5 | Q, FLASH_UPDATE, buy pending | `chooseAb`: the buy erases nothing; `explicitBuy()`: TBYB cleared in Q's flash, P left as it is |
| 6 | Q, normal | Q wins by its version, P still bootable; the downgrade into P; `rebootFlashUpdate(P)` |
| 7 | P, FLASH_UPDATE, buy pending | `chooseAb`: the buy erases Q; `explicitBuy()`: the boot ROM erases Q's first sector |
| 8 | P, normal | the only image left; a newer table (version 2.0, partition ids 10 and 11, same layout) into slot 1 (flash sector 1) |
| 9 | P, normal | the boot ROM loaded slot 1's table (ids 10, 11); slot 1's table again with its hash broken |
| 10 | P, normal | slot 0's table again (ids 0, 1); an older table (0.5) into slot 1; `rebootFlashUpdate(slot 1)` |
| 11 | P, FLASH_UPDATE | the flash update loaded slot 1's older table; **slot 0's table is still there** |
| 12 | P, normal | slot 0's table again (the greater version). DONE |

Every partitioned boot checks BOOT_INFO (partition, trial or not), the boot ROM's table against the one
`Picobin::walkFlash()` finds (the slot search: slot 0, slot 1 at 4 KiB, the slot a flash update named) word for word
and by its partition ids,
`flash_runtime_to_storage_addr(0x10000000)`, that `Picobin::chooseAb` over both partitions' IMAGE_DEFs (hashes
checked, the flash update the reboot named) picks the partition the boot ROM booted, and that `Picobin::predictBoot`
- the whole flash boot, with this chip's `bootRulesOfThisChip()` (its boot ROM revision, A2 on the Feather, and OTP) -
names it.

## What it shows

- **`Kvasir::Bootrom::rebootFlashUpdate(windowBase, diagnosticPartition)`** (`chip/rp_common/BootromReboot.hpp`):
  `reboot()` with REBOOT_TYPE_FLASH_UPDATE; `windowBase` the XIP address of the partition's first byte (the boot ROM
  takes `p0 - XIP_BASE` as the flash offset). Before it, a regular `reboot()` that returns sets the boot ROM's
  diagnostic partition from its p0 (only a regular reboot does): partition 0 here, the pair's A, or
  `Bootrom::DiagnosticPartition::slot0` for the slot 1 update. One reset all the same.
- **`BootInfo::diagnosticPartition`, `diagnosticA()` / `diagnosticB()`** and the `Bootrom::Diagnostic` bits
  (RP2350 datasheet 5.4.8.17): each boot after a flash update judges the half of the partition booted (IMAGE_LAUNCHED),
  of the other (not launched), and of the update's partition (a valid block loop and IMAGE_DEF; IMAGE_DEF_VERIFIED_OK
  exactly when it booted). The refused corrupt upgrade reads `A 0x082d` (searched, valid loop and IMAGE_DEF, considered,
  hash checked - not verified), the accepted one `0x586d` (verified, chosen, launched), the slot 1 update `slot 1
  0x0375` (a verified table, chosen). A regular reboot - `Bootrom::reboot()`, p0 0 - points the diagnostics at
  partition 0 too: the normal boots read the pair as well.
- **`Kvasir::Picobin::sealOf()`** (`chip/PicobinSeal.hpp`): the upgrade sealed on the board from the running image -
  the changed link word and the 22-word block behind it, no allocation - and the boot ROM launches it as a TBYB trial;
  the corrupt one is the same with one digest bit flipped (`Seal::digestAt`).
- **The hash engine is a type** (`Picobin::HashEngine`): `sealOf<Sha::Engine>()` and `walk<Sha::Engine>()` hash on the
  chip's SHA-256 block (`Kvasir::Sha256::Sha256<>`, `chip/rp_common/Sha256.hpp`, in the Startup list); without it they
  hash in software (`Picobin::Sha256`, constexpr). Boot 2 walks the sealed upgrade with both: the same IMAGE_DEF and
  verdict, sooner on the block. A `Walker` fed by hand gets its engine with every `feed()`.
- **An update does not hang on the block**: `sealOrSoftware<Sha::Engine>()` and `walkOrSoftware<Sha::Engine>()` go once
  more in software when the block has no digest, and call their last argument first (a log line). Boot 2 walks the
  upgrade while another engine holds the block: the same IMAGE_DEF and verdict. A hash that does not hold is the image's
  fault and is not tried twice.
- **A hook between the pieces**: `sealOf()` and `walk()` call their last argument after every 4 KiB at most - where a
  firmware feeds its watchdog. The SEAL line counts the calls.
- **`Picobin::Walker` without `hashImageDef`** (and `FlashWalker`'s `hashImageDefs`): boot 2 walks the sealed upgrade
  in Q both ways - the same IMAGE_DEF (place, version, TBYB), its hash `ok` against `unchecked`; hashed it reads the
  whole image, 50 924 bytes in 401 ms (sanitize, software SHA-256), without 1 424 bytes in 0.7 ms. What a firmware that
  reads its own partition table in a main-loop turn takes.
- **`Bootrom::explicitBuy()`** on real trials, from RAM inside an `XipGuard` (`chip/rp_common/BootInfo.hpp`): the ROM
  erases and programs the sector holding the TBYB flag in direct mode without taking the flash out of continuous read
  first. What it erases follows the boot ROM's source, not the datasheet's summary: the other partition only on a
  **version downgrade** (pico-bootrom varm_flash_boot.c, `version_downgrade_erase_flash_addr`) - steps 4 and 6.
- **`Bootrom::getPartitionTableInfo()` / `loadPartitionTable()`** need the SHA-256 block: the boot ROM hashes the
  table on it at every query. Kvasir holds unclaimed blocks in reset, and before the fix every query on this board
  answered `BOOTROM_ERROR_MODIFIED_DATA` (-15) with the right words in the buffer; the wrappers now release the block.
- **`Kvasir::Picobin`** (`chip/PicobinReader.hpp`): `partitionTable()` at compile time (`static_assert`s give A's and
  B's place) and at run time (`walkFlash()`: the slot search); `walk()` over the image's own partition; `Walker` over
  the other partition fed the boot ROM's reads, the hash over the load map included; `chooseAb()`; `Sha256`;
  `imageTypeTbyb`, `asBytes()`.
- **`Bootrom::bootInfo()` / `trialBoot()`** on real FLASH_UPDATE boots: boot type `0x04`, `tbyb_and_update 0x01`.

## Expected log

Feather RP2350, `199_tbyb_ab_update_sanitize` (2026-11-02, clang and gcc, `kvasir_bench.py ub` = 0). Each partitioned
boot logs the same BOOT / ROM_PT / CHOOSE block and its checks; shown in full for boot 1, then the lines that differ:

```
boot: test_examples(... 199_tbyb_ab_update_sanitize ...) reset cause: coreReset
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
TBYB|RULES|boot ROM A2|slot size 4096|hashed table false|rollback required false|single binary false|secure false
TBYB|STEP|install|image 45268 bytes
TBYB|CHECK|no partition table in flash|ok
TBYB|CHECK|Picobin::predictBoot: the plain flash image boots|ok
TBYB|CHECK|the image fits into A and B, and B lies clear of it|ok
TBYB|CHECK|the running image: chip/StartUp.hpp's IMAGE_DEF, bought, no VERSION|ok
TBYB|CHECK|B holds the image|ok
TBYB|INSTALL|partition table into sector 0, A's first sector erased, reboot
boot: ... reset cause: watchdogTimer
TBYB|STEP|1|P 1|Q 0
TBYB|BOOT|partition 1|boot type 0x00|tbyb_and_update 0x00|trial false
TBYB|CHECK|booted from the expected partition|ok
TBYB|CHECK|a normal boot, no trial|ok
TBYB|ROM_PT|rc 8|flags 0x00000011|count word 0x00000102|A 0xfc400002|B 0xfc7fe201
TBYB|CHECK|the boot ROM has a table of two partitions|ok
TBYB|CHECK|the table read from flash is the boot ROM's|ok
TBYB|CHECK|0x10000000 is the partition's first byte|ok
TBYB|CHECK|the slot search: slot 0's table, the one read above|ok
TBYB|CHOOSE|A found false verified false|B found true verified true|update -1|chosen 1|erase on buy -1
TBYB|CHECK|Picobin::chooseAb picks the partition the boot ROM booted|ok
TBYB|PREDICT|kind 2|partition 1|decided true
TBYB|CHECK|Picobin::predictBoot names the partition the boot ROM booted|ok
TBYB|CHECK|loadPartitionTable (forced) reloads it|ok
TBYB|IMAGE_DEF|P, running|found|offset 0x110|tbyb false|version 0.0
TBYB|CHECK|P's image: bought, no VERSION|ok
TBYB|IMAGE_DEF|Q, a corrupt upgrade|found|offset 0xb0d4|tbyb true|version 1.0
TBYB|CHECK|Q: the upgrade's hash does not hold|ok
TBYB|CHECK|chooseAb: a flash update of Q comes back to P|ok
TBYB|FLASH_UPDATE|partition 0 at 0x10002000
TBYB|STEP|2|P 1|Q 0
TBYB|BOOT|partition 1|boot type 0x04|tbyb_and_update 0x00|trial false
TBYB|CHOOSE|A found true verified false|B found true verified true|update 0|chosen 1|erase on buy -1
TBYB|IMAGE_DEF|Q, the upgrade|found|offset 0xb0d4|tbyb true|version 1.0
TBYB|CHECK|Q: the appended IMAGE_DEF wins its loop - TBYB, version 1.0, its hash holds|ok
TBYB|FLASH_UPDATE|partition 0 at 0x10002000
TBYB|STEP|3|P 1|Q 0
TBYB|BOOT|partition 0|boot type 0x04|tbyb_and_update 0x01|trial true
TBYB|CHOOSE|A found true verified true|B found true verified true|update 0|chosen 0|erase on buy -1
TBYB|CHECK|running the upgrade, TBYB|ok
TBYB|NO_BUY|a normal reboot without buying
TBYB|STEP|4|P 1|Q 0
TBYB|BOOT|partition 1|boot type 0x00|tbyb_and_update 0x00|trial false
TBYB|CHOOSE|A found true verified true|B found true verified true|update -1|chosen 1|erase on buy -1
TBYB|CHECK|back on P: the unbought upgrade lost, Q still carries TBYB|ok
TBYB|FLASH_UPDATE|partition 0 at 0x10002000
TBYB|STEP|5|P 1|Q 0
TBYB|BOOT|partition 0|boot type 0x04|tbyb_and_update 0x01|trial true
TBYB|CHOOSE|A found true verified true|B found true verified true|update 0|chosen 0|erase on buy -1
TBYB|CHECK|chooseAb: an upgrade, the buy erases nothing|ok
TBYB|BUY|explicit_buy 0
TBYB|CHECK|explicitBuy: 0|ok
TBYB|CHECK|the QMI reads in the image's mode after it|ok
TBYB|IMAGE_DEF|Q, bought|found|offset 0xb0d4|tbyb false|version 1.0
TBYB|CHECK|Q's TBYB bit is cleared in flash|ok
TBYB|CHECK|an upgrade: P's image is left as it is|ok
TBYB|STEP|6|P 1|Q 0
TBYB|BOOT|partition 0|boot type 0x00|tbyb_and_update 0x00|trial false
TBYB|CHOOSE|A found true verified true|B found true verified true|update -1|chosen 0|erase on buy -1
TBYB|CHECK|P is still bootable, yet Q wins by its version|ok
TBYB|IMAGE_DEF|P, the downgrade|found|offset 0x110|tbyb true|version 0.0
TBYB|CHECK|P: one IMAGE_DEF, TBYB, no VERSION|ok
TBYB|FLASH_UPDATE|partition 1 at 0x10201000
TBYB|STEP|7|P 1|Q 0
TBYB|BOOT|partition 1|boot type 0x04|tbyb_and_update 0x01|trial true
TBYB|CHOOSE|A found true verified true|B found true verified true|update 1|chosen 1|erase on buy 0
TBYB|CHECK|chooseAb: a downgrade, the buy erases Q|ok
TBYB|BUY|explicit_buy 0
TBYB|CHECK|P's TBYB bit is cleared in flash|ok
TBYB|CHECK|a downgrade: the boot ROM erased Q's first sector, no block there|ok
TBYB|STEP|8|P 1|Q 0
TBYB|BOOT|partition 1|boot type 0x00|tbyb_and_update 0x00|trial false
TBYB|CHOOSE|A found false verified false|B found true verified true|update -1|chosen 1|erase on buy -1
TBYB|DONE|ok=79|fail=0   (this run before the slot steps; 113 with them)
```

The slot steps, from the clang sanitize run (the per-boot checks as above, each with a SLOTS line):

```
TBYB|STEP|8|P 1|Q 0
TBYB|SLOTS|slot 1 searched true|chosen slot 0|reader ids 0 1|boot ROM ids 0 1
TBYB|CHECK|slot 1 holds a newer table: Picobin picks slot 1|ok
TBYB|STEP|9|P 1|Q 0
TBYB|SLOTS|slot 1 searched true|chosen slot 1|reader ids 10 11|boot ROM ids 10 11
TBYB|CHECK|the boot ROM loaded slot 1's table (ids 10, 11)|ok
TBYB|CHECK|slot 1's table with a bad hash: Picobin picks slot 0|ok
TBYB|STEP|10|P 1|Q 0
TBYB|SLOTS|slot 1 searched true|chosen slot 0|reader ids 0 1|boot ROM ids 0 1
TBYB|CHECK|the boot ROM loaded slot 0's table (ids 0, 1)|ok
TBYB|CHECK|slot 1's older table: slot 0 normally, slot 1 on its flash update|ok
TBYB|FLASH_UPDATE|slot 1 at 0x10001000
TBYB|STEP|11|P 1|Q 0
TBYB|SLOTS|slot 1 searched true|chosen slot 1|reader ids 10 11|boot ROM ids 10 11
TBYB|CHECK|the flash update of slot 1 loaded its older table|ok
TBYB|SLOT0|after the flash update of slot 1, slot 0's table kept true
TBYB|STEP|12|P 1|Q 0
TBYB|SLOTS|slot 1 searched true|chosen slot 0|reader ids 0 1|boot ROM ids 0 1
TBYB|DONE|ok=126|fail=0
```

Boot 11 against the datasheet: 5.1.16 says a PARTITION_TABLE chosen on a flash update boot erases the other slot's
first sector. On this board's boot ROM (A2, the RULES line) it does not - the A/B image choice that follows writes the same erase address
(`version_downgrade_erase_flash_addr`, varm_flash_boot.c) and clears it - so the next normal boot takes slot 0's
newer table again; the reader predicts both boots.

Also run, 2026-11-02: clang `release_log` and `debug`, gcc `sanitize` (before the slot steps) and `release_log`, all
`ok` with 0 failed (113, or 79 before the slot steps).

Since 2026-11-03 (`Picobin::sealOf()`, the diagnostics and the walk without the hash, clang sanitize,
`ok=149|fail=0`): the BOOT line carries the diagnostics, a SEAL line comes before each upgrade, boot 2 times the two
walks, and every boot after a flash update has four checks more (the SEAL and WALK lines as they were with both hashes
in software):

```
TBYB|STEP|install|image 47652 bytes
TBYB|STEP|1|P 1|Q 0
TBYB|BOOT|partition 1|boot type 0x00|tbyb_and_update 0x00|trial false|diagnostics 0: A 0x0001 B 0x506d
TBYB|SEAL|link at 0x11c|block at 0xba24, 22 words
TBYB|FLASH_UPDATE|partition 0 at 0x10002000
TBYB|STEP|2|P 1|Q 0
TBYB|BOOT|partition 1|boot type 0x04|tbyb_and_update 0x00|trial false|diagnostics 0: A 0x082d B 0x506d
TBYB|CHECK|BOOT_INFO: the diagnostics are the pair's (partition A)|ok
TBYB|CHECK|BOOT_DIAGNOSTIC: launched from the partition booted, not from the other|ok
TBYB|CHECK|BOOT_DIAGNOSTIC: the update's partition holds a valid block loop and IMAGE_DEF|ok
TBYB|CHECK|BOOT_DIAGNOSTIC: the refused update's IMAGE_DEF did not verify|ok
TBYB|SEAL|link at 0x11c|block at 0xba24, 22 words
TBYB|WALK|hashed 50924 bytes in 400855µs|without the hash 1424 bytes in 674µs
TBYB|CHECK|Walker without hashImageDef: the same IMAGE_DEF, its hash unchecked|ok
TBYB|CHECK|Walker without hashImageDef: the image itself is not read|ok
TBYB|STEP|3|P 1|Q 0
TBYB|BOOT|partition 0|boot type 0x04|tbyb_and_update 0x01|trial true|diagnostics 0: A 0x586d B 0x000d
TBYB|CHECK|BOOT_DIAGNOSTIC: the update's IMAGE_DEF verified|ok
TBYB|STEP|5|P 1|Q 0
TBYB|BOOT|partition 0|boot type 0x04|tbyb_and_update 0x01|trial true|diagnostics 0: A 0x586d B 0x000d
TBYB|STEP|7|P 1|Q 0
TBYB|BOOT|partition 1|boot type 0x04|tbyb_and_update 0x01|trial true|diagnostics 0: A 0x000d B 0x506d
TBYB|STEP|11|P 1|Q 0
TBYB|BOOT|partition 1|boot type 0x04|tbyb_and_update 0x00|trial false|diagnostics -2: A 0x0015 B 0x0375
TBYB|CHECK|BOOT_INFO: the diagnostics are the slots'|ok
TBYB|CHECK|BOOT_DIAGNOSTIC: slot 1 holds a table and was chosen|ok
TBYB|CHECK|BOOT_DIAGNOSTIC: slot 0 was not chosen|ok
TBYB|DONE|ok=149|fail=0
```

The appended block's offset is the image's length rounded to a word: it moves with the build (`0x9748` in the clang
sanitize image, `0xb0d4` in gcc's). Boot 2 is the boot ROM refusing a flash update: boot type `0x04`, yet partition
1 - the hash it checked is the one the reader called `bad`.

With the hashes on the SHA-256 block, not run on a board yet: the SEAL line ends in the hook's calls and the seal's time
and has two checks behind it, the WALK line has the walk's time on the block and in software and two checks more, so
`ok=155|fail=0` is expected:

```
TBYB|SEAL|link at 0x11c|block at <end>, 22 words|<n> pieces in <t>
TBYB|CHECK|sealOf: the hook runs after every 4 KiB|ok
TBYB|CHECK|sealOrSoftware: hashed on the SHA-256 block|ok
TBYB|WALK|hashed <bytes> bytes in <t>, in software in <t>|without the hash 1424 bytes in <t>
TBYB|CHECK|Walker on the SHA-256 block: the software walk's answer, sooner|ok
TBYB|CHECK|walkOrSoftware, the block held by another engine: the same, in software|ok
```

## Run it

```bash
python3 Kvasir_SDK/tools/kvasir_bench.py printer start test_examples/build 199_tbyb_ab_update_sanitize
python3 Kvasir_SDK/tools/kvasir_bench.py flash test_examples/build 199_tbyb_ab_update_sanitize
python3 Kvasir_SDK/tools/kvasir_bench.py wait-for test_examples/build 199_tbyb_ab_update_sanitize 'TBYB\|DONE' --timeout 200
```

Keep one printer for the tour (`printer start`): a printer that a single command starts and stops loses the earlier
boots' lines. The tour's place is in `.noInit`; a partitioned board whose RAM was lost (a power cycle) starts over at
step 1 from whichever partition it boots.
