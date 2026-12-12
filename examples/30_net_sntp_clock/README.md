# 30_net_sntp_clock

A wall clock. The host services fetch the time from `pool.ntp.org` over SNTP; the board
keeps it on its own clock, logs it every second and shows it on the OLED if one is
attached. pico-examples' `ntp_client`, with a display.

## What it shows

- **SNTP from Node's host services**: the time server is resolved by name once DHCP has
  handed over a resolver, queried, and re-queried on the stack's poll interval. The sample
  is an offset, not a clock set: the stack never steps a clock. The offset adopted and the
  one logged are the same figure, RFC 4330's `offset` (the round trip halved out); the
  stack is asked once a second and a sample counts as new when its `local` moved.
- **Keeping wall time**: `unix = local + offset` from the sample, as
  a `std::chrono::sys_time` (Unix time is `system_clock`'s epoch); the civil date and time
  come from `<chrono>`'s own calendar - `floor<days>`, `year_month_day`, `hh_mm_ss` - which
  libc++ ships `constexpr` and without a time zone database, so the epoch and the
  billionth second are `static_assert`s and there is no calendar arithmetic in the example.
- **The OLED next to the network**: two drivers on one loop, each with its own
  `turn()` (`common/Oled.hpp` on `HW::I2cBus`). Without a display the page is drawn
  into nothing and the log still runs. `HW::startNode`, `HW::LinkWatcher` and the
  `LinkLed` (with `HW::LedPinConfig`) as in `26_net_hello`.

## Wiring

As `26_net_hello`, plus the OLED on the I2C header.

## Expected

The panel shows `12:34:56 UTC` and the date; the log:

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
30_net_sntp_clock: time from pool.ntp.org on the OLED, a line every 1s
sntp: offset 1788000000000ms (stratum 2, round trip 18ms)
2026-09-06 12:34:56 UTC
```

Durations print with their unit attached and no space (`18ms`).
