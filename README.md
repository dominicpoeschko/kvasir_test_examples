# Kvasir on the RP2350: examples

Small, self-contained programs for the **Adafruit Feather RP2350 with HSTX**
(and, with one CMake option, a Pico 2 with a W5500, or a Pico 2 W), each showing one part of
the [Kvasir SDK](https://github.com/kvasir-io/Kvasir_SDK) and the libraries around it: a pin,
a peripheral driver, a clock, the second core, the SDK's containers, the `gfx` drawing library
on an OLED, kvasir_devices' drivers and its I2C / SPI device engines, and its TCP/IP stack
(`Kvasir::Net`) over Ethernet or WiFi. They are the Kvasir counterpart of the `pico-examples` tree,
built with the same CMake setup as the
[rp2350_template](https://github.com/kvasir-io/rp2350_template) and the `i2c_testing` repo.
`doc/pico-examples-gap-analysis.md` maps pico-examples onto this tree and says what was
left out and why. The numbering follows that plan, so it has gaps.

Every example is one `main.cpp` under `examples/<name>/`, one executable in the SDK's four
build variants, and one `README.md` next to it saying what it does, how to wire it and what
the log shows.

### Start here

Eight examples in this order show how a Kvasir program is made. "The shape of a Kvasir program" below has the four
parts they share. The third wants a push button and the sixth a sensor; the others need the board alone.

1. [01_blink](examples/01_blink): a pin, the Startup list, a loop that never waits
2. [02_hello_log](examples/02_hello_log): the log, whose text stays on the PC
3. [04_gpio_irq](examples/04_gpio_irq): an interrupt that hands its event to the loop
4. [05_pwm_fade](examples/05_pwm_fade): a driver and its config struct, checked at compile time
5. [82_main_loop_hooks](examples/82_main_loop_hooks): drivers that take their turn of the loop from the Startup list
6. [19_i2c_bh1750](examples/19_i2c_bh1750): a sensor on the I2C device engine
7. [164_runtime_standard](examples/164_runtime_standard): the runtime a product starts with, and how a boot reports the
   panic before it
8. [98_health_watchdog](examples/98_health_watchdog): a watchdog that is fed only while the program is healthy

Then [26_net_hello](examples/26_net_hello) for the network, or [194_device_tests](examples/194_device_tests) for tests
that run on the board. Every example is in one of the tables that follow; `scripts/check_examples_index.py`, part of the
host tests, holds them against the folders.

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
| 233 | [i2c_internal_pullup](examples/233_i2c_internal_pullup) | the RP2350's internal pull-ups on SDA / SCL: `internalPullUps` in the I2C driver's config (RP2350 only) | - (any I2C device) |
| 234 | [i2s_codec_es8311](examples/234_i2s_codec_es8311) | a tone out of an ES8311 codec: MCLK from `Clocks::Output`, registers over I2C, samples from a PIO machine and DMA; volume and mute (RP2350 only) | ES8311 codec |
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
| 140 | [eeprom_eui48](examples/140_eeprom_eui48) | kvasir_devices' `Eeprom11AA02E48`: a node address read over one wire (UNI/O), bit-banged, each read checked, a part pulled off and fitted again noticed | 11AA02E48 + 2.2 k pull-up |
| 213 | [debounce](examples/213_debounce) | kvasir_devices' `Debounce`: the raw edges of a button next to its debounced press and release | button to GND |
| 215 | [onewire_checked_slots](examples/215_onewire_checked_slots) | the 1-Wire slot timing under a periodic interrupt: masked slots against checked ones, and how late each makes that interrupt | DS18B20 / MAX31820 + 4.7 k pull-up |
| 219 | [aglio_usb](examples/219_aglio_usb) | aglio between the board and a tool on the PC over the USB serial port: every kind of type in both directions, judged at both ends | USB cable |
| 231 | [usb_bulk_sessions](examples/231_usb_bulk_sessions) | `SimpleBulk` with a session protocol of its own: the host begins, keeps and ends a session, the board ends one that went quiet | USB cable |
| 238 | [usb_dev_loop](examples/238_usb_dev_loop) | text on a USB serial port next to picotool's reset interface (`USB::Rp::ResetInterfaceWith`): the next image loaded over the cable with one command, no button, no probe | USB cable |

### The network: the `Kvasir::Net` TCP/IP stack

| # | Example | Shows | Hardware beyond the board |
|---|---|---|---|
| 26 | [net_hello](examples/26_net_hello) | `net::Node`, `net::ServiceGroup`, DHCP, mDNS, SNTP, entropy, a link LED | W5500 module, Ethernet |
| 27 | [net_udp_echo](examples/27_net_udp_echo) | a UDP service on a `UdpPort`, zero-copy echo, a broadcast beacon | W5500 |
| 28 | [net_tcp_echo](examples/28_net_tcp_echo) | a TCP service on the connection pool, `pipe()` | W5500 |
| 29 | [net_http_server](examples/29_net_http_server) | HTTP on a `TcpStream` with `HttpText` + `TextWriter`: a page with the LED and the temperature | W5500 |
| 30 | [net_sntp_clock](examples/30_net_sntp_clock) | wall time from the SNTP sample, civil date and time on the OLED | W5500, OLED |
| 31 | [net_tcp_client](examples/31_net_tcp_client) | `TcpClient`: connect by name, telemetry lines, reconnect with backoff | W5500, `nc -l` on a PC |
| 59 | [net_iperf](examples/59_net_iperf) | **new** `net::iperf::TcpServer` / `UdpServer`: an iperf2 server with the UDP report | W5500, `iperf` on a PC |
| 227 | [net_loss_recovery](examples/227_net_loss_recovery) | TCP loss recovery switched on (`TcpFeatures`): loss probe, PRR, F-RTO, D-SACK, and their counters | W5500 or radio |
| 220 | [ch390_net_hello](examples/220_ch390_net_hello) | `Kvasir::Ch390::Ch390Raw`: the same stack over a WCH CH390 on the SPI header - a link driver chosen by the example, no reset or interrupt pin, the TCP window against the chip's receive memory | Olimex UEXT-CH390 on the SPI header, Ethernet |
| 236 | [net_mdns_lookup](examples/236_net_mdns_lookup) | other hosts' names from the board: `.local` ones by the mDNS querier (`ServiceSizing::mdnsQueries`), the rest by DNS, and which resolver takes which | W5500 or radio, a PC with Avahi |
| 237 | [ch390_backpressure](examples/237_ch390_backpressure) | more traffic than the bus carries: the CH390's pause frames for what arrives, `ServiceSizing::txStagingReserve` for what leaves, and the counters of both | Olimex UEXT-CH390 on the SPI header, Ethernet, `iperf` on a PC |
| 243 | [net_shared_arena](examples/243_net_shared_arena) | twelve TCP connections on one slab of buffers (`TcpSizing::arenaBlocks`): what is promised, lent and kept back, a `PortClass::service` port beside connections nobody reads, uploads that take turns in the link's receive ring (`linkRxBytes`) | W5500 or radio, `nc` on a PC |
| 208 | [w5500_pio_spi_probe](examples/208_w5500_pio_spi_probe) | how fast a PIO state machine can be the W5500's SPI master, and where in the bit it has to sample MISO | W5500 |
| 209 | [pio_spi_queued](examples/209_pio_spi_queued) | `SPI::PioSpiQueued`: the W5500 on a queued SPI master made of a PIO state machine and two DMA channels | W5500 |
| 224 | [t1s_net_hello](examples/224_t1s_net_hello) | the same stack on a 10BASE-T1S segment, through a Microchip LAN8650/1 (OPEN Alliance TC6 over SPI) | LAN8650/1 module, a T1S segment |
| 228 | [net_warm_restart](examples/228_net_warm_restart) | a planned restart that keeps the Ethernet link: the W5500 is not reset, so the first DHCP request is answered | W5500, Ethernet with a DHCP server |
| 235 | [ch390_pio_spi](examples/235_ch390_pio_spi) | the CH390 on `SPI::PioSpiQueued` at 50 MHz, a rate the PL022 cannot make from 150 MHz (RP2350 only) | Olimex UEXT-CH390, Ethernet |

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
| 41 | [trng](examples/41_trng) | **new** `Trng::Trng`: the true random number generator, raw and checked fills; the net examples seed from it (RP2350 only) | none |
| 42 | [clock_gpout](examples/42_clock_gpout) | **new** `Clocks::Output`: a clock on a GPOUT pin | scope on D13 |
| 43 | [clock_resus](examples/43_clock_resus) | `Clocks::Resus` + `Startup::RamVectorTable`: the system PLL killed and the clock resuscitated from the interrupt, verified by the frequency counter | none |
| 44 | [frequency_counter](examples/44_frequency_counter) | **new** `Clocks::FrequencyCounter`: every clock source measured against the crystal, a pass window | none |
| 65 | [sha256](examples/65_sha256) | `Sha256::Sha256` and its `Engine`: the accelerator by CPU and by DMA against the software hash, one user at a time, FIPS vectors, 64 KB of the image (RP2350 only) | none |
| 67 | [aon_timer](examples/67_aon_timer) | **new** `Powman::AonTimer`: the always-on millisecond counter as a calendar clock | none |
| 68 | [aon_alarm](examples/68_aon_alarm) | **new** `Powman::Alarm`: the always-on timer's alarm, re-armed without drift | none |
| 69 | [flash_xip_perf](examples/69_flash_xip_perf) | **new** `Xip::counters`, `Xip::stream`: the cache's hit rate, flash streamed by DMA around the cache | none |
| 70 | [flash_partitions](examples/70_flash_partitions) | **new** `get_partition_table_info`, `Qmi::direct`: the partition table, address translation, the flash asked directly (RP2350 only) | none |
| 71 | [otp](examples/71_otp) | **new** `otp_access`: the OTP's chip id and user rows, raw and ECC, the boot flags (RP2350 only) | none |
| 72 | [ram_only_nuke](examples/72_ram_only_nuke) | **new** `RAM_ONLY`: an image in SRAM that erases the flash | none (loads by UF2) |
| 78 | [isr_profiler](examples/78_isr_profiler) | `Startup::IsrProfiling<Policy>` list entry: two alarm interrupts timed with the DWT cycle counter, min / avg / max logged (RP2350 only) | none |
| 106 | [uart_dma_stream](examples/106_uart_dma_stream) | `UART::UartStream`: the UART streamed by DMA both ways, a `BipBuffer` behind the transmitter and a DMA ring behind the receiver | jumper TX to RX |
| 117 | [uart_detach](examples/117_uart_detach) | a UART that lets go of its line for a peer without power and takes it back: `startDetached`, detach in the middle of a transmit | jumper TX to RX |
| 129 | [core_reset_guard](examples/129_core_reset_guard) | `CoreResetGuard` on the RP2040: a reset of core 0 alone, while core 1 runs from flash, made a clean boot and reported as what it was (RP2040 only) | none |
| 130 | [core_reset_guard_rp2350](examples/130_core_reset_guard_rp2350) | `CoreResetGuard` on the RP2350: what core 1 reads from flash during such a reset, with and without the guard (RP2350 only) | none |
| 133 | [dcp_double](examples/133_dcp_double) | `double` arithmetic on the RP2350's coprocessor (DCP): every replaced runtime function checked against the original, and both timed (RP2350 only) | none |
| 134 | [boot_info](examples/134_boot_info) | what the boot ROM says about this boot, and flash data read the way an image in an A/B partition has to | none |
| 147 | [chip_identity](examples/147_chip_identity) | which chip the image is for, as the chip package states it, next to what the silicon says about itself | none |
| 155 | [hal_vocabulary](examples/155_hal_vocabulary) | the names every chip family shares: clocks, block owners, DMA channels, UART streams, SPI modes, bonded pins | jumper TX to RX (RP2350 boards) |
| 156 | [chip_runtime](examples/156_chip_runtime) | the chip runtime contract: `Chip::debuggerPresent()`, `Chip::reboot()`, and what the next boot says after each reboot | none |
| 168 | [block_gates](examples/168_block_gates) | the block-gate check: Startup refuses an image that writes a peripheral block still held in reset | none |
| 175 | [pio_exec_wait](examples/175_pio_exec_wait) | `Pio::StateMachine::execWait()`: a forced instruction that waits for its end, and gives up when there is none | none |
| 176 | [adc_channel_attribution](examples/176_adc_channel_attribution) | `ADCDmaBehavior` proves at the end of every buffer which channel each sample came from, and holds back one it cannot prove | none |
| 178 | [adc_isr_attribution](examples/178_adc_isr_attribution) | the same check in the interrupt-driven `ADCIsrBehavior` | none |
| 179 | [gpio_irq_per_core](examples/179_gpio_irq_per_core) | an edge interrupt on each core, each through its own NVIC | none |
| 180 | [uart_tx_timeout](examples/180_uart_tx_timeout) | a UART transmit whose DMA completion never comes: given up after its timeout, the UART back for the next frame | jumper TX to RX (RP2350 boards) |
| 182 | [pio_lockstep](examples/182_pio_lockstep) | state machines started in step, the input synchroniser bypassed, the TX FIFO drained, the RX FIFO as registers | none |
| 184 | [pio_qspi](examples/184_pio_qspi) | `Display::PioQspi`, the QSPI transport for display controllers, sampled and judged by a second PIO | none |
| 185 | [pio_audio](examples/185_pio_audio) | `Pio::ClockOut` and `Pio::I2sOut`: a master clock and an I2S transmitter fed by DMA from two buffers, a second one as its slave | none |
| 186 | [clock_init_bounded](examples/186_clock_init_bounded) | a crystal or a PLL that does not start: the clock init gives up in bounded time, the image runs on the clocks that are left and switches up later | none |
| 187 | [uart_stream_tx_timeout](examples/187_uart_stream_tx_timeout) | `UartStream` tells a peer that holds the line (CTS) from a DMA that died, and comes back after the second | jumper TX to RX (RP2350 boards) |
| 190 | [pio_set_wrap](examples/190_pio_set_wrap) | `setWrap()` and `restartState()`: another loop of a PIO program at run time, a restart without a jump | none |
| 191 | [xosc_startup](examples/191_xosc_startup) | `Clocks::XoscStartupConfig`: when a crystal that builds up slowly counts as started | none |
| 192 | [scratch_bank_contention](examples/192_scratch_bank_contention) | does the RP2040's SRAM4 bank give core 1 quieter memory than the striped banks: measured (RP2040 only) | none |
| 196 | [spi_polled_transfer](examples/196_spi_polled_transfer) | the queued SPI master's polled path: a short request done by the CPU inside `submit()`, no DMA and no interrupt | none |
| 197 | [xip_serial_read](examples/197_xip_serial_read) | `XipReadMode::apply()` on the slow serial read the RP2350's boot ROM leaves behind a RAM image (RP2350 only) | none |
| 198 | [boot_locks](examples/198_boot_locks) | the boot ROM's locks around its partition-table and buy calls, and the picobin blocks read back from the image's own flash (RP2350 only) | none |
| 199 | [tbyb_ab_update](examples/199_tbyb_ab_update) | A/B updates with try-before-you-buy, done by the image to itself: a bad hash refused, a trial bought and one left unbought, a downgrade (RP2350 only) | none (4 MiB of flash) |
| 200 | [core1_lockout](examples/200_core1_lockout) | core 0 erases and programs the flash while core 1 runs from it | none |
| 201 | [rom_reboot_masked](examples/201_rom_reboot_masked) | the boot ROM's reboot while an interrupt feeds the watchdog: why the interrupts have to be masked | none |
| 202 | [rom_reboot_other_core](examples/202_rom_reboot_other_core) | the boot ROM's reboot with code running on both cores: core 1 stopped first | none |
| 204 | [clock_tree_checks](examples/204_clock_tree_checks) | the crystal check explained by its record, and flash writes held to the clock the flash timing was made for (RP2350 only, a RAM image) | none |
| 205 | [clock_checks_off](examples/205_clock_checks_off) | the same record and counts switched off in `XoscStartupConfig` | none |
| 206 | [flash_op_record](examples/206_flash_op_record) | every flash erase and program records itself while it runs and is timed, so a reset in the middle leaves a trace | none |
| 211 | [flash_busy_boot](examples/211_flash_busy_boot) | a reset in the middle of a flash erase boots the image again instead of ending in BOOTSEL (RP2350 only) | none |
| 218 | [dma_addresses](examples/218_dma_addresses) | the two sides of a DMA transfer without a cast: a pointer for memory, a register's address for a register | none |
| 221 | [otp_flash_chip](examples/221_otp_flash_chip) | `Flash::Chip` and `Otp`: the flash outside the image's own region and the OTP's configuration rows, as a loader reaches them (RP2350 only) | none |
| 222 | [chain_image](examples/222_chain_image) | `chain_image`: a running image hands the chip to another one through the boot ROM (RP2350 only) | none |
| 226 | [otp_sbpi_burn](examples/226_otp_sbpi_burn) | `Otp::burnBySbpi`: an OTP row's raw burn below the boot ROM, and what it leaves to the caller (RP2350 only) | none |
| 232 | [swd_flash_writer](examples/232_swd_flash_writer) | the board as a debug probe: `Pio::PioSwd` and `Kvasir::Swd` flash two sectors of a second chip over its SWD pins | a second RP2350 on GP0..GP2 |

### The SDK's building blocks, each judged by the device itself

Each ends in one `NAME|DONE|...|ok=N|fail=0` line a script can wait for.

| # | Example | Shows | Hardware beyond the board |
|---|---|---|---|
| 82 | [main_loop_hooks](examples/82_main_loop_hooks) | `Startup::run<Hook::MainLoop>()`: drivers that declare `Extends` run in list order, none called by hand; `Kvasir::Deadline` | none |
| 242 | [turned_device](examples/242_turned_device) | `Startup::Turned<object>`: a device object turned by the Startup list, beside one nobody turns; on a simulated bus | none |
| 83 | [shared_irq](examples/83_shared_irq) | `Nvic::SubIsr` (`StartUp/SharedIsr.hpp`): four children on `io_bank0`, one generated ISR, edges forced by `IRQOVER` | none |
| 84 | [critical_section](examples/84_critical_section) | `Kvasir::criticalSection<Tag>` and an injected policy: one counter, two cores and an interrupt, not one increment lost | none |
| 239 | [two_core_snapshot](examples/239_two_core_snapshot) | `Atomic::Seqlock`: core 1 reads the newest struct core 0 published, never a torn one, next to a copy without it; `Multicore::ClockSync`: both cores' SysTicks on one time base | none |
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
| 91 | [ram_only_check](examples/91_ram_only_check) | a `RAM_ONLY` image that only looks at itself: runs from RAM, started by the printer, counts its loads - the harmless counterpart of 72 | none |
| 93 | [soft_float_check](examples/93_soft_float_check) | the soft-float runtime checked bit for bit against the compiler's constant evaluation | none |
| 94 | [selftest_variant](examples/94_selftest_variant) | `Util/SelfTest.hpp`: compile-time self-tests that run in one build variant only | none |
| 95 | [crc_engine](examples/95_crc_engine) | `Crc::Engine`: every preset's check value, what a table costs and gains, and from which size on the DMA sniffer is faster | none |
| 100 | [named_diagnostics](examples/100_named_diagnostics) | what a wrong register access or Startup list says when it does not compile, one mistake per macro (RP2350 only) | none |
| 101 | [bounded_wait](examples/101_bounded_wait) | `Register::waitUntil`: every wait on a register is bounded, with a policy for the timeout | none |
| 102 | [flash_selfcheck](examples/102_flash_selfcheck) | `ImageCheck`: the firmware checks its own flash image, by software and by DMA (`IMAGE_CRC`) | none |
| 103 | [loop_profiler](examples/103_loop_profiler) | `Profile::HookProfiler`: what each entry of the main loop costs | none |
| 104 | [deadline_executor](examples/104_deadline_executor) | `Kvasir::Executor`: a main loop that sleeps until the next deadline or interrupt | none |
| 107 | [flash_cells](examples/107_flash_cells) | `Flash::CellStore`: settings that survive a power cut at any moment | none |
| 108 | [runtime_cost](examples/108_runtime_cost) | what the operations every firmware uses cost in cycles, for judging a compiler flag or a library change | none |
| 109 | [division_check](examples/109_division_check) | 64-bit and 32-bit division checked against the compiler's constant evaluation | none |
| 110 | [memory_check](examples/110_memory_check) | `memcpy`, `memmove`, `memset` checked for every length, alignment and overlap | none |
| 111 | [ram_image_check](examples/111_ram_image_check) | `ImageCheck` on a `RAM_ONLY` image, and a stray write it finds | none |
| 113 | [libc_link_check](examples/113_libc_link_check) | every C function the SDK's libc builds, linked into one image | none |
| 114 | [load_view](examples/114_load_view) | an initialised RAM section no CMake list names, and how it reaches the flash image | none |
| 116 | [aglio_wire](examples/116_aglio_wire) | aglio, the binary serializer: a small command protocol from plain structs, and what a damaged stream does to it | none |
| 118 | [static_function_publish](examples/118_static_function_publish) | `StaticFunction::publish`: a callback replaced while an interrupt keeps calling it | none |
| 137 | [queue_fifo_peek](examples/137_queue_fifo_peek) | `Atomic::Queue` and `Fifo`: peek without taking, the largest size with one-byte indices | none |
| 145 | [trace_ring](examples/145_trace_ring) | `Trace::Ring`: events recorded from an interrupt, read by the loop and from outside | none |
| 146 | [any_include_order](examples/146_any_include_order) | an image whose headers can be included in any order | none |
| 150 | [register_traits](examples/150_register_traits) | `RegisterTraits`, `Mmio` and `Memory`: a register's facts, its whole-word access, and memory that is no register | none |
| 151 | [config_knobs](examples/151_config_knobs) | `KVASIR_CONFIG_OR`: the one config idiom, "the config's member or a default", for a value and for a type | none |
| 152 | [core_contract](examples/152_core_contract) | what the core package states about itself, and the core primitives the layers above use | none |
| 153 | [port_contract](examples/153_port_contract) | the port contract: what the SDK needs from a core and a chip package, checked in every image | none |
| 154 | [recovery_kit](examples/154_recovery_kit) | the recovery primitives a driver uses to keep trying on its own | none |
| 165 | [variant_policy](examples/165_variant_policy) | what a build variant decides, read back from the running image | none |
| 167 | [loop_turns](examples/167_loop_turns) | every component's loop step is `turn()`: run by the Startup list, or by hand and declared so (`DrivenByHand`) | none |
| 173 | [lean_chip_header](examples/173_lean_chip_header) | an image on `chip/chip.hpp` alone: one driver included by name, no kvasir_devices, no mp-units | none |
| 188 | [two_translation_units](examples/188_two_translation_units) | an image of two translation units, only one of them with the Startup header | none |
| 189 | [register_forms](examples/189_register_forms) | four forms of the register layer next to the hand-written code each replaces | none |
| 193 | [stack_bound](examples/193_stack_bound) | the static worst-case stack bound every build writes, next to the high water the board measured | none |
| 194 | [device_tests](examples/194_device_tests) | `Kvasir::Test`: tests on the device that go on across a panic, a fault and a watchdog reset, judged by `kvasir_test.py` | none |
| 195 | [self_test_on_request](examples/195_self_test_on_request) | `Test::OnRequest`: a product that runs its own self-test when a host asks | none |
| 210 | [hot_funcs](examples/210_hot_funcs) | `KVASIR_HOT_FUNC` with `HOT_FUNCS ram`, `KVASIR_WARM_FUNC` with `WARM_FUNCS ram`: the hot functions and the small ones they call run from RAM, two switches per image (RP2350 only) | none |
| 214 | [systick_short_interval](examples/214_systick_short_interval) | `Clock::ShortInterval`: a short interval for the price of one register read | none |
| 216 | [pin_level_once](examples/216_pin_level_once) | a pin's level is written once per list: the compile-time check of what one `apply()` does to a pin | none |

### When something fails: panic, fault, watchdog, boot guard

What an image does when it cannot go on, and what the next boot says about it. Most of these are tours over several
boots: each boot judges the one before and sets off the next failure.

| # | Example | Shows | Hardware beyond the board |
|---|---|---|---|
| 80 | [panic_reboot](examples/80_panic_reboot) | `Kvasir::Panic`: every fatal path once, each ending in a reboot, and the next boot naming its cause | none |
| 81 | [panic_halt](examples/81_panic_halt) | `OnPanic::Halt`: a panic that stops on a breakpoint for a debugger instead of rebooting | none |
| 90 | [announced_reset](examples/90_announced_reset) | a planned reset announced to the log printer, so that it stays off the chip while the image restarts | none |
| 96 | [fault_records](examples/96_fault_records) | `CrashRecord::Full`: the registers and the stack of a fault, read back by the next boot | none |
| 97 | [boot_loop_guard](examples/97_boot_loop_guard) | `Kvasir::BootGuard`: three failed runs in a row are a boot loop; a planned reboot and a debugger's reset are not | none |
| 98 | [health_watchdog](examples/98_health_watchdog) | `Kvasir::Health`: the watchdog fed only while every check reports in; the next boot names the check that did not | none |
| 99 | [checked_asserts](examples/99_checked_asserts) | `KVASIR_CHECK`: a runtime check that logs its operands, then panics | none |
| 244 | [sanitizer_report](examples/244_sanitizer_report) | undefined behaviour met in a `sanitize` image: logged, counted, and the program goes on; `kvasir_bench.py ub` reads the count | none |
| 245 | [dma_bus_error](examples/245_dma_bus_error) | a DMA bus error on purpose (an address the DMA cannot read): `DmaBase::busError`, `abort`, `busErrors`; a UART frame that meets one ends as failed, the next one goes out | none |
| 246 | [dma_flash_pause](examples/246_dma_flash_pause) | DMA copies out of the flash go on over erases, programs and flash commands: `Flash::XipDisabler` pauses their channels, the others run on; what happens without it (an option, RP2350) | none |
| 122 | [image_protection](examples/122_image_protection) | three guards in the Startup list: the MPU over the image's own layout, the FPU's exception flags, the stack's high-water mark (RP2350 only) | none |
| 126 | [health_recovery](examples/126_health_recovery) | a health check with a recovery of its own (`onStarved`), run before the supervisor resets the board | none |
| 127 | [clean_start](examples/127_clean_start) | an image started by a jump, as from a bootloader: Startup puts back what a reset would have cleared | none |
| 131 | [health_deferred](examples/131_health_deferred) | `deferRecoveries`: the supervisor in a timer interrupt, its recoveries in the main loop, so a hung loop has a name too | none |
| 135 | [libc_exit_record](examples/135_libc_exit_record) | an assertion inside the C library ends in a panic record that names it | none |
| 136 | [fault_unreadable_frame](examples/136_fault_unreadable_frame) | the fault record when the faulting code's stack pointer is wild | none |
| 149 | [crash_record_format](examples/149_crash_record_format) | `CrashRecord::Format`: a crash record of the application's own | none |
| 157 | [safe_state](examples/157_safe_state) | `Hook::SafeState`: what "off" means for each output, run on every fatal path of either core | none |
| 158 | [default_fatal_end](examples/158_default_fatal_end) | the default end of every fatal path: record, then reboot, with or without a debugger | none |
| 159 | [stack_protector](examples/159_stack_protector) | `StackProtector`: the sentinel below the stack; an overflow is a panic of its own cause | none |
| 160 | [reaction_count](examples/160_reaction_count) | the `Count` reactions: a failed check is counted and the run goes on | none |
| 161 | [reaction_call](examples/161_reaction_call) | the `Call<&fn>` reactions: a failed check calls the application | none |
| 162 | [reaction_ignore](examples/162_reaction_ignore) | the `Ignore` reactions, a register wait's `Log` and the boot guard's `Count` | none |
| 163 | [reaction_panic_after](examples/163_reaction_panic_after) | the `PanicAfter<N>` reactions: the first failure goes on, the Nth in a row panics | none |
| 164 | [runtime_standard](examples/164_runtime_standard) | `Boot::Report` and `Runtime::Standard`: how the previous run ended, as one entry of the Startup list - what every product starts with | none |
| 177 | [boot_guard_external](examples/177_boot_guard_external) | `countExternal`: the boot guard on a board whose external watchdog resets through the RUN pin | a debug probe with its reset line on RUN |
| 203 | [fault_own_stack](examples/203_fault_own_stack) | `Fault::HandlerFor<{.stackBytes = N}>`: the fault handler on a stack of its own | none |
| 225 | [announced_reset_feed](examples/225_announced_reset_feed) | the watchdog kept fed while an announced reset waits for the log printer | none |

### The log, the printer and the debug probe

| # | Example | Shows | Hardware beyond the board |
|---|---|---|---|
| 112 | [late_boot_lines](examples/112_late_boot_lines) | lines written some time after a boot, numbered: does a printer keep every one | none |
| 115 | [coverage](examples/115_coverage) | source coverage of a running board (`COVERAGE`), read through the printer | none |
| 119 | [log_level_floor](examples/119_log_level_floor) | `kLevelFloor`: a second log backend that keeps the warnings and errors in RAM and replays them | none |
| 121 | [own_probe](examples/121_own_probe) | `JLINK_PROBE` / `JLINK_IP` on one target: an image with a debug probe of its own | a second debug probe |
| 123 | [log_loss](examples/123_log_loss) | lines the target had to drop are counted and named in the log; a panic's own line still arrives through a full ring | none |
| 128 | [log_stress](examples/128_log_stress) | a self-checking log stream from six producers on both cores, for soak tests of the whole log path | none |
| 132 | [log_fan_out](examples/132_log_fan_out) | `FanOutBackend`: one record to several backends at once | none |
| 166 | [log_fan_out_multicore](examples/166_log_fan_out_multicore) | `FanOutBackendMulticore`: the same from both cores | none |
| 174 | [log_switches](examples/174_log_switches) | `LOG_REFLECTED_STRUCTS OFF`: what one image switches off in its log, and what a struct looks like then | none |
| 181 | [custom_formatter](examples/181_custom_formatter) | remote_fmt formatters for an application's own types, four ways | none |
| 207 | [log_window](examples/207_log_window) | every kind of line the printer's window draws, and a flood it has to keep up with | none |
| 217 | [metric_units](examples/217_metric_units) | metrics whose units come from their mp-units types, shown in the unit a person reads | none |
| 229 | [probe_line_numbers](examples/229_probe_line_numbers) | the printer through a Kvasir probe: numbered lines, checked on the PC to arrive once and in order | a Kvasir probe |
| 230 | [probe_profile](examples/230_probe_profile) | `kvasir_bench.py profile`: the core's program counter sampled from outside, ranked by function, checked against shares the image knows; `peek --until`: a wait the probe does by itself | a debug probe |

### Devices on the I2C and SPI engines

| # | Example | Shows | Hardware beyond the board |
|---|---|---|---|
| 47 | [i2c_bmp280](examples/47_i2c_bmp280) | `Kvasir::I2C::Device` (moved into kvasir_devices): a chip as a description, `Chips::Bmp280` | BMP280 / BME280 |
| 48 | [i2c_mpu6050](examples/48_i2c_mpu6050) | `Chips::Mpu6050`: 50 samples a second, tilt from the accelerometer | MPU-6050 |
| 241 | [stale_sensor](examples/241_stale_sensor) | `staleAfter`: a sensor that answers but has nothing new any more is not valid past a limit, said once, and brought up again until it measures; on a simulated bus | none |
| 49 | [i2c_mcp9808](examples/49_i2c_mcp9808) | `Chips::Mcp9808` with a **new** `Limits` write group: alert flags in every sample | MCP9808 |
| 50 | [i2c_rtc](examples/50_i2c_rtc) | `Chips::Ds1307` / `Ds3231`: the time read, and set from the build when stopped | DS1307 / DS3231 |
| 51 | [i2c_ht16k33](examples/51_i2c_ht16k33) | **new** `Chips::Ht16k33`: a write-only chip, four seven-segment digits | HT16K33 backpack |
| 52 | [i2c_lcd1602](examples/52_i2c_lcd1602) | **new** `Chips::Lcd1602`: an HD44780 behind a PCF8574, a row per transaction | LCD1602 I2C module |
| 53 | [i2c_gps](examples/53_i2c_gps) | **new** `Chips::Pa1010d` + `Nmea`: a byte-stream chip, PMTK commands, GGA / RMC parsed | PA1010D |
| 247 | [i2c_ktd2026](examples/247_i2c_ktd2026) | `Chips::Ktd2026`: an RGB LED that blinks and breathes by the part's own flash timer and ramps | KTD2026 with an RGB LED |
| 77 | [uart_gps](examples/77_uart_gps) | **new** `Kvasir::Gnss::Nmea` / `Ubx` on a UART: byte-by-byte `push`, `abandon()` on an overrun, UBX-NAV-PVT enabled by `Ublox::cfgMsg` | a GNSS module on TX/RX |
| 54 | [spi_bme280](examples/54_spi_bme280) | `SPI::Device` - the I2C chip-description engine on the queued SPI master - with `Chips::Bme280` and `Chips::Mpu9250`: two devices, two chip selects, their own modes and clocks on one bus | BME280 + MPU-9250 (SPI) |
| 55 | [spi_max7219](examples/55_spi_max7219) | **new** `SPI::Max7219`: eight seven-segment digits, a shadow of the registers | MAX7219 module |
| 56 | [spi_flash](examples/56_spi_flash) | **new** `SPI::NorFlash`: JEDEC id, erase, program, read back | W25Q or any SPI NOR flash |
| 240 | [sd_card](examples/240_sd_card) | `SPI::SdCard`: a microSD card in SPI mode, brought up again by the driver whenever it goes, with the card's own CRC check on (CMD59) and the result of every write asked for (CMD13) | a microSD breakout |
| 79 | [spi_display_pack](examples/79_spi_display_pack) | `St7789::Panel` over `Display::SpiDcsBus`: a DCS panel on the queued SPI master, D/C inside one chip select, fills as repeated 16-bit frames | Pimoroni Pico Display Pack |
| 139 | [epaper_recovery](examples/139_epaper_recovery) | `Display::Ssd1680` on `Display::SpiDcsBus` (the one display transport, commands queued): a lowerCamel panel config, a failure on a scripted BUSY line (no panel fitted) logged once and counted, the reset and bring-up again `retryAfter` later by the driver itself, the pause doubling while it keeps failing | none |
| 105 | [bus_cancel](examples/105_bus_cancel) | `queueFeatures`: queued I2C and SPI requests cancelled by ticket, and requests with a deadline | none |
| 120 | [i2c_direct_ops](examples/120_i2c_direct_ops) | a device driven on its own, through the engine's table and through direct calls: the same result | TCA9548A |
| 148 | [spi_client](examples/148_spi_client) | `SPI::ChipSelect` and `SPI::OneFrame`: what a driver on the queued SPI master is made of | none |
| 171 | [i2c_bridge](examples/171_i2c_bridge) | `I2C/Bridge.hpp`: parts behind a buffer or an isolator that is not always on | TCA9548A, BH1750, VEML6030, HTU21D-F |
| 172 | [i2c_bridge_switched](examples/172_i2c_bridge_switched) | bridges the engine switches itself: an exclusive group, a gated part in front, an enable on another part's output | TCA9548A, RV-8803, HTU21D-F, BH1750, MCP23017, VEML6030 |
| 183 | [fault_backoff](examples/183_fault_backoff) | `faultBackoff`: how long a device that keeps failing pauses, measured on a simulated bus | none |
| 212 | [i2c_read_back](examples/212_i2c_read_back) | `readBackInterval`: every write group read back, a part that lost its registers configured again | none |
| 223 | [i2c_ina238_or_228](examples/223_i2c_ina238_or_228) | `Ina238Or228`: one description for a board that takes either of two power monitors | INA238 or INA228 breakout |

### The radio (Pico 2 W)

| # | Example | Shows | Hardware beyond the board |
|---|---|---|---|
| 73 | [wifi_blink](examples/73_wifi_blink) | the LED behind the CYW43439: the radio brought up over its PIO SPI, `eth.led()` | none |
| 74 | [wifi_scan](examples/74_wifi_scan) | `start_scan()` / `scan_results()`: the networks around, strongest first | none |
| 75 | [wifi_access_point](examples/75_wifi_access_point) | `start_ap()` + `net::DhcpServer`: the board as a network, with an echo on port 7 | a phone to join it |
| 76 | [wifi_roam](examples/76_wifi_roam) | the radio roams between access points; the station announces itself again (`health().roams`, `attachmentChanges`); a station that gets no DHCP reply joins again (`health().dhcpSilenceRejoins`) | a network of several access points |

With `-DEXAMPLES_BOARD=pico2_w` (or `pico_w`) the net examples run over the radio instead of the W5500: they
join the network stored on the board ("The radio's network" below).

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
tests/                     the host tests of Units.hpp and WifiNetwork.hpp, and the scan of every example's loop
                           (scripts/check_loops.py: it runs the main-loop entries of its Startup list) (`just test`)
examples/<name>/main.cpp   the example: its PinConfig, driver configs, Startup list and main()
examples/<name>/README.md  what it does, wiring, expected log
PIO programs (22, 36, 37, 39, 40) are written in C++ with chip/rp_common/pio/Asm.hpp
doc/pico-examples-gap-analysis.md what pico-examples has that this tree does not, and the plan
doc/sdk-coverage.md        which example shows which SDK / chip facility, and which facilities none does
CMakeLists.txt             add_example(<name> [GFX] [RAM_ONLY] ...): four variants per example,
                           umbrella targets
justfile                   the six boards' configure lines, build-all (the pass condition), cycle / readlog,
                           sizes, test, format-check, warnings-audit
devcycle.sh / readlog.sh   flash one example through its log printer, which stays / show its log
kvasir-probe.sh            what the two do: kvasir_bench.py on the probe the tree names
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

`gfx` is the optional one: without its checkout the examples that draw (17, 18, 20, 30) are left out of the tree. The
configure says which it skipped, and everything else builds as usual. The SDK, the chip package and kvasir_devices are
required.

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
`chip_rp2350/`, the layout of the template's "Option 3"):

```bash
env CC=clang CXX=clang++ cmake -S . -B build -DKVASIR_ROOT=/path/to/Kvasir_SDK \
    -DUSE_FORCE_FETCH=ON -DJLINK_PROBE="<your J-Link>"     # the probe name is optional
cmake --build build --target all_release_log -j        # every example, one variant
cmake --build build --target 05_pwm_fade -j            # one example, all four variants
cmake --build build --target 05_pwm_fade_debug         # one executable
```

The board is a CMake option: `-DEXAMPLES_BOARD=feather_rp2350` (default),
`-DEXAMPLES_BOARD=pico2_w5500` (a Pico 2 on the c001 breakout with the W5500 on SPI0, the
board wiznet_playground runs on), `-DEXAMPLES_BOARD=pico2_w` (a Pico 2 W, its radio as the
link; the network it joins is stored on the board, "The radio's network" below), and
the two RP2040 boards `-DEXAMPLES_BOARD=pico` (a Pico on the same breakout with the W5500) and
`-DEXAMPLES_BOARD=pico_w` (a Pico W, its radio as the link). `-DEXAMPLES_BOARD=rp2350b` is not
a product board but a bare 80-pin RP2350B, the one chip here with GPIO 30..47.
`common/boards/` has the six board headers; every example builds for each, except the four
`wifi_*` ones (the two radio boards only), `76_ws2812_gpio37` (`rp2350b` only) and those the tables call RP2350 only
or RP2040 only.

The RP2040 boards build against the `chip_rp2040` package (a sibling checkout of
`chip_rp2350`; its `src/chip/rp_common` is linked to the RP2350 package's for now) at 125 MHz.
An example whose block the RP2040 does not have (`RP2350_ONLY` in `CMakeLists.txt`: the TRNG, SHA-256, the OTP, the
QMI ...) is not in their trees. 14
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
| `sanitize` | `-Oz` | yes | UBSan (minimal runtime): a hit is logged and counted, and the program goes on ([244](examples/244_sanitizer_report)) |

`scripts/configure.sh` and `scripts/build.sh` are the same lines with the justfile's variables
(`KVASIR_ROOT`, `CHIP_ROOT`, `EXAMPLES_BOARD`, `BUILD_TARGET`, defaulting to the sibling
checkouts, the Feather and `all_release_log`) for a shell without `just`, the dev container
(`.devcontainer/`, `scripts/container.sh`, `docker_build` as the build directory; see the
[template's README](https://github.com/kvasir-io/rp2350_template#readme) for that setup) and CI:
`.github/workflows/build.yml` builds every example for all six boards, `release_log`, and fails
on any compiler diagnostic.

## The radio's network

Which network a radio board (Pico 2 W, Pico W) joins is no build setting: a name and a passphrase in a build option
end up in the build files, in every compile line and in the image. The examples read both from two sectors of the
board's flash at every boot. They get there once per board, from a file only you can read. Make it private first,
then write it in an editor - an `echo` would leave the passphrase in your shell's history:

```bash
touch ~/my_wifi.conf && chmod 600 ~/my_wifi.conf
```

```
WIFI_SSID=<the network's name>
WIFI_PASSPHRASE=<its passphrase; empty for an open network>
```

A value is taken as it stands up to the end of its line: no quotes.

```bash
just board=pico2w wifi-settings ~/my_wifi.conf         # stores it through the board's probe and resets the board
cmake --build build_pico2w --target flash_wifi_settings # the same without just: the file EXAMPLES_WIFI_CREDENTIALS names
```

The tree keeps the file's path (`EXAMPLES_WIFI_CREDENTIALS`, by default `~/.config/kvasir/wiznet_wifi.conf`), never
what is in it, and nothing here prints a value; only the radio driver's own debug line names the network it joins
(`cyw43: joining "..."`, never the passphrase), so look before you pass a log on. A log printer that runs on a Kvasir
probe holds it: end the printer first.

The next boot of any example joins: no rebuild, and flashing another example leaves the two sectors alone. Storing
replaces both sectors: an access point's network another firmware kept there (`AP_SSID`, `AP_PASSPHRASE`) stays only
if the file names it too. A chip erase and `72_ram_only_nuke` take them along; store the network again then. A board
without one says so and runs on without a link:

```
wifi: no network stored on this board, it joins none - `cmake --build <tree> --target flash_wifi_settings` stores yours
```

The cell and its place - the sectors 0x1FB000 and 0x1FC000 of the flash - are `kvasir_devices`' definition
(`Kvasir::CYW43::StoredNetworks`), so any firmware that keeps its networks there finds what was stored here, and the
other way round. The flash is no secret store: whoever has the board can read it.

## Flash and watch the log

With a J-Link on the Feather's SWD connector:

```bash
./devcycle.sh 01_blink            # flash 01_blink_release_log through its log printer, headless; it stays
./readlog.sh 01_blink 100         # the last 100 lines it has
./devcycle.sh 14_multicore debug  # another variant
```

or the CMake targets directly: `cmake --build build --target flash_01_blink_release_log`
and `cmake --build build --target log_01_blink_release_log` (the interactive printer).

With a Kvasir debug probe instead of the J-Link the tree says so once - `-DKVASIR_DEBUG_PROBE=usb` at configure
(`usb:<serial>`, `net`, `net:<name or serial>`, `host:<address>[:<port>]`), `just set-probe usb` (`just set-probe
jlink` puts it back), or `debug_probe=usb` in front of any recipe (`just debug_probe=usb cycle 01_blink`): the tree's
cache is the record, a wish is applied to it - new tree or not - and said, and `just reconfigure` keeps the tree on
its probe. The same lines then work:
`flash_<target>`, `reset` and `log_<target>` go through the probe. On either probe `./devcycle.sh` hands the cycle to
`kvasir_bench.py cycle` (the image flashed through the target's printer, which stays and is not stopped to be read),
and `./readlog.sh` shows the lines from that printer's history. One example on a probe of its own:
[121_own_probe](examples/121_own_probe).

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
