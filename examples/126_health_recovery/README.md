# 126_health_recovery

A health check's own recovery before the supervisor's policy (`Kvasir_SDK/src/kvasir/Health/Health.hpp`, a check
Config's `onStarved`). A simulated engine whose "bus" can wedge, a core 1 that can hang with its interrupts off, an
LED blink that can stop, and a check with no recovery at all. A tour across four boots: each boot wedges something,
and the next boot judges what the records and the boot guard say. It judges itself: `RECOVERY|DONE|ok=..|fail=..`.
RP only, like 98: no SAM watchdog has the gated feed yet.

## What it shows

- **`onStarved` on the check Config**, next to `name` and `maxInterval`, in two of its four forms:
  `Recovery onStarved(Attempt)` (`engine`, `core1`: a ladder of `recoveryAttempts` rungs, each with
  `recoveryWindow` to beat again) and a plain `void onStarved()` (`led`: one rung, window = `maxInterval`, the
  defaults). `tick` has none and goes to the policy directly.
- **The ladder**: a beat inside a recovery window ends it ("back after recovery 1"), a beat starts the ladder over,
  and a check still silent after its last rung goes to the unchanged policy (`StopFeeding`: log, record, announce,
  let the watchdog bite).
- **The watchdog fed through the recovery windows**: the engine's ladder (200 ms + 2 x 300 ms) outlasts the 500 ms
  timeout without a bite; the watchdog stays gated - `onStarved` never holds the `FeedKey`.
- **The "KHRV" record** (`Kvasir::Health::lastRecovery`) and `Supervisor::logReport()` at the next boot: the
  recoveries of the run, the rungs spent before an escalation, and a reset that happened inside `onStarved`, named
  with the check and the rung. `Supervisor::worstToEscalationMs<C>()` is the bound from the last beat to the reset
  (here a `static_assert`, 1330 ms).
- **`recoveryBudget`** (Supervisor Config, 2 ms default): an `onStarved` that takes 5 ms is a warning and a count
  (`recoveryOverruns()`), not a failure.
- **A core 1 check recovered from core 0**: core 1 checks in, the check is in core 0's list. Rung 1 sets a request
  word core 1's loop would serve (no help: it spins with its interrupts off), rung 2 stops core 1 through the PSM
  (`SecondaryCore::reset()`) and asks core 0's main loop to `launch()` it again - start a recovery, do not wait for
  it inside `onStarved`.
- **`Kvasir::BootGuard`'s `starvation` failure kind**: a watchdog reset with a starvation record, or with a reset
  inside `onStarved`, is "health check starved", the check's index as the detail - not "watchdog, no record".

## Wiring

None.

## Expected log

Feather RP2350, `126_health_recovery_sanitize` (`kvasir_bench.py ub` = 0 afterwards), the lines that matter; the
Pico (RP2040) and `release_log` end the same, `ok=15|fail=0`:

```
boot guard: fresh, 0 failed run(s) in a row (last: none), limit 20 (boot 1, 0 failure(s) in all)
RECOVERY|STEP|0|wedging engine once
health: check 'engine' silent 210 ms (allowed 200 ms): recovery 1 of 2
RECOVERY|CALL|engine|attempt 1 of 2
health: check 'engine' back after recovery 1 (1 this run, 1 for this check)
RECOVERY|CHECK|0|engine wedged once: recovered by rung 1|ok
RECOVERY|CHECK|0|a healthy second after it: the ladder starts over|ok
RECOVERY|STEP|0|wedging engine for good
health: check 'engine' silent 210 ms (allowed 200 ms): recovery 1 of 2
health: check 'engine' silent 310 ms (allowed 300 ms): recovery 2 of 2
health: check 'engine' still silent after 2 recovery attempt(s): escalating
health: check 'engine' silent 310 ms (allowed 300 ms): watchdog reset follows
boot guard: failure, 1 failed run(s) in a row (last: health check starved), limit 20 (boot 2, 1 failure(s) in all)
boot: ... reset cause: watchdog_timer
health: the run before this one recovered 1 time(s) by onStarved, last check 'engine' 1327 ms after boot
health: the run before this one escalated a check after 2 recovery attempt(s)
health: the run before this one starved check 'engine' (#0): silent 310 ms, allowed 300 ms, 3157 ms after boot; ...
RECOVERY|RECORD|engine|escalated 830 ms after the wedge (bound 860 ms)|recovered 1|rungs 2
RECOVERY|CHECK|0|boot guard: health check starved, detail 'engine'|ok
RECOVERY|STEP|1|silencing tick (no onStarved)
health: check 'tick' silent 60 ms (allowed 50 ms): watchdog reset follows
RECOVERY|CHECK|1|tick (no onStarved) escalated directly|ok
RECOVERY|STEP|2|wedging core 1 (interrupts off)
health: check 'core1' silent 110 ms (allowed 100 ms): recovery 1 of 2
health: check 'core1' silent 210 ms (allowed 200 ms): recovery 2 of 2
RECOVERY|CORE1|relaunched: true
health: check 'core1' back after recovery 2 (1 this run, 1 for this check)
RECOVERY|CHECK|2|core 1 recovered by its reset and relaunch, no chip reset|ok
health: onStarved of 'engine' took 5029 us (budget 2000 us)
RECOVERY|CHECK|3|overrun counted, recovered|ok
RECOVERY|CHECK|led|the plain void onStarved() recovered it|ok
RECOVERY|STEP|4|onStarved of engine hangs
health: the run before this one was reset while onStarved of 'engine' ran (attempt 1 of 2)
RECOVERY|CHECK|4|reset inside onStarved of engine (attempt 1) named, no starvation record|ok
RECOVERY|CHECK|4|boot guard: a reset inside onStarved counts as a starvation|ok
RECOVERY|DONE|ok=15|fail=0
```

## Running a tour like this one

Every reset the tour makes is announced to the log printer, and every tour boot waits for the printer to listen
again before its next step (98's rule: on the RP2040 a probe access while the chip reboots parks core 0 in the boot
ROM). On a Pico the tree runs SWD at 2 MHz (the justfile's `SWD_SPEED`): faster, the printer's connects reset the
chip or the watchdog reboots end in the boot ROM's Rescue-DP park. Without a printer the tour can still be read from the `tour` record (`llvm-nm -C <elf> | grep '::tour$'`, six words: magic, expect, step, ok, fail,
wedge time) with JLinkExe `mem32` - without halting: the watchdog does not pause under the debugger here
(`pauseOnDebug = false`), and a halt long enough for it to bite with the probe attached is the boot-ROM park again.

## The records over the control socket

The log printer is the one host decoder of these records (uc_log `host/uc_log/printer/TargetRecords.hpp`):
`kvasir_bench.py crash` asks it, and a script can too, with uc_log's `tools/uc_log_client.py` and the request
`records` (kinds `crash`, `health`, `ubsan`, `stacks`, `trace`). Run from `test_examples/` while a printer serves the
target (`kvasir_bench.py printer start build 126_health_recovery_sanitize`), after the tour's `DONE` line:

```python
import json, sys
sys.path.insert(0, "../Kvasir_SDK/uc_log/tools")
import uc_log_client as c
from pathlib import Path

sock = c.control_socket_path(Path("build") / "rtt_log" / "126_health_recovery_sanitize")
answer = c.request(sock, c.req_records(["health"]))
print(sorted(answer))
for kind in ("starvation", "recoveries", "guard"):
    print(kind, json.dumps(answer.get(kind)))
```

Expected (Feather; the Pico differs only in the addresses): the starvation record was taken by the last boot's
report (`valid` false: no record there), the recovery record of the run is empty, and the guard has counted the tour's
three watchdog resets as starvations. A kind's key is absent where the image has no such symbol; the decoded keys
(`failure_name`, `guard_flag_names`, ...) stand beside the record's fields, so the script needs no layout.

```
['cmd', 'exception_names', 'guard', 'map', 'panic_causes', 'recoveries', 'starvation']
starvation {"address": 537360080, "valid": false}
recoveries {"address": 537360112, "valid": true, "record": {"total": 0, "lastCheck": 0, "lastNameHash": 0, "lastUptimeMs": 0, "inProgress": 0, "escalatedAttempts": 0}}
guard {"address": 537401320, "valid": true, "record": {"bootCount": 4, "consecutive": 3, "total": 3, "lastFailure": 4, "lastDetail": 0, "flags": 1, "reserved": 0}, "failure_name": "starvation", "guard_flag_names": ["runOpen"]}
```

The guard's state outlives a reflash: clear it before the tour (`kvasir_bench.py poke --stale-ok build
126_health_recovery_sanitize 'Kvasir::BootGuard::state$' 0`, then `reset`), or the boot counts carry on.
