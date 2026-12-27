# 237_ch390_backpressure

A link that is slower than its cable, in both directions. The CH390 module of `220_ch390_net_hello` takes 100 Mbit/s
from the wire and hands it over at 12.5 on the SPI bus. What arrives faster than that has to be held back at its
sender; what the board wants to send faster has to wait, without everything else waiting behind it. One example for
both, because it is one question - what happens when the bus is the bottleneck - and each half is one load on the same
link.

## What it shows

- **In: pause frames** (`pauseFrames` in the driver's traits; on by default, written out here). When the free part of
  the chip's 13 KiB receive memory falls below 4 KiB, the chip sends an Ethernet pause frame and the partner's port
  stops; above 8 KiB free it lets it go on (CH390 datasheet V1.8, 5.10 FCTR and 5.11 FCR; the thresholds are the
  driver's). The driver also has the chip's PHY advertise it, so the partner agrees to it when the link comes up. TCP
  needs this least, its window already fits the ring (220). UDP has no window: this is all that holds a flood of it
  back.
- **Out: a reserve of the staging ring** (`ServiceSizing::txStagingReserve`, 0 by default). Frames wait for the bus in
  a ring, here of six. TCP's new data leaves the last two free, and what cannot wait - an acknowledgement, a
  retransmission, the answer to a ping - still finds room while downloads keep the rest full. The data that finds none
  stays in its connection's send queue and is counted as `tcpSendBackpressure`: it waited, nothing was lost. A reserve
  as large as the ring is a compile error that says so.
- **A driver's traits**: `Flow` derives from `Kvasir::Ch390::DefaultTraits` and says only what this example is about.
- **The counters of both**, every five seconds: the driver's `Health` and the stack's `eth.host.stats`.

`pausesOn` and `keptFrames` are the two constants at the top of `main.cpp`. Set one to `false` or 0 and build again to
see the same traffic without it.

## Wiring

As `220_ch390_net_hello`. A pause frame goes over one cable only: with the PC on the other end it is the PC that
stops. With a switch between them it is the switch, if it supports flow control, and the switch then drops what it
cannot store.

## Run it

```
iperf -c kvasir-example.local -u -b 90M -t 10                                                # in (iperf 2)
for i in 1 2 3 4; do timeout 20 cat < /dev/tcp/kvasir-example.local/19 > /dev/null & done    # out (bash)
ping -i 0.2 -c 75 kvasir-example.local                                                       # ... beside the downloads
```

On the PC, `ethtool -a <interface>` shows whether pauses were negotiated, and the interface's own counters
(`ethtool -S <interface>`, names with `flow_control` or `pause`) how many came. A PC that is held back can drop
datagrams in its own queue, and `iperf` counts those as lost too: `tc -s qdisc show dev <interface>`, `dropped`.

## Expected log

```
237_ch390_backpressure: CH390 at 12500000 Hz, pause frames true, 2 of 6 staged frames kept
net: link up, 192.0.2.40 / 255.255.255.0 via 192.0.2.1, dns 192.0.2.1, mdns kvasir-example.local
in: 4958310 bytes of UDP in 5s, 0 lost in the runs that ended, 0 receive overflows, at least 0 frames dropped
out: 2813464 bytes of TCP in 5s, new data waited 3404 times, 3 frames refused, 0 pings unanswered
```

- **The flood**: `iperf` cannot send its 90 Mbit/s, it is slowed down to what the bus carries, and few datagrams or none
  are lost. With `pausesOn = false` it sends at full speed, most of it is lost, and the overflows climb. The loss is
  known when a run ends: the lines before that show the earlier runs' only.
- **The downloads**: "new data waited" climbs, the refused frames and the unanswered pings stay at or near zero. With
  `keptFrames = 0` new data takes the whole ring and is refused there pass after pass: the refused frames climb, nearly
  all of them TCP's own segments, which are built again on a later pass. About one ping in twenty goes unanswered then,
  no more, because this driver sends what is staged before it reads what has arrived. A link that takes frames only as
  its credit allows, as the radio does, refuses acknowledgements and answers along with the data; that is where the
  reserve matters most.
