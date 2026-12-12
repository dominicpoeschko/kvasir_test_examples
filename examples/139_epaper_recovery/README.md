# 139_epaper_recovery

The SSD1680 e-paper driver (`Kvasir::Display::Ssd1680`) failing and bringing itself up again, on a board with no
panel fitted. The driver runs on the board's SPI bus and three free pins exactly as it would with a module; BUSY is a
line of the example's own, `ScriptedBusy`, that reads high while the word `ScriptedBusy::holdBusy` is not 0. main
sets it at boot, so the first two bring-ups fail on a BUSY that never drops; after the second failure the example
clears it and the panel comes up by itself. Once up it draws a counter every 2 s (a refresh each time). Set the word
again with `kvasir_bench.py poke` and the next refresh fails; clear it and the panel is back.

## What it shows

- **`Display::Ssd1680` on `Display::SpiDcsBus`**, the one display transport (DcsPanel's too), over the RP queued SPI
  master (`chip/rp_common/SPIQueued.hpp`, through `HW::SpiStack`), write-only (no MISO) at 4 MHz. A command is one
  chip-select cycle (its byte with D/C low, its parameters with D/C high), queued, never waited for; each chunk of the
  frame is one more with D/C high (since 2026-10-24; before, `Display::SpiStream` sent command and parameters under
  two).
- **A panel config in the lowerCamel spelling**, derived from `Ssd1680Defaults`: `busyTimeout{2000}`,
  `retryAfter{3000}` (`std::chrono::milliseconds`, short, so the run takes seconds). The defaults are 10 s each: a full
  refresh takes about 3 s, and a bring-up is a full refresh, so a dead panel should not flash more often. `retryAfter`
  must be above 0 (a static_assert): the panel always comes back by itself.
- **A failure logged once and counted**: BUSY high past `busyTimeout` (or a failed transfer) is one warning line
  from the driver with the cause and the pause, and `failures()` (since power-up) counts it.
- **The recovery by the driver itself**: there is no `restart()` call in this file. `retryAfter` after a failure
  the driver pulses RES# and runs the whole bring-up, which resends the page RAM, so the picture that was showing
  comes back. While the panel keeps failing the pause doubles (`Kvasir::Retry`: 3 s, 6 s, ... at most 10 min); a
  bring-up that completes starts it over.
- **A driver's failure path on a bare board**: a `BusyLine` policy of the example's own, flipped from the host.
- **Self-judging**: per failure in a row a `CHECK` line for the spacing to the one before (the pause, the 20 ms reset,
  then `busyTimeout`), per recovery one for the time from the last failure to `UP` (the pause of that streak), then
  `EPAPER|DONE|ok=..|fail=..`.

## Wiring

None. CS is `Pin::spi_cs`, D/C `Pin::spi_cs2`, RES# `Pin::pwm_out` (Feather: D25, D24, D10), the SPI bus the board's
(Feather: SPI0 SCK GPIO22, MOSI GPIO23). With a real module on those pins, put `Kvasir::GpioBusy<pin>` in place of
`ScriptedBusy`.

## Expected log

Feather RP2350, `139_epaper_recovery_sanitize` (`kvasir_bench.py ub` = 0); `_release_log` prints the same:

```
boot: test_examples(...) reset cause: por
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
139_epaper_recovery: SSD1680 296x128 on SPI0, no panel fitted, BUSY scripted; busyTimeout 2000 ms, retryAfter 3000 ms
SSD1680: the panel or its bus failed (BUSY stuck high, failure 1), bringing it up again in 3000 ms
EPAPER|FAIL|failures=1|streak=1|refreshes=0
SSD1680: the panel or its bus failed (BUSY stuck high, failure 2), bringing it up again in 6000 ms
EPAPER|FAIL|failures=2|streak=2|refreshes=0
EPAPER|CHECK|failure after the one before|5019 ms in [5018, 5120]|ok
EPAPER|UP|failures=2|refreshes=1
EPAPER|CHECK|up after the last failure|6058 ms in [6000, 6500]|ok
EPAPER|DONE|ok=2|fail=0
EPAPER|TICK|counter=1|refreshes=2|failures=2
...
```

After `kvasir_bench.py poke test_examples/build 139_epaper_recovery_sanitize holdBusy 1` the next refresh fails with
the pause back at 3000 ms (it started over after the recovery), the bring-up after it fails again with 6000 ms, and
after `poke ... holdBusy 0` the panel is up again:

```
SSD1680: the panel or its bus failed (BUSY stuck high, failure 3), bringing it up again in 3000 ms
EPAPER|FAIL|failures=3|streak=1|refreshes=3
SSD1680: the panel or its bus failed (BUSY stuck high, failure 4), bringing it up again in 6000 ms
EPAPER|FAIL|failures=4|streak=2|refreshes=3
EPAPER|CHECK|failure after the one before|5020 ms in [5018, 5120]|ok
EPAPER|UP|failures=4|refreshes=4
EPAPER|CHECK|up after the last failure|6058 ms in [6000, 6500]|ok
EPAPER|DONE|ok=4|fail=0
```

Run on the Feather (2026-10-18): sanitize `ok=4|fail=0` with the poke round, 0 sanitizer reports; release_log
`ok=2|fail=0` (boot part). Built warning-free on the Pico tree, not run there. Wait for the boot part with
`kvasir_bench.py wait-for <build> 139_epaper_recovery_sanitize 'EPAPER\|DONE'` (the pipe escaped: the pattern is a
regex). `holdBusy` is zero-initialised on purpose: a word in `.data` is in an executable section in these images and
shows as code to `poke`, which then does not find it by name.
