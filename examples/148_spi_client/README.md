# 148_spi_client

What a driver on the queued SPI master uses, from `kvasir_devices/src/kvasir/Devices/SPI/Client.hpp`: its chip select
as `Kvasir::SPI::ChipSelect<Cs>` and one frame in flight as `Kvasir::SPI::OneFrame<Master>`. NorFlash, SdCard,
Ads131m0X, Ltc2400 and SpiDcsBus's commands run on OneFrame; every SPI driver takes its `Lines` from ChipSelect. The
SPI header with nothing attached clocks frames as if a part were there. The example judges itself:
`SPI_CLIENT|DONE|ok=..|fail=..`.

## What it shows

- **`ChipSelect<Cs>::lines`**: CS low while the frame is on the wire and high after it, read back from the pin.
  `release()` drives CS high and belongs in the driver's constructor. `ChipSelect<Cs, false>` leaves CS low after
  the frame (`lines.deselect` is null). `select` is one function per pin, so it is also the device's hold identity.
- **`OneFrame`**: `start()` puts it in `running`, and `take()` gives `ok` once and then `idle`. `running` is stored
  before the submit, so a completion inside `submit()` is not lost. It uses only loads and stores, no RMW, so it is
  safe on the M0+ without atomic shims.
- **A second `start()` while the frame runs is refused**: one transfer on the wire, not two.
- **A submit the master refuses (its queue is full)**: `start()` returns false and the state stays `idle`.
  `refuse()` turns the refusal into a `failed` verdict for the loop. The next start goes again.
- **A frame the master fails**: here its deadline passes behind a long frame (`timedOut`). The verdict is `failed`,
  and the next frame is ok again. `cancelled` would be treated the same way.
- **One verdict per accepted frame** (7 for 7).

## Wiring

None.

## Expected log

Feather RP2350, `148_spi_client_sanitize` (2026-10-18; `kvasir_bench.py ub` = 0; `_release_log` the same):

```
148_spi_client: SPI 250000 Hz with nothing attached, 4096 byte frames
SPI_CLIENT|frame: accepted true, running true, verdict ok, CS low on the wire true, CS high after true, then idle
SPI_CLIENT|second start: first true, second false, verdict ok, 1 transfer(s) on the wire
SPI_CLIENT|queue full: 8 queued behind, start refused true, state idle, after refuse() failed, then ok
SPI_CLIENT|failed frame: accepted true, verdict failed, the next ok
SPI_CLIENT|verdicts: 7 for 7 accepted frames
SPI_CLIENT|DONE|ok=5|fail=0
```

On the Pico (RP2040, `build_pico`) the log is the same, `ok=5|fail=0`, with 0 UB.

## Run it

```
B=test_examples/build T=148_spi_client_sanitize
JLINK_PROBE="Base Black" python3 Kvasir_SDK/tools/kvasir_bench.py printer start $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py flash $B $T
python3 Kvasir_SDK/tools/kvasir_bench.py wait-for --timeout 30 $B $T 'SPI_CLIENT\|DONE'
python3 Kvasir_SDK/tools/kvasir_bench.py ub $B $T
```
