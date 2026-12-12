# 212_i2c_read_back

The device engine's read-back of every write group (kvasir_devices `Engine/DeviceConfig.hpp` `EngineDefaults`:
`readBackInterval`, `readBackDelay`; the reaction is `Engine/Engine.hpp` `configureAgain`). Three I2C devices on a bus
the example simulates, each Config with `readBackInterval = 250ms`, `readBackDelay = 20ms`: a PCA9557 expander (the
real description), a part whose Init writes its power mode (`PoweredPart`, the example's own), and a TMP1075 (the real
description). Once all three have held their registers for two read-backs, the example resets the expander and the
powered part behind the engine's back - every register back at its power-up value while they keep answering, as a
pulse on a reset pin too short to show as NAKs leaves them - and judges what the engine makes of it. One
`READBACK|CHECK` line per check, then `READBACK|DONE|ok=..|fail=..`; then they run on. Both RP chips.

## What it shows

- **`readBackInterval`** (default 0: off): every write group the chip can read back - a state (not Transient), one
  transaction, to a register, or what the group's `readBack` says - is read back this often, and `readBackDelay`
  (default 100 ms) after each write. Nothing on the bus says a part was reset; only a read-back can tell.
- **A part whose Init only reads** (the expander: its Init reads the input port) has its write groups written again
  in the description's order - Output before Direction, so the latch holds its value before a pin drives - without a
  bring-up: the link stays `answering`.
- **A part whose Init writes registers** (`PoweredPart`: its power mode, which no write group holds) is brought up
  again: its Init's write first, then its write groups.
- **Either way `bringUps()` counts it**: `broughtUp(seen)` is where the application redoes what it set up beyond the
  write groups, and no sample read from the reset part stands - `valid()` waits for the next read.
- **A register that does not read back as written says so in its description**: the TMP1075's configuration reads OS
  as 0 and its unused low byte as FFh (its data sheet, Table 7-8; `Tmp1075::Config::verify()` compares bits 14:8), so
  0x40FF read back after 0xC000 is no mismatch.
- One warning per episode: `PCA9557 at 0x18: register 0x01 reads 0x0, not what it was written -- the part lost its
  registers, configuring it again` (in the variants with a log).
- **The bus**: a queued I2C master's shape (`Kvasir::I2C::Queue::I2CRequest<16>`, `submit()`, `Kvasir::Bus::Outcome`)
  answered from the main loop by three register models instead of a peripheral, as in 183_fault_backoff - the engine
  cannot tell.

## Wiring

None.

## Run it

`kvasir_bench.py wait-for <tree> 212_i2c_read_back_sanitize 'READBACK\|DONE'`, or with `-DKVASIR_DEVICE_TESTS=ON`
`ctest --test-dir <tree> -L device -R 212`.

## Expected log

`212_i2c_read_back_sanitize` on the Pico 2 W, 2026-11-06 (`kvasir_bench.py ub` = 0):

```
boot: test_examples(0.3.0+5fb4733.dirty 2026-11-06 19:41:37 212_i2c_read_back_sanitize/size Clang-23.1.4) reset cause: coreReset
board: Raspberry Pi Pico 2 W (RP2350A, 150 MHz, 4 MiB flash)
212_i2c_read_back: every write group read back every 250ms, 20ms after each write; two parts reset behind the engine's back
POWERED at 0x2a: up
PCA9557 at 0x18: up
TMP1075 at 0x48: up
POWERED at 0x2a: register 0x01 reads 0x0, not what it was written -- the part lost its registers, configuring it again
POWERED at 0x2a: up
PCA9557 at 0x18: register 0x01 reads 0x0, not what it was written -- the part lost its registers, configuring it again
READBACK|CHECK|held while nothing reset them: no mismatch, read back every interval|ok
READBACK|CHECK|both parts found reset, their registers back within one interval|ok
READBACK|CHECK|written in the description's order: Output before Direction|ok
READBACK|CHECK|its Init only reads: no bring-up, the link stayed up|ok
READBACK|CHECK|counted as configured again: broughtUp() says so once|ok
READBACK|CHECK|no sample read from the reset part stood: valid() waited for the next|ok
READBACK|CHECK|the part whose Init writes was brought up again, its Init's write first|ok
READBACK|CHECK|TMP1075: its configuration reads OS 0 and FFh in the low byte, and is no mismatch|ok
READBACK|DONE|ok=8|fail=0|back after 170ms
```

The second `POWERED ... up` is its bring-up again; the expander has none (its Init only reads). "back after" is the
time from the reset to both parts holding their registers again: the next read-back of each, up to one interval
(250 ms) apart from it, plus the rewrites. The Feather and the Pico (RP2040) build warning-free and are not on a probe
today: their runs are owed.
