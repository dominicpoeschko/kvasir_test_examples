# 242_turned_device

A driver that is an object, turned by the Startup list. A device object does all its work in `turn()`. One that nobody
turns is silent: nothing goes to its part, nothing is logged, and `set()` looks as if it worked. Two lamps on a
simulated bus, one listed, one forgotten. Both RP chips.

## What it shows

- **`Kvasir::Startup::Turned<object>`** (`kvasir/Port/Extends.hpp`): an object of static storage as an entry of the
  Startup list. `Startup::run<Kvasir::Hook::MainLoop>()` turns it with everything else, in list order, and `runTurn`
  gets what its `turn()` returns.
- **The trap it is for**: the second lamp is neither listed nor turned by hand. Its `link()` stays `starting` and its
  `turns()` stays 0. The compiler warns about a device object that is never used at all (`-Wunused-variable`), but not
  about one that only gets a `set()`.
- **It is a choice, not a must.** A device that is a local of main or a member of a class cannot be listed. Its owner
  turns it: `device.turn();` in the loop, as in 48 and 234.
- **Not both.** `Startup::DrivenByHand<Turned<object>>` declares that the application turns the object itself; with the
  object also in the list that does not compile.
- An object of static storage has its initial values in flash, and startup copies them to RAM.

## Wiring

None.

## Expected log

Pico 2 W, `242_turned_device_sanitize`, no sanitizer report (the line of the bring-up itself is left out):

```
242_turned_device: two lamps, one in the Startup list, one that nobody turns
in the list: answering, turned true, brightness 80
forgotten:   starting, turned false, brightness 0
TURNED|DONE|ok=2|fail=0
```
