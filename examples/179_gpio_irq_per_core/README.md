# 179_gpio_irq_per_core

An IO_BANK0 edge interrupt on each core. Core 0 handles the edges of one pin, core 1 those of another, each through
the `io_bank0` vector of its own NVIC; core 0 toggles both pins (outputs: a pad's input still sees its own level, so
no wiring) and judges who saw which edge. A round every two seconds.

## What it shows

- **Both cores take `io_bank0`.** `Kvasir::Io::GpioPinIrq<&onA, Edge::both, PinA>` is in core 0's Startup list,
  `GpioPinIrqOn<1, &onB, Edge::both, PinB>` in the `SecondaryCore`'s. Each enables its pin in its own `PROCn_INTE` and
  its generated ISR reads its own `PROCn_INTS`. Startup refuses a vector in both cores' tables unless the chip lists
  the line as per core (`InterruptOffsetTraits::perCore`): "there is one GPIO interrupt per bank, per core. These are
  completely independent" (RP2040 datasheet 2.3.2), so both RP chips list `io_bank0` and `io_qspi`. Until 2026-10-21
  the RP2040's traits had no such list, and this Startup list did not build on the Pico ("installed in both vector
  tables"); the RP2350's had it.
- **The two cores stay apart.** Core 1 never sees an edge of core 0's pin and core 0 none of core 1's, also when both
  pins change in one write (`apply(toggle(PinA{}), toggle(PinB{}))`, one SIO XOR store): each core takes exactly its
  own edge. Every handler checks `Kvasir::Sio::cpuId()` against its entry's core.
- **Counters with one writer each**: a load and a store in the handler, no read-modify-write - on the RP2040's M0+ an
  atomic RMW runs under the cross-core lock (kvasir-chip-rp, "a plain atomic store and a lock-based ... do not mix").

## Wiring

None. The two pins are the board's `pio_out0` / `pio_out1` (Pico: GPIO10 / GPIO11; Feather: D10 / D11), driven as
outputs; nothing else may drive them.

## Expected log

`179_gpio_irq_per_core_sanitize` on the Pico (`kvasir_bench.py ub` = 0):

```
179_gpio_irq_per_core: GPIO10 on core 0's io_bank0, GPIO11 on core 1's, core 1 running: true
GPIOCORE|A only|core 0 64 edges, core 1 0 edges
GPIOCORE|CHECK|core 0 takes every edge of its pin|ok
GPIOCORE|CHECK|core 1 sees none of them|ok
GPIOCORE|B only|core 0 0 edges, core 1 64 edges
GPIOCORE|CHECK|core 1 takes every edge of its pin|ok
GPIOCORE|CHECK|core 0 sees none of them|ok
GPIOCORE|both|core 0 64 edges, core 1 64 edges
GPIOCORE|CHECK|both pins in one write: each core its own edge|ok
GPIOCORE|CHECK|every handler ran on its own core|ok
GPIOCORE|DONE|round=1|ok=6|fail=0
```

Wait for a round with `kvasir_bench.py wait-for <build> 179_gpio_irq_per_core_sanitize 'GPIOCORE|DONE'`.
