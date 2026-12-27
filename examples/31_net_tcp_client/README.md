# 31_net_tcp_client

The board as a client. It connects to a host on the LAN, sends a line of telemetry every
two seconds, logs whatever comes back, and reconnects with a backoff when the connection
fails or the peer hangs up. pico-examples' `tcp_client`.

## What it shows

- **`Kvasir::Net::TcpClient`** (`node.tcp_client()`): one outbound connection with every
  phase named (`idle`, `resolving`, `connecting`, `established`, `closing`, `closed`,
  `failed`); `failure()` says whether a connection was ever made, `reason()` how one
  ended.
- **`connect(IpAddr, port)`** with an address the `"192.168.1.10"_ip` literal parses at
  compile time; `connect(name, port)` would resolve a name through the network's DNS
  first. `client.service(tick)` every pass moves it along.
- **A reconnect policy**: 1, 2, 4 ... 30 s between attempts (`std::min(backoff * 2,
  MaxBackoff)`), reset on success.
- **The stream**: `send()` returns what the queue took (a short write is a value, not an
  error); `receive()` into a buffer. The line is assembled in a `Kvasir::Net::TextWriter<96>`
  whose capacity is `static_assert`ed against the line's worst case, so its clamp cannot
  fire. The send period is an `HW::Every<Clock>` restarted from each send (`skipTo`): the
  lines that fell into an outage are not sent in a burst after the reconnect.
- **The die temperature** through `Adc::readOnce<HW::Adc::TempChannel>()`: the sensor's
  channel is the chip package's (4 on the RP2350A, 8 on the RP2350B), checked against the
  ADC config at compile time; `HW::Adc::toDeciCelsius` gives signed tenths, so a cold
  board sends `temp -3.2`.
- `HW::startNode`, `HW::LinkWatcher` and the `LinkLed` (with `HW::LedPinConfig` in the
  Startup list) as in `26_net_hello`.

## Wiring

As `26_net_hello`. Set `TargetHost` and `TargetPort` at the top of `main.cpp` to the PC,
and run `nc -l 5000` there.

## Expected

On the PC:

```
kvasir-example line 1 uptime 12 temp 27.3
kvasir-example line 2 uptime 14 temp 27.4
```

Anything typed there is logged by the board as `tcp client: 6 bytes from the peer: hello`.
Without a listener: `tcp client: connection failed (refused), next try in 2000ms`. Before the board has an address:
`tcp client: no address to connect from (...)`, and the same retry.
