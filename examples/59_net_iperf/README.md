# 59_net_iperf

The board as an iperf2 server. `iperf -c <board>` measures TCP throughput into it,
`iperf -c <board> -u -b 10M` UDP throughput, and for UDP the board sends back the loss,
reordering and jitter report an iperf server does, so the client prints both sides.
pico-examples' `pico_w/wifi/iperf`, over the W5500.

## What it shows

- **`Kvasir::Net::iperf::TcpServer`** and **`Kvasir::Net::iperf::UdpServer`** (`net/Iperf.hpp`, new for
  this example; kvasir_devices `docs/Net/Iperf.md`): two services on port 5001 in the `ServiceGroup`.
  The TCP one is a sink that logs each connection's bytes and rate when it closes; the
  UDP one counts datagrams by iperf's sequence number and answers the last one with the
  `server_hdr_v1` report.
- **`take_interval()`**: the bytes since the last call, for the once-a-second line.
- **The knobs**: `NetSizing` in `common/Net.hpp` (TCP window, packet pool) and the SPI
  clock of the W5500 are what the numbers depend on.

## Wiring

The W5500 module as in 26.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
59_net_iperf: iperf2 server on TCP and UDP 5001
net: link up, 192.168.1.42 / 255.255.255.0 via 192.168.1.1, dns 192.168.1.1, mdns kvasir-example.local
run: iperf -c kvasir-example.local -t 10 -i 1   (or -u -b 10M for UDP)
iperf tcp: connection from 192.168.1.10 port 51234
tcp: 2621440 bytes in 1s = 20971 kbit/s
iperf tcp: 26214400 bytes in 10012ms from 192.168.1.10 port 51234: 20946 kbit/s
iperf udp: 8503 datagrams, 12500000 bytes in 10001ms, 0 lost, 0 out of order, jitter 120us
```

On the client: `iperf -c kvasir-example.local -t 10 -i 1` prints its own report; with
`-u` it also prints the server's.
