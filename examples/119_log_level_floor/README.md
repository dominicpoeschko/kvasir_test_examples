# 119_log_level_floor

A log backend of the firmware's own next to the RTT one: a "black box" that sends every record to RTT and keeps
a RAM copy of the warn, error and crit ones. It is level-aware, and it declares `kLevelFloor = warn`, so warn,
error and crit share one backend instantiation. It judges itself (`FLOOR|DONE|ok=..|fail=..`), then replays the
black box into RTT: the kept records arrive a second time, decoded by the printer with their own levels and times.

## What it shows

- **A second backend**: `uc_log::ComBackend<BlackBoxTag>` + `uc_log::LogClock<BlackBoxTag>`, chosen for one scope
  with `UC_LOG_SCOPE_BACKEND(BlackBoxTag)` (namespace `Monitored`); everything else logs through `HW::ComBackend`.
- **A level-aware backend**: `initTransfer<Level>()`, `write<Level>(span)`, `finalizeTransfer<Level>()` - the black
  box keeps only `Level >= warn`. Such a backend gets a `LevelBoundBackend` - a Printer, a record frame, the
  formatters - per level.
- **`static constexpr uc_log::LogLevel kLevelFloor = uc_log::LogLevel::warn`** (uc_log
  `detail/LevelBoundBackend.hpp`, `canonicalLevel`): every level from the floor up resolves to the floor's
  backend; below it the levels stay apart (static_asserts at the top of main.cpp; `FLOOR|WRITE` logs the address of
  each level's `write`: one for warn, error and crit). The level of a record travels in its format string, so the
  wire does not change - the replay decodes the stored bytes to `warn`, `error`, `crit` again.
- **What it saves**: release_log `.text` 6376 B with the floor, 6908 B without (`-DEXAMPLE119_NO_FLOOR`, which
  also turns the static_asserts around) - 532 B for 15 log sites, more with more sites and argument types.
- Declare a floor only for a backend that treats those levels alike: one that routes by level
  (an `RttLog` with a `LevelSplitRouter` layout) must not have one.

## Wiring

None.

## Expected log

Feather RP2350, 2026-10-08, sanitize, 0 UB reports:

```
FLOOR|WRITE|info 0x100014d5|warn 0x100014c9|error 0x100014c9|crit 0x100014c9|ok
debug [monitored] round 1: debug, not kept
info  [monitored] round 1: info, not kept
warn  [monitored] round 1: warn, kept
error [monitored] round 1: error, kept
crit  [monitored] round 1: crit, kept
...                                                  (3 rounds)
FLOOR|KEPT|9 records, 108 B in the black box (warn, error, crit of 3 rounds)|ok
FLOOR|DONE|ok=2|fail=0
FLOOR|REPLAY|the black box's 9 records follow
0.260 ms warn  [monitored] round 1: warn, kept        (the original times and levels)
...
FLOOR|REPLAY|end
```

Built for the Pico (RP2040), not run there yet.
