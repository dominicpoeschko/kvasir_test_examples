# 128_log_stress

A self-checking log stream for soak tests of the whole log path: uc_log's backends, remote_fmt's encoding and the
printer. Six producers write numbered records at once: core 0's thread, three timer interrupts on core 0 at three
priorities (they preempt each other), core 1's thread and core 1's SysTick interrupt. Every value in a record is a
function of (producer, boot, number) and covers every remote_fmt type (`uc_log/stress/Records.hpp`). So the host
checker (`uc_log_log_stress_check`, Kvasir_SDK `uc_log/host/log_stress_check.cpp`, built beside the printer) can
work out each line's exact text from its numbers. Per producer it proves that every record arrived exactly once and
in order with the right text, or lies inside a loss the target announced.

## What it shows

- **Logging from both cores, from nested interrupts and from threads at once, without a lock.** The multicore
  backend gives each (core, context) its own RTT ring. `IsrPolicy::MaskedRecord` keeps the records of nested ISRs
  whole.
- **`LossPolicy::Counted` under a flood.** A record that does not fit is dropped whole and announced ("⚠ N log
  records lost on this channel"), never torn. The checker's accounting is per producer:
  issued == received + announced.
- **The boot words** (`uc_log_boot_words`, first in `.noInitLowRam`, so at the start of RAM in this image and in
  `128_log_stress_alt` alike). Word 0 is the RTT epoch, bumped by the backend's `preMemoryInit()` Startup hook before
  RAM is initialised: it lets the printer tell an unannounced reset from a quiet target, and after a reset no line of
  the old boot arrives a second time. Word 1 counts the boots that logged (the first record of a boot moves it):
  when the board boots while nobody reads, the printer says "⚠ N boot(s) passed unread (boots that logged a -> b)"
  with the exact N, also across a flash of the alt image, and a start that never logged (a park before main) is not
  in it. `<boot>` in every line is that count (`uc_log::bootsThatLogged()`, read after the boot's first record), so
  the checker compares like with like: a jump in it must be named exactly by the printer's unread row, and the same
  number twice is a boot that logged and was not counted.
- **The frame check** (`REMOTE_FMT_FRAME_CHECK`, on by default): each record carries a CRC-8. The catalog tells
  the printer which kind of frame the image writes. `128_log_stress_nocheck` is the same image without the check.
- **A request word the host pokes** (`kvasir_bench.py poke <tree> <target> logStressRequest N`):
  0 paced (the printer keeps up, so no loss is expected), 1 flood (the rings overflow all the time), 2 quiet (every
  producer stops; `LS|TOTAL|<producer>|<boot>|<issued>` per producer, then `LS|QUIET`), and the endings
  3 SYSRESETREQ (core 1 reset into its boot ROM pen first: a core-0-only reset with core 1 running from flash can
  leave the RP2040 boot ROM waiting on the flash interface for good, or the RP2350's in lockup; 23 / 33 skip that),
  4 announced reboot (boot ROM), 5 watchdog reboot, 6 `KVASIR_PANIC`. The throughput modes are
  7 (core 0's thread alone, `logStressRate` records a second) and 8 (one timer interrupt alone into the ISR ring).
  `logStressRate` 0 means 1000. 13..16 take ending N - 10 two seconds after the request is seen: a reboot with no
  probe access in it (the probe that poked has let go by then). 9 starts a watchdog loop: 200 boots that each log
  `LSX|WDLOOP|<n> left` and reboot through the watchdog at once, unannounced. The loop is keyed to the variant (`ImageKey`, kept right
  after uc_log's boot words): flashing the `_alt` over it, or it over the `_alt`, ends the loop, and the same variant runs it
  out.
- **Variants of the same source** (test_examples/CMakeLists.txt):
  - `_alt`: three extra lines, so it is a different catalog for the "new image" transitions.
  - `_single`: one core.
  - `_perlevel`: one ring per level.
  - `_split`: one core, a `LevelSplitRouter` layout: warn and up (the ISR producers) on a channel of their own.
  - `_cores_split`: both cores AND the level split (`RingLayout<TwoCores<CpuId>, LevelSplitRouter<...>>`): eight
    log rings, core 0's channels 0-3 and core 1's 4-7 (per logical channel a thread ring and an ISR ring); the core 1
    SysTick producer logs on channel 7.
  - `_levels`: shape k at level k % 6, with `UC_LOG_MIN_LEVEL=info`; check it with `--floor info`.
  - `_nocheck`: frame check off.

## Run it

By hand:

```
just flash 128_log_stress_sanitize
kvasir_bench.py printer start build 128_log_stress_sanitize
kvasir_bench.py poke build 128_log_stress_sanitize logStressRequest 1     # flood
kvasir_bench.py poke build 128_log_stress_sanitize logStressRequest 2     # quiet: TOTAL lines
uc_log_log_stress_check build/rtt_log/128_log_stress_sanitize/*.rttlog   # ANOMALY lines, then the summary
kvasir_bench.py ub build 128_log_stress_sanitize
```

## Expected log

```
⚠ N boot(s) passed unread (boots that logged a -> b)   the printer's own row, when boots logged and nobody read them
LS|BOOT|<boot>|6 producers|12 shapes   <boot>: uc_log's count of boots that logged, +1 a boot (modulo 2^16)
LS|<producer>|<boot>|<n>|...          records of twelve shapes, every remote_fmt type
⚠ N log records lost on this channel  (flood only)
LS|SYNC|...                           around the mode changes
LS|TOTAL|<producer>|<boot>|<issued>   per producer, in quiet
LS|QUIET|<boot>
```

The checker's summary ends in `anomalies=0`. Any anomaly is a bug in the log path (or in the checker), never noise.
