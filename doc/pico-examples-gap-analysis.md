# pico-examples coverage: what Kvasir has, what is missing, and a plan

2026-09-06. The question: what would it take for `test_examples` to cover everything in
`~/repos/pico-examples`? This is the analysis and the plan. Section 5 records which items were
chosen on 2026-09-06 and their status; the example numbers of the plan are kept, so the
numbering has gaps where an item was not chosen.

Terms: "example only" means the SDK, the chip layer and the device repos already have what the
example needs, and the work is the example's `main.cpp` and README. "Chip", "SDK", "devices",
"net" or "gfx" means code in `~/repos/chip`, `~/repos/Kvasir_SDK`, `~/repos/kvasir_devices`,
`~/repos/net` (the stack and its link drivers) or `~/repos/gfx` (the library and its display
drivers) first. Line counts are estimates of new code, comments included.

## 1. Already covered by 01..31

| pico-examples | test_examples |
|---|---|
| blink, blink_simple, picoboard/blinky | 01_blink |
| hello_world/serial, hello_world/usb | 02_hello_log (RTT), 25_usb_serial |
| gpio/hello_gpio_irq | 03_gpio_input, 04_gpio_irq |
| pwm/hello_pwm, pwm/led_fade | 05_pwm_fade (`PWM_Timer` is the wrap interrupt led_fade uses) |
| adc/hello_adc, onboard_temperature, dma_capture, microphone_adc, read_vsys | 06_adc, 24_adc_dma_capture (VSYS is A3 on a Pico) |
| uart/hello_uart | 07_uart_echo |
| i2c/bus_scan, i2c/ssd1306_i2c | 08_i2c_scan, 17_oled_hello |
| spi/spi_dma | 09_spi_loopback |
| timer/hello_timer, periodic_sampler, timer_lowlevel | 10_timer_clock, 23_timer_alarm |
| watchdog/hello_watchdog | 11_watchdog |
| dma/hello_dma, dma/channel_irq | 12_dma_memcpy, 24_adc_dma_capture (re-arm from the callback) |
| pio/ws2812, pio/pio_blink, pio/hello_pio | 13_ws2812_neopixel, 22_pio_blink |
| multicore/hello_multicore, multicore_doorbell, multicore_runner, multicore_runner_queue, multicore_fifo_irqs | 14_multicore (TaskQueue is the runner; `Sio::Fifo` / `FifoIsr` exist for the FIFO forms) |
| flash/program | 15_flash_eeprom (`Flash::eraseAndWrite` underneath) |
| system/unique_board_id | 25_usb_serial (`Kvasir::serialNumberString()`) |
| reset/hello_reset | every Startup list (RESETS per peripheral) |
| pio/onewire | 21_onewire_ds18b20 (bit-banged, not PIO) |
| pico_w/wifi/tcp_server, tcp_client, udp_beacon, ntp_client, httpd | 28, 31, 27, 30, 29 (over a W5500, not the radio) |
| status_led | 13 (a NeoPixel) |

## 2. Missing, by what has to exist first

### 2a. Chip layer (`~/repos/chip/src/chip/rp_common`)

| pico-examples | What is missing | Where | Lines |
|---|---|---|---|
| pwm/measure_duty_cycle | PWM slice in counter mode: `CSR.DIVMODE` level / rising / falling, reading `CTR`, the B pin as input. `Kvasir::PWM::Counter<Pin, Config>` next to `PWM` and `PWM_Timer`. | pwm.hpp | 150 |
| uart/uart_advanced | CTS/RTS: `GetCtsPinConfig` / `GetRtsPinConfig` exist but `initStepPinConfig` only wires TX and RX; hardware flow control (`UARTCR.ctsen/rtsen`), the FIFOs (`fen`, commented out) and the receive timeout interrupt. | UART.hpp | 60 |
| dma/sniff_crc | the sniffer knows CRC-16 only (`static_assert(type == crc16)`); CRC-32, reversed and inverted forms, a seed. | DmaCrc.hpp (was CRC.hpp) | 40 |
| dma/control_blocks | `chain_to` is fixed to the channel itself. A control-block list (a second channel reprogramming the first from a table of `{read, write, count, ctrl}`) as `Dma::chain<A, B>(blocks)`. | DMA.hpp | 120 |
| pio/logic_analyser, uart_rx_intr, and every RX-side PIO program | PIO interrupts: the state-machine IRQ flags and the RX-not-empty / TX-not-full lines to the NVIC (`Kvasir::Pio::Irq<Instance, Line, ...>`); one program shared by several state machines (today each `StateMachine` provides its instruction slots, so two on one program is a double provide); `jmp_pin`, `out_sticky`, `mov status` in the config. | PioStateMachine.hpp | 180 |
| i2c/slave_mem_i2c | I2C target (slave) mode: `IC_CON.master_mode/slave_disable`, `IC_SAR`, the RD_REQ / RX_FULL / STOP_DET interrupts, a callback per byte. `Kvasir::I2C::I2CSlave<Config, Clock>`. | I2C.hpp (new I2CSlave.hpp) | 250 |
| spi/spi_master_slave | SPI slave mode: `SSPCR1.ms` is cleared unconditionally; `sod`, and a receive path that does not clock. `SPISlaveBehavior`. | SPI.hpp | 150 |
| clocks/hello_gpout | a clock on a GPIO: `CLK_GPOUTn` (GPIO 21, 23, 24, 25) with source and divider, as a Startup peripheral that claims the pin. `Kvasir::Clocks::Output<Pin, Source, Div>`. | clock_config.hpp | 80 |
| clocks/hello_resus | the resuscitation of clk_sys: enable, timeout, the `clocks` interrupt and a callback. | clock_config.hpp | 60 |
| clocks/hello_48MHz, detached_clk_peri | a run-time system clock change. Conflicts with the compile-time clock tree every driver is checked against (`ClockSettings::Provides`); doable as "detach clk_peri so a UART survives a clk_sys change", but the honest answer is that Kvasir fixes the clock at build time on purpose. **Propose: document, do not implement.** | | 0 |
| system/rand | the TRNG block (0x400f0000): `Kvasir::Trng` with a blocking `next()` and a Startup entry; then `Entropy.hpp` uses it instead of the ring oscillator. | new Trng.hpp | 80 |
| sha/sha256 | the SHA-256 block: `Kvasir::Sha256` fed by `write()` or by DMA (`DmaTrigger`), `digest()`. | new Sha256.hpp | 120 |
| interp/hello_interp | the SIO interpolators (two per core, lane configuration, `peek`/`pop`, the clamp and blend modes). `Kvasir::Sio::Interp<N>`. | Sio.hpp | 150 |
| rtc/hello_rtc, rtc_alarm, rtc_alarm_repeat | the RP2350 has no RTC; the POWMAN always-on timer is its replacement (64-bit ms, an alarm, runs from the crystal or the LPOSC). `Kvasir::Powman::AonTimer` with `set`, `get`, `Alarm<&F>` (the `powman_timer` interrupt). | new Powman.hpp | 150 |
| picoboard/button | BOOTSEL as an input: read the QSPI CS pad with XIP disabled, from RAM (`Flash::XipDisabler` exists). `Kvasir::bootselPressed()`. | XipControl.hpp | 40 |
| system/hello_double_tap | reset-twice-into-BOOTSEL: the bootrom's double-tap flag in the watchdog scratch / POWMAN, armed for a window after boot. | chip_reset.hpp | 40 |
| flash/cache_perfctr | XIP_CTRL hit/access counters. | flash.hpp | 40 |
| flash/xip_stream | the XIP streaming FIFO with a DMA channel. | flash.hpp | 100 |
| flash/ssi_dma | RP2040 SSI; on the RP2350 the QMI direct mode. | new Qmi.hpp | 150 |
| flash/partition_info, runtime_flash_permissions | the bootrom's `get_partition_table_info` and `flash_runtime_to_storage_addr` (exists), the picobin partition table (picobin.hpp has the block writer), `explicit_buy`. | BootInfo.hpp, Rom.hpp | 150 |
| flash/nuke | a NO_FLASH image that runs from RAM: the SDK's `common_ram_only.ld` exists; a `RAM_ONLY` option in `kvasir_executable_variants` and a UF2 with the right family id. | Kvasir_SDK cmake | 40 |
| otp/hello_otp | OTP rows through the bootrom (`otp_access`), ECC and raw, page locks (`read_otp_page_locks` exists). | Otp.hpp, BootInfo.hpp | 100 |
| bootloaders/uart | booting a second RP2350 over UART (the bootrom's UART boot, a UF2 streamed as the boot image). Example-sized once UART flow control exists. | | 150 |
| hstx/dvi_out_hstx_encoder | the HSTX: the command expander, the TMDS encoder, the shift register, a DMA channel feeding it, the pins (GPIO 12..19). `Kvasir::Hstx::Dvi<Config>` producing 640 x 480 at 60 Hz from an RGB332 / RGB565 framebuffer, and a `gfx::Display` over it so the drawing library draws on a monitor. The Feather RP2350 *with HSTX* has the DVI connector for it. | new Hstx.hpp | 350 |
| hstx/spi_lcd | the HSTX as a fast SPI/QSPI output for an LCD (the ST7789 the PIO example drives), the same block in a different mode. | Hstx.hpp | 120 |
| gpio/dht_sensor | a bit-banged single-wire sensor with microsecond timing: example only, but the input-capture pattern (edge times from a `GpioIrq` and the TIMER) is what it teaches. | | 120 (example) |

### 2b. kvasir_devices (sensors, SPI devices) and net (the clients)

| pico-examples | What is missing | Lines |
|---|---|---|
| i2c/bmp280, lis3dh, mcp9808, mma8451, mpl3115a2, mpu6050, pcf8523, ht16k33, lcd_1602, pa1010d | The chip-description engine in `~/repos/i2c_testing/src/i2c` (`Kvasir::I2C::Device` running `Chips::Bmp280`, `Lis3dh`, `Mcp9808`, `Mpu6050`, `Ds1307` and 33 more) is exactly what these want and lives in a test repo. **Move it into kvasir_devices** (`Kvasir/Devices/I2C/`, with its host tests); add descriptions for MMA8451, MPL3115A2, PCF8523, HT16K33 (a 16-segment LED driver: writes only), the HD44780 behind a PCF8574 (lcd_1602: a write-only "command" chip), and a PA1010D (NMEA over I2C: a byte stream, not registers, so a small driver of its own). | move + 400 |
| spi/bme280_spi, mpu9250_spi, max7219 (x2), spi_flash | An SPI register-device base the way `I2CDeviceBase` is one for I2C (chip select, a transaction queue on `SPIQueued`, the same parked/probed presence handling), then BME280, MPU9250, MAX7219 (a display driver: 8x7-segment and 32x8 matrix) and a generic SPI NOR flash (JEDEC id, read, page program, sector erase). `Max31865` / `ADS8675` in kvasir_devices are the ad-hoc form today. | 300 + 4 x 80 |
| pico_w/wifi/mqtt | in net: an MQTT 3.1.1 client on `TcpClient`: connect, publish, subscribe, ping, QoS 0 and 1. | 450 |
| pico_w/wifi/http_client | in net: an HTTP/1.1 client on `TcpClient`: one request, status line, headers, a body streamed to a callback; `HttpText` has the parsing. | 250 |
| pico_w/wifi/iperf | the sink/source services in wiznet_playground *are* an iperf-like pair; an `iperf2`-compatible server is a framing detail on top. | 150 |
| uart/lcd_uart, gpio/hello_7segment | example only (a UART-driven LCD, seven GPIO outputs). | 2 x 80 (examples) |

### 2c. Boards

| pico-examples | What is missing | Lines |
|---|---|---|
| pico_w/wifi/* (blink, wifi_scan, access_point, and the net examples over the radio) | a third board header, `pico2_w`: the CYW43 on its PIO SPI (`Cyw43PioSpi`, `Cyw43Raw` in `kvasir/Net/drivers/Cyw43`, hardware-verified in wiznet_playground), the LED on WL_GPIO0. `common/Net.hpp` then picks `Eth` per board, and 26..31 run over WiFi unchanged; three radio-only examples (blink through the radio, scan, access point with the DHCP server) on top. Credentials through the API, never in a config. | 200 + 3 examples |

### 2d. Out of scope, and why

| pico-examples | Why not |
|---|---|
| usb/host | no USB host stack; a port is a project of its own (>2000 lines). The device side has CDC, bulk and reset mixins; `usb/device` and `usb/dual` are examples on those. |
| pico_w/bt/* | no Bluetooth stack (btstack is GPL-ish licensed and 100 kLOC). |
| pico_w/wifi/tls_client, http_client_verify, ota_update | no TLS (no mbedtls); OTA needs the partition-table work in 2a first and a bootloader design. |
| encrypted/*, bootloaders/encrypted, sha/mbedtls_sha256 | mbedtls and the RP2350's encrypted-boot flow: security-sensitive work that should not be an example first. |
| freertos/* | Kvasir is a polling model by design; no RTOS. |
| universal/* | RISC-V / dual-architecture images; Kvasir is Cortex-M only. |
| dcp/hello_dcp | the double-precision coprocessor is used by the compiler through the runtime; hand-written DCP assembly teaches nothing Kvasir. |
| divider/hello_divider, rtc/* (as an RP2040 RTC) | RP2040 only. |
| binary_info/* | picotool's `bi_ptr` variables. picobin.hpp writes blocks; a "configurable binary" feature is a picotool workflow, not a firmware one. Could be a later addition (100 lines) if picotool integration is wanted. |
| system/narrow_io_write, boot_info | a register-semantics demo (the SDK's register layer makes the point differently) and the bootrom's sys_info (`get_sys_info` exists; example-sized, low value). |

## 3. The plan

Four phases, each buildable and reviewable on its own. Every item lands as chip / devices
code plus one example plus its README, warning-free in all four variants on both boards.

### Phase 1: small chip-layer gaps (about 1,100 lines, 12 examples)

1. PWM counter mode: `PWM::Counter`, example `32_pwm_measure_duty` (drives one slice, measures with another).
2. UART flow control and FIFOs, example `33_uart_flow_control` (CTS/RTS to a USB-serial adapter).
3. CRC-32 in the sniffer and DMA control blocks, examples `34_dma_crc32`, `35_dma_control_blocks` (a chained UART transmit).
4. PIO interrupts and shared programs, `jmp_pin` / `out_sticky`, examples `36_pio_uart_tx`, `37_pio_uart_rx` (interrupt driven), `38_pio_logic_analyser` (RX FIFO by DMA while a PWM drives the pins), `39_pio_quadrature_encoder`, `40_pio_squarewave`.
5. TRNG driver, `Entropy.hpp` on it, example `41_trng` (and 26..31 seeded from it).
6. Clock output and resuscitation, examples `42_clock_gpout`, `43_clock_resus`.
7. BOOTSEL as a button and double-tap reset, folded into `25_usb_serial` and `03_gpio_input` (a second button on the Pico), plus `44_double_tap_bootsel`.
8. I2C slave, SPI slave, examples `45_i2c_slave_memory`, `46_spi_master_slave` (SPI0 to SPI1 on one board).

### Phase 2: devices (about 1,400 lines plus a move, 10 examples)

1. Move the I2C chip-description engine from i2c_testing into kvasir_devices with its host tests; the 38 descriptions come with it. Examples `47_i2c_bmp280`, `48_i2c_mpu6050`, `49_i2c_mcp9808` (alerts), `50_i2c_rtc` (DS1307/PCF8523 with the SNTP clock of 30 setting it).
2. New descriptions: MMA8451, MPL3115A2, HT16K33 (`51_i2c_ht16k33`), HD44780 over PCF8574 (`52_i2c_lcd1602`), PA1010D (`53_i2c_gps`).
3. `SPIDeviceBase` and four devices: BME280 (`54_spi_bme280`), MPU9250, MAX7219 (`55_spi_max7219`), SPI NOR flash (`56_spi_flash`).
4. MQTT and HTTP clients on `TcpClient`: `57_net_mqtt`, `58_net_http_client`; an iperf2 server `59_net_iperf`.
5. Example-only: `60_gpio_7segment`, `61_gpio_dht`, `62_uart_lcd`.

### Phase 3: larger chip blocks (about 1,300 lines, 8 examples)

1. HSTX DVI output with a `gfx::Display` over the framebuffer: `63_hstx_dvi` (the gfx library on a monitor from the Feather's DVI connector); HSTX SPI LCD `64_hstx_spi_lcd`.
2. SHA-256: `65_sha256` (a buffer by CPU, a flash region by DMA).
3. SIO interpolators: `66_interp` (texture-style address generation, a blend).
4. POWMAN AON timer as the RTC: `67_aon_timer`, `68_aon_alarm` (wake on alarm, with 30's SNTP setting it).
5. Flash: XIP counters and stream, QMI direct, partition table: `69_flash_xip_perf`, `70_flash_partitions`; OTP: `71_otp`.
6. NO_FLASH images: `RAM_ONLY` in the SDK's CMake, `72_ram_only_nuke`.

### Phase 4: the radio board (about 200 lines, 3 examples, and 26..31 over WiFi)

1. `pico2_w` board header, `Net.hpp` selecting `Cyw43Raw` for it, 26..31 building for it.
2. `73_wifi_blink` (the LED behind the radio), `74_wifi_scan`, `75_wifi_access_point`.

Order of value, if only one phase happens: phase 1 (it closes the chip-layer holes that the
pico-examples tree makes visible), then the engine move in phase 2 (it turns 38 tested
chip descriptions into usable drivers), then HSTX DVI in phase 3 (the one thing the Feather
*with HSTX* is for).

## 4. What each phase needs from the bench

- Phase 1: the Feather, a USB-serial adapter with CTS/RTS, a jumper or two, an encoder.
  The PIO UART examples loop back to the hardware UART on the same board.
- Phase 2: the sensors named (the bench has a BH1750 and a VEML6030 today; the rest are
  build-verified only until parts arrive), a MAX7219 module, an SPI flash breakout, an MQTT
  broker on the LAN.
- Phase 3: a DVI monitor and the Feather's DVI adapter; an ST7789 LCD.
- Phase 4: a Pico 2 W.

## 5. What was chosen (2026-09-06), and implemented the same day

Chosen, with the modifications made when choosing; every item below is implemented, builds
warning-free in all four variants on the Feather, the Pico 2 + W5500 and the Pico 2 W, and
has its README. Nothing has been run on hardware yet:

- 1.1 PWM counter mode, 32_pwm_measure_duty
- 1.2 UART FIFOs only (no CTS/RTS), 33_uart_fifo
- 1.3 CRC-32 sniffer + DMA control blocks, 34_dma_crc32, 35_dma_control_blocks
- 1.4 PIO interrupts, shared programs, jmp_pin / out_sticky; 36_pio_uart_tx, 37_pio_uart_rx,
  39_pio_quadrature_encoder, 40_pio_squarewave (38_pio_logic_analyser dropped)
- 1.5 TRNG, 41_trng
- 1.6 clock GPOUT + resus, 42_clock_gpout, 43_clock_resus
- 2.1 the I2C chip-description engine into kvasir_devices; 47_i2c_bmp280, 48_i2c_mpu6050,
  49_i2c_mcp9808, 50_i2c_rtc
- 2.2 MMA8451, MPL3115A2, HT16K33, HD44780/PCF8574, PA1010D; 51_i2c_ht16k33, 52_i2c_lcd1602, 53_i2c_gps
- 2.3 SPIDeviceBase + BME280, MPU9250, MAX7219, SPI NOR flash; 54_spi_bme280, 55_spi_max7219, 56_spi_flash
- 2.4 iperf2 server only, 59_net_iperf (MQTT and HTTP clients dropped)
- 3.2 SHA-256, 65_sha256
- 3.4 POWMAN AON timer, 67_aon_timer, 68_aon_alarm
- 3.5 flash XIP counters / stream, QMI direct, partition table, OTP; 69_flash_xip_perf,
  70_flash_partitions, 71_otp
- 3.6 RAM-only images, 72_ram_only_nuke
- 4.1 pico2_w board header, Net.hpp on the CYW43 driver, 26..31 over WiFi
- 4.2 73_wifi_blink, 74_wifi_scan, 75_wifi_access_point

After the plan, outside its numbering:

- 44_frequency_counter (`Clocks::FrequencyCounter`, the clock block's counter that 43's resus
  repair is verified with; the number 44 had been 1.7's `44_double_tap_bootsel`, which was not
  chosen)
- 76_ws2812_gpio37 (2026-09-09, with the `rp2350b` tree: the PIO GPIO window on a pin above 31,
  the RP2350B being the only chip here that has one)

Not chosen: 1.7, 1.8, 2.5, 3.1, 3.3, and the MQTT / HTTP clients of 2.4. The numbers they
would have taken stay unused, so that the plan and the tree can be read side by side:

| Number | Would have been | Plan item | Why it is not there |
|---|---|---|---|
| 38 | 38_pio_logic_analyser | 1.4 | dropped when 1.4 was chosen (the RX FIFO by DMA while a PWM drives the pins) |
| 45 | 45_i2c_slave_memory | 1.8 | 1.8 (I2C slave, SPI slave) not chosen |
| 46 | 46_spi_master_slave | 1.8 | 1.8 not chosen |
| 57 | 57_net_mqtt | 2.4 | the MQTT client of 2.4 dropped; only the iperf2 server (59) was taken |
| 58 | 58_net_http_client | 2.4 | the HTTP client of 2.4 dropped |
| 60 | 60_gpio_7segment | 2.5 | 2.5 (example-only items) not chosen |
| 61 | 61_gpio_dht | 2.5 | 2.5 not chosen |
| 62 | 62_uart_lcd | 2.5 | 2.5 not chosen |
| 63 | 63_hstx_dvi | 3.1 | 3.1 (HSTX) not chosen |
| 64 | 64_hstx_spi_lcd | 3.1 | 3.1 not chosen |
| 66 | 66_interp | 3.3 | 3.3 (SIO interpolators) not chosen |

The document gives no reason beyond "not chosen" for 1.7, 1.8, 2.5, 3.1 and 3.3; 44 was reused
(above) and no other unused number has been.

## 6. The RP2040 (2026-09-06, evening)

The same sources build for a Raspberry Pi Pico (`-DEXAMPLES_BOARD=pico`, W5500 on the c001
breakout) and a Pico W (`pico_w`), against the `chip_rp2040` package. pico-examples' `rtc/*`
are covered by 67/68 on `Kvasir::Rtc` there. Not on the RP2040, because the block does not
exist: 41 (TRNG), 65 (SHA-256), 70 (QMI, partition table), 71 (OTP). 14 was first left out
(SIO doorbells) and has since gained an SIO FIFO branch, so it builds and runs there.
Build-verified only; no RP2040 board has run any of it yet.
