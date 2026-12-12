# 215_onewire_checked_slots

kvasir_devices' 1-Wire slot timing (`OneWire.hpp`, `Config::slotTiming`), seen from an interrupt that stands in for a
heater's mains-synchronous one: TIMER0's alarm 0 fires every millisecond, works 40 us and notes how late it started
against its comparator time. Two phases of 10 s each run MAX31820 conversions (21's sensor and pin), one bus each:

- **A, masked** (the default): the alarm is held off for as long as a slot's timed part masks interrupts.
- **B, checked + SlotGate**: nothing is masked, and the gate keeps every timed part clear of the alarm.

It judges itself: `ONEWIRE|DONE|ok=..|fail=..` (a ctest with `-DKVASIR_DEVICE_TESTS=ON`).

## What it shows

- **`OneWireSlotTiming::masked`**, `OneWireDefaults`' default and the old code: interrupts are masked over each timed
  part of a slot, at most the 70 us presence wait and the 65 us write-0 low pulse. An interrupt due in one starts the
  rest of it late; the alarm's worst lateness in A shows that (judged: >= 30 us).
- **`OneWireSlotTiming::checked`**: nothing is masked. Each timed part (presence sample, write-1, write-0, read) is
  measured against its MAX31820 maximum; an overrun restarts the transaction from its reset pulse
  (`timingFaults()`, `lastTimingFault()` - which part, how long), `timingRetries` restarts in a row fail it.
- **`Config::SlotGate::open(std::chrono::microseconds length)`**, asked before each timed part: here a part may start
  when it ends, with a 10 us guard, before the alarm's next firing as scheduled, or once that firing and its handler
  are over. The handler publishes its next comparator time in an atomic (the TIMER's low word as a 32-bit duration).
  The same shape as jbc_solder_station_fw's `HalfCycleTimer::quietFor`. B's lateness is judged: <= 10 us.
- **The SlotTimer**: by default the Clock's `ShortInterval` (`HW::SystickClock` has one, 214); a `static_assert`
  says so.
- **Two `OneWire` instantiations on one pin are two state machines**: only one runs at a time. A phase ends by letting
  the transaction in flight finish and then holding its bus (`acquire()`), so its sensor starts no other.
- **`Max31820Defaults::retryDelay`** set to 5 ms: without a sensor the bus still runs a presence wait every few
  milliseconds, so phase A's masked waits still meet the alarm.
- **A presence probe before the phases**: Read ROM (33h) on the masked bus and the ROM code's family code 28h
  (MAX31820 "Read ROM [33h]", "64-Bit Lasered ROM Code"). It decides whether the readings are judged. A line with no
  part on it and no pull-up can read low at the presence sample, so a seen presence pulse alone does not count.

With a sensor the readings are judged too: readings in both phases, and no failed transaction in B. Without one the
log says `no presence` and only the alarm's numbers are judged. The presence wait is masked too, so they still mean
something.

## Wiring

As 21: the sensor's data pin on `onewire` (Feather: D6, Pico boards: GPIO9) with a 4.7 k resistor to 3V3, GND to
GND, VDD to 3V3. Parasite power is not supported.

## Expected log

Pico 2 W (RP2350, 150 MHz), no sensor wired, `215_onewire_checked_slots_sanitize` (2026-11-07; `kvasir_bench.py ub`
= 0):

```
215_onewire_checked_slots: 1-Wire on GPIO9, TIMER0 alarm 0 every 1ms working 40µs, phases of 10s
ONEWIRE|SENSOR|no presence: ROM 0x0000000000000000 is no MAX31820's|readings not judged
ONEWIRE|A masked|alarm worst 62µs late|13 of 10000 firings over 10µs|readings 0|errors 12
ONEWIRE|B checked|alarm worst 1µs late|0 of 10000 firings over 10µs|readings 0|errors 12|restarts 0
ONEWIRE|CHECK|each phase's last transaction ended|ok
ONEWIRE|CHECK|A masked: alarm worst 62µs late, >= 30µs|ok
ONEWIRE|CHECK|B checked + gate: alarm worst 1µs late, <= 10µs|ok
ONEWIRE|SKIP|readings|no presence
ONEWIRE|DONE|ok=3|fail=0|no presence
```

That board's GPIO9 has no pull-up: the line reads low at the presence sample, so every transaction runs to its end
and reads all zeros. The Max31820 driver refuses an all-zero scratchpad, hence 12 errors a phase, one per conversion
cycle. Five sanitize runs gave A 62..63 us (11..14 firings over 10 us) and B 1 us (0 over). `release_log` gave A 64 us and B
0 us.

Without the gate (`SlotGate` left at `OneWireAnyTime`, one trial run) B's lateness was still 1 us, since nothing is
masked. But the alarm then landed inside timed parts: 10 restarts in 10 s, the last a read part that took 48 us
(limit 15). With the gate: 0.

With a sensor: `ONEWIRE|SENSOR|ROM 0x..28` (CRC byte at the top, family code 28h at the bottom), readings in both
phases (about twelve each), `B checked ... errors 0`, and `ok=5`. Not run with a sensor yet.

The A check depends on where the alarm lands. It lands at random against the bus's slots, and with a sensor a phase
has about twelve conversion cycles, each with 16 write-0 slots and 2 presence waits. Each cycle gives roughly a 0.6
chance that the alarm lands in a part's first 35..40 us, so a phase misses every one with odds of about 1 in 2000.

RP2040 (`build_pico`) and the Feather (`build`): built warning-free in all four variants, not run.
