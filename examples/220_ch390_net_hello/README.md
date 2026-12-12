# 220_ch390_net_hello

The board on the network through a WCH CH390 - a 10/100 Ethernet controller behind SPI, here on
an Olimex UEXT-CH390 module (a CH390D) - instead of the board's own link. The same software
TCP/IP stack as `26_net_hello`: DHCP for an address, mDNS for a name.

## What it shows

- **`Kvasir::Ch390::Ch390Raw`** (`kvasir/Net/drivers/Ch390/Ch390Raw.hpp`): the driver over the queued
  SPI master, with one pin, the chip select. The module routes neither the chip's reset nor
  its interrupt pin, and the driver needs neither: it resets the chip through a register and
  polls its status register - one two-byte SPI frame per idle pass says whether the link is
  up and whether a frame waits.
- **A link driver chosen by the example, not by the board.** `HW::NetLink` (`common/Net.hpp`)
  is what the board carries - the W5500, or the radio on a W board. This example puts its own
  driver on the board's Ethernet-module pins (`Pin::eth_sck/mosi/miso/cs`,
  `Board::ethSpiInstance`: where a W5500 module sits; on a W board the same four pins beside
  the radio, `pinmaps/PicoRadio.hpp`) and hands that to `Kvasir::Net::Node`, so it builds on every board
  and runs wherever the module is plugged in. Everything else - `HW::startNode`,
  `Kvasir::Net::ServiceGroup`, `HW::LinkWatcher`, `LinkLed` - is the same as in 26, because those take
  the driver as a template parameter.
- **`Config::spiCeiling`** from the bus's own rate, and **SPI mode 3**: the driver asks for it
  with every request, the bus is configured for it too.
- **The TCP receive window against the chip's receive memory**, as a `static_assert`: every
  frame a peer has in flight waits in the chip's 13 KiB ring until the driver reads it, and
  what does not fit is dropped by the chip. `Kvasir::Ch390::receiveRingBytes /
  fullFrameInRing` is eight full frames.
- **The driver's `Health`, walked by name** (`Kvasir::Net::forEachCounter`): every ten seconds the log
  names each counter that is not zero. All zero is the healthy state; `spi_align_errors`
  (the chip's own count of SPI frames that ended inside a byte) or `spi_overruns` moving
  means the wiring is marginal at this rate, long before the link looks slow.

## Wiring

The module on the board's Ethernet-module pins. UEXT pin numbers; no reset and no interrupt
wire:

| UEXT | module | board |
|---:|---|---|
| 1 | 3V3 | 3V3 |
| 2 | GND | GND |
| 7 | MISO | `eth_miso` (Pico 2 W: GP16) |
| 8 | MOSI | `eth_mosi` (GP19) |
| 9 | SCK | `eth_sck` (GP18) |
| 10 | CS# | `eth_cs` (GP17) |

Short wires: the chip peaks above 100 mA and its vendor asks for short leads between module
and controller. An Ethernet cable from the module to a network with DHCP.

On the Pico W boards GP16 is also `button` (03, 04 and the other button examples): not
together with the module.

## Expected log

```
board: Raspberry Pi Pico 2 W (RP2350A, 150 MHz, 4 MiB flash)
220_ch390_net_hello: CH390 on SPI0 at 12500000 Hz, CS GPIO17, hostname kvasir-example
ch390: id 0x1c00 0x9151 rev 0x2b
ch390: link up, 100 Mbit full duplex
ch390: configured, link up
net: link up, 10.45.0.130 / 255.255.255.0 via 10.45.0.1, dns 10.45.0.1, mdns kvasir-example.local
net: ready true, 16 frames received, 11 sent
```

The identity comes about 30 ms after the boot line (the chip's power-on time is waited out
first), the link 1.5 to 3 s later (the chip's PHY is switched on by the driver and then
negotiates), the address when the network's DHCP server answers. The two `ch390:` lines of the
driver are debug lines: a `release_log` image shows them, a floor above debug does not.

Without the module (or with it unpowered) the third line is instead, once:

```
ch390: no chip answers (id 0x0000 0x0000, wants 0x1c00 0x9151) - retrying, at most every 1000ms
```

and the driver keeps trying; plugging the module in later brings the link up without a reset.

`ping <address>` answers, and so does `ping kvasir-example.local` from a host whose resolver
asks on that network. The LED blinks fast without a link, slowly while waiting for DHCP, and
flashes every two seconds once addressed.
