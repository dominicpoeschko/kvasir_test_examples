# 221_otp_flash_chip

The flash and the OTP as code outside a `Flash::Region` reaches them: a firmware writing its A/B partner, a RAM image
working on a chip's flash, a loader reading its configuration rows. RP2350 only (the OTP).

## What it shows

- **`Kvasir::Flash::Chip`** (chip_rp_common `FlashChip.hpp`): the whole flash by flash byte offset.
  - `eraseSector()` and `program()` go through the boot ROM, with interrupts masked and XIP off (FlashOps.hpp).
  - `read()` goes through the untranslated, uncached XIP window, so it sees what the ROM has just written.
  - `timingTrusted()` says whether the XIP timing fits clk_sys; a read back would be shifted otherwise.
  - Which offsets may be written, and the read-back, are the caller's job; this example does both.
  - The sector is the ninth from the flash's end.
- **`Kvasir::Otp`** (chip_rp_common `OtpAccess.hpp`), reads only:
  - `readEcc()`, the span form and the one-row form: the chip id rows, and the same bytes `Bootrom::otpAccess`
    gives (71_otp);
  - `readRaw()` against `readRawWindow()` on page 16's lock row (PAGE16_LOCK0, row 0xfa0): the same 24 bits;
  - `readLockRowsByWindow()`: a lock row goes through the window, any other row through otp_access;
  - `keysValid()`: OTP KEY_VALID, which access keys of page 61 were enrolled at the OTP block's last reset - the
    hardware's record, no row of page 61 read (a valid key's rows cannot be read). Logged only.
- **A soft lock only tightens**, until the OTP block's next reset (which resets the processors too, RP2350 datasheet
  13.1). Page 16 is the first user page.
  - `tightenSoftLock(16, 3, 0)` makes it inaccessible to Secure code: `softLockSecure(16)` reads 3, and otp_access
    refuses the page's rows.
  - Writing a looser value changes nothing: the hardware ORs it in.
  - The lock row still reads through the raw window, which is under page 62's locks, not page 16's.
- **Nothing is written to the OTP**: a written bit stays written for the life of the chip. `Otp::writeRaw` and
  `writeEcc` are not run here.

## Run it

```sh
K=Kvasir_SDK/tools/kvasir_bench.py; B=test_examples/build_pico2w; T=221_otp_flash_chip_sanitize
python3 $K printer start $B $T && python3 $K flash $B $T && python3 $K wait-for $B $T 'OTPCHIP\|DONE' --timeout 30
python3 $K ub $B $T; python3 $K printer stop $B $T
```

Ran on the Pico 2 W (Base Black, an RP2350 A2) on 2026-11-16, clang sanitize: `OTPCHIP|DONE|ok=17|fail=0`, ub 0.
Again 2026-11-23 with `keysValid()`: `ok=17|fail=0`, ub 0, KEY_VALID `0x01` on that board (one key valid; the
datasheet does not say which bit is which key).

## Expected log

```
OTPCHIP|CHECK|timingTrusted(): the XIP timing fits clk_sys, a read back can be trusted|ok
OTPCHIP|CHECK|eraseSector(): the sector reads erased (0xFF) through the uncached window|ok
OTPCHIP|CHECK|program(): two pages read back as written, the second half-page still erased|ok
OTPCHIP|CHECK|read(): from an offset in the middle of a page|ok
OTPCHIP|CHECK|program(): fourteen pages in one call|ok
OTPCHIP|FLASH|sector 0x003f7000|first bytes 0x07 0x14 0x21
OTPCHIP|CHECK|readEcc(): the four chip id rows|ok
OTPCHIP|CHECK|readEcc(): the bytes Bootrom::otpAccess gives|ok
OTPCHIP|CHECK|readEcc(row): one row, low byte first|ok
OTPCHIP|CHIPID|0x.... 0x.... 0x.... 0x....
OTPCHIP|CHECK|readRaw() and readRawWindow(): page 16's lock row, the same 24 bits|ok
OTPCHIP|CHECK|readLockRowsByWindow(): a lock row through the window|ok
OTPCHIP|CHECK|readLockRowsByWindow(): any other row through otp_access|ok
OTPCHIP|KEYS|KEY_VALID 0x01: one bit a valid key of page 61
OTPCHIP|SOFTLOCK|page 16|SEC 0 before|row 0x400 readable
OTPCHIP|CHECK|readRaw(): a user row reads while its page is not locked|ok
OTPCHIP|CHECK|tightenSoftLock(): SW_LOCK16.SEC reads 3 now|ok
OTPCHIP|CHECK|and otp_access refuses page 16's rows|ok
OTPCHIP|CHECK|a looser value written changes nothing: the hardware ORs it in|ok
OTPCHIP|CHECK|the lock row still reads through the raw window (under page 62's locks)|ok
OTPCHIP|CHECK|the pages beside it as they were|ok
OTPCHIP|DONE|ok=17|fail=0
```
