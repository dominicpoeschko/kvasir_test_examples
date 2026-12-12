# 86_stack_canary

The value every `-fstack-protector` function hides on its stack is new on every boot. The example
reads it, keeps it across reboots in `.noInit`, reboots itself five times and then says how many
different values it saw.

## What it shows

- **`__stack_chk_guard`** (Kvasir_SDK `StartUp.hpp`): the canary the compiler's stack protector
  copies into a protected frame on entry and compares on return (`__stack_chk_fail`, a
  `Panic::Cause::stackSmash` - 80_panic_reboot sets one off). It lives in `.noInit`, so nothing
  that runs before it is seeded clears it, and core 0 seeds it once per boot, before the global
  constructors.
- **The chip's entropy** (`StackGuardEntropy`, the chip package's `StartUp.hpp`):
  - RP2350: the boot ROM's `BOOT_RANDOM` (`get_sys_info` flag 0x0010, "a 128-bit random number
    generated on each boot", data sheet 5.4.8.17), its four words XORed;
  - RP2040: `ROSC.RANDOMBIT` read 32 times (data sheet 2.17.5: not fit "for security systems",
    enough to make the canary differ between boots and images).

  A chip without a source returns a fixed constant, 0xdeadc0de - 0xdeadc000 after the low byte -
  which this example counts as a failure.
- **The low byte is always 0**: a terminator, so an unbounded string copy that overran the canary
  cannot write a correct one back.
- **A tour across reboots** (80_panic_reboot's pattern): the state lives in `.noInit`, a boot whose
  reset cause is not a watchdog reboot starts it over, and `Kvasir::Bootrom::reboot()` makes the
  next boot.

## Wiring

None.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
86_stack_canary: reset cause ...: a tour of 6 boots starts
CANARY|BOOT|0|guard=0x8c1f3a00|low byte 0x00
board: ...
CANARY|BOOT|1|guard=0x27e95500|low byte 0x00
...
CANARY|BOOT|5|guard=0x...00|low byte 0x00
CANARY|DONE|boots=6|distinct=6|lowbyte0=6|fallback=0|ok=3|fail=0
```

A boot that had no entropy says `|the fallback constant: no entropy` on its `BOOT` line. Lines
written in the last milliseconds before a reboot can be missing from the log (RTT drops what nobody
reads in time); the tally is the device's own. With a log printer attached, use one that knows
announced resets (see 80_panic_reboot); as there, the tour's first boot and every boot after a
reboot the printer heard wait up to 3 s for it to listen again.

## Run it

From `kvasir_work`, the Feather on its probe (`build_pico` and the Pico's probe for the RP2040):

```
B=test_examples/build T=86_stack_canary_sanitize
JLINK_PROBE="Base Black" python3 Kvasir_SDK/tools/kvasir_bench.py printer start $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py flash $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py wait-for --timeout 30 $B $T 'CANARY\|DONE'
```
