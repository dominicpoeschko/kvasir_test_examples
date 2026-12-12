# 100_named_diagnostics

What Kvasir's compile errors say since plan 09 (`plans/embedded_cpp_ideas/09_named_static_asserts.md`): a register
error names the register, the fields and the key; a Startup error names the pin, the entry, the interrupt by its SVD
name. Built as is, the example logs one line; each mistake compiles only with its macro. RP2350 only (POWMAN).

## What it shows

- **`KVASIR_STATIC_ASSERT(cond, (Generator<...>))`** (Kvasir_SDK `Util/Diagnostic.hpp`): a C++26
  user-generated `static_assert` message, built only when the assert fails. clang evaluates a message even for a
  passing assert, so a passing check is one trivial class (`Diagnostic::Check<true, Gen>`), and only
  `Check<false, Gen>` builds the text. Cost on whole firmware TUs (clang 23, sanitize `main.cpp`): i2c_testing
  +0.32 %, water_mix +0.19 %, rp2350_template +0.51 % compile instructions; 0 bytes of flash (102 release images
  byte-identical in `.text`).
- **The register messages** (`Register/Diagnostic.hpp`): every register with a key, a read side effect or
  no readable field names itself - svd_converter passes the register struct as `Register::Mode`'s second argument - so its errors
  name register and fields from the generated `fmt_string` / `field_names`. Other registers give address and bits;
  `svd_convert(... NAMED_REGISTERS ON)` (or `-DKVASIR_SVD_NAMED_REGISTERS=ON`) names them all - measured +0.05 % on
  rp2350_template, release `.text` identical, shipped off (dominic, 2026-10-04).
- **The Startup messages**: a resource names itself (`Io pin 0.7`, `DMA channel 2` - a tag's `describeAs`) and the
  entry; a list rule names the offending entry; an interrupt rule names the vector from the SVD (`interrupt 21
  (IO_IRQ_BANK0)`, svd_converter's generated `peripherals/InterruptNames.hpp`; core exceptions by their Armv8-M names).

## What does not compile

Each behind its own macro in `main.cpp`. To see one, take the `main.cpp` entry of `build/compile_commands.json`, drop
`-o`/`-c`/`-MD`/`-MF`/`-MT`, add `-fsyntax-only -D<name>`. clang prints `static assertion failed due to requirement
'check': ` before each text (gcc `static assertion failed: `).

| macro | the line | the message (the first error) |
|---|---|---|
| `EXAMPLE100_POWMAN_PARTIAL` | `apply(write(Powman::VREG::vsel, value<std::uint32_t, 5>()))` | write of powman::vreg (0x4010000C) field(s) vsel is a read-modify-write, which the register does not allow: key field(s) password (0xFFFF0000) read back something else than must be written - name the key in the same write, or write FULLREGISTER (Register::Semantics::mustSupply) |
| `EXAMPLE100_LITERAL_WIDE` | `apply(write(Pwm::CH<0>::DIV::_int, value<std::uint32_t, 300>()))` | literal 300 does not fit bits 11:4 of register 0x400A8004 (it holds 0..255) - bits above the field's width would be shifted out and silently lost |
| `EXAMPLE100_SET_WIDE` | `apply(set(Powman::VREG::vsel))` | Register::set only works on single bits, field(s) vsel of powman::vreg (0x4010000C) is bits 8:4: use Register::write to write values to wider bit fields |
| `EXAMPLE100_PIN_TWICE` | `Example::OtherLed` in the Startup list | a hardware resource is provided (configured, owned) by two peripherals: Io pin 0.7 - Example::OtherLed (and a second error: ... - HW::LedPinConfig) |
| `EXAMPLE100_LISTED_TWICE` | `HW::LedPinConfig` twice | a peripheral is listed twice in one Startup list (its init steps would run twice): HW::LedPinConfig |
| `EXAMPLE100_IRQ_TWICE` | two entries with an `Isr` on index 21 | two peripherals in one Startup list claim the same interrupt vector: only the first would ever run (two DmaBase instances need an interruptInstance each): interrupt 21 (IO_IRQ_BANK0) - Kvasir::Startup::Startup<...> |

Before plan 09 the first one read "this write reads the register first (a read-modify-write), which the register
does not allow: its read has a side effect, or it has key bits the write does not supply ..." with the address in
decimal inside clang's requirement line, and the pin error was `ResourceT<PinTag, 0, 7>` in the instantiation trail
with no word of the other provider.

## Wiring

None.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
100_named_diagnostics: built without a mistake - README shows the six diagnostics
```
