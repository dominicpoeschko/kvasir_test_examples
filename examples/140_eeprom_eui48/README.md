# 140_eeprom_eui48

The EUI-48 node address of a Microchip 11AA02E48, a 2 Kbit UNI/O EEPROM on one wire, read with kvasir_devices'
`Kvasir::Eeprom11AA02E48` bit-banged on one GPIO. Every second the example makes up to three reads, each with
interrupts masked, and logs either the address (with the EUI-64 made from it) or `NONE`. It keeps doing that, so a
part fitted while it runs is found at the next second, and one pulled off is reported missing, with no reset.

## What it shows

- **`Kvasir::Eeprom11AA02E48::readMacBlocking<Clock, Pin, Timing>()`**: the standby pulse (650 us high, TSTBY
  >= 600 us), THDR, the start header 0x55 the part learns the bit period from, the device address 0xA0, READ (0x03),
  the word address 0x00FA, then six data bytes, Manchester coded at T_E = 2 x `halfBit` = 50 us, with MAK after bytes
  1-5, NoMAK after byte 6 and the part's SAK after every byte. A bit without its middle edge or a missing SAK fails
  the read; the bits without their edge are counted and logged once, after the line has been released (a log call
  between two half bits would stretch the next one, and the part answers that by going idle).
- **A timed read with interrupts masked on the hardware timer**: `Kvasir::Core::IrqGuard` around each
  read, and `HW::TimerClock` for the delays. `TimerClock::delay` spins on the TIMER block's 64-bit counter and needs
  no interrupt; `SystickClock::delay` counts its own overrun interrupt, which is masked here. SysTick stays in the
  Startup list because it stamps the log lines.
- **The attempts as the example's own loop**, unmasked between two reads, and the longest read logged as `read=`.
  The driver's `readMacBlockingRetry(attempts)` is the same loop, but with the mask around all of it.
- **The protected block 0xFA-0xFF** (data sheet 7.2) and the **EUI-64** made by putting 0xFFFE between the OUI and
  the extension identifier (7.2.1).
- **Recovery by itself**: no state waits for anything; every second is a fresh read.

## Wiring

| 11AA02E48 | board |
|---|---|
| SCIO | `onewire` (Feather: D6; Pico boards: GPIO9). Take a DS18B20 off it. |
| VCC | 3V3 |
| VSS | GND |

**Pull-up: 2.2 k from SCIO to 3V3, not the 4.7 k of the 1-Wire bus (21).** The master releases the line for a high,
so a rising edge is the pull-up charging the line. The data sheet (DS20002122D) wants SCIO's input rise time TR at
most 100 ns (Table 1-2, param 7). The 10-90 % rise of an RC is 2.2 RC. With about 20 pF of part, pin and wiring
(the part alone is up to 7 pF, Table 1-1 D8; the 20 pF is an estimate, not a measurement), 4.7 k gives about 210 ns
and 2.2 k about 97 ns. When the part pulls low against 2.2 k at 3.3 V it sinks 1.5 mA. That is inside its output
current limit of 3 mA at 2.5 V and 4 mA at 5.5 V (Table 1-1 D6). But VOL (0.4 V max) is specified only at 200-300 uA
(Table 1-1 D5), so the low level at 1.5 mA is not given by the data sheet: look at it on a scope when a part is
fitted.

## Expected log

Feather RP2350, **without a part** (none on the bench yet), `140_eeprom_eui48_sanitize` (2026-10-18; `kvasir_bench.py
ub` = 0). Every read finds no middle edge in any of the 48 data bits and no SAK, so each period is three reads, three
warnings and one `NONE` line; a read takes 7.2 ms with interrupts masked:

```
boot: test_examples(...) reset cause: por
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
140_eeprom_eui48: 11AA02E48 on GPIO6, T_E 50µs, up to 3 reads every 1s
11AA02E48: 48 Manchester violation(s) (start bit equal to data bit)
11AA02E48: 48 Manchester violation(s) (start bit equal to data bit)
11AA02E48: 48 Manchester violation(s) (start bit equal to data bit)
EUI48|NONE|attempts=3|read=7196µs|found=0|missing=1
...
EUI48|NONE|attempts=3|read=7192µs|found=0|missing=4
```

`140_eeprom_eui48_release_log` prints the same, with `read=7170µs`.

**With a part** (not run yet): one line a second, `attempts=1`, the same address every time and after a reset, an OUI
of Microchip's (data sheet 7.2: 00-04-A3, 00-1E-C0, D8-80-39, 54-10-EC):

```
EUI48|00:04:a3:xx:xx:xx|eui64=00:04:a3:ff:fe:xx:xx:xx|attempts=1|read=...|found=1|missing=0
```

Pulled off, the next line is `NONE`; put back, the address comes back without a reset.

The host test of the driver is kvasir_devices `test/gpio/` (`gpio_eeprom_11aa02e48_test`): a UNI/O model of the
part that checks the master's timing against the data sheet and answers as the part does.
