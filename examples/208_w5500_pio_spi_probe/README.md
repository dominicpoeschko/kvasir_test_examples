# 208_w5500_pio_spi_probe

Can a PIO state machine be the W5500's SPI master faster than the PL022? On this board the PL022 read the W5500's
VERSIONR wrong at 50 MHz (wiznet_playground, 2026-08-04: 134 instead of 4, at 8 and 12 mA pad drive), so the wired
link runs at 41.67 MHz. The PL022 samples MISO at the rising edge; the W5500 drives MISO up to 5 ns after the falling
edge and holds it until the next one (TOV / TOH, W5500 datasheet 1.1.0, 5.5.4), and the trip from the SCK pad to the
chip and back adds to that. A PIO machine can take its sample anywhere in the bit. Pico 2 + W5500 only
(`EXAMPLES_BOARD=pico2_w5500`): it needs the chip on the eth_* pins.

## What it shows

- **An SPI mode 0 master as a PIO program** (PIO0 SM0, side-set SCK, `out` MOSI, `in` MISO, MSB first, autopull and
  autopush at 32 bits), in three loops: "early" and "late" (three cycles a bit, the `jmp` that closes the loop carries
  the rising edge, so no wrap), and "fast" (two cycles a bit, the program's wrap). Each is entered with
  `restartAt(ProbeProgram::offset(...))`; "late" is entered at its `out`, so a frame starts with a falling edge, not
  with a rising one under CS.
- **The sample point**: "early" samples MISO the cycle after the falling edge, "late" two cycles after it, "fast" on
  the rising edge's cycle - each with the input synchroniser on and bypassed. The synchroniser "adds two cycles of
  latency" (RP2350 datasheet 11.5.6.3); INPUT_SYNC_BYPASS belongs to the PIO instance, not the machine, so MISO's bit
  is switched at run time (`Register::atomic(set/clear(bit<16>(INPUT_SYNC_BYPASS::FULLREGISTER)))`).
- **Frames that never stall**: 16 bytes, four FIFO words each way, all pushed before the machine starts. A stalled
  `out` still drives its falling edge and a stalled `in` samples late, so a stall would move the sample point the test
  is about.
- **The rates from the divider at run time** (`setClockDiv<4.0 / 2.0 / 1.0>()`): 12.5 MHz (the baseline), 25 and
  37.5 MHz, 50 and 75 MHz at 150 MHz. 75 MHz is 6.7 ns high and low, above the chip's 6 ns minimum (TWH / TWL).
- **What the W5500 says back**: VERSIONR (0x0039, reads 4) 200 times, and a 264-byte pattern (runs of 0x00, 0xff,
  0x55, 0xaa and a mix) written into socket 0's TX buffer at 12.5 MHz and read back ten times in 12-byte frames. Each
  reply is lined up at the bit offset (0..2) with the fewest errors; the offset says which bit slot the sample landed
  in. A second pattern written at 50 MHz and read back at 12.5 MHz judges MOSI.

## Wiring

None beyond the board: the W5500 on GPIO16 (MISO), 17 (CS), 18 (SCK), 19 (MOSI), 20 (RSTn), as wiznet_playground's
HWConfig. The example resets the chip (RSTn low 1 ms, TRC >= 500 us; 5 ms for the PLL, TPL <= 1 ms) at each round.

## Expected log

A round at boot and every 10 s; measured on the board 2026-11-05 (sanitize, two rounds alike, 0 UB):

```
PIOSPI|a round every 10s
PIOSPI|12500 kHz|early sync|offset 1|version 200/200|bytes bad 0/2640|timeouts 0
PIOSPI|25000 kHz|early sync|offset 1|version 200/200|bytes bad 0/2640|timeouts 0|clean
PIOSPI|25000 kHz|early bypass|offset 1|version 200/200|bytes bad 0/2640|timeouts 0|clean
PIOSPI|25000 kHz|late sync|offset 1|version 200/200|bytes bad 0/2640|timeouts 0|clean
PIOSPI|25000 kHz|late bypass|offset 0|version 200/200|bytes bad 0/2640|timeouts 0|clean
PIOSPI|37500 kHz|fast sync|offset 1|version 200/200|bytes bad 0/2640|timeouts 0|clean
PIOSPI|37500 kHz|fast bypass|offset 1|version 200/200|bytes bad 0/2640|timeouts 0|clean
PIOSPI|50000 kHz|early sync|offset 2|version 200/200|bytes bad 0/2640|timeouts 0|clean
PIOSPI|50000 kHz|early bypass|offset 1|version 200/200|bytes bad 0/2640|timeouts 0|clean
PIOSPI|50000 kHz|late sync|offset 1|version 200/200|bytes bad 0/2640|timeouts 0|clean
PIOSPI|50000 kHz|late bypass|offset 1|version 200/200|bytes bad 0/2640|timeouts 0|clean
PIOSPI|75000 kHz|fast sync|offset 2|version 200/200|bytes bad 0/2640|timeouts 0|clean
PIOSPI|75000 kHz|fast bypass|offset 1|version 200/200|bytes bad 0/2640|timeouts 0|clean
PIOSPI|written at 50000 kHz, read at 12500|bytes bad 0/2640|clean
PIOSPI|VERDICT|fastest clean read: 75000 kHz|beyond the PL022's 41670: yes
```

What the offsets say: with the synchroniser bypassed, a sample 13.3 ns after the falling edge still sees the bit
before (50 MHz late bypass: offset 1), and at 25 MHz the bit has changed by 26.7 ns (late bypass: offset 0). So MISO
changes roughly 14-18 ns after the falling edge as the PIO sees it - the chip's 5 ns plus the pads and the wiring.
Every sample point here is a few ns away from that transition, so every one reads clean. Where the PL022 takes its
sample inside its own input path was not measured. At 250 MHz (wiznet_playground's clock) 62.5 MHz is four 4-ns cycles
a bit, and a sample ~1.5 bits after the falling edge leaves margin on both sides of the transition.
