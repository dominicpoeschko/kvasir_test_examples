# 240_sd_card

A microSD card in SPI mode. The driver brings the card up; every ten seconds the example reads the card's last block,
writes it back unchanged and reads it again. What is on the card stays as it was.

## What it shows

- **`Kvasir::SPI::SdCard<Spi, Clock, Cs>`** (`kvasir_devices/src/kvasir/Devices/SPI/SdCard.hpp`): bring-up, `read()`
  and `write()` of one block as asynchronous operations on the queued SPI master. `turn()` once a loop turn,
  `takeDone()` hands out the outcome once.
- **The card checks what it receives.** In SPI mode a card ignores every CRC until it is told otherwise. The bring-up
  sends CMD59 for that, so a bit that turns over on MOSI, in the address or in the data, ends in
  `SdResult::crcError`: no wrong block is written, and none is read. `crcChecked()` says whether the card took CMD59.
  `crcError` is the one result that is worth starting again at once; the example does it twice. Each is logged (rate
  limited), and eight in a row count as a lost card (`SdCardDefaults::crcErrorsLost`).
- **`ok` after a write means programmed.** Some errors are found only while the card programs. The driver asks for them
  with CMD13 once the card is no longer busy; such a write is `SdResult::rejected`. The log line has the card's status.
- **No card is no end.** An empty socket, a card pulled in the middle or one that stops answering is brought up again by
  the driver, at once or after a pause that doubles (`SdCardDefaults::retryAfter`). The loop has nothing to do for it.
- **`misoPull`** in the SPI configuration: with no card in the socket MISO floats, and the pads reset with a pull-down.
  Low reads as an answer; the pull-up makes it "no card".

`SPI/SdBlockDevice.hpp` is the same card as a blocking device for a file system; it does the retries itself
(`readRetries`, `writeRetries`).

## Wiring

A microSD breakout for 3.3 V on the SPI header, CS to `spi_cs` (D25 on the Feather, GPIO13 on the Pico 2).

## Expected log

Not run on a board yet: the lines are the code's, every number in them is made up.

```
240_sd_card: CS GPIO25, SPI0 at 12500000 Hz, a round every 10s
sd card up: SDHC/SDXC, OCR 0xc0ff8000, 62521344 blocks, CID MID 0x03 OID 0x5344 PSN 0x12345678
card up (1): 30528 MiB, it checks the CRC of what it receives: true
round 1: read, written and read back in 5210us: verified (0 CRC errors so far)
```

With the socket empty there is no line but the banner until a card is in it. After the card is pulled during a round:

```
sd card lost (3) -- bringing it up again
round 4: read failed: timeout
card up (2): 30528 MiB, it checks the CRC of what it receives: true
```
