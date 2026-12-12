# 135_libc_exit_record

An assertion inside llvm-libc ends in a panic record that names the asserting code. The first boot frees a pointer
the heap never handed out: llvm-libc's freelist heap checks it (`LIBC_ASSERT(is_valid_ptr(bytes) && "Invalid
pointer")`), writes the assert's text, and calls `internal::exit(0xFF)` -> `__llvm_libc_exit`
(`Kvasir_SDK/src/kvasir/StartUp/StartUp.hpp`) -> `Panic::raiseAt`. The injected handler records and reboots; the next
boot judges the record. Only in llvm-libc trees (registered under `CLIB llvm`, `HEAP_SIZE 1k`).

## What it shows

- **`__llvm_libc_exit`**: `beginFatal()`, the `libc exit(255)` line, a panic with cause `abort` and the exit status
  as its **detail** (255) - before, the status was lost (detail 0).
- **The record's site is the asserting code**, not `__llvm_libc_exit` or `internal::exit`: llvm-libc's
  `internal::exit` is inline since Kvasir's patch of `OSUtil/exit.h` (`Kvasir_SDK/tools/llvm_port/kvasir/libc/
  patches/`), so `__llvm_libc_exit`'s return address is in the heap's `free`. `kvasir_bench.py crash` symbolises it.
- **The libc's own assert text** before the panic (`libc: ...freelist_heap.h:...: Assertion failed: ...`), through
  `__llvm_libc_stdio_write`.
- **The boot report** (`Kvasir::Boot::logBoot`) first, on both boots: "the run before this one ended in a panic:
  abort, PC=..., detail 255".

## Wiring

None.

## Expected log

Feather RP2350, `135_libc_exit_record_sanitize` (2026-10-17, `kvasir_bench.py ub` = 0). The first boot:

```
LIBCEXIT|STEP|free() of a pointer the heap never handed out|expecting abort, detail 255
libc: .../lib/libc/src/__support/freelist_heap.h:143: Assertion failed: 'is_valid_ptr(bytes) && "Invalid p...
libc: void __llvm_libc::FreeListHeap::free(void *)
libc: '
libc exit(255)
```

the reboot, then:

```
the run before this one ended in a panic: abort, PC=0x1000369d, detail 255, at ... us (1 since the last report)
LIBCEXIT|CHECK|free() of a foreign pointer|abort|PC=0x1000369d|detail=255|ok
LIBCEXIT|DONE|ok=1|failed=0
```

`llvm-symbolizer` of PC - 2: `__llvm_libc::FreeListHeap::free(void*)` (freelist_heap.h). Pico (RP2040), the same:
`PC=0x10003483|detail=255|ok`, `ok=1|failed=0`, 0 UB.

## Run it

```
K=Kvasir_SDK/tools/kvasir_bench.py B=test_examples/build T=135_libc_exit_record_sanitize
python3 $K flash $B $T && python3 $K wait-for --timeout 40 $B $T 'LIBCEXIT|DONE'
python3 $K crash $B $T      # the PC of the record, symbolised: the heap's free
python3 $K ub $B $T
```
