# 228_net_warm_restart

A restart the firmware plans keeps the Ethernet link. The board comes up on the network, runs 20 s and restarts
itself as a planned reset (what a firmware update or a settings change does); after that restart the W5500 is not
reset, so the link partner never sees the link go and its DHCP server answers the first DISCOVER.

## What it shows

- **`Kvasir::Runtime::Standard`'s BootGuard as the boot's memory of why it restarted**: `Guard::plannedReset()` right
  before `Kvasir::Bootrom::reboot()`, `Guard::report().verdict == Verdict::planned` on the next boot. A power-on, a
  fault, a watchdog or a debugger reset gives another verdict.
- **`W5500Raw::startWarm()`** before the first `poll()`: a chip that answers (VERSIONR 0x04) with its link up
  (PHYCFGR.LNK) keeps its PHY - socket 0 is closed and opened again in MACRAW, SHAR and the buffers written as on a
  cold start, but no RSTn pulse and no MR.RST. RSTn resets the PHY (W5500 datasheet 4.1, PHYCFGR OPMD), which is what
  made every restart a link flap. A chip that does not answer, has no link or whose socket does not close takes the
  cold path.
- **The cost of the cold path in the log**: the time stamp of `net: link up, <address>` (LinkWatcher) is the time
  from boot to an address - cold the PHY's ~1.5 s autonegotiation first, and a host whose link went down may miss the
  first DISCOVER (one more 3-5 s DHCP retry); warm ~1.1 s (the DHCP exchange alone).
- On a radio board (Pico 2 W, Pico W) the link driver has no `startWarm` (`if constexpr(requires ...)`): the example
  restarts, the radio comes up cold every time.

## Wiring

The W5500 board (`pico2_w5500`, `pico`): as 26_net_hello, Ethernet to a host with a DHCP server.

## Expected log

```
       0 ms  boot: test_examples(...) reset cause: powerOn
             board: ...
       6 ms  228_net_warm_restart: boot 1, fresh - a W5500 starts cold
    1534 ms  w5500 raw: link up, 100 Mbit full duplex (PHYCFGR 0xbf)
2600-6000 ms net: link up, 10.42.0.x / 255.255.255.0 via 10.42.0.1, ...
   20005 ms  228_net_warm_restart: restarting (planned)
       0 ms  boot: test_examples(...) reset cause: watchdogTimer
       6 ms  228_net_warm_restart: boot 2, planned - a W5500 starts warm
       6 ms  w5500 raw: warm start, link kept, 100 Mbit full duplex (PHYCFGR 0xbf)
    1093 ms  net: link up, 10.42.0.x / 255.255.255.0 via 10.42.0.1, ...
```

On the host, `journalctl -k` shows the link go down at the power-on (or a flash) only, not at the planned restarts.
Ran on the Pico 2 + W5500 board (2026-12-03, sanitize, build_pico2): boots 2 and 3 warm, the address at 1093 ms; the
host's `enp6s0f1` went down once, at the flash, not at the planned restarts; 0 sanitizer reports.
