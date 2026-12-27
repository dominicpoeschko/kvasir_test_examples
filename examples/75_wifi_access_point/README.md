# 75_wifi_access_point

The board is the network: the radio starts as a WPA2 access point with a fixed address, a
DHCPv4 server hands addresses to what joins, and a TCP echo on port 7 answers.
pico-examples' `pico_w/wifi/access_point`. Pico 2 W only.

## What it shows

- **`eth.start_ap(AccessPointConfig)`** (an access point that does not start means no DHCP
  and no echo either: the radio's LED blinks fast instead) (`kvasir/Net/drivers/Cyw43/Cyw43Raw.hpp`): the radio's
  other role, with the SSID, passphrase, address, mask and channel; the driver's own DHCP
  client is off in this role.
- **`Kvasir::Net::DhcpServer<Eth::Stack>`** (`net/DhcpServer.hpp`): a lease pool for the stations, a
  service in the `ServiceGroup` like any other. The pool is a `constexpr` config checked
  at compile time: inside the access point's subnet end to end (`Kvasir::Net::to_uint32`), usable
  host addresses, not overlapping the AP's own address, and no bigger than the stack's
  lease table (`NetCfg::Traits::dhcpLeases`), which the server would otherwise clamp
  silently.
- **Credentials as data**: an access point's are the board's own, so they are in the
  source; the station examples read theirs from the board's flash (the top-level README, "The
  radio's network").

## Wiring

None.

## Expected log

```
board: Raspberry Pi Pico 2 W (RP2350A, 150 MHz, 4 MiB flash)
75_wifi_access_point: AP "kvasir-ap" on channel 6, 192.168.42.1 / 255.255.255.0, DHCP pool 192.168.42.100 +8, echo on TCP 7, statistics every 10s
access point up: join "kvasir-ap" and nc 192.168.42.1 7
tcp: connection #1 from 192.168.42.100
dhcp listening true, echo: 1 connections, 42 bytes
```
