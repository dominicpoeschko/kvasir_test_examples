# 236_net_mdns_lookup

Names of other hosts looked up from the board. `kvasir-peer.local` is asked for on the link itself, by multicast DNS:
no server and nothing to configure. `pool.ntp.org` goes to the DNS server the network named. `26_net_hello` answers for
the board's own `.local` name; this example asks for somebody else's.

## What it shows

- **`ServiceSizing::mdnsQueries`**: how many lookups the mDNS querier runs at once, a slot of about 300 bytes each. It
  is 0 by default, and then no querier is in the image. The example asks for two in a sizing of its own
  (`LookupSizing : NetSizing`), and the link driver is built on that.
- **`node.host().mdnsResolver().lookup(name, wantV6)`**: the one-shot query of RFC 6762 section 5.1. Two run side by
  side: the peer's IPv4 address and its IPv6 one.
- **Which resolver takes which name**: `Kvasir::Net::mdns::inLocal(name)`. The querier refuses a name outside `.local`,
  and a DNS server is not asked for one inside it (RFC 6762 section 3). A firmware that is given its names at run time
  chooses this way.
- **A lookup is a value that owns its slot.** `done()` says whether it is over, `address()` or `status()` how, and
  `reset()` or the destructor gives the slot back. Nothing waits: `service()` only looks.
- **How a lookup ends without an address.** `timedOut`: nobody answered within three seconds, the question asked twice.
  `noData`: the host answered that it has no address of that family. Each round asks again, so a peer that
  comes later is found without a reset.

## Wiring

As `26_net_hello`: the board's own link, the W5500 module or the radio. The peer has to be on the same network segment:
multicast DNS is not routed, and an access point that isolates its stations keeps it from them too.

## The peer

A Linux PC with Avahi running answers for the name while this runs (the address is the PC's own):

```
avahi-publish -a -R kvasir-peer.local 192.0.2.10
```

Or change `questions` to a name that is there already: `<hostname>.local` of a PC with Avahi, of a Mac, or of a second
board (its `NetCfg::hostname` changed; the board does not find its own name).

## Expected log

With the PC answering for its IPv4 address only:

```
236_net_mdns_lookup: 3 lookups every 10s, 2 at once by mDNS
net: link up, 192.0.2.40 / 255.255.255.0 via 192.0.2.1, dns 192.0.2.1, mdns kvasir-example.local
mdns: kvasir-peer.local IPv4 is 192.0.2.10, after <n>ms
dns: pool.ntp.org IPv4 is <address>, after <n>ms
mdns: kvasir-peer.local IPv6: timedOut after 3000ms
```

and the last three again every ten seconds. The IPv6 question is a warning for as long as nobody answers it: `timedOut`
where the responder stays silent about an address it does not have, `noData` where it says so (RFC 6762 section 6.1; a
second Kvasir board does). Without the PC the first line is `mdns: kvasir-peer.local IPv4: timedOut after 3000ms` too.
A DNS server that does not answer takes longer to give up on, about 14 seconds; the round in between leaves that lookup
running and asks the other two.
