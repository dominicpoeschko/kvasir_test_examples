# 229_probe_line_numbers

The printer through a Kvasir probe (kvasir_probe: an RP2350 + W5500 board whose PIO drives the target's SWD, reached
over TCP or USB, `uc_log_printer --backend probe`) instead of a J-Link: a log whose every line carries its number,
and a host check that each line arrives once and in order across a flash, a printer killed and started again, and the
probe reached over TCP and over USB.

## What it shows

- **Numbered lines at a steady rate**: `LINES|<n>` every 500 µs (2000 lines a second, ~24 KB/s), n from 0 at every
  boot; each boot begins with `LINES|START|boot <b>|...` (a `.noInit` count: a label, the START line is what tells the
  boots apart).
- **What the image can judge itself**: no record lost on its way into the RTT ring (the loss ledger,
  `uc_log::LossPolicy::Counted`, `HW::ComBackend::lossLedger` - what the printer reads too) and every line on time
  (`HW::Every`, the worst lateness): `LINES|DONE|ok=2|fail=0` after 20000 lines (10 s), then `LINES|AT|...` every 20000 for as
  long as it runs.
- **What only the host can judge** ([host/check_lines.py](host/check_lines.py)): the printer's `*.rttlog` files in
  order, split into boots; inside a boot 0, 1, 2, ... with no gap and no repeat. One repeat is allowed with
  `--allow-repeat-at-files`, the one uc_log's place keeper states (`uc_log/probe/PlaceKeeper.hpp`: a printer killed
  between the write of its rows and the write of its place writes those rows again at the head of the next printer's
  file). A gap passes only where the target dropped the lines itself and the printer said so (its status log:
  "the target dropped N log records"), reported as "accounted"; `--no-loss` fails it too.
- **The place across a killed printer**: a printer killed with SIGKILL leaves `probe_place` in its log directory; the
  next printer started on that directory resumes at the line behind the last one written.
- **The probe on both transports**: `--host <probe>` (TCP, ports 15373/15374) and `--usb_probe any` (its vendor
  interfaces), the same log, the same place.
- **A reset it announces on request**: `kvasir_bench.py poke <tree> <target> linesRequest 1` logs `LINES|REBOOT|<n>`
  and reboots through `Kvasir::Bootrom::reboot()`, which tells the printer first (it stays off for its pause). A flash
  or reset asked of the printer inside that pause takes what the probe read behind it first; the flashed boot is then
  read from its first line (the reset-in-pause flash case, kvasir_probe's breadth review 2026-12-07).
- [host/bench.sh](host/bench.sh) runs the tour; `scripts/probe_printer.sh` starts a printer for any example through a
  probe (the target's `.printer_args` without `--probe`, plus `--backend probe` and the way to the probe).

## Wiring

The target board on the probe's debug wire (probe GP0 -> SWCLK, GP1 -> SWDIO, GP2 -> RUN, a common ground); the probe
on the host's network (TCP) and on its USB. Nothing else.

## Running it

```sh
ninja -C build_pico2w 229_probe_line_numbers_sanitize
# no other printer may serve the target: stop it first (a probe-backend one: scripts/probe_printer.sh stop ...)
examples/229_probe_line_numbers/host/bench.sh build_pico2w <probe address> \
    ../kvasir_probe/build/clang/uc_log_build/uc_log_printer [AWAY]   # seconds between the kill and the next start
```

## Expected log

Pico 2 W behind the bench probe (kvasir_probe image `2026-12-05 10:59:30 sanitize`, reading on for a killed printer),
2026-12-05, sanitize, `ub` 0 twice:

```
boot: test_examples(... 229_probe_line_numbers_sanitize ...) reset cause: coreReset
board: Raspberry Pi Pico 2 W (RP2350A, 150 MHz, 4 MiB flash)
LINES|START|boot 32|a line every 500µs, judged after 20000 lines
LINES|0
LINES|1
...
LINES|DONE|ok=2|fail=0|boot 32|lines 20000|lost 0|worst lateness 3µs
LINES|20000
...
LINES|AT|boot 34|lines 40000|lost 0|late 0|worst lateness 3µs
LINES|REBOOT|<n>                     after `poke linesRequest 1`; the next boot begins with LINES|START
```

and from `bench.sh ... 1.5` (the printer away ~2.4 s: the 1.5 s pause plus ~0.8 s for the next printer to connect;
flash 3.8 s, then 1.0 s; killed, then TCP -> USB -> TCP):

```
LINES|HOST|boot 32|lines 0..34519|34520 once|0 written again at a file's start|ok
LINES|HOST|boot 34|lines 0..46032|46033 once|0 written again at a file's start|ok
LINES|HOST|PASS|3 boots|88231 lines|49 lost and counted
LINES|BENCH|PASS
```

(The third "boot" is `boot ?`: the end of the boot the run before left running with no printer - a printer that
STOPS closes RTT first and is not read for, so the target dropped those 49 lines itself, counted and said.)

**The printer away for longer** (the same day, 2000 and 500 lines a second; `bench.sh TREE PROBE PRINTER AWAY`,
the time away is AWAY + ~0.8 s):

| rate | AWAY 0.5 | 1.5 | 2.4 | 10 | 30 |
|---|---|---|---|---|---|
| 2000/s (~24 KB/s) | 0 lost | 0 lost | 1750 lost, counted | 16812 lost, counted | 56802 lost, counted |
| 500/s (~6 KB/s) | | | 0 lost | 2153 lost, counted | 12150 lost, counted |

Every loss is the target's own (`LossPolicy::Counted`: "the target dropped N log records"), check_lines.py's
"every missing line accounted": the probe's 64 KiB stream ring, then the target's 16 KiB ring, had filled. They hold
~3 s at 2000 lines a second and ~6 s at 500 (a line read alone costs a frame's header in the stream ring - see
kvasir_probe plans RTT_WHILE_AWAY "Open"). A few dozen to a few hundred more lines go right after the printer is
back when the target's ring was full: the stream ring's backlog is handed over and acknowledged before the probe
reads on.

**What the first run found** (2026-12-05, at 2000 lines a second, before the probe read for a killed printer): the
kill itself lost nothing - the killed printer's last line 20158, the next printer's first 20159 - but 3639 lines
behind it were gone: the probe kept the away client's place but did not read the target's ring for it, so the 16 KiB
ring (~1300 lines, 0.65 s) overflowed in the 2.4 s the next printer took; every line counted by the target and said
by the printer. The rate was 500 lines a second for a few hours; the probe reads on into a killed printer's place
since (kvasir_probe plans RTT_WHILE_AWAY), and the rate is 2000 again.
