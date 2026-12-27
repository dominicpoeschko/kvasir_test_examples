# 110_memory_check

`memcpy`, `memmove` and `memset` and their AEABI entry points, checked against plain byte loops for
every length, alignment and overlap their word and block paths branch on.

## What it shows

- **Which functions a copy ends in**: `std::memcpy` / `memmove` / `memset`, and the entry points the
  compiler calls by itself for a copy whose alignment it knows (`__aeabi_memcpy4`, `__aeabi_memclr8`,
  ...). On the RP2040 these are Kvasir's Thumb-1 assembly (Kvasir_SDK `lib/libc/kvasir/arm/
  memory_v6m.S`: LDM/STM blocks, a shifted word copy for a source that is not aligned like its
  destination, a backward word copy for an overlapping `memmove`, STM for `memset`); on the RP2350
  llvm-libc's C++ behind compiler-rt's entry points.
- **The cases such a routine gets wrong**: every length from 0 to 80 and one below, at and above
  128, 256 and 1024 (the short loop, the word loop, the 16- and 32-byte blocks and their tails);
  every pair of alignments of the two pointers; for `memmove` every small distance in both
  directions (-33 to +33), where a copy in the wrong direction destroys its own source; for
  `memset` four values, one wider than a byte. The bytes in front of and behind the destination
  must not change, and the returned pointer is the destination.
- **The reference is a byte loop the compiler cannot turn back into the function under test**: an
  empty `asm volatile` in each turn.

Found by this example on 2026-10-06, the day the assembly was written: its `memmove` sent a
destination just below an overlapping source through `memcpy`'s short loop, which copied last byte
first - 658 of 22,140 checks. The copy loops run first to last since.

## Wiring

None.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
110_memory_check: 90 lengths up to 1024, every pair of alignments, 19 overlap distances
MEM|DONE|ok=22140|fail=0
```

A failure logs `MEM|FAIL|<function>|n=<length>|to +<offset>|from +<offset>` (the first 12) before
the DONE line.

## Run it

```bash
K=Kvasir_SDK/tools/kvasir_bench.py B=test_examples/build_pico T=110_memory_check_sanitize
python3 $K printer start $B $T --jlink "<your J-Link>"           # the Feather: build, "Base Black"
python3 $K flash $B $T
python3 $K wait-for $B $T 'MEM\|DONE' --timeout 120
python3 $K ub $B $T
```

`ok=22140|fail=0` on the Pico (the assembly) and on the Feather (llvm-libc) in sanitize and
release_log, 2026-10-06. Run it on an M0+ board after every change to `memory_v6m.S` and after every
LLVM port.
