# Kvasir on the RP2350: examples

Sixty-odd small, self-contained programs for the **Adafruit Feather RP2350 with HSTX**
(and, with one CMake option, a Pico 2 with a W5500, or a Pico 2 W), each showing one part of
the [Kvasir SDK](https://github.com/kvasir-io/Kvasir_SDK) and the libraries around it: a pin,
a peripheral driver, a clock, the second core, the SDK's containers, the `gfx` drawing library
on an OLED, kvasir_devices' drivers and its I2C / SPI device engines, and the `net` TCP/IP
stack over Ethernet or WiFi. They are the Kvasir counterpart of the `pico-examples` tree,
built with the same CMake setup as the
[rp2350_template](https://github.com/kvasir-io/rp2350_template) and the `i2c_testing` repo.
`doc/pico-examples-gap-analysis.md` maps pico-examples onto this tree and says what was
left out and why. The numbering follows that plan, so it has gaps.

Every example is one `main.cpp` under `examples/<name>/`, one executable in the SDK's four
build variants, and one `README.md` next to it saying what it does, how to wire it and what
the log shows.

### The basics

| # | Example | Shows | Hardware beyond the board |
|---|---|---|---|
| 01 | [blink](examples/01_blink) | pin config, Startup list, `apply(toggle(pin))`, a non-blocking loop on `Clock::now()` | none |
| 02 | [hello_log](examples/02_hello_log) | `UC_LOG_*` levels and formatting, git version, reset cause, a rate-limited log | none |
| 03 | [gpio_input](examples/03_gpio_input) | an input with pull-up, `apply(read(pin))`, debouncing | button to GND |
| 04 | [gpio_irq](examples/04_gpio_irq) | `Kvasir::Io::GpioPinEdges`: edge interrupts on the shared vector, ISR to loop through `std::atomic` | button to GND |
| 05 | [pwm_fade](examples/05_pwm_fade) | `Kvasir::PWM::PWM`: frequency and top in the config, `setDuty()`; a second PWM by frequency + `minTop`, the chosen TOP and a run-time refusal | none |
| 06 | [adc](examples/06_adc) | `Kvasir::ADC::ADCBase`: one-shot conversions, the temperature sensor | optional voltage on A0 |
| 07 | [uart_echo](examples/07_uart_echo) | `Kvasir::UART::UartBehavior`: ISR receive queue, DMA transmit | USB-serial on TX/RX |
| 08 | [i2c_scan](examples/08_i2c_scan) | `Kvasir::I2C::I2CBehaviorQueued`: requests, callbacks, `turn()` | any I2C device |
| 233 | [i2c_internal_pullup](examples/233_i2c_internal_pullup) | the RP2350's internal pull-ups on SDA / SCL: `PUE` after the driver's pin setup, and again after a bus recovery | - (any I2C device) |
| 234 | [i2s_codec_es8311](examples/234_i2s_codec_es8311) | a tone out of an ES8311 codec: MCLK from `Clocks::Output`, registers over I2C, samples from a PIO machine and DMA; volume and mute | ES8311 codec |
| 09 | [spi_loopback](examples/09_spi_loopback) | `Kvasir::SPI::SPIQueued`: a raw full-duplex request | jumper MOSI to MISO |
| 10 | [timer_clock](examples/10_timer_clock) | `TimerClockBase` (TIMER0) next to SysTick, `std::chrono` on a microcontroller | none |
| 11 | [watchdog](examples/11_watchdog) | `Kvasir::Watchdog`: feed, stall, reset cause | none |
| 89 | [watchdog_check](examples/89_watchdog_check) | the watchdog tested across its own resets: timeouts measured to the microsecond (scratch registers), REASON / reset cause after a timeout, a trigger and a boot ROM reboot, pause on debug | none |
| 12 | [dma_memcpy](examples/12_dma_memcpy) | `Kvasir::DMA::DmaBase`: a memory-to-memory transfer with a completion callback | none |
| 13 | [ws2812_neopixel](examples/13_ws2812_neopixel) | `Kvasir::Pio::WS2812`: a PIO program assembled at build time, fed by DMA | none |
| 14 | [multicore](examples/14_multicore) | `SecondaryCore`, `TaskQueue`, doorbells, logging from both cores | none |
| 15 | [flash_eeprom](examples/15_flash_eeprom) | `Kvasir::Flash::CellStore` for settings, `eraseAndWrite` for a raw record (CRC by the DMA sniffer) | none |
| 16 | [utilities](examples/16_utilities) | `StaticVector`, `StaticString`, `StaticFunction`, `Atomic::Queue`, `RateLimiter`, `Core::IrqGuard` | none |

### A display, devices, and what the chip layer gained for these

| # | Example | Shows | Hardware beyond the board |
|---|---|---|---|
| 17 | [oled_hello](examples/17_oled_hello) | the SSD1306 description + `gfx::MonoFrame`: text and shapes, a compile-time checked literal | 128 x 32 SSD1306 OLED |
| 18 | [oled_dashboard](examples/18_oled_dashboard) | a page drawn from a struct: temperature, a bar gauge (`widgets::hBar`), frame cost | OLED, optional pot on A0 |
| 19 | [i2c_bh1750](examples/19_i2c_bh1750) | the smallest device on kvasir_devices' I2C engine, and what parking and probing look like | BH1750 breakout |
| 20 | [encoder_menu](examples/20_encoder_menu) | kvasir_devices' `RotaryEncoder` + `PushButton` on one `GpioIrq`, a menu on the OLED, `Kvasir::Bootrom::reboot()` | encoder with switch, OLED |
| 21 | [onewire_ds18b20](examples/21_onewire_ds18b20) | kvasir_devices' `OneWire` bus + `Max31820` sensor cycle | DS18B20 + 4.7 k pull-up |
| 22 | [pio_blink](examples/22_pio_blink) | **new** `Kvasir::Pio::StateMachine<Program, Config>`: your own PIO program, the FIFO as the interface | none |
| 23 | [timer_alarm](examples/23_timer_alarm) | **new** `Kvasir::Timer::Alarm`: a drift-free periodic interrupt and a one-shot, latency measured | none |
| 24 | [adc_dma_capture](examples/24_adc_dma_capture) | `ADCDmaBehavior`: 100 kS/s into ping-pong buffers, stats from the interrupt | signal on A0 |
| 25 | [usb_serial](examples/25_usb_serial) | `USB::CDC_ACM_Standard`: a command line on the USB port, `Bootrom::resetToUsbBoot()` | USB cable |

### The network: a W5500 and the `net` TCP/IP stack

| # | Example | Shows | Hardware beyond the board |
|---|---|---|---|
| 26 | [net_hello](examples/26_net_hello) | `net::Node`, `net::ServiceGroup`, DHCP, mDNS, SNTP, entropy, a link LED | W5500 module, Ethernet |
| 27 | [net_udp_echo](examples/27_net_udp_echo) | a UDP service on a `UdpPort`, zero-copy echo, a broadcast beacon | W5500 |
| 28 | [net_tcp_echo](examples/28_net_tcp_echo) | a TCP service on the connection pool, `pipe()` | W5500 |
| 29 | [net_http_server](examples/29_net_http_server) | HTTP on a `TcpStream` with `HttpText` + `TextWriter`: a page with the LED and the temperature | W5500 |
| 30 | [net_sntp_clock](examples/30_net_sntp_clock) | wall time from the SNTP sample, civil date and time on the OLED | W5500, OLED |
| 31 | [net_tcp_client](examples/31_net_tcp_client) | `TcpClient`: connect by name, telemetry lines, reconnect with backoff | W5500, `nc -l` on a PC |
| 59 | [net_iperf](examples/59_net_iperf) | **new** `net::iperf::TcpServer` / `UdpServer`: an iperf2 server with the UDP report | W5500, `iperf` on a PC |
| 220 | [ch390_net_hello](examples/220_ch390_net_hello) | `Kvasir::Ch390::Ch390Raw`: the same stack over a WCH CH390 on the SPI header - a link driver chosen by the example, no reset or interrupt pin, the TCP window against the chip's receive memory | Olimex UEXT-CH390 on the SPI header, Ethernet |

### The chip layer, filled in from pico-examples

| # | Example | Shows | Hardware beyond the board |
|---|---|---|---|
| 32 | [pwm_measure_duty](examples/32_pwm_measure_duty) | **new** `PWM::Counter`: a slice counting its B input, a duty cycle measured | jumper D10 to D9 |
| 33 | [uart_fifo](examples/33_uart_fifo) | **new** `fifo` in the UART config (on by default): 32-byte FIFOs, trigger levels, the timeout interrupt | jumper TX to RX |
| 34 | [dma_crc32](examples/34_dma_crc32) | **new** `DmaCrc::sniff<Sniff::crc32()>`: named checksum presets on the DMA sniffer, the residue check | none |
| 35 | [dma_control_blocks](examples/35_dma_control_blocks) | **new** `DMA::ChannelConfig`, `startControlBlocks`: a chain of transfers with no CPU between | jumper TX to RX |
| 36 | [pio_uart_tx](examples/36_pio_uart_tx) | a PIO UART transmitter: side-set, `pinsInitialHigh`, the divider from a baud rate | jumper TX to RX |
| 37 | [pio_uart_rx](examples/37_pio_uart_rx) | **new** `Pio::Irq`: a PIO interrupt line, `jmpPin`, framing errors as an IRQ flag | jumper TX to RX |
| 39 | [pio_quadrature_encoder](examples/39_pio_quadrature_encoder) | an encoder decoded in a state machine, a program pinned to offset 0, the newest FIFO word | encoder |
| 40 | [pio_squarewave](examples/40_pio_squarewave) | **new** one program shared by four state machines (instruction slots merge), four dividers | scope on D10..D13 |
| 41 | [trng](examples/41_trng) | **new** `Trng::Trng`: the true random number generator, raw and checked fills; the net examples seed from it | none |
| 42 | [clock_gpout](examples/42_clock_gpout) | **new** `Clocks::Output`: a clock on a GPOUT pin | scope on D13 |
| 43 | [clock_resus](examples/43_clock_resus) | `Clocks::Resus` + `Startup::RamVectorTable`: the system PLL killed and the clock resuscitated from the interrupt, verified by the frequency counter | none |
| 44 | [frequency_counter](examples/44_frequency_counter) | **new** `Clocks::FrequencyCounter`: every clock source measured against the crystal, a pass window | none |
| 65 | [sha256](examples/65_sha256) | **new** `Sha256::Sha256`: the accelerator by CPU and by DMA, FIPS vectors, 64 KB of the image | none |
| 67 | [aon_timer](examples/67_aon_timer) | **new** `Powman::AonTimer`: the always-on millisecond counter as a calendar clock | none |
| 68 | [aon_alarm](examples/68_aon_alarm) | **new** `Powman::Alarm`: the always-on timer's alarm, re-armed without drift | none |
| 69 | [flash_xip_perf](examples/69_flash_xip_perf) | **new** `Xip::counters`, `Xip::stream`: the cache's hit rate, flash streamed by DMA around the cache | none |
| 70 | [flash_partitions](examples/70_flash_partitions) | **new** `get_partition_table_info`, `Qmi::direct`: the partition table, address translation, the flash asked directly | none |
| 71 | [otp](examples/71_otp) | **new** `otp_access`: the OTP's chip id and user rows, raw and ECC, the boot flags | none |
| 72 | [ram_only_nuke](examples/72_ram_only_nuke) | **new** `RAM_ONLY`: an image in SRAM that erases the flash | none (loads by UF2) |
| 78 | [isr_profiler](examples/78_isr_profiler) | `Startup::IsrProfiling<Policy>` list entry: two alarm interrupts timed with the DWT cycle counter, min / avg / max logged (RP2350 only) | none |

### The SDK's building blocks, each judged by the device itself

Each ends in one `NAME|DONE|...|ok=N|fail=0` line a script can wait for.

| # | Example | Shows | Hardware beyond the board |
|---|---|---|---|
| 82 | [main_loop_hooks](examples/82_main_loop_hooks) | `Startup::run<Hook::MainLoop>()`: drivers that declare `Extends` run in list order, none called by hand; `Kvasir::Deadline` | none |
| 83 | [shared_irq](examples/83_shared_irq) | `Nvic::SubIsr` (`StartUp/SharedIsr.hpp`): four children on `io_bank0`, one generated ISR, edges forced by `IRQOVER` | none |
| 84 | [critical_section](examples/84_critical_section) | `Kvasir::criticalSection<Tag>` and an injected policy: one counter, two cores and an interrupt, not one increment lost | none |
| 85 | [register_semantics](examples/85_register_semantics) | the SVD's write semantics: `Register::atomic` on the SET/CLR/XOR aliases, `reset()` of a write-one-to-clear flag, POWMAN's password as a key; what no longer compiles | none |
| 86 | [stack_canary](examples/86_stack_canary) | `__stack_chk_guard` seeded per boot (BOOT_RANDOM / ROSC), compared across reboots | none |
| 87 | [control_filters](examples/87_control_filters) | `Kvasir::Control`: median, moving average, EMA, a table, a ramp and a PID on a simulated heater, proven at compile time | none |
| 88 | [rate_check](examples/88_rate_check) | `Kvasir::Prescaler`: UART and SPI dividers chosen and tolerance-checked at compile time, read back from the registers | none |
| 92 | [pio_foreign_pad](examples/92_pio_foreign_pad) | `foreignPads`: a PIO counts the GPOUT clock on a pad the clock block owns - claimed, not configured; the count checked against the rate, zero with the GPOUT off | none |
| 138 | [pio_dma_all_instances](examples/138_pio_dma_all_instances) | DMA paced by each PIO instance's own DREQs (`txDmaTrigger` / `rxDmaTrigger`) on PIO0, PIO1 and PIO2 (RP2350 only): a pinless loopback, buffers compared every second, FAIL and recovery on a mismatch or timeout | none |
| 141 | [periodic_32bit](examples/141_periodic_32bit) | `Every32` / `Deadline32` (8 bytes each) and `Every::setPeriod` / `Every32::setPeriod` (counted from the last grid point), every gap measured on the core clock | none |
| 142 | [prescaler_search](examples/142_prescaler_search) | `Prescaler::fromList` (the SAM D21 TC dividers, with gaps) and `fromPowerOfTwo` with `Pow2` (the GCLK DIVSEL range), `Result::errorPpb` where ppm rounds to 0; all at compile time | none |
| 143 | [isr_profiler_except](examples/143_isr_profiler_except) | `ProfileAllExceptPolicy`: every vector profiled but the 1 ms tick, `isrProfiles<Startup>()` without its row, the RAM per wrapped vector (RP2350 only) | none |
| 169 | [isr_profiler_core1](examples/169_isr_profiler_core1) | `IsrProfiling<Policy>` in a SecondaryCore's list: SysTick profiled on both cores, one record per core, `isrProfiles<Core1>()` read from core 0 (RP2350 only) | none |
| 170 | [link_health](examples/170_link_health) | `Health::LinkCheck<Part, C>`, `Of<obj>`, `PolledCheck<&pred, C>`: health checks fed from a part's `link()` as Startup entries, offline beats, a part restarted by its onStarved, one absent for good resets the board | none |
| 144 | [boot_guard_halt](examples/144_boot_guard_halt) | `BootGuard::Halt<Startup, Health::Supervisor>`: a boot loop ending in a halt next to a gated watchdog, stopped through `holdOff()`; "still halted" after a reset, the record cleared from the bench | none |

### Devices on the I2C and SPI engines

| # | Example | Shows | Hardware beyond the board |
|---|---|---|---|
| 47 | [i2c_bmp280](examples/47_i2c_bmp280) | `Kvasir::I2C::Device` (moved into kvasir_devices): a chip as a description, `Chips::Bmp280` | BMP280 / BME280 |
| 48 | [i2c_mpu6050](examples/48_i2c_mpu6050) | `Chips::Mpu6050`: 50 samples a second, tilt from the accelerometer | MPU-6050 |
| 49 | [i2c_mcp9808](examples/49_i2c_mcp9808) | `Chips::Mcp9808` with a **new** `Limits` write group: alert flags in every sample | MCP9808 |
| 50 | [i2c_rtc](examples/50_i2c_rtc) | `Chips::Ds1307` / `Ds3231`: the time read, and set from the build when stopped | DS1307 / DS3231 |
| 51 | [i2c_ht16k33](examples/51_i2c_ht16k33) | **new** `Chips::Ht16k33`: a write-only chip, four seven-segment digits | HT16K33 backpack |
| 52 | [i2c_lcd1602](examples/52_i2c_lcd1602) | **new** `Chips::Lcd1602`: an HD44780 behind a PCF8574, a row per transaction | LCD1602 I2C module |
| 53 | [i2c_gps](examples/53_i2c_gps) | **new** `Chips::Pa1010d` + `Nmea`: a byte-stream chip, PMTK commands, GGA / RMC parsed | PA1010D |
| 77 | [uart_gps](examples/77_uart_gps) | **new** `Kvasir::Gnss::Nmea` / `Ubx` on a UART: byte-by-byte `push`, `abandon()` on an overrun, UBX-NAV-PVT enabled by `Ublox::cfgMsg` | a GNSS module on TX/RX |
| 54 | [spi_bme280](examples/54_spi_bme280) | `SPI::Device` - the I2C chip-description engine on the queued SPI master - with `Chips::Bme280` and `Chips::Mpu9250`: two devices, two chip selects, their own modes and clocks on one bus | BME280 + MPU-9250 (SPI) |
| 55 | [spi_max7219](examples/55_spi_max7219) | **new** `SPI::Max7219`: eight seven-segment digits, a shadow of the registers | MAX7219 module |
| 56 | [spi_flash](examples/56_spi_flash) | **new** `SPI::NorFlash`: JEDEC id, erase, program, read back | W25Q or any SPI NOR flash |
| 79 | [spi_display_pack](examples/79_spi_display_pack) | `St7789::Panel` over `Display::SpiDcsBus`: a DCS panel on the queued SPI master, D/C inside one chip select, fills as repeated 16-bit frames | Pimoroni Pico Display Pack |
| 139 | [epaper_recovery](examples/139_epaper_recovery) | `Display::Ssd1680` on `Display::SpiDcsBus` (the one display transport, commands queued): a lowerCamel panel config, a failure on a scripted BUSY line (no panel fitted) logged once and counted, the reset and bring-up again `retryAfter` later by the driver itself, the pause doubling while it keeps failing | none |

### The radio (Pico 2 W)

| # | Example | Shows | Hardware beyond the board |
|---|---|---|---|
| 73 | [wifi_blink](examples/73_wifi_blink) | the LED behind the CYW43439: the radio brought up over its PIO SPI, `eth.led()` | none |
| 74 | [wifi_scan](examples/74_wifi_scan) | `start_scan()` / `scan_results()`: the networks around, strongest first | none |
| 75 | [wifi_access_point](examples/75_wifi_access_point) | `start_ap()` + `net::DhcpServer`: the board as a network, with an echo on port 7 | a phone to join it |

With `-DEXAMPLES_BOARD=pico2_w` the net examples 26..31 and 59 run over the radio instead of
the W5500 (`-DWIFI_SSID=... -DWIFI_PASSPHRASE=...` at configure time).

### The 80-pin RP2350B (`-DEXAMPLES_BOARD=rp2350b` only)

| # | Example | Shows | Hardware beyond the board |
|---|---|---|---|
| 76 | [ws2812_gpio37](examples/76_ws2812_gpio37) | a PIO driving **GPIO 37**: the instance's GPIO window (`GPIOBASE`), derived from the pin and agreed between two drivers | a WS2812 on GPIO 37 |

A state machine names a pin in five bits, so it reaches 32 GPIOs and `GPIOBASE` (0 or 16) says
which 32. GPIO 37 exists only in the upper window, as pin 21. That is a chip with 48 GPIOs, so
this example is in the `rp2350b` tree alone - the other four RP2350 boards carry the 30-pin A
variant, where `PinLocation<0, 37>` does not compile.

## Layout

```
common/Board.hpp           includes the board header CMake names (EXAMPLES_BOARD_HEADER) and is the board
                           contract: the BoardDescription concept on HW::Board and Pin::RequiredPins, so a
                           board header that lacks a name fails there; PinConfigBase, StackProtector and
                           FaultHandler aliases
common/boards/*.hpp        six board headers: FeatherRp2350, Pico2W5500, Pico2W, Rp2350bGeneric, and the
                           RP2040 twins Pico, PicoW (the chip, Chip::part, comes from the package). Each sets HW::Board
                           (bus instances, Wifi, FlashBytes, CrystalHz), then includes HWConfigCommon.hpp,
                           then the pin table and the static_asserts of the board's facts
common/boards/pinmaps/     the pin tables the board headers share (the Pico family's, the c001 breakout's)
common/HWConfigCommon.hpp  ClockSpeed from the chip, RTT log backend, the SysTick and TIMER0 clocks, the
                           clock tree, HW::Gpio<N>, HW::PinFacts
common/Net.hpp             what the net_* examples share: the link's bus (the W5500's SPI or the radio's PIO
                           SPI), the stack sizing, NetCfg, Eth, bringUpLink(), the link LED
common/Entropy.hpp         the seed for the stack's secrets, from the TRNG (the ROSC on the RP2040)
common/Units.hpp           the physical quantities as mp-units types: the ADC's volts and temperature, the
                           sensor scales, the barometric altitude; what the examples derive as floats from
                           the integral quantities the device package reports. Host-tested in tests/
common/Buses.hpp           the shared I2C / SPI / ADC configs of the device examples
common/Oled.hpp            the OLED (SSD1315 description + gfx::MonoFrame) for 17, 18, 20, 30
common/Periodic.hpp        HW::Every<Clock>: "once per period" on a clock
common/AdcChannels.hpp     the ADC channel of a pin, the temperature channel
common/AssertMessage.hpp   a static_assert message that prints the offending value (P2741)
tests/                     the host test of Units.hpp (`just test`)
examples/<name>/main.cpp   the example: its PinConfig, driver configs, Startup list and main()
examples/<name>/README.md  what it does, wiring, expected log
PIO programs (22, 36, 37, 39, 40) are written in C++ with chip/rp_common/pio/Asm.hpp
doc/pico-examples-gap-analysis.md what pico-examples has that this tree does not, and the plan
doc/sdk-coverage.md        which example shows which SDK / chip facility, and which facilities none does
CMakeLists.txt             add_example(<name> [GFX] [NET] [RAM_ONLY] [PIO ...] ...): four variants per example,
                           umbrella targets, a PIO program assembled on first use
justfile                   the six boards' configure lines, build-all (the pass condition), cycle / readlog,
                           sizes, test, format-check, warnings-audit
devcycle.sh / readlog.sh   flash one example and restart the log printer / flush and show its log
scripts/configure.sh, build.sh  the same configure and build lines for a shell without `just`, the dev
                           container and CI; .github/workflows/build.yml builds all six boards warning-free
scripts/container.sh, .devcontainer/   the kvasirio/rp2350 container, from the template
```

Four things live in sibling checkouts and are used in place: the SDK and the chip packages
(`Kvasir_SDK/`, `chip_rp2350/`, `chip_rp2040/`), kvasir_devices (`kvasir::devices`, added by
the SDK's CMake; it carries the network stack `Kvasir::Net` with its link drivers), and the `gfx`
drawing library with its display drivers (`gfx::gfx`, `GFX_ROOT`).

One dependency is fetched rather than checked out: **mp-units** v2.5.0, pinned by
`CMakeLists.txt` and linked into every example. See *Units and time* below.

`net` and `gfx` are the two optional ones. Without a `net` checkout the networked examples
(26..31, 59, 73..75) are left out of the tree; without `gfx`, the ones that draw (17, 18, 20,
30). The configure says which it skipped and everything else builds as usual. The SDK, the
chip package and kvasir_devices are required.

What the examples added to the sibling repos, and use from there (all uncommitted there on
2026-09-06): in `chip/src/chip/rp_common/` the PIO state machine, `Pio::Irq`, `Timer::Alarm`,
`PWM::Counter`, the UART FIFOs, the CRC sniffer presets, the DMA descriptors and control
blocks, `Trng`, `Clocks::Output` / `Resus`, `Sha256`, `Powman::AonTimer` / `Alarm`, `Xip`,
`Qmi`, the partition-table and OTP bootrom wrappers, and the RAM-only linker file; in
`Kvasir_SDK/cmake` the `RAM_ONLY` option; in `kvasir_devices` the I2C device engine with
43 chip descriptions, the same engine on SPI (`SPI::Device`, since 2026-09-26) with the SPI drivers, and the ST7789 panel; in `net` the iperf servers.

## Units and time

Two rules, and they are visible in nearly every example:

**A length of time is a `std::chrono` duration.** Not a number of microseconds, not a
number with the unit written into the log's format string. The log backend serialises a
duration - and a `time_point` - with its unit attached, so a log site is

```cpp
UC_LOG_I("draw {} per frame", drawTime);     // -> "draw 690us per frame"
```

and the value and its unit cannot drift apart in a later edit. Where a duration has to
cross an ISR boundary it travels as the rep of a 32-bit duration type (a 64-bit atomic is
not lock-free on either core) and gets its type back on the other side; `23_timer_alarm`
and `68_aon_alarm` both do this.

**Every other physical quantity an example derives is an [mp-units](https://github.com/mpusz/mp-units)
quantity**, from `common/Units.hpp`: the volts behind an ADC count, the degrees the
temperature sensor's formula yields, pascals, lux, m/s². The datasheet arithmetic is then
dimension-checked rather than commented - the RP2350's temperature formula divides by a
slope in V/K and gets kelvin back, and `47_i2c_bmp280`'s barometric altitude cannot be
handed anything but a pressure.

The quantity types stop at one boundary: driver configuration constants (`clockSpeed`,
`baudRate`, `sampleRate`, `frequency`) stay plain integers, because the chip and device
packages take them as non-type template arguments. The device package (`Kvasir::Units`)
reports its readings as integral quantities (hundredths of a
degree, accelerometer counts) that already carry their unit and print with it; `Units.hpp`
owns the chip's own ADC conversions and what the examples derive as floats. The log is the
other edge: remote_fmt has no formatter for a float quantity, so such a log site ends in
`numerical_value_in(unit)` and names the unit in the format string. That call is the one
place a number leaves the type system, and it says which unit it leaves in.

mp-units is configured freestanding (`MP_UNITS_API_FREESTANDING`, which requires
`MP_UNITS_API_CONTRACTS=NONE`) and attached as SYSTEM includes, so `-Weverything
-pedantic-errors` applies to the examples and not to the library. `mp-units.patch` guards
one `std::hash` specialisation on `wchar_t`, which the SDK's libc++ - built without wide
characters - has no `char_traits` for.

## The shape of a Kvasir program

Every example has the same four parts, and reading `01_blink` first makes the rest easy:

1. **Pins** are types (`HW::Pin::led` is GPIO7) and a `PinConfig` lists what the application
   itself drives or reads. A pin a driver owns (a UART's TX, a PWM output) is configured by
   that driver and must not be listed twice: two owners of one pin is a build error.
2. **Drivers** are class templates over a config struct of `static constexpr` members. Baud
   rates, dividers, timeouts and pin functions are computed and checked at compile time; a
   `clockSpeed` that is not the clock the block really counts does not compile.
3. **The Startup list** (`Kvasir::Startup::Startup<...>`) names everything that has to be
   brought up: clocks, the log backend, the fault handler, the pin config, every driver.
   From it the SDK generates the reset handler, the init sequence and the vector table.
   `template struct Kvasir::Startup::Start<Startup>;` at the end of `main.cpp` is what turns it into the firmware.
4. **`main()`** is a non-blocking loop on a `std::chrono` clock. Drivers with an interrupt
   half hand data to the loop through atomics and lock-free queues; drivers that need a
   turn of the loop (the I2C bus, the NeoPixel) have a `turn()` that is polled.

Logging is `UC_LOG_I("x = {}", x)` and friends: the format string stays on the host, only
the arguments cross SEGGER RTT, and the printer formats them.

## Build

Native, with the SDK and the chip package checked out next to each other (`Kvasir_SDK/` and
`chip/`, the layout of the template's "Option 3"):

```bash
env CC=clang CXX=clang++ cmake -S . -B build -DKVASIR_ROOT=/path/to/Kvasir_SDK \
    -DUSE_FORCE_FETCH=ON -DJLINK_PROBE="Base Black"     # the probe name is optional
cmake --build build --target all_release_log -j        # every example, one variant
cmake --build build --target 05_pwm_fade -j            # one example, all four variants
cmake --build build --target 05_pwm_fade_debug         # one executable
```

The board is a CMake option: `-DEXAMPLES_BOARD=feather_rp2350` (default),
`-DEXAMPLES_BOARD=pico2_w5500` (a Pico 2 on the c001 breakout with the W5500 on SPI0, the
board wiznet_playground runs on), `-DEXAMPLES_BOARD=pico2_w` (a Pico 2 W, its radio as the
link; add `-DWIFI_SSID=... -DWIFI_PASSPHRASE=...` for the examples that join a network), and
the two RP2040 boards `-DEXAMPLES_BOARD=pico` (a Pico on the same breakout with the W5500) and
`-DEXAMPLES_BOARD=pico_w` (a Pico W, its radio as the link). `-DEXAMPLES_BOARD=rp2350b` is not
a product board but a bare 80-pin RP2350B, the one chip here with GPIO 30..47.
`common/boards/` has the six board headers; every example builds for each, the three `wifi_*`
ones for the two radio boards only, 76 for `rp2350b` only, and 41, 65, 70, 71 not on the RP2040.

The RP2040 boards build against the `chip_rp2040` package (a sibling checkout of
`chip_rp2350`; its `src/chip/rp_common` is linked to the RP2350 package's for now) at 125 MHz.
The examples whose block the RP2040 does not have are not in their trees (`RP2350_ONLY`): 41
(TRNG), 65 (SHA-256), 70 (QMI, partition table) and 71 (OTP); 76 exists in the `rp2350b` tree
alone (`RP2350B_ONLY`), and the three `wifi_*` examples on `pico2_w` and `pico_w` only. 14
builds and runs on the RP2040 too - it has an SIO FIFO branch where the RP2350 uses the
doorbells. 67 and 68 run on the RP2040's RTC instead of the always-on timer, and the net
examples seed the stack from the ring oscillator instead of the TRNG.

Targets: `<example>_debug`, `<example>_release`, `<example>_release_log`,
`<example>_sanitize`, the umbrellas `<example>` and `all_<variant>`, and for each executable
`flash_<target>` and `log_<target>`. Every executable builds warning-free with the SDK's
`-Weverything -pedantic-errors`.

| Variant | Optimisation | Logging | Sanitizers |
|---|---|---|---|
| `debug` | `-Og`, symbols | yes | no |
| `release_log` | `-Oz` | yes | no |
| `release` | `-Oz` | none (every `UC_LOG_*` compiles away) | no |
| `sanitize` | `-Oz` | yes | UBSan (minimal runtime, faults on a hit) |

`scripts/configure.sh` and `scripts/build.sh` are the same lines with the justfile's variables
(`KVASIR_ROOT`, `CHIP_ROOT`, `EXAMPLES_BOARD`, `BUILD_TARGET`, defaulting to the sibling
checkouts, the Feather and `all_release_log`) for a shell without `just`, the dev container
(`.devcontainer/`, `scripts/container.sh`, `docker_build` as the build directory; see the
[template's README](https://github.com/kvasir-io/rp2350_template#readme) for that setup) and CI:
`.github/workflows/build.yml` builds every example for all six boards, `release_log`, and fails
on any compiler diagnostic.

## Flash and watch the log

With a J-Link on the Feather's SWD connector:

```bash
./devcycle.sh 01_blink            # flash 01_blink_release_log, start the log printer headless
./readlog.sh 01_blink 100         # flush the printer and show the last 100 lines
./devcycle.sh 14_multicore debug  # another variant
```

or the CMake targets directly: `cmake --build build --target flash_01_blink_release_log`
and `cmake --build build --target log_01_blink_release_log` (the interactive printer).

Without a probe, every build also produces `<target>_flash.uf2` for the BOOTSEL drag-and-drop
route, but there is no log then: the examples talk over RTT, which needs the debugger.

## The boards

Adafruit Feather RP2350 with HSTX, RP2350A, 8 MB flash, 12 MHz crystal
(`common/boards/FeatherRp2350.hpp`):

| Silkscreen | GPIO | Used by |
|---|---|---|
| red LED | 7 | everything |
| NeoPixel | 21 | 13 |
| SDA / SCL (STEMMA QT, I2C1) | 2 / 3 | 08, 17, 18, 19, 20, 30 |
| TX / RX (UART0) | 0 / 1 | 07 |
| SCK / MO / MI (SPI0) | 22 / 23 / 20 | 09, and the W5500 in 26..31 |
| D25 / D24 | 25 / 24 | W5500 chip select / reset (26..31) |
| A0 | 26 | 06, 18, 24 |
| D5 | 5 | 03, 04 (a button to GND) |
| D9 / D10 / D11 | 9 / 10 / 11 | 20 (encoder A, B, switch to GND) |
| D6 | 6 | 21 (1-Wire data, 4.7 k to 3V3) |

Pico 2 + W5500 on the c001 breakout (`common/boards/Pico2W5500.hpp`): LED 25, I2C0 on 4/5,
UART0 on 0/1, SPI1 on 10/11/12 for the loopback, the W5500 on SPI0 16..20, button 22,
encoder 6/7/3, 1-Wire 9, a WS2812 strip on 2, PWM pair 14/13, clock out 21, SPI chip selects
13/14.

Pico 2 W (`common/boards/Pico2W.hpp`): the same, except that the LED is the radio's
(WL_GPIO0, `eth.led()` in the net examples; an external LED on GPIO22 for the rest), the
button moves to GPIO16, there is no A3 (GPIO29 is the radio's clock), and the radio sits on
GPIO23 / 24 / 25 / 29.

The Feather gained pins too: D10 / D9 for the PWM pair (32), D10..D13 for the PIO outputs
(40), D13 for the clock output (42), D25 / D24 as SPI chip selects (54..56).

Pico + W5500 (`common/boards/Pico.hpp`) and Pico W (`common/boards/PicoW.hpp`): the RP2040
originals, pin for pin the two Pico 2 maps above.

Any other RP2350 or RP2040 board is one more header under `common/boards/`; the drivers check
every pin against the chip's function tables, so a pin that cannot do the job is a compile
error.
