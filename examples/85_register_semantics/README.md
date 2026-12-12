# 85_register_semantics

What a register write does is decided by the field's write semantics, which come from the SVD
itself (`modifiedWriteValues`, a one-value `writeConstraint` as a key, `readAction`) -
and the wrong spelling for a field is a build error, not a write the chip ignores. Every step reads
the register back and checks it.

## What it shows

- **`Register::atomic(...)`** on an RP register (`chip_rp_common/RegisterAlias.hpp`): literal
  writes as stores to the block's SET / CLR / XOR aliases (+0x2000 / +0x3000 / +0x1000; RP2040 data
  sheet 2.1.2, RP2350 2.1.3). A write of only 1s is one store to SET, of only 0s one store to CLR;
  a mix of both is one read, then one store to XOR of the bits that differ (pico-sdk's
  `hw_write_masked`). The atomic writes of one register in one `atomic()` merge into one access.
  No interrupt mask either way, safe against the other core and against an ISR that writes another
  field of the same register. Shown on GPIO15's pad register (`PADS_BANK0`), which nothing else
  touches, and read in the release image (`llvm-objdump -d`):

  ```cpp
  apply(atomic(set(Pad::pue)));                      // one store to PAD + 0x2000
  apply(atomic(clear(Pad::pde)));                    // one store to PAD + 0x3000
  apply(atomic(write(Pad::DRIVEValC::_12ma)));       // 11: one SET store
  apply(atomic(write(Pad::DRIVEValC::_2ma)));        // 00: one CLR store
  apply(atomic(write(Pad::DRIVEValC::_8ma)));        // 10: a read, one store to PAD + 0x1000
  apply(atomic(clear(Pad::pue), set(Pad::pde), write(Pad::DRIVEValC::_4ma)));   // merged: one XOR store
  ```

- **`toggle(field)`** on a plain read-write bit: read, flip, write back.
- **The field API at its cheapest** (`Register/Exec.hpp`, `Semantics::writeBackActs` in `Register/Types.hpp`,
  emitted by svd_converter): a `set()` / `clear()` / `write()` of a field is one load, one OR or BIC of the field's own bits and
  one store. Only the register's one-to-* bits (write-one-to-clear flags, triggers) are written 0; reserved and
  read-only bits go back as read, so no wide mask is needed. **`Register::bit<N>(field)`**: one bit of a multi-bit
  field as a field of its own (here the two bits of DRIVE; in drivers a state machine's bit of PIO
  `CTRL.SM_ENABLE`). Both from a RAM function: `apply()` is inlined to the end, and `check_ram_funcs` fails the
  link of any variant - gcc `-Og` included - that would call into flash.
- **One literal write, three spellings**: `value<FT, V>()`, `std::integral_constant<FT, V>{}` and the generated
  `FieldValue` (`Pad::DRIVEValC::_8ma`) are one action type - a store of the constant (`static_assert` in
  `integralConstants()`). FT is the field's own type, spelled through the field
  (`std::remove_cvref_t<decltype(Pad::drive)>::DataType`, here the enum `DRIVEVal`), never a spelled `unsigned` (on
  the gcc trees `std::uint32_t` is `unsigned long`). `write()` takes every integral constant of the field's type as a
  literal; one of another type or kind - an interrupt index, a pin tag - is "type mismatch", never a runtime write.
- **A write-one-to-clear flag**: TIMER `INTR.ALARM_3` (`oneToClear` in the SVD), raised by the
  hardware when alarm 3 matches - its interrupt stays disabled, so only the raw flag moves - and
  cleared with **`reset(flag)`**: one store of its bit, no read (every `INTR` bit is in the
  register's write-ignored-if-zero mask).
- **(RP2350) POWMAN's password as a key field**: the protected registers carry `PASSWORD[31:16]`,
  write-only, and every partial write must name it. A whole-register write without it compiles
  (every bit is supplied); the chip ignores it and sets `BADPASSWD` (data sheet 6.4: "Writes to
  protected registers that don't include the password are ignored, setting a flag in the
  BADPASSWD register"). The example provokes that with `BOD_CTRL` written as it already is, and
  clears the flag - a write-one-to-clear bit in a protected register - with
  `apply(write(BADPASSWD::PASSWORDValC::password), reset(BADPASSWD::badpasswd))`, one store of
  `0x5AFE0001`.

## What does not compile

Each behind its own macro in `main.cpp`. To see one, take the `main.cpp` entry of
`build/compile_commands.json`, drop `-o`/`-c`/`-MD`/`-MF`/`-MT`, add `-fsyntax-only -D<name>`:

| macro | the line | clang says (after "static assertion failed due to requirement 'check': "; named since plan 09, 2026-10-04) |
|---|---|---|
| `EXAMPLE85_CLEAR_W1C` | `apply(clear(Timer::INTR::alarm_3))` | Register::clear writes a 0, which bit 3 of register 0x400B003C ignores (write-one-to-clear or write-one-to-set): use Register::reset to clear a flag |
| `EXAMPLE85_ATOMIC_W1C` | `apply(atomic(set(Timer::INTR::alarm_3)))` | Register::atomic on bit 3 of register 0x400B003C, a one-to-clear/one-to-set/one-to-toggle or read-only field: use reset() for a flag |
| `EXAMPLE85_VECTKEY` | `apply(set(Scb::AIRCR::sysresetreq))` | write of scb::aircr (0xE000ED0C) field(s) sysresetreq is a read-modify-write, which the register does not allow: key field(s) vectkey, vectkeystat (0xFFFF0000) read back something else than must be written - name the key in the same write, or write FULLREGISTER (Register::Semantics::mustSupply) |
| `EXAMPLE85_POWMAN_NO_KEY` (RP2350) | `apply(set(Powman::BOD_CTRL::isolate))` | write of powman::bod_ctrl (0x40100018) field(s) isolate is a read-modify-write, ... key field(s) password (0xFFFF0000) ... |
| `EXAMPLE85_BADPASSWD_NO_KEY` (RP2350) | `apply(reset(Powman::BADPASSWD::badpasswd))` | write of powman::badpasswd (0x40100000) field(s) badpasswd is a read-modify-write, ... key field(s) password (0xFFFF0000) ...: the flag's register is protected too |
| `EXAMPLE85_FIELD_NOT_READ` | `auto const padRead = apply(read(Pad::pue)); (void)padRead[Pad::pde];` | result[field]: bit 2 of register 0x40038040 was not read in this apply(); add read(field) to it, or index a field it reads (since 2026-10-18; before: "no viable overloaded operator[]" with the whole template spelled out) |
| `EXAMPLE85_TAG_AS_VALUE` | `apply(write(Pad::drive, Kvasir::Nvic::Index<0>{}))` | type mismatch: the compile time value written to bits 5:4 of register 0x40038040 must have the field's type (value<FieldType, V>()) (an interrupt index is an integral constant, but not of the field's type; the SDK's `tests/diagnostics_must_fail` pins it in CI) |
| `EXAMPLE85_READ_WRITE_ONLY` | `readWhole(SIO::Registers<0>::FIFO_WR::FULLREGISTER)` | Access violation: field(s) fifo_wr of sio::fifo_wr (0xD0000054) is not marked as readable (RP2350; RP2040: bits 31:0 of register 0xD0000054): a register no field of which can be read has a write-only FULLREGISTER, a field-less one the SVD's `<access>` (svd_converter, since 2026-10-23; before, FULLREGISTER was read-write and the read compiled to a load of the FIFO's write port) |

A key in a register with no readable field (`Register::Semantics{.mustSupply = ..., .writeOnlyRegister = true}`) is
checked too: such a register is never read, so a partial write that does not name the key is "write of ... does not
name the key field(s) ... the register is write-only, so it is never read and the key would be written as 0". No SVD
of these boards has one, so it has no macro here; Kvasir_SDK `tests/diagnostics_must_fail` pins it (`WOKEYREG`).

## Wiring

None.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
85_register_semantics: atomic aliases on GPIO15's pad, a write-one-to-clear TIMER flag, POWMAN's password
GPIO15 pad before: 0x...
REGS|OK|atomic(set(pue)), atomic(clear(pde)): one SET and one CLR store, nothing else changed|0x...
REGS|OK|atomic(write(drive = 12 mA / 2 mA)): one SET store, one CLR store|0x...
REGS|OK|atomic(write(drive = 8 mA)): a read and one XOR store|0x...
REGS|OK|atomic(clear(pue), set(pde), write(drive = 4 mA)): merged into one XOR store|0x...
REGS|OK|toggle(schmitt): exactly the one bit flipped|0x...
REGS|OK|the pad restored|0x...
REGS|OK|from RAM: set(bit<1>(DRIVE)) = 8 mA, clear(SCHMITT), the rest as it was|0x00000124
REGS|OK|from RAM: set(bit<0>(DRIVE)) = 12 mA|0x00000134
REGS|OK|read(bit<N>(DRIVE)): both bits 1|0x00000134
REGS|OK|the pad restored after the field writes|0x...
REGS|OK|INTCONST: write(drive, std::integral_constant<DRIVEVal, _12ma>{}) = 12 mA|0x...
REGS|OK|INTCONST: write(drive, value<DRIVEVal, _2ma>()) = 2 mA|0x...
REGS|OK|TIMER INTR.ALARM_3 set by the match|0x00000008
REGS|OK|reset(INTR.alarm_3) cleared it|0x00000000
REGS|OK|POWMAN BOD_CTRL written without the password: BADPASSWD set|0x00000001
REGS|OK|BADPASSWD cleared with the password|0x00000000
REGS|OK|BOD_CTRL written with the password: no BADPASSWD|0x00000000
REGS|DONE|ok=17|fail=0
```

The pad words depend on the chip and on what the boot left in GPIO15's pad (the RP2350 has an
`ISO` bit the RP2040 lacks). The RP2040 has no POWMAN: `REGS|DONE|ok=14|fail=0` there.
Run 2026-10-13: Feather (sanitize, and the gcc tree's `debug`) ok=15, Pico ok=12, `ub` 0.
Run 2026-10-25 (with the integral-constant block): Feather sanitize ok=17, Pico sanitize ok=14, `ub` 0 on both.

## Run it

From `kvasir_work`, the Feather on its probe (`build_pico` and the Pico's probe for the RP2040):

```
B=test_examples/build T=85_register_semantics_sanitize
JLINK_PROBE="Base Black" python3 Kvasir_SDK/tools/kvasir_bench.py printer start $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py flash $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py wait-for --timeout 30 $B $T 'REGS\|DONE'
```
