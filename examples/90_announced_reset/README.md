# 90_announced_reset

The handshake that keeps a log printer off the chip while the firmware resets itself
(`Kvasir_SDK/src/kvasir/Runtime/AnnouncedReset.hpp`, the printer's side in uc_log `JLinkRttReader.hpp`),
checked from the firmware's side across the resets it makes. A tour over boots like 80 and 89: each
boot judges the step before it, then sets off the next.

## What it shows

- **`AnnouncedReset::announce()`**: with a printer listening it returns `acknowledged` once the
  printer has let go of the chip; the reset follows at once. Without one it returns `notArmed` at
  once and costs nothing.
- **`announce(stayAwayMs)`**: a reset that comes later than the printer's default 1.5 s pause - a
  watchdog left to run out - asks for longer. The time rides in the upper half of the `request` word
  (100 ms units, `nextRequest`; 0 asks for the default); the printer acks the whole word.
- **`printerListening()` / `waitForPrinter()`**: after the reset the printer reconnects and arms the
  block again. The boot measures how long that took from its own start - the printer's pause, seen
  from the chip.
- **Why**: on the RP2040 any J-Link access while the chip resets itself makes the DLL "recover" it
  through the Rescue DP, and the boot ROM parks the core in its safe loop. A tour that reaches DONE on a Pico with the printer attached is the proof.

| step | announce | reset | printer away, from the next boot's start |
|---|---|---|---|
| 0 `default_pause` | `announce()` | CTRL.TRIGGER at once | 1.0 .. 4.0 s (1.5 s pause - grace + reconnect; Feather 1.29 s) |
| 1 `stay_away_4s` | `announce(4000)` | CTRL.TRIGGER at once | 3.5 .. 6.5 s (Feather 3.76 s) |
| 2 `watchdog_after_4s` | `announce(4000)` | a 2 s watchdog left to run out | 1.5 .. 4.5 s (4 s - grace - 2 s + reconnect; Feather 1.77 s) |

Each judged step also checks the announcement was acknowledged, the printer is back, and the reset
cause (`watchdog_force` for the trigger, `watchdog_timer` for the timeout). The first boot checks
`nextRequest` on the chip. A boot writes nothing until the printer listens again: lines written
while it is away would go with the next reset's ring.

## Running it

```
JLINK_PROBE=... python3 Kvasir_SDK/tools/kvasir_bench.py printer start test_examples/build 90_announced_reset_sanitize
python3 Kvasir_SDK/tools/kvasir_bench.py flash test_examples/build 90_announced_reset_sanitize
python3 Kvasir_SDK/tools/kvasir_bench.py wait-for test_examples/build 90_announced_reset_sanitize 'ANNOUNCE.DONE' --timeout 60
python3 Kvasir_SDK/tools/kvasir_bench.py messages test_examples/build 90_announced_reset_sanitize --grep 'announced'
```

The printer's status messages say `the target announced a reset: the probe stays off it for 1500 ms`,
then `4000 ms` twice. A printer that does not know the stay-away request stays 1.5 s every time,
and step 1 fails its range.

## Wiring

None.

## Expected log

```
90_announced_reset: reset cause ...: the tour starts (3 steps), printer listening
ANNOUNCE|CHECK|request_default|42|42|ok
ANNOUNCE|CHECK|request_stay_away|2621482|2621482|ok
ANNOUNCE|STEP|0|default_pause|stay away 0 ms
ANNOUNCE|JUDGE|0|default_pause
ANNOUNCE|CHECK|acknowledged|1|1|ok
ANNOUNCE|CHECK|printer_back|1|1|ok
ANNOUNCE|CHECK|default_pause|1290 ms|1000..4000 ms|ok
ANNOUNCE|CHECK|reset_cause|...|...|ok
ANNOUNCE|STEP|1|stay_away_4s|stay away 4000 ms
...
ANNOUNCE|DONE|ok=14|failed=0|skipped=0
```

The grace: after the ack the firmware gives the printer ~0.1 s (at the fastest clock; ~0.2 s on the
RP2040 at 125 MHz) to close its session before the reset, so the printer's pause has partly run when
the boot starts - the lower bounds allow for it.
