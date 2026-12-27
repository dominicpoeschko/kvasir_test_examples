# 243_net_shared_arena

Twelve TCP connections on one slab of buffer memory, and what each of them finds when others hold
all they can get.

## What it shows

- **`TcpSizing::arenaBlocks`**: the rings of all connections take their blocks from one slab and
  give them back as they empty. `rxBytes` and `txBytes` are then what a connection may grow to,
  not what it owns.
- **The figures beside it**, each with a line in `main.cpp` on what it buys:
  `arenaReservedBlocksPerConn` (promised to a connection, for each of its two rings),
  `arenaReservingConnections` (to how many at once), `arenaFloorBlocks` (left free by every ring
  that holds a block, for one that holds none). What remains is lent: 20 of the 40 blocks here.
- **`PortClass::service`**: once such a port listens, two blocks of the floor and the last of the
  twelve places are its own. The status port answers while six connections nobody reads hold
  everything there is to lend, and beside as many uploads as find a place.
- **`TcpSizing::linkRxBytes`**: the W5500 keeps ten full frames for its driver and drops what does
  not fit. With this set the connections share that room, and the uploads take turns in it. The
  radio keeps no such ring: there the arena is all that is shared.
- **The state and the counters**, every five seconds: blocks free, promised and most in use
  (`eth.stack.tcp.arenaUsage()`), connections that opened with less than a segment of room
  (`tcpOpenedShort`) and connections refused because no block was left (`tcpArenaRefused`).

## What it costs

The `release` image for an RP2350 with a W5500, as linked:

| rings | RAM |
|---|---|
| shared, 40 blocks of 2 KiB (`sharedArena = true`) | 174 KiB |
| their own, 12 x (14480 + 4096) bytes (`sharedArena = false`) | 311 KiB |

On an RP2040 the shared slab takes 173 of the 256 KiB; the image with rings of their own does not
link there, it is 78 KiB too large.

How the blocks are counted: `docs/Net/Buffers.md` of kvasir_devices. How connections take turns:
`docs/Net/Tcp.md`.

## Wiring

As `26_net_hello`.

## Try it

The board's address is in its log; where the host resolves mDNS names, `kvasir-example.local` does
as well. Six connections that are never read, then beside them the status port and an upload:

```
BOARD=kvasir-example.local
for i in $(seq 6); do nc $BOARD 9001 < /dev/zero & done
nc $BOARD 9000
head -c 1M /dev/zero | nc -N $BOARD 9
```

A minute after the last of them came the silent port lets go of all six: a peer that disappears
behind a shut window cannot say so, and would keep its blocks. The blocks come back with that.
Octets nobody read are lost then, so the board does not close these connections in order but
resets them at once (RFC 9293 section 3.6.1), which ends each `nc`. Then twelve uploads at once:

```
for i in $(seq 12); do head -c 3M /dev/zero | nc -N $BOARD 9 & done; wait
```

## Expected log

The `sanitize` image on a Pico 2 with a W5500, `debug` lines left out. The six connections and the
upload beside them:

```
       0 ms  243_net_shared_arena: 12 connections on 40 blocks of 2048 bytes: 16 promised, 4 kept, 20 to lend
    7603 ms  net: link up, 10.42.0.x / 255.255.255.0 via 10.42.0.1, dns 10.42.0.1, mdns kvasir-example.local
   15006 ms  arena: 40 of 40 blocks free, 16 of them promised, at most 0 in use; 0 opened short, 0 refused
   15006 ms  uploads: 0 open of 0 accepted, 0 bytes in 5s; silent: 0 open; status: 0 answered
   15784 ms  w5500 raw: RX ring near full (15364 / 16384) - frames being dropped
   20007 ms  arena: 6 of 40 blocks free, 2 of them promised, at most 34 in use; 0 opened short, 0 refused
   20007 ms  uploads: 1 open of 1 accepted, 476904 bytes in 5s; silent: 6 open; status: 3 answered
   25006 ms  arena: 8 of 40 blocks free, 4 of them promised, at most 34 in use; 0 opened short, 0 refused
   25006 ms  uploads: 0 open of 1 accepted, 571672 bytes in 5s; silent: 6 open; status: 3 answered
   75813 ms  silent: 6 connections held for 60s, let go
   80006 ms  arena: 40 of 40 blocks free, 16 of them promised, at most 34 in use; 0 opened short, 0 refused
```

The warning is the driver's: several clients that start at once fill the chip's ring for a moment.
The twelve uploads, here on a Pico 2 W:

```
  805007 ms  uploads: 0 open of 175 accepted, 0 bytes in 5s; silent: 0 open; status: 16 answered
  807485 ms  tcp: connection pool full, refusing inbound connections
  810007 ms  arena: 24 of 40 blocks free, 0 of them promised, at most 19 in use; 0 opened short, 0 refused
  810007 ms  uploads: 11 open of 186 accepted, 2910480 bytes in 5s; silent: 0 open; status: 16 answered
  815008 ms  arena: 24 of 40 blocks free, 0 of them promised, at most 19 in use; 0 opened short, 0 refused
  815008 ms  uploads: 11 open of 186 accepted, 5529912 bytes in 5s; silent: 0 open; status: 16 answered
  835009 ms  arena: 24 of 40 blocks free, 0 of them promised, at most 19 in use; 0 opened short, 0 refused
  835009 ms  uploads: 11 open of 186 accepted, 5529912 bytes in 5s; silent: 0 open; status: 16 answered
  840007 ms  arena: 38 of 40 blocks free, 14 of them promised, at most 19 in use; 0 opened short, 0 refused
  840007 ms  uploads: 1 open of 187 accepted, 3985048 bytes in 5s; silent: 0 open; status: 16 answered
```

With twelve uploads the last starts when another ends, because one place stays free for the status
port, which answers beside them all. Until then its client sees itself connected and repeats its
data at doubling intervals: after half a minute's wait it may start up to another half minute after
the place is free.

These are `sanitize` images. The `release_log` image on the W5500 took one upload at 10.0 Mbit/s and
four together at 10.2 (4 MiB each); beyond the ring's ten frames they wait for their turns. With
twelve uploads the figure of the `sanitize` test image depends on the link order by up to 10 %:
compare two versions of the code over several link orders, not over one image of each.

What the status port says before, beside the six, and after:

```
blocks 40 free 38 owed 16 peak 2
blocks 40 free 6 owed 4 peak 34
blocks 40 free 38 owed 16 peak 34
```

The two blocks missing from 40 are the asking connection's own.
