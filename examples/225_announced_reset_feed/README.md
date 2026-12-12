# 225_announced_reset_feed

The watchdog an image binds, fed while an announced reset waits for the log printer
(`Kvasir_SDK/src/kvasir/Runtime/AnnouncedReset.hpp`). A tour over two boots, like 90.

A printer that armed the announced-reset block and then died without ending its session (killed, or its terminal
closed) never acks. The firmware's next announcement then waits its whole ack bound, ~0.5 s. That is longer than a
short watchdog, so the watchdog's reset would come instead of the one announced: a boot ROM reboot into an update
would turn into a plain watchdog reset. `AnnouncedReset::WatchdogFor<Tag::User>` names the image's watchdog, and every
poll of the wait feeds it.

## What it shows

- **The binding**, next to the watchdog's alias:

  ```cpp
  template<>
  struct Kvasir::AnnouncedReset::WatchdogFor<Kvasir::Tag::User> {
      using type = ::Watchdog;
  };
  ```

  `announce()` and `announceVia()` find it where they are instantiated (`Port::LateT`); `Health::WatchdogFront`'s
  `feed(AnnouncedResetKey)` feeds it, gated watchdog or not. An image without the binding waits unfed.
- **Step 0, fed**: a 200 ms watchdog armed, then the announcement on the example's own block, armed as a printer arms
  it and never acked. It runs through `announceVia()` with the chip's microsecond counter, as `announce()` waits. The
  wait times out after more than twice the watchdog's timeout, and the chip runs on.
- **Step 1, not fed**: the same wait with a `Feed` that does nothing, as an image without the binding waits. The
  watchdog resets the chip in the middle of it, and the next boot's reset cause is the watchdog's timeout. The real
  printer is asked to stay away first (`announce(1000)`), as before every reset of the chip's own (90).

## Running it

```
python3 Kvasir_SDK/tools/kvasir_bench.py flash test_examples/build_pico2w 225_announced_reset_feed_sanitize
python3 Kvasir_SDK/tools/kvasir_bench.py wait-for test_examples/build_pico2w 225_announced_reset_feed_sanitize 'WDFEED.DONE' --timeout 30
```

## Wiring

None.

## Expected log

```
225_announced_reset_feed: reset cause ...: the tour starts, printer listening
WDFEED|STEP|0|fed|a 200ms watchdog, a printer that armed the block and never answers
WDFEED|WAIT|500ms|the watchdog's timeout 200ms
WDFEED|CHECK|timed_out: no ack from a printer that died|ok
WDFEED|CHECK|the wait outlasted the watchdog twice over, and the chip ran on|ok
WDFEED|STEP|1|not_fed|the same wait unfed: the watchdog's reset comes in the middle of it
... the boot after the watchdog's reset ...
WDFEED|JUDGE|1|not_fed
WDFEED|CHECK|reset_cause: the watchdog's timeout, in the unfed wait|ok
WDFEED|DONE|ok=3|failed=0
```
