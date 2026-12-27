# 132_log_fan_out

One log record goes to several backends at once (`Kvasir_SDK/uc_log/src/uc_log/FanOutBackend.hpp`), and one of them
takes the record's level. The example brings its own log backend (`Backend.hpp`, through
`EXAMPLES_LOG_BACKEND_HEADER`, like 128_log_stress's variants) with three sinks:

- **`Rtt`**, the primary: an `RttLog` with a `LevelSplitRouter` layout, so warn and up get a channel of
  their own. Each channel has a thread ring and one ISR ring: 0 info thread (1 KiB, small on purpose), 1 info ISR,
  2 warn thread, 3 warn ISR. It uses `IsrPolicy::SingleLevel<SilentLevels<0>>` and `LossPolicy::Counted<>`, and has
  one duplex channel, `"echo"` (`DuplexChannels<DuplexChannelConfig<"echo", 256, 64>>`: 256 bytes up, 64 down).
- **`WarnBox`**: a black box that keeps warn and up. It has `write<Level>` / `finalizeTransfer<Level>`.
- **`Counter`**: level-blind; it counts whole records per context (thread, interrupt).

It judges itself: `FAN|DONE|ok=..|fail=..`.

## What it shows

- **`FanOutBackend<Primary, Others...>` as the firmware's log backend**: the record is produced once, and every sink
  gets it whole.
- **Levels**: a sink with `write<Level>` gets the record's level. The RTT backend routes on it, and the black box
  keeps only warn and up (4 of 7 records). The level-blind counter beside them gets every record (7 of 7). The
  fan-out is `levelAware` because at least one sink takes the level; a fan-out of level-blind sinks keeps one record
  path for all levels.
- **Losses stay with the primary**: a burst of 300 info lines overflows the RTT backend's 1 KiB info ring while a
  printer reads it. The counter still gets all 300 records. The "⚠ N log records lost" lines go to RTT alone: the
  next info record counts as 1 record, not 2. The warn ring is a ring of its own and loses nothing.
- **The Startup ISR contract, handed on**: the RTT backend's `SingleLevel` reaches Startup through the fan-out
  (`HW::ComBackend::singleIsrPriorityLevel`, a `static_assert`). Every enabled interrupt that may log must then be
  at one level, so SysTick's level 0 is declared silent. Without that, or with `-DEXAMPLE132_TWO_LEVELS` (a second
  alarm at priority 2), Startup refuses the list:

  ```
  error: static assertion failed due to requirement 'check': enabled interrupts that may log use more than one
  priority level, and this entry keeps one ISR context for all of them: an ISR at the higher level preempts one at
  the lower mid-record. Configure the entry per level (uc_log: IsrPolicy::PerLevel, preferred), declare the levels
  whose ISRs never log as silent (SilentLevels<...>, SysTick's level 0 typically), or use its masked-record mode
  (IsrPolicy::MaskedRecord): interrupt 1 (TIMER0_IRQ_1) - uc_log::ComBackend<Tag::User>
  ```

  Two sinks that both declare a contract are a `static_assert` in the fan-out itself.
- **Duplex channels, handed on** (`FanOutBackend.hpp` `DuplexMember`): the primary's `numDuplexChannels` and
  `DuplexChannel<I>` are the fan-out's (`static_assert`s: one channel, the very type `Fan::Rtt::DuplexChannel<0>`,
  named `echo`); the other sinks have none (a second sink with duplex channels is a `static_assert`). Check 4 writes a
  greeting up the channel; after the checks the main loop reads what a host sends down it and writes it back
  upper-cased, one `FAN|DUPLEX` line per chunk. The printer serves the channel as `duplex.0.sock` in the log
  directory (one client; named after the channel's ordinal). The greeting reaches a client that is connected when it
  is written (connect, then reset the board); one that connects later does not see it.

## Wiring

None.

## Expected log

On the Feather RP2350 and the Pico (RP2040), `132_log_fan_out_sanitize` under a printer: `ok=9|fail=0` (2026-10-21, with
the duplex check; `ok=8` before),
`kvasir_bench.py ub` = 0. How many records are lost depends on how fast the reader is: 22 on the Feather through a
J-Link; on the Pico 2 W through a Kvasir probe (2026-12-07, 12 boots each) 0-17 with the probe's release image and
182-240 with its sanitize image; 2026-12-12 over 36 boots 7-39 (median 11.5, 9 above 22) with the release image of
that day and 4-27 (median 6) with the 2026-12-07 one, 181-226 sanitize (plans/kvasir_probe/THROUGHPUT.md 1.1) (240 = nothing read while the burst ran: the ring's 60 arrived). A reader fast
enough loses none - the burst check asks only that some of the burst was kept, and that every loss was announced:

```
FAN|LEVEL|info 1
...
FAN|LEVEL|crit 1 (on purpose)
FAN|LEVEL|counter 7 records|black box 4 records
FAN|CHECK|1|the level-blind counter got all 7 records|ok
FAN|CHECK|1|the black box kept the 4 from warn up, none below|ok
FAN|ISR|1 ... FAN|ISR|20
FAN|ISR|counter 20 interrupt records
FAN|CHECK|2|every interrupt record counted|ok
FAN|BURST|1 of 300 ...
⚠ 3 log records lost on this channel (ring full, or no debugger)
...
FAN|BURST|warn after the burst
⚠ 10 log records lost on this channel (ring full, or no debugger)
FAN|BURST|done: counter 300 of 300, RTT info ring lost 22
FAN|CHECK|3|the counter got every burst record, the RTT backend's losses aside|ok
FAN|CHECK|3|the RTT info ring (1 KiB) kept what a reader took of the burst|ok
FAN|CHECK|3|the warn ring lost nothing, its record kept|ok
FAN|CHECK|3|the lost line went to the RTT backend alone (counter: 1 record, not 2)|ok
FAN|CHECK|3|every RTT loss announced|ok
FAN|CHECK|4|the greeting went out whole on the fan-out's duplex channel|ok
FAN|DONE|ok=9|fail=0
```

The duplex channel, from a shell while the printer runs (2026-10-21, both boards):

```
$ (printf 'hello fan-out'; sleep 1.5) | socat - UNIX-CONNECT:build/rtt_log/132_log_fan_out_sanitize/duplex.0.sock
HELLO FAN-OUT
```

and in the log `FAN|DUPLEX|1|echoed 13 of 13 bytes|HELLO FAN-OUT`. A client connected across a `kvasir_bench.py reset`
receives the greeting first: `132_log_fan_out: the fan-out's duplex channel 'echo' - send text, it comes back
upper-cased`.
