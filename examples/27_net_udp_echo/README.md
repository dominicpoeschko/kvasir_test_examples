# 27_net_udp_echo

UDP both ways. Port 9000 echoes every datagram back where it came from; port 4444 sends a
beacon to the broadcast address once a second. pico-examples' `udp_beacon`, plus the echo
that lets a PC test it. The echo also answers on two multicast groups, 30 s in, 30 s out.

## What it shows

- **A service**: a class with `service(Tick const&)` that owns a `UdpPort`. The port opens
  itself (and re-opens after a link loss) and hands every waiting `Datagram` to the
  handler; the service never sees a socket table or a bind.
- **An answer that waits for room**: `UdpPort::answer` hands a datagram over only while the
  driver's staging ring takes the echo; the others wait in the socket for the next pass, for a
  second at most (then they are given up, counted in the stack's `udp_send_refused`, not in the
  example's line). With `UdpPort::service`, which hands over everything that waits, an echo that
  finds the ring full is refused and lost. How many may come at once is up to the packet pool: a
  datagram that waits and an echo in the ring hold a packet each, and two stay free to receive
  with. Of the 24 here that leaves 22, if nothing else holds one; what comes beyond is dropped on
  arrival (`udp_dropped_pool_reserve`, or `udp_dropped_no_room` with the socket's queue of 16 full).
- **The zero-copy reply**: a datagram goes back out in the packet it arrived in (`d.pkt`);
  the stripped headers are the reply's headroom. `reply` sends it from the address it was sent to,
  or from the board's own if that was a group's.
- **`sendTo(endpoint, bytes)`** with a `SendResult` that says why a send did not happen;
  a datagram handed over counts as echoed only once the stack has taken the reply, otherwise as
  refused. The broadcast endpoint is a `constexpr Kvasir::Net::UdpEndpoint`; the beacon line is
  assembled in a `Kvasir::Net::TextWriter<64>` (`put`, `putUint`, `view`), which clamps instead
  of overrunning. The beacon period is an `HW::Every<Clock>` restarted from each send
  (`skipTo`): beacons missed while the link was down are not sent in a burst afterwards.
- **Multicast membership**: `eth.joinMulticast(group)` and `eth.leaveMulticast(group)` for
  `239.255.0.27` (IPv4 Local Scope, RFC 2365) and `ff12::27` (transient, link-local scope,
  RFC 4291), alternating every 30 s (`GroupMembership`). A join sends the IGMPv2 / MLDv1
  Report; a leave sends the IGMPv2 Leave Group to `224.0.0.2` (RFC 2236) or the MLDv1 Done to
  `ff02::2` (RFC 2710), so a snooping switch stops forwarding the group. While the board is in
  a group, a datagram to the group's port 9000 is echoed (from the board's own address);
  while it is not, the stack drops it (`frames_dropped_not_for_us`). Joins are counted: a
  group that mDNS or PTP joined too would stay joined after this leave.
- **`ServiceGroup`** with three services and the LED (`LinkLed`, so `HW::LedPinConfig` is in
  the Startup list); `HW::startNode` and `HW::LinkWatcher` as in `26_net_hello`.

## Wiring

As `26_net_hello`.

## Expected

```
nc -u kvasir-example.local 9000      # type a line, it comes back
nc -u -l 4444                        # on any host on the subnet: the beacons
beacon 12 from kvasir-example uptime 14
socat - UDP4-DATAGRAM:239.255.0.27:9000   # type: echoed for 30 s, ignored for the next 30 s
python3 - kvasir-example.local <<'EOF'       # 22 at once, twenty times
import socket, sys, time
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.connect((sys.argv[1], 9000))
s.settimeout(0.5)
s.send(b"hello"); s.recv(64)                  # both ends know each other now
back = 0
for burst in range(20):
    for i in range(22): s.send(b"%d %d" % (burst, i))
    try:
        for i in range(22): s.recv(64); back += 1
    except TimeoutError: pass
    time.sleep(0.2)
print(back, "of 440 back")
EOF
tcpdump -ni <interface> igmp              # a membership report on each join, a leave on each leave
tcpdump -ni <interface> 'ip6[6] == 0'     # MLD sits behind a Hop-by-Hop header: `icmp6` misses it
```

The board's log starts with the board banner, then `27_net_udp_echo: echo on UDP 9000,
beacon to broadcast:4444 every 1s`. Once addressed, the membership changes every 30 s:

```
udp: joined 239.255.0.27 and ff12:0:0:0:0:0:0:27 for 30s
udp: left 239.255.0.27 and ff12:0:0:0:0:0:0:27 for 30s
```

(the log prints an IPv6 address uncompressed), and every 10 s: `udp: echoed 3 datagrams (18
bytes, 0 refused), 10 beacons sent, 0 refused, 0 group changes refused`.

Of the 440 all come back if a pass reads no more than the socket's queue holds and nothing else
takes packets meanwhile. In a model of the stack where no frame leaves before all 22 have come,
`answer` brings back 22 and `service` 16. A link that sends while they come in hides that
difference: there `service` may bring them all back too.

The first datagram after a pause counts as echoed before its echo leaves: the board's neighbour
entry for the sender has expired, the reply waits behind the ARP request / Neighbor
Solicitation (`SendResult::queued`) and leaves once the answer comes.
On the Pico 2 W (2026-11-24): five datagrams to each group, 30 s apart, came back five of
five while joined per family, and none while left. On the wire (the host's port behind the home router): an IGMPv2 Report to
239.255.0.27 on each join and a Leave to 224.0.0.2 on each leave, 30 s apart; the MLDv1
Report and Done for `ff12::27` did not reach that port (the router forwarded none of the
board's MLD messages, its Router Solicitations it did) - capture those where the board's own
frames are seen.
