# 137_queue_fifo_peek

`Kvasir::Atomic::Queue` (`Kvasir_SDK/src/kvasir/Atomic/Queue.hpp`) named by what it holds, looked at without being
taken from, and at the largest size with one-byte indices. Every check logs `FIFO|CHECK|<name>|ok`; the last line is
`FIFO|DONE|ok=..|failed=..`. No hardware beyond the board.

## What it shows

| | |
|---|---|
| `Kvasir::Atomic::Fifo<T, Capacity>` | a queue that takes `Capacity` elements. The ring keeps one slot free to tell full from empty, so a `Queue<T, N>` holds `N - 1`; `Fifo<T, N>` is the same type as `Queue<T, N + 1>` (a `static_assert` here), so a user no longer writes the `+ 1` itself (the SDK's TaskQueue and kvasir_devices' SPI queue core and USB bulk endpoint use it) |
| `capacity()` | how many elements fit, for `Queue` and `Fifo` alike, as a constant (`static_assert(Commands::capacity() == 4)`); a fifth push into the full `Fifo<Command, 4>` is refused through the overflow policy (a counting one here; the default asserts) |
| `peek()` | `nullptr` on an empty queue - no overflow policy call - else a pointer to the oldest element, which stays queued. The consumer loop `while(Command const* next = commands.peek())` runs a command only once its tick has come and leaves a later one at the head |
| `front()` | the same slot as `peek()` (`&front() == peek()`), but only after an `empty()` check: that is its precondition. On an empty queue it calls the overflow policy, and with a policy that returns it hands out a stale slot |
| `Queue<std::uint8_t, 255>` | one-byte indices (`IndexType` is `std::uint8_t`), 254 elements: filled to the brim, one overflow counted, drained in order, then 1000 more push/pop pairs around the wrap at 255. This size did not compile before (the index check wanted the type to hold `Size` itself; every index is below `Size`) |

Not visible on a board: with `NDEBUG` the default policy (`OverflowPolicyAssert`) traps instead of returning from a
`[[noreturn]]` function; no firmware defines `NDEBUG`, the SDK's host test `kvasir_test_atomic_queue_ndebug` covers it.

## Wiring

None.

## Expected log

Feather RP2350, `137_queue_fifo_peek_sanitize` (`kvasir_bench.py ub` = 0); the Pico (RP2040) prints the same lines:

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
137_queue_fifo_peek: Fifo<T, Capacity>, capacity(), peek(), a Queue of 255
FIFO|capacity|Fifo<Command, 4> holds 4, a Queue<Command, 4> 3; pushed 4 + 1, overflows 1
FIFO|CHECK|fifo_capacity|ok
FIFO|peek|empty queue: nullptr
FIFO|CHECK|peek_empty|ok
FIFO|peek|tick 3: command 1 due at 3 runs, 2 left
FIFO|peek|tick 5: command 2 due at 5 runs, 1 left
FIFO|peek|tick 5: command 3 due at 5 runs, 0 left
FIFO|CHECK|peek_order|ok
FIFO|CHECK|front_is_peek|ok
FIFO|size255|Queue<uint8_t, 255>: 1-byte indices, held 254 of 254, overflows 1, in order: true
FIFO|CHECK|queue_255|ok
FIFO|DONE|ok=5|failed=0
```

Wait for the end with `kvasir_bench.py wait-for <build> 137_queue_fifo_peek_sanitize 'FIFO\|DONE'` (the pipe
escaped: the pattern is a regex).
