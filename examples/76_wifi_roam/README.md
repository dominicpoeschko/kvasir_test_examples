# 76_wifi_roam

The radio on a network of several access points. The CYW43439's firmware roams by itself:
it picks another access point of the same network when that looks better and reassociates.
The driver follows - when a roam is complete the station says who it is again and asks
whether its lease still stands. The example joins the network stored on the
board (the top-level README, "The radio's network") and counts. Radio
boards only (`-DEXAMPLES_BOARD=pico2_w`).

## What it shows

- **A roam is not a link that went down.** No `link down`, `Tick::linkChanged` does not
  fire, addresses and connections stay. The driver reads the chip's events about it
  (`kvasir/Net/drivers/Cyw43/Cyw43Roam.hpp`: `RoamTracker`) and counts in its Health table:
  `eth.health().roams`, `.roamFailures`.
- **What the stack does then**, `NetStack::attachmentChanged`: an ARP announcement, a
  neighbour advertisement for every address, every multicast group reported again, the DHCP
  lease renewed now, the routers asked - counted in `eth.host.stats.attachmentChanges` -
  and the announcement once more two seconds later. A DHCPv6 address, where the config enables
  that client (`enableDhcpv6`; this example does not), is asked about with a CONFIRM.
- **Why**: bridges and access points forward to where they last *heard* a station. A
  station that roams while it has nothing to say is unreachable until it happens to send a
  frame; with the announcement it is reachable as soon as the roam is over.
- **The driver's own lines**, at debug level: `cyw43: roam begins`, `cyw43: reassociated
  with <address>`, `cyw43: roamed to <address> - announcing`.
- **A station nobody answers joins again.** An association can bring the station every frame
  addressed to it and no broadcast - and broadcast is how a DHCP client without an address
  gets its replies. When the client has asked for `Traits::dhcpSilence` (30 s) and no reply
  came, the driver joins the network again (`eth.health().dhcpSilenceRejoins`, the line
  `cyw43: associated and no DHCP reply - joining again`), and the client asks on the new
  association at once (`NetStack::attachedAgain`). An access point that still holds the
  association of a station which reset without leaving does this to the station that comes
  back: reset the board while it is on the network to see it.
- **A station that kept its lease asks for it.** When the driver makes the association anew and
  the addresses stay (it restarted the chip, or joined again), no exchange is under way that
  would show whether broadcast arrives. The client then asks for its lease with the one request
  whose acknowledgement comes by broadcast (`dhcp: attached anew, asking for <address>`, then
  `dhcp: bound`), keeps using the address, and counts as unanswered like the one above when
  nobody acknowledges - the same join, the same counter.

## Wiring

None. It needs a network with more than one access point (a mesh) for the chip to have
somewhere to roam to; on a single access point it joins and reports `0 roam(s)` for ever.

## Expected log

```
board: Raspberry Pi Pico 2 W (RP2350A, 150 MHz, 4 MiB flash)
76_wifi_roam: a station that follows its radio from access point to access point
wifi: joining the stored network
cyw43: joining "<the network>"
cyw43: auth did not complete (status 2 reason 0) - the chip tries again
cyw43: associated
dhcp: bound [...] gw [...] mask [255, 255, 255, 0] lease 86400s (T1 43200s T2 75600s)
net: link up, <address> / 255.255.255.0 via <router>, dns <router>, mdns kvasir-example.local
cyw43: roam begins
cyw43: reassociated with [<the other access point>]
cyw43: roamed to [<the other access point>] - announcing
roam 1: the station moved and announced itself again (1 announcement(s) so far)
dhcp: renewing
dhcp: bound [...] gw [...] mask [255, 255, 255, 0] lease 86400s (T1 40234s T2 72634s)
net: ready true, 1 roam(s), 0 failed attempt(s), 0 link loss(es), 0 join(s) for want of a DHCP reply
```

The driver's lines are at debug level (`release_log` shows them). On the board this ran on, a network of five
access points, the roam came 18 s after the association in two runs of two: the first authentication had timed
out, the chip had joined the access point that answered, and it moved to the better one by itself. From `roam
begins` to the announcement: 44 ms. The lease was confirmed 140 ms after it (`dhcp: renewing`, `dhcp: bound`
with what is left of the lease). A boot that joins the best access point at once reports `0 roam(s)` until the
chip finds a reason to move.

A station nobody answers: on a morning when the house's access points gave a station that had reset without
leaving no broadcast for about a minute (2026-11-28, 16 resets of 16 between 06:08 and 07:34), the driver's lines
were these, with the seconds since the boot - recorded with this driver in another firmware on the same board:

```
cyw43: auth did not complete (status 2 reason 0) - the chip tries again    4.0 s
cyw43: associated                                                          4.0 s
dhcp: discover (xid ...)                                                   4.1 s, 7.7 s, 15.4 s, 31.2 s
cyw43: associated and no DHCP reply - joining again                        34.1 s
cyw43: connection lost - rejoining
cyw43: joining "<the network>"
cyw43: associated                                                          35.0 s
dhcp: discover (xid ...)                                                   35.0 s, ...
dhcp: request [...]
dhcp: bound [...] gw [...] mask [255, 255, 255, 0] lease 86400s (T1 43200s T2 75600s)
no DHCP reply on this association: the station joined its network again (1)
```

The last line is this example's. Its own runs came half an hour later (one flash and three resets through the
probe, each of an associated station): the access points answered as usual again, the lease stood after 4.7 to
5.0 s - once after the repeated authentication - and the count stayed `0 join(s) for want of a DHCP reply`. The
example's line for the rejoin has not been seen on a board.

A station that kept its lease: this example has no lever that makes the driver restart its chip, so these
lines too are the other firmware's on the same board (its fault suite stalls the transmit path once; nine
restarts on 2026-11-28, the acknowledgement 57 to 122 ms after the question each time, once to its repetition):

```
cyw43: TX made no progress for over 2000ms - restarting the chip
cyw43: restart (#1, retry in 20ms)
cyw43: auth did not complete (status 2 reason 0) - the chip tries again    +4.0 s
cyw43: associated
dhcp: attached anew, asking for [...]                                      54 ms after "associated"
dhcp: bound [...] gw [...] mask [255, 255, 255, 0] lease 86400s (T1 43200s T2 75600s)
```
