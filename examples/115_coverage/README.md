# 115_coverage

llvm source coverage of a running board: which source regions ran, read live through the printer.

## What it shows

- **The `coverage` variant** (`kvasir_executable_variants(... COVERAGE)`, here `add_example(115_coverage
  COVERAGE)`): release_log's image with clang's `-fprofile-instr-generate -fcoverage-mapping` and one-byte
  counters on the firmware's own translation units (the header-only Kvasir code included; libc, libc++
  and compiler-rt stay uninstrumented), linked with compiler-rt's bare-metal profile runtime
  (`Kvasir_SDK/lib/compiler-rt/profile.cmake`). Built in the clang trees only.
- **`Kvasir::Coverage` in the Startup list** (`kvasir/Util/Coverage.hpp`): at boot it lets the runtime
  lay out the `.profraw` and records where each piece lives - the header copied, counters, records and
  names by address. In the other four variants it is an empty entry: one Startup list for all.
- **Reading it without stopping the board**: `kvasir_bench.py coverage` reads the manifest and the
  counters through the printer, takes records and names from the ELF, writes
  `115_coverage_coverage.profraw/.profdata` and prints `llvm-cov report`.
- **What never ran shows**: `classify`'s negative branch stays uncovered; `rare()` is uncovered until
  the host writes 1 to `requested` - the next read covers it, no reset.
- Cost here (Feather, 2026-10-08): `.text` 4.8 -> 18.2 KB, `__llvm_prf_data` 70 KB + `__llvm_prf_names`
  73 KB in flash, RAM +3.4 KB (2.9 KB counters, 0.6 KB manifest).

## Wiring

None.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
115_coverage: coverage on, manifest status 0, 6 pieces
COV|DONE|loops=1000|first=250
COV|RARE|taken                      (after the host wrote requested)
```

The other variants log `115_coverage: coverage off (not the coverage variant)`.

## Expected host output

```
kvasir_bench.py coverage test_examples/build 115_coverage_coverage
test_examples/examples/115_coverage/main.cpp   53   14   73.58%   3   1   66.67% ...   (rare() missed)
... after writing 1 to `requested`:
test_examples/examples/115_coverage/main.cpp   53    2   96.23%   3   0  100.00% ...   (classify's x < 0)
```

## Run it

```bash
K=Kvasir_SDK/tools/kvasir_bench.py B=test_examples/build T=115_coverage_coverage
python3 $K printer start $B $T
python3 $K flash $B $T
python3 $K wait-for $B $T 'COV\|DONE' --timeout 20
python3 $K coverage $B $T
python3 -B - <<'PY'            # the rare path: write `requested` through the printer
import sys; sys.path.insert(0, "Kvasir_SDK/uc_log/tools"); import uc_log_client as c, subprocess
from pathlib import Path
addr = int(subprocess.run(["llvm-nm", "test_examples/build/115_coverage_coverage.elf"], capture_output=True,
           text=True).stdout.split(" b requested")[0].split()[-1], 16)
c.request(c.control_socket_path(Path("test_examples/build/rtt_log/115_coverage_coverage")), c.req_write([(addr, 1)]))
PY
python3 $K coverage $B $T
```
