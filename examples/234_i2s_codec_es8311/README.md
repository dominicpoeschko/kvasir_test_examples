# 234_i2s_codec_es8311

A 375 Hz tone out of an ES8311 audio codec, muted and unmuted every two seconds. RP2350 only: the master
clock is on GPIO13, which is a clock output pin on that chip only.

## What it shows

The codec needs three things, and `main.cpp` has one section for each:

1. **A master clock (MCLK).** `Kvasir::Clocks::Output` divides the 48 MHz USB clock down to 6.144 MHz. Without it the
   codec makes no sound and no I2S clocks.
2. **Its registers, over I2C.** `Kvasir::I2C::Device<I2c, Clock, Es8311Codec<CodecConfig>>` resets the codec, checks its
   ID, sets it up and keeps it set up. The codec is the I2S master here: it makes BCLK and LRCK from MCLK, at
   MCLK / 256 = 24 kHz.
3. **The samples, over I2S.** A PIO machine follows the codec's clocks and shifts the data out; the DMA feeds it from a
   table. No sample goes over I2C.

Two things are easy to miss:

- **Call `codec.turn()` in every turn of the main loop.** The codec object does all its work there. Without the call
  nothing is ever sent to the codec. `Startup::run<Kvasir::Hook::MainLoop>()` turns the I2C bus, not the codec.
- **The codec starts muted, at -30 dB.** It stays silent until the program unmutes it.

## Muting

```cpp
codec.set<Chip::Mute>(Chip::Mute::Value::muted);     // silent
codec.set<Chip::Mute>(Chip::Mute::Value::playing);   // sound
```

`set` only stores the value; the next turns of `codec.turn()` send it. It can be called at any time, also before the
codec answers, and calling it again with the same value sends nothing. If the codec has to be set up again, the last
value is written again.

This sets the two DAC mute bits (REG31 bits 6 and 5). The clocks and the samples keep running, so unmuting continues
at once. To check that the codec really is muted, read `codec.latest<Chip::Status>().dacMuted()`: it comes from the
codec's registers, once a second.

The mute is a hard switch and may click. To fade instead, let the codec ramp its volume:

```cpp
codec.set<Chip::Fade>(4);       // 0.25 dB every 32 samples (REG37)
codec.set<Chip::Volume>(0);     // -95.5 dB, the lowest; from -20 dB this takes about 0.4 s at 24 kHz
```

Then set `Mute` after the fade if it has to be fully silent. The example does not do this.

## Volume

```cpp
codec.set<Chip::Volume>(Kvasir::I2C::Chips::Es8311Detail::volumeForDb(-20.0));
```

From -95.5 dB to +32 dB in steps of 0.5 dB (REG32). `volumeForDb` works at compile time only; at run time write the
register value: `0xBF` is 0 dB, one step is 0.5 dB.

## Wiring

| Signal | GPIO | Driven by |
|---|---|---|
| I2C0 SDA / SCL | 0 / 1 | both; the RP2350's internal pull-ups are on (`internalPullUps` in `I2cConfig`, see 233) |
| I2S data to the codec (DSDIN) | 9 | RP2350 |
| LRCK | 11 | codec |
| BCLK (SCLK) | 12 | codec |
| MCLK | 13 | RP2350 |

The codec's CE pin is low: address 0x18.

GPIO9 must go to the codec's data input (DSDIN), not to its output (ASDOUT): two outputs would then drive one line.
Other pins: change `namespace Pin` in `main.cpp`.

`Kvasir::Pio::I2sOut` would replace section 3, but it wants LRCK on the GPIO above BCLK, and here it is below.
Hence the small PIO program in the example.

## Expected log

Not run on a board yet; this is what the code logs with a codec attached:

```
234_i2s_codec_es8311: ES8311 at 0x18, 24000 Hz
codec answering: muted true, volume 0x97, DAC powered true
set muted false
codec answering: muted false, volume 0x97, DAC powered true
set muted true
```

If the codec does not answer, the `codec ...` lines are missing and the log says the device is absent. It is looked for
again by itself.
