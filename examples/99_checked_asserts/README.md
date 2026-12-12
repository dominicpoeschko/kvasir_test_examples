# 99_checked_asserts

Runtime checks that log their operands (`Kvasir_SDK/src/kvasir/Runtime/Check.hpp`): a number written into
`Example::request` through the log printer trips one check. A failed check logs, then panics with
`Kvasir::Panic::Cause::checkFailed`; the image names `Panic::OnPanic::Halt` as its `Panic::PanicReaction` (record and
halt on a breakpoint - the default would reboot), so `kvasir_bench.py crash` names the site, and the next boot's report (`Kvasir::Boot::Report<>`) says "ended in a panic: check failed".

## What it shows

- **The operands in the line.** `KVASIR_CHECK_LE(u, f, "fifo {} overflow", 2)` logs `CHECK(u <= f) failed: 96
  vs 64: fifo 2 overflow`. The expression's text is part of the cataloged format string (its braces escaped);
  only the values and the user's arguments travel. An enum is logged by name, a bit-field operand binds, and
  `-1` vs `0xFFFFFFFFu` is a failure: integers compare by value (`std::cmp_equal`), not by their bits.
- **Each operand evaluated once**, the failure path cold and out of line: a passing check is a compare and a
  branch.
- **`KVASIR_SOFT_CHECK`**: an expression - a failure logs an error and returns false, then the policy: a panic
  in the sanitize variant (`KVASIR_SOFT_CHECK_ESCALATE=1`, dominic 2026-10-04: `OnSoftFailure::Panic`), carry on
  everywhere else (`OnSoftFailure::Log`). The late hook `template<> struct
  Kvasir::Check::SoftFailureReaction<Kvasir::Tag::User> { using type = ...; };` changes it (the table of hooks is in
  `kvasir/Port/Hooks.hpp`).
- **Levels per variant** (`kvasir_executable_variants` `CHECK_LEVEL`, `CHECK_LEVEL_RELEASE`, `DCHECK_LEVEL`,
  `DCHECK_LEVEL_RELEASE`): `KVASIR_DCHECK*` is compiled out in release_log and release (level 0); 1 panics
  without a line; 2 logs. The first log line says the image's levels.
- **libc++'s own checks** (request 8, sanitize = debug hardening) now log libc++'s message - file, line and the
  failed condition - instead of `"%s"` (the Kvasir-owned `lib/libcxx/include/__assertion_handler`).

| request | check | sanitize | release_log |
|---|---|---|---|
| 1 | `KVASIR_CHECK_LE(u, f, "fifo {} overflow", 2)` | line + panic | line + panic |
| 2 | `KVASIR_CHECK_NE(m, Mode::invalid)` | `invalid vs invalid`, panic | same |
| 3 | `KVASIR_CHECK_LT(b.slot, 4U)` (bit-field) | `6 vs 4`, panic | same |
| 4 | `KVASIR_CHECK_EQ(minusOne, 0xFFFF'FFFFU)` | `-1 vs 4294967295`, panic | same |
| 5 | `KVASIR_SOFT_CHECK(u <= f, ...)` | error line, panic | error line, "recovered" |
| 6 | `KVASIR_CHECK_UNREACHABLE("request {}", r)` | `UNREACHABLE reached: request 6`, panic | same |
| 7 | `KVASIR_DCHECK_LE(u, f)` | `DCHECK(u <= f) failed: 96 vs 64`, panic | compiled out |
| 8 | `std::array` index out of range | libc++'s message, panic (assertion) | (fast hardening: a trap) |

## Running it

```
JLINK_PROBE='Base Black' python3 Kvasir_SDK/tools/kvasir_bench.py printer start test_examples/build 99_checked_asserts_sanitize
python3 Kvasir_SDK/tools/kvasir_bench.py flash test_examples/build 99_checked_asserts_sanitize
# write 1 into Example::request (its address: llvm-nm -C build/99_checked_asserts_sanitize.elf | grep request)
python3 -c 'import sys; sys.path.insert(0, "Kvasir_SDK/uc_log/tools"); import uc_log_client as c; \
  from pathlib import Path; c.request(Path("test_examples/build/rtt_log/99_checked_asserts_sanitize/control.sock"), \
  c.req_write([(0x20079790, 1)]))'
python3 Kvasir_SDK/tools/kvasir_bench.py crash test_examples/build 99_checked_asserts_sanitize
python3 Kvasir_SDK/tools/kvasir_bench.py reset test_examples/build 99_checked_asserts_sanitize
```

## Wiring

None.

## Expected log

Feather RP2350, `99_checked_asserts_sanitize`, one request per boot (2026-10-04; the Pico gives the same lines):

```
99_checked_asserts: CHECK level 2, DCHECK level 2, soft checks escalate; write 1..8 into Example::request
main.cpp:53 CHECK(u <= f) failed: 96 vs 64: fifo 2 overflow
main.cpp:54 CHECK(m != Mode::invalid) failed: invalid vs invalid
main.cpp:55 CHECK(b.slot < 4U) failed: 6 vs 4
main.cpp:56 CHECK(minusOne == 0xFFFF'FFFFU) failed: -1 vs 4294967295
main.cpp:58 SOFT_CHECK(u <= f) failed: dropping 32 bytes
main.cpp:62 UNREACHABLE reached: request 6
main.cpp:64 DCHECK(u <= f) failed: 96 vs 64
StartUp.hpp:1139 libc/libc++ assert(array:277: libc++ Hardening assertion __n < _Size failed: out-of-bounds access in std::array<T, N>
the run before this one ended in a panic: check failed, PC=0x1000314f, detail 0, at ... us (1 since the last report)
```

`release_log`: `CHECK level 2, DCHECK level 0, soft checks continue`; request 5 logs its error and `request 5: the
soft check failed, recovered`, request 7 `KVASIR_DCHECK is compiled out in this variant (DCHECK level 0)`.
