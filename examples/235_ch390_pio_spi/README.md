# 235_ch390_pio_spi

A WCH CH390 (an SPI Ethernet controller; here an Olimex UEXT-CH390 module, a CH390D, on the board's Ethernet-module
pins `Pin::eth_sck/mosi/miso/cs`) on `Kvasir::SPI::PioSpiQueued` at **50 MHz**: three machine cycles a bit at the
RP2350's 150 MHz. The PL022 divides its clock by even numbers only, so from 150 MHz it makes 37.5 MHz and then
75 MHz - nothing at the CH390's typical 50 MHz (CH390 datasheet V1.8, 9.4.1 Table 9-5, T1: 50 typical, 72 MHz at
most). The PIO master runs `clk_sys / cyclesPerBit`, any count from 3 to 16. Builds on every RP2350 board, runs where
the module is plugged in.

## What it shows

- **`cyclesPerBit = 3`** in the PIO master's config: SCK low one machine cycle and high two (6.7 + 13.3 ns), MOSI
  changing with the falling edge, so it is set up 6.7 ns before the rising edge (T4: 3 ns) and held 13.3 ns after it
  (T5: 2 ns). `Spi::rateHz` (50 MHz) and `Spi::sampleLag` are checked by static_asserts, the hardware half against the
  queued core's contract `Kvasir::SPI::QueueHw`.
- **Where MISO is sampled**: the CH390 puts a bit out 2..6.5 ns after the falling edge (T6), the module's leads and the
  pads add to that both ways. The config states the round trip as the machine sees the pin
  (`misoRoundTripMin`/`Max`, 12..24 ns here - measured, see below; the estimate had been T6 plus 9..15 ns of
  leads, 11..22) and the
  master samples each bit during the next one at the cycle that round trip leaves inside the bit: at three cycles a
  bit only one exists, 4 cycles (26.7 ns) after the falling edge, good for a round trip from at least 8.7 to at most
  24.7 ns (chip_rp_common `tests/pio_spi_program_test.cpp` runs the program against this timing). A round trip
  outside that is a compile error naming it. Four cycles a bit (37.5 MHz) reads a longer one (up to 38 ns), never a
  shorter one: the earliest sample is always one machine cycle (6.7 ns at 150 MHz) after the next falling edge, so a
  round trip under 8.7 ns needs a faster clk_sys (250 MHz: one cycle is 4 ns).
- **`Spi::setup(mode3, 50 MHz)`**: the bus's one rate is the chip's typical clock; mode 3 (SCK idles high, DS 8.1).
- **One CS window a request**, through the request's `Lines`, as the CH390 driver (`Ch390Raw`) has it: a register
  access is a command byte and one data byte, a memory access a command byte and the burst.
- **Polled register accesses** (short requests run inside `submit()`): the identity (VID 1C00h, PID 9151h, CHIPR 2Bh;
  DS 5.22-5.24) and the eight multicast hash registers (MAR, 16h-1Dh, DS 5.17) written and read back with four
  patterns.
- **DMA writes**: 1514 bytes into the transmit memory (MWCMD, DS 5.47) from its start (MPTRCR.RST_TX, DS 5.40), and
  the chip's write address (MWRL/H, DS 5.48) moved by exactly 1514 - every byte clocked in.
- **DMA reads**: 1024 bytes of the receive memory (MRCMD, DS 5.44, from MRRL/H = 0C00h, DS 5.45) read twice by DMA and
  once in 4-byte polled requests - all three alike (reception is off after the reset, RCR.RXEN = 0, DS 5.6, so the
  memory stands still), and the read address moved by 1024. A bit sampled in its transition reads differently from
  pass to pass.
- **The chip's own count** of CS windows that ended inside a byte (ALNCR, DS 5.34) stays 0, and `Spi::overruns()` (a
  frame the machine stalled in, reported failed) does not move.

## Expected log

Every 2 s a round (Pico 2 W with the CH390 module, 2026-12-20: 11 rounds, `ok=88 fail=0`, overruns 0, UB 0):

```
235_ch390_pio_spi: the CH390 on PIO0 SM0, 50000000 Hz (3 cycles a bit), MISO sampled 4 cycles after the falling edge, CS GPIO17
CH390PIO|CHECK|identity 1c00 9151 rev 2b (polled)|ok
CH390PIO|CHECK|the 8 MAR registers written and read back, 4 patterns (polled)|ok
CH390PIO|CHECK|1514 bytes written by DMA, the write address moved by 1514|ok
CH390PIO|CHECK|1024 bytes read by DMA, the read address moved by 1024|ok
CH390PIO|CHECK|the same 1024 bytes read twice by DMA, alike|ok
CH390PIO|CHECK|the same 1024 bytes in 4-byte polled requests, alike|ok
CH390PIO|CHECK|ALNCR 0: no CS window ended inside a byte|ok
CH390PIO|CHECK|no frame stalled in the machine|ok
CH390PIO|DONE|ok=8|fail=0|transfers <n>|overruns 0
```

The CS pin is the board's (`Pin::eth_cs`: GPIO17 on the Pico boards). An identity read shifted by one bit tells the
round trip: VID high `0e` for `1c` (each bit read a bit late) is a round trip longer than 24.7 ns, `38` (each bit read
a bit early, the last one right) shorter than 8.7 ns. At three cycles a bit there is one sample cycle, so moving
`misoRoundTripMin`/`Max` cannot move it (it only refuses the build): a round trip is measured at more cycles a bit,
where several sample cycles exist - each one a rebuild with a round trip that picks it (`Spi::sampleLag`), the clean
ones bounding the real round trip. Measured that way on the Pico 2 W (2026-12-20, wiznet_playground at 250 MHz,
five cycles a bit, its ch390_ images on the PIO master): lags 6, 7 and 8 (24, 28, 32 ns) all clean under load - a bit is
valid from the round trip to the round trip plus 20 ns, so the round trip is 12..24 ns, inside what this example's
one sample cycle reads (8.7..24.7 ns). The 6.7 ns low phase is shorter than the half period of the chip's
72 MHz ceiling (6.9 ns); the datasheet gives no minimum high or low time, so this board run is what says whether the
chip takes it.
