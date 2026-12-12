# 16_utilities

The SDK's heap-free containers and helpers, the things every firmware ends up needing next
to the drivers. No hardware beyond the LED.

## What it shows

| | |
|---|---|
| `Kvasir::StaticVector<T, N>` | `std::vector`'s interface on inline storage: `push_back`, `size`, `capacity`, `back`, `try_push_back` refusing with `nullptr` on a full vector (`std::inplace_vector`'s spelling), and a range the standard algorithms take (`std::ranges::fold_left` for the sum) |
| `Kvasir::StaticMap<K, V, N>`, `StaticSet<K, N>` | fixed-capacity associative containers with linear search, insertion order kept: `operator[]`, `at`, `insert` (returns whether the key was new), `contains`, an initializer list that drops duplicates; `eventsSeen`, a `constinit` map at namespace scope that the consumer counts into: the compiler builds it (zero bytes in .bss, no constructor at start-up), since 2026-11-06 also for a non-trivial element such as StaticMap's `std::pair` |
| `Kvasir::SaturatingValue<T, min, max>` | a number whose `+=`, `-=`, `++`, `--` stop at the limits instead of wrapping |
| `Kvasir::StaticString<N>` | the same for text; converts to `std::string_view`, which is what the log takes |
| `Kvasir::StaticFunction<Sig, Size>` | a callable with captures stored inline, no heap, no RTTI; the drivers' callback storage (`callbackFunctionSize`, `CallbackSize`) is this |
| `Kvasir::Atomic::Queue<T, N>` | the single-producer single-consumer ring between an ISR and the loop: `push`, `popInto`, `size`, `max_size`; an overflow policy that asserts or ignores |
| `Kvasir::RateLimiter<Clock>` | a time-based log limiter: exponential backoff (1, 2, 4 ... s), a key per kind of fault, the dropped count on every line through `KVASIR_LOG_LIMITED` |
| a register as a log argument (`Kvasir/Register/RegisterFmt.hpp`) | `UC_LOG_I("{}", Registers<>::CSR{})` reads the register when the line is made and prints every field on its own line, an enumerated field by its value's name; since 2026-10-06 one loop over the register's field table, not a copy of the argument list per register; since 2026-10-19 the table (`Register::fieldMasks<R>`) comes from the SDK (`Register/Views.hpp`, `Fields.hpp`, `RegisterFmt.hpp`) over the generated `fields` list and value names; since 2026-10-21 only the raw word goes out (2-5 bytes), the format string, masks and value names are the register's type entry in the catalog (remote_fmt's static descriptors) and the host names the fields |
| a register's set flags (`Kvasir::Register::Flags<R>{value}`) | the names of its set single-bit fields on one line, `clksource|tickint|enable`, since 2026-10-21 the raw word on the wire and the names of the single-bit fields a type entry of the catalog: the host joins the set ones (`none` when none is) |
| `Kvasir::Core::IrqGuard` | a critical section: this core's interrupts masked for the guard's lifetime (shown around `sharedCounter`, which nothing else touches here: the shape, not a need) |

## Wiring

None.

## Expected log

```
board: Adafruit Feather RP2350 HSTX (RP2350A, 150 MHz, 8 MiB flash)
16_utilities: containers and helpers, no heap anywhere; a tick every 100ms
the SysTick control register: systick::csr(
"countflag": timer_has_not_counted_to_0
"clksource": processor
"tickint": interrupt_enabled
"enable": counter_is_operating)
the SysTick control flags: clksource|tickint|enable
squares: 8 of 8 used, sum 204, last 64
squares: try_push_back on a full vector refused: true
map: 2 kinds, 5 ticks; set: 2 distinct of 3 inserted, contains 4: true
saturating: 95 + 10 - 1 = 99 of at most 100
name: 'example sixteen' (15 of 32 chars)
button event at tick 10, onTick() = 1010
...
button event at tick 40, onTick() = 1040
event queue overflowed at tick 48
event queue overflowed at tick 59 (+10 not logged)
button event at tick 80, onTick() = 1080
button event at tick 90, onTick() = 1090
button event at tick 100, onTick() = 1100
tick 100: sharedCounter 100, queue holds 0, squares now 7 entries, taken 69 ticks 7 buttons
...
event queue overflowed at tick 148 (+12 not logged)
...
tick 200: sharedCounter 200, queue holds 0, squares now 7 entries, taken 138 ticks 14 buttons
event queue overflowed at tick 248 (+23 not logged)
event queue overflowed at tick 348 (+23 not logged)
event queue overflowed at tick 548 (+47 not logged)
```

The consumer stalls on ticks 41..70 of every hundred. The queue holds 7, so the events of ticks 48..71 find it full:
24 lost per hundred ticks, the buttons of ticks 50, 60 and 70 among them - `taken` counts what got through
(`eventsSeen`). The limiter shows a storm's first overflow, one a second later (tick 58 or 59: the window ends on a
tick), then one per stall while the gap doubles (2, 4, 8, 16 s: ticks 148, 248, 348, 548), each with the count it
dropped since the last.

The LED toggles on every `button` event (every tenth tick).
