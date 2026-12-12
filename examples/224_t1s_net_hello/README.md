# 224_t1s_net_hello

The board on a 10BASE-T1S segment through a Microchip LAN8650/1 - a MAC-PHY behind SPI that
speaks the OPEN Alliance TC6 protocol - instead of the board's own link. The same software
TCP/IP stack as `26_net_hello`: DHCP for an address, mDNS for a name.

## What it shows

- **`Kvasir::Tc6::Lan8650Raw`** (`kvasir/Net/drivers/Tc6/Lan8650.hpp`): the generic TC6 driver
  (`Tc6Raw.hpp`) bound to the LAN8650/1 by its chip policy - the bring-up sequence (the
  vendor's configuration writes, `Lan8650BringUp.hpp`), the chunk payload size, where the link
  state lives. Two pins: chip select and RESET_N. The interrupt line is not needed; the driver
  polls the chip's status in the chunk footers.
- **The segment's access method as configuration**: `T1sCfg::tc6Link` turns PLCA on with this
  node's identifier and the segment's node count (`Lan8650::PlcaConfiguration`). Every node of
  a PLCA segment agrees on the count and holds an identifier of its own, identifier 0 sends the
  beacon. Without the member the chip runs plain CSMA/CD, which needs no agreement.
- **A link driver chosen by the example, on pins of its own**: the module's wires on GP2..GP7
  (SPI0), so it builds for every board and runs wherever the module is wired that way. On the
  Feather pinout the board's LED is GP7, so RESET_N moves to GP6 there (the IRQ_N wire, which
  the driver does not read).
- **`Config::spiCeiling`** from the bus's own rate, and **SPI mode 0**, as the chip clocks it
  (DS60001734, sections 5 and 5.1: up to 25 MHz, data captured on the rising edge of SCLK).
- **The driver's `Health`, walked by name** (`Kvasir::Net::forEachCounter`): every ten seconds
  the log names each counter that is not zero. All zero is the healthy state;
  `footer_parity`, `sync_losses` or `control_echo` moving means the wiring is
  marginal at this rate, long before the link looks slow. The accounting counters (`chunks`,
  `chunks_tx`, `chunks_rx`, `exchanges`: `CounterField::accounting`) move on every healthy pass
  and are left out - the visitor takes the field form, `(auto const& field, value)`.

## Wiring

| LAN8650/1 | board (Pico pinout) |
|---|---|
| SCLK | GP2 (SPI0 SCK) |
| SDI | GP3 (SPI0 TX) |
| SDO | GP4 (SPI0 RX) |
| CS_N | GP5 |
| IRQ_N | GP6 (not read) |
| RESET_N | GP7 (Feather pinout: GP6) |
| 3V3, GND | 3V3, GND |

The T1S pair to the segment. PLCA as configured here wants two more nodes with identifiers 0
(the coordinator) and 1 and a node count of 3; on another segment edit `tc6Link`, or drop it
for CSMA/CD.

## Expected log

```
board: Raspberry Pi Pico 2 W (RP2350A, 150 MHz, 4 MiB flash)
224_t1s_net_hello: LAN8650/1 on SPI0 at 15000000 Hz, CS GPIO5, RESET_N GPIO7, PLCA node 2 of 3, hostname kvasir-example
tc6: reset complete (STATUS0 0x00000040)
tc6: ready (revision 2, 64 configuration transactions)
t1s: chip configured
tc6: link up
net: link up, 10.43.0.130 / 255.255.255.0 via 10.43.0.1, dns 10.43.0.1, mdns kvasir-example.local
net: ready true, 6 frames received, 20 sent
```

As printed by the Pico 2 W with the LAN8651 on the bench's segment (2026-11-24; the host's two
USB adapters as PLCA nodes 0 and 1, the host its DHCP server), `sanitize` and `release_log` alike,
no sanitizer report; `ping` and an mDNS question for `kvasir-example` answered. The `tc6:`
lines are the driver's debug lines. The STATUS0 word, the revision and the transaction count
are the chip's; the address is whatever the segment's DHCP server hands out. That run found
two bugs: `reset complete` came twice per reset (the driver read STATUS0 again after the read
that saw RESETC; fixed in Tc6Raw), and the counter walk named the accounting counters as four
warnings every ten seconds (fixed here). Not tried there: the module unplugged (below) and the
LED.

Without the module (or with it unpowered) the driver keeps resetting and retrying:

```
tc6: RESETC never appeared - starting over
```

once per attempt, and a module connected later comes up without a reset of the board.

`ping <address>` answers from a host on the segment, and so does `ping kvasir-example.local`
from a host whose resolver asks on it. The LED blinks fast without a link, slowly while waiting
for DHCP, and flashes every two seconds once addressed.
