# 227_net_loss_recovery

The TCP echo of `28_net_tcp_echo` on a stack with every part of loss recovery switched on, and
what each of them did.

## What it shows

- **`TcpFeatures` in the sizing**: `lossProbe` (RFC 8985: a lost tail costs two round trips, not a
  timeout), `proportionalRate` (RFC 9937: the window comes down over the round trip),
  `forwardRto` (RFC 5682: a timeout a delay caused is taken back) and `duplicateSack` (RFC 2883 /
  3708: duplicates are reported, and a recovery that was needless is taken back). Each is off by
  default and needs `sack`. What each is worth, measured: `docs/Net/Tcp.md` of kvasir_devices,
  "What acts on the window in a recovery".
- **What needs no switch**: after a timeout the whole flight is repaired in slow start
  (`tcpTimeoutRepairs`).
- **A configuration of the example's own** beside the shared one: `RecoveryCfg : NetCfg` with
  its own `Traits`, and the link driver of that in the Startup list.
- **The counters** in `eth.host.stats`, every ten seconds.

## Wiring

As `26_net_hello`.

## Expected log

On a Pico 2 W (`227_net_loss_recovery_sanitize`, a radio link, three transfers of several megabytes):

```
227_net_loss_recovery: echo on TCP 7, up to 4 connections, statistics every 10s
tcp: connection #1 from 192.168.1.110 port 34520
tcp: 1 connections accepted, 768648 bytes echoed, 0 timeouts, 0 repairs behind them
...
tcp: 3 connections accepted, 7362560 bytes echoed, 0 timeouts, 0 repairs behind them
tcp: 0 loss probes, 0 recoveries, taken back: 0 timeouts, 0 recoveries
tcp: duplicates: 269 reported to peers, 2 heard of from them
```

The peer sends segments again that had arrived (the duplicates reported). On a clean cable all of them stay at
zero; on a radio link, or with the PC's interface losing and
reordering frames (`tc qdisc ... netem`), they move. Send it something large:
`nc kvasir-example.local 7 < bigfile > /dev/null`.
