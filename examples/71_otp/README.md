# 71_otp

The one-time-programmable memory through the bootrom: the chip id rows, a block of the
user area both raw and ECC-decoded, the critical boot flags and the page locks. The write
path is in the source behind a switch that is off. pico-examples' `otp/hello_otp`.

## What it shows

- **`Kvasir::Bootrom::otpAccess`** (`chip/rp_common/BootInfo.hpp`, new): the
  bootrom's accessor with `OtpCmd::ECC` and `OtpCmd::WRITE` flags on a row number. An ECC
  read returns two bytes per row (the 16-bit payload after the Hamming and polarity
  decode), a raw read four (the 24 bits as stored). The byte buffers are sized from a row
  count at compile time, `std::bit_cast` to arrays of rows, and handed back as a
  `std::expected` with the bootrom's return code as the error.
- **`Kvasir::criticalFlags()`, `otpPageLocks()`, `whiteLabelSerialNumber()`** (existing):
  what the bootrom decides its behaviour from.
- **Why writing is off**: rows 0x400 upward are the user area, and a bit written there is
  written for the life of the chip. `WriteUserRows = true` burns "Kvasir" into three rows,
  once.

## Wiring

None.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
71_otp: the OTP through the bootrom
chip id rows 0x000..0x003: 4e2a 1f08 9c3d 0071
row 0x400: raw 0x000000, ecc 0x0000
...
critical flags: secure boot false, debug disabled false, secure debug disabled false, boot arch ARM, glitch detector false
page locks: 1 false, 2 false, 29 false, 30 false, 31 false
no white-label USB serial in OTP
```
