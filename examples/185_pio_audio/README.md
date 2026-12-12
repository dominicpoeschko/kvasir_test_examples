# 185_pio_audio

The audio pair defender_display drives its ES8311 codec with, on a bare board and judged by the chip itself: a master
clock from a PIO machine (chip_rp_common `pio/ClockOut.hpp`) and an I2S transmitter fed by DMA from two buffers
(`pio/I2sOut.hpp`). An I2S master makes BCLK and LRCK; a second `I2sOut` in the slave role follows them on its own
data pin, as the RP2350 does when the codec is the master; a PIO machine on the other block samples LRCK and both data
lines on every BCLK rising edge (DMA into RAM); two PIO edge counters measure MCLK and LRCK over a TIMER gate. Every two
seconds one round of checks, one `AUDIO|CHECK` line each, then `AUDIO|DONE|ok=..|fail=..` (counts since boot). Both RP
chips.

## What it shows

- **`Pio::ClockOut<Pin, Config>`**: a square wave on any GPIO from two instructions (GPOUT reaches only GPIO 13, 15,
  21, 23, 24, 25: RP2350 datasheet 1.2.3, md l.996-1008; on the RP2040 only 21, 23, 24, 25, 1.4.3, md l.693-697).
  `AchievedHz` is the 16.8 divider as the machine is given it (`getDiv`), `ErrorPpm` its distance to `outputHz`, the
  tolerance checked at compile time. 6.144 MHz (defender_display's): exact on the Feather (150 MHz / (2 x (12 +
  53/256))), +64 ppm on the Pico (125 MHz, 10 + 44/256). Measured over a 1 s gate within 20 ppm of `AchievedHz` (it
  lands within about 1 ppm, the gate's own microsecond). `setEnabled(false)`: no edge in 100 ms; `true`: the rate
  back.
- **`Pio::I2sOut<Clock, Bclk, Lrck, Data, Dma, channel, priority, Config>` as master**: Philips I2S, 16 bits a slot,
  one 32-bit word a frame with the left slot in the high half, MSB first, LRCK changing one BCLK ahead of each slot's
  MSB - the decoder checks LRCK on every one of the 32 bits of ~159 frames. The `Fill` callback (a `StaticFunction`,
  here a captureless lambda around a function) writes a frame counter into the buffer that just went out, from the
  DMA interrupt; the decoded frames are consecutive across the four buffer swaps a capture spans (32 frames a buffer).
  `frames()`, `stop()` (no LRCK edge in 100 ms, `isRunning()` false) and `start()` again.
- **`start()` after `stop()` is a clean restart**: `stop()` leaves up to 8 frames in the master's joined TX FIFO and a
  part-sent one in its OSR. `start()` empties the FIFOs, restarts the machine at its first instruction (SM_RESTART
  counts the OSR as exhausted), starts the DMA and only then enables the machine. The sampler is armed before the
  `start()`, so its capture begins with the restarted master's first BCLK edge: the first decoded frame (the decoder
  begins after the first LRCK fall, the first frame's last bit) is the second frame of the new buffer, and the order is
  unbroken. Resuming the stopped machine instead would put the stale frames - older counters - first.
- **`underrunCount()` counts real underruns**: the driver reads and clears PIO FDEBUG.TXSTALL at each buffer end -
  "stalled on empty TX FIFO during a blocking PULL, or an OUT with autopull enabled" (RP2040 datasheet Table 379, md
  l.21087; RP2350 Table 1040, md l.49747): the master's autopull `out` and the slave's `pull` stall there when a buffer
  is not handed on in time. In steady streaming both stay 0 (the master's since its restart, the slave's per round; the
  starts fill the FIFO before they enable the machine, so a start is no stall). **An underrun on purpose**: the
  interrupts held off for 2 ms (three buffers): no DMA channel is re-armed, both FIFOs run dry, and each count rises
  (by 1: one per buffer end); the next 100 ms add none and LRCK is at its rate again. Until 2026-10-22 `underrunCount()`
  counted buffers that completed with no `Fill` installed - with one installed it could not rise (no `Fill` means
  silence, which is no underrun).
- **`AchievedSampleRate` against the measured LRCK** (1 s gate, within two frames): 48000 on the Feather (an exact
  divider), **48003-48004 on the Pico**, where the divider is 40 + 176/256. That check found a bug (below).
- **`I2sOut` as slave** (`role = I2sRole::slave`): its own data pin, BCLK and LRCK taken from the master's pads as
  `foreignPads` in its Config (the slave program waits on them; the master's side-set configures them - listed by both,
  Startup would refuse a second provider). Its frames decode in the master's slots, consecutive, every round; while
  the master is stopped it waits - `Slave::frames()` does not move in those 100 ms (at most the buffer in flight
  could complete; free-running it would be 4800 frames). The master's `start()` begins a new frame at once while the slave
  is still where it was in the old one, so the slave is started again too (it finds the frame at the master's next LRCK
  high), half a buffer later: its buffer ends fall between the master's, which the underrun below needs.
- Two `Pio::StateMachine` edge counters started in one CTRL write (`startInSync`) and the sampler, all on
  `foreignPads`; ClockOut, master and slave share PIO0's 32 instruction slots (2 + 9 + 16, `programOffset`).

### The bug the example found (fixed 2026-10-21)

`I2sOut::AchievedSampleRate` rounded the 16.8 divider to nearest, while the state machine is given `getDiv`'s
truncated one (SMx_CLKDIV: "Effective frequency is sysclk/(int + frac/256)", RP2040 datasheet Table 390, md l.21316;
RP2350 Table 1051, md l.49985). For 48 kHz at 125 MHz it claimed 47998.46 Hz; LRCK runs at 48003.07 Hz. On the Pico
the first run failed `LRCK 48003 edges (47998.46 Hz achieved)` every round; `AchievedSampleRate` takes the divider from
`getDiv` now, as `ClockOut::AchievedHz` did already. The Feather's divider is exact, so its numbers did not change.

### What it does not check

A codec: no ES8311, no MCLK-derived BCLK (here the master divides clk_sys, the same `I2sOut` code in both roles), no
analog output. The slave follows this chip's own master, not a codec's clock with its own jitter and phase. The
sampler sees ~3.3 ms of every two seconds outside the restart capture: a glitch between captures shows only as an
underrun or in the rate, not in the decoded order.

## Wiring

None. GPIO10..14 (Feather D10..D13 and an HSTX-only pin; Pico GPIO10..14) are driven: wire nothing else to them. BCLK
= GPIO10, LRCK = GPIO11, master data = GPIO12, slave data = GPIO13, MCLK = GPIO14.

## Expected log

`185_pio_audio_sanitize`, 2026-10-22 (step 132d: the clean restart and the real underrun count), Feather RP2350,
`kvasir_bench.py ub` = 0, every round the same but the frame numbers and the MCLK count (a round of an earlier image of
the same day, its lines unchanged since):

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
185_pio_audio: MCLK GPIO14 (PIO0 SM0), I2S master BCLK GPIO10 LRCK GPIO11 DOUT GPIO12 (SM1), slave DOUT GPIO13 (SM2), 48000 Hz, 32 frames a buffer; sampler and counters on PIO1
AUDIO|running: 159 frames decoded, master from frame 14211, slave from frame 13826
AUDIO|CHECK|I2S framing: 32 BCLKs a frame, LRCK one BCLK ahead of each slot's MSB|ok
AUDIO|CHECK|master: every frame its pattern, consecutive across four buffer swaps|ok
AUDIO|CHECK|slave: every frame its pattern on its own pin, in the master's slots|ok
AUDIO|1 s gate (1000000 us): MCLK 6143998 edges (6144000.0 Hz achieved, 0.0 ppm from 6144000 Hz), LRCK 48000 edges (48000.00 Hz achieved)
AUDIO|CHECK|ClockOut: MCLK at AchievedHz (within 20 ppm)|ok
AUDIO|CHECK|I2sOut master: LRCK at AchievedSampleRate (within 2 frames a second)|ok
AUDIO|ClockOut gated: 0 MCLK edges off, 614396 on (100 ms each)
AUDIO|CHECK|ClockOut::setEnabled: no edge while off, the rate back when on|ok
AUDIO|master started again: first frame decoded 6721 (the buffer starts at 6720), in order true
AUDIO|CHECK|I2sOut start() after stop(): a clean restart - the new buffer's frames from the first on, no stale one|ok
AUDIO|master stopped: 0 LRCK edges in 100 ms, slave 0 frames; started again: 4800
AUDIO|CHECK|I2sOut stop(): no LRCK, isRunning() false; start(): LRCK at its rate again|ok
AUDIO|CHECK|I2sOut slave: no frames while the master's clocks stand still|ok
AUDIO|after the master's restart: 159 frames decoded, master from frame 11908, slave from frame 11493
AUDIO|CHECK|I2S framing: 32 BCLKs a frame, LRCK one BCLK ahead of each slot's MSB|ok
AUDIO|CHECK|master: every frame its pattern, consecutive across four buffer swaps|ok
AUDIO|CHECK|slave: every frame its pattern on its own pin, in the master's slots|ok
AUDIO|master 5536 frames sent, 0 underruns; slave 5152 frames, 0 underruns
AUDIO|CHECK|no underrun: neither machine found its TX FIFO empty (underrunCount, FDEBUG.TXSTALL)|ok
AUDIO|interrupts held off 2 ms: underruns master +1, slave +1; the next 100 ms +0, +0, LRCK 4800 edges
AUDIO|CHECK|underrunCount() counts a real underrun (both machines' TX FIFOs ran dry), none after it|ok
AUDIO|DONE|ok=630|fail=0
```

The final image: 30 rounds, `ok=420|fail=0` (14 a round), `master +1, slave +1` in all 30, `ub` = 0; the image
before it 45 rounds `ok=630|fail=0` and 30 rounds with one FAIL (below); MCLK 6143996..6144001 edges a second over every
gate. The runs before showed what the restart does to the slave (the example's, not the driver's): with only the master
restarted, the slave - still where it was in the frame the master left - was out of step in the next capture in 1 of 3
rounds; started again right with the master, its buffers ended with the master's, the master ran dry first and stopped
the clocks, and the slave never found its FIFO empty (`slave +0`, 10 of 10 rounds) - now it starts half a buffer later
and the underrun is held off right after a master buffer end. That moment was first waited for on `frames()`, a counter
the DMA interrupt writes: one round in 30 still read `slave +0` (a wait the compiler may run on a value it read once
runs out its 5 ms and holds off at any phase); it waits for the channel's TRANS_COUNT to jump back up now. **The Pico run is owed** (its board needs a BOOTSEL start;
plans/refactor_analysis/sam_board_runs.md). The Pico's gate line, from 2026-10-21:

```
AUDIO|1 s gate (1000002 us): MCLK 6144399 edges (6144393.2 Hz achieved, 64.0 ppm from 6144000 Hz), LRCK 48004 edges (48003.07 Hz achieved)
AUDIO|ClockOut gated: 0 MCLK edges off, 614435 on (100 ms each)
```

the rest as on the Feather then; 18 rounds of the 11 checks of then, `ok=198|fail=0`. Before the `AchievedSampleRate`
fix the Pico logged, every round:

```
AUDIO|1 s gate (1000002 us): MCLK 6144397 edges (6144393.2 Hz achieved, 64.0 ppm from 6144000 Hz), LRCK 48003 edges (47998.46 Hz achieved)
AUDIO|CHECK|I2sOut master: LRCK at AchievedSampleRate (within 2 frames a second)|FAIL
```
