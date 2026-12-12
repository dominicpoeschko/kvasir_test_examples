# 226_otp_sbpi_burn

The raw burn of an OTP row through the OTP block's SBPI bridge, below the boot ROM (`Kvasir::Otp::burnBySbpi`,
chip_rp_common `OtpAccess.hpp` / `OtpSbpi.hpp`), and what `burnBySbpi` leaves to its caller. RP2350 only (the OTP).

**Dry by default: a burn is irreversible.** As built the example burns nothing. It reads the row, judges the locks
and logs what it would burn. With `constexpr bool burn = true` in `main.cpp` it burns one bit of row 0xf00 (the first
row of page 60, the last user page): the row's lowest bit not set yet. That bit stays set for the life of the chip,
and every further run takes one more. Pages 3 to 60 are free for user content; 0, 1 and 61 to 63 are reserved (61
holds the OTP access keys, 62 and 63 the lock rows; RP2350 datasheet 13.10).

## What it shows

- **`Kvasir::Otp::burnBySbpi(row, word, SbpiDpcr)`**: the boot ROM's raw programming sequence (pico-bootrom-rp2350
  `varm_otp.c`: prepare, program, cleanup) on the SBPI bridge, with every wait bounded and the DAP's DPCR picked by
  the caller.
  - `SbpiDpcr::rom` is the ROM's own raw write (ECCDIS).
  - `SbpiDpcr::bitRepairOff` (ECCDIS | BRPDIS) is for a row whose two flags are set: only so does such a row take a
    further bit.
  - Interrupts are masked from prepare to cleanup: the OTP windows answer with bus errors meanwhile.
  - A burn ORs bits in and never clears one.
- **The caller's part**, which `burnBySbpi` does not do:
  - the page writable for Secure code: PAGE60_LOCK1's LOCK_S, the majority of its three copies (RP2350 datasheet
    13.10), read through the raw window (`readLockRowsByWindow()`), and SW_LOCK60's SEC (`softLockSecure()`), both
    READ_WRITE;
  - the word: what the row holds plus the new bit;
  - the read-back through otp_access (`readRaw()`).

## Running it

```
python3 Kvasir_SDK/tools/kvasir_bench.py flash test_examples/build_pico2w 226_otp_sbpi_burn_sanitize
python3 Kvasir_SDK/tools/kvasir_bench.py wait-for test_examples/build_pico2w 226_otp_sbpi_burn_sanitize 'SBPI.DONE' --timeout 20
```

## Wiring

None.

## Expected log

Dry (as built), on a chip whose row 0xf00 is blank:

```
226_otp_sbpi_burn: dry run, nothing burnt
SBPI|CHECK|readLockRowsByWindow(): PAGE60_LOCK1 read|ok
SBPI|CHECK|readRaw(): row 0xf00 readable for Secure code|ok
SBPI|ROW|0x0f00|0x000000|LOCK_S 0|SW_LOCK60 SEC 0|writable
SBPI|CHECK|the word: the row as it is and one bit more|ok
SBPI|DRY|0x0f00|would burn 0x000001 (bit 0): nothing burnt, `burn` is false
SBPI|DONE|ok=3|failed=0
```

With `burn = true`, after the `SBPI|ROW` and word lines:

```
SBPI|CHECK|page 60 writable for Secure code (LOCK_S and SW_LOCK60 SEC READ_WRITE)|ok
SBPI|CHECK|burnBySbpi(): every instruction done, the PMC finished|ok
SBPI|CHECK|read back through otp_access: the row is the word|ok
SBPI|BURNT|0x0f00|0x000001 (bit 0)|reads 0x000001
SBPI|DONE|ok=6|failed=0
```
