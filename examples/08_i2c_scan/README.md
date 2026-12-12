# 08_i2c_scan

`i2cdetect` for the STEMMA QT connector: every address from 0x08 to 0x77 gets one
address-only read, and every ACK is logged with the chips that may live there. Repeats every
10 s.

## What it shows

- **`HW::I2cBus<Clock>`** (`common/Buses.hpp`): the chip's queued I2C master on the board's
  header. An interrupt-driven bus with a request queue, per-transaction timeouts and a
  stuck-bus recovery (clocking SCL until a slave releases SDA). 400 kHz on GPIO2/3 (I2C1);
  the SCL timing is computed at compile time.
- **`Kvasir::I2C::Scanner<I2c, Clock, Catalogue, AddressProbe, ScanConfig>`** (kvasir_devices
  `I2C/Scanner.hpp`): `start()` scans 0x08..0x77 (`start(from, to)` a range, `start(list)` only
  those), `turn()` once a loop turn submits one probe at a time and takes its answer, `done()`,
  `found(a)`, `count()`. A bus fault is told apart from a NAK (`faulted(a)`, `faults()`, a warn
  line each), and a probe the bus never answers is given up on after the Config's
  `probeTimeout` (100 ms here, 1 s by default) - counted as a fault, the scan goes on, and an
  answer that comes later is not taken for the next address's: the probe's callback hands its
  result to the loop through an `Engine::Pending` with a generation, as a device's request does.
- **`Kvasir::I2C::Catalogue<Chips...>`**: built by the compiler from the chip descriptions'
  `Address`/`Addresses`; `forEachFound(f)` calls `f(address, hint)` with the names of every
  chip that may answer there ("SHT3x / SHT4x" at 0x44, "unknown" when none of the list does).
  The drivers then tell which it is. A bus with parts that are talking wants `BusScan`
  (`I2C/BusScan.hpp`, i2c_testing) instead: it takes part in the Bus rather than going round it.
- **`I2c::turn()` once per loop turn.** It owns the timeouts, the post-fault settle time
  and the recovery; a bus that is never polled never times out.

## Wiring

Anything with a STEMMA QT / Qwiic cable: a sensor, an OLED. With nothing attached the scan
reports zero devices (the connector has its own pull-ups, so the bus is not stuck).

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
08_i2c_scan: I2C1 on GPIO2 (SDA) / GPIO3 (SCL) at 400000 Hz, 0x08..0x77 every 10s
scan #1 ...
  0x23 ACK  BH1750
  0x44 ACK  SHT3x / SHT4x
scan #1 done: 2 device(s), 0 bus fault(s)
```

`i2c scan: 0x.. bus fault (not a NAK)` (a warn line of the scanner) on an address means a timeout or a stuck line, which is what one
dead part on a chain looks like. The LED is on while a scan runs.

A bus with nothing on it and no pull-ups reads SDA and SCL low (the Pico's GPIO4/5 on the bench,
2026-10-24): every address is a bus fault or a probe given up on after 100 ms, the bus driver's
recovery backs off between tries, and the scan still ends - `scan #1 done: 0 device(s), 112 bus
fault(s)` after about 50 s.
