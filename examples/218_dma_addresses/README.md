# 218_dma_addresses

A DMA transfer's two sides as the caller has them: a pointer for memory, a register's address for a register. No
cast at the call.

## What it shows

- **`Kvasir::BusAddress`** (`kvasir/Util/BusAddress.hpp`). `Dma::start<channel, ChannelConfig>(dest, source, count)`,
  and `configure<>`, `retrigger<>` and `startControlBlocks<>` beside it, take either side as a `BusAddress`: it is
  made from a pointer (`buffer.data()`, `&word`) or from a register's address (`Regs::X::Addr::value`), and the
  driver writes its 32 bits into `READ_ADDR` / `WRITE_ADDR`.
- **Memory to memory by pointers.** Eight words out of the middle of one buffer into the middle of another
  (`data() + offset`); the words outside the block stay zero.
- **A register to memory.** `SYSINFO.CHIP_ID` read eight times by the DMA, the read address not incrementing: every
  word is the one the CPU reads.
- **One word to many.** A fill from `&fillWord`.
- **`Kvasir::busAddress(p)`.** The same 32 bits as a number, here for the log lines; a driver uses it where it does
  arithmetic on an address. It is the one place a pointer is turned into that integer, and it compiles on a 64-bit
  host too, where `reinterpret_cast<std::uint32_t>(pointer)` does not.
- **`DMAADDR|DONE|ok=..|fail=..`**, a `DMAADDR|FAIL|<what>` line per failed check.

## Wiring

None.

## Expected log

```
board: Raspberry Pi Pico 2 W (RP2350A, 150 MHz, 4 MiB flash)
218_dma_addresses: pointers and register addresses as a DMA transfer's sides
memory to memory: 8 words from 0x20079518 to 0x20079560
register to memory: CHIP_ID 0x20004927 read 8 times
fill: 16 words of 0xa5a55a5a from 0x20079188
DMAADDR|DONE|ok=6|fail=0
```

The addresses are the image's own; `CHIP_ID` is the chip's (RP2350 revision A2 here). The LED is on once it is done.
