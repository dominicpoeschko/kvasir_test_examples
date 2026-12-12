# 113_libc_link_check

Every C entrypoint the vendored llvm-libc builds, linked into one image, and the libc state behind
them checked at run time.

## What it shows

- **A link that fails for a missing libc object**: `Kvasir_SDK/cmake/tools/libc_link_probe.py`
  reads the active sources of `lib/libc/libc.cmake` and writes `libc_link_probe.S`, one `.word` per
  entrypoint (245 on 2026-10-08). Every image elsewhere is LTO-linked: what no firmware calls is
  dropped before the linker looks for the objects it would need, so a source switched on without its
  dependency stays green until the first caller. Here every entrypoint is referenced, in all four
  library flavours (`-Og`, `-Oz`, `-Oz` with log, `-Oz` with sanitizers), with clang and gcc, on the
  M0+ and the M33. Before 2026-10-08 it failed on errno (`strtoimax`, `strtoumax`, `strdup`, `nan`,
  `nanf`), `strsignal` and `free`/`aligned_alloc` without a heap - see plans/atfe_ideas plan 08.
- **errno**: `strtoimax`/`strtoumax` set `ERANGE` on overflow and `EINVAL` for base 1, and leave
  `errno` alone on success; `nan()` with a run-time tag returns a NaN without touching it.
- **The heap's own functions**: `strdup`, `aligned_alloc`, `free` (`HEAP_SIZE 2k`).
- The probe costs about 120 KB of flash (all of the libc at `-Oz`); only this example carries it.

## Wiring

None.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
113_libc_link_check: 245 libc entrypoints linked
LIBC|DONE|entrypoints=245|ok=9|fail=0
```

On a newlib tree: `entrypoints=0`, `ok=7` (no probe table, no strdup). A failure logs
`LIBC|FAIL|<check>|errno=<n>` before the DONE line.

## Run it

```bash
K=Kvasir_SDK/tools/kvasir_bench.py B=test_examples/build T=113_libc_link_check_sanitize
JLINK_PROBE="Base Black" python3 $K printer start $B $T   # the Feather; build_pico: EDU
python3 $K flash $B $T
python3 $K wait-for $B $T 'LIBC\|DONE' --timeout 20
python3 $K ub $B $T
```

Build it in every tree after every LLVM port (`just build full`): the link is the check.
