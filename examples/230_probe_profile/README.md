# 230_probe_profile

A profile taken from outside: the debug probe samples the core's program counter (`DWT_PCSR`) while it runs, and
`kvasir_bench.py profile` ranks the samples by function. The image spends known shares of its time in two named
functions and measures those shares itself, so a host check can hold the profile against them. It also counts a word up
every 5 s, for the other thing a Kvasir probe does by itself: a wait.

## What it shows

- **A profile without instrumentation**: every frame of 10 ms the image spins 7 ms in `ProfileHot::spin()`, 2 ms in
  `ProfileWarm::spin()` and waits out the rest. Each spin is `[[gnu::noinline]]` arithmetic into a volatile, so its
  samples land in its own body, under its own name. `kvasir_bench.py profile B T` asks the printer's `sample`: a
  Kvasir probe samples by itself (its `Profile` requests, ~35 000 samples a second here), a J-Link is read read by
  read (the reader's own sampler) - the same ranking either way.
- **The answer key**: the image times each part of a frame by its cycle clock (`HW::SystickClock`), sums them over
  5 s and logs `PROFILE|SHARE|ProfileHot::spin <n> permille|ProfileWarm::spin <n> permille|waiting <n> permille`;
  `PROFILE|DONE|ok=2|fail=0` once both came out as planned (70 % and 20 %, each within 3 points), then a SHARE line
  every 5 s for as long as it runs.
- **What the profile counts elsewhere**: a spin looks at the clock once every 1024 steps (~5 us). The clock read is
  a function of its own in the sanitize build (`SystickClockBase<>::now()`, `pairReading()`), and looked at every
  64 steps it took 15 points from the spins (57.9 % and 16.2 % on the first run) - the samples were right, the
  image's own split was not what the profile sees. [host/check_profile.py](host/check_profile.py) allows the profile
  up to 5 points less than the image's figure (clock reads and helpers the compiler outlined from a spin), at most 2
  more, and wants `ProfileHot::spin` on top.
- **A wait done by the probe**: `ProfileReport::count` goes up with every SHARE line. `kvasir_bench.py peek B T
  ProfileReport::count --until changed` waits for that and answers with the values and the moment on the log's clock;
  `'== 3'`, `'!= 3'`, `'< 3'` and `'> 3'` wait for a value, a timeout is exit 2. A Kvasir probe looks at the word with
  every pass of its loop (its `Wait` request, in slices of 10 ms, so the log goes on meanwhile); on a J-Link the
  printer reads it about once a millisecond. The image has no line for it and does not notice.
  [host/check_wait.py](host/check_wait.py) takes two such moments and wants 5 s between them, to 50 ms.

## Wiring

The target on the probe's debug wire (or a J-Link's). Nothing else.

## Running it

```sh
ninja -C build_pico2w 230_probe_profile_sanitize
scripts/probe_printer.sh start build_pico2w 230_probe_profile_sanitize \
    ../kvasir_probe/build/clang/uc_log_build/uc_log_printer --host <probe>    # or a J-Link printer: printer start
python3 -B ../Kvasir_SDK/tools/kvasir_bench.py flash build_pico2w 230_probe_profile_sanitize
python3 -B ../Kvasir_SDK/tools/kvasir_bench.py wait-for build_pico2w 230_probe_profile_sanitize 'PROFILE\|DONE'
examples/230_probe_profile/host/check_profile.py build_pico2w   # + --debug-probe <where> when the tree names a J-Link
python3 -B ../Kvasir_SDK/tools/kvasir_bench.py peek build_pico2w 230_probe_profile_sanitize ProfileReport::count \
    --until changed --timeout 12
examples/230_probe_profile/host/check_wait.py build_pico2w      # + --debug-probe <where>, as above
```

## Expected log

Pico 2 W behind the bench's Kvasir probe (image `2026-12-05 04:26:20 sanitize`), 2026-12-05, sanitize, `ub` 0:

```
board: Raspberry Pi Pico 2 W (RP2350A, 150 MHz, 4 MiB flash)
PROFILE|START|frame 10000µs|hot 7000µs|warm 2000µs|the rest waits
PROFILE|SHARE|ProfileHot::spin 703 permille|ProfileWarm::spin 202 permille|waiting 95 permille
PROFILE|DONE|ok=2|fail=0
```

`kvasir_bench.py profile build_pico2w 230_probe_profile_sanitize --seconds 5` through the probe:

```
176880 samples over 5 s (35,376/s)
-- self
  68.8 %  (anonymous namespace)::ProfileHot::spin()
  20.1 %  (anonymous namespace)::ProfileWarm::spin()
   2.8 %  Kvasir::Systick::SystickClockBase<>::now()
   1.6 %  Kvasir::Systick::Detail::pairReading()
```

check_profile.py, the run after it:

```
PROFILE|HOST|ProfileHot::spin|image 70.3 %|profile 69.9 %|ok
PROFILE|HOST|ProfileWarm::spin|image 20.2 %|profile 17.6 %|ok
PROFILE|HOST|PASS|the hottest function is ProfileHot::spin, both shares as the image measured them
```

The wait and check_wait.py, on a second RP2350 board behind a Kvasir probe on USB (`build_pico2`, 2026-12-26, sanitize,
`ub` 0; its profile there: 364 416 samples/s, PASS):

```
ProfileReport::count: 3 -> 4 (0x4) after 4187.448 ms, at unix 1798239742.755199 s (the log's recv_time clock)
ProfileReport::count: 4 -> 5 (0x5) after 4751.887 ms, at unix 1798239747.749406 s (the log's recv_time clock)
PROFILE|WAIT|PASS|4 -> 5: 4994.2 ms apart, -5.8 ms off 1 x 5 s
```

**Not run through a J-Link yet**: on 2026-12-05 the only J-Link on the host's USB was the `EDU`, which serves the
probe board itself; the Pico 2 W has no J-Link of its own while it sits behind the probe (`Base Black` was not on
USB). The J-Link half of the comparison waits for a board on a J-Link.
