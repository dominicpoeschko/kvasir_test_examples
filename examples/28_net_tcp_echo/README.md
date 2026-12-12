# 28_net_tcp_echo

A TCP server on port 7 that sends every byte back, several connections at once, each
served in turn from the one loop. pico-examples' `tcp_server`.

## What it shows

- **A TCP service**: `port_.service(handler, onAccept)` accepts what is pending on the
  listening port and visits every open `TcpStream` on it; a peer that hung up and left
  nothing behind is closed by the port itself.
- **`Kvasir::Net::pipe(in, out)`**: the zero-copy loop that moves bytes from one stream's
  receive queue into another's send queue (here the same stream), as much as fits.
- **The connection pool**: `node.tcp(port)` draws from the node's pool, sized in
  `NetSizing` (four connections); a fifth client waits in the listen backlog. The
  "closed" figure is derived (accepted minus the port's `active()` connections), not
  counted per pass, so it cannot double count a stream that stays visible for a pass
  after it closed.
- `HW::startNode`, `HW::LinkWatcher` and the `LinkLed` (with `HW::LedPinConfig` in the
  Startup list) as in `26_net_hello`.

## Wiring

As `26_net_hello`.

## Expected

```
nc kvasir-example.local 7            # type, and it comes back
```

The log:

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
28_net_tcp_echo: echo on TCP 7, up to 4 connections, statistics every 10s
tcp: connection #1 from 192.168.1.20 port 51234
tcp: 1 connections accepted, 0 closed, 42 bytes echoed
```
