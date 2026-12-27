# 112_late_boot_lines

Lines written some time after a boot. It is the bench's check that a log printer keeps every line of a boot it
started itself (`kvasir_bench.py reset` / `flash` through the printer) as well as of one it did not (a JLinkExe
reset, then a printer). Each boot writes one line at once, busy-waits, writes three lines, then one a second; every
line carries the boot's number.

## What it shows

- **A boot counter in `.noInit`** (survives a debugger or watchdog reset, not a power cycle). The boot is
  deterministic, timestamps included, and the RTT ring is in `.noInit` too: without the number an older boot's
  bytes left in the ring look exactly like this boot's.
- **A busy-wait right after the boot line**, the window in which a printer that started the boot is still setting
  up its session. Its length goes round 5, 40, 100, 500, 1500 ms with the boot number, or is fixed by writing
  `0xF1EDDE1A` to `boots.fixedMagic` and the delay in ms to `boots.fixedDelayMs` (`llvm-nm -C` for the address;
  the printer's control-socket `write`), then a reset.
- **When a debugger has halting debug enabled** (DHCSR.C_DEBUGEN through `Kvasir::ImageCheck::CoreDebug`; the M33
  only, the RP2040 boards say `unreadable`): every edge in the first 3 s with its time, and the bit at each early
  and late line. A log backend gated on that bit (`RttLog<DbgPres, ...>` with
  `Kvasir::Core::Debug::isDebuggerConnected()`, as psu302 has) silently drops every line written while it is clear,
  and a printer's own reset or flash clears it until its next session connects: on the Feather from the first
  millisecond to 37..85 ms after the boot (16 of 16 printer resets and flashes, 2026-10-06). The examples use
  `uc_log::AlwaysAttached` and lose nothing. Through a Kvasir probe (Pico 2 W, 2026-12-06): behind the printer's
  flash and `reset` set at boot, 0 edges (the probe keeps it across the printer's reconnect); behind `reset --line`
  clear at boot (the line's cold reset clears it) and set at 30.1 / 30.8 ms (2 of 2 runs, one edge each).
- The boot report (`Kvasir::Boot::Report<>` in the Startup list) as the first line, before `main` and its banner.

## Wiring

None.

## Expected log

Feather RP2350, `112_late_boot_lines_sanitize` (2026-10-06, `kvasir_bench.py ub` = 0):

`kvasir_bench.py reset` through the printer, `boots.fixedDelayMs` = 40:

```
       0.116 ms boot: test_examples(... 112_late_boot_lines_sanitize ...) reset cause: run_low
       0.011 ms board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
       0.168 ms LATE|EARLY|boot=76|delay=40ms|fixed|debugen=clear
      40.208 ms LATE|LINE|boot=76|1/3|after 40ms|debugen=set
      40.244 ms LATE|LINE|boot=76|2/3|after 40ms|debugen=set
      40.272 ms LATE|LINE|boot=76|3/3|after 40ms|debugen=set
    1040.302 ms LATE|TICK|boot=76|s=1
    2040.303 ms LATE|TICK|boot=76|s=2
    3000.204 ms LATE|DEBUGEN|boot=76|at boot clear|1 edge(s) in 3s|0 more not kept
    3000.244 ms LATE|EDGE|boot=76|set|at 34964us
```

The EARLY line, three LINE lines and the TICKs, all with the same `boot=` number, after every kind of reset (64 of 64
on 2026-10-06: printer reset and flash x3, JLinkExe reset then a printer x2, at 2, 5, 20, 40, 60, 100, 500 and 1500
ms). The `debugen` values and the edge's time vary from run to run.
