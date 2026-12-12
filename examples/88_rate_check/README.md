# 88_rate_check

A clock divider chosen by the compiler, and the error of what it achieves checked by the compiler -
for a UART baud rate and an SPI clock. The example computes both the way the chip drivers do
(`Kvasir::Prescaler`), logs wanted / achieved / ppm, and then reads back the divider registers the
drivers really programmed and compares them with its own result.

## What it shows

`Kvasir_SDK/src/kvasir/Util/Prescaler.hpp`:

- **Exact rates**: an achieved rate is a `Rational` (num / den Hz), the error in ppm integer
  arithmetic; all of it is a constant expression, and a product that would overflow 64 bits is a
  compile error, never a wrap.
- **`fromFixedPoint`**: the PL011's divisor, clk_peri / (16 x baud), as a 16-bit integer and a 6-bit
  fraction (RP2350 data sheet 12.1.7.1; `UARTIBRD` / `UARTFBRD`) - the nearest one; a fraction that
  rounds to 64/64 carries into the integer. The data sheet's worked example (115200 baud from
  125 MHz = 67 + 52/64, +64 ppm) is a `static_assert`.
- **`search(..., Pick::notAbove)`**: the PL022's SCK = clk_peri / (CPSDVSR x (1 + SCR)), CPSDVSR
  even (data sheet 12.3.3.3 and SSPCR0.SCR). An SPI clock is never rounded up, so a slave rated for
  the wanted rate is never overclocked: 1 MHz from the Pico's 125 MHz is 992 kHz.
- **`assertInTolerance<achieved, wanted, tolerance, "what">()`**: the drivers' check (`UART.hpp`
  and `SPI.hpp` `BaudInTolerance`), with the numbers in the message. Made to fail on purpose
  (`-DEXAMPLE88_TOO_TIGHT` / `-DEXAMPLE88_DRIVER_TOO_TIGHT` on the compile command of `main.cpp`
  with `-fsyntax-only`), on the Feather, clang:

  ```
  error: static assertion failed due to requirement 'check': UART0 921600 baud: wanted 921600 Hz, got 921659.0 Hz
         (+64 ppm), allowed 10 ppm
  error: static assertion failed due to requirement 'check': UART baud rate: wanted 921600 Hz, got 921659.0 Hz
         (+64 ppm), allowed 10 ppm
  ```

  gcc prints the same text after `static assertion failed: `.
- **The compile-time text toolkit** (`Kvasir_SDK/src/kvasir/Util/Diagnostic.hpp`) behind that message:
  `Kvasir::Diagnostic::FixedString` (the `"what"` as a template argument), `Text` (`dec`, `fixed1` for
  "921659.0", `sdec(v, true)` for "+64"), and a generator whose `operator()` builds the text, asserted through
  `KVASIR_STATIC_ASSERT` - so the message is built only when the check fails, not for every check that holds
  (`Diagnostic::Message<Gen>` gives the same text as an object for golden tests). The SAM clock checks use the
  same toolkit (samd21_bench README, "The SAM clock messages").
  The second is the UART driver itself, configured with `maxBaudRateError = std::ratio<1, 100'000>`.
- **The table at boot**: five UART rates and four SPI rates, divisor and error, computed at compile
  time; and whether 7 MHz SPI would pass the default 1 % (on the Feather no: 150 MHz / 22 =
  6.82 MHz, -2.6 %; on the Pico yes: 125 MHz / 18 = 6.94 MHz, -0.8 %).
- **The check against the hardware**: the UART (TX only, 921 600 baud) and the SPI bus (1 MHz) are
  configured by their drivers from the same numbers; `UARTIBRD`/`UARTFBRD` must hold the example's
  integer and fraction, and `CPSDVSR x (1 + SCR)` its divisor (the driver may split it
  differently).

## Wiring

None (the UART's TX and the SPI pins are driven, nothing has to listen).

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
88_rate_check: clk_peri 150000000 Hz; UART0 at 921600 baud, SPI0 at 1000000 Hz
RATE|UART|wanted 9600 Hz|divisor 976 + 36/64|achieved 9600.000 Hz|0 ppm
RATE|UART|wanted 115200 Hz|divisor 81 + 24/64|achieved 115207.373 Hz|64 ppm
RATE|UART|wanted 921600 Hz|divisor 10 + 11/64|achieved 921658.986 Hz|64 ppm
...
RATE|SPI|wanted 1000000 Hz|divisor 150|achieved 1000000.000 Hz|0 ppm
RATE|SPI|wanted 7000000 Hz|divisor 22|achieved 6818181.818 Hz|-25974 ppm
RATE|SPI|7 MHz within 1 %: false
RATE|CHECK|UART|UARTIBRD 10 UARTFBRD 11|expected 10 + 11/64|ok
RATE|CHECK|SPI|CPSDVSR 2 SCR 74 = divisor 150|expected 150|ok      (the driver's split may differ)
RATE|DONE|ok=2|fail=0
```

The Pico's 125 MHz gives other divisors and errors (921 600 baud: 8 + 31/64, -857 ppm; 1 MHz SPI:
divisor 126, -7937 ppm; `7 MHz within 1 %: true`).

## Run it

From `kvasir_work`, the Feather on its probe (`build_pico` and the Pico's probe for the RP2040):

```
B=test_examples/build T=88_rate_check_sanitize
JLINK_PROBE="Base Black" python3 Kvasir_SDK/tools/kvasir_bench.py printer start $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py flash $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py wait-for --timeout 30 $B $T 'RATE\|DONE'
```
