# Driver and library examples: kvasir_devices, aglio, the Kvasir probe

## SPI and display drivers

- **196_spi_polled_transfer: the queued SPI master's polled path** (2026-11-02, step 149 LG2 Q5). Judge "polled or DMA"
  by WHERE the callback ran (`Kvasir::Core::exceptionNumber()`, core/Special.hpp), not "after submit() returned": in
  sanitize a 16-byte DMA transfer completes before a slow submit() returns (first version failed that check on both
  boards), and a short request behind a 16-byte one found the bus idle on P (a 256-byte transfer is surely still on the
  wire). F and P sanitize + release_log `POLL|DONE|ok=6|fail=0`, ub 0.
- **139_epaper_recovery: Ssd1680 recovers by itself, bare board** (2026-10-18, refactor plan 0.9): SSD1680 driver on
  `SpiDcsBus` (`SpiStream` until 2026-10-24) over `SpiStack` (4 MHz, no MISO), CS/DC/RES# on
  `spi_cs`/`spi_cs2`/`pwm_out`, BUSY an own policy (`ScriptedBusy::holdBusy`, zero-initialised so `poke` finds it -
  kvasir-bench). Config `busyTimeout 2000`, `retryAfter 3000` (lowerCamel, D4). Boot: two failures (3000 ms, then 6000
  ms: the pause doubles), `EPAPER|UP|failures=2`, CHECK lines for both spacings, `EPAPER|DONE|ok=2|fail=0`; `poke
  holdBusy 1` -> failure 3 at 3000 ms (started over), 4 at 6000 ms, `poke 0` -> up, `ok=4|fail=0`. F: sanitize with the
  poke round, 0 UB; release_log the boot part. P built only. Scripted-line technique: kvasir-debug.
- **220_ch390_net_hello: net's CH390 driver on the board's Ethernet-module pins** (2026-11-14/15, plans/ch390):
  `Ch390Raw<Clock, Ch390Spi, Pin::eth_cs, Ch390Cfg>` on its own `SPIQueued` (12.5 MHz, mode 3) over `Pin::eth_*` and
  `Board::ethSpiInstance` - a link driver beside the board's `HW::NetLink`, so it includes Net.hpp for
  `NetCfg`/`startNode`/`LinkWatcher`/`LinkLed`/`Dma` and names its own types (`Ch390Spi`, `Ch390Eth`; Net.hpp's `Eth`
  and `Spi` are the board's link and are NOT in its Startup list). **The Pico W boards have `eth_miso/cs/sck/mosi` =
  GP16/17/18/19 and `ethSpiInstance = 0` since 2026-11-15** (pinmaps/PicoRadio.hpp: a wired module beside the radio,
  no `eth_rst`; GP16 is also `button`) - dominic wired the module there, not on the SPI header the first version
  used. Builds on every tree (four variants warning-free in build_pico2w and build_pico). **Ran on the Pico 2 W
  (Base Black) 2026-11-15, sanitize**: id at 32 ms, link 100 full at 2.9 s, DHCP 10.42.0.130 on the lab net, ping
  20/20 at 56 and at 1472 bytes (1.2 / 3.4 ms), 3040 pings in volume all counted by the stack (it answers a third at
  2-4 ms spacing: the ICMP reply budget, not loss), no driver counter moved, `ub` 0. **Again with the final driver
  the same day** (after the three fixes of plans/ch390; the board's port is `ch390-lab` now): link at 1.6 s, DHCP
  10.45.0.130, ping 20/20 at both sizes, no counter moved, `ub` 0, no assertion in the log. uc_log refuses `cond ? "a" : "bb"` (a `char const*`) - the host shim of net's
  tests does not, so such a line shows only in a firmware build (kvasir-logging).
- **224_t1s_net_hello ran on the Pico 2 W + LAN8651 (Base Black) 2026-11-24** (plans/net_into_devices): sticks as
  PLCA 0/1 first (`wiznet_playground/scripts/t1s_lab.sh plca-ensure`), sanitize and release_log: `tc6: ready (revision
  2, 64 configuration transactions)`, link 1.0 s, DHCP 10.43.0.130 from the host at 1.1-4.1 s, ping 3/3 at 1.5 ms,
  mDNS `kvasir-example` answered, `ub` 0. Two bugs the README had not shown: `reset complete` twice per reset (Tc6Raw,
  kvasir-net drivers.md) and the counter walk naming the ACCOUNTING counters (`chunks`, `exchanges`) as four warnings
  every 10 s - a counter walk that means "all zero is healthy" takes the field form and skips
  `CounterField::accounting` (220's CH390 health has none).
- **27_net_udp_echo's group membership on the Pico 2 W, home WLAN, 2026-11-24**: on the wired host port behind the
  home router an IGMPv2 Report per join and a Leave (to 224.0.0.2) per leave, 30 s apart, mDNS / PTP groups
  re-reported every 60 s; MLD Report / Done never reach that port (the router forwards none of the board's MLD, its
  RS it does). A capture filter for MLD is `ip6[6] == 0` (Hop-by-Hop first): `icmp6` misses it. Echo to
  239.255.0.27 and ff12::27: 5/5 joined, 0/5 left; the first datagram of a burst counts as `refused` though its echo
  arrives (parked behind ARP/ND: Udp.hpp `SendResult`). The driver logs the SSID it joins at debug level
  (`cyw43: joining "..."`; the example's own line names none since 2026-12-22): keep that line out of anything written
  down.
  - **MLD on the PC's AP, the same day:** a scratch `build_pico2w` for `kvasir-bench` (then a build
    option; now `flash_wifi_settings` with a file that names it) (`configure.sh` picks no generator: Makefiles, so `cmake --build`), sanitize image, `dumpcap -i wlan0 -f
    'igmp or (ip6 and ip6[6] == 0)'`. Per join: IGMPv2 Report to 239.255.0.27 and MLDv1 Report (ICMPv6 131) to
    ff12::27 for ff12::27. Per leave: IGMPv2 Leave to 224.0.0.2 and MLDv1 Done (132) to ff02::2 for ff12::27.
    30 s apart, as the log says. Each frame is captured twice, 25 us apart: the PC's AP relaying it to the BSS,
    not a second send.
- **243_net_shared_arena on the Pico 2 + W5500, 2026-12-25** (sanitize, `ub` 0, no fault): beside six connections nobody
  reads the status port answered (6 of 40 blocks free) and a 1 MiB upload ran through; all blocks back when the silent
  port let go; 12 uploads of 1 MiB all complete. Traps: (1) the PC's `nc` on the silent port ends 60 s after the board's
  FIN, not with it - its window is shut, the FIN goes unnoticed, FIN-WAIT-2 runs out and the board resets; (2) one
  upload is as slow as four together (sanitize 5.2 Mbit/s, release_log 10): the board's time per segment at 18.75 MHz
  SPI, not a timer, though each acknowledgement came 33 ms after its segment - count the total over 1, 2, 4 uploads
  before blaming the delayed ACK; (3) the PC has no mDNS resolver: `nc` by the address in the log, the name checked with
  `wiznet_playground/scripts/mdns_query.py`.
- **79's module in kvasir_devices' tests** (2026-10-21, refactor step 130): `test/display/spi_dcs_bus_test.cpp`'s
  `PackConfig` (240 x 135 landscape, window 40 / 53, inverted) is 79's Pimoroni Pico Display Pack (PIM543), offsets
  from Pimoroni's driver; `test/i2c/panel_test.cpp`'s "AMOLED board" cases (QMI8658, AXP2101, PCF85063A, ES8311) are
  defender_display's Waveshare RP2350-Touch-AMOLED-1.75. The tests no longer name either (leak check).

## I2C bridges

- **171/172 the I2C bridge** (2026-10-19, refactor 5.20 / ORDER 73) on the i2c bench's TCA9548A channel 0: 171 GPIO
  bridges (unpowered BH1750, disconnected VEML6030) behind a `MuxGate` + a sensed one on `Pin::button` (HTU21D-F;
  `PLUG|SKIP` unless pressed); 172 switched + `ExclusiveGroup` (RV-8803, HTU21D-F), `BridgeFrontGate` (BH1750), a
  `PartBridge` on MCP23017 GPA0 (VEML6030); opens CH0 by hand before its Bus, closes it after. Pins
  `bridge_en`/`bridge_en2` (F D12/D13, P GPIO8/15, in Board.hpp's RequiredPins). F sanitize ok=15/15 each, ub 0. A
  bridge description in the Startup list claims its pin: the PinConfig must configure it (`makeOutput`), or "claims a
  hardware resource nothing ... provides: Io pin 0.12 - Ext".

## UNI/O EEPROM

- **140_eeprom_eui48: the 11AA02E48 UNI/O EEPROM's EUI-48** (2026-10-18, refactor plan 1.3d, D16): reuses
  `Pin::onewire` (no board edit; take a DS18B20 off) but wants a 2.2 k pull-up, not the 1-Wire 4.7 k: SCIO rise time
  TR <= 100 ns (DS Table 1-2 param 7), reasoning in README. The read masks interrupts (~7.2 ms) on `HW::TimerClock`'s
  delay; SysTick stays listed for the log stamps. No board has the part: F without it gives `48 Manchester
  violation(s)` x3 + `EUI48|NONE|attempts=3|read=7196µs` a second, sanitize ub 0, release_log `read=7170µs`. Run with a
  part owed (Q-1.3d-F).

## aglio

- **116_aglio_wire: aglio on the board** (2026-10-08): plain-struct protocol, every type kind aglio serializes (incl.
  `std::variant<Ack, Ack, ...>`, StaticVector/String/Map/Set), golden bytes, every truncation refused, `Packager` +
  `Kvasir::Crc::Calc` into a `StaticVector<std::byte, N>`, a damaged stream. `AGLIO|DONE|ok=31|fail=0` F in clang
  sanitize + release_log and gcc sanitize, 0 UB; P built only. First run found its own bug (bit flipped in the wrong
  package): print what a stream check consumed, not only ok/fail.
  2026-11-13 (aglio in constant evaluation): `cannedFrame`, a `constexpr StaticVector<std::byte, 32>` packed by the
  compiler with `Kvasir::Crc::Calc`, three `static_assert`s (length and marker, unpacks, a flipped bit refused) and
  `AGLIO|CONSTEXPR` (same 21 B as packed on the board). Pico 2 W: sanitize `ok=33|fail=0`, 0 UB; release_log 1630
  cycles per pack + unpack (1628 with the aglio before that day's changes), sanitize 7215 (7870). Built warning-free, four variants, in build_pico2, build_pico and build_pico2w.
- **116's stage-1 checks on the board** (2026-12-04): sanitize `ok=37|fail=0`, ub 0, the PREAMBLE schema 0x9894245cabf6b2f1 = the host's (gcc and clang; it moved from 0xc5672455bf1d9909 when aglio's shape hash stopped hashing char signedness). Run through the Kvasir probe, not Base Black (not on USB that day): kvasir_probe/notes/debuggers.md, last entry.
- **116 after aglio's second-user items** (2026-12-04 afternoon): schema 0x9894245cabf6b2f1 -> 0xffd38671c61e8f4c
  (SensorReport's `std::array<std::uint16_t, 4>` now hashes its count), equal to a host computation with gcc and clang;
  sanitize `ok=37|fail=0`, ub 0; the inbox now shows `release()`. Through the Kvasir probe again: the printer's flash
  got "the target kept the access waiting", the debuggers.md recovery (stop printer, OpenOCD RUN pulse, OpenOCD
  `program`, printer again) worked first time.
- **219_aglio_usb: aglio between the board and a PC over USB** (2026-11-13, dominic: "a test_examples binary that
  tests aglio on real hardware with all types it supports ... and a host tool that receives the bytes via usb"):
  `Wire.hpp` (25 cases, every type kind; the container family a template parameter - Kvasir static containers on the
  board, std:: on the host), `Device.hpp` (the board's end without the hardware), `main.cpp` (CDC-ACM glue, 25's
  ids), `host/main.cpp` = `aglio_usb_host`, built in `tests/` (build_host) with the ctest `aglio_usb_loopback`
  (the board's logic at the other end, 5 and 7 bytes at a time). The tool compares value AND frame bytes per case,
  answers with its own encoding (noise + a damaged copy in front of every fifth, the bool cases' bools as bytes 2 /
  0xFF / 0x80), the board judges the answer. Pico 2 W, sanitize and release_log: `AGLIOUSB|DONE|ok=25|fail=0`,
  `AGLIOUSB|HOST|PASS`, 0 UB. **Its first run found `std::chrono::hours` = `long` in libc++ (4 B on the board, 8 B
  on the PC)**: the run stopped at "durations" with 58 B the host could not read; aglio sends durations of a minute
  or longer as 32 bits since (plans/aglio_constexpr). Needs the board's USB connector on the PC (the Pico 2 W's is,
  `/dev/serial/by-id/usb-Kvasir_examples_219_aglio_usb_*`); `AGLIO_USE_MP_UNITS` is set per variant in
  CMakeLists.txt. `tests/units_test.cpp` named `HW::SeaLevelPressure` (renamed `seaLevelPressure` long ago): the
  host tree did not build before this, fixed.
- **219 wipes what it read** (2026-11-16, `Usb::wipeReceived()` on CdcAcm, added for it): after every chunk; Pico 2 W
  sanitize 11 wipes, 25 refused (a packet waiting), `ok=25`, `HOST|PASS`, 0 UB; the receive queue read zero past
  head/tail through the printer afterwards.
- **219 on aglio 0.3.7 (stage 3 of plans/kvasir_probe/AGLIO_ABSTRACTION.md, 2026-12-04, uncommitted)**: `Hello{aglio::Constant<"AGLI">, u64 shape}` (Hello frame 15 -> 21 B, a run 1416 -> 1422 B received),
  `Wire<C>::shape = shapeHashV<u16, Frame>` pinned as `wireShape 0x27c3ad283613ddbc` (board libc++/static family and
  host libstdc++/std family, gcc + clang, compile only with it); both ends on `aglio::Inbox::unpack`, the board's
  inbox = `Packager::maxFrameSize` (unpack's compile check), Hello/Summary sizes `Packager::packedSize`. The loopback
  ctest now also feeds an "AGLX" Hello and one of another shape (fails if either starts a run; mutant checked).
  .text release_log / sanitize: Pico 2 W 46476 -> 46420 / 73188 -> 73252, Pico 48064 -> 47908 / 75640 -> 75780.
  **Ran on the Pico 2 W the same day** (sanitize, twice): `ok=25`, `HOST|PASS`, 1422 B, START `shape
  0x27c3ad283613ddbc`, 0 UB. As the Pico 2 W is the kvasir_probe's target: OpenOCD `program ... verify reset exit`
  over the probe's CMSIS-DAP USB, a printer `--backend probe` from the target's `.printer_args` (no `--probe`).
- **223_i2c_ina238_or_228** (2026-11-16): `Chips::Ina238Or228` + the Timing's ADC_CONFIG knobs; no INA238/INA228 on the
  bench, so its run only shows it boots (the Pico 2 W's I2C0 header read SDA/SCL low there).

## Engine policies on a simulated bus

- **212_i2c_read_back** (2026-11-06, kvasir_devices read-back backport): 183's SimBus shape with three register models
  (PCA9557 and TMP1075 real descriptions, a toy part whose Init writes its power mode); the example resets two of them
  behind the engine's back. `READBACK|DONE|ok=8|fail=0|back after 170ms` on the Pico 2 W sanitize, ub 0; F and P built
  only (no probe). First run found its own bug: a 16-register model aliased the toy's 0x10 onto 0x00 (3 FAILs while
  the engine's log lines were right) - give a model room for every register a description names.

## Inputs

- **213_debounce: kvasir_devices' `Kvasir::Debounce`** (2026-11-07, jbc's UnBounce moved into the library): `Pin::button`
  polled every loop turn, press 5 ms / release 20 ms, every raw edge logged (8 per burst, a burst = edges < 100 ms
  apart) and each debounced edge with its time after the burst's first and last raw edge ("after the last" = settle +
  one loop turn); a `static_assert` runs a bouncing press on `HW::SystickClock`'s type. F and P all four variants
  warning-free, tidy clean (m0plus + m33); no `__aeabi_f*/d*` in P release. Not run on a board (owed: F + P, a bouncy
  tact switch). A ternary of two literals as a log argument does not compile (`formatter<const char *>`):
  `std::string_view{...}` (kvasir-logging log-lines.md).

## 1-Wire

- **215_onewire_checked_slots: OneWire's `slotTiming` masked vs checked + `SlotGate`** (2026-11-07, kvasir_devices
  feature of the same day; jbc's case): TIMER0 alarm 0 every 1 ms, 40 us handler, lateness on the TIMER; 10 s of
  MAX31820 conversions per phase, two bus types on `Pin::onewire` (the loop `acquire()`s the finished one). Pico 2 W
  sanitize, no sensor: A worst 62..63 us, B 1 us, 0 restarts, `ok=3|fail=0|no presence` (5 runs), ub 0; release_log
  64 / 0 us. Without the gate (trial edit) B: 10 restarts in 10 s (a read part 48 us). F and P built only, run with a
  sensor owed. **The Pico 2 W's GPIO9 without a sensor reads LOW at the presence sample** (`makeInput` clears the
  pad's pulls, nothing pulls the line up): the bus sees a presence pulse and reads all zeros - judge presence by Read
  ROM's family code 28h, not by the pulse. Max31820's `retryDelay = 5ms` keeps a pulled-up bus without a sensor (no pulse)
  busy enough for the masked numbers.

## The Kvasir probe and its libraries (2026-12-05)

The bench: the Pico 2 W on the debug wire of the Kvasir probe (kvasir_probe: Pico 2 + W5500, 10.42.0.137, its own log on
the `EDU` J-Link printer); a printer for any example through the probe: `scripts/probe_printer.sh start build_pico2w
<target> ../kvasir_probe/build/clang/uc_log_build/uc_log_printer --host 10.42.0.137` (or `--usb_probe any`), then
kvasir_bench as usual. Stop the 116 printer first (one printer per board); put 116 back at the end
(`plans/kvasir_probe/stall/evidence/restart_printer.sh` + `kvasir_bench flash`).

- **229_probe_line_numbers** (2026-12-05): `LINES|<n>` every 500 µs; host/bench.sh = flash, SIGKILL the printer + a
  new one on its log dir (the place file) AWAY s later, flash again, USB, TCP; host/check_lines.py: every line once per
  boot, a gap only where the printer's status log says the target dropped it. **At 2000 lines/s the first kill lost
  3639 lines, all counted** (the probe did not read for a killed printer); since the probe reads on into its place
  (plans/kvasir_probe/RTT_WHILE_AWAY.md): 0 lost away ~2.4 s, counted gaps from ~3 s on (README table). bench.sh
  takes the printer by absolute path (it starts it from the tree: a relative one "ended at once") and stops its own
  printer at its start and end (one left by a run before made step 1 fail). The printer does not say which transport
  it used: the probe's own log does (`usb: a client open=true ...`).
- **230_probe_profile** (2026-12-05): two `[[gnu::noinline]]` spins at 70 % / 20 % of a 10 ms frame, measured by the
  image (PROFILE|SHARE in permille); host/check_profile.py runs `kvasir_bench profile` and holds the "-- self" shares
  against it (-5 / +2 points). Through the probe: 68.8 / 20.1 % against 70.3 / 20.2, ~35 000 samples/s, ub 0. **A spin
  that looks at SysTickClock every 64 steps loses 15 points to `SystickClockBase<>::now()` in sanitize** (not inlined):
  every 1024 steps. Not run through a J-Link (no Base Black on USB, the EDU is the probe board's).
  **A wait done by the probe** (2026-12-24): `ProfileReport::count` goes up every 5 s, host/check_wait.py asks `peek ...
  --until changed` twice and holds the two moments against 5 s (its verdict: ctest `check_wait_self_test`). Not on a board yet.
- **231_usb_bulk_sessions** (2026-12-05): SimpleBulk framed + a mixin without an interface for vendor open / close /
  alive / done (0x41 to interface 0, open's wValue = the host's session number), newSession() at open, halt() after 1 s
  unheard; host tool `usb_sessions_host` (tests/, libusb-1.0 via pkg-config, not built without it; no ctest).
  2e8a:000a: the bench's uucp udev rule opens it. Pico 2 W sanitize: HOST|PASS, DONE ok=4, ub 0; **the mutant without
  newSession() fails step 3** ("Ping x/0 answered by Pong y/50"). The Pico 2 W's USB is on the host while it sits
  behind the probe.
- **232_swd_flash_writer** (2026-12-05): PioSwd (PIO1, DMA 2/3, GP0/1, GP2 RUN left an input) + Dap with a clock +
  MemAp + CortexM + Rp2350::FlashWriter: one sector of the other chip (0x101EF000) written, found held, read back,
  timed; `swdFlashResult` in RAM for a reader that cannot decode the log. Built for every tree. **Ran on the probe board
  itself** (build_pico2, sanitize): ok=8, open 26.6 ms, program 80.7 ms, held 6.5 ms, read back 6.3 ms, 3 DMA copies,
  ub 0; the Pico 2 W's sector then read through the probe = run 1's pattern. How the probe survived it: the probe's
  first 64 KiB read twice through the EDU printer, the example in and the saved bytes out by swapping that printer's
  `--hex_file` for one `flash` each, read back equal (kvasir_probe/notes/updates.md). Its log is not decoded there (the
  EDU printer has the probe's strings): the record was read with the printer's `read`.
- **234_i2s_codec_es8311** (2026-12-14): an ES8311 codec as I2S master, 24 kHz, muted and
  unmuted every 2 s. LRCK (GPIO11) is below BCLK (GPIO12), which `Pio::I2sOut` refuses, so the example has its own
  slave program with the two pins swapped. A `Kvasir::I2C::Device` in main needs its own `turn()`: the `MainLoop` hook
  turns the bus only. Built, not run: no such board on a probe.
- **247_i2c_ktd2026** (2026-12-29): `Chips::Ktd2026` colours with `Flash{period, on, rise, fall}`, a scene every 5 s. F and
  P build warning-free; **no board run** (no KTD2026 on a test_examples board), so the README's Expected log is from the
  code. The data sheet's prose gives other period steps than its Reg1 table; the driver follows the table.
