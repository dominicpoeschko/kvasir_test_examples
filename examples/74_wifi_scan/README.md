# 74_wifi_scan

Every ten seconds the radio sweeps the channels and logs the networks it heard, strongest
first: name, signal, channel, security. No network is joined. pico-examples'
`pico_w/wifi/wifi_scan`. Pico 2 W only.

## What it shows

- **`eth.start_scan()`, `scanning()`, `scan_results()`, `scan_generation()`**
  (`kvasir/Net/drivers/Cyw43/Cyw43Raw.hpp`): a scan is asynchronous; the table fills from the
  escan events as they arrive, ordered by signal, and the generation counter says when a
  sweep has finished. `scan_heard()` and `scan_hidden()` count what did not make the table.
- **`Kvasir::CYW43::describe(Security)`**: open, WEP, WPA, WPA2, read off the beacon's IEs.

## Wiring

None. The LED is on while a sweep runs.

## Expected log

```
board: Raspberry Pi Pico 2 W (RP2350A, 150 MHz, 4 MiB flash)
74_wifi_scan: a scan every 10s
sweep #1 started
sweep #1: 6 networks (14 heard, 2 hidden)
  chaos                             -41 dBm  ch  6  wpa2
  FRITZ!Box 7590 XY                 -67 dBm  ch 11  wpa2
```
