# 196_spi_polled_transfer

The queued SPI master's polled path (kvasir_devices `SPI/QueueCore.hpp`, chip_rp_common `SPIQueued.hpp`). A request
whose wire time is at most `pollUpTo` (`QueueCoreDefaults`: 4 us; 0 switches the path off) and that would start at
once goes through the PL022's FIFOs by the CPU inside `submit()` - no DMA, no interrupt - and its callback runs before
`submit()` returns. Everything else goes by DMA as before. SPI at clk_peri / 8 in mode 3, the W5500 boards' bus. It
judges itself: `POLL|DONE|ok=..|fail=..`.

## What it shows

- **A short request on an idle bus is polled**: a 3-byte write is done, CS up again and its callback run (in thread
  mode, under the bus's mask) before `submit()` returns. A driver has to allow that anyway: on the DMA path the
  completion interrupt can come before `submit()` returns too (a sanitize submit outlasts a 16-byte wire time).
- **One request per register access**: a W5500-shaped access - a 3-byte header as `command`, `Lines::between` once
  under the same CS, then one byte read (MOSI 0xFF) - is one polled request. This is the shape net's W5500 and TC6
  drivers send on the queued master.
- **What stays on the DMA path**, each called back from the completion interrupt: a request past `pollUpTo` (16 bytes
  are 6.8 us here), a short one submitted while a 256-byte transfer is on the wire (it waits in the queue), and a short
  one submitted from a callback - it starts after that callback returned, so a chain of callbacks never nests.
- **What the polled path saves**: the median SysTick cycles (64 rounds) from before `submit()` to the callback of one
  register access (polled) against a 16-byte write (DMA); the check is that the access costs less than the write
  minus its 12 extra bytes of wire (768 cycles). The bare numbers of one access on both paths: plans
  `refactor_analysis/goal_audit/steps/149_LG2.md` "Progress (round 5)".

## Wiring

None. MISO reads what the idle pin gives (0xFF on the Feather, 0x00 on the Pico); nothing here depends on it.

## Expected log

Feather RP2350, `196_spi_polled_transfer_sanitize` (2026-11-02, `kvasir_bench.py ub` = 0):

```
196_spi_polled_transfer: SPI0 at 18750000 Hz mode 3, pollUpTo 4 us, nothing attached
POLL|CHECK|a 3-byte write on an idle bus: polled - called back inside submit(), in thread mode, ok, CS up|ok
POLL|short|3-byte write: 1 callback(s), inside submit() true, in an interrupt false, result 2
POLL|CHECK|a W5500-shaped access as one request (3-byte command, between(), 1 byte read): polled|ok
POLL|access|command 3 B + read 1 B: inside submit() true, between() 1, read 0xff
POLL|CHECK|a 16-byte write: past pollUpTo, by DMA - called back from the completion interrupt|ok
POLL|CHECK|a short write behind a transfer on the wire: queued, by DMA after it|ok
POLL|CHECK|a short write submitted from a callback: not polled inside it, by DMA after it|ok
POLL|cost|register access (polled) 1391 cycles, 16-byte write (DMA) 3694 cycles, 768 of it extra wire
POLL|CHECK|the polled access costs less than the DMA write without its extra wire|ok
POLL|DONE|ok=6|fail=0
```

`release_log`: the same lines, `cost` 880 / 2366 cycles. Pico (RP2040, SPI1 at 15625000 Hz, `read 0x00`): ok=6 in
sanitize (1797 / 5610 cycles) and release_log (1148 / 2980), ub 0. Result 2 is `ok` (`Kvasir::Bus::Outcome`).
