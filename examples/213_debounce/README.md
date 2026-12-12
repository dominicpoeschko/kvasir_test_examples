# 213_debounce

A push button debounced with kvasir_devices' `Kvasir::Debounce`, its raw edges and its debounced
press and release logged side by side.

## What it shows

- **`Kvasir::Debounce<Clock>{rise, fall, initial}`** (`kvasir/Devices/Debounce.hpp`): one bool
  debounced against the clock's own duration - integer SysTick ticks, no floating point. One
  settle time per direction: a press counts after 5 ms (it only has to outlast a spike on the
  wire, and is late by as much), a release after 20 ms (longer than the drop-outs of a contact in
  the middle of a press). `Debounce{settle}` is the same time both ways.
- **The rule.** A level counts once the pin has read it without a break for the settle time;
  every bounce back restarts the wait. So the debounced edge comes a settle time after the *last*
  raw edge of a burst (plus at most one loop turn), and a spike or a drop-out shorter than the
  settle time produces raw lines but no debounced one.
- **`update(raw, now)` on every loop turn**, true when `value()` changed; `value()` drives the LED.
  The debouncer starts at the level the pin reads at start, so a button held during boot is no
  press.
- **The same at build time.** `update()` is `constexpr`: a `static_assert` runs a bouncing press,
  a drop-out while held and a release through it on the board's clock type.

## Wiring

A push button between the board's button pin and **GND** (`Pin::button`: D5 = GPIO5 on the
Feather and the RP2350B table, GPIO22 on the Pico 2 / Pico + W5500 boards, GPIO16 on the Pico 2 W
/ Pico W). No resistor: the internal pull-up does it.

## Expected log

```
boot: test_examples(...213_debounce_release_log...) reset cause: por
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
213_debounce: button between GPIO5 and GND; a press counts after 5ms, a release after 20ms
button up at start
raw down +0µs
raw up +212µs
raw down +431µs
debounced press: 3 raw edge(s), 5433µs after the first, 5002µs after the last
raw up +0µs
debounced release: 1 raw edge(s), 20003µs after the first, 20003µs after the last
raw down +0µs
raw up +1180µs
```

The raw edges and their times differ with every press and every switch (a clean one shows a
single raw edge per change). "after the last" is the settle time plus at most one loop turn: 5 ms
for a press, 20 ms for a release. The last two lines are a tap shorter than 5 ms: raw edges, no
debounced press. A burst logs its first 8 raw edges; the debounced line counts all of them. Not
run on a board yet (written 2026-11-07 without one): the log above shows the shape, its numbers
are not measured.
