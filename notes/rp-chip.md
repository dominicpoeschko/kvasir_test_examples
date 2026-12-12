# RP chip-package examples: flash, XIP, boot ROM, DMA, PIO, UART, clocks

## Package additions for the examples (2026-09-06)

- Added to sibling repos for these examples (2026-09-06; committed there since - chip_rp_common 2026-09-09, `DmaCrc.hpp`
  2026-10-26; kvasir_devices' `SPIDeviceBase.hpp` gave way to the SPI engine 2026-09-28, its chips are in `SPI/chips/`):
  chip/rp_common `PioStateMachine.hpp` (+ jmpPin, inPullUp, pinsInitialHigh, outSticky, movStatus, rxLevel(), shared
  programs via program-tagged instruction resources in `PIO.hpp`), `PioIrq.hpp`, `Timer.hpp` (Alarm), `pwm.hpp`
  (Counter), `UART.hpp` (fifo, FifoLevel, rxInterrupts; `fifo` defaults to true since 2026-09-23, `fifo = false` for one
  interrupt a byte), `DmaCrc.hpp` (was `CRC.hpp`: Sniff presets, sniff<>), `DMA.hpp` (ChannelConfig, configure, trigger,
  controlWord, ControlBlock, startControlBlocks), `Trng.hpp`, `ClockOutput.hpp` (Clocks::Output, Resus,
  FrequencyCounter; Resus needs the SDK's `Startup::RamVectorTable` since 2026-09-14), `Sha256.hpp`, `Powman.hpp`
  (AonTimer, Alarm), `Xip.hpp`, `Qmi.hpp`, boot-ROM headers (`Rom.hpp`, `BootInfo.hpp`: get_partition_table_info,
  otp_access), `watchdog.hpp` (CTRL.TIME fix); `chip/linker/chip_ram_only.ld` + `kvasir_chip(RAM_ONLY_LINKER_FILE)`;
  Kvasir_SDK `cmake/util.cmake` (`RAM_ONLY`, `KVASIR_RAM_ONLY`); kvasir_devices `I2C/` engine + 43 chips (from
  i2c_testing; new Mma8451, Mpl3115a2, Ht16k33, Hd44780Pcf8574, Pa1010d + Nmea, Mcp9808::Limits), `SPIDeviceBase.hpp`,
  `SPI/{Bme280,Mpu9250,Max7219,NorFlash}.hpp`, `PushButton.hpp` (Type_SL); net `Iperf.hpp` + docs/test,
  `Cyw43PioSpi.hpp` (ProgramType).

## Flash, XIP and RAM images

- **102_flash_selfcheck's last check ("the uncached window leaves the XIP cache alone") holds only in clang sanitize**
  (2026-10-06): it compares the XIP access counter of a cached and an uncached pass, mostly the checker's own code
  fetches (335216 vs 335981 accesses for 3325 words in gcc's Pico sanitize image) - `ok=5|fail=1` in gcc debug, gcc
  Pico sanitize and clang release_log, both CRC passes right. Judge 102 by its CRC lines there; the check wants a
  measuring loop running from RAM.
- **111_ram_image_check = `RAM_ONLY` + `IMAGE_CRC`** (2026-10-06): a RAM image checks its read-only part where it runs,
  flips one bit of its own constant to show a corrupt pass; `RAMIMAGE|DONE|ok=15|fail=0` F under a printer (14 without
  a probe), `ok=13` P (no picobin block, no debugger bit on the M0+). RAM load: flash untouched. Traps: two linker
  symbols declared as functions never compare equal for the compiler (`start != end` folded to true; `asm("" :
  "+r"(address))` makes the address a run-time value); the probe's DHCSR.C_DEBUGEN is off between ~10 and ~90 ms after
  the printer started the image - the example waits until it has been on for 200 ms.
- **197_xip_serial_read: the boot ROM's 03h after a RAM image load becomes 0Bh** (2026-11-02, dominic's kv.diff in
  chip_rp_common XipControl.hpp; RAM_ONLY, RP2350_ONLY). Sets 03h itself (a probe-started RAM image inherits EBh),
  reads 1 KiB uncached at the slow and the full timing, then `apply()`. F clang sanitize 4/4 and gcc sanitize
  `XIPSERIAL|DONE|ok=6|fail=0`, ub 0; F's flash reads 03h clean at 75 MHz (the misread is board-dependent).
- **200_core1_lockout: core 0 erases/programs flash while core 1 runs from it** (2026-11-03, `Multicore::Core1Lockout`,
  kvasir-chip-rp). Core 1's loop and table in flash on purpose. Judge core 1's longest gap only after it made two
  more passes (`settle()`): read at once, 9 of 10 rounds showed a 5 µs gap. F and P, clang + gcc sanitize and release
  (`peek lockoutResult`): `LOCKOUT|DONE|ok=16|fail=0`, ub 0; 14, 84, 130 rerun unchanged. A `disarm()` counter-run
  wedges the F for good (every boot stops the QMI at its first erase): rescue by the boot ROM's one-shot BOOTSEL
  (kvasir-chip-rp).

- **210_hot_funcs: `[[KVASIR_HOT_FUNC]]` in an image built with `HOT_FUNCS ram`** (2026-11-05; RP2350_ONLY,
  `add_example(... HOT_FUNCS ram)`). Run on the Pico 2 + W5500 board (EDU, build_pico2), sanitize and release_log:
  `HOT|DONE|ok=8|fail=0`, UB 0. Cold, after 32 KiB of `.rodata` were read through the cached window, 128 unrolled CRC
  steps (~1.5 KiB) cost 594 cycles from SRAM and 7662 from flash (185 misses); warm, 594 against 969. Two traps on the
  way: identical bodies would be folded by `--icf=all` (the twin uses another polynomial), and in the sanitize image
  libc++'s hardened `std::array::operator[]` is an out-of-line call into flash: 96 XIP accesses from the "RAM"
  function until the input became a plain pointer.

## Boot ROM: BOOT_INFO, boot locks, TBYB

- **134_boot_info: flash data past the QMI translation, BOOT_INFO, explicit_buy** (2026-10-15, rp2350_kvasir
  TBYB/partition backport): `Flash::untranslated()` vs XIP, `Region::outsideImage()` in flash bytes (RP2350: through
  `flash_runtime_to_storage_addr`, which answers in the XIP space), `Bootrom::bootInfo()` / `trialBoot()`,
  `explicitBuy()` on a non-trial image (0, flash untouched). `BOOTINFO|DONE|ok=10|fail=0` F, sanitize, 0 UB; 107's tour
  after it 65/0. P built only (ok=5 expected). A real TBYB trial needs a partitioned board.
- **198_boot_locks / 199_tbyb_ab_update: boot locks, load_partition_table, real TBYB trials** (2026-11-02, dominic's
  kv2.diff; RP2350_ONLY). 198: lock checking turned on by hand (lock 7), raw ROM calls -19, wrappers ok, QMI mode
  unchanged around loadPartitionTable/explicitBuy, the reader over own flash: F sanitize `ok=19|fail=0`, ub 0. 199
  partitions the board ITSELF (no BOOTSEL/USB needed: copy to B, picotool's A/B table into sector 0 from a RAM routine)
  and tours corrupt-hash upgrade (refused by the ROM)/upgrade/unbought trial/buy/downgrade/buy over nine boots, the
  reader's slot search, hash and `chooseAb` judged against the ROM each boot, then slot-1 tables (boots 9-12): F
  `TBYB|DONE|ok=113|fail=0` in clang sanitize/release_log/debug and gcc release_log, ub 0; since the same night
  `Picobin::predictBoot` with `bootRulesOfThisChip()` (A2 ROM) judged too: ok=126, 198 ok=21. `release` read back
  through `peek` since the printer's no-RTT session (2026-11-03): 198 `bootLocksResult` ok=21, 199 `tour` step 13
  ok=126. P: 134 ok=6. **It
  leaves the Feather partitioned** until the next probe flash (which rewrites sector 0: plain again). Keep one
  `printer start` printer for the tour. Found the SHA-256-in-reset (-15) and the XIP-mode bugs (kvasir-chip-rp).
- **199 seals with `Picobin::sealOf()` and judges BOOT_DIAGNOSTIC** (2026-11-03, the aps reboot handover): every
  flash update reboot is `rebootFlashUpdate(window, 0)` (diagnostics at the pair's A), the slot one
  `DiagnosticPartition::slot0`; boot 2 times the upgrade's walk with and without `hashImageDef` (50 924 B / 401 ms vs
  1 424 B / 0.7 ms sanitize). F sanitize `ok=149|fail=0`, 0 UB. A2 diagnostics as the boot ROM source says: refused
  update A `0x082d`, accepted `0x586d`, slot 1 update `0x0375`; `Bootrom::reboot()` (p0 0) points them at partition 0
  too. The README's "boot 11" note said "A4 boot ROM": the Feather's is A2 (corrected).
- **221_otp_flash_chip, 222_chain_image** (2026-11-16, the loader handover's chip headers): 221 `Flash::Chip` on
  the ninth sector from the end + `Otp` reads and a soft lock on page 16 (no OTP write), Pico 2 W `OTPCHIP|DONE|ok=17|fail=0`.
  222 chains itself through `Bootrom::chainImageOrReboot` (CHAINED 0x80 in the chained run, gone after a reboot),
  `CHAIN|DONE|ok=6|fail=0`; its chained run waits for the printer, or its log passes unread. Both sanitize, ub 0; gcc
  tree builds them.

## DMA and the CRC sniffer

- **95_crc_engine and the DMA sniffer:**
  - Since 2026-10-05 a `SnifferCalc` claims its DMA channel (chip_rp_common `DmaCrc.hpp`, was `CRC.hpp`, `using Claims
    = Kvasir::DMA::Claims<DMA, channel>`): listed, Startup refuses a second claimer and a DmaBase in no list; unlisted,
    nothing checked. **One entry per channel**: each preset is its own type, two listed on one channel = double claim
    (95 lists `SnifferChannel`, a `DmaCrc::Sniffer`, for all since 2026-10-21). Costs no code: 95's
    `.text/.rodata/.data` byte-identical with/without (release, release_log, sanitize; RP2350 and RP2040), no board
    run needed. Must-fail tests `chip_rp_common/tests/firmware_bad/sniffer_claim_{ok,twice,unlisted_dma}.cpp` (removed
    2026-10-07).
  - The sniffer itself is a resource since 2026-10-21 (step 134b, `DmaCrc::SnifferUse`): a listed `SnifferCalc` /
    `DmaCrc::Sniffer` provides it "per call" (any number agree), an `RpStream` (via its listed `Checker`) "held" -
    beside any other user: "provided by two peripherals ... DMA CRC sniffer" (`EXAMPLE95_SNIFFER_CONFLICT`). Two
    per-call users preempting each other (ISR beside thread) - one SNIFF_CTRL/SNIFF_DATA per controller (RP2350
    datasheet Table 1287) - are a DCHECK since 2026-10-21 (step 134c, chip_rp_common DmaCrcHold.hpp).
  - Break-even since 2026-10-21 (refactor 134b): `CRCBE|...` lines, software at tables 0/16/256 vs
    `SnifferCalc::calc` and word transfers, 1..4096 B, RAM and flash, DWT_CYCCNT / SysTick cycles, median of 3; ok=90
    both boards, ub 0. Numbers: README, plans/refactor_analysis/goal_audit/steps/134b_measure.md.
  - Failure paths since 2026-10-21 (step 134c): `CRC|FAIL|bus error` (engine over 8 bytes of SIO, unreadable by DMA),
    `CRC|FAIL|stuck channel` (ch1 paced by DMA timer 0 writes 0 into ch0's AL1_CTRL mid-transfer: BUSY stays up, the
    bounded wait gives up), `CRC|CHAIN` (Crc32Chain, fs's policy shape); DmaConfig has two channels; ok=112 F, ub 0
    (P owed: the EDU's Pico did not connect that evening). First run panicked in the new DCHECK - the example's own
    engine was alive around a `sniff()`: keep an engine's scope tight. Since 2026-10-22 (step 132e) `CRC|SINK` reads
    the static sniff sink after a byte sniff (low byte '9'): ok=113 F and P, ub 0.
- **218_dma_addresses** (2026-11-12): `Dma::start` with a pointer and with a register's address (`Kvasir::BusAddress`):
  a block inside two buffers, SYSINFO.CHIP_ID read 8 times, a fill from `&word`. `DEVICE_DONE DMAADDR`; Pico 2 W
  sanitize `DMAADDR|DONE|ok=6|fail=0`, ub 0 (CHIP_ID 0x20004927); built in `build_pico` too, not run there. One
  printer for the whole run (`printer start` first): `flash`, `wait-for` and `log` each start and stop their own
  otherwise, and the log of the boot is gone with the first one.

## PIO and PWM

- **138_pio_dma_all_instances and 05_pwm_fade's second PWM** (2026-10-18, refactor plan 0.4; 138 RP2350_ONLY). 138:
  SM0 of PIO0/1/2 runs `pull; mov isr, osr; push`, no pins, TX/RX DMA paced by `txDmaTrigger` / `rxDmaTrigger`, 256
  words a round, `PIODMA|CHECK|pioN loopback|256/256 words in 21µs|dreq tx 8n rx 8n+4|ok` x3 and
  `PIODMA|DONE|ok=..|failed=..` each second; a FAIL (mismatch or 10 ms timeout) aborts both channels, clears the FIFOs,
  restarts the machine. F: sanitize 120/120, release_log 99/99, 0 UB. With PIO2's channels on PIO1's DREQs (old
  mapping, scratch copy) every round failed `tx 252 rx 256 words left` (kvasir-chip-rp). 05: `Tone`, a `frequency` +
  `minTop` PWM on `pwm_out`, logs the chosen TOP (F 1199 at 20/16, P 1249 at 16/16 - 999 at 20/16 with minTop ignored,
  as before the fix) and `isValidFrequency(130 kHz)` false after the driver's `cant reach min top` warning; both boards
  sanitize, 0 UB. 05 got the boot report then.
- **184_pio_qspi / 185_pio_audio: defender_display's PIO drivers on bare boards** (2026-10-21, step 133b): GPIO10..15
  on both (F D10..D13 + two HSTX-only pins; nothing wired there on the bench, P has no 13-14 PWM jumper). 184: PioQspi
  sampled per SCK edge by PIO1, the read answered by a PIO0 responder; ok=12 a round, F 26 / P 25 rounds 0 fail. 185:
  ClockOut + I2sOut master + slave on PIO0, BCLK sampler and MCLK/LRCK counters on PIO1; ok=11 a round, F 13 / P 18
  rounds 0 fail. Each found a driver bug (READMEs; kvasir-chip-rp). All sanitize, ub 0. Review (a) that evening: 184 +2
  checks (D1..D3 pull-ups set in main make the read's lane release visible; a 64-byte read timed against
  readBaudRate) = ok=14 a round; 185 +1 (slave sends no frame while the master is stopped) and its underrun check on
  FDEBUG.TXSTALL (`underrunCount()` cannot rise with a Fill installed) = ok=12; F 82 / 10 rounds 0 fail, ub 0; P runs
  owed.
- **208_w5500_pio_spi_probe: a PIO SPI master reads the W5500 at 75 MHz** (2026-11-05; `pico2_w5500` only, a
  `CMakeLists.txt` block of its own). The PL022 failed at 50 MHz on this board, so the wired link runs at 41.67. The
  probe is three loops: two at 3 cycles a bit, one at 2 (the program's wrap); each samples MISO at a different cycle,
  with the synchroniser on and bypassed (MISO's INPUT_SYNC_BYPASS bit switched at run time). 16-byte frames, all four
  FIFO words pushed first, so nothing stalls. Every variant at 25, 37.5, 50 and 75 MHz read VERSIONR 200/200 and a
  264-byte pattern 0/2640 wrong, and writes at 50 MHz were byte-exact. Sanitize, two rounds alike, 0 UB, all four
  variants warning-free. The bit offsets put MISO's transition ~14-18 ns after the falling edge as the PIO sees it.
- **209_pio_spi_queued: chip_rp_common `PioSpiQueued`, the W5500 on a PIO SPI master** (2026-11-05; `pico2_w5500`
  only, next to 208). The PL022 `SPIQueued`'s front and QueueCore over a PIO hardware half with two DMA channels. Mode 3,
  clk_sys / 4, MISO sampled during the next bit (5 or 6 cycles after its falling edge, chosen from the config's
  measured round trip; 5 at 150 MHz). F/P: no. Board, sanitize, 0 UB: VERSIONR polled, a 264-byte pattern by DMA both
  ways and back in 4-byte polled requests, 0 overruns, two rounds alike; all four variants warning-free, tidy clean.
  The first version failed every frame: an explicit `pull` after `mov osr, null` is a no-op with autopull on
  (kvasir-chip-rp pio.md). At 250 MHz its 3-frame-preload polled path stalled (the CPU fed frame 4 too late): it now
  loads every machine frame whole, at most four bytes.

## UART

- **106_uart_dma_stream and 77_uart_gps run on `UartStream`** (chip_rp_common UARTStream.hpp, 2026-10-04): 106 judges
  itself (`UARTSTREAM|DONE`, F 10/0), 77 reads the DMA ring in place. Both need the GPIO0->GPIO1 jumper to receive:
  **the bench's Pico has none** (33_uart_fifo receives nothing there either) - their RX checks fail on it.
- **117_uart_detach: `startDetached` / `setAttached`** (2026-10-08, chip_rp_common UART.hpp, aps handover): reads
  FUNCSEL and the pad back. `DETACH|DONE|ok=14|fail=0` F (jumper GPIO0-GPIO1). First run: `transferInProgress()` still
  true right after a detach - the PL011 TX FIFO has no flush, its 32 bytes shifted out after the DMA stopped (measured
  2854 of 2865 µs). Fixed that day: a detach with the transmitter busy resets the UART block (RESETS) and reconfigures
  it - idle 2 µs after. `-DEXAMPLE117_TX_ONLY`: static_assert for a transmit-only UART starting detached.
- **117 gained the break count** (2026-11-16, `Uart::rxBreaks()`): UARTLCR_H.BRK for four frames over the loopback;
  expects `rxBreaks +1`, one empty optional. Pico 2 W (no jumper): `ok=11|fail=5`, the five loopback checks; the
  jumpered run is owed.
- **226_otp_sbpi_burn is dry as built** (2026-11-23, dominic): `constexpr bool burn = false` - it reads row 0xf00
  (page 60, the last user page: 61 holds the access keys, 62-63 the locks; it first pointed at 0xf40, page 61 - moved
  the same day), judges PAGE60_LOCK1's LOCK_S (majority of three copies) and SW_LOCK60, logs the word; `burn = true`
  burns the row's lowest unset bit for good. Pico 2 W dry, sanitize: `ok=3|failed=0`, ub 0; its image holds no SBPI
  register address and no ROM DAP/PMC table (nothing in it can burn). The burn itself is proven on chips elsewhere only.

## Clocks, chip identity and SRAM banks

- **191_xosc_startup: when the crystal counts as started** (2026-10-28, dominic's kv.diff in chip_rp_common):
  `Clocks::XoscStartupConfig` names a stricter `XoscMeasured` (2 ms delay, 8 counts within 1/512); every boot checks
  STARTUP.DELAY (94), `initResult` ok, clk_sys/clk_xosc via FC0, `crystalStarted()` with clk_ref on the crystal. Judge
  with `kvasir_bench.py reset --line` (cold crystal); a plain reset keeps the crystal running. F sanitize: flash + 10
  RUN-pin boots `XOSC|DONE|ok=6|fail=0`, ub 0. P built only (its probe EDU held the AMOLED).
- **147_chip_identity: the chip comes from the package** (2026-10-18, refactor plan 3.13): no board header defines
  `Chip::part` (one that does is a redefinition error); `CMakeLists.txt` sets chip_rp2350's `KVASIR_RP2350_MPU` per
  board (FORCE). That day, sanitize, ub 0: F `ok=7` (PACKAGE_SEL 1 = QFN60, CHIP_ID revision 0x2 part 0x0004
  manufacturer 0x493), P `ok=6` (revision 0x2 part 0x0002 manufacturer 0x927 - the RP2040's field is 11:0, stop bit
  included). `rp2350b` builds it, not run (no board). Since 2026-10-21 (refactor 126, CD9) one name,
  `Kvasir::Chip::Part`/`part` (`PinConfig::ChipVariant`/`CurrentChip` gone): second-name check dropped, ok=6 / ok=5
  (not run yet).
- **192_scratch_bank_contention: SRAM4/SRAM5 vs the striped banks, with BUSCTRL's counters** (2026-10-31,
  plans/modm_ideas 01 step 0; RP2040_ONLY, `SCRATCH_BANKS`). P release_log: core 1's kernel in SRAM4 0 contested of
  1 024 000 accesses, +2.4 % against a memset on core 0, +0.35 % with a DMA copy too, equal idle; a handler in SRAM5
  enters no more evenly than a cache-hot flash one. Sanitize 0 UB. BUSCTRL needs a `powerClockEnable` entry
  (FirstInitStep holds it in reset); counters clear with `Register::reset(field)`. Traps: **sanitize shows ~255 000
  contested SRAM2 accesses in every case** (core 1's stack spills; release_log ~30) - read contention from release_log;
  **the first interval after arming an alarm from thread mode is short** (~200-1100 cycles) - leave it out of a jitter
  figure. The LSP's "no member sram0_contested" / "SecondaryCore needs a multicore build" on a new example = the
  editor's stale compile database, not the build.
- **204_clock_tree_checks / 205_clock_checks_off: the crystal check's record, flash writes held to the clock**
  (2026-11-04, the aps handover kvasir-clock-tree.patch, reviewed). 204: RAM_ONLY, RP2350_ONLY, `DEVICE_DONE CLKTREE`;
  205: both chips, `DEVICE_DONE CLKOFF`. Run on the Pico 2 + W5500 (`JLINK_PROBE=EDU`, `build_pico2`; an RP2350 **A2**:
  ROSC DIV 8, no randomisation at boot), clang sanitize, ub 0: 204 3x `ok=30`; 205 flash + 5 RUN-pin boots `ok=9`; 191
  (record line added) flash + 10 RUN-pin boots `ok=7`; regression 186 `ok=20` (the degraded notes carry the record),
  43 `ok=7`, 15 three boots, 107 `boots=33 ok=67`. gcc trees build them warning-free. Techniques: a RAM image can run
  clk_sys on clk_ref (CLK_SYS_CTRL.SRC, glitchless) with the full flash timing and read data only - RXDELAY 3 CLKDIV 2
  at 12 MHz reads every word one SCK late (`0x0f66177b` as `0xf56076b1`: one bit per quad lane); the decryption
  stage's ROSC is set up at run time (nothing runs from the ROSC then) and the init rerun masked: CLK_REF_DIV 20,
  clk_ref ~7.2 MHz, 4 counts; put the ROSC's registers back afterwards (a non-reset CTRL makes the next boot ROM skip
  its own ROSC set-up). The RP2040 runs are owed.
- **206_flash_op_record: the flash operation a reset caught, and each one's masked time** (2026-11-04, the aps flash-op
  handover, reworked: `Flash::opInFlightAtBoot()` / `opTimes()`, the boot report's line, `explicitBuy` recorded). Tour
  of three boots: watchdog `LOAD` from the measured page time bites a third into a 15-page program under `IrqGuard`;
  the next boot names it. Pico 2 W (Base Black, A2) clang sanitize `FLASHOP|DONE|ok=9|fail=0`, ub 0; 199 rerun there
  `TBYB|DONE|ok=149` (no spurious record on its reboots), 204 `ok=30`. That board's flash erased a blank sector in
  1.4 ms, a written one in 33.6 ms. EDU went to another session's wiznet printer mid-run: switch boards, never stop
  a printer you did not start.
- **211_flash_busy_boot: a bite in a sector erase boots again, not BOOTSEL** (2026-11-05, the rp2350_kvasir handover's FlashBusyBoot, reworked: REASON carried across the routine's own reset, `Flash::BusyBoot::atBoot()` + boot line, no `gnu::used`). Erase of a written sector 34.7 ms, bite at 11.6 ms: the vector routine read the status 1322 times (gcc-llvm: 1229 of 35.4 ms), then reset; the next boot `watchdogTimer` (carried, `reasonCarried`). Also `explicitBuy` with the watchdog on (still on after), the image's own `footprint()` [0x110, 0x124) and no signer. Pico 2 W (Base Black, A2) clang + gcc-llvm sanitize `BUSYBOOT|DONE|ok=12|fail=0`, ub 0; 206 rerun `ok=9` (its bite in a program now goes through the routine too: 2 reads, status 0x02 - and its watchdog check needs the carry), 199 `TBYB|DONE|ok=149` (real buys under the guard). The board was another session's, lent until 21:30: ask before taking one that has a printer. Negative control (scratch tree, guard never arms): booted 3/3 after the bite, `ok=9|fail=3` - this board's ROM outlasts the erase with its 16-mode search (README).
- **211 + the POWMAN step** (2026-11-06): FlashBusyBoot's `entry()` takes SYSCFG out of reset before its reset's
  AUXCTRL bit 0 and records whether POWMAN read on the LPOSC (check 13). Pico 2 W (Base Black) clang + gcc-llvm
  sanitize `ok=13|fail=0` (1452 / 1325 status reads, `powman on lposc true`), ub 0; 206 `ok=9`. Negative control
  (release taken out, swapped header for one build of build_pico2w): `ok=12|fail=1` - the write is lost while SYSCFG
  is held (kvasir-chip-rp watchdog-reset-cause.md). Routine 380 -> 428 B on clang release.
- **204 + 191: the worst step split at the settled run, the checks on a caller's count** (2026-11-10, the aps
  loop/crystal handover, reworked: the counting in chip_rp_common `CrystalCounts.hpp`, host-tested). 204 `ok=38`
  (split judged for the boot's and the rerun's record; `xipTimingTrustedAt()` / `onVerifiedFullClockAt()` on the
  count, on 0, on half; FC0_RESULT unchanged across them, ~1 us vs 504 us for the two counting ones; on the crystal
  `xipTimingTrustedAt(fullKhz)` true - as old as its count). 191 `ok=8` on the flash boot + 10 RUN-pin boots. Pico 2 W
  (Base Black, A2) clang sanitize, ub 0. Every check settled in the minimum counts, 0 discarded: the part before the
  run is the host test's. `kvasir_bench.py log` prints only its last lines; the .rttlog has the whole run.

## GPIO pins

- **216_pin_level_once** (2026-11-07): the RP pin-order guard (`Register::SharedState`, chip_rp_common
  RegisterAlias.hpp) on `pio_out0..3` (GPIO10..13); every check reads GPIO_OUT, GPIO_OE, GPIO_IN and the pin's INTR
  edge latches (cleared by the boot's block reset, by `Edges<Pin>::clear()` before each run-time case). Must-fail
  ctests `216_pin_level_once_refused_1..3`. Pico 2 W (A2) sanitize `ok=11|fail=0` on three boots, ub 0; build and
  build_pico warning-free, not run on an RP2040.
  - The control that makes "no edge" mean something: `apply(makeOutput(p)); apply(set(p))` on a pulled-up input dips
    low between the two calls, and the latch saw it every time (`fell 1`).
  - The first version's pulled-down case proved nothing: RP2350-E9 (A2) kept the pin high after `inputPD`. Drive the
    pin low before making it a pulled-down input (kvasir-chip-rp peripherals.md "GPIO (SIO)").
  - High's `rose` at boot is 1 after another image and 0 after a run of this one (the pin stays high throughout,
    which fits the RP2350 pad isolation latches): judge "never fell", not "rose".
