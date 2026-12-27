# 26_net_hello

The board on the network: a W5500 Ethernet module, the software TCP/IP stack, DHCP for an
address, mDNS for a name, SNTP for the time. Nothing is served yet; this is the bring-up
every other `net_*` example starts from.

## What it shows

- **`common/Net.hpp`**: the SPI bus the W5500 hangs on, the stack's sizing (`NetSizing`:
  four TCP connections, 2 KB rings), the node's configuration (`NetCfg`: MAC, hostname,
  DHCP) and the link driver type `Eth`. The stack is the `net` repo's header-only TCP/IP
  over the W5500 in MACRAW mode; the chip is a bare Ethernet controller and everything
  from ARP up runs on the RP2350.
- **`Kvasir::Net::Node<Eth>`**: the driver, the TCP connection pool and the host services
  (mDNS, DNS, SNTP, PTP) as one object, with the boot sequence done once.
- **The stack's key as a constructor argument**: `Node{config, HW::harvestEntropy()}`.
  `HW::harvestEntropy()` (`common/Entropy.hpp`, the one thing the stack cannot do for
  itself) stirs four TRNG fills (on the RP2040 512 ring-oscillator samples) through
  `Kvasir::Net::EntropyPool` into a 128-bit `Kvasir::Net::SecretKey`, which keys
  SipHash-2-4 for the RFC 6528 initial sequence numbers, the ephemeral ports and the DNS
  ids. There is no node, driver or stack without one, so nothing goes out unkeyed; the
  node is a static inside `main` because global constructors run before the Startup list
  has the TRNG out of reset.
- **`HW::startNode(node)`**: what every net example does once the node exists - bring the
  link up (on a radio board, join the network stored on the board: the top-level README,
  "The radio's network").
- **`Kvasir::Net::ServiceGroup`**: the one list a main loop pumps. `group.poll()` runs the
  driver, the stack and the host services and hands back a `Tick {now, ready,
  link_changed}`; members are pumped in order once the link is ready, or always if they
  say so (the link LED).
- **`HW::LinkWatcher`**: the addresses in the log on the tick the link becomes ready, a
  warning on the one it goes. The LED is `LinkLed`'s, which is why `HW::LedPinConfig` is
  in the Startup list next to `HW::NetPinConfig` (which owns the link's pins only).
- **The SNTP sample**: RFC 4330's offset is what to add to our clock to get Unix time, so
  on a clock that started at boot it is the Unix epoch itself; the round trip is the
  sample's figure of merit.
- **One source for both links**: `HW::Board::Wifi` (the board header) says whether the
  link is the radio or the W5500; the banner keys on it with `if constexpr`, no
  preprocessor. On the Pico 2 W the first line reads `CYW43439 on PIO SPI at 37500000 Hz`.

## Wiring

A W5500 module on the SPI header: SCK, MOSI, MISO, CS on `eth_cs` (Feather: D25), RST on
`eth_rst` (D24), 3V3 and GND. An Ethernet cable to a network with DHCP. On the Pico 2 +
W5500 board (`-DEXAMPLES_BOARD=pico2_w5500`) the wiring is the board's.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
26_net_hello: W5500 on SPI0 at 18750000 Hz, hostname kvasir-example
net: link up, 192.168.1.57 / 255.255.255.0 via 192.168.1.1, dns 192.168.1.1, mdns kvasir-example.local
sntp: unix time 1788000000123ms, unix epoch offset of our clock 1788000000000ms (stratum 2), round trip 18ms
net: ready true, 1234567 loop turns in 10s
```

Durations print with their unit attached and no space (`1788000000123ms`, `10s`).

`ping kvasir-example.local` answers. The LED blinks fast without a link, slowly while
waiting for DHCP, and flashes every two seconds once addressed.
