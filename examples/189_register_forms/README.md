# 189_register_forms

Four pieces of the register layer (Kvasir_SDK `Register/`), each next to what it replaces in the chip packages. No
wiring. Every second one round of checks, one `REGFORMS|CHECK` line each, then `REGFORMS|DONE|ok=..|fail=..` (counts
since boot). Both RP chips.

## What it shows

- **`Kvasir::Memory::loadBytes(address, bytes, n)`**: a byte copy from an address that is memory, not a register - here
  the image's own vector table (`_LINKER_vectors_start_`). It is one `std::memcpy`, the cast inside the register layer
  (Mmio.hpp), where `FlashRegion::readAt`, the RP2350's BOOTRAM copy and the SAM/STM32 flash reads had a
  `reinterpret_cast` each. The same 16 words through `Memory::loadWords` (word loads in address order) are equal; word 0
  is a RAM address (the initial stack pointer), word 1 odd (a Thumb reset entry). Not for a RAM function: memcpy is a
  call (`loadWords` there).
- **`Kvasir::Memory::storeBytes`, `loadBytesAligned` / `storeBytesAligned`, `fillBytes`**: the writing forms, and the
  copy for device memory that takes aligned accesses of at most a word and is handed over by a register access - the
  RP USB controller's buffer RAM goes through them. Whole words where both ends are word aligned, bytes otherwise;
  checked here on a RAM buffer, one read started off a word boundary.
- **`Register::fieldAt<Bit>(R{})`**: the generated field of `RESETS.RESET_DONE` that holds the bit PIO0's reset lives
  in (bit 10 on the RP2040, 11 on the RP2350), with its name from the register's own `field_names` - the field with its
  access and value type, not a hand mask. A bit no field holds or that two fields share is a compile error naming the
  register. It reads 1: PIO0 is out of reset (its two machines run below).
- **`Register::bit<N, bool>(field)`**: one bit of a multi-bit field as a field of its own, here PIO0 SM0's and SM1's
  bits of `CTRL.SM_ENABLE` read as bools (chip_rp_common `Io.hpp` reads a GPIO the same way).
- **`Register::atomic(set(trigger))`**: PIO0 SM0's bit of `CTRL.SM_RESTART`, a self-clearing one-to-set trigger, as
  ONE store to CTRL's SET alias (+0x2000) - pico-sdk's `hw_set_bits`. PIO CTRL is shared by four machines and both
  cores; the read-modify-write chip_rp_common's `restart()`/`setEnabled()` did before could lose another machine's
  update. SM0 sits on a `wait 1 irq 7` written to its SM0_INSTR (`EXEC_STALLED` reads 1); the restart clears "any
  stalled instruction written to SMx_INSTR" (RP2040 datasheet PIO CTRL, md l.21036; RP2350 md l.49690), so
  `EXEC_STALLED` reads 0 after it, and SM1, running beside it, is still enabled: the alias store touched no `SM_ENABLE`
  bit. (SM_RESTART does not reset the program counter - "The program counter ... not affected" - so the PC would prove
  nothing.)
- **...and that the store is the alias only**, against another bus master writing CTRL at the same time (the check
  above would pass for the old read-modify-write too). A DMA channel, paced by DMA timer 0 at X/Y = 1/7 (one write
  every 7 cycles), toggles SM2's `SM_ENABLE` bit through CTRL's XOR alias (+0x1000; any bus master's access is decoded
  by address, RP2040 datasheet 2.1.2, RP2350 2.1.3) 512 times - an even number, so SM2 ends as it started - while the
  CPU restarts SM0 in a loop. A read-modify-write of CTRL writes SM2's bit back as it read it: a toggle that lands
  between its load and its store is lost, and SM2 can end flipped. 64 runs at different start phases:
  `atomic(set(SM_RESTART))` keeps SM2 in all 64; the control, the plain `set(SM_RESTART)` (the masked RMW the layer
  makes without `atomic`), loses a toggle in some - so the check can see the race it rules out. Unpaced, the DMA
  writes nearly every cycle and an RMW loses the same, mostly even, number of toggles each time: the parity of SM2
  hid them (32 runs of 4096 unpaced: the RMW kept SM2 31/32, and 32/32 in some rounds). SM2 is in no Startup entry:
  with its reset configuration it runs Spin's `jmp top` at PC 0 while enabled and is switched off after each sweep.

## Wiring

None.

## Expected log

`189_register_forms_sanitize`, 2026-10-24, Feather RP2350 (`kvasir_bench.py ub` = 0); every round the same:

```
189_register_forms: Memory::loadBytes, fieldAt, bit<N, bool>, atomic(set(trigger)) on PIO0 SM0/SM1
REGFORMS|vector table at 0x10000000: sp 0x20079348, reset 0x1000060d
REGFORMS|CHECK|loadBytes and loadWords read the same 16 words|ok
REGFORMS|CHECK|storeBytes, loadBytesAligned, storeBytesAligned and fillBytes on a RAM buffer|ok
REGFORMS|CHECK|word 0 is a RAM address (the initial stack pointer)|ok
REGFORMS|CHECK|word 1 is a Thumb address (the reset entry)|ok
REGFORMS|RESET_DONE bit 11 is field pio0: 1
REGFORMS|CHECK|fieldAt<bit>(RESET_DONE): the pio0 field, out of reset|ok
REGFORMS|CHECK|SM0 stalled on an executed `wait 1 irq 7`|ok
REGFORMS|after atomic(set(SM0 SM_RESTART)): SM0 stalled false, SM0 enabled true, SM1 enabled true
REGFORMS|CHECK|SM_RESTART through the SET alias cleared the stalled instruction|ok
REGFORMS|CHECK|SM0 and SM1 still enabled: the alias store touched no SM_ENABLE bit|ok
REGFORMS|DMA toggling SM2 via CTRL XOR alias every 7 cycles, 64 runs of 512: atomic(set) kept SM2 64/64 (25812 restarts), plain set (RMW) kept 47/64 (21515 restarts)
REGFORMS|CHECK|atomic(set(SM_RESTART)) under DMA toggles of SM2: no toggle lost in any run (alias store only)|ok
REGFORMS|CHECK|control, plain set(SM_RESTART) (RMW) under the same toggles: lost some (the race is real)|ok
REGFORMS|DONE|ok=10|fail=0
...
```

The Feather's RMW control kept SM2 in 43-47 of 64 runs per round. Pico (RP2040), the same day: `vector table at
0x10000100` (behind boot2), `RESET_DONE bit 10 is field pio0: 1`, `atomic(set) kept SM2 64/64 (13600 restarts), plain
set (RMW) kept 35/64 (10299 restarts)` (34/64 in another build: the count depends on the layout), `REGFORMS|DONE|ok=10|fail=0`, 0 UB. The addresses differ per build.
