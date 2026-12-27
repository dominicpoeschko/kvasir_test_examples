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

Read through a Kvasir probe (the printer's `--host` / `--usb_probe`), the probe says how fast it reads: its page
(`http://<probe>/`) counts `rtt.passes` (passes of its RTT pump), `rtt.capped_passes` (those that left a ring
holding more than the pass took), `rtt.bytes` and `loop.turns` since its start. Two pages a few seconds apart,
divided by the difference of `probe.uptime_us`, give passes, bytes and turns a second: with the flood running
bytes a second is what the probe can carry; on a quiet log passes a second is how often it looks at the rings. A
turn has as many passes as carried log, so passes and turns differ under load. `rtt.passes_by_time` counts the
passes their time bound or buffer ended while a ring still gave, `rtt.lists` / `rtt.lists_ended` the lists of
accesses a pass goes out as and those the target ended early (a WAIT: carried on one access at a time), and
`target.swclk_khz` is the debug clock the numbers were taken at. When the flood loses records although the probe
could carry them, the page says whether a reader held the probe back: `rtt.held_back` counts the turns in which a
pass was due and the probe's stream had no room (its clients had not acknowledged what it holds),
`stream.held_bytes` is what it holds unacknowledged now (of 64 KiB), and `stream.blocks_lost` and
`stream.events_lost` are what the probe had to tell and could not (0 on a probe that lost nothing).
`stream.orphaned_bytes` is what a place still held unacknowledged when the probe dropped it: lost for a printer
that was killed and did not come back in time, not for one that flashed (it closes its old place for good and had
those bytes: up to 60 kB a flash).

Paced and lossless through a Kvasir probe on the Pico 2 W (2026-12-07; `128_log_stress_release_log`, three runs of
6 s a rate, the stress checker over the logs; the J-Link's rows on the Feather: 431 and 340 KB/s):

| ring | probe image | TCP | USB |
|---|---|---|---|
| 16 KiB, core 0's thread (request 7) | release | 762-764 KB/s (20 000 records a second) | 577-578 KB/s (15 000) |
| 4 KiB, a timer interrupt (request 8) | release | 913-915 KB/s (40 000) | 380-383 KB/s (12 000) |
| 16 KiB | sanitize | 75-77 KB/s (2 000) | 76 KB/s (2 000) |
| 4 KiB | sanitize | 74 KB/s (2 000) | 73-74 KB/s (2 000) |

Each cell is the highest rate tried at which three of three runs lost nothing; 2026-12-12 (the release image of
that day, plans/kvasir_probe/THROUGHPUT.md): TCP 1487-1501 KB/s (40 000) on the 16 KiB ring and 895-897 KB/s (40 000)
on the 4 KiB ring, USB 553-563 KB/s (15 000, 36 of 36 runs at 10 000-15 000 lossless) on the 16 KiB ring; the 4 KiB
ring over USB lost records at 12 000 and 15 000 in some runs of every set (6-146; the probe's `rtt.held_back` beside
each: its USB client acknowledged too late), 315-327 KB/s (10 000) lossless in 14 of 15. the release image carries about
1.5 MB/s over TCP and 0.77 MB/s over USB when the target writes more than that, the sanitize image 0.22 and
0.15 MB/s.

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

A loss can be announced right in front of `LS|TOTAL|0`: producer 0's last records were the lost ones, so the ring's
next record - the TOTAL line - carries it. It is that boot's loss and the checker counts it there (until 2026-12-07 it
was left for the next boot and the quiesced boot failed its accounting by exactly that many). Behind request 14 (an
announced boot-ROM reboot two seconds later) while core 1 floods, the printer's drain can outlast the firmware's
wait for the answer; the printer then says "the target announced a reset and did it while the printer drained its
rings ... nothing written into the new boot" and reads the new boot behind the pause (before that fix it cleared the
new boot's RTT id: "no RTT control block the probe can read", the boot passed unread).
