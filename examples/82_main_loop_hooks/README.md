# 82_main_loop_hooks

A main loop that calls no driver by name. Every peripheral that needs a turn of the loop says so in
its own type, and the loop runs them all with one line:

```cpp
while(true) {
    Startup::run<Kvasir::Hook::MainLoop>();   // every listed entry's MainLoop functions, list order
    application();
}
```

## What it shows

- **`Kvasir::Hook::MainLoop` and `Startup::run<Hook>()`** (`kvasir/Port/Extends.hpp`). A driver
  declares `using Extends = Kvasir::Startup::Extend<Kvasir::Hook::MainLoop, &X::turn>;`;
  `run<Hook>()` is a fold of direct calls over every listed entry's `Extends`, in Startup-list
  order: the same code as the hand-written calls, without the list of them in `main()`.
- **Who is on the hook here**: `StackProtector` (the SDK's own), the queued I2C bus (`HW::I2cBus`:
  `I2CQueued.hpp` declares its `turn()` - timeouts and the stuck-bus recovery), and two
  example-local drivers:
  - `Heartbeat` blinks the LED from a `Kvasir::Deadline` of its own,
  - `Prober` reads one byte from address 0x77 every 200 ms on the bus, the callback (I2C
    interrupt) records into one atomic word, and a `Kvasir::Deadline` of 50 ms is its own timeout
    on top of the bus driver's ~10 ms.
- **List order is call order**: `Heartbeat, I2c, Prober`. Prober comes after the bus, so in each
  turn the bus has run its timeouts before Prober looks at its result. The two local drivers stamp
  the order they ran in, and every turn checks it.
- **The loop calls none of them by hand** - `StackProtector::turn()` included. Each driver counts
  its turns, and at the end the counts must equal the loop's own: a driver also called by hand would
  count twice. (What Hooks.hpp cannot enforce: that the loop calls `run<MainLoop>()` at all.)
- **`Kvasir::Deadline<Clock>`** (`kvasir/Util/Periodic.hpp`): a one-shot, stopped by default (it
  reads no clock during static initialisation), `restart(in)`, `armed()`, and `due()` true exactly
  once when it expires.

## Wiring

None. With nothing on the STEMMA QT connector the probes come back NAK (the Feather's connector
has pull-ups); on a board without pull-ups on the I2C pins they come back as bus faults, or - if the
recovery never ends - Prober's own deadline gives them up. Either way every probe is concluded.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
82_main_loop_hooks: Heartbeat every 250ms, an I2C probe of 0x77 every 200ms (timeout 50ms), verdict after 3s
HOOKS|DONE|turns=...|heartbeat=...|prober=...|order_errors=0|probes=14|answered=14|acked=0|timeouts=0|ok=4|fail=0
```

`turns`, `heartbeat` and `prober` are the same number. A check that fails is logged as
`HOOKS|FAIL|<what>` before the `DONE` line.

## Run it

From `kvasir_work`, the Feather on its probe (`build_pico` and the Pico's probe for the RP2040):

```
B=test_examples/build T=82_main_loop_hooks_sanitize
JLINK_PROBE="Base Black" python3 Kvasir_SDK/tools/kvasir_bench.py printer start $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py flash $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py wait-for --timeout 30 $B $T 'HOOKS\|DONE'
```
